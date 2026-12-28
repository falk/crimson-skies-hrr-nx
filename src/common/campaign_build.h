#pragma once
// Makes the downloadable planes flyable in the campaign (campaign_planes.h): three of the game's data files made again
// with the planes in them, from the player's own disc and downloads.
//
// Each plane gets entries of its own, whose names neither the game nor the downloads use; the Fury takes over those of the
// campaign's enemy Furies (a save holds the name), and the enemies move to kEnemyFury. Model, handling, weapon and paint
// are the download's. The downloads were made for
// multiplayer and have no upgrade, price or place in the story, so those are this port's: every plane of the game gains
// 50 top speed, 30 boost speed and 1200 health with its upgrade, and so do these.
//
// Plain C++ without the game or Windows; tools/test_campaign_planes.cpp runs it alone.
#include <functional>
#include <string>
#include <vector>

#include "campaign_tables.h"

namespace campaign {

constexpr int kPlanes = 4;
extern const char* const kPlaneNames[kPlanes];  // "Fury", ..., in the order of their stands
// the disc's enemy Furies, the plain and the upgraded colours, when the player's Fury has their names
inline constexpr const char* kEnemyFury[2] = {"AI_Fury_Cajun_Story", "AI_Fury_Navajo_Story"};

struct Inputs {
    Bytes names;      // ConfigNames.bin
    Bytes bridge;     // PandoraBridge.bin
    Bytes airplanes;  // airplanes.zip
    Bytes data;       // data.zip
    Bytes packs[kPlanes];  // content_pf_<plane>.zip; empty: that plane is left out
};
struct Outputs {
    Bytes bridge, airplanes, data;
};
using Progress = std::function<void(double, const char*)>;  // 0 to 1, and what is being done

// throws std::runtime_error with the reason when it cannot be done
Outputs Build(const Inputs& in, const Progress& progress);

// the title update's autoupdate.zip, whose starting values stand in for data.zip's while the DLC is on: with the planes
// (one bit each) owned from the start here too
Bytes BuildUpdate(const Bytes& names, const Bytes& update, uint32_t planes);

// a plane's entries in the game's tables, as a save names them: two for each plane, the plain and the upgraded one
std::string Entry(int plane, bool upgraded);

}  // namespace campaign
