#pragma once
// The game's downloadable content (issue #27), from the player's own copy of the downloads: eight packs (four planes, three
// maps, two modes) and the title update that taught the game the planes and modes. The port has none of it and never
// fetches it. docs/dlc-import.md has the formats and what was tested.
//  - Import takes only the files as they were published, by known SHA-1s, and keeps the packs in dlc\installed, signed for
//    this port's emulated Xbox hard disk (a console signs them for its own disk in the same way).
//  - With dlc = true they are put on the emulated hard disk at each start, and the update's changes are merged into the
//    game's program (xbe_merge.h) before it is translated. With dlc = false, the default, both are taken away again and
//    the game is as on the disc.
//  - CrimsonSkies.exe --import-dlc[=<zip, folder or contentmeta.xbx>]: no window; "progress <0-1> <text>" lines, exit 0
//    when the DLC is in place (it is also switched on). Without a path: the one in
//    --dlc-files=<path> (RecompLauncher's setup step gives the player's file there), else what is in dlc\.
//  - --dlc / --no-dlc: on or off for this run.
// On Linux, macOS and Android the title update is not merged (no --import-dlc there either): packs only.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace dlc {

extern bool g_on;  // settings.toml dlc

struct Installed {
    int planes = 0, maps = 0;  // packs
    bool modes = false, update = false;
    bool Any() const { return planes || maps || modes || update; }
    std::string Text() const;  // "4 planes, 3 maps, 2 modes", for the player
};
Installed Check();

struct Result {
    bool ok = false;
    std::string message;  // for the player
};
Result Import(const std::filesystem::path& source);
Result ImportGiven();  // the file on the command line, else what is in dlc\

// an imported plane's archive, content_pf_<plane>.zip; only the published one is Whole
enum class Plane { Missing, Damaged, Whole };
Plane ReadPlane(const char* plane, std::vector<uint8_t>& zip);

// the title update's data, autoupdate.zip, and its contentmeta.xbx; false without the published one
bool ReadUpdate(std::vector<uint8_t>& zip, std::vector<uint8_t>& meta);
// contentmeta.xbx for another version of one of its files, listed and signed anew; false when it does not list the old one
bool Relist(std::vector<uint8_t>& meta, const std::vector<uint8_t>& old_file, const std::vector<uint8_t>& new_file);
std::filesystem::path HddFolder();  // the folder that is the Xbox's hard disk, for this copy of the game
// is the flag on the command line, as a whole argument and not a piece of a path
bool HasArgument(const wchar_t* flag);
bool On();  // for this run, with the command line's say

bool Wanted();  // --import-dlc on the command line
int Run();      // the process exit code

// at a start, after the launcher, in this order
void Program(std::vector<uint8_t>& xbe);  // the game's program before it is translated: the update merged in
bool Merged();                            // was it
// Another part of the port may bring its own copy of the title update's data (autoupdate.zip and contentmeta.xbx), as the
// update's files win over the disc's. Its done.txt ties the copy to the imported update. False when the copy cannot be used:
// it does not match, or a player put an update on the hard disk by hand. Empty: the update as imported
bool UseUpdateCopy(const std::filesystem::path& folder);
bool Prepare();  // the packs and the update's data onto the hard disk, or off it. False: use the program as it was before

// the launcher's row
bool Start(const std::filesystem::path& source);  // imports on a worker thread; false when one is running
bool Running();
bool TakeDone(Result& result);  // once per run
void Shutdown();                // waits for a run: before the launcher closes

}  // namespace dlc
