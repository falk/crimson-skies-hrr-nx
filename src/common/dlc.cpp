#include "dlc.h"

#include "file_tools.h"
#ifdef _WIN32
#include "xbe_merge.h"
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <chrono>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>

#include "app/app.h"
#include "core/log.h"
#include "data_root.h"
#include "kernel/crypto.h"
#include "miniz.h"

#ifdef _WIN32
extern const char* const kTitleUpdateList[];  // config/title_update.txt in pieces, written by CMake; null ends it
#endif

namespace fs = std::filesystem;

namespace dlc {

bool g_on = false;
static fs::path g_update_copy;  // empty: the update as imported

namespace {

using file_tools::ReadFile;
using file_tools::U32;
using Bytes = std::vector<uint8_t>;

constexpr uint32_t kTitle = 0x4D530021;
constexpr char kMeta[] = "contentmeta.xbx";
constexpr char kUpdateData[] = "autoupdate.zip";
constexpr char kUpdateProgram[] = "default.xbe";
constexpr char kCopyDone[] = "done.txt";  // in g_update_copy
constexpr size_t kMaxFile = 64u << 20;   // the biggest pack file is 25 MB
constexpr size_t kMaxMeta = 1u << 20;
constexpr uint64_t kMaxTotal = 512u << 20;  // read in one import: the whole set is 88 MB
constexpr size_t kMaxFiles = 50000;      // in the folder or zip the player picks
constexpr int kMaxDepth = 8;

enum class Kind { Plane, Map, Modes };
// Only the downloads as they were published are taken. A player's copy may come from anywhere, and the list inside it proves
// nothing about where it came from, so the SHA-1 of each list is known here; the list has the SHA-1 of every file. The
// signature in front of it is not part of that, as each console makes its own.
struct Pack {
    uint64_t id;
    Kind kind;
    const char* name;
    const char* list;
};
// 4D530021:01000102 and 01000103 are the Japanese editions of the Fury and Caverns; they are left out
constexpr Pack kPacks[] = {
    {0x4D53002101000001, Kind::Plane, "Firebrand", "207e83648799daf45afa941ecc627a9f09144397"},
    {0x4D53002101000002, Kind::Plane, "Fury", "1cdc30fec73a9f722808736b87b436a4b94771b9"},
    {0x4D53002101000003, Kind::Map, "Caverns", "92dba6ab0785ee957d358e4f1ec124a847e0b8c0"},
    {0x4D53002101000004, Kind::Modes, "Chicken Pox and Gun Heist", "60644a641611cfc03c710716f529a1577be5eff8"},
    {0x4D53002101000005, Kind::Plane, "Vampire", "171ee55438b491f3fbaad3c1e9e121b0ca845b18"},
    {0x4D53002101000006, Kind::Plane, "Hellhound", "5abc087dfef1da99f4227f11fe98cd3d774cebc5"},
    {0x4D53002101000007, Kind::Map, "Lost Plateau", "20496e348486e1b28ff8fda97597ae1b417f02e6"},
    {0x4D53002101000008, Kind::Map, "Badlands", "3c4467ee5d9534e80d85c536c956a4183f61a06f"}};
constexpr char kUpdateList[] = "dfc1aca5c72961a7cc22778481e06eb0edaef7fb";          // the USA (NTSC) title update
constexpr char kEuropeanUpdateList[] = "8df411af3ca61b49a09ebe6ee0ac05c92061daf1";  // the same data, another program

std::string Hex(uint64_t v) {
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}

std::string Utf8(const fs::path& p) {
    std::u8string u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

std::string Lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

fs::path Store() { return DataRoot() / "dlc" / "installed"; }
fs::path HardDisk() { return HddFolder() / "E" / "TDATA" / "4d530021"; }

// beside its final name first, so a stopped run leaves no half file under it
bool WriteFile(const fs::path& path, const Bytes& data) {
    fs::path temp = path;
    temp += ".tmp";
    {
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        if (!f.flush()) return false;
    }
#ifdef _WIN32
    return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    std::error_code ec;
    fs::rename(temp, path, ec);
    return !ec;
#endif
}

// ---- contentmeta.xbx: a signature, "XCSF", the size of the signed part at 0x18, the title at 0x24, the pack's id at 0x28,
// then two parts (offset, size, SHA-1) at 0x34 and 0x50: the names shown, and the list of files with their SHA-1s
//
// the list: the number of files, 0, the offset of the names (all u32), a SHA-1 for each file, then for each name: 4 bytes,
// u16 1, u16 length, u32 size, u32 0, u32 size, u16 which SHA-1, the name, filled up to 4 bytes

constexpr size_t kSignature = 20, kSigned = 0x88, kFileList = 0x50;
using Sha1 = std::array<uint8_t, 20>;

struct Meta {
    Bytes b;
    uint64_t id = 0;  // 0 in the title update
    std::string list;  // the SHA-1 of the list of files, in hex
    struct File {
        uint32_t size = 0;
        Sha1 sha1{};
    };
    std::map<std::string, File> files;  // by name, in lower case

    bool Parse() {
        if (b.size() < kSigned || b.size() > kMaxMeta || std::memcmp(b.data() + kSignature, "XCSF", 4)) return false;
        if (U32(b, 0x24) != kTitle) return false;
        id = uint64_t(U32(b, 0x2C)) << 32 | U32(b, 0x28);
        uint32_t at = U32(b, kFileList), size = U32(b, kFileList + 4);
        if (size < 4 || at > b.size() || size > b.size() - at) return false;
        uint8_t digest[20];
        Digest(b.data() + at, size, digest);
        if (std::memcmp(digest, b.data() + kFileList + 8, sizeof digest)) return false;
        const Bytes part(b.begin() + at, b.begin() + at + size);
        list = app::Sha1(part);
        const uint32_t count = U32(part, 0);
        size_t entry = U32(part, 8);
        if (!count || count >= 64 || entry != 12 + sizeof(Sha1) * count) return false;
        files.clear();
        for (uint32_t i = 0; i < count; i++) {
            const size_t length = U32(part, entry + 4) >> 16, which = U32(part, entry + 20) & 0xFFFF;
            if (entry + 22 + length > part.size() || which >= count) return false;
            const auto name = part.begin() + std::ptrdiff_t(entry + 22);
            File& file = files[Lower(std::string(name, name + std::ptrdiff_t(length)))];
            file.size = U32(part, entry + 8);
            std::copy_n(part.begin() + std::ptrdiff_t(12 + sizeof(Sha1) * which), sizeof(Sha1), file.sha1.begin());
            entry = (entry + 22 + length + 3) & ~size_t(3);
        }
        return files.size() == count;
    }
    static void Digest(const uint8_t* p, size_t n, uint8_t out[20]) {
        alignas(8) uint8_t ctx[128];
        crypto::ShaInit(ctx);
        crypto::ShaUpdate(ctx, p, n);
        crypto::ShaFinal(ctx, out);
    }
    // is this the file that the list has under this name
    bool Lists(const std::string& name, const Bytes& file) const {
        auto it = files.find(name);
        if (it == files.end() || it->second.size != file.size()) return false;
        Sha1 digest;
        Digest(file.data(), file.size(), digest.data());
        return it->second.sha1 == digest;
    }
    // what a console does when it saves a download: HMAC-SHA1 with a key made from its hard disk key and the title.
    // The port's hard disk key (kernel export XboxHDKey) is all zeros
    void Sign() {
        const uint8_t disk_key[16] = {};
        uint8_t title[4], key[20], sig[20];
        std::memcpy(title, &kTitle, 4);
        crypto::Hmac(disk_key, sizeof disk_key, title, sizeof title, nullptr, 0, key);
        size_t end = std::clamp<size_t>(U32(b, 0x18), kSignature + 4, kSigned);
        crypto::Hmac(key, sizeof key, b.data() + kSignature, end - kSignature, nullptr, 0, sig);
        std::memcpy(b.data(), sig, sizeof sig);
    }
};

// signed as Sign does it
bool Signed(const fs::path& path) {
    Meta m;
    if (!ReadFile(path, m.b) || !m.Parse()) return false;
    Bytes before = m.b;
    m.Sign();
    return m.b == before;
}

// ---- where the player's copy comes from: a folder or a zip, both seen as folders of files

struct Entry {
    std::string name;  // lower case, no folder
    uint64_t size;
    std::function<bool(Bytes&)> read;
};
using Folders = std::map<std::string, std::vector<Entry>>;

bool ListFolder(const fs::path& root, Folders& out) {
    std::error_code ec;
    size_t n = 0;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (++n > kMaxFiles) return false;
        if (it.depth() >= kMaxDepth) it.disable_recursion_pending();
        std::error_code one;
        if (!it->is_regular_file(one)) continue;
        const uint64_t size = it->file_size(one);
        if (one || size > kMaxFile) continue;
        fs::path p = it->path();
        out[Utf8(p.parent_path())].push_back({Lower(Utf8(p.filename())), size, [p](Bytes& b) { return ReadFile(p, b); }});
    }
    return !ec;
}

struct Zip {
    mz_zip_archive z{};
    FILE* f = nullptr;
    bool open = false;
    bool Open(const fs::path& path) {
#ifdef _WIN32
        if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return false;
#else
        if (!(f = std::fopen(path.c_str(), "rb"))) return false;
#endif
        return open = mz_zip_reader_init_cfile(&z, f, 0, 0);
    }
    ~Zip() {
        if (open) mz_zip_reader_end(&z);
        if (f) std::fclose(f);
    }
};

bool ListZip(Zip& zip, Folders& out) {
    mz_uint n = mz_zip_reader_get_num_files(&zip.z);
    if (n > kMaxFiles) return false;
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat s;
        if (!mz_zip_reader_file_stat(&zip.z, i, &s) || s.m_is_directory || !s.m_is_supported || s.m_uncomp_size > kMaxFile) continue;
        std::string name = s.m_filename;
        std::replace(name.begin(), name.end(), '\\', '/');
        size_t slash = name.rfind('/');
        size_t size = size_t(s.m_uncomp_size);
        out[slash == name.npos ? "" : name.substr(0, slash)].push_back(
            {Lower(slash == name.npos ? name : name.substr(slash + 1)), size, [&zip, i, size](Bytes& b) {
                 b.resize(size);
                 return mz_zip_reader_extract_to_mem(&zip.z, i, b.data(), b.size(), 0) != 0;
             }});
    }
    return true;
}

// the files a contentmeta.xbx lists, from its own folder
struct Download {
    Meta meta;
    std::map<std::string, Bytes> files;
};

// a name that is only a name: it comes from a zip or a folder and becomes a file of ours
bool PlainName(const std::string& s) {
    return !s.empty() && s.size() < 64 && s[0] != '.' &&
           std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-'; });
}

const Pack* PackOf(const Meta& meta) {
    for (const Pack& p : kPacks)
        if (p.id == meta.id) return &p;
    return nullptr;
}

bool IsUpdate(const Meta& meta) { return !meta.id && meta.files.count(kUpdateProgram) && meta.files.count(kUpdateData); }

// of an unknown one only the list is read. left: how much may still be read in this import
enum class Found { Nothing, Unknown, Damaged, Whole, TooMuch };
Found ReadDownload(const std::vector<Entry>& folder, Download& d, uint64_t& left) {
    auto read = [&](const Entry& e, uint64_t size, Bytes& b) {
        if (e.size > size) return false;
        const bool fits = e.size <= left;
        left -= fits ? e.size : left;
        return fits && e.read(b);
    };
    auto meta = std::find_if(folder.begin(), folder.end(), [](const Entry& e) { return e.name == kMeta; });
    if (meta == folder.end() || !read(*meta, kMaxMeta, d.meta.b) || !d.meta.Parse()) return Found::Nothing;
    const Pack* pack = PackOf(d.meta);
    if (!pack && !IsUpdate(d.meta)) return Found::Nothing;
    if (d.meta.list != (pack ? pack->list : kUpdateList)) return Found::Unknown;
    for (const Entry& e : folder) {
        Bytes b;
        auto listed = d.meta.files.find(e.name);
        if (listed == d.meta.files.end() || d.files.count(e.name) || !PlainName(e.name)) continue;
        if (e.size == listed->second.size && read(e, kMaxFile, b) && d.meta.Lists(e.name, b)) d.files[e.name] = std::move(b);
    }
    return d.files.size() == d.meta.files.size() ? Found::Whole : left ? Found::Damaged : Found::TooMuch;
}

#ifdef _WIN32
std::string UpdateList() {
    std::string s;
    for (const char* const* p = kTitleUpdateList; *p; p++) s += *p;
    return s;
}
#endif

fs::path With(fs::path path, const char* end) { return path += end; }

// One import at a time into this dlc folder, also when the game runs twice: both would write to the same names
#ifndef _WIN32
class Lock {
public:
    explicit Lock(int wait_ms) {
        std::error_code ec;
        fs::create_directories(DataRoot(), ec);
        fd_ = open((DataRoot() / "dlc.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
        while (fd_ >= 0 && !(held_ = flock(fd_, LOCK_EX | LOCK_NB) == 0) && std::chrono::steady_clock::now() < end)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ~Lock() {
        if (fd_ >= 0) close(fd_);  // also lets go of the lock
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    explicit operator bool() const { return held_; }

private:
    int fd_ = -1;
    bool held_ = false;
};
#else
class Lock {
public:
    explicit Lock(DWORD wait_ms) {
        std::wstring folder = Store().wstring();
        CharLowerBuffW(folder.data(), DWORD(folder.size()));
        const auto* bytes = reinterpret_cast<const uint8_t*>(folder.data());
        const std::string name = "Local\\CrimsonSkiesDlc-" + app::Sha1(Bytes(bytes, bytes + folder.size() * sizeof(wchar_t)));
        mutex_ = CreateMutexA(nullptr, FALSE, name.c_str());
        const DWORD got = mutex_ ? WaitForSingleObject(mutex_, wait_ms) : WAIT_FAILED;
        held_ = got == WAIT_OBJECT_0 || got == WAIT_ABANDONED;  // abandoned: the other one was stopped, Recover puts it right
    }
    ~Lock() {
        if (held_) ReleaseMutex(mutex_);
        if (mutex_) CloseHandle(mutex_);
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    explicit operator bool() const { return held_; }

private:
    HANDLE mutex_ = nullptr;
    bool held_ = false;
};
#endif

// Written beside the one that is there, which is replaced only when the new one is whole
bool SaveDownload(const fs::path& dir, Download& d) {
    const fs::path fresh = With(dir, ".new"), old = With(dir, ".old");
    std::error_code ec;
    fs::remove_all(fresh, ec);
    fs::create_directories(fresh, ec);
    bool good = !ec;
    for (auto& [name, data] : d.files) good = good && WriteFile(fresh / name, data);
    d.meta.Sign();
    good = good && WriteFile(fresh / kMeta, d.meta.b);
    if (good) {
        fs::remove_all(old, ec);
        const bool had = fs::exists(dir, ec);
        if (had) fs::rename(dir, old, ec);
        if (!ec) {
            fs::rename(fresh, dir, ec);
            std::error_code back;
            if (ec && had) fs::rename(old, dir, back);
        }
        good = !ec;
    }
    fs::remove_all(good ? old : fresh, ec);
    return good;
}

// a run that was stopped between SaveDownload's two renames
void Recover() {
    auto one = [](const fs::path& dir) {
        std::error_code ec;
        if (!fs::exists(dir, ec) && fs::exists(With(dir, ".old"), ec)) fs::rename(With(dir, ".old"), dir, ec);
    };
    for (const Pack& p : kPacks) one(Store() / "c" / Hex(p.id));
    one(Store() / "u");
}

bool HasPack(const Pack& p) {
    std::error_code ec;
    return fs::is_regular_file(Store() / "c" / Hex(p.id) / kMeta, ec);
}
bool HasUpdate() {
    std::error_code ec;
    for (const char* name : {kMeta, kUpdateProgram, kUpdateData})
        if (!fs::is_regular_file(Store() / "u" / name, ec)) return false;
    return true;
}

// a .zip the player put in the dlc folder, else the folder itself
fs::path InDlcFolder() {
    fs::path dir = DataRoot() / "dlc";
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec))
        if (Lower(Utf8(e.path().extension())) == ".zip") return e.path();
    return dir;
}

// a contentmeta.xbx stands for all the downloads beside its own: <folder>\$c\<pack>\contentmeta.xbx, <folder>\$u\...,
// <folder>\<pack>\..., or any folder beside a $c; anywhere else only for its own folder
fs::path DownloadsAround(const fs::path& meta) {
    const fs::path folder = meta.parent_path();
    auto called = [](const fs::path& p, std::string_view a, std::string_view b) {
        const std::string name = Lower(Utf8(p.filename()));
        return name == a || name == b;
    };
    const std::string pack = Lower(Utf8(folder.filename()));
    const bool id = pack.size() == 16 && pack.find_first_not_of("0123456789abcdef") == pack.npos;
    std::error_code ec;
    if (!id) {
        const fs::path around = folder.parent_path();
        const bool beside = fs::is_directory(around / "$c", ec) || fs::is_directory(around / "c", ec);
        return beside || called(folder, "$u", "u") ? around : folder;
    }
    return called(folder.parent_path(), "$c", "c") ? folder.parent_path().parent_path() : folder.parent_path();
}

// ---- the emulated hard disk

// a whole argument, not a piece of a path; its value after '='
std::optional<fs::path> Argument(const wchar_t* flag) {
#ifndef _WIN32
    (void)flag;  // elsewhere the game's own parser sets the options (runtime/linux/main_linux.cpp)
    return std::nullopt;
#else
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::optional<fs::path> found;
    for (int i = 1; argv && i < argc; i++) {
        std::wstring a = argv[i], f = flag;
        if (a == f) found = i + 1 < argc && std::wstring_view(argv[i + 1]).substr(0, 2) != L"--" ? fs::path(argv[i + 1]) : fs::path();
        else if (a.rfind(f + L"=", 0) == 0) found = fs::path(a.substr(f.size() + 1));
    }
    if (argv) LocalFree(argv);
    return found;
#endif
}

// the files of a folder that go onto the hard disk, all there and as its contentmeta.xbx lists them. The game never reads the
// programs: the update's is merged in by the port. quick: by size alone
bool Whole(const fs::path& dir, Meta& meta, bool quick = false) {
    if (!ReadFile(dir / kMeta, meta.b) || !meta.Parse()) return false;
    for (auto& [name, file] : meta.files) {
        Bytes b;
        std::error_code ec;
        if (name.ends_with(".xbe")) continue;
        if (!PlainName(name) || fs::file_size(dir / name, ec) != file.size || ec) return false;
        if (!quick && (!ReadFile(dir / name, b) || !meta.Lists(name, b))) return false;
    }
    return true;
}

// Each file as a second name of the stored one where the drive can do that, else a copy. Every file is checked first, those
// already there or the stored ones. False when the folder does not have them all; without its contentmeta.xbx the game skips it
// and the next start tries again
bool Place(const fs::path& from, const fs::path& to, const std::string& list) {
    // the game starts again for each mission: those files were read and checked when the player started it
    static const bool again = Argument(L"--relaunched").has_value();
    Meta there, meta;
    Bytes stored;
    const bool good = Signed(from / kMeta);  // else the game would not take it
    if (good && ReadFile(from / kMeta, stored) && Whole(to, there, again) && there.b == stored && there.list == list) return true;
    std::error_code ec;
    fs::remove(to / kMeta, ec);
    if (!good || !Whole(from, meta) || meta.list != list) {
        LOGE("dlc: %s is damaged: import the DLC again", Utf8(from).c_str());
        return false;
    }
    fs::create_directories(to, ec);
    std::vector<fs::path> names;
    for (auto& [name, file] : meta.files)
        if (!name.ends_with(".xbe")) names.push_back(name);
    names.push_back(kMeta);  // last: the game skips a pack without it
    for (const fs::path& name : names) {
        std::error_code failed;
        fs::remove(to / name, failed);
        fs::create_hard_link(from / name, to / name, failed);
        if (failed) fs::copy_file(from / name, to / name, fs::copy_options::overwrite_existing, failed);
        if (failed) {
            LOGE("dlc: %s could not be written: %s", Utf8(to / name).c_str(), failed.message().c_str());
            return false;
        }
    }
    return true;
}

// what Place put there: the files that its contentmeta.xbx lists (else the stored one's), and the folder when that leaves it
// empty. False when some of it is still there
bool TakeAway(const fs::path& from, const fs::path& to) {
    Meta meta;
    std::error_code ec;
    bool gone = true;
    if ((ReadFile(to / kMeta, meta.b) && meta.Parse()) || (ReadFile(from / kMeta, meta.b) && meta.Parse()))
        for (auto& [name, file] : meta.files)
            if (PlainName(name) && !name.ends_with(".xbe")) fs::remove(to / name, ec), gone = gone && !ec;
    fs::remove(to / kMeta, ec);
    gone = gone && !ec;
    fs::remove(to, ec);
    return gone;
}

std::string FileSha1(const fs::path& path) {
    Bytes b;
    return ReadFile(path, b) ? app::Sha1(b) : std::string();
}

// ---- What Place put on the hard disk is noted there: the SHA-1 of its contentmeta.xbx, for a pack behind its id. So it can be
// taken away again, also after the dlc folder was deleted, and what the player put there by hand is never replaced or removed

fs::path UpdateNote() { return HddFolder() / "dlc-update.txt"; }
fs::path PacksNote() { return HddFolder() / "dlc-packs.txt"; }

std::string ReadNote(const fs::path& note) {
    Bytes b;
    ReadFile(note, b);
    return {b.begin(), b.end()};
}

// written before the files: a run stopped in between leaves nothing that is not known as ours
bool WriteNote(const fs::path& note, const std::string& text) {
    std::error_code ec;
    if (text.empty()) return fs::remove(note, ec), !ec;
    if (ReadNote(note) == text) return true;
    fs::create_directories(HddFolder(), ec);
    return WriteFile(note, Bytes(text.begin(), text.end()));
}

// is a folder on the hard disk ours: noted, a second name of the stored files, or not there at all
bool Ours(const fs::path& from, const fs::path& to, const std::string& id, const std::string& noted) {
    std::error_code ec;
    if (!fs::exists(to, ec) || fs::is_empty(to, ec)) return true;
    const std::string there = FileSha1(to / kMeta);
    if (there.empty()) return !noted.empty() && noted.find(id) != noted.npos;  // stopped half way
    return noted.find(id + there) != noted.npos || (fs::equivalent(from / kMeta, to / kMeta, ec) && !ec);
}

bool UpdateIsOurs() { return Ours(Store() / "u", HardDisk() / "$u", "", ReadNote(UpdateNote())); }

// done.txt, three lines: the imported contentmeta.xbx the copy was made from, and the copy's two files
bool CopyFits(const fs::path& copy) {
    Bytes done;
    if (!ReadFile(copy / kCopyDone, done)) {
        LOGR("dlc: no finished copy of the title update's data in %s", Utf8(copy).c_str());
        return false;
    }
    std::string want = "update " + FileSha1(Store() / "u" / kMeta) + "\n" + kMeta + " " + FileSha1(copy / kMeta) + "\n" +
                       kUpdateData + " " + FileSha1(copy / kUpdateData) + "\n";
    if (std::string(done.begin(), done.end()) == want && Signed(copy / kMeta)) return true;
    LOGR("dlc: the copy of the title update's data in %s does not match", Utf8(copy).c_str());
    return false;
}

void TakeUpdateAway() {
    if (!UpdateIsOurs() || TakeAway(Store() / "u", HardDisk() / "$u")) WriteNote(UpdateNote(), "");
}

// is the update's data on the hard disk, as the merged program needs it
bool PlaceUpdate() {
    const fs::path from = g_update_copy.empty() ? Store() / "u" : g_update_copy, to = HardDisk() / "$u";
    Meta meta;
    if (!UpdateIsOurs()) {
        const bool good = Whole(to, meta) && meta.list == kUpdateList && Signed(to / kMeta);
        LOGR("dlc: the title update's data on the hard disk was not put there by the port and stays%s", good ? "" : ", but it is not usable");
        return good;
    }
    const std::string sha1 = FileSha1(from / kMeta);
    if (sha1 != FileSha1(to / kMeta) && !TakeAway(from, to)) return false;
    // a copy was checked by UseUpdateCopy, and has a list of its own
    if (!g_update_copy.empty() && !(ReadFile(from / kMeta, meta.b) && meta.Parse())) return false;
    if (!WriteNote(UpdateNote(), sha1) || !Place(from, to, g_update_copy.empty() ? kUpdateList : meta.list)) return false;
    LOGR("dlc: the title update's data is %s", g_update_copy.empty() ? "as imported" : "the changed copy");
    return true;
}

void PlacePacks(bool on) {
    const std::string before = ReadNote(PacksNote());
    std::string note;
    std::vector<const Pack*> put, take;
    for (const Pack& p : kPacks) {
        const fs::path from = Store() / "c" / Hex(p.id), to = HardDisk() / "$C" / Hex(p.id);
        const bool wanted = on && HasPack(p);
        if (!Ours(from, to, Hex(p.id) + " ", before)) {
            if (wanted) LOGR("dlc: %s on the hard disk was not put there by the port and stays", p.name);
            continue;
        }
        if (wanted) note += Hex(p.id) + " " + FileSha1(from / kMeta) + "\n";
        (wanted ? put : take).push_back(&p);
    }
    // the old lines stay until what they name is gone
    if (on && note != before && !WriteNote(PacksNote(), note + before)) return;
    for (const Pack* p : put) Place(Store() / "c" / Hex(p->id), HardDisk() / "$C" / Hex(p->id), p->list);
    for (const Pack* p : take) {
        const std::string id = Hex(p->id) + " ";
        if (TakeAway(Store() / "c" / Hex(p->id), HardDisk() / "$C" / Hex(p->id))) continue;
        for (size_t at = before.find(id); at != before.npos; at = before.find(id, at + 1)) note += before.substr(at, before.find('\n', at) + 1 - at);
    }
    WriteNote(PacksNote(), note);
}

std::mutex g_mu;  // g_result
std::optional<Result> g_result;
std::atomic<bool> g_running{false};
std::thread g_thread;

std::string Count(int n, const char* one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "s"); }

}  // namespace

// as the runtime names it (sdk runtime/app/main.cpp)
fs::path HddFolder() {
    int n = app::Instance();
    return DataRoot() / (n > 1 ? "hdd" + std::to_string(n) : std::string("hdd"));
}

std::string Installed::Text() const {
    std::string s;
    auto add = [&](const std::string& t) { s += (s.empty() ? "" : ", ") + t; };
    if (planes) add(Count(planes, "plane"));
    if (maps) add(Count(maps, "map"));
    if (modes) add("2 modes");
    if (s.empty() && update) add("the title update");
    if (!update && s.size()) add("no title update");
    return s;
}

Installed Check() {
    Installed r;
    for (const Pack& p : kPacks) {
        if (!HasPack(p)) continue;
        if (p.kind == Kind::Plane) r.planes++;
        else if (p.kind == Kind::Map) r.maps++;
        else r.modes = true;
    }
    r.update = HasUpdate();
    return r;
}

Result Import(const fs::path& given) {
    const Lock lock(60'000);
    if (!lock) return {false, "Another import into this folder is still running. Try again when it is done."};
    Recover();
    std::error_code ec;
    fs::path source = given;
    if (fs::is_regular_file(source, ec) && Lower(Utf8(source.filename())) == kMeta) source = DownloadsAround(source);
    Folders folders;
    Zip zip;
    // a zip's own list is read whole when it is opened, so the limit comes first
    if (fs::is_regular_file(source, ec) && fs::file_size(source, ec) > kMaxTotal)
        return {false, "That file is far larger than the DLC. Choose the DLC's own folder or .zip."};
    bool listed = fs::is_directory(source, ec) ? ListFolder(source, folders) : zip.Open(source) && ListZip(zip, folders);
    if (!listed) return {false, "That is not a folder or .zip this can read (or it holds too many files)."};

    std::vector<std::string> saved;
    bool european = false;
    std::string damaged, unknown;
    uint64_t left = kMaxTotal;
    for (auto& [dir, files] : folders) {
        Download d;
        const Found found = ReadDownload(files, d, left);
        if (!left) break;
        if (found == Found::Nothing) continue;
        const Pack* pack = PackOf(d.meta);
        const std::string name = pack ? pack->name : "the title update";
        LOGR("dlc: %s in %s: %s, list %s", name.c_str(), dir.c_str(),
             found == Found::Whole ? "whole" : found == Found::Damaged ? "damaged" : "not a known version", d.meta.list.c_str());
        if (found == Found::Unknown && d.meta.list == kEuropeanUpdateList) {
            european = true;
            continue;
        }
        if (found != Found::Whole) {
            std::string& names = found == Found::Damaged ? damaged : unknown;
            names += (names.empty() ? "" : ", ") + name;
            continue;
        }
        if (std::find(saved.begin(), saved.end(), name) != saved.end()) continue;
        if (!pack) d.files.erase("downloader.xbe");  // the console's update screen
        if (!SaveDownload(pack ? Store() / "c" / Hex(pack->id) : Store() / "u", d))
            return {false, "The DLC could not be saved in the dlc folder: check the free space and that the folder can be written to. "
                           "What was imported before is kept."};
        saved.push_back(name);
    }
    const bool update = std::find(saved.begin(), saved.end(), "the title update") != saved.end();
    LOGR("dlc: %d packs and %s title update from %s", int(saved.size()) - update, update ? "the" : "no", Utf8(source).c_str());
    if (saved.empty()) {
        if (!left) return {false, "There is far more in it than the DLC. Choose the DLC's own folder or .zip."};
        if (!damaged.empty()) return {false, "The files are damaged or incomplete: " + damaged + "."};
        if (!unknown.empty()) return {false, "Not the files as they were published, so not imported: " + unknown + "."};
        return {false, european ? "Only the European title update was found. The USA (NTSC) one is needed."
                                : "No Crimson Skies DLC was found there."};
    }
    Installed now = Check();
    std::string text = "Imported: " + now.Text() + ".";
    if (!damaged.empty()) text += " Damaged and left out: " + damaged + ".";
    if (!unknown.empty()) text += " Left out, not as published: " + unknown + ".";
#ifdef _WIN32
    if (!now.update) text += " Without the USA title update only the maps can be played.";
#else
    // the title update is not merged into the game's program here, and there is one controller port, so no split screen
    if (now.planes) text += " The planes fly in the story with Campaign planes on.";
    if (now.maps || now.modes) text += " The maps and modes are for more than one player, which this version does not have yet.";
#endif
    return {true, text};
}

Result ImportGiven() {
    fs::path source = Argument(L"--import-dlc").value_or(fs::path());
    if (source.empty()) source = Argument(L"--dlc-files").value_or(fs::path());
    if (source.empty()) source = InDlcFolder();
    if (std::error_code ec; !fs::exists(source, ec))
        return {false, "No downloaded content was found. Choose its .zip, or put it in the folder dlc beside the game."};
    return Import(source);
}

Plane ReadPlane(const char* plane, Bytes& zip) {
    for (const Pack& p : kPacks) {
        if (p.kind != Kind::Plane || std::strcmp(p.name, plane) || !HasPack(p)) continue;
        Meta meta;
        fs::path dir = Store() / "c" / Hex(p.id);
        const std::string name = "content_pf_" + Lower(plane) + ".zip";
        bool whole = ReadFile(dir / kMeta, meta.b) && meta.Parse() && meta.list == p.list && ReadFile(dir / name, zip) && meta.Lists(name, zip);
        if (!whole) zip.clear();
        return whole ? Plane::Whole : Plane::Damaged;
    }
    return Plane::Missing;
}

bool ReadUpdate(Bytes& zip, Bytes& meta) {
    Meta m;
    if (!HasUpdate() || !ReadFile(Store() / "u" / kMeta, m.b) || !m.Parse() || m.list != kUpdateList ||
        !ReadFile(Store() / "u" / kUpdateData, zip) ||
        !m.Lists(kUpdateData, zip))
        return false;
    meta = m.b;
    return true;
}

bool Relist(Bytes& meta, const Bytes& old_file, const Bytes& new_file) {
    Meta m;
    m.b = meta;
    if (!m.Parse()) return false;
    uint8_t was[20], now[20];
    Meta::Digest(old_file.data(), old_file.size(), was);
    Meta::Digest(new_file.data(), new_file.size(), now);
    uint32_t at = U32(m.b, kFileList), size = U32(m.b, kFileList + 4);
    auto from = m.b.begin() + at, to = from + size;
    auto digest = std::search(from, to, std::begin(was), std::end(was));
    if (digest == to) return false;
    std::copy(std::begin(now), std::end(now), digest);
    const uint32_t was_size = uint32_t(old_file.size()), now_size = uint32_t(new_file.size());
    for (uint32_t i = at; i + 4 <= at + size; i++)  // the size, listed twice
        if (U32(m.b, i) == was_size) std::memcpy(&m.b[i], &now_size, 4), i += 3;
    Meta::Digest(m.b.data() + at, size, &m.b[kFileList + 8]);
    m.Sign();
    meta = m.b;
    return true;
}

bool On() {
    static const bool on = Argument(L"--no-dlc") ? false : Argument(L"--dlc") ? true : g_on;
    return on;
}

bool HasArgument(const wchar_t* flag) { return Argument(flag).has_value(); }

bool Wanted() { return HasArgument(L"--import-dlc"); }

#ifdef _WIN32
int Run() {
    std::freopen("NUL", "w", stderr);  // the log also writes to stderr: the output is only our own lines
    std::printf("progress 0.000 Importing the DLC\n");
    std::fflush(stdout);
    Result r;
    try {
        r = ImportGiven();
    } catch (const std::exception& e) {
        r.message = std::string("The import stopped unexpectedly: ") + e.what();
    }
    if (r.ok) {
        g_on = true;
        app::Save();
    }
    std::printf("progress 1.000 %s%s\n", r.ok ? "" : "Failed: ", r.message.c_str());
    return r.ok ? 0 : 1;
}
#endif

bool g_merged = false;  // the game's program has the title update in it

void Program(Bytes& xbe) {
    g_merged = false;
    if (const Lock lock(10'000); lock) Recover();
#ifndef _WIN32
    (void)xbe;  // the game's code is translated before the game starts: nothing can be merged into it here
#else
    if (!On() || !HasUpdate()) return;
    Meta meta;
    Bytes update, merged;
    if (!Whole(Store() / "u", meta) || meta.list != kUpdateList || !ReadFile(Store() / "u" / kUpdateProgram, update) ||
        !meta.Lists(kUpdateProgram, update)) {
        LOGE("dlc: the imported title update is damaged and is left out: import the DLC again");
        return;
    }
    std::string sha1;  // of the last one asked for, the result
    std::string error = xbe_merge::Apply(UpdateList(), xbe, update, [&](const Bytes& b) { return sha1 = app::Sha1(b); }, merged);
    if (!error.empty()) {
        LOGE("dlc: %s", error.c_str());
        return;
    }
    xbe = std::move(merged);
    g_merged = true;
    LOGR("dlc: the title update is merged into the game's program, sha1 %s", sha1.c_str());
#endif
}

bool Merged() { return g_merged; }

bool UseUpdateCopy(const fs::path& copy) {
    g_update_copy.clear();
    if (copy.empty() || !UpdateIsOurs() || !CopyFits(copy)) return false;
    g_update_copy = copy;
    return true;
}

bool Prepare() {
    bool good = true;
    try {
        const bool on = On();
        // the update's data asks for its program, and the other way round
        if (g_merged) good = PlaceUpdate();
        if (!g_merged || !good) TakeUpdateAway();
        PlacePacks(on);
        if (std::error_code ec; fs::is_directory(Store(), ec)) LOGR("dlc: %s (%s)", on ? "on" : "off", Check().Text().c_str());
    } catch (const std::exception& e) {
        LOGE("dlc: %s", e.what());
        good = !g_merged;
    }
    if (!good) LOGE("dlc: the title update is left out, its data is not on the hard disk");
    return good;
}

bool Start(const fs::path& source) {
    if (g_running.exchange(true)) return false;
    if (g_thread.joinable()) g_thread.join();
    try {
        g_thread = std::thread([source] {
            Result r;
            try {
                r = Import(source);
            } catch (const std::exception& e) {
                r.message = std::string("The import stopped unexpectedly: ") + e.what();
            }
            {
                std::lock_guard<std::mutex> lock(g_mu);
                g_result = r;
            }
            g_running = false;
        });
    } catch (const std::exception&) {
        g_running = false;
        return false;
    }
    return true;
}

bool Running() { return g_running; }

bool TakeDone(Result& result) {
    if (g_running) return false;
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_result) return false;
    result = *g_result;
    g_result.reset();
    return true;
}

void Shutdown() {
    if (g_thread.joinable()) g_thread.join();
}

}  // namespace dlc
