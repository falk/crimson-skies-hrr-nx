// Linux milestone M0: what the runtime asks of the game, without the Windows only launcher, updater, keyboard and
// mouse, flight stick, overlays and Store import (src/common/game_info.cpp is the Windows file). Of its options only the
// cheats are here: in settings.toml, on the command line (--cheat_ammo) and on F5-F10 in game.
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "app/game_info.h"
#include "common/campaign_build.h"
#include "common/campaign_hooks.h"
#include "common/campaign_planes.h"
#include "common/cheats.h"
#include "common/data_root.h"
#include "common/dlc.h"
#include "common/game_path.h"
#include "core/log.h"
#include "common/frame_rate.h"

namespace {
void Startup() { frame_rate::Init(); }

// what the player put in <data>/dlc, and the size and time of each file: a new or replaced download shows as a change
std::string Listing(const std::vector<std::filesystem::path>& sources) {
    namespace fs = std::filesystem;
    std::vector<std::string> lines;
    auto add = [&](const fs::path& p) {
        std::error_code ec;
        if (!fs::is_regular_file(p, ec)) return;
        const uintmax_t size = fs::file_size(p, ec);
        const auto time = fs::last_write_time(p, ec).time_since_epoch().count();
        lines.push_back(p.string() + " " + std::to_string(size) + " " + std::to_string(static_cast<long long>(time)) + "\n");
    };
    for (const fs::path& source : sources) {
        add(source);
        std::error_code ec;
        for (fs::recursive_directory_iterator it(source, ec), end; !ec && it != end; it.increment(ec)) add(it->path());
    }
    std::sort(lines.begin(), lines.end());
    std::string all;
    for (const std::string& line : lines) all += line;
    return all;
}

bool DamagedPlane() {
    std::vector<uint8_t> zip;
    for (const char* name : campaign::kPlaneNames)
        if (dlc::ReadPlane(name, zip) == dlc::Plane::Damaged) return true;
    return false;
}

// which packs are imported now, so that one taken out of <data>/dlc/installed, or swapped, counts as a change too
std::string Installed() {
    std::vector<std::filesystem::path> packs;
    std::error_code ec;
    const std::filesystem::path store = DataRoot() / "dlc" / "installed";
    for (std::filesystem::recursive_directory_iterator it(store, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename() == "contentmeta.xbx") packs.push_back(it->path().parent_path().filename());
    std::sort(packs.begin(), packs.end());
    std::string s = "installed";
    for (const auto& pack : packs) s += " " + pack.string();
    return s + "\n";
}

// the .zips of the downloads, or their folders, in <data>/dlc are imported when they or the imported packs change, again
// while a plane is damaged, and as long as one of them fails
void ImportWaiting() {
    namespace fs = std::filesystem;
    const fs::path folder = DataRoot() / "dlc", stamp = DataRoot() / "dlc-seen.txt";
    std::vector<fs::path> sources;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename() != "installed" &&
            (it->is_directory(ec) || (HasExtension(it->path(), ".zip") && it->is_regular_file(ec))))
            sources.push_back(it->path());
    if (sources.empty()) return;
    std::sort(sources.begin(), sources.end());
    const std::string now = Listing(sources);
    std::ifstream in(stamp, std::ios::binary);
    if (std::string(std::istreambuf_iterator<char>(in), {}) == now + Installed() && !DamagedPlane()) return;
    in.close();
    bool all = true;
    for (const fs::path& source : sources) {
        const dlc::Result r = dlc::Import(source);
        all = all && r.ok;
        LOGR("dlc: %s: %s", source.filename().string().c_str(), r.message.c_str());
    }
    if (all) std::ofstream(stamp, std::ios::binary | std::ios::trunc) << now << Installed();
    else std::filesystem::remove(stamp, ec);
}

// before the game starts, in the order of the Windows file (common/game_info.cpp)
void Program(std::vector<uint8_t>& xbe) {
    ImportWaiting();
    dlc::Program(xbe);
    campaign_planes::Prepare(xbe);
    campaign_planes::Start(dlc::Prepare());
}
}  // namespace

const app::GameInfo app::kGame = {
    .title = L"Crimson Skies: High Road to Revenge",
    .short_title = L"Crimson Skies",
    .name = L"CrimsonSkies",
    .log = "crimsonskies",
    .settings = "settings.toml",
    .splash = L"splash",
    .missing = L"Pass the game: its disc image (.iso), or the folder with default.xbe.",
    .images = {{"default.xbe", "CrimsonSkies"}},
    .options = {{"cheat_health", &cheats::g_health, nullptr},
                {"cheat_ammo", &cheats::g_ammo, nullptr},
                {"cheat_boost", &cheats::g_boost, nullptr},
                {"cheat_planes", &cheats::g_planes, nullptr},
                {"cheat_money", &cheats::g_money, nullptr},
                {"cheat_tokens", &cheats::g_tokens, nullptr},
                {"cheat_keys", &cheats::g_keys, nullptr},
                {"dlc", &dlc::g_on, nullptr},
                {"campaign_planes", &campaign_planes::g_on, nullptr}},
    .load = nullptr,
    .save = nullptr,
    .init = Startup,
    .loaded = campaign_hooks::Loaded,
    .window = nullptr,
    .message = cheats::Message,
    .ui = nullptr,
    .pad = nullptr,
    .rumble = nullptr,
    .releases = {{"default.xbe", "65f5d29d6ea165fdee110790040a569ca2aa6a5f"},
                 {"default.xbe", "05f06eee9c6d494a94cf8739db9501ad1eba7e0b"}},
    .version = CS_VERSION,
    .program = Program,
};
