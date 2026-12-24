#pragma once
// Import of the Xbox Store version (Microsoft's "Xbox Backward Compatibility on PC" package, issue #16): the game's
// disc, kept as a GOD / PIRS container, converted into a standard xiso (.iso) the port reads like any other.
//
// The package is DefaultPackage (a header) beside DefaultPackage.data\Data0000.. . Written from the format as the
// reporter's install showed it (docs/store-import.md); no code of another launcher is used.
//  - header: "PIRS", content type 0x5000 at 0x344, title id at 0x360, root hash 0x37D, block count (u24, big endian) at
//    0x392, file count (u32 BE) at 0x39D, total size (u64 BE) at 0x3A1, u32 BE 1 at 0x3A9;
//  - each data file is 4 KiB blocks: a master table, then groups of one sub-table (204 SHA-1) and 204 data blocks, 203
//    groups to a file; the master's last slot holds the SHA-1 of the next file's master; the root hash covers Data0000's
//    master. Nothing is encrypted;
//  - the data blocks in order are the disc's game partition with its first 32 sectors cut off: byte 0 is the volume
//    descriptor. An xiso is 0x10000 zero bytes followed by them.
// The copy is one pass that checks every hash; the result is checked (descriptors, folders, default.xbe's SHA-1)
// before it is published by a rename that never replaces a file. Windows only.
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace store_import {

enum class Status {
    Ok,
    Cancelled,
    NotAPackage,    // not a package this importer understands (or another game's)
    Damaged,        // a hash, size or structure does not hold: the copy on disk is damaged or unlike the one tested
    OtherRelease,   // a valid package of another build of the game
    Unreadable,     // a source file is missing, locked or cannot be read
    NoSpace,        // the destination cannot hold the image
    WriteFailed,    // the destination cannot be written, or the image cannot be put in place
};

struct Result {
    Status status = Status::NotAPackage;
    std::string message;               // for the player, one or two sentences
    std::filesystem::path iso;         // the finished image, with Ok
    bool already = false;              // Ok because a matching image was already there
    bool busy = false;                 // Unreadable because another program holds the file (a wait may help)
};

struct Options {
    std::vector<std::string> xbe_sha1;  // lower case hex of each default.xbe that is accepted
    std::wstring file_name = L"CrimsonSkies.iso";
    std::atomic<bool>* cancel = nullptr;
    // bytes written so far of the total; called from the importing thread, about 4 times a second
    std::function<void(uint64_t, uint64_t)> progress;
    std::function<void(const std::string&)> log;  // header values and file sizes, for a bug report
    bool verify_only = false;                    // read and check everything, write nothing
};

// DefaultPackage given as the file, or a folder holding it (Content\Game, Content, or the game's install folder);
// empty when none is there
std::filesystem::path ResolvePackage(const std::filesystem::path& given);
// cheap check: the header of a file says it is a Store package of this game
bool LooksLikePackage(const std::filesystem::path& file);
// installs found on this PC: <drive>:\<games folder>\<game>\Content\Game\DefaultPackage, the games folder from the
// drive's .GamingRoot or XboxGames
std::vector<std::filesystem::path> FindInstalls();

// the conversion into dest_dir (created when missing); blocks until done, so call it on a worker thread
Result Import(const std::filesystem::path& package, const std::filesystem::path& dest_dir, Options& opt);
// importer staging files left by an earlier run that died (only those untouched for 10 minutes)
void CleanStale(const std::filesystem::path& dest_dir, const std::wstring& file_name = L"CrimsonSkies.iso");

}  // namespace store_import
