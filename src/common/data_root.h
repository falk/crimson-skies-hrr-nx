// The folder the port keeps its own data in (dlc, mods, the emulated hard disk): beside the exe on Windows, the data
// folder of linux/paths_linux.h elsewhere (the exe's folder is read only, or not ours, there).
#pragma once

#include <filesystem>

#ifdef _WIN32
#include "app/app.h"
inline std::filesystem::path DataRoot() { return app::ExeDir(); }
#else
std::filesystem::path DataRoot();
#endif
