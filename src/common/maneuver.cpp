#include "maneuver.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>

#include "core/input.h"

namespace maneuver {

// A step with hold set lasts at least ms, as long as the key is held, and as long as the first move plays (the game
// picks the follow-up, the double or loop part, from the sticks in its last 0.5 s, up to its very end; see
// PlaneWaiting), at most kHoldMax; the others last exactly ms, so a "push" key held down doesn't turn into the "hold"
// maneuver. Sticks: left, right; up is +1, down -1.
struct Step {
    int ms;
    bool hold;
    float lx, ly, rx, ry;
};

struct Move {
    int id;
    Step steps[4];
    int count;
};

namespace {

// the "hold" maneuvers (double snaps, double barrels, back stall loop, yo-yo) fell back to the plain one when the key
// was only tapped (reported on r/recomps by Plenty_Group6674): a fixed hold ended before the first move did, so a tap
// now holds until the first move has ended. kHold covers the moment before the first move starts.
constexpr int kPush = 200, kHold = 400, kHoldMax = 5000;
const Move kMoves[] = {
    {kSplitS, {{kPush, false, 0, 1, 0, 1}}, 1},
    {kSnapTurn, {{kPush, false, 0, 1, 0, -1}}, 1},
    {kPowerClimb, {{kPush, false, 0, -1, 0, 1}}, 1},
    // hold the left stick down, push the right stick up, then push the left stick down again
    {kBackStallLoop, {{kPush, false, 0, -1, 0, 1}, {kHold, true, 0, -1, 0, 0}, {150, false, 0, 0, 0, 0},
                      {kPush, false, 0, -1, 0, 0}}, 4},
    // the left stick down, then held up as the nose rises, with the right stick up
    {kYoYo, {{kPush, false, 0, -1, 0, 1}, {kHold, true, 0, 1, 0, 1}}, 2},
    {kSnapRollLeft, {{kPush, false, -1, 0, -1, 0}}, 1},
    {kSnapRollRight, {{kPush, false, 1, 0, 1, 0}}, 1},
    {kDoubleSnapLeft, {{kHold, true, -1, 0, -1, 0}}, 1},
    {kDoubleSnapRight, {{kHold, true, 1, 0, 1, 0}}, 1},
    {kBarrelCw, {{kPush, false, -1, 0, 1, 0}}, 1},
    {kBarrelCcw, {{kPush, false, 1, 0, -1, 0}}, 1},
    {kDoubleBarrelCw, {{kHold, true, -1, 0, 1, 0}}, 1},
    {kDoubleBarrelCcw, {{kHold, true, 1, 0, -1, 0}}, 1},
};

const char* const kKeys[kCount] = {"immelmann", "split_s", "snap_turn", "power_climb", "back_stall_loop", "yo_yo",
                                   "snap_roll_left", "snap_roll_right", "double_snap_left", "double_snap_right",
                                   "barrel_cw", "barrel_ccw", "double_barrel_cw", "double_barrel_ccw"};

// when a human player's plane last had a first move playing (ms, 0 never). One for all players: in split-screen
// another player's move can stretch a hold, up to kHoldMax.
std::atomic<int64_t> g_waiting_ms{0};

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// the plane hook runs every frame (paused, it doesn't: the hold ends)
bool Waiting(int64_t now_ms) { return now_ms - g_waiting_ms.load(std::memory_order_relaxed) < 150; }

int16_t Axis(float v) { return int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); }

}  // namespace

const char* Key(int id) { return id >= 0 && id < kCount ? kKeys[id] : nullptr; }

int FromKey(std::string_view key) {
    for (int i = 0; i < kCount; i++)
        if (key == kKeys[i]) return i;
    return -1;
}

void PlaneWaiting(bool waiting) {
    if (waiting) g_waiting_ms.store(NowMs(), std::memory_order_relaxed);
}

void Player::Reset() {
    playing_ = nullptr;  // as before: a key held across it does not start the move again
}

void Player::Update(const bool (&held)[kCount], input::Pad& p) { UpdateAt(held, p, NowMs()); }

void Player::UpdateAt(const bool (&held)[kCount], input::Pad& p, int64_t now_ms) {
    // Immelmann: both sticks pulled back, then the right stick clicked (R3) while they are held
    if (held[kImmelmann]) {
        if (immelmann_since_ < 0) immelmann_since_ = now_ms;
        p.ly = Axis(-1.0f);
        p.ry = Axis(-1.0f);
        if (now_ms - immelmann_since_ >= 100) p.buttons |= uint16_t(1u << 7);  // the click a moment after the sticks
    } else {
        immelmann_since_ = -1;
    }

    // the other maneuvers: a press starts the maneuver's stick moves, which then play out on their own
    for (const Move& m : kMoves) {
        bool d = held[m.id];
        if (d && !was_down_[m.id] && !playing_) {
            playing_ = &m;
            step_ = 0;
            step_since_ = started_ = now_ms;
        }
        was_down_[m.id] = d;
    }
    while (playing_) {
        const Step& s = playing_->steps[step_];
        int64_t t = now_ms - step_since_;
        if (t < s.ms || (s.hold && t < kHoldMax && (held[playing_->id] || Waiting(now_ms)))) {
            p.lx = Axis(s.lx);
            p.ly = Axis(s.ly);
            p.rx = Axis(s.rx);
            p.ry = Axis(s.ry);
            if (now_ms - started_ < 100) p.buttons |= uint16_t(1u << 7);  // R3 clicked as the sticks move
            break;
        }
        step_since_ = s.hold ? now_ms : step_since_ + s.ms;  // a held step ends now, at the key's release
        if (++step_ >= playing_->count) playing_ = nullptr;
    }
}

}  // namespace maneuver
