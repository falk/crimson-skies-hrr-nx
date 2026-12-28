// Tests src/common/xbe_merge.cpp without the game's window or the SDK (tools\test_xbe_merge.ps1 builds it). The two
// programs are the player's own files and never part of this repository.
//   test_xbe_merge <config\title_update.txt> <title update's default.xbe> <a disc's default.xbe>...
// Merges each disc file (the result is checked against its SHA-1), then makes sure damaged input is refused.
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>

#include <cstdio>
#include <fstream>
#include <iterator>

#include "xbe_merge.h"

using xbe_merge::Bytes;

static std::string Sha1(const Bytes& b) {
    UCHAR d[20];
    if (BCryptHash(BCRYPT_SHA1_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(b.data()), ULONG(b.size()), d, sizeof d)) return {};
    std::string s;
    for (UCHAR c : d) s += "0123456789abcdef"[c >> 4], s += "0123456789abcdef"[c & 15];
    return s;
}

static Bytes Load(const char* path) {
    std::ifstream f(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), {});
}

int main(int argc, char** argv) {
    if (argc < 4) return std::printf("usage: test_xbe_merge <title_update.txt> <update default.xbe> <disc default.xbe>...\n"), 2;
    Bytes text = Load(argv[1]), update = Load(argv[2]);
    std::string list(text.begin(), text.end());
    if (update.empty()) return std::printf("%s could not be read\n", argv[2]), 1;
    int bad = 0;
    auto check = [&](const char* what, bool ok, const std::string& note) {
        std::printf("%s  %s  %s\n", ok ? "ok  " : "FAIL", what, note.c_str());
        bad += !ok;
    };
    auto always = [](std::string answer) { return [answer](const Bytes&) { return answer; }; };
    for (int i = 3; i < argc; i++) {
        Bytes disc = Load(argv[i]), out;
        if (disc.empty()) {
            check(argv[i], false, "could not be read");
            continue;
        }
        std::string error = xbe_merge::Apply(list, disc, update, Sha1, out);
        check(argv[i], error.empty(), error.empty() ? Sha1(out) : error);

        Bytes other = disc, none;
        other[other.size() / 2] ^= 1;
        check("changed disc file", !xbe_merge::Apply(list, other, update, Sha1, none).empty() && none.empty(), "refused");
        other = update;
        other[other.size() / 2] ^= 1;
        check("changed update", !xbe_merge::Apply(list, disc, other, Sha1, none).empty() && none.empty(), "refused");
        // the bounds behind the checksums: files cut short or full of noise, with the checksums made to agree
        std::string sha = Sha1(disc), upd = xbe_merge::UpdateSha1(list);
        int refused = 0, tried = 0;
        for (size_t cut : {size_t(0), size_t(3), size_t(0x1000), disc.size() / 3, disc.size() - 0x40000}) {
            for (int which = 0; which < 2; which++, tried++) {
                Bytes a = disc, b = update;
                (which ? b : a).resize(std::min(cut, (which ? b : a).size()));
                int calls = 0;
                auto lie = [&](const Bytes& x) { return ++calls == 1 ? sha : calls == 2 ? upd : Sha1(x); };
                refused += !xbe_merge::Apply(list, a, b, lie, none).empty() && none.empty();
            }
        }
        check("files cut short", refused == tried, std::to_string(refused) + " of " + std::to_string(tried) + " refused");
    }
    Bytes none;
    for (const char* damaged : {"", "copy", "copy 1:2", "copy zz:1:2", "map 1:2:3", "what 1", "code 1 2\ndata 1 1\ncopy 1:1:1\nmap 1:1"})
        check("damaged list", !xbe_merge::Apply(damaged, update, update, always("x"), none).empty(), damaged);
    return bad ? 1 : 0;
}
