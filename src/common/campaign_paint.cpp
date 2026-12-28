#include "campaign_paint.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "campaign_build.h"

namespace campaign {
namespace {

constexpr double kPi = std::numbers::pi;

struct Plane {  // one colour of a picture
    int w = 0, h = 0;
    std::vector<float> v;
    Plane(int width, int height) : w(width), h(height), v(size_t(width) * size_t(height)) {}
    float& At(int x, int y) { return v[size_t(y) * size_t(w) + size_t(x)]; }
    float At(int x, int y) const { return v[size_t(y) * size_t(w) + size_t(x)]; }
    float Edge(int x, int y) const { return At(std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1)); }
};

Plane Channel(const Picture& p, int c) {
    Plane out(p.w, p.h);
    for (size_t i = 0; i < out.v.size(); i++) out.v[i] = p.px[i * 4 + size_t(c)];
    return out;
}

void Put(Picture& p, int c, const Plane& from) {
    for (size_t i = 0; i < from.v.size(); i++) p.px[i * 4 + size_t(c)] = uint8_t(std::clamp(from.v[i] + .5f, 0.f, 255.f));
}

double Lanczos(double x) {
    if (x == 0) return 1;
    if (std::fabs(x) >= 3) return 0;
    x *= kPi;
    return std::sin(x) / x * std::sin(x / 3) / (x / 3);
}

Plane Turned(const Plane& p) {
    Plane out(p.h, p.w);
    for (int y = 0; y < p.h; y++)
        for (int x = 0; x < p.w; x++) out.At(y, x) = p.At(x, y);
    return out;
}

// the rows made wider; twice with a turn after each is both directions
Plane Wider(const Plane& p, int w, double (*kernel)(double), double reach) {
    Plane out(w, p.h);
    const double step = double(p.w) / w;
    for (int x = 0; x < w; x++) {
        const double middle = (x + .5) * step;
        const int from = std::max(0, int(middle - reach + .5)), to = std::min(p.w, int(middle + reach + .5));
        std::vector<double> weight;
        double sum = 0;
        for (int i = from; i < to; i++) sum += weight.emplace_back(kernel(i + .5 - middle));
        for (int y = 0; y < p.h; y++) {
            double v = 0;
            for (int i = from; i < to; i++) v += p.At(i, y) * weight[size_t(i - from)];
            out.At(x, y) = float(std::clamp(v / sum, 0., 255.));
        }
    }
    return out;
}
Plane Larger(const Plane& p, double (*kernel)(double) = Cubic, double reach = 2) {
    return Turned(Wider(Turned(Wider(p, p.w * kPaintScale, kernel, reach)), p.h * kPaintScale, kernel, reach));
}

Plane Smaller(const Plane& p) {
    Plane out(p.w / kPaintScale, p.h / kPaintScale);
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++) {
            float sum = 0;
            for (int i = 0; i < kPaintScale * kPaintScale; i++) sum += p.At(x * kPaintScale + i % kPaintScale, y * kPaintScale + i / kPaintScale);
            out.At(x, y) = sum / (kPaintScale * kPaintScale);
        }
    return out;
}

Plane Blurred(const Plane& p, double radius) {
    std::vector<float> weight;
    float sum = 0;
    const int reach = int(std::ceil(radius * 3));
    for (int i = -reach; i <= reach; i++) sum += weight.emplace_back(float(std::exp(-i * i / (2 * radius * radius))));
    for (float& w : weight) w /= sum;
    auto rows = [&](const Plane& in) {
        Plane out(in.w, in.h);
        for (int y = 0; y < in.h; y++)
            for (int x = 0; x < in.w; x++) {
                float v = 0;
                for (int i = -reach; i <= reach; i++) v += in.At(std::clamp(x + i, 0, in.w - 1), y) * weight[size_t(i + reach)];
                out.At(x, y) = v;
            }
        return out;
    };
    return Turned(rows(Turned(rows(p))));
}

// the nth smallest of each spot's nine
Plane Rank(const Plane& p, int n) {
    Plane out(p.w, p.h);
    for (int y = 0; y < p.h; y++)
        for (int x = 0; x < p.w; x++) {
            float near[9];
            for (int i = 0; i < 9; i++) near[i] = p.Edge(x + i % 3 - 1, y + i / 3 - 1);
            std::nth_element(near, near + n, near + 9);
            out.At(x, y) = near[n];
        }
    return out;
}

// the broad colours of the small picture, and no spot much lighter or darker than its surroundings there. Only the
// blurred difference is put back: the exact one would bring back the old pixels and their compression noise
Plane Hold(Plane big, const Plane& small) {
    constexpr float kMargin = 12;
    Plane calm = Rank(small, 4), dark(small.w, small.h);  // a single stray pixel is no reason for a speck
    for (size_t i = 0; i < dark.v.size(); i++) dark.v[i] = std::min(calm.v[i], small.v[i]);
    const Plane low = Larger(Rank(dark, 0)), high = Larger(Rank(calm, 8));
    const Plane wanted = Blurred(small, 2);
    for (int round = 0; round < 2; round++) {
        Plane miss = Blurred(Smaller(big), 2);
        for (size_t i = 0; i < miss.v.size(); i++) miss.v[i] = wanted.v[i] - miss.v[i] + 128;
        miss = Larger(miss);
        for (size_t i = 0; i < big.v.size(); i++)
            big.v[i] = std::clamp(big.v[i] + miss.v[i] - 128, std::max(low.v[i] - kMargin, 0.f), std::min(high.v[i] + kMargin, 255.f));
    }
    return big;
}

// ---- the hand of cards

constexpr int kCards[] = {264, 176, 384, 250}, kAround = 8;  // on the Devastator's 512 x 512 paint

struct Hand {
    const char* paint;
    double x, y;          // the middle, on the small paint
    double turn, width;   // degrees against the clock
    int box[4];           // drawn only in here
    float strength;       // how worn it is
    bool mirrored;
};
const Hand kHands[] = {
    {"fury_pf_upgrade", 102 + 17.25, 64 + 14.75, 200, 42, {102, 64, 138, 95}, 1, false},
    {"firebrand_pf_upgrade", 192 + 19.5, 25 + 14, 200, 37, {192, 25, 230, 53}, .6f, false},
    {"firebrand_pf_upgrade", 22 + 22.25, 202 + 14.25, 180, 40.5, {22, 202, 64, 231}, 1, false},
    {"vampire_pf_upgrade", 52 + 30, 4 + 17.5, 180, 60, {52, 4, 118, 42}, .8f, true},
};

// the cards with the paint around them clear: walk in from the edge until their black outline
Picture CutOut(const Picture& cards) {
    const int w = cards.w - 2 * kAround, h = cards.h - 2 * kAround;
    Picture out(w, h);
    for (int y = 0; y < h; y++) std::copy_n(cards.At(kAround, y + kAround), w * 4, out.At(0, y));
    Plane mask(w, h);
    std::fill(mask.v.begin(), mask.v.end(), 255.f);
    std::vector<std::pair<int, int>> todo;
    for (int x = 0; x < w; x++) todo.insert(todo.end(), {{x, 0}, {x, h - 1}});
    for (int y = 0; y < h; y++) todo.insert(todo.end(), {{0, y}, {w - 1, y}});
    while (!todo.empty()) {
        auto [x, y] = todo.back();
        todo.pop_back();
        if (x < 0 || y < 0 || x >= w || y >= h || mask.At(x, y) == 0) continue;
        const uint8_t* p = out.At(x, y);
        if (p[0] + p[1] + p[2] < 75) continue;
        mask.At(x, y) = 0;
        todo.insert(todo.end(), {{x + 1, y}, {x - 1, y}, {x, y + 1}, {x, y - 1}});
    }
    Put(out, 3, Rank(Rank(mask, 0), 8));
    return out;
}

// enlarged: cards and the paint around them, four times as large. The outline's soft edge is drawn in
Picture Emblem(const Picture& cards, const Picture& enlarged) {
    const Picture small = CutOut(cards);
    Picture out(small.w * kPaintScale, small.h * kPaintScale);
    for (int y = 0; y < out.h; y++) std::copy_n(enlarged.At(kAround * kPaintScale, y + kAround * kPaintScale), out.w * 4, out.At(0, y));
    Plane mask = Larger(Channel(small, 3));
    for (float& v : mask.v) v = std::clamp((v - 96) * 4, 0.f, 255.f);
    Put(out, 3, mask);
    return out;
}

void Draw(Picture& big, const Hand& hand, const Picture& emblem) {
    constexpr int kFine = 4;  // samples across a pixel
    const double cosine = std::cos(hand.turn * kPi / 180), sine = std::sin(hand.turn * kPi / 180);
    const double shrink = emblem.w / (hand.width * kPaintScale);
    for (int y = hand.box[1] * kPaintScale; y < hand.box[3] * kPaintScale; y++)
        for (int x = hand.box[0] * kPaintScale; x < hand.box[2] * kPaintScale; x++) {
            double sum[4] = {};
            for (int s = 0; s < kFine * kFine; s++) {
                const double dx = x + (s % kFine + .5) / kFine - hand.x * kPaintScale, dy = y + (s / kFine + .5) / kFine - hand.y * kPaintScale;
                double u = (dx * cosine - dy * sine) * shrink;
                const double v = (dx * sine + dy * cosine) * shrink + emblem.h / 2.;
                if (hand.mirrored) u = -u;
                const int ex = int(std::floor(u + emblem.w / 2.)), ey = int(std::floor(v));
                if (ex < 0 || ey < 0 || ex >= emblem.w || ey >= emblem.h) continue;
                const uint8_t* p = emblem.At(ex, ey);
                for (int c = 0; c < 3; c++) sum[c] += p[c] * p[3] / 255.;
                sum[3] += p[3] / 255.;
            }
            if (sum[3] <= 0) continue;
            const double cover = sum[3] / (kFine * kFine) * hand.strength;
            uint8_t* to = big.At(x, y);
            for (int c = 0; c < 3; c++) to[c] = uint8_t(std::lround(to[c] + (sum[c] / sum[3] - to[c]) * cover));
        }
}

}  // namespace

Paints FindPaints(const Bytes& disc, const Bytes& made) {
    Paints out;
    const Archive archive(made);
    for (int plane = 0; plane < kPlanes; plane++)
        for (bool upgraded : {false, true}) {
            const std::string file = "ca/res/" + Entry(plane, upgraded) + ".bin";
            // without the Fury's pack the files of its names are the enemy's, which keeps its own paint
            if (!archive.Has(file) || (plane == 0 && !archive.Has("ca/res/" + std::string(kEnemyFury[0]) + ".bin"))) continue;
            const std::string worn = Lower(kPlaneNames[plane]) + (upgraded ? "_pf_upgrade" : "_pf");
            int skin = -1;
            std::vector<Paint> wrecks;
            for (const Record& r : LoadPlane(archive.Read(file))) {
                if (r.kind != Record::Texture) continue;
                std::string name = Lower(r.name);
                if (!name.ends_with(".tga")) continue;
                name.resize(name.size() - 4);
                if (name != worn && !name.ends_with("_wreck")) continue;
                // it becomes the name of a file, and comes from a pack
                const auto plain = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; };
                if (!std::all_of(name.begin(), name.end(), plain)) throw std::runtime_error("a paint has a name that is not allowed: " + name);
                if (name.ends_with("_wreck")) wrecks.push_back({name, r.data, 0});
                if (name == worn) {
                    skin = int(out.paints.size());
                    out.paints.push_back({name, r.data, skin});
                }
            }
            if (skin < 0) throw std::runtime_error("a plane has no paint");
            for (Paint& w : wrecks) w.skin = skin, out.paints.push_back(std::move(w));
        }
    const Picture whole = Decode(Need(LoadPlane(Archive(disc).Read("ca/res/PF_Devastator.bin")), "devastator_pf.tga").data);
    out.cards = Picture(kCards[2] - kCards[0] + 2 * kAround, kCards[3] - kCards[1] + 2 * kAround);
    if (whole.w < kCards[2] + kAround || whole.h < kCards[3] + kAround) throw std::runtime_error("the Devastator's paint is another one");
    for (int y = 0; y < out.cards.h; y++) std::copy_n(whole.At(kCards[0] - kAround, kCards[1] - kAround + y), out.cards.w * 4, out.cards.At(0, y));
    return out;
}

Picture Enlarge(const Picture& small) {
    Picture out(small.w * kPaintScale, small.h * kPaintScale);
    for (int c = 0; c < 4; c++) {
        Plane p = Larger(Channel(small, c), Lanczos, 3);
        if (c < 3) {
            const Plane soft = Blurred(p, 3);
            for (size_t i = 0; i < p.v.size(); i++)
                if (float d = p.v[i] - soft.v[i]; std::fabs(d) > 2) p.v[i] += d * .6f;
        }
        Put(out, c, p);
    }
    return out;
}

Picture FinishPaint(const Paint& paint, const Picture& enlarged, const Picture& cards, const Picture& enlarged_cards) {
    const Picture small = Decode(paint.texture);
    if (enlarged.w != small.w * kPaintScale || enlarged.h != small.h * kPaintScale) throw std::runtime_error("an enlarged paint has the wrong size");
    Picture out(enlarged.w, enlarged.h);
    std::fill(out.px.begin(), out.px.end(), uint8_t(255));
    for (int c = 0; c < 3; c++) Put(out, c, Hold(Channel(enlarged, c), Channel(small, c)));
    Picture emblem;
    for (const Hand& hand : kHands) {
        if (paint.name != hand.paint) continue;
        if (!emblem.w) emblem = Emblem(cards, enlarged_cards);
        Draw(out, hand, emblem);
    }
    return out;
}

Picture WreckPaint(const Paint& wreck, Picture finished) {
    Put(finished, 3, Larger(Channel(Decode(wreck.texture), 3)));
    return finished;
}

}  // namespace campaign
