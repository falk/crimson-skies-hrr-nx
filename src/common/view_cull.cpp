// Widescreen pop-in at the sides. The game decides what to draw with its own view box, built from the camera's field
// of view and a 4:3 viewport; widescreen.cpp widens only the picture (the x scale the camera passes to 0x5DD10), so
// things at the left and right of a 16:9 or 21:9 screen (or at fov above 100) were thrown away before they reached
// the old 4:3 edge.
//
// 0x7AEB0 (thiscall, two arguments; the second is the camera) builds the box: the field of view (+0x44), the viewport
// rectangle in pixels (ints: left +0x34, top +0x38, right +0x3C, bottom +0x40) and the far distance (+0x50). While it
// runs, the viewport is made as much wider as the picture now shows (the screen's shape over 4:3, times the fov
// setting) around the same centre, and put back after; the picture itself does not change. It never narrows the box.
//
// The idea and the addresses come from Shagg's SkyRoad (src/common/view_cull.cpp, MIT); written here against this
// port's widescreen and fov settings, and checked against this build's generated code (the same offsets). Environment
// CS_WIDE_CULL=0 turns it off, for comparing.
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "app/app.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "widescreen.h"

namespace {
uint32_t R32(const uint8_t* base, uint32_t a) {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return v;
}
void W32(uint8_t* base, uint32_t a, uint32_t v) { std::memcpy(base + a, &v, 4); }

// how much wider than the original 4:3 view the picture is; 1 when it is not
float Widen() {
    static const bool off = [] {
        const char* e = std::getenv("CS_WIDE_CULL");
        return e && e[0] == '0';
    }();
    if (off) return 1.0f;
    // PresentAspect is 4:3 when the output is not widescreen
    float s = app::PresentAspect() / (4.0f / 3.0f) * float(widescreen::Fov()) / 100.0f;
    if (s < 1.0f) s = 1.0f;
    // in stereoscopic 3D each eye sees past the title's view on its own side
    const app::Settings& set = app::Get();
    if (set.stereo_mode) s *= 1.0f + 4.0f * float(set.Separation()) / 1000.0f;
    return s;
}
}  // namespace

X86_EXTERN_FUNC(__imp__sub_0007AEB0);
X86_FUNC(sub_0007AEB0) {
    uint32_t cam = R32(base, ctx.esp + 8);
    float s = Widen();
    int64_t l = cam ? int32_t(R32(base, cam + 0x34)) : 0, r = cam ? int32_t(R32(base, cam + 0x3C)) : 0;
    int64_t w = r - l;
    if (s == 1.0f || !cam || w <= 0 || w > 65536) {  // not a viewport in pixels: left alone
        __imp__sub_0007AEB0(ctx, base);
        return;
    }
    int64_t extra = int64_t(std::ceil(double(w) * (double(s) - 1.0) / 2.0));  // outward
    if (l - extra < INT32_MIN || r + extra > INT32_MAX) {  // would wrap in the guest's 32-bit fields
        __imp__sub_0007AEB0(ctx, base);
        return;
    }
    static const bool said = (LOGR("view box widened %.3fx (viewport %d..%d built as %d..%d)", s, int(l), int(r), int(l - extra), int(r + extra)), true);
    (void)said;
    W32(base, cam + 0x34, uint32_t(int32_t(l - extra)));
    W32(base, cam + 0x3C, uint32_t(int32_t(r + extra)));
    __imp__sub_0007AEB0(ctx, base);
    W32(base, cam + 0x34, uint32_t(int32_t(l)));
    W32(base, cam + 0x3C, uint32_t(int32_t(r)));
}
