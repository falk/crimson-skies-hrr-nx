// draw_distance: things popping in at a distance. The level's far clip distance, "BackClipDist" (default 5000), is
// read from the level settings by 0x47C50 (thiscall) into this+0x68 (FrontClipDist into +0x64). After it runs, +0x68
// is multiplied by the setting (percent, 100 the original), on every level load. Raising it draws more, and costs
// speed on big levels; 100 leaves the game as it was.
//
// The idea and the address come from Shagg's SkyRoad (src/common/draw_distance.cpp, MIT); the address is the same in
// this build's generated code.
#include <cstdint>
#include <cstring>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "widescreen.h"

namespace widescreen {
uint32_t g_draw_distance = 100;
uint32_t DrawDistance() { return g_draw_distance < 100 ? 100 : g_draw_distance > 400 ? 400 : g_draw_distance; }
}  // namespace widescreen

X86_EXTERN_FUNC(__imp__sub_00047C50);
X86_FUNC(sub_00047C50) {
    uint32_t self = ctx.ecx;
    __imp__sub_00047C50(ctx, base);
    uint32_t pct = widescreen::DrawDistance();
    if (pct <= 100 || !self) return;
    float d;
    std::memcpy(&d, base + self + 0x68, 4);
    if (!(d > 0.0f && d < 1.0e7f)) return;
    float nd = d * float(pct) / 100.0f;
    std::memcpy(base + self + 0x68, &nd, 4);
    LOGR("draw distance: %.0f -> %.0f (%u%%)", d, nd, pct);
}
