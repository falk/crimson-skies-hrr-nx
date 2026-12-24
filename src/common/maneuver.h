// The game's flight maneuvers (Immelmann, Split S, snap rolls, barrel rolls ...) played as stick moves on one key or
// button. The game reads them from the sticks after a click of the right stick (R3); a held input "plays" the move
// so a single press does what the pad needs several movements for. Shared by the keyboard (kbm.cpp) and the flight
// stick (hotas.cpp): each has its own Player and says which maneuvers are held.
#pragma once
#include <cstdint>
#include <string_view>

namespace input {
struct Pad;
}

namespace maneuver {

// the order is the keyboard's action order (kbm.cpp) and the settings keys' (Key())
enum Id : int {
    kImmelmann, kSplitS, kSnapTurn, kPowerClimb, kBackStallLoop, kYoYo, kSnapRollLeft, kSnapRollRight,
    kDoubleSnapLeft, kDoubleSnapRight, kBarrelCw, kBarrelCcw, kDoubleBarrelCw, kDoubleBarrelCcw, kCount
};

const char* Key(int id);  // the name in the settings file ("immelmann", "split_s" ...); nullptr past kCount
int FromKey(std::string_view key);  // -1 if unknown

// the plane hook (cheats.cpp), each frame for each human player's plane: true while a first move plays (the game
// decides on its follow-up, the double or loop part, from the sticks until it ends); "hold" maneuvers hold till then
void PlaneWaiting(bool waiting);

class Player {
public:
    // held[id]: that maneuver's key or button is down now. Writes the maneuver's stick moves and R3 into pad,
    // replacing the sticks while one plays (the Immelmann also replaces them while held).
    void Update(const bool (&held)[kCount], input::Pad& pad);
    void UpdateAt(const bool (&held)[kCount], input::Pad& pad, int64_t now_ms);  // Update with the clock given (tests)
    void Reset();  // stops the maneuver that is playing (the window lost focus, the device went away); held keys stay noted

private:
    const struct Move* playing_ = nullptr;
    int64_t step_since_ = 0, started_ = 0, immelmann_since_ = -1;
    int step_ = 0;
    bool was_down_[kCount] = {};
};

}  // namespace maneuver
