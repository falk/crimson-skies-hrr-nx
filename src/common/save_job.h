// The save import as the game uses it (save_import.h). It runs once the XBE is in memory, so the certificate's key is
// there, and before the game reads its saves:
//  - CrimsonSkies.exe --import-save [<folder>]: without a folder, the Store version's saves on this PC;
//  - the launcher's "Import a save" row, which asks for it with Request.
#pragma once
#include <filesystem>

namespace save_job {

void Request(const std::filesystem::path& source);  // empty: takes it back
bool Requested();
void Defer();                       // --prepare --import-save (RecompLauncher's tick): kept for the next start
std::filesystem::path FindStore();  // empty: no Store saves on this PC
void Loaded();                      // app::GameInfo::loaded

}  // namespace save_job
