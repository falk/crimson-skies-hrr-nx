// Synthetic tests of src/common/save_import.cpp (tools/test_save_import.ps1). No game files.
#include "save_import.h"

#include <windows.h>
#include <bcrypt.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

static int g_failed = 0;
#define CHECK(x) \
    do {         \
        if (!(x)) std::printf("FAIL line %d: %s\n", __LINE__, #x), g_failed++; \
    } while (0)

static const uint8_t kKey[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
constexpr uint32_t kTitle = 0x4D530021;

static Bytes Read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), {});
}
static void Write(const fs::path& p, const Bytes& d) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
}
static Bytes Text(const std::string& s) { return Bytes(s.begin(), s.end()); }
static Bytes Save(const std::string& s) {  // text and a signature from some other key
    Bytes d = Text(s);
    d.push_back(0);  // as the game writes it
    d.insert(d.end(), 20, 0xAA);
    return d;
}
static bool Signed(const Bytes& d) {
    if (d.size() <= 20) return false;
    BCRYPT_ALG_HANDLE alg;
    uint8_t mac[20];
    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    BCryptHash(alg, const_cast<PUCHAR>(kKey), 16, const_cast<PUCHAR>(d.data()), ULONG(d.size() - 20), mac, 20);
    BCryptCloseAlgorithmProvider(alg, 0);
    return std::memcmp(mac, d.data() + d.size() - 20, 20) == 0;
}
static Bytes Wide(const std::string& s) {
    Bytes out;
    for (char c : s) out.push_back(uint8_t(c)), out.push_back(0);
    return out;
}

// --- a Store "wgs" folder
static void U32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i)));
}
static void Str(Bytes& b, const std::string& s) {
    U32(b, uint32_t(s.size()));
    Bytes w = Wide(s);
    b.insert(b.end(), w.begin(), w.end());
}
static void Guid(Bytes& b, uint8_t n) {
    for (int i = 0; i < 16; i++) b.push_back(uint8_t(n + i));
}
static std::wstring GuidName(uint8_t n) {
    static const int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    std::wstring s;
    for (int i : order) {
        uint8_t v = uint8_t(n + i);
        s += L"0123456789ABCDEF"[v >> 4];
        s += L"0123456789ABCDEF"[v & 15];
    }
    return s;
}
static Bytes Index(const std::string& container, uint32_t count = 1) {
    Bytes b;
    U32(b, 14);
    U32(b, count);
    Str(b, "");
    Str(b, "Crimson.Package");
    b.insert(b.end(), 12, 0);
    Str(b, "id");
    b.insert(b.end(), 8, 0);
    Str(b, container);
    Str(b, container);
    Str(b, "\"0x1\"");
    b.push_back(3);
    b.insert(b.end(), 4, 0);
    Guid(b, 0x10);
    b.insert(b.end(), 24, 0);
    return b;
}
static void Wgs(const fs::path& user, const std::string& container, const Bytes& data) {
    Write(user / "containers.index", Index(container));
    Bytes list;
    U32(list, 4);
    U32(list, 2);
    uint8_t n = 0x40;
    for (const char* name : {"blobA", "blobB"}) {
        Bytes w = Wide(name);
        w.resize(128);
        list.insert(list.end(), w.begin(), w.end());
        Guid(list, n);
        Guid(list, n);
        n = 0x80;
    }
    fs::path dir = user / GuidName(0x10);
    Write(dir / "container.3", list);
    Write(dir / GuidName(0x40), data);
    Bytes meta = {0xFF, 0xFE};
    Bytes w = Wide("Name=Ann\r\n");
    meta.insert(meta.end(), w.begin(), w.end());
    Write(dir / GuidName(0x80), meta);
}

int main() {
    fs::path root = fs::temp_directory_path() / ("cs-save-import-test-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    if (!fs::create_directory(root)) return std::printf("FAIL: no temporary folder\n"), 1;
    const std::string text = "g_money=100\r\ng_plane=2\r\n";
    const Bytes source = Save(text);

    // 1-3: a plain save folder
    fs::path src = root / "src", hdd = root / "hdd", title = hdd / "E" / "UDATA" / "4d530021";
    Write(src / "A1B2C3D4E5F6" / "CrimsonData.txt", source);
    Write(src / "A1B2C3D4E5F6" / "SaveMeta.xbx", Text("meta"));
    auto r = save_import::Import(src, hdd, kTitle, kKey);
    CHECK(r.imported == 1 && r.failed == 0);
    Bytes got = Read(title / "A1B2C3D4E5F6" / "CrimsonData.txt");
    CHECK(got.size() == source.size() && Signed(got));
    CHECK(got.size() == source.size() && std::equal(got.begin(), got.end() - 20, source.begin()));
    CHECK(Read(title / "A1B2C3D4E5F6" / "SaveMeta.xbx") == Text("meta"));
    CHECK(Read(src / "A1B2C3D4E5F6" / "CrimsonData.txt") == source);
    for (auto& e : fs::directory_iterator(hdd)) CHECK(e.path().extension() != ".tmp");
    // 4: again, and again after playing on
    r = save_import::Import(src, hdd, kTitle, kKey);
    CHECK(r.imported == 0 && r.present == 1 && r.conflicts == 0);
    Write(title / "A1B2C3D4E5F6" / "CrimsonData.txt", Save("g_money=999\r\n"));
    r = save_import::Import(src, hdd, kTitle, kKey);
    CHECK(r.present == 1 && r.conflicts == 0);
    CHECK(Read(title / "A1B2C3D4E5F6" / "CrimsonData.txt") == Save("g_money=999\r\n"));
    // 3: another save with the same folder, never imported: left alone
    fs::path other = root / "other";
    Write(other / "A1B2C3D4E5F6" / "SaveMeta.xbx", Text("meta"));
    Write(other / "A1B2C3D4E5F6" / "CrimsonData.txt", Save("g_money=5\r\n"));
    r = save_import::Import(other / "A1B2C3D4E5F6", hdd, kTitle, kKey);
    CHECK(r.conflicts == 1 && r.imported == 0);
    CHECK(Read(title / "A1B2C3D4E5F6" / "CrimsonData.txt") == Save("g_money=999\r\n"));

    // 1: a Store folder, blobs known by their content, and found under Packages
    fs::path local = root / "local";
    fs::path wgs = local / "Packages" / "Xbox360BackwardCompatibil.PrimaryCrimsonSkiesHighR_x" / "SystemAppData" / "wgs";
    Wgs(wgs / "000900000_00000000", "4d530021/0123456789AB", source);
    auto stores = save_import::FindStoreSaves(local);
    CHECK(stores.size() == 1);
    fs::path hdd2 = root / "hdd-store";
    r = save_import::Import(wgs, hdd2, kTitle, kKey);
    CHECK(r.imported == 1 && r.failed == 0);
    fs::path made = hdd2 / "E" / "UDATA" / "4d530021" / "0123456789AB";
    CHECK(Signed(Read(made / "CrimsonData.txt")) && fs::exists(made / "SaveMeta.xbx"));

    // 5: bad input imports nothing
    auto nothing = [&](const fs::path& from) {
        fs::path h = root / "hdd-bad";
        fs::remove_all(h);
        auto rep = save_import::Import(from, h, kTitle, kKey);
        CHECK(rep.imported == 0);
        CHECK(!fs::exists(h / "E" / "UDATA"));
        return rep;
    };
    fs::path bad = root / "bad1";
    Wgs(bad, "../../../evil", source);
    CHECK(nothing(bad).failed == 1);
    bad = root / "bad2";
    Write(bad / "containers.index", Index("4d530021/0123456789AB", 0xFFFFFFFF));
    CHECK(nothing(bad).failed == 1);
    Bytes cut = Index("4d530021/0123456789AB");
    for (size_t n = 0; n < cut.size(); n += 7) {
        bad = root / ("cut" + std::to_string(n));
        Write(bad / "containers.index", Bytes(cut.begin(), cut.begin() + n));
        nothing(bad);
    }
    bad = root / "bad3";
    Write(bad / "A1B2C3D4E5F6" / "SaveMeta.xbx", Text("meta"));
    Write(bad / "A1B2C3D4E5F6" / "CrimsonData.txt", Text("short"));
    CHECK(nothing(bad).failed == 1);
    bad = root / "bad4";
    Write(bad / "My save" / "CrimsonData.txt", source);
    CHECK(nothing(bad).failed == 1);
    CHECK(nothing(root / "does-not-exist").Found() == 0);
    // damaged after a good part: nothing of it is used
    bad = root / "bad5";
    Wgs(bad, "4d530021/0123456789AB", source);
    Bytes two = Index("4d530021/0123456789AB", 2);
    Write(bad / "containers.index", two);
    CHECK(nothing(bad).failed == 1);
    bad = root / "bad6";
    Wgs(bad, "4d530021/0123456789AB", source);
    Bytes list = Read(bad / GuidName(0x10) / "container.3");
    CHECK(list.size() > 40);
    list.resize(list.size() > 40 ? list.size() - 40 : 0);
    Write(bad / GuidName(0x10) / "container.3", list);
    CHECK(nothing(bad).failed == 1);
    bad = root / "bad7";
    Write(bad / "A1B2C3D4E5F6" / "SaveMeta.xbx", Text("meta"));
    Write(bad / "A1B2C3D4E5F6" / "CrimsonData.txt", Save("setting=1\r\n"));
    CHECK(nothing(bad).failed == 1);
    bad = root / "bad8";
    Write(bad / "a" / "A1B2C3D4E5F6" / "SaveMeta.xbx", Text("meta"));
    Write(bad / "b" / "A1B2C3D4E5F6" / "SaveMeta.xbx", Text("meta"));
    Write(bad / "a" / "A1B2C3D4E5F6" / "CrimsonData.txt", Save("g_a=1\r\n"));
    Write(bad / "b" / "A1B2C3D4E5F6" / "CrimsonData.txt", Save("g_a=2\r\n"));
    auto twice = save_import::Import(bad, root / "hdd-twice", kTitle, kKey);
    CHECK(twice.imported == 0 && twice.failed == 1);
    CHECK(!save_import::HasSaves(bad, kTitle));
    bad = root / "bad9";
    Wgs(bad, "4d530021/0123456789ABC", source);
    CHECK(nothing(bad).failed == 1);
    bad = root / "bad10";
    Write(bad / "A1B2C3D4E5F6" / "SaveMeta.xbx", Text("meta"));
    Write(bad / "A1B2C3D4E5F6" / "CrimsonData.txt", source);
    fs::create_directories(bad / "A1B2C3D4E5F6" / "sub");
    CHECK(nothing(bad).failed == 1);
    // copied over by hand with the other signature: signed, the original kept
    fs::path hand = root / "hdd-hand", at = hand / "E" / "UDATA" / "4d530021" / "A1B2C3D4E5F6" / "CrimsonData.txt";
    Write(at, source);
    r = save_import::Import(src / "A1B2C3D4E5F6" / "", hand, kTitle, kKey);  // and a trailing separator
    CHECK(r.imported == 1 && r.failed == 0 && Signed(Read(at)));
    CHECK(fs::exists(hand / "save-backup"));
    // deleted since: only an explicit import brings it back
    fs::remove_all(at.parent_path());
    r = save_import::Import(src, hand, kTitle, kKey, false);
    CHECK(r.present == 1 && !fs::exists(at));
    r = save_import::Import(src, hand, kTitle, kKey, true);
    CHECK(r.imported == 1 && fs::exists(at));
    // a folder name outside the code page does not stop the others
    fs::path mixed = root / "mixed";
    fs::copy(src, mixed, fs::copy_options::recursive);
    Write(mixed / L"\u5b58\u6863" / "CrimsonData.txt", source);
    r = save_import::Import(mixed, root / "hdd-mixed", kTitle, kKey);
    CHECK(r.imported == 1 && r.failed == 1);
    // no name file, or two versions of a blob
    bad = root / "bad11";
    Write(bad / "A1B2C3D4E5F6" / "CrimsonData.txt", source);
    CHECK(nothing(bad).failed == 1);
    bad = root / "bad12";
    Wgs(bad, "4d530021/0123456789AB", source);
    fs::remove(bad / GuidName(0x10) / GuidName(0x80));
    CHECK(nothing(bad).failed == 1);
    // names as the Store writes them: a literal "00" after each
    fs::path suffixed = root / "suffixed";
    Wgs(suffixed, "4d530021/0123456789AB00", source);
    r = save_import::Import(suffixed, root / "hdd-suffixed", kTitle, kKey);
    CHECK(r.imported == 1 && r.failed == 0);
    CHECK(fs::exists(root / "hdd-suffixed" / "E" / "UDATA" / "4d530021" / "0123456789AB" / "CrimsonData.txt"));
    CHECK(save_import::HasSaves(src, kTitle) && !save_import::HasSaves(root / "bad7", kTitle));

    fs::remove_all(root);
    std::printf(g_failed ? "%d check(s) failed\n" : "all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
