#pragma once
// What the game's own code needs for more than ten planes in the hangar, and for a save whose plane is not there
// (campaign_planes.h switches it; without that nothing changes). The hooks are in config/game.toml.
#include <cstdint>
#include <initializer_list>
#include <vector>

struct X86Context;

namespace campaign_hooks {

struct Place {
    uint32_t disc, update;  // the same instruction in the disc's program and in the one with the title update merged in
    std::initializer_list<uint8_t> bytes;
};
// is the place as in the known versions of the program; where: its address in this one
bool Holds(const std::vector<uint8_t>& xbe, const Place& place, uint32_t& where);

// a text in the game's memory against ASCII text, ignoring case
bool StartsWith(const uint8_t* s, const char* text);
bool Is(const uint8_t* s, const char* text);

// is every place that is changed as in the known versions of the program, on its own or with the title update merged in
bool Fits(const std::vector<uint8_t>& xbe);
// planes: one bit for each plane (campaign_build.h) that is there; each has a stand of its own
void Set(uint32_t planes);
void Loaded();  // GameInfo::loaded: the program is in memory and has not started

// at getVar's return, before the cheats: true when it answered for the player's selected plane
bool GetVar(X86Context& ctx, uint8_t* base);
void SetVar(X86Context& ctx, uint8_t* base);  // at setVar's entry

}  // namespace campaign_hooks
