// What the runtime asks of the game on the Switch: src/common/game_info.cpp without the Windows parts (launcher,
// keyboard and mouse, the ImGui FPS overlay)
#include "app/app.h"
#include "cheats.h"
#include "feedback.h"
#include "frame_rate.h"
#include "widescreen.h"

namespace {
void Startup() { frame_rate::Init(); }
}  // namespace

const app::GameInfo app::kGame = {
    .title = L"Crimson Skies: High Road to Revenge",
    .short_title = L"Crimson Skies",
    .name = L"CrimsonSkies",
    .log = "crimsonskies",
    .settings = "settings.toml",
    .splash = nullptr,
    .missing = L"Put the game's files (default.xbe and its folders) in sdmc:/switch/crimsonskies/game.",
    .images = {{"default.xbe", "CrimsonSkies"}},
    .options = {{"game_fps", nullptr, &frame_rate::g_fps},        // 30 (original) or 60
                {"camera_sway", nullptr, &frame_rate::g_sway},    // turbulence sway of the camera, percent
                {"hd_rumble", &feedback::g_triggers, nullptr},    // directional accents on the game's vibration
                {"crash_rumble", &feedback::g_crash, nullptr},    // collisions held and faded
                {"fov", nullptr, &widescreen::g_fov},             // field of view, percent of the original
                {"draw_distance", nullptr, &widescreen::g_draw_distance},
                {"cheat_health", &cheats::g_health, nullptr},     // the game's god cheat at every spawn
                {"cheat_ammo", &cheats::g_ammo, nullptr},         // secondary weapons stay full
                {"cheat_boost", &cheats::g_boost, nullptr},       // boost never runs out
                {"cheat_planes", &cheats::g_planes, nullptr},     // every plane unlocked (not saved)
                {"cheat_money", &cheats::g_money, nullptr},       // 999,999 money, spending costs nothing (not saved)
                {"cheat_tokens", &cheats::g_tokens, nullptr}},    // 999 upgrade tokens, upgrades cost none (not saved)
    .load = nullptr,
    .save = nullptr,
    .init = Startup,
    .loaded = nullptr,
    .window = nullptr,
    .message = nullptr,
    .ui = nullptr,
    .pad = feedback::Pad,
    .rumble = feedback::Rumble,
};
