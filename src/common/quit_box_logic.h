// The quit box's rules, apart from Windows and ImGui so a test can drive it (quit_box.cpp).
// Back + Start held for kHoldMs, or Ctrl + Alt on the keyboard for kKeyHoldMs, opens the box. While it is open every pad reads neutral and the d-pad or left stick
// picks, A confirms, B closes. After it closes, each button or trigger still held is kept from the game until it is
// released, so the A or B that answered the box doesn't act in the game too.
#pragma once
#include <cstdint>

#include "core/input.h"

namespace quit_box {

constexpr uint16_t kDpadLeft = 0x04, kDpadRight = 0x08, kStart = 0x10, kBack = 0x20;
constexpr uint8_t kPressed = 0x40;       // an analog button past this is down
constexpr int16_t kStickPick = 16000;    // the left stick past this picks
constexpr int64_t kHoldMs = 2000;        // Back + Start held this long opens the box
constexpr int64_t kKeyHoldMs = 3000;     // and Ctrl + Alt this long

struct Logic {
    bool open = false;
    bool yes = false;       // the picked button; No when the box opens
    bool confirmed = false;  // Yes was chosen: the game is to close
    int64_t keys_since = -1;
    bool keys_used = false;  // this hold of Ctrl + Alt has opened the box already, or was there while it was open

    struct Port {
        int64_t chord_since = -1;
        bool chord_used = false;  // this hold has opened the box already
        int capture = 0;          // polls after closing that still add to held_back
        uint32_t held_back = 0;   // controls kept from the game: buttons in bits 0-7, analog 0-7 in bits 8-15
        uint16_t prev = 0;        // last poll's presses, for edges
        bool deaf = false;        // the next poll answers nothing
    } ports[4];

    void Open() {
        open = true;
        yes = false;
    }

    void Close() {
        if (!open) return;
        open = false;
        // two polls: a pad that closes the box does so on a poll that had no keyboard added yet (kbm stands aside)
        for (Port& p : ports) {
            p.capture = 2;
            p.chord_used = true;  // a chord held now, seen or not while the box was open, must be let go first
        }
    }

    // once a frame: whether Ctrl and Alt are both down with the game in front
    void Keys(bool down, int64_t now) {
        if (!down) {
            keys_since = -1;
            keys_used = false;
            return;
        }
        if (keys_since < 0) keys_since = now;
        if (open) keys_used = true;
        else if (!keys_used && now - keys_since >= kKeyHoldMs) {
            keys_used = true;
            Open();
            // a poll under way may still carry the keyboard's flight keys (kbm looked before the box opened)
            for (Port& p : ports) p.deaf = true;
        }
    }

    void Choose(bool quit) {
        if (!open) return;
        if (quit) confirmed = true;
        else Close();
    }

    void Filter(int port, input::Pad& pad, int64_t now) {
        if (port < 0 || port > 3) return;
        Port& s = ports[port];
        if (!pad.connected) {
            s = Port{};  // a controller plugged back in starts afresh
            return;
        }
        constexpr uint16_t kA = 1, kB = 2, kLeft = 4, kRight = 8;
        uint16_t down = 0;
        if (pad.analog[0] > kPressed) down |= kA;
        if (pad.analog[1] > kPressed) down |= kB;
        if ((pad.buttons & kDpadLeft) || pad.lx < -kStickPick) down |= kLeft;
        if ((pad.buttons & kDpadRight) || pad.lx > kStickPick) down |= kRight;
        uint16_t pressed = uint16_t(down & ~s.prev);
        s.prev = down;
        if (s.deaf) {
            s.deaf = false;
            pressed = 0;
        }

        bool chord = (pad.buttons & kStart) && (pad.buttons & kBack);
        if (!chord) {
            s.chord_since = -1;
            // not while the box is open or just closed: the keyboard reads neutral then though its keys are still held
            if (!open && !s.capture) s.chord_used = false;
        } else if (s.chord_since < 0) {
            s.chord_since = now;
        }

        if (open) {
            if (pressed & kLeft) yes = true;  // Yes is the left button
            if (pressed & kRight) yes = false;
            if (chord) s.chord_used = true;  // held on after closing, it must not open the box again
            if (pressed & kB) Close();
            else if (pressed & kA) Choose(yes);
        } else if (chord && !s.chord_used && now - s.chord_since >= kHoldMs) {
            s.chord_used = true;
            Open();
            for (Port& p : ports) p.deaf = &p != &s;  // as for Ctrl + Alt: another port's poll may be under way
        }

        if (open) {
            Neutral(pad);
            return;
        }
        uint32_t held = pad.buttons & 0xFFu;
        for (int i = 0; i < 8; i++)
            if (pad.analog[i] > kPressed) held |= 0x100u << i;
        if (s.capture) {
            s.capture--;
            s.held_back |= held;
        }
        s.held_back &= held;
        pad.buttons &= uint16_t(~(s.held_back & 0xFFu));
        for (int i = 0; i < 8; i++)
            if (s.held_back & (0x100u << i)) pad.analog[i] = 0;
    }

    static void Neutral(input::Pad& pad) {
        input::Pad idle;
        idle.connected = pad.connected;
        pad = idle;
    }
};

}  // namespace quit_box
