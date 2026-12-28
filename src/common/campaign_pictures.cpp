#include "campaign_pictures.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace campaign {

namespace {

constexpr double kDegree = std::numbers::pi / 180;

double Dot(const Vec& a, const Vec& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec operator+(const Vec& a, const Vec& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(const Vec& a, const Vec& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(const Vec& a, double k) { return {a.x * k, a.y * k, a.z * k}; }
std::optional<Vec> Unit(const Vec& a) {
    double size = std::sqrt(Dot(a, a));
    if (size <= 1e-9) return std::nullopt;
    return a * (1 / size);
}

// ---- small picture tools

struct Grey {  // one channel
    int w, h;
    std::vector<uint8_t> px;
    Grey(int width, int height) : w(width), h(height), px(size_t(width) * size_t(height)) {}
    uint8_t& At(int x, int y) { return px[size_t(y) * size_t(w) + size_t(x)]; }
    uint8_t At(int x, int y) const { return px[size_t(y) * size_t(w) + size_t(x)]; }
    uint8_t Near(int x, int y) const { return At(std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1)); }
};

Picture Crop(const Picture& in, int x0, int y0, int x1, int y1) {
    Picture out(x1 - x0, y1 - y0);
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++)
            if (x + x0 >= 0 && x + x0 < in.w && y + y0 >= 0 && y + y0 < in.h) std::memcpy(out.At(x, y), in.At(x + x0, y + y0), 4);
    return out;
}

void Paste(Picture& on, const Picture& what, int x0, int y0) {
    for (int y = 0; y < what.h; y++)
        for (int x = 0; x < what.w; x++)
            if (x + x0 >= 0 && x + x0 < on.w && y + y0 >= 0 && y + y0 < on.h) std::memcpy(on.At(x + x0, y + y0), what.At(x, y), 4);
}

// a colour, as strong as the mask says
void Tint(Picture& on, const std::array<int, 4>& colour, const Grey& mask, int x0, int y0, int rows) {
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < mask.w; x++) {
            if (x + x0 < 0 || x + x0 >= on.w || y + y0 < 0 || y + y0 >= on.h) continue;
            uint8_t* p = on.At(x + x0, y + y0);
            int k = mask.At(x, y);
            for (size_t c = 0; c < 4; c++) p[c] = uint8_t((colour[c] * k + p[c] * (255 - k) + 127) / 255);
        }
}

Picture Mirror(const Picture& in) {
    Picture out(in.w, in.h);
    for (int y = 0; y < in.h; y++)
        for (int x = 0; x < in.w; x++) std::memcpy(out.At(x, y), in.At(in.w - 1 - x, y), 4);
    return out;
}

// larger, with a cubic curve through the pixels
Grey Enlarge(const Grey& in, int w, int h) {
    Grey out(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double u = (x + .5) * in.w / w - .5, v = (y + .5) * in.h / h - .5, sum = 0;
            int iu = int(std::floor(u)), iv = int(std::floor(v));
            for (int b = -1; b < 3; b++)
                for (int a = -1; a < 3; a++) sum += in.Near(iu + a, iv + b) * Cubic(u - iu - a) * Cubic(v - iv - b);
            out.At(x, y) = uint8_t(std::clamp(sum + .5, 0., 255.));
        }
    return out;
}

// the largest (or smallest) value in a square around each pixel
Grey Extreme(const Grey& in, int reach, bool largest) {
    Grey out(in.w, in.h);
    for (int y = 0; y < in.h; y++)
        for (int x = 0; x < in.w; x++) {
            uint8_t best = in.At(x, y);
            for (int b = -reach; b <= reach; b++)
                for (int a = -reach; a <= reach; a++)
                    best = largest ? std::max(best, in.Near(x + a, y + b)) : std::min(best, in.Near(x + a, y + b));
            out.At(x, y) = best;
        }
    return out;
}

// ---- lettering: a plane's name in the game's own letters, taken from the name signs of its planes

constexpr std::array<int, 4> kGold{212, 164, 33, 255}, kSilver{174, 174, 173, 255};  // an upgraded plane's is in silver
constexpr double kSlant = .27;       // pixels to the right for each row upwards
constexpr int kTop = 6, kFoot = 25;  // rows of the lettering on a sign

struct Glyph {
    char letter;
    const char* sign;
    double left, right;  // edges at the foot of the letter
};
constexpr Glyph kGlyphs[] = {
    {'A', "piranha", 128.7, 141},      {'B', "brigand", 63.5, 76.5},  {'D', "brigand", 130.9, 142},
    {'E', "bandito", 122.8, 132.5},    {'F', "desertfox", 119, 131},  {'H', "cajunseaplane", 109.5, 122.3},
    {'I', "minigyro", 87.5, 94.5},     {'L', "biplane", 137.2, 147},  {'M', "minigyro", 54, 68.3},
    {'N', "cajunseaplane", 128.6, 141}, {'O', "gangster", 117.4, 128.4}, {'P', "piranha", 63.5, 75},
    {'R', "brigand", 77.3, 89.2},      {'U', "gangster", 78.8, 90.3}, {'V', "devastator", 72.6, 81.8},
    {'Y', "bandito", 92.8, 103.2}};

const Picture& Stock(const Pictures& stock, const std::string& name) {
    auto it = stock.find(name);
    if (it == stock.end() || it->second.w != 256) throw std::runtime_error("the hangar has no " + name);
    return it->second;
}
const Picture& StockSign(const Pictures& stock, const std::string& plane) { return Stock(stock, "ui_pandora_planestats_pf_" + plane); }

// the word as a mask, as high as the rows of the lettering
Grey Lettering(const Pictures& stock, const std::string& name) {
    Grey line(256, kFoot - kTop);
    double at = 4;
    for (char c : name) {
        c = c >= 'a' && c <= 'z' ? char(c - 32) : c;
        auto g = std::find_if(std::begin(kGlyphs), std::end(kGlyphs), [&](const Glyph& i) { return i.letter == c; });
        if (g == std::end(kGlyphs)) throw std::runtime_error("no letter for a sign");
        const Picture& sign = StockSign(stock, g->sign);
        int move = int(std::lround(at - g->left));
        for (int y = 0; y < line.h; y++) {
            double lean = kSlant * (line.h - y);
            for (int x = std::max(0L, std::lround(g->left + lean)); x < std::min<long>(sign.w, std::lround(g->right + lean)); x++) {
                if (x + move < 0 || x + move >= line.w) continue;
                const uint8_t* p = sign.At(x, y + kTop);
                double gold = std::clamp((p[1] - p[2] - 14) / double(kGold[1] - kGold[2] - 14), 0., 1.);
                int v = int(std::lround(255 * gold));
                uint8_t& to = line.At(x + move, y);
                if (v > 40) to = uint8_t(std::max<int>(to, v));  // less is the wood behind the letters
            }
        }
        at += g->right - g->left;
    }
    int left = line.w, right = 0;
    for (int y = 0; y < line.h; y++)
        for (int x = 0; x < line.w; x++)
            if (line.At(x, y)) left = std::min(left, x), right = std::max(right, x + 1);
    Grey out(std::max(1, right - left), line.h);
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++) out.At(x, y) = line.Near(x + left, y);
    return out;
}

// rows of the bars for armour, speed and weapon: on a sign, on an upgrade picture
constexpr int kSignBars[3][2] = {{28, 47}, {47, 66}, {66, 86}}, kPageBars[3][2] = {{158, 187}, {187, 217}, {217, 248}};

std::string BarsOf(const Bars& bars, int i, bool upgraded) { return Lower(bars.plane[i]) + (upgraded ? "_upgrade" : ""); }

}  // namespace

Picture Sign(const Pictures& stock, const std::string& name, const Bars& bars, bool upgraded) {
    Picture board = StockSign(stock, std::string("bandito") + (upgraded ? "_upgrade" : "")), out = board;
    for (int i = 0; i < 3; i++)
        Paste(out, Crop(StockSign(stock, BarsOf(bars, i, upgraded)), 0, kSignBars[i][0], 256, kSignBars[i][1]), 0, kSignBars[i][0]);
    // plain wood over the old name
    Picture clean = Crop(board, 54, kTop, 73, kFoot), turned = Mirror(clean);
    for (int k = 0; k < 4; k++) Paste(out, k % 2 ? clean : turned, 73 + 19 * k, kTop);
    Grey word = Lettering(stock, name);
    int x = 105 - word.w / 2;
    const int shadow[4][2] = {{1, 1}, {2, 1}, {2, 2}, {3, 2}};
    for (auto& move : shadow) Tint(out, {0, 0, 0, 255}, word, x + move[0], kTop + move[1], word.h - move[1]);
    Tint(out, upgraded ? kSilver : kGold, word, x, kTop, word.h);
    return out;
}

Picture UpgradePage(const Pictures& stock, const std::string& name, const Bars& bars, bool upgraded, const Picture& plane) {
    Picture out = Stock(stock, std::string("ui_pandora_stats_desertfox") + (upgraded ? "_upgrade" : ""));
    for (int i = 0; i < 3; i++)
        Paste(out, Crop(Stock(stock, "ui_pandora_stats_" + BarsOf(bars, i, upgraded)), 0, kPageBars[i][0], 256, kPageBars[i][1]), 0, kPageBars[i][0]);
    Paste(out, Picture(256, 156), 0, 0);
    Grey word = Lettering(stock, name);
    word = Enlarge(word, int(std::lround(word.w * 1.07)), int(std::lround(word.h * 1.07)));
    for (int y = 0; y < word.h; y++)
        for (int x = 0; x < word.w; x++) {
            int v = std::min(255, word.At(x, y) * 3 / 2), to = 97 - word.w / 2 + x;
            if (v <= 90 || to < 0 || to >= out.w) continue;
            uint8_t* p = out.At(to, 8 + y);
            for (size_t k = 0; k < 3; k++) p[k] = uint8_t(kGold[k] * v / 255);
            p[3] = 255;
        }
    for (int y = 0; y < plane.h; y++)
        for (int x = 0; x < plane.w; x++) {
            int tx = 97 - plane.w / 2 + x, ty = 96 - plane.h / 2 + y;
            const uint8_t* p = plane.At(x, y);
            if (p[3] <= 127 || tx < 0 || tx >= out.w || ty < 0 || ty >= out.h) continue;
            std::memcpy(out.At(tx, ty), p, 3);
            out.At(tx, ty)[3] = 255;
        }
    return out;
}

// ---- the plane, drawn from its model: seen straight on without perspective, lit from above

Picture DrawPlane(const Bytes& model, const std::map<std::string, Picture>& skins, const View& view) {
    constexpr int kW = 230, kH = 160, kSmooth = 3, w = kW * kSmooth, h = kH * kSmooth;
    const double scale = view.scale * kSmooth;
    const double cy = std::cos(view.yaw * kDegree), sy = std::sin(view.yaw * kDegree);
    const double cp = std::cos(view.pitch * kDegree), sp = std::sin(view.pitch * kDegree);
    auto turn = [&](const Vec& p) {
        double x = p.x * cy + p.z * sy, z = p.z * cy - p.x * sy;
        return Vec{x, p.y * cp - z * sp, p.y * sp + z * cp};
    };
    const Vec light{-.35, .78, -.52};
    Picture big(w, h);
    std::vector<double> depth(size_t(w) * h, 1e9);
    std::vector<Node> nodes = Nodes(model);
    for (const Mesh& m : Meshes(model)) {
        const Node* node = nullptr;
        for (const Node& n : nodes)
            if (n.start < m.at) node = &n;
        if (!node || m.triangles.size() < 3 || node->name.rfind("prop", 0) == 0) continue;  // two triangles only mark a place
        auto found = skins.find(Lower(m.textures[0]));
        if (found == skins.end()) throw std::runtime_error("a pack lacks the picture " + m.textures[0]);
        const Picture& skin = found->second;
        auto placed = [&](const Vec& p) {
            const float* r = node->matrix;
            return Vec{p.x * r[0] + p.y * r[3] + p.z * r[6], p.x * r[1] + p.y * r[4] + p.z * r[7], p.x * r[2] + p.y * r[5] + p.z * r[8]};
        };
        std::vector<Vec> pos;
        std::vector<double> shade;
        const Vec move = Vec{node->pos[0], node->pos[1], node->pos[2]} - view.middle;
        for (const Vec& p : m.pos) pos.push_back(turn(placed(p) + move));
        for (const Vec& n : m.normal) {
            Vec to = turn(placed(n));
            double size = std::sqrt(Dot(to, to));
            shade.push_back(.5 + .75 * std::max(0., Dot(to, light) / (size > 0 ? size : 1)));
        }
        for (auto& t : m.triangles) {
            double x[3], y[3];
            for (size_t i = 0; i < 3; i++) x[i] = w / 2. + pos[t[i]].x * scale, y[i] = h / 2. - pos[t[i]].y * scale;
            double area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            if (std::fabs(area) < 1e-6) continue;
            int left = std::max(0, int(std::min({x[0], x[1], x[2]}))), right = std::min(w - 1, int(std::max({x[0], x[1], x[2]})));
            int top = std::max(0, int(std::min({y[0], y[1], y[2]}))), foot = std::min(h - 1, int(std::max({y[0], y[1], y[2]})));
            for (int py = top; py <= foot; py++)
                for (int px = left; px <= right; px++) {
                    double k[3], cx = px + .5 - x[0], cy2 = py + .5 - y[0];
                    k[1] = (cx * (y[2] - y[0]) - (x[2] - x[0]) * cy2) / area;
                    k[2] = ((x[1] - x[0]) * cy2 - cx * (y[1] - y[0])) / area;
                    k[0] = 1 - k[1] - k[2];
                    if (std::min({k[0], k[1], k[2]}) < 0) continue;
                    double z = 0, u = 0, v = 0, s = 0;
                    for (size_t i = 0; i < 3; i++)
                        z += k[i] * pos[t[i]].z, u += k[i] * m.uv[t[i]][0], v += k[i] * m.uv[t[i]][1], s += k[i] * shade[t[i]];
                    double& nearest = depth[size_t(py) * w + size_t(px)];
                    if (z >= nearest) continue;
                    auto wrap = [](double at, int size) { return int(((long long)(at * size) % size + size) % size); };
                    const uint8_t* colour = skin.At(wrap(u, skin.w), wrap(v, skin.h));
                    if (colour[3] < 128) continue;
                    nearest = z;
                    uint8_t* to = big.At(px, py);
                    for (int c = 0; c < 3; c++) to[c] = uint8_t(std::min(255., colour[c] * s));
                    to[3] = 255;
                }
        }
    }
    // smaller, and cut to the plane
    Picture out(kW, kH);
    int left = kW, right = 0, top = kH, foot = 0;
    for (int y = 0; y < kH; y++)
        for (int x = 0; x < kW; x++) {
            int sum[3] = {}, drawn = 0;
            for (int b = 0; b < kSmooth; b++)
                for (int a = 0; a < kSmooth; a++) {
                    const uint8_t* p = big.At(x * kSmooth + a, y * kSmooth + b);
                    if (!p[3]) continue;
                    drawn++;
                    for (int c = 0; c < 3; c++) sum[c] += p[c];
                }
            if (!drawn) continue;
            uint8_t* to = out.At(x, y);
            for (int c = 0; c < 3; c++) to[c] = uint8_t(sum[c] / drawn);
            to[3] = uint8_t(255 * drawn / (kSmooth * kSmooth));
            left = std::min(left, x), right = std::max(right, x + 1), top = std::min(top, y), foot = std::max(foot, y + 1);
        }
    if (left >= right) throw std::runtime_error("a plane has nothing to draw");
    return Crop(out, left, top, right, foot);
}

// ---- the shine

std::string SurfaceName(const std::string& skin) { return skin.substr(0, skin.size() - 4) + "~n.tga"; }

// thin dark lines of the paint become grooves; stripes and emblems are too wide to count, so they stay flat
Picture Surface(const Picture& skin, int w, int h, const std::vector<Box>& dull) {
    constexpr int kPaint = 110, kLine = 200, kMatte = 235;  // how matte: the middle values of the game's own maps
    constexpr double kSteep = .006, kMost = .35;            // how deep its panel lines are
    if (skin.w % w || skin.h % h) throw std::runtime_error("a paint has the wrong size");
    Grey raw(w, h), grey(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t* p = skin.At(x * (skin.w / w), y * (skin.h / h));
            raw.At(x, y) = uint8_t((p[0] * 19595 + p[1] * 38470 + p[2] * 7471 + 0x8000) >> 16);
        }
    const double side = .04;  // a very light blur: what a radius of .4 pixels gives a neighbour
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double sum = 0;
            for (int b = -1; b < 2; b++)
                for (int a = -1; a < 2; a++) sum += raw.Near(x + a, y + b) * (a ? side : 1 - 2 * side) * (b ? side : 1 - 2 * side);
            grey.At(x, y) = uint8_t(sum + .5);
        }
    Grey closed = Extreme(Extreme(grey, 2, true), 2, false), deep(w, h);
    for (size_t i = 0; i < deep.px.size(); i++) deep.px[i] = uint8_t(std::max(0, closed.px[i] - grey.px[i] - 8));  // 8: compression noise
    Picture out(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double a = (deep.At((x + 1) % w, y) - deep.At((x + w - 1) % w, y)) / 2. * kSteep;
            double b = (deep.At(x, (y + 1) % h) - deep.At(x, (y + h - 1) % h)) / 2. * kSteep;
            double size = std::hypot(a, b), k = size > kMost ? kMost / size : 1;
            a *= k, b *= k;
            const double to[3] = {a, b, std::sqrt(1 - a * a - b * b)};
            uint8_t* p = out.At(x, y);
            for (int c = 0; c < 3; c++) p[c] = uint8_t(std::lround(127.5 + 127.5 * to[c]));
            p[3] = uint8_t(std::min(kLine, kPaint + 2 * deep.At(x, y)));
            for (const Box& d : dull)
                if (x >= d.x0 && x < d.x1 && y >= d.y0 && y < d.y1) p[3] = kMatte;
        }
    return out;
}

namespace {

// for each vertex: where the texture's u and v point on the plane, and the normal
std::vector<std::array<Vec, 3>> Directions(const Mesh& m) {
    std::vector<std::array<Vec, 2>> along(m.pos.size());
    for (auto& t : m.triangles) {
        Vec e = m.pos[t[1]] - m.pos[t[0]], f = m.pos[t[2]] - m.pos[t[0]];
        double u1 = m.uv[t[1]][0] - m.uv[t[0]][0], v1 = m.uv[t[1]][1] - m.uv[t[0]][1];
        double u2 = m.uv[t[2]][0] - m.uv[t[0]][0], v2 = m.uv[t[2]][1] - m.uv[t[0]][1];
        double area = u1 * v2 - u2 * v1;
        if (std::fabs(area) < 1e-12) continue;
        const Vec ways[2] = {(e * v2 - f * v1) * (1 / area), (f * u1 - e * u2) * (1 / area)};
        for (size_t k = 0; k < 2; k++)
            if (auto way = Unit(ways[k]))
                for (uint16_t i : t) along[i][k] = along[i][k] + *way;
    }
    std::vector<std::array<Vec, 3>> out;
    for (size_t i = 0; i < m.pos.size(); i++) {
        Vec n = Unit(m.normal[i]).value_or(Vec{0, 1, 0});
        auto across = [&](const Vec& a) { return Unit(a - n * Dot(a, n)); };  // the part at a right angle to the normal
        Vec u = across(along[i][0]).value_or(*across(std::fabs(n.x) < .9 ? Vec{1, 0, 0} : Vec{0, 0, 1}));
        Vec v = across(along[i][1]).value_or(Vec{n.y * u.z - n.z * u.y, n.z * u.x - n.x * u.z, n.x * u.y - n.y * u.x});
        out.push_back({u, v, n});
    }
    return out;
}

}  // namespace

Bytes Polish(const Bytes& model, const std::string& skin) {
    constexpr uint32_t kPlain = 0x42, kBump = 0x43;  // Model_Damage_Env, Model_Damage_Bump_Env
    const std::string fourth = SurfaceName(skin);
    Bytes out;
    size_t from = 0;
    auto keep = [&](size_t to) {
        out.insert(out.end(), model.begin() + std::ptrdiff_t(from), model.begin() + std::ptrdiff_t(to));
        from = to;
    };
    for (const Mesh& m : Meshes(model)) {
        // before the first texture's name: u32 material, u32 colour, 7 flags, u8 textures as bits
        if (m.at < 16 || Get<uint32_t>(model, m.at - 16) != kPlain || Lower(m.textures[0]) != skin) continue;
        const uint8_t* flags = model.data() + m.at - 8;
        const uint8_t usual[7] = {1, 1, 0, 0, 0, 0, 7};
        if (m.textures.size() != 3 || m.directions || (flags[0] != 5 && flags[0] != 7) || std::memcmp(flags + 1, usual, 7))
            throw std::runtime_error("a model has an unknown material");
        keep(m.at - 16);
        Put(out, kBump);
        from += 4;
        keep(m.at - 8);
        out.push_back(7);
        from++;
        keep(m.at - 1);
        out.push_back(15);
        from++;
        keep(m.vertices);
        Put(out, uint32_t(fourth.size() + 1));
        out.insert(out.end(), fourth.begin(), fourth.end());
        out.push_back(0);
        keep(m.mark);
        out.push_back(1);
        from++;
        Put(out, uint16_t(m.pos.size()));
        for (auto& row : Directions(m)) {
            for (const Vec& v : row) Put(out, float(v.x)), Put(out, float(v.y)), Put(out, float(v.z));
            for (int k = 0; k < 3; k++) Put(out, 0.f);
        }
    }
    if (!from) throw std::runtime_error("no part of a model wears " + skin);
    keep(model.size());
    return out;
}

}  // namespace campaign
