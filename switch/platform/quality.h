#pragma once
#include <cstdint>

struct X86Context;

// The Switch renderer's picture options, from settings.toml beside the nro (app_switch.cpp), read by the deko3d
// backend at start
namespace platform {

struct Quality {
    uint32_t aniso = 8;         // anisotropic_filtering: 0 as the game asks, else 2, 4, 8 or 16 for the large repeating
                                // 3D textures (ground, sea), at most 4 for the others (8 cost 3.9 ms more than 4 on
                                // the Lite: the ground and sea fill most of the screen)
    uint32_t shadow_scale = 4;  // shadow_scale: the shadow map drawn this many times the console's size, 1 to 4
    bool shadow_soft = true;    // soft_shadows: shadow edges filtered over a few taps
    bool smaa = true;           // smaa: SMAA 1x anti-aliasing on the 3D picture
    bool ssao = true;           // ssao: screen space ambient occlusion over the opaque 3D scene
    float display_gamma = 1.15f;  // display_gamma: the picture's mid-tones as a CRT showed them (1 the game's as is)
    int crt_style = 0;           // 0 Off, 1 Phosphor
    float crt_strength = 0.45f;    // 0 disables the optional CRT display shader
    float filmic_grade = 0.0f;    // strength of the display shader's contrast and colour curves
    bool light_barriers = false;  // light_barriers: a hazard between 3D draws alone waits for the fragments only
};

Quality& GetQuality();
void ParseQuality(const void* table);  // a toml::table of settings.toml
// settings.toml read again: true when its text changed and parsed, the options in out (GetQuality untouched, so a
// thread other than the renderer's may call it)
bool ReloadQuality(Quality& out);

struct PictureChanges {
    int crt, grade, style;  // strength percentages and style index, -1 if unchanged
    bool any() const { return crt >= 0 || grade >= 0 || style >= 0; }
};
PictureChanges TakePictureChanges();
bool PictureVariable(X86Context& ctx, uint8_t* base, bool write);
void SetPictureSliders(const Quality& q);
float CrtStrength();
float FilmicGrade();
}  // namespace platform
