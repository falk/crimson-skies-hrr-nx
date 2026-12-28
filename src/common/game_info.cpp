#include "app/app.h"
#include "ai_movies.h"
#include "campaign_hooks.h"
#include "campaign_planes.h"
#include "cheats.h"
#include "dlc.h"
#include "feedback.h"
#include "fps_overlay.h"
#include "frame_rate.h"
#include "hotas.h"
#include "kbm.h"
#include "launcher.h"
#include "quit_box.h"
#include "save_job.h"
#include "stereo_keys.h"
#include "store_job.h"
#include "updater.h"
#include "widescreen.h"

#include <cstdlib>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")

namespace {
// --game <path> or --game=<path>: the game for this run (a disc image, or the folder with default.xbe), for
// launchers and shortcuts. It takes game_path's place; without it nothing changes.
bool GameArgument() {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    std::wstring path;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"--game" && i + 1 < argc) path = argv[++i];
        else if (a.rfind(L"--game=", 0) == 0) path = a.substr(7);
    }
    LocalFree(argv);
    if (path.empty()) return false;
    int n = WideCharToMultiByte(CP_UTF8, 0, path.c_str(), int(path.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, path.c_str(), int(path.size()), utf8.data(), n, nullptr, nullptr);
    app::Get().game_path = utf8;
    return true;
}

// the launcher first, which may change any setting; then what depends on the settings
void Startup() {
    save_job::Defer();  // before the steps below, which may end the program
    // --import-dlc: the DLC import, no game; first, as the setup step may have more to do, and as it saves the settings,
    // where the game of --game does not belong
    int failed = 0;
    if (dlc::Wanted()) {
        failed = dlc::Run();
        const bool more = store_job::Wanted() || dlc::HasArgument(L"--ai-movies") || dlc::HasArgument(L"--ai-textures") ||
                          campaign_planes::Wanted();
        if (!more) std::exit(failed);  // the other steps do not need the DLC
    }
    const std::string own = app::Get().game_path;
    bool named = GameArgument();
    if (store_job::Wanted()) {  // --import-store: the Xbox Store conversion, no game; the planes after it, as they need one
        std::string image;
        int rc = store_job::Run(image);
        if (!rc && campaign_planes::Wanted()) {
            if (!image.empty()) app::Get().game_path = image;  // --game may name the Store package
            rc = campaign_planes::Run(own);
        }
        std::exit(rc || failed);
    }
    if (named) store_job::FromGameArgument(app::Get().game_path);  // --game named a Store package: imported first
    if (campaign_planes::Wanted()) {  // --prepare --campaign-planes: the planes' files, no game; it saves the settings too
        failed |= campaign_planes::Run(own);
        if (!dlc::HasArgument(L"--ai-movies") && !dlc::HasArgument(L"--ai-textures")) std::exit(failed);
    }
    if (ai_movies::Wanted()) std::exit(ai_movies::Run() || failed);  // the setup step (AI cutscenes) alone, no game
    updater::Cleanup();  // what an update left: the previous version's files
    if (launcher::Wanted() && !launcher::Run()) std::exit(0);
    frame_rate::Init();
}

// the image in memory, before its entry point runs: a save import, then what the campaign planes set in it
void Loaded() {
    save_job::Loaded();
    campaign_hooks::Loaded();
}

// The game's program before it is translated: with the DLC on, the title update merged in, if its data is there too. The
// campaign planes check that program and may change the update's data, so all of it is decided before anything is used
void Program(std::vector<uint8_t>& xbe) {
    const std::vector<uint8_t> before = xbe;
    dlc::Program(xbe);
    campaign_planes::Prepare(xbe);
    const bool good = dlc::Prepare();
    if (!good) xbe = before;
    campaign_planes::Start(good);
}

// window messages: the quit box first, then the 3D keys (some are Ctrl with a key of the others), the FPS overlay's
// key and the cheat keys, then the mouse
bool Message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    return quit_box::Message(hwnd, msg, wp, lp, result) || stereo_keys::Message(hwnd, msg, wp, lp, result) ||
           fps_overlay::Message(hwnd, msg, wp, lp, result) || cheats::Message(hwnd, msg, wp, lp, result) ||
           kbm::Message(hwnd, msg, wp, lp, result);
}

// each polled pad: keyboard and mouse added to their player, then the trigger rumble reads what is held
void LoadMore(const void* table) {
    kbm::Load(table);
    hotas::Load(table);
}

void SaveMore(void* table) {
    kbm::Save(table);
    hotas::Save(table);
}

void Pad(int port, input::Pad& pad) {
    hotas::Pad(port, pad);  // a flight stick first: the keyboard and mouse add to it
    kbm::Pad(port, pad);
    quit_box::Pad(port, pad);  // may take the whole pad from the game
    feedback::Pad(port, pad);
}

// each frame's ImGui: the cursor rule, then the FPS overlay and the quit box
void Ui(double fps) {
    kbm::Ui();
    fps_overlay::Draw(fps);
    quit_box::Draw();
}

// each rumble the game sets: none while the keyboard and mouse are in use, else the stronger crashes and triggers
void Rumble(int port, uint16_t& left, uint16_t& right) {
    if (kbm::MuteRumble(port)) {
        left = right = 0;
        return;
    }
    feedback::Rumble(port, left, right);
}
}  // namespace

// what the runtime asks of the game; strings must be set, hooks may stay null
const app::GameInfo app::kGame = {
    .title = L"Crimson Skies: High Road to Revenge",  // window and splash
    .short_title = L"Crimson Skies",      // message boxes
    .name = L"CrimsonSkies",              // window classes, crash dumps, handover event
    .log = "crimsonskies",                // log file prefix
    .settings = "settings.toml",          // settings file beside the exe
    .splash = L"splash",                  // optional splash.png or splash.bmp beside the exe
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe with its folders beside it.",
    .images = {{"default.xbe", "CrimsonSkies"}},  // each recompiled xbe and its exe, for title launches
    .options = {{"show_fps", &fps_overlay::g_show, nullptr},  // F2 toggles it in game
                {"stereo_last_mode", nullptr, &stereo_keys::g_last_mode},  // the 3D output F11 turns back on
                {"game_fps", nullptr, &frame_rate::g_fps},    // 30 (original) to 240
                {"camera_sway", nullptr, &frame_rate::g_sway},  // turbulence sway of the camera, percent
                {"launcher", &launcher::g_show, nullptr},     // the pre-game launcher
                {"dlc", &dlc::g_on, nullptr},                 // the imported DLC: planes, maps and modes
                {"campaign_planes", &campaign_planes::g_on, nullptr},  // the DLC's planes in the campaign
                {"check_updates", &updater::g_check, nullptr},  // the launcher asks GitHub for a newer release
                {"impulse_triggers", &feedback::g_triggers, nullptr},  // trigger motors follow the game's rumble
                {"crash_rumble", &feedback::g_crash, nullptr},         // collisions held and faded
                {"fov", nullptr, &widescreen::g_fov},
                {"draw_distance", nullptr, &widescreen::g_draw_distance},  // far clip, percent of the original
                {"input_device", nullptr, &kbm::g_device},        // 0 auto, 1 controller, 2 keyboard and mouse
                {"mouse_mode", nullptr, &kbm::g_mouse_mode},      // 0 off, 1 left stick, 2 right stick
                {"mouse_sensitivity", nullptr, &kbm::g_mouse},    // percent
                {"mouse_pitch", &kbm::g_mouse_pitch, nullptr},    // the mouse pitches as well as turns
                {"keyboard_player", nullptr, &kbm::g_player},     // 1-4: the player the keyboard and mouse fly as, 2-4 for local multiplayer
                {"hotas_player", nullptr, &hotas::g_player},      // 0 off, 1-4: the player a flight stick / HOTAS flies as
                {"hotas_deadzone", nullptr, &hotas::g_deadzone},  // percent, stick axes
                {"cheat_health", &cheats::g_health, nullptr},     // the game's god cheat at every spawn
                {"cheat_ammo", &cheats::g_ammo, nullptr},         // secondary weapons stay full
                {"cheat_boost", &cheats::g_boost, nullptr},       // boost never runs out
                {"cheat_planes", &cheats::g_planes, nullptr},     // every plane unlocked (not saved)
                {"cheat_money", &cheats::g_money, nullptr},       // 999,999 money, spending costs nothing (not saved)
                {"cheat_tokens", &cheats::g_tokens, nullptr},     // 999 upgrade tokens, upgrades cost none (not saved)
                {"cheat_keys", &cheats::g_keys, nullptr}},        // F5-F10 toggle the cheats in game
    .load = LoadMore,                      // reads more from the settings file's toml::table
    .save = SaveMore,                      // writes more into it
    .init = Startup,                      // after the settings load, before the window and boot
    .loaded = Loaded,                     // image in memory, before its entry point runs
    .window = nullptr,                    // the game window is up
    .message = Message,      // window messages first; true takes one
    .ui = Ui,              // ImGui drawing each frame
    .pad = Pad,                 // changes a polled pad
    .rumble = Rumble,           // changes a rumble before it is set
    // the untouched USA retail xbe (Microsoft's section digests intact). The port was recompiled from a copy that
    // extract-xiso's default media patch had changed (one jge made a jmp in the disc check, file offset 0x1B86CF,
    // sha1 bc4a99ad...); the code is otherwise the same, at the same addresses, so the same config runs both
    // the second: the Australian Xbox Store copy (issue #24). Same sections, header and remaining bytes as the
    // untouched USA xbe; only the signature and certificate differ (region 4, version 3)
    .releases = {{"default.xbe", "65f5d29d6ea165fdee110790040a569ca2aa6a5f"},
                 {"default.xbe", "05f06eee9c6d494a94cf8739db9501ad1eba7e0b"}},
    .version = CS_VERSION,  // the log's first line
    .program = Program,
};
