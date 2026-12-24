// Linux milestone M0: what the runtime asks of the game, without the Windows only launcher, updater, keyboard and
// mouse, flight stick, overlays and Store import (src/common/game_info.cpp is the Windows file). Settings keep their
// defaults: no options, no settings file.
#include "app/game_info.h"
#include "common/frame_rate.h"

namespace {
void Startup() { frame_rate::Init(); }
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
    .options = {},
    .load = nullptr,
    .save = nullptr,
    .init = Startup,
    .loaded = nullptr,
    .window = nullptr,
    .message = nullptr,
    .ui = nullptr,
    .pad = nullptr,
    .rumble = nullptr,
    .releases = {{"default.xbe", "65f5d29d6ea165fdee110790040a569ca2aa6a5f"}},
    .version = CS_VERSION,
};
