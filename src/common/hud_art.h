// SPDX-License-Identifier: MIT
// Sharper HUD pictures for the AI textures pack (ai_movies.cpp MakeTextures): which of the game's hud_ pictures are
// redrawn, and the smooth enlargement of the flat icons. Made on the player's PC from the player's own disc.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hud_art {

// Also the menus' small ui_ pictures (buttons, sticks, arrows).
enum class Kind {
    Leave,    // masks, bars, radar backgrounds and the rest: stays the game's
    Smooth,   // flat icons: a few colours, enlarged with smooth edges (no AI)
    Upscale,  // dials, the radar frame and the aiming crosshair: the AI upscaler
    Digit,    // the counter's figures (black on the drum's stripes): redrawn smooth (the AI bent the 9)
};

constexpr uint32_t kScale = 4;

// `lower` is the texture's name in the level bundle, lower case
Kind KindOf(const std::string& lower);

// the largest icon Smooth is for (the game's are 16 and 32 pixels): its working images grow with the square
constexpr uint32_t kSmoothMax = 64;

// w x h BGRA into (w * kScale) x (h * kScale)
std::vector<uint8_t> Smooth(const std::vector<uint8_t>& bgra, uint32_t w, uint32_t h);
// the same for a counter figure
std::vector<uint8_t> Digit(const std::vector<uint8_t>& bgra, uint32_t w, uint32_t h);

}  // namespace hud_art
