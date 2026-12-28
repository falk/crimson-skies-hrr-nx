// Import saves made by another copy of the game (issue #18): the Xbox Store (PC) version, xemu or an Xbox. The game
// refuses them only because the trailing HMAC-SHA1 of CrimsonData.txt was made with another key; the import copies a
// save and signs the copy with this game's key. The source is never written. No game or SDK dependencies (tested by
// tools/test_save_import.cpp).
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace save_import {

struct Report {
    int imported = 0;
    int present = 0;    // imported before, or already there
    int conflicts = 0;  // another save with the same folder is there: left alone
    int failed = 0;     // found, but not usable
    std::vector<std::string> lines;  // for the log
    int Found() const { return imported + present + conflicts + failed; }
};

// source: a save folder, or any folder above save folders or a Store "wgs" folder
// data_dir: the port's hdd folder
Report Import(const std::filesystem::path& source, const std::filesystem::path& data_dir, uint32_t title_id,
              const uint8_t key[16], bool again = true);  // again: bring back one imported before and deleted since

// whether the source holds at least one usable save; nothing is written
bool HasSaves(const std::filesystem::path& source, uint32_t title_id, std::vector<std::string>* why = nullptr);

// the Store version's save folders under %LOCALAPPDATA%\Packages
std::vector<std::filesystem::path> FindStoreSaves(const std::filesystem::path& local_app_data);

}  // namespace save_import
