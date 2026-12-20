#pragma once
#include <cstdint>

struct X86Context;

// The Switch renderer's picture options, from settings.toml beside the nro (app_switch.cpp), read by the deko3d
// backend at start
namespace platform {

enum class HandheldScale { Legacy, Adaptive, Fixed };

struct Quality {
    HandheldScale handheld = HandheldScale::Legacy;
    uint32_t aniso = 8;         // anisotropic_filtering: 0 as the game asks, else 2, 4, 8 or 16 for the large repeating
                                // 3D textures (ground, sea), at most 4 for the others (8 cost 3.9 ms more than 4 on
                                // the Lite: the ground and sea fill most of the screen)
    uint32_t shadow_scale = 4;  // shadow_scale: the shadow map drawn this many times the console's size, 1 to 4
    bool shadow_soft = true;    // soft_shadows: shadow edges filtered over a few taps
    bool smaa = true;           // smaa: SMAA 1x anti-aliasing on the 3D picture
    bool ssao = true;           // ssao: screen space ambient occlusion over the opaque 3D scene
    float display_gamma = 1.15f;  // 1 preserves the game's gamma ramp
    bool light_barriers = false;  // light_barriers: a hazard between 3D draws alone waits for the fragments only
};

HandheldScale LaunchScale(HandheldScale saved);
Quality& GetQuality();
void ParseQuality(const void* table);  // a toml::table of settings.toml
// settings.toml read again: true when its text changed and parsed, the options in out (GetQuality untouched, so a
// thread other than the renderer's may call it)
bool ReloadQuality(Quality& out);

struct PictureChanges {
    int ssao, smaa, aniso, shadows, soft, handheld;
    bool any() const { return ssao >= 0 || smaa >= 0 || aniso >= 0 || shadows >= 0 || soft >= 0 || handheld >= 0; }
};
PictureChanges TakePictureChanges();
bool PictureVariable(X86Context& ctx, uint8_t* base, bool write);
void SetPictureControls(const Quality& q);
}  // namespace platform
