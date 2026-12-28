#include "campaign_files.h"

#include <algorithm>
#include <cmath>

#include "miniz.h"

namespace campaign {

namespace {

[[noreturn]] void Damaged(const char* what) { throw std::runtime_error(std::string(what) + " is damaged"); }

Bytes Part(const Bytes& b, size_t at, size_t size) {
    if (at > b.size() || size > b.size() - at) throw std::runtime_error("a file is shorter than it says");
    return Bytes(b.begin() + std::ptrdiff_t(at), b.begin() + std::ptrdiff_t(at + size));
}

void Add(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }
void Add(Bytes& out, std::string_view more) { out.insert(out.end(), more.begin(), more.end()); }

bool Letter(uint8_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool Word(uint8_t c) { return Letter(c) || (c >= '0' && c <= '9') || c == '_'; }

bool StartsAt(const Bytes& b, size_t at, std::string_view low) {
    if (at + low.size() > b.size()) return false;
    for (size_t i = 0; i < low.size(); i++) {
        uint8_t c = b[at + i];
        if (c >= 'A' && c <= 'Z') c = uint8_t(c + 32);
        if (c != uint8_t(low[i])) return false;
    }
    return true;
}

}  // namespace

// ---- archives

std::map<std::string, Bytes> Unzip(const Bytes& zip) {
    struct Reader {
        mz_zip_archive z{};
        bool open = false;
        ~Reader() {
            if (open) mz_zip_reader_end(&z);
        }
    } r;
    r.open = mz_zip_reader_init_mem(&r.z, zip.data(), zip.size(), 0);
    if (!r.open) Damaged("a pack's archive");
    std::map<std::string, Bytes> out;
    uint64_t left = 256u << 20;  // a plane's pack is 3 MB
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&r.z); i++) {
        mz_zip_archive_file_stat s;
        if (!mz_zip_reader_file_stat(&r.z, i, &s) || s.m_uncomp_size > (64u << 20) || s.m_uncomp_size > left) Damaged("a pack's archive");
        left -= s.m_uncomp_size;
        if (s.m_is_directory) continue;
        Bytes b(size_t(s.m_uncomp_size));
        if (!mz_zip_reader_extract_to_mem(&r.z, i, b.data(), b.size(), 0)) Damaged("a pack's archive");
        std::string name = Lower(s.m_filename);
        out[name.substr(name.find_last_of("/\\") + 1)] = std::move(b);
    }
    return out;
}

constexpr uint32_t kLocal = 0x04034B50, kCentral = 0x02014B50, kEnd = 0x06054B50;

Archive::Archive(Bytes file) : file_(std::move(file)) {
    if (file_.size() < 22 || Get<uint32_t>(file_, file_.size() - 22) != kEnd) Damaged("an archive of the game");
    size_t n = Get<uint16_t>(file_, file_.size() - 12), at = Get<uint32_t>(file_, file_.size() - 6);
    for (size_t i = 0; i < n; i++) {
        if (Get<uint32_t>(file_, at) != kCentral || Get<uint16_t>(file_, at + 10) != 0) Damaged("an archive of the game");
        size_t name = Get<uint16_t>(file_, at + 28), more = size_t(Get<uint16_t>(file_, at + 30)) + Get<uint16_t>(file_, at + 32);
        uint32_t local = Get<uint32_t>(file_, at + 42);
        Bytes text = Part(file_, at + 46, name);
        Entry e{std::string(text.begin(), text.end()), Get<uint32_t>(file_, at + 12), Get<uint32_t>(file_, at + 38), 0,
                Get<uint32_t>(file_, at + 24), Get<uint32_t>(file_, at + 16)};
        e.from = local + 30 + Get<uint16_t>(file_, local + 26) + Get<uint16_t>(file_, local + 28);
        if (e.from > file_.size() || e.size > file_.size() - e.from) Damaged("an archive of the game");
        entries_.push_back(std::move(e));
        at += 46 + name + more;
    }
}

bool Archive::Has(std::string_view name) const {
    std::string want = Lower(name);
    return std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return Lower(e.name) == want; });
}

Bytes Archive::Read(std::string_view name) const {
    std::string want = Lower(name);
    for (const Entry& e : entries_)
        if (Lower(e.name) == want) return Part(file_, e.from, e.size);
    throw std::runtime_error("the game's archive has no " + std::string(name));
}

Bytes Archive::With(std::map<std::string, Bytes> changed, const std::vector<std::pair<std::string, Bytes>>& added) const {
    Bytes out, central;
    size_t count = 0;
    auto add = [&](const Entry& e, const uint8_t* data, size_t size, uint32_t crc) {
        uint32_t local = uint32_t(out.size());
        auto common = [&](Bytes& to) {
            Put(to, uint16_t(0));  // flags
            Put(to, uint16_t(0));  // stored
            Put(to, e.stamp);
            Put(to, crc);
            Put(to, uint32_t(size));
            Put(to, uint32_t(size));
            Put(to, uint16_t(e.name.size()));
            Put(to, uint16_t(0));
        };
        Put(out, kLocal);
        Put(out, uint16_t(20));
        common(out);
        Add(out, e.name);
        out.insert(out.end(), data, data + size);
        Put(central, kCentral);
        Put(central, uint16_t(20));
        Put(central, uint16_t(20));
        common(central);
        for (int i = 0; i < 3; i++) Put(central, uint16_t(0));  // comment, disk, internal attributes
        Put(central, e.attributes);
        Put(central, local);
        Add(central, e.name);
        count++;
    };
    auto crc = [](const Bytes& b) { return uint32_t(mz_crc32(MZ_CRC32_INIT, b.data(), b.size())); };
    out.reserve(file_.size() + (16u << 20));
    for (const Entry& e : entries_) {
        auto it = changed.find(Lower(e.name));
        if (it == changed.end()) {
            add(e, file_.data() + e.from, e.size, e.crc);
        } else {
            add(e, it->second.data(), it->second.size(), crc(it->second));
            changed.erase(it);
        }
    }
    if (!changed.empty()) throw std::runtime_error("the game's archive has no " + changed.begin()->first);
    const uint32_t stamp = uint32_t((2003 - 1980) << 9 | 9 << 5 | 20) << 16;  // the game's own files are from that week
    for (auto& [name, data] : added) add({name, stamp, 0600u << 16, 0, 0, 0}, data.data(), data.size(), crc(data));
    uint32_t at = uint32_t(out.size());
    Add(out, central);
    Put(out, kEnd);
    Put(out, uint32_t(0));
    Put(out, uint16_t(count));
    Put(out, uint16_t(count));
    Put(out, uint32_t(central.size()));
    Put(out, at);
    Put(out, uint16_t(0));
    return out;
}

// ---- records

Records LoadPlane(const Bytes& file) {
    Records out;
    size_t at = 8;
    for (uint32_t n = Get<uint32_t>(file, 4); n; n--) {
        uint32_t kind = Get<uint32_t>(file, at), name = Get<uint32_t>(file, at + 4);
        Bytes text = Part(file, at + 8, name);
        if (text.empty() || text.back()) Damaged("a plane file");
        uint32_t size = Get<uint32_t>(file, at + 8 + name);
        at += 12 + size_t(name);
        out.push_back({kind, std::string(text.begin(), text.end() - 1), Part(file, at, size)});
        at += size;
    }
    if (at != file.size()) Damaged("a plane file");
    return out;
}

Bytes SavePlane(const Records& records) {
    Bytes out;
    Put(out, uint32_t(0x6A));
    Put(out, uint32_t(records.size()));
    for (const Record& r : records) {
        Put(out, r.kind);
        Put(out, uint32_t(r.name.size() + 1));
        Add(out, r.name);
        out.push_back(0);
        Put(out, uint32_t(r.data.size()));
        Add(out, r.data);
    }
    return out;
}

std::map<std::string, Place> LevelTextures(const Bytes& file) {
    std::map<std::string, Place> out;
    size_t at = 16;
    for (uint32_t n = Get<uint32_t>(file, 8); n; n--) {
        uint32_t kind = Get<uint32_t>(file, at), name = Get<uint32_t>(file, at + 4);
        Bytes text = Part(file, at + 8, name);
        if (text.empty() || text.back()) Damaged("a level file");
        uint32_t size = Get<uint32_t>(file, at + 8 + name);
        at += 12 + size_t(name);
        if (at > file.size() || size > file.size() - at) Damaged("a level file");
        if (kind == Record::Texture) out[Lower(std::string_view(reinterpret_cast<const char*>(text.data()), text.size() - 1))] = {at, size};
        at += size;
    }
    return out;
}

const Record& Need(const Records& records, std::string_view name) {
    std::string want = Lower(name);
    for (const Record& r : records)
        if (Lower(r.name) == want) return r;
    throw std::runtime_error("a plane file has no " + std::string(name));
}

// ---- textures

double Cubic(double x) {
    x = std::fabs(x);
    if (x < 1) return (1.5 * x - 2.5) * x * x + 1;
    return x < 2 ? ((-.5 * x + 2.5) * x - 4) * x + 2 : 0;
}

namespace {

constexpr size_t kHead = 11;

int BlockSize(const Bytes& texture) {
    uint8_t format = Get<uint8_t>(texture, 7);
    if (format != 1 && format != 5) throw std::runtime_error("a texture has an unknown format");
    return format == 1 ? 8 : 16;
}

using Colour = std::array<int, 3>;

Colour Unpack(uint16_t c) {
    int r = c >> 11, g = c >> 5 & 63, b = c & 31;
    return {r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2};
}

uint16_t Pack(const std::array<double, 3>& c) {
    auto to = [](double v, int most) { return int(std::clamp(v * most / 255 + .5, 0., double(most))); };
    return uint16_t(to(c[0], 31) << 11 | to(c[1], 63) << 5 | to(c[2], 31));
}

// the colours a block can show: four, or three and nothing
int Palette(uint16_t a, uint16_t b, bool four, Colour out[4]) {
    out[0] = Unpack(a);
    out[1] = Unpack(b);
    for (int k = 0; k < 3; k++) {
        int p = out[0][size_t(k)], q = out[1][size_t(k)];
        out[2][size_t(k)] = four ? (2 * p + q) / 3 : (p + q) / 2;
        out[3][size_t(k)] = four ? (p + 2 * q) / 3 : 0;
    }
    return four ? 4 : 3;
}

using Tone = std::array<double, 3>;
struct Line {
    Tone from, to;
};

// the line along which a block's colours differ most, from the first colour on it to the last. Clear pixels don't count
Line MainLine(const uint8_t px[16][4], const bool clear[16]) {
    int n = 0;
    Tone mean{};
    for (int i = 0; i < 16; i++) {
        if (clear[i]) continue;
        n++;
        for (size_t k = 0; k < 3; k++) mean[k] += px[i][k];
    }
    for (double& v : mean) v /= n;

    double spread[3][3] = {};  // how the three colours vary together
    for (int i = 0; i < 16; i++) {
        if (clear[i]) continue;
        for (size_t a = 0; a < 3; a++)
            for (size_t b = 0; b < 3; b++) spread[a][b] += (px[i][a] - mean[a]) * (px[i][b] - mean[b]);
    }
    Tone axis{.577, .577, .577};
    for (int turn = 0; turn < 8; turn++) {  // each multiplication turns the axis closer to the main direction
        Tone next{};
        for (size_t a = 0; a < 3; a++)
            for (size_t b = 0; b < 3; b++) next[a] += spread[a][b] * axis[b];
        double size = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
        if (size < 1e-9) {
            // grey can lie across the main direction, as between pure red and pure green: then from the colour that varies most
            size_t k = 0;
            for (size_t c = 1; c < 3; c++)
                if (spread[c][c] > spread[k][k]) k = c;
            if (turn || spread[k][k] < 1e-9) break;
            axis = {};
            axis[k] = 1;
            continue;
        }
        for (double& v : next) v /= size;
        axis = next;
    }

    double low = 1e9, high = -1e9;
    for (int i = 0; i < 16; i++) {
        if (clear[i]) continue;
        double t = 0;
        for (size_t k = 0; k < 3; k++) t += (px[i][k] - mean[k]) * axis[k];
        low = std::min(low, t);
        high = std::max(high, t);
    }
    Line line;
    for (size_t k = 0; k < 3; k++) {
        line.from[k] = mean[k] + axis[k] * high;
        line.to[k] = mean[k] + axis[k] * low;
    }
    return line;
}

struct Fit {
    uint32_t picks = 0;             // two bits for each pixel
    long miss = 0;                  // the squared error of all pixels
    double aa = 0, ab = 0, bb = 0;  // sums for the least squares fit in Refit
    Tone ax{}, bx{};
};

// the nearest of the block's colours for each pixel
Fit PickColours(const uint8_t px[16][4], const bool clear[16], const Colour shown[4], int count, bool four) {
    static const double share[2][4] = {{1, 0, .5, 0}, {1, 0, 2 / 3., 1 / 3.}};  // of the first end in each colour
    Fit fit;
    for (int i = 0; i < 16; i++) {
        int pick = 3;
        if (!clear[i]) {
            long least = 1L << 30;
            for (int c = 0; c < count; c++) {
                long d = 0;
                for (size_t k = 0; k < 3; k++) d += long(px[i][k] - shown[c][k]) * (px[i][k] - shown[c][k]);
                if (d >= least) continue;
                least = d;
                pick = c;
            }
            fit.miss += least;
            const double p = share[four][pick], q = 1 - p;
            fit.aa += p * p;
            fit.ab += p * q;
            fit.bb += q * q;
            for (size_t k = 0; k < 3; k++) {
                fit.ax[k] += p * px[i][k];
                fit.bx[k] += q * px[i][k];
            }
        }
        fit.picks |= uint32_t(pick) << 2 * i;
    }
    return fit;
}

// moves the ends to where the picked colours come out closest; false when the picks don't say where
bool Refit(const Fit& fit, Line& line) {
    const double det = fit.aa * fit.bb - fit.ab * fit.ab;
    if (std::fabs(det) < 1e-9) return false;
    for (size_t k = 0; k < 3; k++) {
        line.from[k] = std::clamp((fit.ax[k] * fit.bb - fit.bx[k] * fit.ab) / det, 0., 255.);
        line.to[k] = std::clamp((fit.bx[k] * fit.aa - fit.ax[k] * fit.ab) / det, 0., 255.);
    }
    return true;
}

// the colour half of a block: two end colours and a pick for each pixel, the best of three rounds
void EncodeColour(const uint8_t px[16][4], bool clear_allowed, uint8_t out[8]) {
    bool clear[16];
    for (int i = 0; i < 16; i++) clear[i] = clear_allowed && px[i][3] < 128;
    const auto cleared = std::count(clear, clear + 16, true);
    uint16_t ends[2] = {0, 0};
    uint32_t picks = 0xFFFFFFFF;  // all clear
    if (cleared < 16) {
        Line line = MainLine(px, clear);
        long best = -1;
        for (int round = 0; round < 3; round++) {
            uint16_t a = Pack(line.from), b = Pack(line.to);
            // the order of the ends says which kind of block it is: a > b has four colours, a <= b three and clear
            const bool four = !cleared && a != b;
            if (four ? a < b : a > b) {
                std::swap(a, b);
                std::swap(line.from, line.to);
            }
            Colour shown[4];
            const int count = Palette(a, b, four, shown);
            const Fit fit = PickColours(px, clear, shown, count, four);
            if (best < 0 || fit.miss < best) {
                best = fit.miss;
                ends[0] = a;
                ends[1] = b;
                picks = fit.picks;
            }
            if (!Refit(fit, line)) break;
        }
    }
    std::memcpy(out, ends, 4);
    std::memcpy(out + 4, &picks, 4);
}

void AlphaSteps(int a, int b, int out[8]) {
    out[0] = a, out[1] = b;
    if (a > b)
        for (int i = 1; i < 7; i++) out[i + 1] = ((7 - i) * a + i * b) / 7;
    else {
        for (int i = 1; i < 5; i++) out[i + 1] = ((5 - i) * a + i * b) / 5;
        out[6] = 0, out[7] = 255;
    }
}

void EncodeAlpha(const uint8_t px[16][4], uint8_t out[8]) {
    int low = 255, high = 0;
    for (int i = 0; i < 16; i++) low = std::min<int>(low, px[i][3]), high = std::max<int>(high, px[i][3]);
    int steps[8];
    AlphaSteps(high, low, steps);
    uint64_t bits = 0;
    for (int i = 0; i < 16; i++) {
        int pick = 0;
        for (int c = 1; c < (high > low ? 8 : 1); c++)
            if (std::abs(steps[c] - px[i][3]) < std::abs(steps[pick] - px[i][3])) pick = c;
        bits |= uint64_t(pick) << 3 * i;
    }
    out[0] = uint8_t(high), out[1] = uint8_t(low);
    std::memcpy(out + 2, &bits, 6);
}

// each pixel the mean of those it stands for; sizes are powers of two
Picture Half(const Picture& in, int w, int h) {
    Picture out(w, h);
    int sx = in.w / w, sy = in.h / h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int64_t sum[4] = {}, alpha = 0;  // a white 256 x 256 picture into one pixel is more than 32 bits hold
            for (int v = 0; v < sy; v++)
                for (int u = 0; u < sx; u++) {
                    const uint8_t* p = in.At(x * sx + u, y * sy + v);
                    for (int k = 0; k < 3; k++) sum[k] += p[k] * p[3];
                    sum[3] += p[3], alpha += p[3];
                }
            // clear pixels have no colour to give
            for (int k = 0; k < 3; k++) out.At(x, y)[k] = uint8_t(alpha ? (sum[k] + alpha / 2) / alpha : 0);
            out.At(x, y)[3] = uint8_t((sum[3] + sx * sy / 2) / (sx * sy));
        }
    return out;
}

}  // namespace

std::vector<Bytes> Levels(const Bytes& texture) {
    int w = Get<uint16_t>(texture, 0), h = Get<uint16_t>(texture, 2), block = BlockSize(texture);
    std::vector<Bytes> out;
    size_t at = kHead;
    for (int level = 0; level < texture[4]; level++) {
        size_t want = size_t(std::max(1, ((w >> level) + 3) / 4)) * size_t(std::max(1, ((h >> level) + 3) / 4)) * size_t(block);
        if (Get<uint32_t>(texture, at) != want) Damaged("a texture");
        out.push_back(Part(texture, at + 4, want));
        at += 4 + want;
    }
    if (at != texture.size() || out.empty()) Damaged("a texture");
    return out;
}

Picture Decode(const Bytes& texture) {
    Bytes data = Levels(texture)[0];
    Picture out(Get<uint16_t>(texture, 0), Get<uint16_t>(texture, 2));
    size_t at = 0, block = size_t(BlockSize(texture));
    for (int by = 0; by < out.h; by += 4)
        for (int bx = 0; bx < out.w; bx += 4, at += block) {
            const uint8_t* b = data.data() + at;
            int alpha[8] = {};
            uint64_t alpha_picks = 0;
            if (block == 16) AlphaSteps(b[0], b[1], alpha), std::memcpy(&alpha_picks, b + 2, 6), b += 8;
            uint16_t c0, c1;
            uint32_t picks;
            std::memcpy(&c0, b, 2), std::memcpy(&c1, b + 2, 2), std::memcpy(&picks, b + 4, 4);
            Colour shown[4];
            bool four = block == 16 || c0 > c1;
            Palette(c0, c1, four, shown);
            for (int i = 0; i < 16; i++) {
                int x = bx + i % 4, y = by + i / 4;
                if (x >= out.w || y >= out.h) continue;
                uint32_t pick = picks >> 2 * i & 3;
                uint8_t* p = out.At(x, y);
                for (size_t k = 0; k < 3; k++) p[k] = uint8_t(shown[pick][k]);
                p[3] = uint8_t(block == 16 ? alpha[alpha_picks >> 3 * i & 7] : !four && pick == 3 ? 0 : 255);
            }
        }
    return out;
}

Bytes Encode(const Picture& picture, const Bytes& like) {
    if (picture.w != Get<uint16_t>(like, 0) || picture.h != Get<uint16_t>(like, 2)) throw std::runtime_error("a picture has the wrong size");
    size_t block = size_t(BlockSize(like));
    Bytes out(like.begin(), like.begin() + kHead);
    for (int level = 0; level < like[4]; level++) {
        int w = std::max(1, picture.w >> level), h = std::max(1, picture.h >> level);
        Picture im = level ? Half(picture, w, h) : picture;
        Bytes data;
        for (int by = 0; by < h; by += 4)
            for (int bx = 0; bx < w; bx += 4) {
                uint8_t px[16][4], done[16];
                for (int i = 0; i < 16; i++) std::memcpy(px[i], im.At((bx + i % 4) % w, (by + i / 4) % h), 4);
                if (block == 16) EncodeAlpha(px, done);
                EncodeColour(px, block == 8, done + block - 8);
                data.insert(data.end(), done, done + block);
            }
        Put(out, uint32_t(data.size()));
        Add(out, data);
    }
    Levels(out);
    return out;
}

Bytes WithoutAlpha(const Bytes& texture) {
    if (BlockSize(texture) != 16) throw std::runtime_error("a paint has another format than expected");
    Bytes out(texture.begin(), texture.begin() + kHead);
    out[7] = 1;
    for (const Bytes& level : Levels(texture)) {
        Put(out, uint32_t(level.size() / 2));
        for (size_t at = 8; at < level.size(); at += 16) {  // the first half of each block is the alpha
            uint16_t a = Get<uint16_t>(level, at), b = Get<uint16_t>(level, at + 2);
            uint32_t picks = Get<uint32_t>(level, at + 4);
            if (a < b) std::swap(a, b), picks ^= 0x55555555;  // in DXT1 this order would mean three colours, not four
            else if (a == b) picks = 0;
            Put(out, a);
            Put(out, b);
            Put(out, picks);
        }
    }
    Levels(out);
    return out;
}

// ---- models

std::vector<Node> Nodes(const Bytes& model) {
    std::vector<Node> out;
    for (size_t at = 0; at + 84 < model.size();) {
        size_t n = Get<uint32_t>(model, at);
        size_t end = at + 4 + n;
        bool good = n >= 2 && n <= 64 && at + 84 + n <= model.size() && Letter(model[at + 4]) && model[end - 1] == 0;
        for (size_t i = at + 5; good && i + 1 < end; i++) good = Word(model[i]) || model[i] == ' ' || model[i] == '.' || model[i] == '-';
        if (good) {
            Node node{at, end, end + 76, std::string(model.begin() + std::ptrdiff_t(at + 4), model.begin() + std::ptrdiff_t(end - 1)), {}, {}};
            std::memcpy(node.matrix, model.data() + end, sizeof node.matrix);
            std::memcpy(node.pos, model.data() + end + 36, sizeof node.pos);
            good = node.name == "Model_Root" || Get<uint32_t>(model, end + 72) == 3;
            for (float v : node.matrix) good = good && std::fabs(v) <= 1.0001;
            if (good) {
                out.push_back(std::move(node));
                at = end + 72;
                continue;
            }
        }
        at++;
    }
    return out;
}

std::vector<Mesh> Meshes(const Bytes& model) {
    // a texture's name with its length in front; its end, or 0
    auto name = [&](size_t at) -> size_t {
        if (at + 8 > model.size() || model[at] < 1 || model[at] > 0x40 || model[at + 1] || model[at + 2] || model[at + 3]) return 0;
        size_t i = at + 4;
        while (i < model.size() && (Word(model[i]) || model[i] == '~' || model[i] == ' ' || model[i] == '!' || model[i] == '-')) i++;
        if (i == at + 4 || i + 5 > model.size() || std::memcmp(model.data() + i, ".tga", 5)) return 0;
        return i + 5;
    };
    std::vector<Mesh> out;
    for (size_t start = 0; start < model.size();) {
        Mesh m;
        size_t at = start;
        while (size_t end = name(at)) {
            m.textures.emplace_back(reinterpret_cast<const char*>(model.data() + at + 4));
            at = end;
        }
        if (at == start) {
            start++;
            continue;
        }
        m.at = start;
        m.vertices = start = at;
        if (at + 2 > model.size()) break;
        size_t count = Get<uint16_t>(model, at), end = at + 2 + 32 * count;
        if (count < 3 || end + 19 > model.size()) continue;
        double scale = Get<float>(model, end);
        m.mark = end + 16;
        size_t first = end + 17;
        if (model[m.mark] == 1 && Get<uint16_t>(model, first) == count && first + 4 + 48 * count < model.size()) {
            m.directions = true;
            first += 2 + 48 * count;
        }
        size_t size = Get<uint16_t>(model, first);
        if (!(scale > 0 && scale < 1) || !size || size % 3 || first + 2 + 2 * size > model.size()) continue;
        bool good = true;
        for (size_t i = 0; i < size; i += 3) {
            std::array<uint16_t, 3> t;
            for (size_t k = 0; k < 3; k++) t[k] = Get<uint16_t>(model, first + 2 + 2 * (i + k)), good &= t[k] < count;
            if (t[0] != t[1] && t[1] != t[2] && t[0] != t[2]) m.triangles.push_back(t);
        }
        if (!good) continue;
        for (size_t i = 0; i < count; i++) {
            size_t v = at + 2 + 32 * i;
            m.pos.push_back({Get<float>(model, v), Get<float>(model, v + 4), Get<float>(model, v + 8)});
            int32_t n = Get<int32_t>(model, v + 12);
            m.normal.push_back({(n << 21 >> 21) / 1023., (n << 10 >> 21) / 1023., (n >> 22) / 511.});
            m.uv.push_back({Get<int16_t>(model, v + 16) * scale, 1 + Get<int16_t>(model, v + 18) * scale});
        }
        out.push_back(std::move(m));
    }
    return out;
}

std::vector<Span> DownloadNames(const Bytes& data) {
    std::vector<Span> out;
    for (size_t at = 0; at < data.size();) {
        size_t i = at + (StartsAt(data, at, "fx_content_pf_") ? 14 : StartsAt(data, at, "content_pf_") ? 11 : 0);
        if (i > at) {
            while (i < data.size() && (Word(data[i]) || data[i] == '!' || data[i] == '.' || data[i] == ' ' || data[i] == '-')) i++;
            if (i < data.size() && data[i] == 0) {
                out.push_back({at, i + 1 - at});
                at = i + 1;
                continue;
            }
        }
        at++;
    }
    return out;
}

Bytes RenameIn(const Bytes& model, const std::function<std::string(const std::string&)>& rename) {
    Bytes out;
    size_t from = 0;
    for (Span s : DownloadNames(model)) {
        if (s.at < 4 || Get<uint32_t>(model, s.at - 4) != s.size) Damaged("a model");
        std::string name = rename(reinterpret_cast<const char*>(model.data() + s.at));
        out.insert(out.end(), model.begin() + std::ptrdiff_t(from), model.begin() + std::ptrdiff_t(s.at - 4));
        Put(out, uint32_t(name.size() + 1));
        Add(out, name);
        out.push_back(0);
        from = s.at + s.size;
    }
    out.insert(out.end(), model.begin() + std::ptrdiff_t(from), model.end());
    return out;
}

}  // namespace campaign
