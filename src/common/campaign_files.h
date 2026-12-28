#pragma once
// The files the campaign planes are made from and into (campaign_build.h): the game's archives, plane and hangar files,
// the textures and models in them.
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "campaign_tables.h"

namespace campaign {

// ---- archives: every one of the game's is stored, nothing in them is compressed

// all files of a zip in memory, stored or deflated; names in lower case. Throws when it is damaged
std::map<std::string, Bytes> Unzip(const Bytes& zip);

class Archive {  // an archive of the game, on the disc
public:
    explicit Archive(Bytes file);
    Bytes Read(std::string_view name) const;  // any case; throws when missing
    bool Has(std::string_view name) const;
    // the same archive with some files replaced, each in its old place, and new ones at the end
    Bytes With(std::map<std::string, Bytes> changed, const std::vector<std::pair<std::string, Bytes>>& added) const;

private:
    struct Entry {
        std::string name;
        uint32_t stamp, attributes, from, size, crc;
    };
    Bytes file_;
    std::vector<Entry> entries_;
};

// ---- plane files (.bin in airplanes.zip) and level files (.bin on the disc): records with a name

struct Record {
    enum Kind : uint32_t { Model = 1, Texture = 2 };
    uint32_t kind;
    std::string name;
    Bytes data;
};
using Records = std::vector<Record>;
Records LoadPlane(const Bytes& file);
Bytes SavePlane(const Records& records);
struct Place {
    size_t at, size;  // in the file
};
std::map<std::string, Place> LevelTextures(const Bytes& file);  // lower case name -> its record's data
const Record& Need(const Records& records, std::string_view name);  // any case; throws when missing

// ---- pictures: 8 bits each of red, green, blue, alpha

struct Picture {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    Picture() = default;
    Picture(int width, int height) : w(width), h(height), px(size_t(width) * size_t(height) * 4) {}
    uint8_t* At(int x, int y) { return px.data() + (size_t(y) * size_t(w) + size_t(x)) * 4; }
    const uint8_t* At(int x, int y) const { return px.data() + (size_t(y) * size_t(w) + size_t(x)) * 4; }
};

double Cubic(double x);  // the weight of a pixel at this distance, for enlarging with a cubic curve

// ---- textures: u16 width, u16 height, u8 levels, 2 bytes, u8 format (1 DXT1, 5 DXT5), 3 bytes, then u32 size and data
// for each level

std::vector<Bytes> Levels(const Bytes& texture);
Picture Decode(const Bytes& texture);  // its largest level
Bytes Encode(const Picture& picture, const Bytes& like);  // the size, format and levels of like
Bytes WithoutAlpha(const Bytes& texture);  // a DXT5 one as DXT1 with exactly the same colours

// ---- models: a tree of parts, with meshes in them

struct Node {
    size_t start, matrix_at, meshes_at;
    std::string name;
    float matrix[9], pos[3];
};
std::vector<Node> Nodes(const Bytes& model);

struct Vec {
    double x = 0, y = 0, z = 0;
};
struct Mesh {  // a plain list of triangles
    size_t at, vertices, mark;  // the first texture's name, the vertices, the byte after them
    bool directions = false;    // that byte is set: 48 bytes more for each vertex follow
    std::vector<std::string> textures;
    std::vector<Vec> pos, normal;
    std::vector<std::array<double, 2>> uv;
    std::vector<std::array<uint16_t, 3>> triangles;
};
std::vector<Mesh> Meshes(const Bytes& model);

// names of the downloads ("content_pf_...", "fx_content_pf_...") with the length in front of each, replaced
Bytes RenameIn(const Bytes& model, const std::function<std::string(const std::string&)>& rename);
struct Span {
    size_t at, size;  // with the zero at the end
};
std::vector<Span> DownloadNames(const Bytes& data);

}  // namespace campaign
