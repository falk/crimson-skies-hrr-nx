// Where the game is, for the port's own tools that read its files (AI cutscenes and textures, the campaign planes).
#pragma once

#include <algorithm>
#include <filesystem>
#include <vector>

#include "app/app.h"

// ignoring case; as UTF-8, as a name outside the system's code page would throw as a narrow one
inline bool HasExtension(const std::filesystem::path& path, const char* lower) {
    std::u8string e = path.extension().u8string();
    for (char8_t& c : e)
        if (c >= u8'A' && c <= u8'Z') c = char8_t(c + 32);
    return e == std::u8string(reinterpret_cast<const char8_t*>(lower));
}

// the file of this name in the folder; an extracted game may spell it in another case, which matters outside Windows
inline std::filesystem::path GameChild(const std::filesystem::path& folder, const char* name) {
#ifndef _WIN32
    std::error_code ec;
    if (!std::filesystem::exists(folder / name, ec)) {
        std::u8string lower(reinterpret_cast<const char8_t*>(name));
        for (char8_t& c : lower)
            if (c >= u8'A' && c <= u8'Z') c = char8_t(c + 32);
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            std::u8string found = it->path().filename().u8string();
            for (char8_t& c : found)
                if (c >= u8'A' && c <= u8'Z') c = char8_t(c + 32);
            if (found == lower) return it->path();
        }
    }
#endif
    return folder / name;
}

// The same order as GameSources and FindGame in the SDK's game_files.cpp: the settings' path, or the assets folder when
// that is gone. In a folder: the extracted game, then the first disc image that the port can run.
inline std::filesystem::path GamePath() {
    namespace fs = std::filesystem;
    fs::path path = fs::path(reinterpret_cast<const char8_t*>(app::Get().game_path.c_str()));
    std::error_code ec;
    if (path.empty() || !fs::exists(path, ec)) path = app::DefaultGamePath();
    if (!fs::is_directory(path, ec) || app::ProbeGame(path / "default.xbe") == app::GameProbe::Match) return path;
    std::vector<fs::path> images;
    for (auto& e : fs::directory_iterator(path, ec)) {
        if (HasExtension(e.path(), ".iso") && e.is_regular_file(ec)) images.push_back(e.path());
    }
    std::sort(images.begin(), images.end());
    for (const fs::path& image : images)
        if (app::ProbeGame(image) == app::GameProbe::Match) return image;
    return images.empty() || fs::exists(path / "default.xbe", ec) ? path : images.front();
}
