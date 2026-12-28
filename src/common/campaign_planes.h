#pragma once
// A mod, not part of the DLC: the Fury, Firebrand, Hellhound and Vampire of the imported DLC (dlc.h) in the campaign, each
// with an upgrade and its own stand in the hangar. docs/campaign-planes.md says what is official and what is the mod's.
//  - With campaign_planes = true the game reads three of its data files, made again with the planes in them, from
//    mods\campaign-planes in place of the disc's. They are made at the start of the game when they are missing or when the
//    imported packs changed: a second or two, 112 MB. The disc and default.xbe are never written.
//  - With campaign_planes = false, the default, the game is as on the disc. A save keeps the planes and upgrades for when
//    the option is on again; if one of them was selected, the Devastator is flown until then (campaign_hooks.h).
//  - Without the packs, or with another edition of the game, the option does nothing and says so.
//  - CrimsonSkies.exe --prepare --campaign-planes: no window; makes the files and switches the option on. The packs come
//    from an earlier import, else from --dlc-files=<path>. "progress <0-1> <text>" lines, exit 0 when it is done.
//  - --campaign-planes / --no-campaign-planes: on or off for this run.
// Windows only.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace campaign_planes {

extern bool g_on;  // settings.toml campaign_planes
bool On();          // for this run, with the command line's say

bool Wanted();  // --prepare with --campaign-planes on the command line
int Run(const std::string& game);  // the process exit code; game: the settings' game_path, which --game does not change

// finer paint for the planes by the AI textures' upscaler (ai_movies.cpp), kept with those; the plain one is made with the files
bool PaintReady();  // also when there is none to make
// upscale: every picture of one folder into another, four times as large. False with the reason
bool MakePaint(const std::function<bool(const std::filesystem::path&, const std::filesystem::path&)>& upscale, std::string& why);

// which of the four planes are not imported or damaged, for the player; empty with all four
std::string Lacks();

// Once the disc is open and its program read, the title update merged in if it is on, in this order around dlc::Prepare:
// whether the planes can be used, the files made, and with the title update a copy of its data with the planes in it
void Prepare(const std::vector<uint8_t>& xbe);
// the planes put in use, or left out. False: the title update's data could not be put in place, so neither is used
void Start(bool update_good);

}  // namespace campaign_planes
