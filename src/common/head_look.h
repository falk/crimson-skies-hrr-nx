#pragma once
#include <cstdint>

struct X86Context;

// Head look (OpenXR phase 2, docs/openxr-phase2-design.md): the head's rotation is multiplied into the camera's view
// matrix where the game builds it, so the world, lighting, sky and the game's own world-to-screen all follow.
namespace head_look {
// before the call to 0x5DD10 at 0x2D6DA: ecx points at the camera's 4x3 view (three basis rows, a translation row)
void Apply(X86Context& ctx, uint8_t* base);
// the x and y scales the camera passes to 0x5DD10 (widescreen.cpp's), replaced while a headset shows the world so that the
// picture is xr_fov degrees wide, 16:9
// the plane's camera ran just now: head look only applies while flying (the menus' 3D backdrops and cutscenes stay on the
// flat screen). Called from the camera sway hook, which runs in flight only
void NoteFlight();
// the headset shows the world: the camera's own sway is off (a comfort measure)
bool NoSway();
// true while a head turn is being applied or faked (diagnostics only)
bool Active();
void Scales(const X86Context& ctx, const uint8_t* base, float& x, float& y);
}  // namespace head_look
