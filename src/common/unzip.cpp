#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "unzip.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

#include "miniz.h"

namespace fs = std::filesystem;

namespace unzip {
namespace {

// '\' and '/' both separate (zips of 1.18.3 and before name their entries with backslashes)
void Normalise(std::string& name) {
    for (char& c : name)
        if (c == '\\') c = '/';
}

bool Utf8ToWide(const std::string& s, std::wstring& out) {
    out.clear();
    if (s.empty()) return true;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return false;
    out.resize(size_t(n));
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n) == n;
}

// Windows' own case rule for names (ordinal, invariant), so "ä" and "Ä" clash as they do on disk
std::wstring Fold(const std::wstring& w) {
    if (w.empty()) return w;
    int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr, 0);
    if (n <= 0) return w;
    std::wstring r(size_t(n), L'\0');
    LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, w.data(), int(w.size()), r.data(), n, nullptr, nullptr, 0);
    return r;
}

// one path component Windows would treat as something other than a plain file or folder name
bool BadComponent(const std::wstring& part) {
    if (part.empty() || part == L"." || part == L".." || part.back() == L'.' || part.back() == L' ') return true;
    for (wchar_t c : part)
        if (c < 0x20 || wcschr(L"<>:\"\\|?*", c)) return true;  // also drive letters and alternate streams (':')
    std::wstring base = Fold(part.substr(0, part.find(L'.')));
    while (!base.empty() && base.back() == L' ') base.pop_back();
    if (base == L"CON" || base == L"PRN" || base == L"AUX" || base == L"NUL" || base == L"CONIN$" || base == L"CONOUT$")
        return true;
    if (base.size() == 4 && (base.compare(0, 3, L"COM") == 0 || base.compare(0, 3, L"LPT") == 0)) {
        wchar_t d = base[3];  // 1-9 and the superscript digits, which Windows also reserves
        if ((d >= L'1' && d <= L'9') || d == 0xB9 || d == 0xB2 || d == 0xB3) return true;
    }
    return false;
}

struct Entry {
    mz_uint index;
    fs::path rel;
    std::string name;  // for messages
    bool isDir;
    uint64_t size;
};

enum class Kind { Implied, Dir, File };

struct FileGuard {
    FILE* f = nullptr;
    ~FileGuard() {
        if (f) fclose(f);
    }
};

struct Reader {
    mz_zip_archive z{};
    bool open = false;
    ~Reader() {
        if (open) mz_zip_reader_end(&z);
    }
};

struct SinkState {
    FILE* f;
    uint64_t left;  // bytes the entry may still write
    bool bad;
};

size_t WriteSink(void* opaque, mz_uint64, const void* buf, size_t n) {
    auto* st = static_cast<SinkState*>(opaque);
    if (st->bad || n > st->left || fwrite(buf, 1, n, st->f) != n) {
        st->bad = true;
        return 0;
    }
    st->left -= n;
    return n;
}

constexpr mz_uint kMaxEntries = 20000;
constexpr uint64_t kMaxZip = 1ull << 30, kMaxFile = 2ull << 30, kMaxTotal = 4ull << 30;

// root/rel's folders made one by one; a junction or symlink on the way is refused (rel is already checked)
bool EnsureFolders(const fs::path& root, const fs::path& rel, bool leafToo) {
    fs::path cur = root;
    size_t parts = 0;
    for (auto& p : rel) ++parts;
    size_t i = 0;
    for (auto& p : rel) {
        ++i;
        if (i == parts && !leafToo) break;
        cur /= p;
        DWORD a = GetFileAttributesW(cur.c_str());
        if (a == INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryW(cur.c_str(), nullptr)) return false;
        } else if ((a & FILE_ATTRIBUTE_REPARSE_POINT) || !(a & FILE_ATTRIBUTE_DIRECTORY)) {
            return false;
        }
    }
    return true;
}

}  // namespace

std::string Extract(const fs::path& zip, const fs::path& dir, const std::wstring& only) {
    std::error_code ec;
    uint64_t zipSize = fs::file_size(zip, ec);
    if (ec) return "cannot open the zip";
    if (zipSize > kMaxZip) return "the zip is larger than allowed";
    FileGuard in;
    in.f = _wfopen(zip.c_str(), L"rb");
    if (!in.f) return "cannot open the zip";
    Reader r;
    if (!mz_zip_reader_init_cfile(&r.z, in.f, 0, 0))
        return std::string("not a readable zip: ") + mz_zip_get_error_string(mz_zip_get_last_error(&r.z));
    r.open = true;

    // the member asked for, as a normalised name
    std::string want;
    if (!only.empty()) {
        int n = WideCharToMultiByte(CP_UTF8, 0, only.data(), int(only.size()), nullptr, 0, nullptr, nullptr);
        want.resize(size_t(n));
        WideCharToMultiByte(CP_UTF8, 0, only.data(), int(only.size()), want.data(), n, nullptr, nullptr);
        Normalise(want);
        while (!want.empty() && want.back() == '/') want.pop_back();
        if (want.empty()) return "bad member name";
    }

    mz_uint count = mz_zip_reader_get_num_files(&r.z);
    if (count > kMaxEntries) return "the zip has too many entries";

    // pass 1: every wanted entry checked before anything is written
    std::vector<Entry> list;
    std::map<std::wstring, Kind> seen;  // case-folded paths: duplicates and file/folder clashes are refused
    uint64_t total = 0;
    for (mz_uint i = 0; i < count; ++i) {
        mz_uint len = mz_zip_reader_get_filename(&r.z, i, nullptr, 0);  // with the terminator
        std::string name(len > 0 ? len - 1 : 0, '\0');
        if (len == 0 || mz_zip_reader_get_filename(&r.z, i, name.data(), len) != len) return "damaged zip directory";
        std::string show = name;
        Normalise(name);
        bool isDir = !name.empty() && name.back() == '/';
        std::string bare = isDir ? name.substr(0, name.size() - 1) : name;
        if (!only.empty() && bare != want && bare.compare(0, want.size() + 1, want + "/") != 0) continue;

        if (name.find('\0') != std::string::npos) return "a name in the zip holds a NUL";
        if (name.size() > 1024) return "a name in the zip is too long";  // also bounds the work below
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&r.z, i, &st)) return "damaged zip directory";
        if (!st.m_is_supported) return "unsupported entry (encrypted or an unknown method): " + show;
        if (bare.empty() || bare[0] == '/') return "unsafe name in the zip: " + show;
        std::wstring wname;
        if (!Utf8ToWide(bare, wname)) return "invalid text in a name: " + show;
        fs::path rel;
        std::wstring acc;
        size_t start = 0;
        while (true) {
            size_t end = wname.find(L'/', start);
            std::wstring part = wname.substr(start, end == std::wstring::npos ? end : end - start);
            if (BadComponent(part)) return "unsafe name in the zip: " + show;
            rel /= part;
            acc += (acc.empty() ? L"" : L"/") + Fold(part);
            bool leaf = end == std::wstring::npos;
            auto it = seen.find(acc);
            if (!leaf || isDir) {
                if (it != seen.end() && it->second == Kind::File) return "the zip uses a file as a folder: " + show;
                if (it == seen.end()) seen[acc] = leaf ? Kind::Dir : Kind::Implied;
                else if (leaf) it->second = Kind::Dir;
            } else {
                if (it != seen.end()) return "the zip names a path twice: " + show;
                seen[acc] = Kind::File;
            }
            if (leaf) break;
            start = end + 1;
        }
        if (isDir && st.m_uncomp_size != 0) return "a folder entry holds data: " + show;
        if (!isDir && st.m_uncomp_size == 0 && st.m_crc32 != 0) return "damaged empty entry: " + show;
        if (st.m_uncomp_size > kMaxFile || (total += st.m_uncomp_size) > kMaxTotal) return "the zip is larger than allowed";
        list.push_back({i, rel, show, isDir, st.m_uncomp_size});
    }
    if (list.empty()) return only.empty() ? "the zip is empty" : "the zip has no such member";

    // pass 2: write
    fs::create_directories(dir, ec);
    if (ec) return "cannot create " + dir.string();
    for (const Entry& e : list) {
        if (!EnsureFolders(dir, e.rel, e.isDir)) return "cannot create a folder for " + e.name;
        if (e.isDir) continue;
        fs::path target = dir / e.rel;
        fs::remove(target, ec);  // never write through a link or into a file that is already there
        FileGuard out;
        out.f = _wfopen(target.c_str(), L"wbx");
        if (!out.f) return "cannot write " + e.name;
        SinkState sink{out.f, e.size, false};
        bool ok = mz_zip_reader_extract_to_callback(&r.z, e.index, WriteSink, &sink, 0) != 0;  // checks the CRC at the end
        std::string why = ok ? "" : mz_zip_get_error_string(mz_zip_get_last_error(&r.z));
        bool closed = fclose(out.f) == 0;
        out.f = nullptr;
        if (!ok || sink.bad || sink.left != 0 || !closed) {
            fs::remove(target, ec);
            if (why.empty()) why = sink.bad || !closed ? "write error" : "size differs from the zip's directory";
            return "could not unpack " + e.name + ": " + why;
        }
    }
    return "";
}

}  // namespace unzip
