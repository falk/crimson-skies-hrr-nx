// Linux milestone M0: the sharp text hooks (src/common/text_art.cpp redraws text with a Windows font) do nothing, which
// is what they do with the sharp_text setting off: the game's own lettering runs.
#include "cpu/x86_context.h"

void TextArt_Font(X86Context&, uint8_t*) {}
void TextArt_Glyph(X86Context&, uint8_t*) {}
void TextArt_SmoothGlyph(X86Context&, uint8_t*) {}
