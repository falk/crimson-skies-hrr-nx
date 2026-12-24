// What the shared sources ask of the parts this port leaves out: the VR headset and its head look (gpu/xr.cpp,
// src/common/head_look.cpp) and the text drawn again with Windows fonts (src/common/text_art.cpp)
#include "cpu/x86_context.h"
#include "gpu/xr.h"
#include "head_look.h"

namespace xr {
uint32_t DisplayHz() { return 0; }
}  // namespace xr

namespace head_look {
void Apply(X86Context&, uint8_t*) {}
void NoteFlight() {}
bool NoSway() { return false; }
bool Active() { return false; }
void Scales(const X86Context&, const uint8_t*, float&, float&) {}
}  // namespace head_look

// the title's own lettering
void TextArt_Font(X86Context&, uint8_t*) {}
void TextArt_Glyph(X86Context&, uint8_t*) {}
void TextArt_SmoothGlyph(X86Context&, uint8_t*) {}
