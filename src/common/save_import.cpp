// Save import: see save_import.h. The Store's "wgs" layout follows what Z1ni/XGP-save-extractor (MIT) reads:
// containers.index lists containers (name, number, GUID); <GUID>\container.<number> lists blobs (name, two GUIDs).
#include "save_import.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>

namespace save_import {

namespace fs = std::filesystem;

namespace {

constexpr size_t kMacSize = 20;
constexpr uintmax_t kMaxFile = 4 * 1024 * 1024;
constexpr uint32_t kMaxEntries = 4096;
constexpr int kMaxDepth = 6;
constexpr int kMaxFolders = 4000;
constexpr size_t kMaxSaves = 64;
constexpr size_t kMaxExtra = 32;

using Bytes = std::vector<uint8_t>;

bool Read(const fs::path& p, Bytes& out) {
    std::error_code ec;
    uintmax_t size = fs::file_size(p, ec);
    if (ec || size > kMaxFile) return false;
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return out.size() == size;
}

bool Write(const fs::path& p, const Bytes& d) {
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
    o.close();  // the flush happens here
    return !o.fail();
}

bool Hash(const uint8_t* key, size_t key_len, const uint8_t* data, size_t len, uint8_t out[20]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, nullptr, key ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0) != 0)
        return false;
    bool ok = BCryptHash(alg, const_cast<PUCHAR>(key), ULONG(key_len), const_cast<PUCHAR>(data), ULONG(len), out, 20) == 0;
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

// CrimsonData.txt: the game's "g_name=value" lines, one terminating NUL, then the signature
bool IsGameData(const Bytes& d) {
    if (d.size() <= kMacSize + 2 || d[0] != 'g' || d[1] != '_') return false;
    auto body_end = d.end() - kMacSize;
    auto nul = std::find(d.begin(), body_end, uint8_t(0));
    if (nul != body_end && nul != body_end - 1) return false;  // the game ends its text with one
    auto line_end = std::find(d.begin(), body_end, uint8_t('\n'));
    return std::find(d.begin(), line_end, uint8_t('=')) != line_end;
}

// SaveMeta.xbx: UTF-16 "Name=...", with or without a byte order mark
bool IsMeta(const Bytes& d) {
    size_t at = d.size() >= 2 && d[0] == 0xFF && d[1] == 0xFE ? 2 : 0;
    static const uint8_t name[] = {'N', 0, 'a', 0, 'm', 0, 'e', 0, '=', 0};
    return d.size() >= at + sizeof name && std::memcmp(d.data() + at, name, sizeof name) == 0;
}

bool IsSaveId(const std::string& s) {
    return s.size() == 12 && std::all_of(s.begin(), s.end(), [](char c) { return std::isxdigit(uint8_t(c)) != 0; });
}

// for messages and ids: path::string() throws on a name the code page lacks
std::string Utf8(const fs::path& p) {
    std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

// absolute, without a trailing separator
fs::path Clean(const fs::path& p) {
    std::error_code ec;
    fs::path a = fs::absolute(p, ec).lexically_normal();
    if (ec) return p;
    return a.has_filename() ? a : a.parent_path();
}

std::string Lower(std::string s) {
    for (char& c : s) c = char(std::tolower(uint8_t(c)));
    return s;
}

// a little-endian reader that stays failed once it runs out
struct Reader {
    const Bytes& d;
    size_t at = 0;
    bool ok = true;
    bool Take(void* out, size_t n) {
        if (!ok || n > d.size() - at) return ok = false;
        if (out) std::memcpy(out, d.data() + at, n);
        at += n;
        return true;
    }
    uint32_t U32() {
        uint32_t v = 0;
        Take(&v, 4);
        return v;
    }
    // UTF-16 code units narrowed: every name the import uses is ASCII, anything else becomes '?'
    std::string Chars(size_t n) {
        std::string s;
        bool end = false;
        for (size_t i = 0; i < n && ok; i++) {
            uint16_t c = 0;
            Take(&c, 2);
            if (!c) end = true;
            if (!end) s += c < 128 ? char(c) : '?';
        }
        return s;
    }
    std::string Str() {
        uint32_t n = U32();
        if (n > 1024) ok = false;
        return ok ? Chars(n) : std::string();
    }
    // the file name of a GUID: the three leading fields are stored little-endian
    std::wstring Guid() {
        uint8_t g[16] = {};
        if (!Take(g, 16)) return L"";
        static const int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
        std::wstring s;
        for (int i : order) {
            s += L"0123456789ABCDEF"[g[i] >> 4];
            s += L"0123456789ABCDEF"[g[i] & 15];
        }
        return s;
    }
};

struct Save {
    std::string id;  // the folder under UDATA\<title id>
    Bytes data, meta;
    std::vector<std::pair<fs::path, Bytes>> extra;  // other files of a plain save folder: name, contents
    std::string from;
};

struct Search {
    std::string title;  // lower-case hex title id
    std::vector<Save> saves;
    Report& report;
    int folders = 0;
    std::set<std::string> twice{};  // names found with two different saves

    void Note(const std::string& line) {
        if (report.lines.size() < 300) report.lines.push_back(line);
    }

    void Fail(const std::string& line) {
        report.failed++;
        report.lines.push_back(line);
    }

    // "...4d530021\<id>..." anywhere in a name, else the name's last part
    std::string IdIn(const std::string& name) const {
        std::string low = Lower(name);
        std::replace(low.begin(), low.end(), '\\', '/');
        size_t at = low.find(title + "/");
        size_t start = at != std::string::npos ? at + title.size() + 1 : low.rfind('/') + 1;
        std::string id = name.substr(start, low.find('/', start) - start);  // the whole part, not its start
        // the Store wrapper writes a literal "00" after its names (issue #18)
        if (id.size() == 14 && id.compare(12, 2, "00") == 0) id.resize(12);
        return IsSaveId(id) ? id : std::string();
    }

    void Plain(const fs::path& dir) {
        Save s;
        s.from = Utf8(dir.filename());
        s.id = IsSaveId(s.from) ? s.from : std::string();
        if (s.id.empty()) return Fail(s.from + ": a save folder is named with 12 hex digits; copy it under its own name");
        if (!Read(dir / "CrimsonData.txt", s.data) || !IsGameData(s.data)) return Fail(s.id + ": CrimsonData.txt is damaged");
        std::error_code ec;
        fs::directory_iterator it(dir, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            fs::path name = it->path().filename();
            if (_wcsicmp(name.c_str(), L"CrimsonData.txt") == 0) continue;
            if (!it->is_regular_file(ec) || it->is_symlink(ec))
                return Fail(s.id + ": the folder holds more than a save does");
            if (it->file_size(ec) > kMaxFile || s.extra.size() >= kMaxExtra)
                return Fail(s.id + ": the folder holds more than a save does");
            Bytes bytes;
            if (!Read(it->path(), bytes)) return Fail(s.id + ": the folder cannot be read completely");
            s.extra.emplace_back(name, std::move(bytes));
        }
        if (ec) return Fail(s.id + ": the folder cannot be read completely");
        if (std::none_of(s.extra.begin(), s.extra.end(),
                         [](const auto& f) { return _wcsicmp(f.first.c_str(), L"SaveMeta.xbx") == 0; }))
            return Fail(s.id + ": SaveMeta.xbx is missing");
        Keep(std::move(s));
    }

    // one save per folder name: two different ones in the source are the player's to sort out
    void Keep(Save s) {
        if (twice.count(Lower(s.id))) return;
        for (auto o = saves.begin(); o != saves.end(); ++o)
            if (Lower(o->id) == Lower(s.id)) {
                if (o->data == s.data) return;
                twice.insert(Lower(s.id));  // neither: which one is wanted is not ours to guess
                saves.erase(o);
                return Fail(s.id + ": the source holds two different saves of this name");
            }
        if (saves.size() >= kMaxSaves) return Fail(s.id + ": too many saves at once; import a smaller folder");
        saves.push_back(std::move(s));
    }

    void Store(const fs::path& dir) {
        Bytes index;
        if (!Read(dir / "containers.index", index)) return Fail("containers.index cannot be read");
        Reader r{index};
        uint32_t version = r.U32();
        uint32_t count = r.U32();
        Note("containers.index: version " + std::to_string(version) + ", " + std::to_string(count) + " entries, " +
             std::to_string(index.size()) + " bytes");
        r.Str();  // display name
        r.Str();  // package
        r.Take(nullptr, 12);
        r.Str();
        r.Take(nullptr, 8);
        if (!r.ok || count > kMaxEntries) return Fail("containers.index has a layout this version does not know");
        struct Entry {
            fs::path folder;
            uint8_t number;
            std::string name, second;
        };
        std::vector<Entry> entries;
        for (uint32_t i = 0; i < count; i++) {
            std::string names[3];
            for (auto& n : names) n = r.Str();
            uint8_t number = 0;
            r.Take(&number, 1);
            r.Take(nullptr, 4);
            std::wstring folder = r.Guid();
            r.Take(nullptr, 24);
            if (!r.ok) return Fail("containers.index ends early");
            entries.push_back({dir / folder, number, names[0], names[1]});
        }
        Note("containers.index: " + std::to_string(index.size() - r.at) + " bytes after the last entry");
        for (const Entry& e : entries) Container(e.folder, e.number, e.name, e.second);
    }

    void Container(const fs::path& dir, uint8_t number, const std::string& name, const std::string& second) {
        Bytes list;
        if (!Read(dir / ("container." + std::to_string(number)), list)) {  // deleted, or not synced
            report.lines.push_back(name + ": listed, but its files are not on this PC");
            return;
        }
        Reader r{list};
        Note("container " + name + " | " + second + " | number " + std::to_string(number));
        r.U32();
        uint32_t count = r.U32();
        if (!r.ok || count > kMaxEntries || count * size_t(160) > list.size() - r.at)
            return Fail(name + ": its file list is damaged");
        Save s;
        s.from = name;
        s.id = IdIn(name);
        if (s.id.empty()) s.id = IdIn(second);
        bool missing = false;
        for (uint32_t i = 0; i < count; i++) {
            std::string blob = r.Chars(64);
            std::wstring a = r.Guid(), b = r.Guid();
            if (!r.ok) return Fail(name + ": its file list is damaged");
            if (s.id.empty()) s.id = IdIn(blob);
            Bytes d;
            Bytes other;
            bool first = Read(dir / a, d), second_copy = a != b && Read(dir / b, other);
            if (first && second_copy && d != other) return Fail(name + ": it has two versions of a file (not synced?)");
            if (!first && second_copy) d = std::move(other);
            if (!first && !second_copy) {
                Note("  " + blob + ": not on this PC, or too large");
                missing = true;
                continue;
            }
            std::string head;
            for (size_t n = 0; n < d.size() && n < 4; n++) {
                head += "0123456789abcdef"[d[n] >> 4];
                head += "0123456789abcdef"[d[n] & 15];
            }
            Note("  " + blob + ": " + std::to_string(d.size()) + " bytes, starts " + head + ", " +
                 (IsMeta(d) ? "save name" : IsGameData(d) ? "campaign" : "other"));
            if (IsMeta(d)) {
                s.meta = std::move(d);
            } else if (IsGameData(d)) {
                if (!s.data.empty() && s.data != d) return Fail(name + ": it holds two different saves");
                s.data = std::move(d);
            }
        }
        if (!s.id.empty() && (missing || (!s.data.empty() && s.meta.empty())))
            return Fail(s.id + ": not all of its files are on this PC (let the Xbox app sync, then try again)");
        if (s.data.empty()) return;  // not a campaign save (options, pictures)
        if (s.id.empty()) return Fail(name + ": the save's folder name was not found in the index");
        Keep(std::move(s));
    }

    void Walk(const fs::path& dir, int depth) {
        if (++folders > kMaxFolders) {
            if (folders == kMaxFolders + 1) Fail("too many folders to search them all; choose a smaller one");
            return;
        }
        std::error_code ec;
        if (fs::is_regular_file(dir / "containers.index", ec)) return Store(dir);
        if (fs::is_regular_file(dir / "CrimsonData.txt", ec)) return Plain(dir);
        if (depth >= kMaxDepth) return;
        for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
             it.increment(ec)) {
            std::error_code e;
            if (it->is_directory(e) && !it->is_symlink(e)) Walk(it->path(), depth + 1);
        }
    }
};

std::string Fingerprint(const Bytes& d) {
    uint8_t h[20] = {};
    Hash(nullptr, 0, d.data(), d.size() - kMacSize, h);
    std::string s;
    for (uint8_t b : h) {
        s += "0123456789abcdef"[b >> 4];
        s += "0123456789abcdef"[b & 15];
    }
    return s;
}

// a copy of the player's own with the right text but the other key (copied over by hand): signed where it is, the
// original kept under save-backup
bool Resign(const fs::path& data_dir, const fs::path& file, const std::string& id, const Bytes& signed_copy) {
    std::error_code ec;
    fs::path backup = data_dir / "save-backup" / ("import-" + std::to_string(GetTickCount64()) + "-" + id);
    fs::create_directories(backup, ec);
    if (ec || !fs::copy_file(file, backup / file.filename(), ec) || ec) return false;
    fs::path tmp = file;
    tmp += ".tmp";
    bool ok = Write(tmp, signed_copy);
    if (ok) fs::rename(tmp, file, ec), ok = !ec;
    if (!ok) fs::remove(tmp, ec);
    return ok;
}

void Add(Save& s, const fs::path& data_dir, const fs::path& title_dir, const uint8_t key[16], bool again,
         Report& report) {
    // the saves imported before, by their text: a save played on since is not a conflict
    fs::path record = data_dir / "imported-saves.txt";
    std::string mark = Lower(s.id) + " " + Fingerprint(s.data);
    std::set<std::string> done;
    {
        std::ifstream f(record);
        for (std::string line; std::getline(f, line);) done.insert(line);
    }
    std::error_code ec;
    fs::path dest = title_dir / s.id;
    if (!Hash(key, 16, s.data.data(), s.data.size() - kMacSize, s.data.data() + s.data.size() - kMacSize)) {
        report.failed++;
        report.lines.push_back(s.id + ": could not be signed");
        return;
    }
    if (!again && done.count(mark) && !fs::exists(dest, ec)) {  // deleted since: the flag must not bring it back
        report.present++;
        report.lines.push_back(s.id + ": imported before and deleted since");
        return;
    }
    if (fs::exists(dest, ec)) {
        Bytes there;
        bool same = Read(dest / "CrimsonData.txt", there) && there.size() == s.data.size() &&
                    std::equal(there.begin(), there.end() - kMacSize, s.data.begin());
        if (same && there != s.data) {
            if (Resign(data_dir, dest / "CrimsonData.txt", s.id, s.data)) {
                if (!done.count(mark)) std::ofstream(record, std::ios::app) << mark << "\n";
                report.imported++;
                report.lines.push_back(s.id + ": was already there with another signature; signed (original in save-backup)");
            } else {
                report.failed++;
                report.lines.push_back(s.id + ": is there with another signature and could not be signed");
            }
        } else if (same || done.count(mark)) {
            if (!done.count(mark)) std::ofstream(record, std::ios::app) << mark << "\n";
            report.present++;
            report.lines.push_back(s.id + ": already imported");
        } else {
            report.conflicts++;
            report.lines.push_back(s.id + ": another save of this name is here; it was left as it is");
        }
        return;
    }
    auto fail = [&](const std::string& why) {
        report.failed++;
        report.lines.push_back(s.id + ": " + why);
    };
    // a folder of this import's own: only what was made here is ever removed
    fs::create_directories(data_dir, ec);
    fs::path staging;
    bool made = false;
    for (int n = 0; n < 100 && !made; n++) {
        staging = data_dir / ("save-import-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(n) + ".tmp");
        made = fs::create_directory(staging, ec) && !ec;
    }
    if (!made) return fail("could not be written");
    bool ok = Write(staging / "CrimsonData.txt", s.data);
    if (ok && !s.meta.empty()) ok = Write(staging / "SaveMeta.xbx", s.meta);
    for (auto& [name, bytes] : s.extra)
        if (ok) ok = Write(staging / name, bytes);
    if (ok) {
        fs::create_directories(title_dir, ec);
        fs::rename(staging, dest, ec);
        ok = !ec;
    }
    if (!ok) {
        fs::remove_all(staging, ec);
        return fail("could not be written");
    }
    if (!done.count(mark)) std::ofstream(record, std::ios::app) << mark << "\n";
    report.imported++;
    report.lines.push_back(s.id + ": imported");
}

std::vector<Save> Find(const fs::path& source, uint32_t title_id, Report& report) {
    char title[16];
    std::snprintf(title, sizeof title, "%08x", title_id);
    Search search{title, {}, report};
    try {
        search.Walk(Clean(source), 0);
    } catch (const std::exception& e) {
        report.failed++;
        report.lines.push_back(std::string("the search stopped: ") + e.what());
    }
    return std::move(search.saves);
}

}  // namespace

Report Import(const fs::path& source, const fs::path& data_dir, uint32_t title_id, const uint8_t key[16], bool again) {
    Report report;
    std::vector<Save> saves = Find(source, title_id, report);
    char title[16];
    std::snprintf(title, sizeof title, "%08x", title_id);
    try {
        for (Save& s : saves) Add(s, data_dir, data_dir / "E" / "UDATA" / title, key, again, report);
    } catch (const std::exception& e) {
        report.failed++;
        report.lines.push_back(std::string("the import stopped: ") + e.what());
    }
    return report;
}

bool HasSaves(const fs::path& source, uint32_t title_id, std::vector<std::string>* why) {
    Report report;
    bool found = !Find(source, title_id, report).empty();
    if (why) *why = report.lines;
    return found;
}

std::vector<fs::path> FindStoreSaves(const fs::path& local_app_data) {
    std::vector<fs::path> found;
    std::error_code ec;
    for (fs::directory_iterator it(local_app_data / "Packages", ec), end; !ec && it != end; it.increment(ec)) {
        std::wstring name = it->path().filename().wstring();
        if (name.find(L"Xbox360BackwardCompatibil.") != 0 || name.find(L"CrimsonSkies") == std::wstring::npos) continue;
        std::error_code e;
        fs::path wgs = it->path() / "SystemAppData" / "wgs";
        if (fs::is_directory(wgs, e)) found.push_back(wgs);
    }
    return found;
}

}  // namespace save_import
