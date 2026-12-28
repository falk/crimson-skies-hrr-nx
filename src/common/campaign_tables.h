#pragma once
// Reads, changes and writes the game's compiled settings tables (ca/res/*.db) and missions (*.sdb), for the campaign
// planes (campaign_build.h).
//
// A file is 15 u32 of header, a blob of strings and raw values (offsets count from 0x3C), the file's own names (u32
// offsets into the blob), roots, groups, properties. A name is 0xFFFE minus its place in ConfigNames.bin, or, below
// 0x8000, a place in the file's own names. The game finds groups and properties by a binary search on the name's text,
// so within a root and within a group they are in alphabetical order.
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace campaign {

using Bytes = std::vector<uint8_t>;

// little-endian values in a file; throws past its end
template <class T>
T Get(const Bytes& b, size_t at) {
    if (at > b.size() || b.size() - at < sizeof(T)) throw std::runtime_error("a file is shorter than it says");
    T v;
    std::memcpy(&v, b.data() + at, sizeof v);
    return v;
}
template <class T>
void Put(Bytes& b, T v) {
    auto p = reinterpret_cast<const uint8_t*>(&v);
    b.insert(b.end(), p, p + sizeof v);
}

std::string Lower(std::string_view s);

class Names {  // ConfigNames.bin
public:
    explicit Names(const Bytes& file);
    const std::string& At(size_t i) const { return list_.at(i); }
    int Find(std::string_view name) const;  // -1 when missing

private:
    std::vector<std::string> list_;
    std::unordered_map<std::string, int> places_;
};

enum class Type : uint16_t { Int, Float, Pair, Raw, String };

struct Prop {
    uint16_t name = 0;
    Type type = Type::Int;
    uint32_t value = 0;  // the number itself, or a place in the blob
};

struct Stored {  // a value as it is in this table, from another property of it
    Type type;
    uint32_t value;
};
using Raw = std::array<uint8_t, 12>;
using Value = std::variant<int, float, std::string, Raw, Stored>;
using Values = std::vector<std::pair<std::string, Value>>;

struct Group {
    uint16_t name = 0;
    int start = -1;  // where its properties are in the file; -1: changed, they are written at the end
    std::vector<Prop> props;
};
using GroupRef = std::shared_ptr<Group>;

struct Root {
    uint16_t name, unknown, first, count;
};

class Table {
public:
    Table(const Bytes& file, const Names& names);

    std::vector<GroupRef> groups;
    std::vector<Root> roots;

    std::string Name(uint16_t id) const;
    std::string NameOf(const Group& g) const { return Name(g.name); }
    GroupRef Find(std::string_view group) const;  // null when missing
    GroupRef Need(std::string_view group) const;  // throws

    const Prop* Has(const Group& g, std::string_view key) const;
    std::string Text(const Group& g, std::string_view key) const;  // "" when missing or no string
    Stored Copy(std::string_view group, std::string_view key);     // throws when missing
    Value Plus(std::string_view group, std::string_view key, int more) const;  // a number of the group, raised

    void Change(Group& g, const Values& values);
    void Set(std::string_view group, const Values& values);  // makes the group when it is new (tables with one root)
    // gives target all properties of a group of another table, then the changes
    void CopyFrom(const Table& source, const Group& group, std::string_view target, const Values& changes);
    GroupRef NewGroup(Root& root, std::string_view name);
    Root& RootNamed(std::string_view name);
    void Insert(size_t at, GroupRef group);  // beside another of the same root

    Bytes& Blob() { return blob_; }
    Bytes Save() const;
    void Check() const;  // throws when a name cannot be found the way the game looks for it

private:
    uint16_t Id(std::string_view name);  // a name the game does not have becomes one of this file's own
    uint32_t AddString(std::string_view text);
    std::string StringAt(uint32_t at) const;
    Prop Encode(std::string_view key, const Value& value);

    const Names& names_;
    std::array<uint32_t, 15> head_{};
    Bytes blob_;
    std::vector<std::pair<uint32_t, std::string>> own_;
    std::vector<Prop> props_;  // as in the file
};

}  // namespace campaign
