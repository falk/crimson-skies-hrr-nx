#pragma once
#include <cstdint>

namespace input {
struct Pad;
}

namespace hotas {

extern uint32_t g_player;    // hotas_player: 0 off, 1-4 the player the flight stick(s) fly as
extern uint32_t g_deadzone;  // hotas_deadzone, percent

// GameInfo::load / save: the [hotas] table (device names, axis and button bindings)
void Load(const void* table);
void Save(void* table);
// GameInfo::pad: adds the flight stick's input to that port's report
void Pad(int port, input::Pad& pad);

}  // namespace hotas
