// Xbox Store version import: see store_import.h for the format and the design.
#include "store_import.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bcrypt.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

namespace fs = std::filesystem;

namespace store_import {

namespace {

constexpr uint32_t kBlock = 4096;
constexpr uint32_t kPerGroup = 204;      // data blocks per sub-table
constexpr uint32_t kGroupsPerFile = 203;  // groups per data file
constexpr uint64_t kDataPerFile = uint64_t(kGroupsPerFile) * kPerGroup;  // data blocks in a full file
constexpr uint32_t kGroupBlocks = kPerGroup + 1;                         // sub-table + data blocks
constexpr uint64_t kFullFile = (1 + uint64_t(kGroupsPerFile) * kGroupBlocks) * kBlock;
constexpr uint32_t kHeaderSize = 0x3AD;
constexpr uint32_t kTitleId = 0x4D530021;
constexpr uint64_t kPrefix = 0x10000;  // the xiso's video partition stand-in: the volume starts at disc sector 32
constexpr uint32_t kSector = 2048;
constexpr char kMagic[] = "MICROSOFT*XBOX*MEDIA";
constexpr size_t kMagicSize = sizeof(kMagic) - 1;

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint32_t Le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t Be64(const uint8_t* p) { return uint64_t(Be32(p)) << 32 | Be32(p + 4); }

Result Fail(Status s, std::string m) {
    Result r;
    r.status = s;
    r.message = std::move(m);
    return r;
}

struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File() { Close(); }
    void Close() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    // open for reading, denying writers while it is held; false with the Windows error
    bool OpenRead(const fs::path& p, DWORD& err) {
        h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        err = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        return h != INVALID_HANDLE_VALUE;
    }
    bool Size(uint64_t& n) const {
        LARGE_INTEGER s;
        if (!GetFileSizeEx(h, &s)) return false;
        n = uint64_t(s.QuadPart);
        return true;
    }
    bool Seek(uint64_t at) const {
        LARGE_INTEGER p;
        p.QuadPart = LONGLONG(at);
        return SetFilePointerEx(h, p, nullptr, FILE_BEGIN) != 0;
    }
    bool Read(void* out, size_t n) const {
        auto* p = static_cast<uint8_t*>(out);
        while (n) {
            DWORD got = 0;
            if (!ReadFile(h, p, DWORD(std::min<size_t>(n, 1 << 24)), &got, nullptr)) return false;
            if (got == 0) {
                SetLastError(ERROR_HANDLE_EOF);
                return false;
            }
            p += got;
            n -= got;
        }
        return true;
    }
    bool ReadAt(uint64_t at, void* out, size_t n) const { return Seek(at) && Read(out, n); }
    bool Write(const void* data, size_t n) const {
        auto* p = static_cast<const uint8_t*>(data);
        while (n) {
            DWORD put = 0;
            if (!WriteFile(h, p, DWORD(std::min<size_t>(n, 1 << 24)), &put, nullptr) || put == 0) return false;
            p += put;
            n -= put;
        }
        return true;
    }
};

// SHA-1 through the system's CNG, one object reused for every block
class Sha1 {
public:
    Sha1() {
        if (BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA1_ALGORITHM, nullptr, BCRYPT_HASH_REUSABLE_FLAG) != 0) return;
        if (BCryptCreateHash(alg_, &hash_, nullptr, 0, nullptr, 0, BCRYPT_HASH_REUSABLE_FLAG) != 0) hash_ = nullptr;
    }
    ~Sha1() {
        if (hash_) BCryptDestroyHash(hash_);
        if (alg_) BCryptCloseAlgorithmProvider(alg_, 0);
    }
    Sha1(const Sha1&) = delete;
    Sha1& operator=(const Sha1&) = delete;
    bool ok() const { return hash_ != nullptr && !failed_; }
    void Add(const void* p, size_t n) {
        while (n) {
            ULONG c = ULONG(std::min<size_t>(n, 1u << 30));
            if (BCryptHashData(hash_, PUCHAR(const_cast<void*>(p)), c, 0) != 0) failed_ = true;
            p = static_cast<const uint8_t*>(p) + c;
            n -= c;
        }
    }
    void Final(uint8_t out[20]) {
        std::memset(out, 0, 20);
        if (BCryptFinishHash(hash_, out, 20, 0) != 0) failed_ = true;
    }
    void Sum(const void* p, size_t n, uint8_t out[20]) {
        Add(p, n);
        Final(out);
    }

private:
    BCRYPT_ALG_HANDLE alg_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool failed_ = false;  // any call failed: every digest after it is untrusted
};

std::string Hex(const uint8_t* d, size_t n) {
    std::string s;
    for (size_t i = 0; i < n; i++) {
        s += "0123456789abcdef"[d[i] >> 4];
        s += "0123456789abcdef"[d[i] & 15];
    }
    return s;
}

bool Cancelled(const Options& o) { return o.cancel && o.cancel->load(); }

std::string Narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string PathText(const fs::path& p) { return Narrow(p.wstring()); }

Result Unreadable(const fs::path& p, DWORD err) {
    if (err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION) {
        Result r = Fail(Status::Unreadable, "A game file is in use by another program (the Xbox app may be installing or updating it): " +
                                                PathText(p.filename()) + ". Wait for it to finish, then try again.");
        r.busy = true;
        return r;
    }
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
        return Fail(Status::Damaged, "The package is incomplete: " + PathText(p.filename()) + " is missing.");
    if (err == ERROR_ACCESS_DENIED)
        return Fail(Status::Unreadable, "Windows does not let this program read " + PathText(p.filename()) + ".");
    return Fail(Status::Unreadable, "A package file could not be read: " + PathText(p.filename()) + ".");
}

// ---------------------------------------------------------------------------------------------------------------
// the finished image: both descriptors, every folder inside the file, default.xbe's SHA-1

using ReadFn = std::function<bool(uint64_t, void*, size_t)>;  // image offset, out, length

// the image seen through rd (the finished file, or the package's blocks before anything is written): both descriptors,
// every folder inside the image, default.xbe's SHA-1 against the accepted ones
Result VerifyVolume(const ReadFn& rd, uint64_t size, const Options& opt, Sha1& sha) {
    if (size < kPrefix + kSector * 3) return Fail(Status::Damaged, "The converted image is too small.");
    uint8_t d[kSector];
    if (!rd(kPrefix, d, kSector)) return Fail(Status::Damaged, "The converted image cannot be read back.");
    if (std::memcmp(d, kMagic, kMagicSize) != 0 || std::memcmp(d + 0x7EC, kMagic, kMagicSize) != 0)
        return Fail(Status::Damaged, "The converted image has no Xbox disc descriptor.");
    uint32_t root = Le32(d + 0x14), root_size = Le32(d + 0x18);

    struct Dir {
        uint32_t sector, size;
        int depth;
    };
    std::vector<Dir> todo{{root, root_size, 0}};
    std::vector<uint32_t> seen_dirs;
    uint64_t entries = 0, tables = 0;
    uint32_t xbe_sector = 0, xbe_size = 0;
    bool xbe = false;
    while (!todo.empty()) {
        Dir dir = todo.back();
        todo.pop_back();
        if (dir.size == 0) continue;
        if (dir.depth > 32 || dir.size > (16u << 20) || (tables += dir.size) > (64u << 20))
            return Fail(Status::Damaged, "The converted image's folders are nested or sized in a way no game disc has.");
        if (std::find(seen_dirs.begin(), seen_dirs.end(), dir.sector) != seen_dirs.end())
            return Fail(Status::Damaged, "The converted image's folders loop.");
        seen_dirs.push_back(dir.sector);
        uint64_t at = uint64_t(dir.sector) * kSector;
        if (at < kPrefix || at + dir.size > size) return Fail(Status::Damaged, "A folder of the converted image lies outside it.");
        std::vector<uint8_t> t(dir.size);
        if (!rd(at, t.data(), t.size())) return Fail(Status::Damaged, "The converted image cannot be read back.");
        std::vector<bool> seen(dir.size / 4 + 1);
        std::vector<uint32_t> walk{0};
        while (!walk.empty()) {
            uint32_t o = walk.back();
            walk.pop_back();
            if (o + 0xE > dir.size || seen[o / 4]) return Fail(Status::Damaged, "A folder of the converted image is malformed.");
            seen[o / 4] = true;
            uint32_t left = t[o] | t[o + 1] << 8, right = t[o + 2] | t[o + 3] << 8;
            if (left == 0xFFFF && right == 0xFFFF && o == 0) continue;  // an empty folder
            if (++entries > 200000) return Fail(Status::Damaged, "The converted image holds too many files.");
            uint32_t sector = Le32(&t[o + 4]), len = Le32(&t[o + 8]);
            uint8_t attr = t[o + 0xC], nl = t[o + 0xD];
            if (nl == 0 || o + 0xE + nl > dir.size) return Fail(Status::Damaged, "A folder of the converted image is malformed.");
            if (len && (uint64_t(sector) * kSector < kPrefix || uint64_t(sector) * kSector + len > size))
                return Fail(Status::Damaged, "A file of the converted image lies outside it.");
            if (attr & 0x10) {
                todo.push_back({sector, len, dir.depth + 1});
            } else if (dir.depth == 0 && nl == 11 && _strnicmp(reinterpret_cast<const char*>(&t[o + 0xE]), "default.xbe", 11) == 0) {
                if (xbe) return Fail(Status::Damaged, "The converted image has two default.xbe entries.");
                xbe = true;
                xbe_sector = sector;
                xbe_size = len;
            }
            if (left && left != 0xFFFF) walk.push_back(left * 4);
            if (right && right != 0xFFFF) walk.push_back(right * 4);
        }
    }
    if (!xbe || xbe_size < 0x200 || xbe_size > (64u << 20)) return Fail(Status::Damaged, "The converted image has no default.xbe.");
    std::vector<uint8_t> x(xbe_size);
    if (!rd(uint64_t(xbe_sector) * kSector, x.data(), x.size())) return Fail(Status::Damaged, "default.xbe cannot be read back.");
    uint8_t dig[20];
    sha.Sum(x.data(), x.size(), dig);
    if (!sha.ok()) return Fail(Status::WriteFailed, "Windows' hashing service failed.");
    std::string hex = Hex(dig, 20);
    for (const std::string& ok : opt.xbe_sha1)
        if (ok == hex) {
            Result r;
            r.status = Status::Ok;
            return r;
        }
    return Fail(Status::OtherRelease, "This package holds a different build of the game than this port was made for (default.xbe " +
                                          hex.substr(0, 8) + "...). Only the USA retail release works.");
}

// a finished image on disk; expect_size 0 skips the size check
Result VerifyImage(const fs::path& path, const Options& opt, Sha1& sha, uint64_t expect_size) {
    File f;
    DWORD err;
    if (!f.OpenRead(path, err)) return Unreadable(path, err);
    uint64_t size = 0;
    if (!f.Size(size)) return Fail(Status::Damaged, "The converted image cannot be read back.");
    if (expect_size && size != expect_size) return Fail(Status::Damaged, "The converted image has the wrong size.");
    return VerifyVolume([&](uint64_t at, void* out, size_t n) { return f.ReadAt(at, out, n); }, size, opt, sha);
}

// ---------------------------------------------------------------------------------------------------------------

bool IsPackageHeader(const uint8_t* h) {
    return std::memcmp(h, "PIRS", 4) == 0 && Be32(h + 0x344) == 0x5000 && Be32(h + 0x360) == kTitleId;
}

std::string DataName(uint32_t n) {
    char b[16];
    std::snprintf(b, sizeof b, "%04u", n);
    return b;
}

fs::path DataFile(const fs::path& package, uint32_t n) {
    wchar_t tail[32];
    swprintf(tail, 32, L"\\Data%04u", n);
    return fs::path(package.wstring() + L".data" + tail);
}

std::wstring Stem(const std::wstring& name) {
    size_t dot = name.rfind(L'.');
    return dot == std::wstring::npos ? name : name.substr(0, dot);
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------

bool LooksLikePackage(const fs::path& file) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return false;
    File f;
    DWORD err;
    uint8_t h[kHeaderSize];
    if (!f.OpenRead(file, err) || !f.Read(h, sizeof h) || !IsPackageHeader(h)) return false;
    return fs::is_regular_file(DataFile(file, 0), ec);
}

// every Data file the header counts is there (their contents are Import's to check)
static bool HasAllDataFiles(const fs::path& file) {
    File f;
    DWORD err;
    uint8_t h[kHeaderSize];
    if (!f.OpenRead(file, err) || !f.Read(h, sizeof h)) return false;
    uint32_t count = Be32(h + 0x39D);
    uint64_t blocks = uint64_t(h[0x392]) << 16 | uint64_t(h[0x393]) << 8 | h[0x394];
    std::error_code ec;
    // the header Import accepts: marker bytes and counts that agree
    if (!IsPackageHeader(h) || h[0x379] != 0x24 || Be32(h + 0x3A9) != 1 || count < 1 || count > 200 || blocks == 0 ||
        (blocks + kDataPerFile - 1) / kDataPerFile != count)
        return false;
    for (uint32_t n = 0; n < count; n++)
        if (!fs::is_regular_file(DataFile(file, n), ec)) return false;
    return true;
}

fs::path ResolvePackage(const fs::path& given) {
    std::error_code ec;
    if (given.empty()) return {};
    // a file named DefaultPackage is taken as chosen, so Import can say what is wrong with it
    if (fs::is_regular_file(given, ec)) return LooksLikePackage(given) || _wcsicmp(given.filename().c_str(), L"DefaultPackage") == 0 ? given : fs::path();
    if (!fs::is_directory(given, ec)) return {};
    fs::path base = given, fallback;
    if (base.filename() == L"DefaultPackage.data") base = base.parent_path();
    for (const wchar_t* rel : {L"DefaultPackage", L"Game\\DefaultPackage", L"Content\\Game\\DefaultPackage", L"Content\\DefaultPackage"}) {
        fs::path p = base / rel;
        if (LooksLikePackage(p) && HasAllDataFiles(p)) return p;
        if (fallback.empty() && fs::is_regular_file(p, ec)) fallback = p;  // incomplete: Import says what is wrong
    }
    return fallback;
}

std::vector<fs::path> FindInstalls() {
    std::vector<fs::path> found;
    DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if (!(drives & (1u << i))) continue;
        std::wstring root = std::wstring(1, wchar_t(L'A' + i)) + L":\\";
        UINT type = GetDriveTypeW(root.c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        std::vector<std::wstring> games{L"XboxGames"};
        // .GamingRoot: "RGBX", a u32, then the games folder's name in UTF-16, null terminated
        File g;
        DWORD err;
        if (g.OpenRead(root + L".GamingRoot", err)) {
            uint64_t n = 0;
            std::vector<uint8_t> b;
            if (g.Size(n) && n > 10 && n < 4096) {
                b.resize(size_t(n));
                if (g.Read(b.data(), b.size()) && std::memcmp(b.data(), "RGBX", 4) == 0) {
                    std::wstring s;
                    for (size_t o = 8; o + 1 < b.size() && (b[o] || b[o + 1]); o += 2) s += wchar_t(b[o] | b[o + 1] << 8);
                    while (!s.empty() && (s[0] == L'\\' || s[0] == L'/')) s.erase(0, 1);
                    if (!s.empty() && s.find(L':') == std::wstring::npos && s.find(L"..") == std::wstring::npos &&
                        std::find(games.begin(), games.end(), s) == games.end())
                        games.push_back(s);
                }
            }
        }
        for (const std::wstring& gname : games) {
            std::error_code ec;
            for (fs::directory_iterator it(root + gname, ec), end; !ec && it != end; it.increment(ec)) {
                if (!it->is_directory(ec)) continue;
                for (const wchar_t* rel : {L"Content\\Game\\DefaultPackage", L"Content\\DefaultPackage"}) {
                    fs::path p = it->path() / rel;
                    if (LooksLikePackage(p) && HasAllDataFiles(p)) found.push_back(p);
                }
            }
        }
    }
    return found;
}

void CleanStale(const fs::path& dest_dir, const std::wstring& file_name) {
    std::error_code ec;
    std::wstring prefix = Stem(file_name) + L".import-";
    for (fs::directory_iterator it(dest_dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::wstring n = it->path().filename().wstring();
        // <stem>.import-<digits>-<digits>.tmp, as Import names its staging files
        bool ours = n.size() > prefix.size() + 4 && n.compare(0, prefix.size(), prefix) == 0 && n.compare(n.size() - 4, 4, L".tmp") == 0;
        if (ours) {  // exactly two non-empty digit groups, one hyphen between
            size_t dashes = 0, digits_before = 0, digits_after = 0;
            for (size_t i = prefix.size(); i + 4 < n.size(); i++) {
                if (n[i] == L'-') dashes++;
                else if (n[i] >= L'0' && n[i] <= L'9') (dashes ? digits_after : digits_before)++;
                else ours = false;
            }
            ours = ours && dashes == 1 && digits_before && digits_after;
        }
        if (ours) {
            // an import still running keeps writing; a finished one waiting for its rename is minutes young at most
            File f;  // one open for the age and the delete; a running import holds its file, so this fails and it stays
            f.h = CreateFileW(it->path().c_str(), GENERIC_READ | DELETE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            FILE_BASIC_INFO bi;
            if (f.h == INVALID_HANDLE_VALUE || !GetFileInformationByHandleEx(f.h, FileBasicInfo, &bi, sizeof bi)) continue;
            if (bi.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) continue;  // only plain files
            FILETIME now;
            GetSystemTimeAsFileTime(&now);
            uint64_t n100 = (uint64_t(now.dwHighDateTime) << 32) | now.dwLowDateTime;
            if (n100 > uint64_t(bi.LastWriteTime.QuadPart) && n100 - uint64_t(bi.LastWriteTime.QuadPart) > 10ull * 60 * 10000000) {
                FILE_DISPOSITION_INFO d{TRUE};
                SetFileInformationByHandle(f.h, FileDispositionInfo, &d, sizeof d);
            }
        }
    }
}

Result Import(const fs::path& package, const fs::path& dest_dir, Options& opt) {
    Sha1 sha;
    if (!sha.ok()) return Fail(Status::WriteFailed, "Windows' hashing service is not available.");

    // ---- the header
    File hf;
    DWORD err;
    if (!hf.OpenRead(package, err)) {
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return Fail(Status::Unreadable, "The package file was not found: " + PathText(package.filename()) + ".");
        return Unreadable(package, err);
    }
    uint8_t h[kHeaderSize];
    if (!hf.Read(h, sizeof h)) return Fail(Status::NotAPackage, "That file is too short to be the game's package.");
    if (opt.log) {
        char b[256];
        std::snprintf(b, sizeof b, "package header: magic %.4s type 0x%X title 0x%08X [0x379]=0x%02X [0x391]=0x%02X offset=0x%X count=%u blocks=%u total=%llu one=%u",
                      reinterpret_cast<const char*>(h), Be32(h + 0x344), Be32(h + 0x360), h[0x379], h[0x391],
                      h[0x395] | h[0x396] << 8 | h[0x397] << 16, Be32(h + 0x39D), unsigned(h[0x392] << 16 | h[0x393] << 8 | h[0x394]),
                      (unsigned long long)Be64(h + 0x3A1), Be32(h + 0x3A9));
        opt.log(b);
    }
    if (!IsPackageHeader(h) || h[0x379] != 0x24 || Be32(h + 0x3A9) != 1)
        return Fail(Status::NotAPackage, "That is not the Xbox Store package of Crimson Skies: High Road to Revenge.");
    uint32_t count = Be32(h + 0x39D);
    uint64_t blocks = uint64_t(h[0x392]) << 16 | uint64_t(h[0x393]) << 8 | h[0x394];
    uint64_t total = Be64(h + 0x3A1);
    if (count < 1 || count > 200 || blocks == 0)
        return Fail(Status::Damaged, "The package header holds values this importer does not know.");
    if ((blocks + kDataPerFile - 1) / kDataPerFile != count)
        return Fail(Status::Damaged, "The package header's block count and file count do not agree.");
    const uint64_t volume = blocks * kBlock, out_size = kPrefix + volume;

    // ---- the data files: every one present, the sizes the header's counts need
    std::vector<std::unique_ptr<File>> files;
    uint64_t sum = 0, last_blocks = 0;
    for (uint32_t n = 0; n < count; n++) {
        fs::path p = DataFile(package, n);
        auto f = std::make_unique<File>();
        if (!f->OpenRead(p, err)) return Unreadable(p, err);
        uint64_t len = 0;
        if (!f->Size(len)) return Unreadable(p, GetLastError());
        sum += len;
        last_blocks = len / kBlock;
        if (opt.log) opt.log("Data" + DataName(n) + " size " + std::to_string(len));
        if (len % kBlock || (n + 1 < count && len != kFullFile) || (n + 1 == count && (len < 2 * kBlock || len > kFullFile)))
            return Fail(Status::Damaged, "The package is damaged or incomplete: " + PathText(p.filename()) + " has the wrong size.");
        files.push_back(std::move(f));
    }
    if (sum != total) return Fail(Status::Damaged, "The package files do not add up to the size the package header gives.");
    uint64_t rest = last_blocks - 1, tail = rest % kGroupBlocks;
    if (tail == 1) return Fail(Status::Damaged, "The last package file ends with an empty group.");
    uint64_t last_data = rest / kGroupBlocks * kPerGroup + (tail ? tail - 1 : 0);
    if (uint64_t(count - 1) * kDataPerFile + last_data != blocks)
        return Fail(Status::Damaged, "The package files do not hold the number of blocks the header gives.");

    // ---- the chain's top: root hash over the first master, each master's last slot over the next master
    std::vector<std::vector<uint8_t>> masters(count, std::vector<uint8_t>(kBlock));
    for (uint32_t n = 0; n < count; n++)
        if (!files[n]->ReadAt(0, masters[n].data(), kBlock)) return Unreadable(DataFile(package, n), GetLastError());
    uint8_t dig[20];
    // a failed hash call is not a damaged package
    auto bad = [&](const std::string& m) { return sha.ok() ? Fail(Status::Damaged, m) : Fail(Status::WriteFailed, "Windows' hashing service failed."); };
    sha.Sum(masters[0].data(), kBlock, dig);
    if (std::memcmp(dig, h + 0x37D, 20) != 0)
        return bad("The package fails its integrity check (the first table does not match the package header).");
    for (uint32_t n = 1; n < count; n++) {
        sha.Sum(masters[n].data(), kBlock, dig);
        if (std::memcmp(dig, &masters[n - 1][kGroupsPerFile * 20], 20) != 0)
            return bad("The package fails its integrity check (Data" + DataName(n) + " does not follow its predecessor).");
    }

    if (!sha.ok()) return Fail(Status::WriteFailed, "Windows' hashing service failed.");

    // ---- before anything is written: the volume as the package gives it (every block read is verified) must be a
    // disc of the supported build, so another release fails in seconds, not after 4 GB
    {
        std::vector<uint8_t> blk(kBlock), sub(kBlock);
        uint64_t sub_key = ~0ull, blk_no = ~0ull;
        auto read_volume = [&](uint64_t at, void* out, size_t n) {
            if (at < kPrefix) return false;
            at -= kPrefix;
            auto* o = static_cast<uint8_t*>(out);
            while (n) {
                uint64_t b = at / kBlock;
                if (b >= blocks) return false;
                if (b != blk_no) {
                    uint64_t fi = b / kDataPerFile, rest = b % kDataPerFile, g = rest / kPerGroup, idx = rest % kPerGroup;
                    uint64_t key = fi * kGroupsPerFile + g;
                    uint8_t d[20];
                    if (key != sub_key) {
                        if (!files[fi]->ReadAt(kBlock * (1 + g * kGroupBlocks), sub.data(), kBlock)) return false;
                        sha.Sum(sub.data(), kBlock, d);
                        if (std::memcmp(d, &masters[fi][g * 20], 20) != 0) return false;
                        sub_key = key;
                    }
                    if (!files[fi]->ReadAt(kBlock * (1 + g * kGroupBlocks + 1 + idx), blk.data(), kBlock)) return false;
                    sha.Sum(blk.data(), kBlock, d);
                    if (std::memcmp(d, &sub[idx * 20], 20) != 0) return false;
                    blk_no = b;
                }
                size_t within = size_t(at % kBlock), take = std::min<size_t>(n, kBlock - within);
                std::memcpy(o, &blk[within], take);
                o += take;
                at += take;
                n -= take;
            }
            return true;
        };
        Result pre = VerifyVolume(read_volume, out_size, opt, sha);
        if (!sha.ok()) return Fail(Status::WriteFailed, "Windows' hashing service failed.");
        if (pre.status != Status::Ok) return pre;
    }

    const bool write = !opt.verify_only;
    // an image already in place: its writer (another import) may still be closing its handle
    auto verify_existing = [&]() {
        Result o = VerifyImage(dest_dir / opt.file_name, opt, sha, out_size);
        for (int tries = 0; tries < 20 && o.status == Status::Unreadable && o.busy; tries++) {
            Sleep(500);
            if (Cancelled(opt)) break;
            o = VerifyImage(dest_dir / opt.file_name, opt, sha, out_size);
        }
        return o;
    };
    std::error_code ec;
    fs::path final_path = dest_dir / opt.file_name, stage;
    File out;
    struct Cleanup {  // the staging file goes unless it was published
        const fs::path& p;
        File& f;
        bool keep;
        ~Cleanup() {
            if (!keep && f.h != INVALID_HANDLE_VALUE) {  // deleted through the open handle: never a file that took its name
                FILE_DISPOSITION_INFO d{TRUE};
                SetFileInformationByHandle(f.h, FileDispositionInfo, &d, sizeof d);
            }
            f.Close();
        }
    } cleanup{stage, out, !write};
    if (write) {
        // ---- the destination: the final name, free space, a file system that can hold the image
        fs::create_directories(dest_dir, ec);
        if (!fs::is_directory(dest_dir, ec)) return Fail(Status::WriteFailed, "The folder " + PathText(dest_dir) + " cannot be created.");
        if (fs::exists(final_path, ec)) {
            Result v = verify_existing();
            if (Cancelled(opt)) return Fail(Status::Cancelled, "Cancelled.");
            if (v.status == Status::Ok) {
                v.iso = final_path;
                v.already = true;
                v.message = "Your Store version was already imported.";
                return v;
            }
            if (v.status == Status::WriteFailed || v.busy) return v;  // the hashing service failed, or the file is in use: say so
            return Fail(Status::WriteFailed, PathText(final_path) + " already exists and is not this game. Move or delete it, then import again.");
        }
        CleanStale(dest_dir, opt.file_name);  // before the space check: a dead run's file may be what fills the drive
        wchar_t fsname[32] = {};
        wchar_t volroot[MAX_PATH + 1] = {};
        if (GetVolumePathNameW(dest_dir.c_str(), volroot, MAX_PATH) &&
            GetVolumeInformationW(volroot, nullptr, 0, nullptr, nullptr, nullptr, fsname, 32) &&
            out_size > 0xFFFFFFFFull && (_wcsicmp(fsname, L"FAT32") == 0 || _wcsicmp(fsname, L"FAT") == 0 || _wcsicmp(fsname, L"FAT16") == 0))
            return Fail(Status::NoSpace, "That drive is formatted FAT32, which cannot hold a file this large (" + std::to_string(out_size >> 30) + " GB). Use an NTFS drive.");
        ULARGE_INTEGER avail{};
        if (GetDiskFreeSpaceExW(dest_dir.c_str(), &avail, nullptr, nullptr) && avail.QuadPart < out_size + (64ull << 20))
            return Fail(Status::NoSpace, "Not enough free space: the converted game needs " + std::to_string((out_size >> 20) + 64) +
                                             " MB on the drive that holds " + PathText(dest_dir) + ".");

        wchar_t unique[64];
            static std::atomic<unsigned> counter{0};
        swprintf(unique, 64, L".import-%lu-%llu%u.tmp", GetCurrentProcessId(), GetTickCount64(), counter++);
        fs::path candidate = dest_dir / (Stem(opt.file_name) + unique);
        // read access for others (a scanner), none to write or delete: the file we verify is the file we publish
        out.h = CreateFileW(candidate.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (out.h == INVALID_HANDLE_VALUE) return Fail(Status::WriteFailed, "The converted game cannot be written in " + PathText(dest_dir) + ".");
        stage = candidate;  // from here the cleanup may delete it
        LARGE_INTEGER end;  // reserve the space now: a full disk shows here, not at 90%
        end.QuadPart = LONGLONG(out_size);
        if (!SetFilePointerEx(out.h, end, nullptr, FILE_BEGIN) || !SetEndOfFile(out.h) || !out.Seek(0))
            return Fail(Status::NoSpace, "The drive cannot hold the converted game (" + std::to_string(out_size >> 30) + " GB).");
        std::vector<uint8_t> zeros(size_t(kPrefix), 0);
        if (!out.Write(zeros.data(), zeros.size())) return Fail(Status::NoSpace, "The drive ran out of space.");
    }

    // ---- the pass: each group's sub-table against its master, each data block against the sub-table
    std::vector<uint8_t> buf(size_t(kGroupBlocks) * kBlock);
    uint64_t written = 0, done_blocks = 0;
    DWORD last_report = 0;
    for (uint32_t n = 0; n < count; n++) {
        uint64_t file_data = n + 1 < count ? kDataPerFile : last_data;
        uint64_t groups = (file_data + kPerGroup - 1) / kPerGroup;
        if (!files[n]->Seek(kBlock)) return Unreadable(DataFile(package, n), GetLastError());
        for (uint64_t g = 0; g < groups; g++) {
            if (Cancelled(opt)) return Fail(Status::Cancelled, "Cancelled.");
            uint64_t nb = std::min<uint64_t>(kPerGroup, file_data - g * kPerGroup);
            if (!files[n]->Read(buf.data(), size_t(1 + nb) * kBlock)) return Unreadable(DataFile(package, n), GetLastError());
            sha.Sum(buf.data(), kBlock, dig);
            if (std::memcmp(dig, &masters[n][g * 20], 20) != 0)
                return bad("The package fails its integrity check (Data" + DataName(n) + ", group " + std::to_string(g) + ").");
            for (uint64_t b = 0; b < nb; b++) {
                sha.Sum(&buf[(1 + b) * kBlock], kBlock, dig);
                if (std::memcmp(dig, &buf[b * 20], 20) != 0)
                    return bad("The package fails its integrity check (Data" + DataName(n) + ", group " + std::to_string(g) +
                                                     ", block " + std::to_string(b) + "). Reinstall or repair the game in the Xbox app.");
            }
            if (!sha.ok()) return Fail(Status::WriteFailed, "Windows' hashing service failed.");
            if (write && !out.Write(&buf[kBlock], size_t(nb) * kBlock)) {
                DWORD e = GetLastError();
                bool full = e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL;
                return Fail(full ? Status::NoSpace : Status::WriteFailed, full ? "The drive ran out of space." : "The converted game could not be written.");
            }
            written += nb * kBlock;
            done_blocks += nb;
            DWORD now = GetTickCount();
            if (opt.progress && now - last_report >= 250) {
                last_report = now;
                opt.progress(kPrefix + written, out_size);
            }
        }
    }
    if (done_blocks != blocks) return Fail(Status::Damaged, "The package ended early.");
    if (!write) {
        Result r;
        r.status = Status::Ok;
        r.message = "The package is intact and is the supported release. Nothing was written.";
        return r;
    }
    if (!FlushFileBuffers(out.h)) return Fail(Status::WriteFailed, "The converted game could not be saved to disk.");

    // ---- the result checked as a disc image through the handle that wrote it (no one else can write or replace the
    // file meanwhile), then renamed through the same handle without replacing anything
    Result v = VerifyVolume([&](uint64_t at, void* o, size_t n) { return out.ReadAt(at, o, n); }, out_size, opt, sha);
    if (v.status != Status::Ok) return v;
    std::wstring target = final_path.wstring();
    std::vector<uint8_t> ri(sizeof(FILE_RENAME_INFO) + target.size() * sizeof(wchar_t));
    auto* info = reinterpret_cast<FILE_RENAME_INFO*>(ri.data());
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = nullptr;
    info->FileNameLength = DWORD(target.size() * sizeof(wchar_t));
    std::memcpy(info->FileName, target.c_str(), target.size() * sizeof(wchar_t));
    bool moved = false;
    DWORD e = 0;
    for (int tries = 0; tries < 20 && !moved; tries++) {  // a virus scanner may still hold the new file for a moment
        if (Cancelled(opt)) return Fail(Status::Cancelled, "Cancelled.");
        moved = SetFileInformationByHandle(out.h, FileRenameInfo, info, DWORD(ri.size())) != 0;
        if (moved) break;
        e = GetLastError();
        if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION) break;
        Sleep(500);
    }
    if (!moved) {
        if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) {  // another import finished first
            Result o = verify_existing();
            if (Cancelled(opt)) return Fail(Status::Cancelled, "Cancelled.");
            if (o.status == Status::Ok) {
                o.iso = final_path;
                o.already = true;
                o.message = "Your Store version was already imported.";
                return o;
            }
            if (o.status == Status::WriteFailed) return o;  // the hashing service failed: say so
        }
        return Fail(Status::WriteFailed, "The converted game could not be put in place as " + PathText(final_path) + ".");
    }
    cleanup.keep = true;
    out.Close();
    if (opt.progress) opt.progress(out_size, out_size);
    v.iso = final_path;
    v.message = "Imported your Xbox Store version.";
    return v;
}

}  // namespace store_import
