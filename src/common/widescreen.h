#pragma once
#include <cstdint>

namespace widescreen {
extern uint32_t g_fov;  // the settings file's fov: the view's width and height in percent of the original's
uint32_t Fov();         // g_fov clamped to 80..130
extern uint32_t g_draw_distance;  // the settings file's draw_distance: the level's far clip in percent, 100 the original
uint32_t DrawDistance();          // clamped to 100..400 (draw_distance.cpp)
}  // namespace widescreen
