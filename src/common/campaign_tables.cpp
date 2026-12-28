#include "campaign_tables.h"

#include <algorithm>
#include <cmath>

namespace campaign {

namespace {

constexpr size_t kBlob = 0x3C;
constexpr int kOwnNames = 0x8000, kFirstName = 0xFFFE;

std::string CString(const Bytes& b, size_t at) {
    if (at >= b.size()) throw std::runtime_error("a table's text is outside the file");
    auto end = std::find(b.begin() + std::ptrdiff_t(at), b.end(), uint8_t(0));
    return std::string(b.begin() + std::ptrdiff_t(at), end);
}

float AsFloat(uint32_t v) {
    float f;
    std::memcpy(&f, &v, sizeof f);
    return f;
}

uint32_t AsWord(float f) {
    uint32_t v;
    std::memcpy(&v, &f, sizeof v);
    return v;
}

}  // namespace

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return out;
}

Names::Names(const Bytes& file) {
    uint32_t count = Get<uint32_t>(file, 4), text = Get<uint32_t>(file, 8);
    if (!count || text > file.size() || count > file.size() / 4) throw std::runtime_error("ConfigNames.bin is damaged");
    for (uint32_t i = 0; i + 1 < count; i++) {
        list_.push_back(CString(file, file.size() - text + Get<uint32_t>(file, 0x18 + 4 * size_t(i))));
        places_[Lower(list_.back())] = int(i);
    }
}

int Names::Find(std::string_view name) const {
    auto it = places_.find(Lower(name));
    return it == places_.end() ? -1 : it->second;
}

Table::Table(const Bytes& file, const Names& names) : names_(names) {
    for (size_t i = 0; i < head_.size(); i++) head_[i] = Get<uint32_t>(file, 4 * i);
    if (head_[3] > file.size() - kBlob) throw std::runtime_error("a table is damaged");
    blob_.assign(file.begin() + kBlob, file.begin() + std::ptrdiff_t(kBlob + head_[3]));
    for (uint32_t i = 0; i < head_[7]; i++) {
        uint32_t at = Get<uint32_t>(file, kBlob + head_[3] + 4 * size_t(i));
        own_.emplace_back(at, StringAt(at));
    }
    for (uint32_t i = 0; i < head_[8]; i++) roots.push_back(Get<Root>(file, kBlob + head_[4] + 8 * size_t(i)));
    struct Item {
        uint16_t name, more;
        uint32_t value;
    };
    for (uint32_t i = 0; i < head_[10]; i++) {
        Item p = Get<Item>(file, kBlob + head_[6] + 8 * size_t(i));
        props_.push_back({p.name, Type(p.more), p.value});
    }
    for (uint32_t i = 0; i < head_[9]; i++) {
        Item g = Get<Item>(file, kBlob + head_[5] + 8 * size_t(i));
        if (g.more > props_.size() || g.value > props_.size() - g.more) throw std::runtime_error("a table is damaged");
        auto from = props_.begin() + g.more;
        groups.push_back(std::make_shared<Group>(Group{g.name, g.more, {from, from + g.value}}));
    }
}

std::string Table::StringAt(uint32_t at) const { return CString(blob_, at); }

std::string Table::Name(uint16_t id) const {
    return id >= kOwnNames ? names_.At(size_t(kFirstName - id)) : own_.at(id).second;
}

GroupRef Table::Find(std::string_view group) const {
    std::string want = Lower(group);
    for (auto& g : groups)
        if (Lower(NameOf(*g)) == want) return g;
    return nullptr;
}

GroupRef Table::Need(std::string_view group) const {
    GroupRef g = Find(group);
    if (!g) throw std::runtime_error("a table has no " + std::string(group));
    return g;
}

const Prop* Table::Has(const Group& g, std::string_view key) const {
    std::string want = Lower(key);
    for (const Prop& p : g.props)
        if (Lower(Name(p.name)) == want) return &p;
    return nullptr;
}

std::string Table::Text(const Group& g, std::string_view key) const {
    const Prop* p = Has(g, key);
    return p && p->type == Type::String ? StringAt(p->value) : std::string();
}

Stored Table::Copy(std::string_view group, std::string_view key) {
    const Prop* p = Has(*Need(group), key);
    if (!p) throw std::runtime_error(std::string(group) + " has no " + std::string(key));
    return {p->type, p->value};
}

Value Table::Plus(std::string_view group, std::string_view key, int more) const {
    const Prop* p = Has(*Need(group), key);
    if (p && p->type == Type::Int) return int(p->value) + more;
    if (p && p->type == Type::Float) return float(std::round(double(AsFloat(p->value)) * 1e5) / 1e5 + more);
    throw std::runtime_error(std::string(group) + " has no number " + std::string(key));
}

uint16_t Table::Id(std::string_view name) {
    if (int i = names_.Find(name); i >= 0) return uint16_t(kFirstName - i);
    std::string want = Lower(name);
    for (size_t i = 0; i < own_.size(); i++)
        if (Lower(own_[i].second) == want) return uint16_t(i);
    own_.emplace_back(AddString(name), name);
    return uint16_t(own_.size() - 1);
}

uint32_t Table::AddString(std::string_view text) {
    uint32_t at = uint32_t(blob_.size());
    blob_.insert(blob_.end(), text.begin(), text.end());
    blob_.push_back(0);
    return at;
}

Prop Table::Encode(std::string_view key, const Value& value) {
    uint16_t k = Id(key);
    if (auto v = std::get_if<int>(&value)) return {k, Type::Int, uint32_t(*v)};
    if (auto v = std::get_if<float>(&value)) return {k, Type::Float, AsWord(*v)};
    if (auto v = std::get_if<std::string>(&value)) return {k, Type::String, AddString(*v)};
    if (auto v = std::get_if<Stored>(&value)) return {k, v->type, v->value};
    const Raw& raw = std::get<Raw>(value);
    uint32_t at = uint32_t(blob_.size());
    blob_.insert(blob_.end(), raw.begin(), raw.end());
    return {k, Type::Raw, at};
}

void Table::Change(Group& g, const Values& values) {
    for (auto& [key, value] : values) {
        Prop p = Encode(key, value);
        auto old = std::find_if(g.props.begin(), g.props.end(), [&](const Prop& q) { return q.name == p.name; });
        if (old == g.props.end()) g.props.push_back(p);
        else *old = p;
    }
    std::stable_sort(g.props.begin(), g.props.end(),
                     [&](const Prop& a, const Prop& b) { return Lower(Name(a.name)) < Lower(Name(b.name)); });
    g.start = -1;
}

void Table::Set(std::string_view group, const Values& values) {
    GroupRef g = Find(group);
    if (!g) {
        if (roots.size() != 1) throw std::runtime_error("no such group: " + std::string(group));
        g = NewGroup(roots[0], group);
    }
    Change(*g, values);
}

void Table::CopyFrom(const Table& source, const Group& group, std::string_view target, const Values& changes) {
    Values plain;
    for (const Prop& p : group.props) {
        Value v = Stored{p.type, p.value};
        if (p.type == Type::String) v = source.StringAt(p.value);
        else if (p.type == Type::Raw) v = Get<Raw>(source.blob_, p.value);
        else if (p.type != Type::Int && p.type != Type::Float) throw std::runtime_error("a table has a value of an unknown kind");
        plain.emplace_back(source.Name(p.name), v);
    }
    Set(target, plain);
    Set(target, changes);
}

Root& Table::RootNamed(std::string_view name) {
    for (Root& r : roots)
        if (Lower(Name(r.name)) == Lower(name)) return r;
    throw std::runtime_error("a table has no " + std::string(name));
}

GroupRef Table::NewGroup(Root& root, std::string_view name) {
    if (Find(name)) throw std::runtime_error("a table already has " + std::string(name));
    auto g = std::make_shared<Group>();
    g->name = Id(name);
    std::string own = Lower(name);
    size_t at = root.first, end = size_t(root.first) + root.count;
    while (at < end && Lower(NameOf(*groups[at])) < own) at++;
    for (Root& r : roots)
        if (&r != &root && r.first >= end) r.first++;
    root.count++;
    groups.insert(groups.begin() + std::ptrdiff_t(at), g);
    return g;
}

void Table::Insert(size_t at, GroupRef group) {
    auto root = std::find_if(roots.begin(), roots.end(), [&](const Root& r) { return r.first < at && at <= size_t(r.first) + r.count; });
    if (root == roots.end()) throw std::runtime_error("a table has no place for a new group");
    size_t end = size_t(root->first) + root->count;
    for (Root& r : roots)
        if (r.first >= end) r.first++;
    root->count++;
    groups.insert(groups.begin() + std::ptrdiff_t(at), std::move(group));
}

Bytes Table::Save() const {
    // groups that were not touched keep their place in the list of properties, changed ones go to its end
    std::vector<Prop> props = props_;
    Bytes own, root_part, group_part, prop_part;
    for (auto& name : own_) Put(own, name.first);
    for (const Root& r : roots) Put(root_part, r);
    for (auto& g : groups) {
        size_t start = g->start >= 0 ? size_t(g->start) : props.size();
        if (g->start < 0) props.insert(props.end(), g->props.begin(), g->props.end());
        Put(group_part, g->name);
        Put(group_part, uint16_t(start));
        Put(group_part, uint32_t(g->props.size()));
    }
    if (props.size() > 0xFFFF) throw std::runtime_error("a table grew too large");
    for (const Prop& p : props) Put(prop_part, p.name), Put(prop_part, uint16_t(p.type)), Put(prop_part, p.value);

    auto h = head_;
    h[3] = uint32_t(blob_.size());
    h[7] = uint32_t(own_.size());
    h[4] = h[3] + uint32_t(own.size());
    h[5] = h[4] + uint32_t(root_part.size());
    h[6] = h[5] + uint32_t(group_part.size());
    h[9] = uint32_t(groups.size());
    h[10] = uint32_t(props.size());
    h[2] = h[6] + uint32_t(prop_part.size());
    Bytes out;
    for (uint32_t v : h) Put(out, v);
    for (const Bytes* part : std::initializer_list<const Bytes*>{&blob_, &own, &root_part, &group_part, &prop_part}) out.insert(out.end(), part->begin(), part->end());
    return out;
}

void Table::Check() const {
    size_t covered = 0;
    for (const Root& r : roots) {
        if (size_t(r.first) + r.count > groups.size()) throw std::runtime_error("a table's parts do not fit");
        covered += r.count;
        for (size_t i = r.first; i + 1 < size_t(r.first) + r.count; i++)
            if (Lower(NameOf(*groups[i])) > Lower(NameOf(*groups[i + 1]))) throw std::runtime_error("a table is out of order");
    }
    if (covered != groups.size()) throw std::runtime_error("a table's parts do not fit");
    for (auto& g : groups)
        for (size_t i = 0; i + 1 < g->props.size(); i++)
            if (Lower(Name(g->props[i].name)) > Lower(Name(g->props[i + 1].name))) throw std::runtime_error("a table is out of order");
}

}  // namespace campaign
