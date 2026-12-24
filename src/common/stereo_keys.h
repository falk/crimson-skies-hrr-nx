#pragma once

#include <cstdint>

namespace stereo_keys {
// GameInfo::message: the stereoscopic 3D keys, each with a note on screen. F11 turns it on and off, Ctrl+F11 goes
// through the outputs, Ctrl+F1 / F2 separation, Ctrl+F3 / F4 convergence, Ctrl+F5 / F6 HUD depth, Ctrl+F7 swaps eyes,
// Ctrl+F8 resets the depth
bool Message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);

extern uint32_t g_last_mode;  // the output F11 turns back on: stereo_last_mode in the settings file
const char* ModeLabel(uint32_t mode);  // for the player
void ResetDepth();  // separation, convergence and HUD depth to their defaults; the output and the eyes' order stay
}  // namespace stereo_keys
