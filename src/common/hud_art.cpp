// SPDX-License-Identifier: MIT
#include "hud_art.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace hud_art {
namespace {

bool Starts(const std::string& n, const char* p) { return n.rfind(p, 0) == 0; }

using Px = std::array<float, 4>;  // premultiplied B, G, R, then A

struct Image {
    int w, h;
    std::vector<Px> px;
    const Px& At(int x, int y) const { return px[size_t(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)]; }
};

float Distance(const Px& a, const Px& b) {
    float d = 0;
    for (int i = 0; i < 4; i++) d += (a[i] - b[i]) * (a[i] - b[i]);
    return d;
}

// the picture's few main colours, most common first: the anti-aliasing steps between them are not among them
std::vector<Px> MainColours(const Image& im) {
    struct Bin {
        Px sum{};
        int n = 0;
    };
    std::map<uint32_t, Bin> bins;
    for (const Px& p : im.px) {
        uint32_t key = 0;
        for (int i = 0; i < 4; i++) key = key << 3 | uint32_t(std::clamp(int(p[i]) / 32, 0, 7));
        Bin& b = bins[key];
        for (int i = 0; i < 4; i++) b.sum[i] += p[i];
        b.n++;
    }
    std::vector<Bin> order;
    for (auto& [key, b] : bins) order.push_back(b);
    std::stable_sort(order.begin(), order.end(), [](const Bin& a, const Bin& b) { return a.n > b.n; });
    const double least = std::max(6.0, 0.02 * double(im.px.size()));
    std::vector<Px> colours;
    for (const Bin& b : order) {
        if (b.n < least && colours.size() >= 2) break;
        Px c;
        for (int i = 0; i < 4; i++) c[i] = b.sum[i] / float(b.n);
        if (std::all_of(colours.begin(), colours.end(), [&](const Px& d) { return Distance(c, d) > 80.0f * 80.0f; }))
            colours.push_back(c);
        if (colours.size() == 6) break;
    }
    // a nearly clear colour would leave a faint haze over the clear parts: make it fully clear
    for (Px& c : colours)
        if (c[3] < 16.0f) c = Px{};
    // a picture with any clear part keeps "clear" as a colour, however small that part is
    if (std::any_of(im.px.begin(), im.px.end(), [](const Px& p) { return p[3] < 1.0f; }) &&
        std::none_of(colours.begin(), colours.end(), [](const Px& c) { return c[3] == 0.0f; }))
        colours.push_back(Px{});
    return colours;
}

// Catmull-Rom, the edge pixels repeated
Image Cubic(const Image& in, int k) {
    auto weights = [](float t) {
        return std::array<float, 4>{((-0.5f * t + 1.0f) * t - 0.5f) * t, (1.5f * t - 2.5f) * t * t + 1.0f,
                                    ((-1.5f * t + 2.0f) * t + 0.5f) * t, (0.5f * t - 0.5f) * t * t};
    };
    Image wide{in.w * k, in.h, std::vector<Px>(size_t(in.w) * k * in.h)};
    for (int y = 0; y < wide.h; y++)
        for (int x = 0; x < wide.w; x++) {
            float at = (x + 0.5f) / k - 0.5f;
            int i = int(std::floor(at));
            auto w = weights(at - i);
            Px s{};
            for (int t = 0; t < 4; t++)
                for (int c = 0; c < 4; c++) s[c] += w[t] * in.At(i - 1 + t, y)[c];
            wide.px[size_t(y) * wide.w + x] = s;
        }
    Image out{wide.w, in.h * k, std::vector<Px>(size_t(wide.w) * in.h * k)};
    for (int y = 0; y < out.h; y++) {
        float at = (y + 0.5f) / k - 0.5f;
        int i = int(std::floor(at));
        auto w = weights(at - i);
        for (int x = 0; x < out.w; x++) {
            Px s{};
            for (int t = 0; t < 4; t++)
                for (int c = 0; c < 4; c++) s[c] += w[t] * wide.At(x, i - 1 + t)[c];
            out.px[size_t(y) * out.w + x] = s;
        }
    }
    return out;
}

// a (2r + 1) square average: rounds the pixel staircase off before the colours snap
Image Blur(const Image& in, int r) {
    Image a = in, b = in;
    for (int pass = 0; pass < 2; pass++) {
        const Image& from = pass ? a : in;
        Image& to = pass ? b : a;
        for (int y = 0; y < in.h; y++)
            for (int x = 0; x < in.w; x++) {
                Px s{};
                for (int t = -r; t <= r; t++) {
                    const Px& p = pass ? from.At(x, y + t) : from.At(x + t, y);
                    for (int c = 0; c < 4; c++) s[c] += p[c];
                }
                for (int c = 0; c < 4; c++) s[c] /= float(2 * r + 1);
                to.px[size_t(y) * in.w + x] = s;
            }
    }
    return b;
}

}  // namespace

// the menus' small pictures: button and stick icons, arrows, difficulty badges. Frame pieces
// stay the game's: upscaled one by one, their corners no longer met the edges. Picked by eye: the AI
// upscaler for most, smoothing where it bends the drawing (the skulls, the red flag)
static Kind MenuKind(const std::string& n) {
    for (const char* p : {"ui_diff_avg", "ui_diff_easy", "ui_diff_hard", "ui_icon_teamred", "ui_teamred_icon"})
        if (Starts(n, p)) return Kind::Smooth;
    for (const char* p : {"ui_icon_", "ui_dialog_arrow", "ui_dialog_checkmark", "ui_dialog_down", "ui_dialog_left",
                          "ui_dialog_right", "ui_dialog_up", "ui_diff_lock", "ui_live_", "ui_slider_", "ui_teamblue_icon",
                          "ui_playerselect_defaultcursor",
                          // the plane name tags and their stat panels: painted lettering
                          "ui_pandora_planestats", "ui_pandora_stats_", "ui_splitscreen_"})
        if (Starts(n, p)) return Kind::Upscale;
    return Kind::Leave;  // the rest has lettering, is a frame or is a whole screen
}

Kind KindOf(const std::string& n) {
    if (Starts(n, "ui_")) return MenuKind(n);
    if (Starts(n, "esrb")) return Kind::Upscale;  // the age rating on the start screen
    if (!Starts(n, "hud_")) return Kind::Leave;
    if (Starts(n, "hud_white_")) return Kind::Digit;
    for (const char* p : {"hud_dial_bkg", "hud_dial_frame", "hud_dial_mp_frame", "hud_map_frame",
                          "hud_reticule_"})
        if (Starts(n, p)) return Kind::Upscale;
    if (Starts(n, "hud_map_bg") || Starts(n, "hud_map_mask")) return Kind::Leave;
    for (const char* p : {"hud_ammo_", "hud_icon_", "hud_map_", "hud_radar_", "hud_pointer_", "hud_tracking_",
                          "hud_score"})
        if (Starts(n, p)) return Kind::Smooth;
    return Kind::Leave;
}

std::vector<uint8_t> Smooth(const std::vector<uint8_t>& bgra, uint32_t w, uint32_t h) {
    Image in{int(w), int(h), std::vector<Px>(size_t(w) * h)};
    for (size_t i = 0; i < in.px.size(); i++) {
        float a = bgra[i * 4 + 3];
        // premultiplied: the colour hidden under a clear pixel does not count
        for (int c = 0; c < 3; c++) in.px[i][c] = bgra[i * 4 + c] * a / 255.0f;
        in.px[i][3] = a;
    }
    const std::vector<Px> colours = MainColours(in);
    constexpr int k = int(kScale) * 2;
    Image big = Blur(Cubic(in, k), k / 4);
    std::vector<float> d(colours.size());
    for (Px& p : big.px) {
        // where the enlarged picture is clear it stays clear, whatever the palette blend would give
        if (p[3] < 1.0f) {
            p = Px{};
            continue;
        }
        float best = 1e30f;
        for (size_t i = 0; i < colours.size(); i++) best = std::min(best, d[i] = Distance(p, colours[i]));
        Px s{};
        float total = 0;
        for (size_t i = 0; i < colours.size(); i++) {
            float weight = std::exp(-(d[i] - best) / 600.0f);
            total += weight;
            for (int c = 0; c < 4; c++) s[c] += weight * colours[i][c];
        }
        for (int c = 0; c < 4; c++) p[c] = s[c] / total;
    }
    const int ow = int(w * kScale), oh = int(h * kScale);
    std::vector<uint8_t> out(size_t(ow) * oh * 4);
    for (int y = 0; y < oh; y++)
        for (int x = 0; x < ow; x++) {
            Px s{};
            for (int j = 0; j < 2; j++)
                for (int i = 0; i < 2; i++)
                    for (int c = 0; c < 4; c++) s[c] += big.At(2 * x + i, 2 * y + j)[c] / 4.0f;
            uint8_t* o = &out[(size_t(y) * ow + x) * 4];
            float a = std::clamp(s[3], 0.0f, 255.0f);
            for (int c = 0; c < 3; c++)
                o[c] = a > 0.5f ? uint8_t(std::clamp(s[c] * 255.0f / a, 0.0f, 255.0f) + 0.5f) : 0;
            o[3] = uint8_t(a + 0.5f);
        }
    return out;
}

std::vector<uint8_t> Digit(const std::vector<uint8_t>& bgra, uint32_t w, uint32_t h) {
    // the drum behind the figure is shaded in upright stripes: each column's brightest pixel is its background
    std::vector<std::array<float, 3>> back(w, {0, 0, 0});
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) back[x][c] = std::max(back[x][c], float(bgra[(size_t(y) * w + x) * 4 + c]));
    // how much of each pixel is ink, in the first channel
    Image ink{int(w), int(h), std::vector<Px>(size_t(w) * h, Px{})};
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t* p = &bgra[(size_t(y) * w + x) * 4];
            float light = back[x][0] + back[x][1] + back[x][2];
            if (light >= 48.0f) ink.px[size_t(y) * w + x][0] = std::clamp(1.0f - (p[0] + p[1] + p[2]) / light, 0.0f, 1.0f);
        }
    constexpr int k = int(kScale) * 2;
    const Image big = Blur(Cubic(ink, k), k / 4);
    const int ow = int(w * kScale), oh = int(h * kScale);
    std::vector<uint8_t> out(size_t(ow) * oh * 4);
    for (int y = 0; y < oh; y++)
        for (int x = 0; x < ow; x++) {
            float cover = 0;
            for (int j = 0; j < 2; j++)
                for (int i = 0; i < 2; i++) {
                    float t = std::clamp((big.At(2 * x + i, 2 * y + j)[0] - 0.28f) / 0.34f, 0.0f, 1.0f);
                    cover += t * t * (3.0f - 2.0f * t) / 4.0f;
                }
            const uint32_t sx = x / kScale, sy = y / kScale;
            uint8_t* o = &out[(size_t(y) * ow + x) * 4];
            for (int c = 0; c < 3; c++) o[c] = uint8_t(back[sx][c] * (1.0f - cover) + 0.5f);
            o[3] = bgra[(size_t(sy) * w + sx) * 4 + 3];
        }
    return out;
}

}  // namespace hud_art
