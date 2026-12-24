// Sharp text. The game paints each line into a small A4R4G4B4 surface with the Xbox font library, one texel a game
// pixel. Hooks in its glyph writers record what goes where; when the renderer uploads such a surface, the same
// letters are drawn 4x with a matching Windows font and shown in its place. A surface holding anything the record
// does not explain (another painter, an unknown font) is drawn as the game painted it.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <tuple>
#include "hud_art.h"
#include <unordered_map>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "cpu/x86_context.h"
#include "gpu/textimage.h"

namespace {

constexpr int kScale = 4;



// a game font file (FNV-1a of its first 64 bytes) and what to draw it with: the capital height in game pixels and
// the summed ink widths of "HONEA"
struct Face {
    uint32_t hash;
    const wchar_t* name;
    int weight;
    int cap, widths;
};
const Face kFaces[] = {
    {0x9b95d4e5, L"Arial", FW_NORMAL, 11, 38},          {0x25e13bf1, L"Arial", FW_NORMAL, 12, 46},
    {0xd0cc9a0c, L"Arial", FW_NORMAL, 14, 58},          {0x84e8b8ee, L"Arial", FW_BOLD, 10, 36},
    {0xa6e8e7fa, L"Gill Sans MT", FW_NORMAL, 12, 29},   {0x37704160, L"Gill Sans MT", FW_NORMAL, 15, 34},
    {0xb16f9cea, L"Gill Sans MT", FW_NORMAL, 17, 38},   {0xa8692d70, L"Impact", FW_NORMAL, 13, 34},
    {0x5d1e3390, L"Impact", FW_NORMAL, 15, 41},         {0x47323f95, L"Impact", FW_NORMAL, 19, 49},
    {0x0e53abe1, L"Impact", FW_NORMAL, 27, 77},
};

struct Glyph {
    wchar_t ch;
    const Face* face;  // null: a font with no Windows match (the headings), only smoothed
    int x, y, w, h, baseline;  // the game's box, in surface pixels
    uint16_t colour;           // ARGB4444
    int clip_l, clip_t, clip_r, clip_b;  // the writer's clip rectangle: nothing outside it was written
    std::vector<uint8_t> ink;  // w*h: 1 where the game's glyph fully covers, 2 where partly

    bool Writes(int sx, int sy, int width, int height) const {  // could this surface pixel have been written?
        return sx >= std::max(clip_l, 0) && sy >= std::max(clip_t, 0) && sx < std::min(clip_r, width) && sy < std::min(clip_b, height);
    }
    bool Inked(int l, int t, int r, int b) const {  // any ink it wrote inside this rectangle
        for (int gy = 0; gy < h; gy++)
            for (int gx = 0; gx < w; gx++) {
                const int sx = x + gx, sy = y + gy;
                if (ink[size_t(gy) * w + gx] && sx >= l && sx < r && sy >= t && sy < b && sx >= clip_l && sx < clip_r && sy >= clip_t && sy < clip_b)
                    return true;
            }
        return false;
    }
    bool Faint(int width, int height) const {  // any part-covered texel where it can show
        for (int gy = 0; gy < h; gy++)
            for (int gx = 0; gx < w; gx++)
                if (ink[size_t(gy) * w + gx] == 2 && Writes(x + gx, y + gy, width, height)) return true;
        return false;
    }
};

struct Line {
    std::vector<Glyph> glyphs;
    bool unknown = false;  // something was written that the record does not hold
};

std::mutex g_lock;
std::unordered_map<uint32_t, const Face*> g_fonts;          // font object -> face
std::unordered_map<uint32_t, Line> g_lines;                // surface address -> what is painted on it

// the glyph record: height, width, advance, x and y offsets, then run lengths as nibbles
std::vector<uint8_t> Ink(const uint8_t* rec, int run_bits, int aa_bits) {
    int h = rec[0], w = rec[1];
    std::vector<uint8_t> out(size_t(w) * h);
    const uint8_t* bits = rec + 5;
    size_t pos = 0;
    auto take = [&](int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; i++, pos++) v |= uint32_t(bits[pos >> 3] >> (pos & 7) & 1) << i;
        return v;
    };
    const uint32_t full = (1u << run_bits) - 1;
    bool on = false;
    const size_t end = out.size() * 16 + 64;  // bits: stops a damaged record
    for (size_t p = 0; p < out.size() && pos < end;) {
        uint32_t run = 0, v;
        do {
            v = take(run_bits);
            run += v;
        } while (v == full && run < out.size());
        if (!run && aa_bits) {
            uint32_t level = take(aa_bits);
            if (level) {
                out[p++] = 2;  // a part-covered texel
                continue;
            }
        } else if (on) {
            std::memset(&out[p], 1, std::min<size_t>(run, out.size() - p));
        }
        p += run;
        on = !on;
    }
    return out;
}

// is the recorded line still what the surface holds? The game reuses one surface for line after line, and may paint a
// button picture on the cleared surface before the first letter, so an empty clip rectangle alone does not tell
bool Present(const std::vector<Glyph>& line, const uint8_t* bytes, int width, int height, int pitch) {
    for (const Glyph& g : line) {
        int solid = 0, lit = 0;
        for (int y = 0; y < g.h; y++)
            for (int x = 0; x < g.w; x++) {
                const int sx = g.x + x, sy = g.y + y;
                if (!g.Writes(sx, sy, width, height) || g.ink[size_t(y) * g.w + x] != 1) continue;
                uint16_t t;
                std::memcpy(&t, bytes + size_t(sy) * pitch + sx * 2, 2);
                solid++;
                if ((t & 0xFFF) == (g.colour & 0xFFF)) lit += t != 0;
                else  // painted over by another letter of the line (text on its shadow)
                    lit += t && std::any_of(line.begin(), line.end(), [&](const Glyph& o) { return (o.colour & 0xFFF) == (t & 0xFFF); });
            }
        if (lit * 4 < solid * 3) return false;
        if (!solid && g.Faint(width, height)) {  // a faint letter only: some of it in its colour
            bool any = false;
            for (int y = 0; y < g.h && !any; y++)
                for (int x = 0; x < g.w && !any; x++) {
                    const int sx = g.x + x, sy = g.y + y;
                    if (!g.ink[size_t(y) * g.w + x] || !g.Writes(sx, sy, width, height)) continue;
                    uint16_t t;
                    std::memcpy(&t, bytes + size_t(sy) * pitch + sx * 2, 2);
                    any = (t >> 12) && (t & 0xFFF) == (g.colour & 0xFFF);
                }
            if (!any) return false;
        }
    }
    return true;
}

// a heading in the game's own lettering: its own shapes, enlarged (cubic), lightly blurred and given a firm edge
std::vector<uint8_t> Headline(const uint8_t* bytes, int width, int height, int pitch) {
    const int ow = width * kScale, oh = height * kScale;
    std::vector<float> in(size_t(width) * height * 4), wide(size_t(ow) * height * 4), big(size_t(ow) * oh * 4);
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++) {
            uint16_t t;
            std::memcpy(&t, bytes + size_t(y) * pitch + x * 2, 2);
            float* p = &in[(size_t(y) * width + x) * 4];
            p[3] = float((t >> 12) * 17);
            for (int c = 0; c < 3; c++) p[c] = float((t >> (4 * c) & 15) * 17) * p[3] / 255;  // premultiplied
        }
    // one direction at a time: n source samples `from` floats apart become n * kScale ones `to` apart
    auto resample = [](const float* src, size_t from, int n, float* dst, size_t to, const float (&w)[kScale][6], int first) {
        for (int o = 0; o < n * kScale; o++) {
            float v[4] = {};
            for (int k = 0; k < 6; k++) {
                const float* q = src + size_t(std::clamp(o / kScale + first + k, 0, n - 1)) * from;
                for (int c = 0; c < 4; c++) v[c] += w[o % kScale][k] * q[c];
            }
            std::memcpy(dst + size_t(o) * to, v, sizeof v);
        }
    };
    // weights per output phase: the cubic (a = -0.5) seen through a Gaussian of 1.2 output pixels
    float w[kScale][6] = {};
    auto cubic = [](float d) {
        d = std::fabs(d);
        return d < 1 ? (1.5f * d - 2.5f) * d * d + 1 : d < 2 ? ((-0.5f * d + 2.5f) * d - 4) * d + 2 : 0.0f;
    };
    for (int ph = 0; ph < kScale; ph++) {
        float total = 0;
        for (int k = 0; k < 6; k++) {
            for (int j = -3; j <= 3; j++)
                w[ph][k] += std::exp(-j * j / 2.88f) * cubic((ph + j + 0.5f) / kScale - 0.5f - float(k - 2));
            total += w[ph][k];
        }
        for (float& v : w[ph]) v /= total;
    }
    for (int y = 0; y < height; y++)
        resample(&in[size_t(y) * width * 4], 4, width, &wide[size_t(y) * ow * 4], 4, w, -2);
    for (int x = 0; x < ow; x++) resample(&wide[size_t(x) * 4], size_t(ow) * 4, height, &big[size_t(x) * 4], size_t(ow) * 4, w, -2);
    std::vector<uint8_t> out(size_t(ow) * oh * 4);
    float peak = 0;  // the heading's own strength: a fading one keeps its shape
    for (size_t i = 3; i < in.size(); i += 4) peak = std::max(peak, in[i]);
    for (size_t i = 0; i < out.size() && peak > 0; i += 4) {
        const float a = std::clamp(big[i + 3], 0.0f, 255.0f);
        const float edge = std::clamp((a / peak * 255 - 128) * 2.2f + 128, 0.0f, 255.0f) * peak / 255;
        if (edge < 0.5f || a < 0.5f) continue;
        for (int c = 0; c < 3; c++) out[i + c] = uint8_t(std::clamp(big[i + c] * 255 / a, 0.0f, 255.0f) + 0.5f);
        out[i + 3] = uint8_t(edge + 0.5f);
    }
    return out;
}

// are the recorded letters still on the surface? others: the lit texels no letter of the record explains (button
// pictures painted into the line), zero elsewhere
bool Explains(const std::vector<Glyph>& line, const uint8_t* bytes, int width, int height, int pitch,
              std::vector<uint16_t>& others) {
    std::vector<uint8_t> explained(size_t(width) * height);
    for (const Glyph& g : line)  // first all the paint the record accounts for
        for (int y = 0; y < g.h; y++)
            for (int x = 0; x < g.w; x++) {
                int sx = g.x + x, sy = g.y + y;
                if (!g.Writes(sx, sy, width, height) || !g.ink[size_t(y) * g.w + x]) continue;
                uint16_t t;
                std::memcpy(&t, bytes + size_t(sy) * pitch + sx * 2, 2);
                if ((t & 0xFFF) == (g.colour & 0xFFF)) explained[size_t(sy) * width + sx] = 1;
            }
    for (const Glyph& g : line) {
        int solid = 0, lit = 0;
        for (int y = 0; y < g.h; y++)
            for (int x = 0; x < g.w; x++) {
                int sx = g.x + x, sy = g.y + y;
                if (!g.Writes(sx, sy, width, height)) continue;
                uint16_t t;
                std::memcpy(&t, bytes + size_t(sy) * pitch + sx * 2, 2);
                if (g.ink[size_t(y) * g.w + x] != 1) continue;
                solid++;
                // still there: ours and not faded, or painted over by another recorded letter (text on its shadow, which
                // early in a fade leaves coloured texels with no alpha)
                if ((t & 0xFFF) == (g.colour & 0xFFF)) lit += t && (t >> 12) >= (g.colour >> 12);
                else lit += t && explained[size_t(sy) * width + sx];
            }
        if (!solid) {  // a faint letter only: any of it must still be there
            bool any = false;
            for (int y = 0; y < g.h && !any; y++)
                for (int x = 0; x < g.w && !any; x++) {
                    int sx = g.x + x, sy = g.y + y;
                    if (!g.ink[size_t(y) * g.w + x] || !g.Writes(sx, sy, width, height)) continue;
                    any = explained[size_t(sy) * width + sx] && (bytes[size_t(sy) * pitch + sx * 2 + 1] >> 4);  // a letter's paint
                }
            if (!any && g.Faint(width, height)) return false;
        }
        if (lit * 4 < solid * 3) return false;  // this letter, or a stroke of it, was erased
    }
    if (line.empty()) return false;
    others.assign(size_t(width) * height, 0);
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++) {
            uint16_t t;
            std::memcpy(&t, bytes + size_t(y) * pitch + x * 2, 2);
            if ((t >> 12) && !explained[size_t(y) * width + x]) others[size_t(y) * width + x] = t;
        }
    return true;
}

// those texels, enlarged the way the screen would have shown them (bilinear, weighted by alpha)
void Carry(const std::vector<uint16_t>& others, int width, int height, std::vector<uint8_t>& out) {
    auto at = [&](int x, int y) {
        return others[size_t(std::clamp(y, 0, height - 1)) * width + std::clamp(x, 0, width - 1)];
    };
    for (int oy = 0; oy < height * kScale; oy++) {
        const float fy = (oy + 0.5f) / kScale - 0.5f;
        const int y = int(std::floor(fy));
        for (int ox = 0; ox < width * kScale; ox++) {
            const float fx = (ox + 0.5f) / kScale - 0.5f;
            const int x = int(std::floor(fx));
            const uint16_t t[4] = {at(x, y), at(x + 1, y), at(x, y + 1), at(x + 1, y + 1)};
            if (!(t[0] | t[1] | t[2] | t[3])) continue;
            const float u = fx - x, v = fy - y;
            const float w[4] = {(1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v};
            float a = 0, c[3] = {};
            for (int i = 0; i < 4; i++) {
                const float wa = w[i] * (t[i] >> 12) * 17;
                a += wa;
                for (int k = 0; k < 3; k++) c[k] += wa * (t[i] >> (4 * k) & 15) * 17;
            }
            if (a < 1) continue;
            uint8_t* p = &out[(size_t(oy) * width * kScale + ox) * 4];
            for (int k = 0; k < 3; k++) p[k] = uint8_t(c[k] / a + 0.5f);
            p[3] = uint8_t(a + 0.5f);
        }
    }
}

// the directional pad beside "SCROLL": a 32 pixel all-grey disc, too coarse to smooth
bool IsPad(const std::vector<uint8_t>& in, int w, int h) {
    if (w < 32 || w > 35 || h < 32 || h > 35) return false;  // the picture and its clear pixel all round
    int painted = 0;
    for (size_t i = 0; i < in.size(); i += 4) {
        if (!in[i + 3]) continue;
        const int lo = std::min({in[i], in[i + 1], in[i + 2]}), hi = std::max({in[i], in[i + 1], in[i + 2]});
        if (hi - lo > 34 || hi > 136) return false;  // a colour, or a light one
        painted++;
    }
    return painted * 10 > (w - 2) * (h - 2) * 6;
}

// drawn afresh, 4x: a dark disc with a black rim and a lighter cross outlined in black, as the game's has
std::vector<uint8_t> Pad(const std::vector<uint8_t>& in, int w, int h) {
    int alpha = 0;
    for (size_t i = 3; i < in.size(); i += 4) alpha = std::max(alpha, int(in[i]));  // it may be fading
    std::vector<uint8_t> out(size_t(w) * h * kScale * kScale * 4);
    const float cx = w / 2.0f, cy = h / 2.0f, radius = (std::min(w, h) - 2) / 2.0f;
    for (int oy = 0; oy < h * kScale; oy++)
        for (int ox = 0; ox < w * kScale; ox++) {
            int inside = 0, grey = 0;
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) {
                    const float x = std::fabs((ox + (i + 0.5f) / 4) / kScale - cx);
                    const float y = std::fabs((oy + (j + 0.5f) / 4) / kScale - cy);
                    const float r = std::sqrt(x * x + y * y);
                    if (r > radius) continue;
                    inside++;
                    const float narrow = std::min(x, y), along = std::max(x, y);
                    if (narrow <= 3.0f && along <= radius - 0.8f) grey += 102;  // the cross
                    else if (narrow <= 4.6f || r > radius - 1.1f) grey += 0;    // its outline, and the rim
                    else grey += 68;                                            // the disc
                }
            if (!inside) continue;
            uint8_t* p = &out[(size_t(oy) * w * kScale + ox) * 4];
            p[0] = p[1] = p[2] = uint8_t(grey / inside);
            p[3] = uint8_t(alpha * inside / 16);
        }
    return out;
}

// the button pictures among them, after Carry: each run of painted columns small enough is redrawn with smooth edges
void SmoothCarry(const std::vector<uint16_t>& others, int width, int height, std::vector<uint8_t>& out) {
    auto column = [&](int x) {
        for (int y = 0; y < height; y++)
            if (others[size_t(y) * width + x]) return true;
        return false;
    };
    for (int x0 = 0; x0 < width; x0++) {
        if (!column(x0)) continue;
        int x1 = x0, y0 = height, y1 = -1;
        while (x1 + 1 < width && column(x1 + 1)) x1++;
        for (int y = 0; y < height; y++)
            for (int x = x0; x <= x1; x++)
                if (others[size_t(y) * width + x]) y0 = std::min(y0, y), y1 = std::max(y1, y);
        const int w = x1 - x0 + 3, h = y1 - y0 + 3;  // a clear pixel all round
        if (w <= int(hud_art::kSmoothMax) && h <= int(hud_art::kSmoothMax)) {
            std::vector<uint8_t> in(size_t(w) * h * 4);
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    const uint16_t t = others[size_t(y) * width + x];
                    uint8_t* p = &in[(size_t(y - y0 + 1) * w + x - x0 + 1) * 4];
                    for (int c = 0; c < 4; c++) p[c] = uint8_t((t >> (4 * c) & 15) * 17);
                }
            const std::vector<uint8_t> big = IsPad(in, w, h) ? Pad(in, w, h) : hud_art::Smooth(in, w, h);
            for (int y = 0; y < h * kScale; y++)
                for (int x = 0; x < w * kScale; x++) {
                    const int ox = (x0 - 1) * kScale + x, oy = (y0 - 1) * kScale + y;
                    const uint8_t* p = &big[(size_t(y) * w * kScale + x) * 4];
                    // in the margin, which a neighbour one column away may share, only paint is written
                    const bool own = x >= kScale && x < (w - 1) * kScale;
                    if ((own || p[3]) && ox >= 0 && oy >= 0 && ox < width * kScale && oy < height * kScale)
                        std::memcpy(&out[(size_t(oy) * width * kScale + ox) * 4], p, 4);
                }
        }
        x0 = x1;
    }
}

struct Shape {
    int w = 0, h = 0;
    int left = 0, top = 0;  // from the ink's centre line and the baseline
    std::vector<uint8_t> cover;  // 0..64
};

// the Windows letter for a game letter: capital height and average width fitted to the game font
const Shape& Letter(const Face* face, wchar_t ch, int game_width) {
    static std::map<std::tuple<const Face*, wchar_t, int>, Shape> shapes;
    static std::map<const Face*, std::pair<HFONT, float>> fonts;  // font and horizontal stretch
    auto found = shapes.find({face, ch, game_width});
    if (found != shapes.end()) return found->second;
    static HDC dc = CreateCompatibleDC(nullptr);
    const MAT2 one{{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    auto& font = fonts[face];
    if (!font.first) {
        auto make = [&](int height) {
            return CreateFontW(height, 0, 0, 0, face->weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                               CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face->name);
        };
        auto box = [&](wchar_t c) {
            GLYPHMETRICS m{};
            GetGlyphOutlineW(dc, c, GGO_METRICS, &m, 0, nullptr, &one);
            return m;
        };
        HFONT probe = make(-400);
        if (!probe) return shapes[{face, ch, game_width}];
        HGDIOBJ old = SelectObject(dc, probe);
        float cap = float(box(L'H').gmBlackBoxY);
        int height = cap > 0 ? int(std::lround(400.0f * face->cap * kScale / cap)) : face->cap * kScale * 14 / 10;
        SelectObject(dc, old);
        DeleteObject(probe);
        font.first = make(-height);
        if (!font.first) return shapes[{face, ch, game_width}];
        SelectObject(dc, font.first);
        float widths = 0;
        for (wchar_t c : {L'H', L'O', L'N', L'E', L'A'}) widths += float(box(c).gmBlackBoxX);
        font.second = widths > 0 ? std::clamp(face->widths * kScale / widths, 0.7f, 1.4f) : 1.0f;
    }
    SelectObject(dc, font.first);
    GLYPHMETRICS natural{};
    GetGlyphOutlineW(dc, ch, GGO_METRICS, &natural, 0, nullptr, &one);
    float stretch = font.second;
    if (natural.gmBlackBoxX * stretch > game_width * kScale * 1.05f)
        stretch = game_width * kScale * 1.05f / natural.gmBlackBoxX;
    MAT2 m2 = one;
    int fixed = int(stretch * 65536);
    m2.eM11.value = short(fixed >> 16);
    m2.eM11.fract = WORD(fixed & 0xFFFF);
    Shape& s = shapes[{face, ch, game_width}];
    GLYPHMETRICS m{};
    DWORD size = GetGlyphOutlineW(dc, ch, GGO_GRAY8_BITMAP, &m, 0, nullptr, &m2);
    if (size == GDI_ERROR || !size) return s;
    std::vector<uint8_t> buf(size);
    if (GetGlyphOutlineW(dc, ch, GGO_GRAY8_BITMAP, &m, size, buf.data(), &m2) == GDI_ERROR) return s;
    s.w = int(m.gmBlackBoxX);
    s.h = int(m.gmBlackBoxY);
    s.left = -s.w / 2;
    s.top = -m.gmptGlyphOrigin.y;
    int stride = (s.w + 3) & ~3;
    s.cover.resize(size_t(s.w) * s.h);
    for (int y = 0; y < s.h && size_t(y + 1) * stride <= buf.size(); y++)
        std::memcpy(&s.cover[size_t(y) * s.w], &buf[size_t(y) * stride], size_t(s.w));
    return s;
}

// false: a letter with ink that Windows gives no picture for
bool Draw(const Glyph& g, std::vector<uint8_t>& out, int width, int height) {
    // the game's ink centre places the letter, its baseline sets it down
    int first = g.w, last = -1;
    for (int y = 0; y < g.h; y++)
        for (int x = 0; x < g.w; x++)
            if (g.ink[size_t(y) * g.w + x]) first = std::min(first, x), last = std::max(last, x);
    if (last < first) return true;  // a space
    const Shape& s = Letter(g.face, g.ch, last - first + 1);
    if (s.cover.empty()) return false;
    int cx = (g.x * 2 + first + last + 1) * kScale / 2;
    int by = g.baseline * kScale;
    const int b = (g.colour & 15) * 17, gr = (g.colour >> 4 & 15) * 17, r = (g.colour >> 8 & 15) * 17;
    const int a = (g.colour >> 12) * 17;
    for (int y = 0; y < s.h; y++) {
        int oy = by + s.top + y;
        if (oy < std::max(0, g.clip_t * kScale) || oy >= std::min(height, g.clip_b * kScale)) continue;
        for (int x = 0; x < s.w; x++) {
            int ox = cx + s.left + x;
            if (ox < std::max(0, g.clip_l * kScale) || ox >= std::min(width, g.clip_r * kScale)) continue;
            int sa = s.cover[size_t(y) * s.w + x] * a / 64;
            if (!sa) continue;
            uint8_t* p = &out[(size_t(oy) * width + ox) * 4];
            int under = p[3] * (255 - sa) / 255, total = sa + under;
            p[0] = uint8_t((b * sa + p[0] * under) / total);
            p[1] = uint8_t((gr * sa + p[1] * under) / total);
            p[2] = uint8_t((r * sa + p[2] * under) / total);
            p[3] = uint8_t(total);
        }
    }
    return true;
}

bool Image(uint32_t data, const uint8_t* bytes, uint32_t width, uint32_t height, uint32_t pitch,
           std::vector<uint8_t>& out, uint32_t& out_width, uint32_t& out_height) {
    if (width > 1024 || height > 256) return false;
    std::lock_guard<std::mutex> hold(g_lock);
    auto it = g_lines.find(data & 0x0FFFFFFF);
    if (it == g_lines.end()) {
        return false;
    }
    static std::vector<uint16_t> others;  // under g_lock
    const std::vector<Glyph>& line = it->second.glyphs;
    if (it->second.unknown || !Explains(line, bytes, int(width), int(height), int(pitch), others)) return false;
    const auto plain = std::count_if(line.begin(), line.end(), [](const Glyph& g) { return !g.face; });
    if (plain && size_t(plain) != line.size()) return false;
    out_width = width * kScale;
    out_height = height * kScale;
    if (plain) {
        out = Headline(bytes, int(width), int(height), int(pitch));
        return true;
    }
    out.assign(size_t(out_width) * out_height * 4, 0);
    Carry(others, int(width), int(height), out);
    SmoothCarry(others, int(width), int(height), out);
    for (const Glyph& g : it->second.glyphs)
        if (!Draw(g, out, int(out_width), int(out_height))) {
            return false;
        }
    return true;
}

// nothing painted inside the writer's clip rectangle: a freshly cleared surface
bool Cleared(const uint8_t* bits, int pitch, int left, int top, int right, int bottom) {
    for (int y = top; y < bottom; y++)
        for (int x = left * 2; x < right * 2; x++)
            if (bits[size_t(y) * pitch + x]) return false;
    return true;
}

// one glyph about to be written: left and top in surface pixels, rec its record
void Painted(X86Context& ctx, uint8_t* base, uint32_t rec_va, int left, int top, bool smooth) {
    if (!app::Get().sharp_text) return;
    auto read32 = [&](uint32_t va) {
        uint32_t v;
        std::memcpy(&v, base + va, 4);
        return v;
    };
    const uint32_t font = read32(ctx.ebp + 8), bits = read32(ctx.ebp + 0x38);
    // the antialiased writer keeps a flag in the top byte of its pitch argument once it has written a letter
    const uint32_t pitch = read32(ctx.ebp + 0x3C) & 0x00FFFFFF;
    const uint32_t text = read32(ctx.ebp + 0x0C);
    std::lock_guard<std::mutex> hold(g_lock);
    const uint32_t surface = bits & 0x0FFFFFFF;
    // the writer's clip rectangle: left, top, right, bottom
    const int clip_l = int(read32(ctx.ebp + 0x1C)), clip_t = int(read32(ctx.ebp + 0x20));
    const int clip_r = int(read32(ctx.ebp + 0x24)), clip_b = int(read32(ctx.ebp + 0x28));
    if (pitch > 4096 || clip_l < 0 || clip_t < 0 || clip_b > 1024 || clip_r > int(pitch / 2)) {
        return;
    }
    if (clip_r <= clip_l || clip_b <= clip_t) return;  // an empty rectangle: nothing is written
    const uint8_t* rec = base + rec_va;
    const int h = rec[0], w = rec[1];
    if (left >= clip_r || left + w <= clip_l || top >= clip_b || top + h <= clip_t) return;  // nothing is written
    if (g_lines.size() > 1024) g_lines.clear();
    Line& line = g_lines[surface];
    if ((!line.glyphs.empty() || line.unknown) && Cleared(base + bits, int(pitch), clip_l, clip_t, clip_r, clip_b)) {
        // the letters that had paint in the blank rectangle are gone, those elsewhere on the surface stay
        std::erase_if(line.glyphs, [&](const Glyph& o) { return o.Inked(clip_l, clip_t, clip_r, clip_b); });
        // an unknown letter may lie outside the rectangle: only a blank one from the surface's corner and full width ends it
        if (line.glyphs.empty() && (!line.unknown || (!clip_l && !clip_t && clip_r == int(pitch / 2)))) line = Line{};
    }
    // an unknown letter alone cannot be looked for: it stays until the surface is found blank
    if (!line.glyphs.empty() && !Present(line.glyphs, base + bits, int(pitch / 2), clip_b, int(pitch))) line = Line{};
    auto face = g_fonts.find(font);
    const uint32_t run_bits = read32(ctx.ebp + 0x4C), aa_bits = smooth ? read32(ctx.ebp + 0x50) : 0;
    if (face == g_fonts.end() || line.glyphs.size() >= 512 || run_bits < 1 || run_bits > 8 || aa_bits > 8) {
        line.unknown = true;  // the surface then stays the game's
        return;
    }
    Glyph g;
    std::memcpy(&g.ch, base + text, 2);
    g.face = face == g_fonts.end() ? nullptr : face->second;
    g.x = left;
    g.y = top;
    g.w = w;
    g.h = h;
    g.baseline = top + int(int8_t(rec[4]));
    std::memcpy(&g.colour, base + ctx.ebp + 0x44, 2);
    g.ink = Ink(rec, int(run_bits), int(aa_bits));
    // a letter cut by the clip rectangle (a descender on a surface's last line) keeps its box, for its shape and place
    g.clip_l = clip_l, g.clip_t = clip_t, g.clip_r = clip_r, g.clip_b = clip_b;
    if (!g.Inked(clip_l, clip_t, clip_r, clip_b)) return;  // a space, or all its ink clipped away
    line.glyphs.push_back(std::move(g));
}

}  // namespace

// XFONT open (0x1CC503): eax the font file, edx the font object
void TextArt_Font(X86Context& ctx, uint8_t* base) {
    const uint8_t* file = base + ctx.eax;
    uint32_t h = 2166136261u;
    for (int i = 0; i < 64; i++) h = (h ^ file[i]) * 16777619u;
    std::lock_guard<std::mutex> hold(g_lock);
    g_fonts.erase(ctx.edx);
    if (!app::Get().sharp_text) return;
    for (const Face& f : kFaces)
        if (f.hash == h) g_fonts[ctx.edx] = &f;
    if (h == 0x753e95c8) g_fonts[ctx.edx] = nullptr;  // the headings' own lettering
    static int logged = 0;
    if (logged++ < 32) LOGR("sharp text: font %08x %s", h, g_fonts.count(ctx.edx) ? g_fonts[ctx.edx] ? "redrawn" : "smoothed" : "left as the game's");
    gpu::text_image = Image;
}
void TextArt_Glyph(X86Context& ctx, uint8_t* base) {  // 0x1CCF75, the plain 16 bit writer
    Painted(ctx, base, ctx.ebx, int(ctx.ecx), int(ctx.eax), false);
}
void TextArt_SmoothGlyph(X86Context& ctx, uint8_t* base) {  // 0x1CD224, the antialiased 16 bit writer
    Painted(ctx, base, ctx.edx, int(ctx.ecx), int(ctx.eax), true);
}
