// Tests for the flight stick support without hardware: the mapper with synthetic readings (hotas_map.h), then
// hotas.cpp end to end on SDL virtual joysticks (a stick and a throttle device) with a [hotas] table.
// Build and run: tools/test_hotas.ps1
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <toml++/toml.hpp>

#include "../src/common/hotas.cpp"
#include "../src/common/maneuver.cpp"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); g_fail++; } } while (0)

static hotas::Reading Stick() {
    hotas::Reading r;
    r.present = true;
    r.axes = 4;
    return r;
}

static void MapperTests() {
    using namespace hotas;
    Config c = Defaults();
    c.deadzone = 10;
    Reading r[2] = {Stick(), {}};
    input::Pad p;
    Map(r, c, p);  // centred
    CHECK(p.connected && p.lx == 0 && p.ly == 0 && p.rx == 0);
    r[0].axis[0] = 32767;  // full right -> lx +max
    r[0].axis[1] = -32768;  // forward (SDL negative) -> ly positive, like a pad's stick up
    p = {};
    Map(r, c, p);
    CHECK(p.lx == 32767 && p.ly == 32767);
    r[0].axis[0] = 2000;  // inside the 10% dead zone
    r[0].axis[1] = 32767;  // back -> ly negative
    p = {};
    Map(r, c, p);
    CHECK(p.lx == 0 && p.ly < -32000);
    // dead zone rescales: 55% deflection with 10% dead zone -> 50%
    r[0].axis[0] = int16_t(0.55f * 32767);
    p = {};
    Map(r, c, p);
    CHECK(std::abs(int(p.lx) - 16383) < 200);
    // off-centre calibration: centre 1000, range 0..32000: the centre reads 0, both ends read full
    c.axes[kRX] = {0, 2, false, 0, 1000, 32000};
    r[0].axis[2] = 1000;
    p = {};
    Map(r, c, p);
    CHECK(p.rx == 0);
    r[0].axis[2] = 0;
    p = {};
    Map(r, c, p);
    CHECK(p.rx == -32767);
    r[0].axis[2] = 32000;
    p = {};
    Map(r, c, p);
    CHECK(p.rx == 32767);
    // invert
    c.axes[kRX].invert = true;
    p = {};
    Map(r, c, p);
    CHECK(p.rx == -32767);
    // a throttle lever on the second device drives the right trigger: idle -32768 -> 0, full 32767 -> 255
    c.axes[kRT] = {1, 0};
    Reading t;
    t.present = true;
    t.axes = 1;
    r[1] = t;
    r[1].axis[0] = -32768;
    p = {};
    Map(r, c, p);
    CHECK(p.analog[7] == 0);
    r[1].axis[0] = 32767;
    p = {};
    Map(r, c, p);
    CHECK(p.analog[7] == 255);
    // buttons: 0 -> RT (7), 2 -> Y (3), 8 -> start (bit 4); button 9 -> back (bit 5); hat diagonal up+right
    r[0].buttons = 1ull << 0 | 1ull << 2 | 1ull << 8;
    r[0].hat = 1 | 2;
    r[1].axis[0] = -32768;
    p = {};
    Map(r, c, p);
    CHECK(p.analog[7] == 0xFF && p.analog[3] == 0xFF && (p.buttons & (1 << 4)));
    CHECK((p.buttons & 1) && (p.buttons & 8) && !(p.buttons & 2) && !(p.buttons & 4));
    // an unbound/invalid binding does nothing, a missing stick leaves the pad alone (not connected)
    Reading none[2] = {};
    input::Pad q;
    Map(none, c, q);
    CHECK(!q.connected && q.lx == 0);
    c.axes[kLY] = {0, 9};  // the device has 4 axes
    r[0].axis[1] = 32767;
    p = {};
    Map(r, c, p);
    CHECK(p.ly == 0);
    // the larger deflection wins over what is already in the report (a pad on the same port)
    c = Defaults();
    p = {};
    p.lx = 30000;
    r[0].axis[0] = 10000;
    Map(r, c, p);
    CHECK(p.lx == 30000);
}

static void LoadTests() {
    toml::table t = toml::parse(R"(
[hotas]
device = "abc"
device2 = "def"
hat_device = 99
[hotas.axes.lx]
axis = 0
center = 2147483647
[hotas.axes.ly]
device = -2147483648
axis = 1
[hotas.buttons]
a = [9999999999, -1, "7:3", "1:70", "2:3junk", "2:99999999999", "2:3"]
)");
    hotas::Load(&t);
    CHECK(hotas::g_cfg.axes[hotas::kLX].center == 0 && hotas::g_cfg.axes[hotas::kLX].max == 32767);
    CHECK(hotas::g_cfg.axes[hotas::kLY].src == -1 && hotas::g_cfg.hat_src == -1);
    CHECK(hotas::g_cfg.buttons.size() == 1 && hotas::g_cfg.buttons[0].src == 1 && hotas::g_cfg.buttons[0].button == 3);
    CHECK(hotas::g_name[0] == "abc" && hotas::g_name[1] == "def");
    toml::table none;
    hotas::Load(&none);
    {  // defaults save nothing: a later default fix still reaches this user
        toml::table out;
        hotas::Save(&out);
        CHECK(!out.contains("hotas"));
    }
    toml::table none2;  // no [hotas]: defaults again, filters cleared
    CHECK(hotas::g_cfg.buttons.size() == 12 && hotas::g_name[0].empty() && hotas::g_name[1].empty());
}

// [hotas.maneuvers]: buttons that play the keyboard's maneuvers (Immelmann, rolls ...)
static void ManeuverTests() {
    toml::table t = toml::parse(R"(
[hotas.maneuvers]
immelmann = [4]
barrel_cw = ["2:7", 9999999999, "x", -3]
snap_roll_left = [1]
not_a_move = [2]
)");
    hotas::Load(&t);
    CHECK(hotas::g_cfg.maneuvers.size() == 3);
    {  // saved back, and loaded again unchanged
        toml::table out;
        hotas::Save(&out);
        CHECK(out["hotas"]["maneuvers"]["immelmann"].as_array() != nullptr);
        CHECK(!out["hotas"]["maneuvers"].as_table()->contains("not_a_move"));
        hotas::Load(&out);
        CHECK(hotas::g_cfg.maneuvers.size() == 3);
    }
    hotas::Reading r[hotas::kSources];
    r[0].present = true;
    r[0].buttons = 1ull << 4;
    bool held[maneuver::kCount];
    hotas::HeldManeuvers(r, hotas::g_cfg, held);
    CHECK(held[maneuver::kImmelmann] && !held[maneuver::kBarrelCw] && !held[maneuver::kSnapRollLeft]);
    r[0].buttons = 0;
    r[1].present = true;  // the second device's button 7
    r[1].buttons = 1ull << 7;
    hotas::HeldManeuvers(r, hotas::g_cfg, held);
    CHECK(held[maneuver::kBarrelCw] && !held[maneuver::kImmelmann]);
    r[1].present = false;  // an unplugged device holds nothing
    hotas::HeldManeuvers(r, hotas::g_cfg, held);
    CHECK(!held[maneuver::kBarrelCw]);

    maneuver::Player pl;
    bool none[maneuver::kCount] = {};
    input::Pad p;
    pl.Update(none, p);
    CHECK(p.ly == 0 && p.ry == 0 && !(p.buttons & 0x80));
    bool im[maneuver::kCount] = {};
    im[maneuver::kImmelmann] = true;  // both sticks back at once, R3 a moment later, while held
    input::Pad a;
    pl.Update(im, a);
    CHECK(a.ly == -32767 && a.ry == -32767 && !(a.buttons & 0x80));
    SDL_Delay(130);
    input::Pad b;
    pl.Update(im, b);
    CHECK(b.ly == -32767 && b.ry == -32767 && (b.buttons & 0x80));
    input::Pad c;
    pl.Update(none, c);  // released: nothing is written
    CHECK(c.ly == 0 && c.ry == 0 && !(c.buttons & 0x80));
    bool bar[maneuver::kCount] = {};
    bar[maneuver::kBarrelCw] = true;  // a press plays the move on its own, even when released at once
    input::Pad d;
    pl.Update(bar, d);
    CHECK(d.lx == -32767 && d.rx == 32767 && (d.buttons & 0x80));
    input::Pad e;
    pl.Update(none, e);
    CHECK(e.lx == -32767 && e.rx == 32767);
    SDL_Delay(260);
    input::Pad f;
    pl.Update(none, f);
    CHECK(f.lx == 0 && f.rx == 0 && !(f.buttons & 0x80));
    CHECK(maneuver::FromKey("yo_yo") == maneuver::kYoYo && maneuver::FromKey("nope") == -1);
    toml::table none2;
    hotas::Load(&none2);
    CHECK(hotas::g_cfg.maneuvers.empty());
}

static void SdlTests() {
    SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) { std::printf("SDL_Init failed: %s\n", SDL_GetError()); g_fail++; return; }
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_FLIGHT_STICK;
    d.naxes = 4; d.nbuttons = 10; d.nhats = 1;
    d.vendor_id = 0x044f; d.product_id = 0xb10a;
    d.name = "Test Flight Stick";
    SDL_JoystickID stick = SDL_AttachVirtualJoystick(&d);
    CHECK(stick != 0);
    SDL_VirtualJoystickDesc d2 = d;
    d2.type = SDL_JOYSTICK_TYPE_THROTTLE;
    d2.naxes = 2; d2.nbuttons = 4; d2.nhats = 0;
    d2.product_id = 0xb687;
    d2.name = "Test Throttle";
    SDL_JoystickID thr = SDL_AttachVirtualJoystick(&d2);
    CHECK(thr != 0);
    CHECK(!SDL_IsGamepad(stick));  // the point: no gamepad mapping, so input.cpp never sees it

    toml::table t = toml::parse(R"(
[hotas]
device = "Flight Stick"
device2 = "Throttle"
[hotas.axes.ry]
device = 2
axis = 0
[hotas.buttons]
rt = [0]
y = ["2:1"]
)");
    hotas::Load(&t);
    hotas::g_player = 1;  // port 0
    hotas::g_deadzone = 0;
    {  // the settings file round trip keeps the bindings
        toml::table out;
        hotas::Save(&out);
        size_t before = hotas::g_cfg.buttons.size();
        int ry_axis = hotas::g_cfg.axes[hotas::kRY].index, ry_src = hotas::g_cfg.axes[hotas::kRY].src;
        hotas::Load(&out);
        CHECK(hotas::g_cfg.buttons.size() == before && hotas::g_cfg.axes[hotas::kRY].index == ry_axis && hotas::g_cfg.axes[hotas::kRY].src == ry_src);
        CHECK(hotas::g_name[0] == "Flight Stick" && hotas::g_name[1] == "Throttle");
    }
    SDL_Joystick* js = SDL_OpenJoystick(stick);
    SDL_Joystick* jt = SDL_OpenJoystick(thr);
    SDL_SetJoystickVirtualAxis(js, 0, 32767);
    SDL_SetJoystickVirtualAxis(js, 1, -32768);
    SDL_SetJoystickVirtualButton(js, 0, true);
    SDL_SetJoystickVirtualHat(js, 0, SDL_HAT_LEFT);
    SDL_SetJoystickVirtualAxis(jt, 0, 32767);
    SDL_SetJoystickVirtualButton(jt, 1, true);
    SDL_UpdateJoysticks();
    input::Pad p;
    hotas::Pad(0, p);  // another port: nothing
    input::Pad other;
    hotas::Pad(1, other);
    CHECK(other.connected == false);
    SDL_Delay(1100);  // the scan runs once a second
    SDL_UpdateJoysticks();
    hotas::Pad(0, p);
    CHECK(p.connected == true);
    CHECK(p.lx == 32767 && p.ly == 32767);
    CHECK(p.analog[7] == 0xFF);
    CHECK(p.analog[3] == 0xFF);  // "y" on the throttle's button 1
    CHECK((p.buttons & 4));     // hat left -> d-pad left
    CHECK(p.ry == -32767);  // throttle full on raw +max: negated like the stick's Y
    // unplug the stick: the report clears (the pad comes back untouched)
    SDL_CloseJoystick(js);
    SDL_DetachVirtualJoystick(stick);
    SDL_Delay(1100);
    SDL_UpdateJoysticks();
    input::Pad q;
    hotas::Pad(0, q);
    CHECK(q.lx == 0 && q.analog[7] == 0);
    SDL_CloseJoystick(jt);
    SDL_Quit();
}

int main() {
    MapperTests();
    LoadTests();
    ManeuverTests();
    SdlTests();
    std::printf(g_fail ? "FAILED: %d\n" : "all hotas tests passed\n", g_fail);
    return g_fail != 0;
}
