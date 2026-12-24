// Head look prototype. The game builds its camera view at 0x2D6DA: a 4x3 matrix at camera+0x64 (rows are the input
// x, y, z and the translation, columns the view's x, y, z), then 0x5DD10 scales the columns (the projection's scales).
// A head turn is applied before that scaling: M' = M * R (the translation row too), so it is the same as the head
// turning in the view's own space (x right, y up, z forward).
//
// This first cut has no headset: CS_FAKE_HEAD_SWEEP=1 steps a fake head through angles and takes a screenshot of
// each (to see what the game's own culling lets through), CS_FAKE_HEAD="yaw,pitch" holds one. Degrees, yaw to the
// right and pitch upward positive. Without either the hook does nothing.
#include "head_look.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app/app.h"
#include "core/log.h"
#include "cpu/x86_context.h"
#include "gpu/backend.h"
#include "gpu/stereo.h"
#include "gpu/xr.h"

namespace {
constexpr float kPi = 3.14159265f;
uint32_t R32(const uint8_t* base, uint32_t a) {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return v;
}
float F32(const uint8_t* base, uint32_t a) {
    float v;
    std::memcpy(&v, base + a, 4);
    return v;
}
// The picture's half height and width as tangents at scale 1, as the game's own view box takes them (0x7AEB0): the tangent
// of the camera's field of view (at +0x44 of the camera object [camera+0xE3C], times the constant at 0x28EC54) for the
// height, that times the viewport's width over its height for the width. Only the scales applied to the view change them.
bool OrigTan(const X86Context& ctx, const uint8_t* base, float& tx, float& ty) {
    uint32_t vp = R32(base, ctx.ebp + 0xE3C);
    if (!vp) return false;
    float fov = F32(base, vp + 0x44), k = F32(base, 0x28EC54);
    float w = float(int32_t(R32(base, vp + 0x3C)) - int32_t(R32(base, vp + 0x34)));
    float h = float(int32_t(R32(base, vp + 0x40)) - int32_t(R32(base, vp + 0x38)));
    if (!(w > 0 && h > 0) || !(fov > 0.01f && fov < 3.0f) || !(k > 0.1f && k < 1.0f)) return false;
    ty = std::tan(fov * k);
    tx = ty * w / h;
    static bool said = false;
    if (!said) {
        said = true;
        LOGR("head: camera fov %.4f x %.3f, viewport %.0fx%.0f: picture half tangents %.4f x %.4f", fov, k, w, h, tx, ty);
    }
    return true;
}

std::atomic<int64_t> g_flight_ms{-1000000};
int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
bool Flying() { return NowMs() - g_flight_ms.load() < 250; }
bool VrSetting() {
    const app::Settings& s = app::Get();
    return s.stereo_mode == 6 && s.xr_head_look;  // stereo::kOpenXR
}
bool VrWorld() { return VrSetting() && Flying(); }
// 2D test of the headset's picture: CS_FAKE_FOV=<degrees> gives the plain window the same field of view
float FakeFov() {
    static const float f = [] {
        const char* e = std::getenv("CS_FAKE_FOV");
        return e ? float(std::atof(e)) : 0.0f;
    }();
    return f;
}
float TargetTanX() { return std::tan((FakeFov() > 0 ? FakeFov() : float(app::Get().xr_fov)) * 0.5f * kPi / 180); }

struct Step {
    float yaw, pitch;
};
constexpr Step kSweep[] = {{0, 0},   {30, 0},   {60, 0},  {90, 0},  {-90, 0}, {-60, 0}, {135, 0},
                           {180, 0}, {0, 15}, {0, -15}, {0, 40},   {0, -40}, {60, 25}, {0, 0}};
constexpr double kStepSeconds = 8;
constexpr double kShotAt = 5;  // seconds into a step

bool Fixed(float& yaw, float& pitch) {
    static const bool have = [] {
        const char* e = std::getenv("CS_FAKE_HEAD");
        return e && e[0];
    }();
    if (!have) return false;
    static float y = 0, p = 0;
    static bool parsed = [] {
        std::sscanf(std::getenv("CS_FAKE_HEAD"), "%f,%f", &y, &p);
        return true;
    }();
    (void)parsed;
    yaw = y;
    pitch = p;
    return true;
}

bool Sweep(float& yaw, float& pitch) {
    static const bool on = [] {
        const char* e = std::getenv("CS_FAKE_HEAD_SWEEP");
        return e && e[0] == '1';
    }();
    if (!on) return false;
    using clock = std::chrono::steady_clock;
    // the sweep waits for a file named fakehead.go beside the exe (made by the tester when the plane is flying level)
    static clock::time_point start;
    static bool go = false;
    if (!go) {
        FILE* f = std::fopen("fakehead.go", "rb");
        if (!f) return false;
        std::fclose(f);
        go = true;
        start = clock::now();
        LOGR("head: sweep started");
    }
    static int last = -1;
    static bool shot = false;
    double t = std::chrono::duration<double>(clock::now() - start).count();
    int n = int(sizeof(kSweep) / sizeof(kSweep[0]));
    int i = int(t / kStepSeconds);
    bool done = i >= n;
    if (done) i = n - 1;
    if (i != last) {
        last = i;
        shot = false;
        LOGR("head: step %d yaw %.0f pitch %.0f", i, kSweep[i].yaw, kSweep[i].pitch);
    }
    if (!done && !shot && t - i * kStepSeconds >= kShotAt) {
        shot = true;
        gpu::g_screenshot = true;
        LOGR("head: screenshot for step %d", i);
    }
    yaw = kSweep[i].yaw;
    pitch = kSweep[i].pitch;
    return true;
}
}  // namespace

namespace head_look {
void NoteFlight() { g_flight_ms = NowMs(); }
bool NoSway() { return VrSetting(); }
bool Active() { return VrWorld() || FakeFov() > 0 || std::getenv("CS_FAKE_HEAD_SWEEP") || std::getenv("CS_FAKE_HEAD"); }

thread_local bool g_vr_ok = false;  // this camera build turned with a head: Apply decided, Scales follows

thread_local float g_vr_tx = 1, g_vr_ty = 1;  // the headset's own half tangents, from the same sample

void Scales(const X86Context& ctx, const uint8_t* base, float& x, float& y) {
    if (!g_vr_ok && FakeFov() <= 0) return;
    float ox, oy;
    if (!OrigTan(ctx, base, ox, oy)) return;
    float tx = g_vr_ok ? g_vr_tx : TargetTanX(), ty = g_vr_ok ? g_vr_ty : tx * 9.0f / 16.0f;
    x = ox / tx;
    y = oy / ty;
}

void Apply(X86Context& ctx, uint8_t* base) {
    float head[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    bool level = false, turn = false;
    float yaw, pitch;
    if (!VrWorld()) {
        float a, b;
        OrigTan(ctx, base, a, b);  // logged once, for the 2D test too
    }
    g_vr_ok = false;
    if (VrWorld()) {
        // all or nothing: the picture is drawn at the declared field of view, with the head, or as the game draws it
        float ox, oy, tx = 1, ty = 1;
        if (OrigTan(ctx, base, ox, oy) && xr::SampleHead(head, &tx, &ty)) {
            g_vr_tx = tx;
            g_vr_ty = ty;
            turn = g_vr_ok = true;
            level = app::Get().xr_level_horizon;
        }
    } else if (Sweep(yaw, pitch) || Fixed(yaw, pitch)) {
        // the fake head of the 2D test: yaw about y (looking right turns the world left), then pitch about x
        float cy = std::cos(yaw * kPi / 180), sy = std::sin(yaw * kPi / 180);
        float cp = std::cos(pitch * kPi / 180), sp = std::sin(pitch * kPi / 180);
        const float ry[3][3] = {{cy, 0, sy}, {0, 1, 0}, {-sy, 0, cy}};
        const float rp[3][3] = {{1, 0, 0}, {0, cp, sp}, {0, -sp, cp}};
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) {
                head[i][j] = 0;
                for (int k = 0; k < 3; k++) head[i][j] += ry[i][k] * rp[k][j];
            }
        turn = yaw != 0 || pitch != 0;
        static const bool env_level = std::getenv("CS_FAKE_LEVEL") != nullptr;
        level = env_level;
    }
    if (!g_vr_ok) stereo::g_xr_hud_ms = 0;  // no offsets from an earlier camera build for one that no head turns
    if (!turn && !level) return;
    uint8_t* p = base + ctx.ecx;
    float m[4][3];
    std::memcpy(m, p, sizeof(m));
    float r[3][3];
    std::memcpy(r, head, sizeof(r));
    if (level) {
        // the camera's own roll out: turn the view about its z so that the world's up (the second row) has no x
        float ux = m[1][0], uy = m[1][1], h = std::sqrt(ux * ux + uy * uy);
        if (h > 1e-3f) {
            float c = uy / h, s = ux / h;
            const float rz[3][3] = {{c, s, 0}, {-s, c, 0}, {0, 0, 1}};
            float t[3][3] = {};
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++)
                    for (int k = 0; k < 3; k++) t[i][j] += rz[i][k] * head[k][j];
            std::memcpy(r, t, sizeof(r));
        }
    }
    // the chase camera pulled back along its own axis, before the head turns about the eye: not after, or turning the head
    // would swing the eye round the plane
    if (g_vr_ok) {
        m[3][2] += float(app::Get().xr_camera_back);
        // where the plane's forward direction falls in this picture: the HUD is drawn there (a flat HUD in the cockpit)
        if (r[2][2] > 0.2f) {
            stereo::g_xr_hud[0] = std::clamp(r[2][0] / r[2][2] / g_vr_tx, -2.0f, 2.0f);
            stereo::g_xr_hud[1] = std::clamp(-r[2][1] / r[2][2] / g_vr_ty, -2.0f, 2.0f);
        } else {
            // the plane's forward direction is far to the side or behind: the HUD is out of sight, on that side
            stereo::g_xr_hud[0] = std::copysign(2.0f, r[2][0]);
            stereo::g_xr_hud[1] = -std::copysign(2.0f, r[2][1]);
        }
        stereo::g_xr_hud_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    float o[4][3] = {};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 3; j++)
            for (int k = 0; k < 3; k++) o[i][j] += m[i][k] * r[k][j];
    std::memcpy(p, o, sizeof(o));
}
}  // namespace head_look
