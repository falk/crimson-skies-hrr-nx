// Flight sticks and HOTAS (hotas_player 1-4, off by default). The game only reads Xbox controllers, so a stick that
// SDL knows only as a plain joystick (no gamepad mapping: that is every HOTAS) is read here and added to that player's
// report; the mapping itself is hotas_map.h. A stick, throttle and pedals that are one USB device or two work: source
// 1 is the stick, source 2 a second device. Axis and button numbers differ per device, so the log lists each device
// and the first move of every axis and button ("hotas: stick axis 3 moved"); bindings are in the settings file's
// [hotas] table (docs/hotas.md). Pads SDL has a mapping for stay on the normal controller path.
#include "hotas.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include <toml++/toml.hpp>

#include "core/log.h"
#include "hotas_map.h"
#include "maneuver.h"

namespace hotas {

uint32_t g_player = 0;
uint32_t g_deadzone = 8;

namespace {

std::mutex g_lock;
Config g_cfg = Defaults();
std::string g_name[kSources];  // [hotas] device / device2: part of the device's name (empty: automatic)

struct Device {
    SDL_Joystick* js = nullptr;
    SDL_JoystickID id = 0;
    int16_t first[kMaxAxes] = {};
    bool axis_logged[kMaxAxes] = {};
    uint64_t button_logged = 0;
};
Device g_dev[kSources];
uint64_t g_scan = 0, g_failed_clear = 0;
std::string g_listed;
std::vector<SDL_JoystickID> g_failed[kSources];  // a device that would not open is skipped for that source

const char* const kTargets[16] = {"a", "b", "x", "y", "black", "white", "lt", "rt", "up", "down", "left", "right",
                                  "start", "back", "l3", "r3"};
const char* const kAxisNames[kAxisTargets] = {"lx", "ly", "rx", "ry", "lt", "rt"};

bool Contains(const char* hay, const std::string& needle) {
    if (needle.empty()) return true;
    std::string h = hay ? hay : "";
    for (char& c : h) c = char(std::tolower((unsigned char)c));
    std::string n = needle;
    for (char& c : n) c = char(std::tolower((unsigned char)c));
    return h.find(n) != std::string::npos;
}

void Close(Device& d) {
    if (d.js) SDL_CloseJoystick(d.js);
    d = Device{};
}

void Open(Device& d, SDL_JoystickID id, int src) {
    d.js = SDL_OpenJoystick(id);
    if (!d.js) {
        g_failed[src].push_back(id);
        LOGR("hotas: cannot open device %u: %s", unsigned(id), SDL_GetError());
        return;
    }
    d.id = id;
    for (int i = 0; i < kMaxAxes && i < SDL_GetNumJoystickAxes(d.js); i++) d.first[i] = SDL_GetJoystickAxis(d.js, i);
    const char* n = SDL_GetJoystickName(d.js);
    LOGR("hotas: %s found: %s (%04x:%04x), %d axes, %d buttons, %d hats", src == 0 ? "stick" : "second device",
         n ? n : "", SDL_GetJoystickVendor(d.js), SDL_GetJoystickProduct(d.js), SDL_GetNumJoystickAxes(d.js),
         SDL_GetNumJoystickButtons(d.js), SDL_GetNumJoystickHats(d.js));
}

// once a second: the joysticks SDL has no gamepad mapping for, matched to the two sources; opens and closes as they
// come and go
void Scan() {
    uint64_t now = SDL_GetTicks();
    if (g_scan && now - g_scan < 1000) return;
    g_scan = now;
    if (now - g_failed_clear > 30000) {  // a device that failed to open is tried again after a while
        g_failed_clear = now;
        for (auto& f : g_failed) f.clear();
    }
    int count = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&count);
    if (!ids) return;
    {  // every joystick SDL lists, whenever the list changes: "no stick found" is then explained in the log
        std::string key;
        for (int i = 0; i < count; i++) key += std::to_string(ids[i]) + ",";
        if (key != g_listed) {
            g_listed = key;
            LOGR("hotas: on for player %u, SDL lists %d joystick(s)", g_player, count);
            for (int i = 0; i < count; i++)
                LOGR("hotas:   %s (%04x:%04x), %s", SDL_GetJoystickNameForID(ids[i]) ? SDL_GetJoystickNameForID(ids[i]) : "",
                     SDL_GetJoystickVendorForID(ids[i]), SDL_GetJoystickProductForID(ids[i]),
                     SDL_IsGamepad(ids[i]) ? "a gamepad (not used here)" : "a joystick");
        }
    }
    // a source that is open and still plugged in keeps its device; named sources pick before automatic ones, so a
    // throttle never slips into the stick's place when the stick is unplugged
    SDL_JoystickID want[kSources] = {};
    auto eligible = [&](int s, SDL_JoystickID id) {
        return std::find(g_failed[s].begin(), g_failed[s].end(), id) == g_failed[s].end() && !SDL_IsGamepad(id) && Contains(SDL_GetJoystickNameForID(id), g_name[s]);
    };
    for (int s = 0; s < kSources; s++)  // devices already open keep their slot first
        for (int i = 0; i < count && !want[s]; i++)
            if (g_dev[s].js && ids[i] == g_dev[s].id && eligible(s, ids[i])) {
                // an automatic slot gives the device up when an empty named slot matches it
                bool needed = false;
                for (int o = 0; o < kSources; o++)
                    needed |= o != s && g_name[s].empty() && !g_name[o].empty() && !g_dev[o].js && eligible(o, ids[i]);
                if (!needed) want[s] = ids[i];
            }
    const int order[kSources] = {g_name[0].empty() && !g_name[1].empty() ? 1 : 0,
                                 g_name[0].empty() && !g_name[1].empty() ? 0 : 1};
    for (int s : order) {  // then named sources before automatic ones
        auto taken = [&](SDL_JoystickID id) {
            for (int o = 0; o < kSources; o++)
                if (o != s && want[o] == id) return true;
            return false;
        };
        for (int i = 0; i < count && !want[s]; i++)
            if (eligible(s, ids[i]) && !taken(ids[i])) want[s] = ids[i];
    }
    SDL_free(ids);
    for (int s = 0; s < kSources; s++) {
        if (g_dev[s].js && g_dev[s].id != want[s]) {
            LOGR("hotas: %s unplugged", s == 0 ? "stick" : "second device");
            Close(g_dev[s]);
        }
        if (!g_dev[s].js && want[s]) Open(g_dev[s], want[s], s);
        if (!g_dev[s].js && want[s]) {
            // it would not open: a device kept by an automatic source that this named source could use is matched
            // again at the next poll; healthy devices otherwise keep their slots
            for (int o = 0; o < kSources; o++)
                if (o != s && g_dev[o].js && !g_name[s].empty() && g_name[o].empty() &&
                    std::find(g_failed[s].begin(), g_failed[s].end(), g_dev[o].id) == g_failed[s].end() &&
                    Contains(SDL_GetJoystickName(g_dev[o].js), g_name[s]))
                    Close(g_dev[o]);
            g_scan = 0;
            return;
        }
    }
}

void Read(int s, Reading& r) {
    Device& d = g_dev[s];
    if (!d.js || !SDL_JoystickConnected(d.js)) return;
    r.present = true;
    r.axes = std::min(SDL_GetNumJoystickAxes(d.js), kMaxAxes);
    for (int i = 0; i < r.axes; i++) {
        r.axis[i] = SDL_GetJoystickAxis(d.js, i);
        if (!d.axis_logged[i] && std::abs(int(r.axis[i]) - int(d.first[i])) > 16000) {
            d.axis_logged[i] = true;
            LOGR("hotas: %s axis %d moved (%d to %d)", s == 0 ? "stick" : "second device", i, d.first[i], r.axis[i]);
        }
    }
    int nb = std::min(SDL_GetNumJoystickButtons(d.js), kMaxButtons);
    for (int i = 0; i < nb; i++)
        if (SDL_GetJoystickButton(d.js, i)) {
            r.buttons |= 1ull << i;
            if (!(d.button_logged >> i & 1)) {
                d.button_logged |= 1ull << i;
                LOGR("hotas: %s button %d pressed", s == 0 ? "stick" : "second device", i);
            }
        }
    if (SDL_GetNumJoystickHats(d.js) > 0) r.hat = SDL_GetJoystickHat(d.js, 0);
}

// one button entry of the settings file: a button number (the stick) or "device:button", both whole numbers
bool ParseButton(const toml::node& v, int& src, int& btn) {
    src = 0;
    btn = -1;
    if (auto n = v.value<int64_t>()) btn = *n >= 0 && *n < kMaxButtons ? int(*n) : -1;
    else if (auto s = v.value<std::string>()) {
        const char* e = s->data() + s->size();
        int d = 0, b = 0;
        auto r1 = std::from_chars(s->data(), e, d);
        if (r1.ec == std::errc() && r1.ptr < e && *r1.ptr == ':') {
            auto r2 = std::from_chars(r1.ptr + 1, e, b);
            if (r2.ec == std::errc() && r2.ptr == e && d >= 1 && d <= kSources && b >= 0 && b < kMaxButtons) {
                src = d - 1;
                btn = b;
            }
        }
    }
    return btn >= 0;
}

maneuver::Player g_player_moves;  // the maneuver buttons' moves

int TargetIndex(const std::string& s) {
    for (int i = 0; i < 16; i++)
        if (s == kTargets[i]) return i;
    return -1;
}

}  // namespace

void Load(const void* table) {
    const auto& t = *static_cast<const toml::table*>(table);
    const toml::table* h = t["hotas"].as_table();
    std::lock_guard lock(g_lock);
    g_cfg = Defaults();
    g_player_moves.Reset();
    g_name[0].clear();
    g_name[1].clear();
    g_scan = 0;
    for (int s = 0; s < kSources; s++) {  // the devices are matched again against the new filters
        Close(g_dev[s]);
        g_failed[s].clear();
    }
    if (g_player > 4) g_player = 0;
    g_deadzone = std::min(g_deadzone, 90u);
    g_cfg.deadzone = int(g_deadzone);
    if (!h) return;
    g_name[0] = (*h)["device"].value_or(std::string());
    g_name[1] = (*h)["device2"].value_or(std::string());
    int64_t hs = (*h)["hat_device"].value_or(int64_t(1));  // 1 stick, 2 second device, 0 no hat
    g_cfg.hat_src = hs >= 0 && hs <= kSources ? int(hs) - 1 : -1;
    if (const toml::table* ax = (*h)["axes"].as_table()) {
        for (int i = 0; i < kAxisTargets; i++) {
            const toml::table* a = (*ax)[kAxisNames[i]].as_table();
            if (!a) continue;
            AxisBinding b;
            int64_t dev = (*a)["device"].value_or(int64_t(1)), idx = (*a)["axis"].value_or(int64_t(-1));
            if (dev < 1 || dev > kSources || idx < 0 || idx >= kMaxAxes) idx = -1;  // unbound
            b.src = idx < 0 ? -1 : int(dev) - 1;
            b.index = int(std::max<int64_t>(idx, 0));
            b.invert = (*a)["invert"].value_or(false);
            int64_t lo = (*a)["min"].value_or(int64_t(-32768)), mid = (*a)["center"].value_or(int64_t(0)),
                    hi = (*a)["max"].value_or(int64_t(32767));
            if (lo >= -32768 && hi <= 32767 && lo < mid && mid < hi) {  // else the full range
                b.min = int(lo);
                b.center = int(mid);
                b.max = int(hi);
            }
            g_cfg.axes[i] = b;
        }
    }
    if (const toml::table* bt = (*h)["buttons"].as_table()) {
        // a [hotas.buttons] table replaces the defaults whole: target = [button numbers], or "device:button" strings
        g_cfg.buttons.clear();
        for (const auto& [key, val] : *bt) {
            int target = TargetIndex(std::string(key.str()));
            const toml::array* arr = val.as_array();
            if (target < 0 || !arr) continue;
            for (const auto& v : *arr) {
                int src, btn;
                if (ParseButton(v, src, btn)) g_cfg.buttons.push_back({target, src, btn});
            }
        }
    }
    g_cfg.maneuvers.clear();  // [hotas.maneuvers]: maneuver name = [buttons], like [hotas.buttons]
    if (const toml::table* mt = (*h)["maneuvers"].as_table()) {
        for (const auto& [key, val] : *mt) {
            int id = maneuver::FromKey(key.str());
            const toml::array* arr = val.as_array();
            if (id < 0 || !arr) continue;
            for (const auto& v : *arr) {
                int src, btn;
                if (ParseButton(v, src, btn)) g_cfg.maneuvers.push_back({id, src, btn});
            }
        }
    }
}

// the settings file gets only what differs from the defaults, so a later default fix still reaches users who never
// changed it (and a user who never used the feature gets no [hotas] table at all)
void Save(void* table) {
    auto& t = *static_cast<toml::table*>(table);
    std::lock_guard lock(g_lock);
    const Config def = Defaults();
    toml::table h;
    if (!g_name[0].empty()) h.insert_or_assign("device", g_name[0]);
    if (!g_name[1].empty()) h.insert_or_assign("device2", g_name[1]);
    if (g_cfg.hat_src != def.hat_src) h.insert_or_assign("hat_device", g_cfg.hat_src + 1);
    toml::table ax;
    for (int i = 0; i < kAxisTargets; i++) {
        const AxisBinding &b = g_cfg.axes[i], &d = def.axes[i];
        if (b.src == d.src && (b.src < 0 || (b.index == d.index && b.invert == d.invert && b.min == d.min &&
                                             b.center == d.center && b.max == d.max)))
            continue;
        toml::table a;
        a.insert_or_assign("device", b.src + 1 > 0 ? b.src + 1 : 1);
        a.insert_or_assign("axis", b.src < 0 ? -1 : b.index);
        a.insert_or_assign("invert", b.invert);
        a.insert_or_assign("min", b.min);
        a.insert_or_assign("center", b.center);
        a.insert_or_assign("max", b.max);
        ax.insert_or_assign(kAxisNames[i], std::move(a));
    }
    if (ax.size()) h.insert_or_assign("axes", std::move(ax));
    bool same = g_cfg.buttons.size() == def.buttons.size();
    for (size_t i = 0; same && i < def.buttons.size(); i++)
        same = g_cfg.buttons[i].target == def.buttons[i].target && g_cfg.buttons[i].src == def.buttons[i].src &&
               g_cfg.buttons[i].button == def.buttons[i].button;
    if (!same) {
        toml::table bt;
        for (int i = 0; i < 16; i++) {
            toml::array arr;
            for (const ButtonBinding& b : g_cfg.buttons)
                if (b.target == i) arr.push_back(std::to_string(b.src + 1) + ":" + std::to_string(b.button));
            if (arr.size()) bt.insert_or_assign(kTargets[i], std::move(arr));
        }
        h.insert_or_assign("buttons", std::move(bt));
    }
    if (!g_cfg.maneuvers.empty()) {
        toml::table mt;
        for (int i = 0; i < maneuver::kCount; i++) {
            toml::array arr;
            for (const ButtonBinding& b : g_cfg.maneuvers)
                if (b.target == i) arr.push_back(std::to_string(b.src + 1) + ":" + std::to_string(b.button));
            if (arr.size()) mt.insert_or_assign(maneuver::Key(i), std::move(arr));
        }
        if (mt.size()) h.insert_or_assign("maneuvers", std::move(mt));
    }
    if (h.size()) t.insert_or_assign("hotas", std::move(h));
    else t.erase("hotas");
}

void Pad(int port, input::Pad& pad) {
    if (g_player == 0 || port != int(std::min(g_player, 4u)) - 1) return;
    std::lock_guard lock(g_lock);
    Scan();
    Reading r[kSources];
    SDL_LockJoysticks();  // one snapshot: no update or unplug between an axis and a button
    for (int s = 0; s < kSources; s++) Read(s, r[s]);
    SDL_UnlockJoysticks();
    g_cfg.deadzone = int(g_deadzone);
    Map(r, g_cfg, pad);
    if (!r[0].present && !r[1].present) g_player_moves.Reset();  // unplugged: a move does not carry on
    bool held[maneuver::kCount];
    HeldManeuvers(r, g_cfg, held);
    g_player_moves.Update(held, pad);
}

}  // namespace hotas
