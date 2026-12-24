// Flight stick / HOTAS readings turned into the console controller's report. No SDL in here, so a test can feed
// synthetic readings (tools/test_hotas_map.cpp). hotas.cpp reads the real devices and the settings file.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/input.h"

namespace hotas {

constexpr int kSources = 2;   // the stick, and an optional second device (throttle quadrant, pedals)
constexpr int kMaxAxes = 16;
constexpr int kMaxButtons = 64;

// one device's readings: axes as SDL gives them (-32768..32767), buttons, the first hat (SDL_HAT_* bits)
struct Reading {
    bool present = false;
    int axes = 0;
    int16_t axis[kMaxAxes] = {};
    uint64_t buttons = 0;
    uint8_t hat = 0;
};

enum Target : int { kLX, kLY, kRX, kRY, kLT, kRT, kAxisTargets };

struct AxisBinding {
    int src = -1;  // 0 or 1, -1 unbound
    int index = 0;
    bool invert = false;
    int min = -32768, center = 0, max = 32767;  // calibration: the raw readings at the ends and the middle
};

// pad targets a button can drive: analog A B X Y black white LT RT (0-7), then the pad's buttons bits (dpad up, down,
// left, right, start, back, L3, R3) as 8-15
struct ButtonBinding {
    int target;  // 0-15
    int src;
    int button;  // 0-based
};

struct Config {
    AxisBinding axes[kAxisTargets];
    std::vector<ButtonBinding> buttons;
    std::vector<ButtonBinding> maneuvers;  // target = a maneuver::Id: the button plays that move (none by default)
    int hat_src = 0;  // the hat drives the d-pad; -1 off
    int deadzone = 8;  // percent, centred axes only
};

// -1..1 around the calibrated centre
inline float Normalise(int raw, const AxisBinding& a) {
    float v;
    if (raw < a.center) v = a.center > a.min ? float(raw - a.center) / float(a.center - a.min) : 0.0f;
    else v = a.max > a.center ? float(raw - a.center) / float(a.max - a.center) : 0.0f;
    v = std::clamp(v, -1.0f, 1.0f);
    return a.invert ? -v : v;
}

inline int16_t ToAxis(float v) { return int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); }

// adds the stick's input to the report: the larger deflection wins on the sticks, buttons are OR-ed
inline void Map(const Reading (&r)[kSources], const Config& c, input::Pad& p) {
    bool any = r[0].present || r[1].present;
    if (!any) return;
    p.connected = true;
    float dz = std::clamp(c.deadzone, 0, 90) / 100.0f;
    int16_t* sticks[4] = {&p.lx, &p.ly, &p.rx, &p.ry};
    for (int t = 0; t < kAxisTargets; t++) {
        const AxisBinding& a = c.axes[t];
        if (a.src < 0 || a.src >= kSources || !r[a.src].present || a.index < 0 || a.index >= r[a.src].axes) continue;
        float v = Normalise(r[a.src].axis[a.index], a);
        if (t < kLT) {
            float m = std::fabs(v);
            v = m <= dz ? 0.0f : std::copysign((m - dz) / (1.0f - dz), v);
            // SDL's up is negative; the report's is positive (as input.cpp does for pads)
            if (t == kLY || t == kRY) v = -v;
            int16_t out = ToAxis(v);
            int16_t& dst = *sticks[t];
            if (std::abs(int(out)) > std::abs(int(dst))) dst = out;
        } else {  // a lever or pedal drives a trigger: one end 0, the other 255
            uint8_t out = uint8_t(std::lround((v + 1.0f) * 0.5f * 255.0f));
            uint8_t& dst = p.analog[t == kLT ? 6 : 7];
            dst = std::max(dst, out);
        }
    }
    for (const ButtonBinding& b : c.buttons) {
        if (b.src < 0 || b.src >= kSources || !r[b.src].present || b.button < 0 || b.button >= kMaxButtons) continue;
        if (!(r[b.src].buttons >> b.button & 1)) continue;
        if (b.target < 8) p.analog[b.target] = 0xFF;
        else p.buttons |= uint16_t(1u << (b.target - 8));
    }
    if (c.hat_src >= 0 && c.hat_src < kSources && r[c.hat_src].present) {
        uint8_t h = r[c.hat_src].hat;  // SDL_HAT_UP 1, RIGHT 2, DOWN 4, LEFT 8
        if (h & 1) p.buttons |= 1u << 0;
        if (h & 4) p.buttons |= 1u << 1;
        if (h & 8) p.buttons |= 1u << 2;
        if (h & 2) p.buttons |= 1u << 3;
    }
}

// which maneuvers' buttons are down (held[id], id = a maneuver::Id)
template <size_t N>
inline void HeldManeuvers(const Reading (&r)[kSources], const Config& c, bool (&held)[N]) {
    for (bool& h : held) h = false;
    for (const ButtonBinding& b : c.maneuvers) {
        if (b.target < 0 || b.target >= int(N) || b.src < 0 || b.src >= kSources || !r[b.src].present ||
            b.button < 0 || b.button >= kMaxButtons)
            continue;
        if (r[b.src].buttons >> b.button & 1) held[b.target] = true;
    }
}

// the defaults: stick X/Y steer (left stick); roll and speed are unbound (a throttle lever read as roll would be
// held at full roll: axis numbers differ per device, bind them in [hotas.axes]); triggers, face buttons, start, back
// and the stick clicks on the first buttons. Axis numbers differ per device: the log lists what moves.
inline Config Defaults() {
    Config c;
    c.axes[kLX] = {0, 0};
    c.axes[kLY] = {0, 1};
    // [target, button]: trigger fire RT, secondary LT, boost Y, brake B, A, X, black, white, start, back
    const int map[][2] = {{7, 0}, {6, 1}, {3, 2}, {1, 3}, {0, 4}, {2, 5}, {4, 6}, {5, 7}, {12, 8}, {13, 9}, {15, 10}, {14, 11}};
    for (auto& m : map) c.buttons.push_back({m[0], 0, m[1]});
    return c;
}

}  // namespace hotas
