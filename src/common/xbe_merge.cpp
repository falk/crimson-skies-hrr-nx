#include "xbe_merge.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <utility>

namespace xbe_merge {

namespace {

constexpr uint32_t kBase = 0x10000;       // where an original Xbox title's image starts
constexpr uint32_t kHeaderPage = 0x1000;  // the headers' room in the file and in memory
constexpr uint32_t kSectionBytes = 56;
constexpr uint32_t kUpdateVersion = 0x201;  // the title update's own, so the game does not look for a newer one
constexpr uint8_t kTrap = 0xCC;             // int 3, between functions

[[noreturn]] void Fail(const char* what) { throw std::runtime_error(what); }

uint32_t Get(const Bytes& b, size_t at) {
    if (at > b.size() || b.size() - at < 4) Fail("an address is outside the program");
    uint32_t v;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}
void Set(Bytes& b, size_t at, uint32_t v) {
    if (at > b.size() || b.size() - at < 4) Fail("an address is outside the program");
    std::memcpy(b.data() + at, &v, 4);
}
uint32_t PageUp(uint32_t v) { return (v + 0xFFF) & ~0xFFFu; }

// ---- the list

struct Copy {
    uint32_t from, to, size;
};
struct List {
    std::string update;
    std::map<std::string, std::string> results;
    uint32_t code = 0, code_size = 0, data = 0, data_size = 0;
    std::vector<Copy> copies;                          // by merged address
    std::vector<std::pair<uint32_t, uint32_t>> map;    // by update address: start of a run, what is added
    std::vector<uint32_t> abs, rel;                    // places in copied blocks
    std::vector<std::pair<uint32_t, uint32_t>> words, dists;
    std::vector<Copy> jumps;                           // from: the disc's function, size, to: the update's version
    std::vector<Copy> calls;                           // from: return address, to: the new code, size: the callee
};

std::string_view Word(std::string_view& line) {
    size_t a = line.find_first_not_of(' ');
    if (a == line.npos) return line = {};
    size_t b = line.find(' ', a);
    std::string_view w = line.substr(a, b == line.npos ? line.npos : b - a);
    line = b == line.npos ? std::string_view() : line.substr(b);
    return w;
}

// a word's hexadecimal numbers, separated by ':'
void Numbers(std::string_view w, std::initializer_list<uint32_t*> into) {
    const char *p = w.data(), *end = p + w.size();
    size_t left = into.size();
    for (uint32_t* v : into) {
        auto r = std::from_chars(p, end, *v, 16);
        if (r.ec != std::errc()) Fail("the merge list is damaged");
        p = r.ptr;
        if (--left && (p == end || *p++ != ':')) Fail("the merge list is damaged");
    }
    if (p != end) Fail("the merge list is damaged");
}

List Read(std::string_view text) {
    List l;
    uint32_t abs = 0, rel = 0;
    while (!text.empty()) {
        size_t n = text.find('\n');
        std::string_view line = text.substr(0, n);
        text = n == text.npos ? std::string_view() : text.substr(n + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line[0] == '#') continue;
        std::string_view tag = Word(line);
        if (tag == "update") {
            l.update = Word(line);
        } else if (tag == "result") {
            std::string disc(Word(line));
            l.results[disc] = Word(line);
        } else if (tag == "code") {
            Numbers(Word(line), {&l.code});
            Numbers(Word(line), {&l.code_size});
        } else if (tag == "data") {
            Numbers(Word(line), {&l.data});
            Numbers(Word(line), {&l.data_size});
        } else {
            for (std::string_view w = Word(line); !w.empty(); w = Word(line)) {
                Copy c{};
                if (tag == "copy") {
                    Numbers(w, {&c.from, &c.to, &c.size});
                    l.copies.push_back(c);
                } else if (tag == "map") {
                    Numbers(w, {&c.from, &c.to});
                    l.map.push_back({c.from, c.to});
                } else if (tag == "abs") {
                    Numbers(w, {&c.size});
                    l.abs.push_back(abs += c.size);
                } else if (tag == "rel") {
                    Numbers(w, {&c.size});
                    l.rel.push_back(rel += c.size);
                } else if (tag == "word" || tag == "dist") {
                    Numbers(w, {&c.from, &c.to});
                    (tag == "word" ? l.words : l.dists).push_back({c.from, c.to});
                } else if (tag == "jump") {
                    Numbers(w, {&c.from, &c.size, &c.to});
                    l.jumps.push_back(c);
                } else if (tag == "call") {
                    Numbers(w, {&c.from, &c.to, &c.size});
                    l.calls.push_back(c);
                } else {
                    Fail("the merge list has an entry this version does not know");
                }
            }
        }
    }
    auto by_place = [](const Copy& a, const Copy& b) { return a.to < b.to; };
    if (l.map.empty() || l.copies.empty() || !l.code_size || !l.data_size || l.data < l.code + l.code_size ||
        !std::is_sorted(l.map.begin(), l.map.end()) || !std::is_sorted(l.copies.begin(), l.copies.end(), by_place))
        Fail("the merge list is damaged");
    return l;
}

// ---- the programs

struct Section {
    uint32_t va, vsize, raw, rsize;
};

struct Program {
    Bytes b;
    std::vector<Section> sections;

    explicit Program(const Bytes& bytes) : b(bytes) {
        if (b.size() < kHeaderPage || std::memcmp(b.data(), "XBEH", 4) || Get(b, 0x104) != kBase) Fail("not an Xbox program");
        uint32_t n = Get(b, 0x11C), at = Get(b, 0x120) - kBase;
        if (n > 64) Fail("not an Xbox program");
        for (uint32_t i = 0; i < n; i++, at += kSectionBytes)
            sections.push_back({Get(b, at + 4), Get(b, at + 8), Get(b, at + 12), Get(b, at + 16)});
    }
    // where size bytes at an address are in the file
    size_t Place(uint32_t va, uint32_t size) const {
        for (const Section& s : sections)
            if (va >= s.va && va - s.va < s.rsize && size <= s.rsize - (va - s.va)) {
                size_t at = size_t(s.raw) + (va - s.va);
                if (at <= b.size() && size <= b.size() - at) return at;
            }
        Fail("an address is outside the program");
    }
};

// the merged program while it is put together: the disc's image and the two new sections
struct Merged {
    Program disc;
    Bytes code, data;
    const List& l;

    Merged(const Bytes& d, const List& list) : disc(d), code(list.code_size, kTrap), data(list.data_size, 0), l(list) {}

    uint8_t* At(uint32_t va, uint32_t size) {
        auto in = [&](uint32_t start, const Bytes& b) {
            return va >= start && va - start < b.size() && size <= b.size() - (va - start);
        };
        if (in(l.data, data)) return data.data() + (va - l.data);
        if (in(l.code, code)) return code.data() + (va - l.code);
        return disc.b.data() + disc.Place(va, size);
    }
    uint32_t Read(uint32_t va) {
        uint32_t v;
        std::memcpy(&v, At(va, 4), 4);
        return v;
    }
    void Write(uint32_t va, uint32_t v) { std::memcpy(At(va, 4), &v, 4); }
    void Branch(uint32_t va, uint8_t opcode, uint32_t target) {
        *At(va, 5) = opcode;  // E8 call, E9 jump
        Write(va + 1, target - (va + 5));
    }
};

uint32_t Moved(const List& l, uint32_t from) {
    auto it = std::upper_bound(l.map.begin(), l.map.end(), from,
                               [](uint32_t v, const std::pair<uint32_t, uint32_t>& run) { return v < run.first; });
    if (it == l.map.begin()) Fail("the merge list is damaged");
    return from + std::prev(it)->second;
}

// the address a place in a copied block had in the update
uint32_t Origin(const List& l, uint32_t place) {
    auto it = std::upper_bound(l.copies.begin(), l.copies.end(), place, [](uint32_t v, const Copy& c) { return v < c.to; });
    if (it == l.copies.begin() || place - std::prev(it)->to >= std::prev(it)->size) Fail("the merge list is damaged");
    return std::prev(it)->from + (place - std::prev(it)->to);
}

// The two sections' headers. Section headers are in the middle of the header page, with names and reference counts
// behind them: everything behind moves up by two headers, and the pointers to it with it.
Bytes AddSections(const Merged& m) {
    Bytes b = m.disc.b;
    const uint32_t n = Get(b, 0x11C), table = Get(b, 0x120) - kBase, tail = table + n * kSectionBytes;
    const uint32_t end = Get(b, 0x108), room = 2 * kSectionBytes;
    const char names[] = ".updt\0.updd";  // and the closing zero
    const uint32_t name_at = end + room, counts = (name_at + uint32_t(sizeof names) + 3) & ~3u;
    if (end > kHeaderPage || tail > end || counts + 8 > kHeaderPage || b.size() < kHeaderPage) Fail("the program's header has no room");
    for (uint32_t i = end; i < kHeaderPage; i++)
        if (b[i]) Fail("the program's header has no room");
    auto shift = [&](uint32_t at) {
        uint32_t v = Get(b, at);
        if (v < kBase + tail || v >= kBase + end) Fail("the program's header is laid out differently");
        Set(b, at, v + room);
    };
    std::memmove(b.data() + tail + room, b.data() + tail, end - tail);
    std::memset(b.data() + tail, 0, room);
    for (uint32_t at : {0x14C, 0x150, 0x154, 0x164, 0x168, 0x16C, 0x170}) shift(at);  // debug names, library versions
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t field : {0x14, 0x1C, 0x20}) shift(table + i * kSectionBytes + field);  // name, reference counts
    std::memcpy(b.data() + name_at, names, sizeof names);

    const uint32_t raw = PageUp(uint32_t(b.size())), raw_data = raw + PageUp(uint32_t(m.code.size()));
    b.resize(size_t(raw_data) + PageUp(uint32_t(m.data.size())), 0);
    std::copy(m.code.begin(), m.code.end(), b.begin() + raw);
    std::copy(m.data.begin(), m.data.end(), b.begin() + raw_data);
    struct {
        uint32_t flags, va, size, raw, name;
    } add[2] = {{0x16, m.l.code, uint32_t(m.code.size()), raw, name_at},          // preload, executable, read only head
                {0x7, m.l.data, uint32_t(m.data.size()), raw_data, name_at + 6}};  // writable, preload, executable
    for (uint32_t i = 0; i < 2; i++) {
        uint32_t at = tail + i * kSectionBytes, count = kBase + counts + i * 4;
        for (uint32_t v : {add[i].flags, add[i].va, add[i].size, add[i].raw, add[i].size, kBase + add[i].name, 0u, count, count + 2}) {
            Set(b, at, v);
            at += 4;
        }
    }
    Set(b, 0x11C, n + 2);
    Set(b, 0x108, kHeaderPage);                                             // size of the headers
    Set(b, 0x10C, PageUp(m.l.data + uint32_t(m.data.size())) - kBase);      // size of the image
    Set(b, Get(b, 0x118) - kBase + 0xAC, kUpdateVersion);                   // the certificate's version
    return b;
}

Bytes Build(const List& l, const Bytes& disc, const Bytes& update) {
    Merged m(disc, l);
    const Program up(update);
    for (const Copy& c : l.copies) std::memcpy(m.At(c.to, c.size), up.b.data() + up.Place(c.from, c.size), c.size);
    // an address, and a distance, which both programs count from the end of its four bytes
    for (uint32_t at : l.abs) m.Write(at, Moved(l, m.Read(at)));
    for (uint32_t at : l.rel) m.Write(at, Moved(l, m.Read(at) + Origin(l, at) + 4) - (at + 4));
    for (auto [at, v] : l.words) m.Write(at, v);
    for (auto [at, v] : l.dists) m.Write(at, v - (at + 4));
    for (const Copy& j : l.jumps) {
        if (j.size < 5) Fail("the merge list is damaged");
        std::memset(m.At(j.from, j.size), kTrap, j.size);
        m.Branch(j.from, 0xE9, j.to);
    }
    for (const Copy& c : l.calls) {
        m.Branch(c.to, 0xE9, c.from - 5);
        m.Branch(c.from - 5, 0xE8, c.size);
        m.Branch(c.from, 0xE9, c.to + 5);
    }
    return AddSections(m);
}

}  // namespace

std::string UpdateSha1(std::string_view list) {
    try {
        return Read(list).update;
    } catch (const std::exception&) {
        return {};
    }
}

std::string Apply(std::string_view list, const Bytes& disc, const Bytes& update, const Sha1& sha1, Bytes& out) {
    try {
        const List l = Read(list);
        auto result = l.results.find(sha1(disc));
        if (result == l.results.end()) return "This release of the game is not one the title update can be added to.";
        if (sha1(update) != l.update) return "The title update's default.xbe is not the one this version of the port knows.";
        Bytes merged = Build(l, disc, update);
        if (sha1(merged) != result->second) return "The title update could not be added: the result is not as expected.";
        out = std::move(merged);
        return {};
    } catch (const std::exception& e) {
        return std::string("The title update could not be added: ") + e.what() + ".";
    }
}

}  // namespace xbe_merge
