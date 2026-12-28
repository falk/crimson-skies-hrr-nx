#include "campaign_build.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <optional>

#include "campaign_files.h"
#include "campaign_pictures.h"

namespace campaign {

const char* const kPlaneNames[kPlanes] = {"Fury", "Firebrand", "Hellhound", "Vampire"};

namespace {

const std::string kRes = "ca/res/";

struct Own {  // what is not the download's
    const char* price;  // the plane whose upgrade costs the same
    Bars bars;
    float package;  // how far below the plane a picked-up package hangs
    int ammo;       // of the upgrade
    Value rate;     // its rate of fire, as the tables have it
    bool wreck;     // the download has a wreck effect
    View view;      // how the plane is turned and placed on its picture
    std::vector<Box> dull;  // cockpits, engines, exhausts and guns on the skin
};

const Own& OwnOf(int plane) {
    static const Own own[kPlanes] = {
        {"Devastator", {{"DesertFox", "Devastator", "DesertFox"}}, 0, 140, 0, true, {215, -38, 18.8, {0, -.1, -.1}},
         {{0, 0, 130, 22}, {0, 24, 58, 92}}},
        {"Brigand", {{"Doppleganger", "Piranha", "Doppleganger"}}, -1.3f, 20, ".87", false, {215, -38, 13.5, {0, .3, -.6}},
         {{0, 36, 24, 62}, {52, 130, 75, 165}, {100, 88, 128, 122}, {128, 96, 192, 128}, {143, 128, 192, 165}, {88, 174, 143, 200}}},
        {"DesertFox", {{"DesertFox", "DesertFox", "DesertFox"}}, -1.0f, 84, 12, true, {215, -38, 15.5, {0, .5, -1.1}},
         {{0, 0, 30, 22}, {210, 0, 256, 22}, {107, 109, 173, 127}, {55, 165, 138, 195}, {244, 58, 256, 125}, {236, 130, 256, 174},
          {236, 178, 256, 256}}},
        {"Piranha", {{"Piranha", "CajunSeaplane", "Bandito"}}, -1.3f, 20, "1.13", false, {215, -38, 14.5, {0, .3, 0}},
         {{167, 3, 180, 31}, {60, 62, 77, 76}, {167, 106, 215, 135}, {205, 136, 256, 188}, {142, 79, 208, 97}}}};
    return own[plane];
}

const char* Up(int i) { return i ? "_upgrade" : ""; }
bool Starts(const std::string& s, std::string_view with) { return s.rfind(with, 0) == 0; }
bool Ends(const std::string& s, std::string_view with) { return s.size() >= with.size() && s.compare(s.size() - with.size(), with.size(), with) == 0; }
std::string Format(const char* format, double a, double b = 0) {
    char s[80];
    std::snprintf(s, sizeof s, format, a, b);
    return s;
}

// ---- one plane; i: 0 the plain one, 1 the upgraded one

class Plane {
public:
    Plane(int number, const Bytes& pack, const Names& names)
        : number(number), own(OwnOf(number)), name(kPlaneNames[number]), key(Lower(name)), theirs("content_pf_" + key), names_(names),
          files_(Unzip(pack)), records_(LoadPlane(File(theirs + ".bin"))) {
        for (int i = 0; i < 2; i++) {
            entry[i] = Entry(number, i);
            // the Fury's entries have the enemy's names, its pictures are two that no screen of the game shows
            model[i] = "airplanepf_" + key + Up(i) + ".x";
            root[i] = fury() ? std::string("AirplanePF_Fury") + Up(i) : "Airplane" + entry[i];
            skin[i] = key + "_pf" + Up(i) + ".tga";
            sign[i] = "UI_pandora_planestats_" + entry[i] + ".tga";
            picture[i] = fury() ? std::string("UI_Pandora_Stats_Seaplane") + Up(i) + ".tga"
                                : "UI_Pandora_Stats_" + name + (i ? "_Upgrade" : "") + ".tga";
            wreck[i] = key + "_pf" + Up(i) + "_wreck.tga";
            if (own.wreck) effect[i] = "plane_pf_" + key + Up(i) + "_dmg4";
            paint[i] = Need(records_, theirs + (i ? "_MP_Team1.tga" : "_mp_noteam.tga")).data;  // Team1: the Fortune Hunters
        }
    }

    const int number;
    const Own& own;
    const std::string name, key, theirs;
    std::string entry[2], model[2], root[2], skin[2], sign[2], picture[2], wreck[2], effect[2];
    Bytes paint[2];  // with the strength of the reflection in the alpha

    bool fury() const { return number == 0; }
    std::string unlock() const { return "g_PF_" + name; }  // 0 locked, 1 owned, 2 upgraded; saved with the game
    std::string line() const { return unlock() + "; airplanepf_" + key; }

    // like the game's own skins it has no alpha: the better material takes the reflection from elsewhere
    Bytes Skin(int i) const { return Get<uint8_t>(paint[i], 7) == 5 ? WithoutAlpha(paint[i]) : paint[i]; }

    // the plane's file: the download's with names of our own, the standing propellers that the game's planes show when the
    // engine is off, the shine, and the pictures the hangar looks for once the plane is loaded (its own file must not grow)
    Bytes File(int i, const Bytes& donor, const Bytes& blades, std::vector<std::pair<std::string, Bytes>> pictures, const Bytes& like) const {
        Records out;
        std::map<std::string, size_t> have;
        for (const Record& r : records_) {
            std::string low = Lower(r.name), text = r.name;
            if (low.find("_mp_team") != low.npos) continue;
            Bytes data = r.data;
            if (low == theirs + ".x") data = Model(i, donor);
            else if (r.kind == Record::Model) data = RenameIn(data, [&](const std::string& s) { return Rename(s, i, true); });
            else if (Ends(low, "_mp_noteam.tga")) data = Skin(i);
            if (Starts(low, "content_pf_")) text = Rename(text, i, false);
            if (have.count(Lower(text))) continue;  // the same picture under both names
            have[Lower(text)] = out.size();
            out.push_back({r.kind, text, std::move(data)});
        }
        if (!have.count("prop_devastator.tga")) pictures.insert(pictures.begin(), {"prop_devastator.tga", blades});
        auto wears = [&](const Record& r) {
            return r.kind == Record::Model && std::search(r.data.begin(), r.data.end(), wreck[i].begin(), wreck[i].end()) != r.data.end();
        };
        // the wreck keeps the plain material, and so gets the paint with its alpha
        if (std::any_of(out.begin(), out.end(), wears)) pictures.insert(pictures.begin(), {wreck[i], paint[i]});
        size_t last = out.size();
        while (last && out[last - 1].kind != Record::Texture) last--;
        Records extra;
        for (auto& p : pictures) extra.push_back({Record::Texture, p.first, std::move(p.second)});
        out.insert(out.begin() + std::ptrdiff_t(last), extra.begin(), extra.end());

        auto worn = std::find_if(out.begin(), out.end(), [&](const Record& r) { return r.kind == Record::Texture && Lower(r.name) == skin[i]; });
        auto body = std::find_if(out.begin(), out.end(), [&](const Record& r) { return r.kind == Record::Model && Starts(Lower(r.name), "airplanepf_"); });
        if (worn == out.end() || body == out.end()) throw std::runtime_error("the pack of the " + name + " lacks its model or paint");
        body->data = Polish(body->data, skin[i]);
        Picture map = Surface(Decode(worn->data), Get<uint16_t>(like, 0), Get<uint16_t>(like, 2), own.dull);
        out.insert(worn + 1, {Record::Texture, SurfaceName(skin[i]), Encode(map, like)});
        return SavePlane(out);
    }

    Picture Drawn(int i) const {
        std::map<std::string, Picture> skins;
        for (const Record& r : records_)
            if (r.kind == Record::Texture && Lower(r.name).find(theirs) == std::string::npos &&
                (Get<uint8_t>(r.data, 7) == 1 || Get<uint8_t>(r.data, 7) == 5))
                skins[Lower(r.name)] = Decode(r.data);
        skins[theirs + "_mp_noteam.tga"] = Decode(Skin(i));
        return DrawPlane(Need(records_, theirs + ".x").data, skins, own.view);
    }

    // ---- settings; what the download leaves out is the game's default, as in the download

    void Airplane(Table& db) const {
        Table theirs_db = Theirs("airplane");
        const Group& source = Only(theirs_db);
        if (fury()) {
            Value package = db.Copy("PF_DesertFox", "PackageOffset");
            Clear(db, entry[0]);
            db.CopyFrom(theirs_db, source, entry[0],
                        {{"BaseConfig", "AI_Devastator"}, {"PackageOffset", package}, {"SecondaryWeapon", entry[0]},
                         {"CostForUpgrade", 4200}, {"TokensForUpgrade", 14}, {"model", model[0]}});
            Clear(db, entry[1]);
            db.Set(entry[1], {{"BaseConfig", entry[0]}, {"BoostSpeed", 240}, {"MaxSpeed", 320}, {"Health", 3600},
                              {"SecondaryWeapon", entry[1]}, {"SecondaryWeaponAmmo", own.ammo}, {"SecondaryWeaponMaxAmmo", own.ammo},
                              {"model", model[1]}});
            return;
        }
        std::string like = std::string("PF_") + own.price;
        Value cost = db.Copy(like, "CostForUpgrade"), tokens = db.Copy(like, "TokensForUpgrade");
        const float hangs[3] = {0, own.package, 0};
        Raw package;
        std::memcpy(package.data(), hangs, sizeof hangs);
        db.CopyFrom(theirs_db, source, entry[0],
                    {{"BaseConfig", "AI_Devastator"}, {"SecondaryWeapon", entry[0]}, {"model", model[0]}, {"PackageOffset", package},
                     {"CostForUpgrade", cost}, {"TokensForUpgrade", tokens}});
        db.Set(entry[1], {{"BaseConfig", entry[0]}, {"BoostSpeed", db.Plus(entry[0], "BoostSpeed", 30)},
                          {"MaxSpeed", db.Plus(entry[0], "MaxSpeed", 50)}, {"Health", db.Plus(entry[0], "Health", 1200)},
                          {"SecondaryWeapon", entry[1]}, {"SecondaryWeaponAmmo", own.ammo}, {"SecondaryWeaponMaxAmmo", own.ammo},
                          {"model", model[1]}});
    }

    void Guns(Table& db) const {
        Table theirs_db = Theirs("guns");
        for (int i = 0; i < 2; i++) {
            Values changes{{"Projectile", entry[i]}};
            if (i && fury())  // the game has an upgraded version of the same cannon
                for (const char* k : {"FireRate", "Sound2D"}) changes.emplace_back(k, db.Copy("PF_MachineCannon_UPGRADE", k));
            else if (i) changes.emplace_back("FireRate", own.rate);
            db.CopyFrom(theirs_db, Only(theirs_db), entry[i], changes);
        }
    }

    void Projectiles(Table& db) const {
        Table theirs_db = Theirs("projectiles");
        for (int i = 0; i < 2; i++) {
            Values changes;
            if (i && fury()) changes.emplace_back("Damage", db.Copy("MachineCannon_UPGRADE", "Damage"));
            db.CopyFrom(theirs_db, Only(theirs_db), entry[i], changes);
        }
    }

    // owned from the start of a new game; a save only replaces the values it has
    void Game(Table& db) const { db.Set("GlobalVars", {{unlock(), 1}}); }

    // the game looks up the plane's name, after its first _, with Pic, UpgradePic, Stats and UpgradeStats added
    void UpgradeScreen(Table& db) const {
        std::string shown = fury() ? "Fury_Cajun" : name;
        auto text = [&](const char* up) {
            Values v;
            for (const Prop& p : db.Need(std::string("DesertFox") + up + "Stats")->props) v.emplace_back(db.Name(p.name), Stored{p.type, p.value});
            return v;
        };
        auto add = [&](const std::string& element, const Values& values) {
            db.Change(*db.NewGroup(db.RootNamed("DisplayElements"), shown + element), values);
        };
        auto choose = [&](const std::string& element) { db.Set("UpgradePlaneChooser", {{shown + element, shown + element}}); };
        for (int i = 0; i < 2; i++) {
            std::string up = i ? "Upgrade" : "";
            Values stats = text(up.c_str());
            // the pictures of the Fury are in the hangar's file, under the names they have there
            add(up + "Pic", {{"Type", "texture"}, {"filename", fury() ? Lower(picture[i]) : picture[i]}});
            if (fury()) choose(up + "Pic");
            add(up + "Stats", stats);
            if (!fury()) choose(up + "Pic");
            choose(up + "Stats");
        }
    }

    // the wreck: the same effect with this plane's own debris
    Bytes Effect(int i) const {
        Table db = Theirs("dmg4");
        for (GroupRef& g : db.groups) {
            std::string piece = db.Text(*g, "model");
            if (Starts(Lower(piece), "content_pf_")) db.Change(*g, {{"model", Rename(piece, i, false)}});
        }
        Bytes& blob = db.Blob();
        for (Span s : DownloadNames(blob)) std::fill_n(blob.begin() + std::ptrdiff_t(s.at), s.size, uint8_t(0));  // unused now
        return db.Save();
    }

private:
    const Bytes& File(const std::string& file) const {
        auto it = files_.find(file);
        if (it == files_.end()) throw std::runtime_error("the pack of the " + name + " has no " + file);
        return it->second;
    }
    Table Theirs(const char* kind) const { return Table(File(theirs + "_" + kind + ".db"), names_); }
    static const Group& Only(const Table& db) {
        if (db.groups.size() != 1) throw std::runtime_error("a table of a pack has more than one entry");
        return *db.groups[0];
    }
    static void Clear(Table& db, const std::string& entry) { db.Need(entry)->props.clear(); }

    // content_pf_... only belongs to the download: if its pack is loaded as well, two things must not share a name
    std::string Rename(const std::string& text, int i, bool in_wreck) const {
        std::string low = Lower(text);
        if (low == theirs + ".x") return model[i];
        if (low == "fx_" + theirs + "_dmg4") return "fx_" + effect[i];
        if (low == theirs + "_mp_noteam.tga") return in_wreck ? wreck[i] : skin[i];
        std::string rest = Starts(low, theirs) ? low.substr(theirs.size()) : std::string();
        for (const char* piece : {"_debris", "_fuselage", "_fusalage"})
            if (Starts(rest, piece)) return key + "_pf" + Up(i) + rest;
        if (low == theirs || (rest.size() == 5 && Starts(rest, "_dmg"))) return root[i] + text.substr(theirs.size());
        if (Starts(low, theirs)) throw std::runtime_error("the pack of the " + name + " has an unknown part: " + text);
        return text.substr(std::strlen("content_pf_"));  // the game's own damage, propeller and pilot pictures
    }

    Bytes Model(int i, const Bytes& donor) const {
        Bytes d = Need(records_, theirs + ".x").data;
        std::vector<Node> theirs_nodes = Nodes(d), donors = Nodes(donor);
        auto still = std::find_if(donors.begin(), donors.end(), [](const Node& n) { return n.name == "prop_still_1"; });
        auto body = std::find_if(theirs_nodes.begin(), theirs_nodes.end(), [](const Node& n) { return Ends(Lower(n.name), "_dmg0"); });
        if (still == donors.end() || still + 1 == donors.end() || body == theirs_nodes.end()) throw std::runtime_error("a model is not as expected");
        std::map<std::string, const Node*> turning;
        for (const Node& n : theirs_nodes)
            if (Starts(n.name, "prop_fast_")) turning[n.name] = &n;
        Bytes parts;
        for (size_t k = 1; k <= turning.size(); k++) {
            auto at = turning.find("prop_fast_" + std::to_string(k));
            if (at == turning.end() || k > 9) throw std::runtime_error("a model is not as expected");
            size_t from = parts.size();
            parts.insert(parts.end(), donor.begin() + std::ptrdiff_t(still->start), donor.begin() + std::ptrdiff_t((still + 1)->start));
            const std::string_view name_there("prop_still_1", 13);  // with its zero
            for (auto p = parts.begin() + std::ptrdiff_t(from);
                 (p = std::search(p, parts.end(), name_there.begin(), name_there.end())) != parts.end(); ++p)
                p[11] = uint8_t('0' + k);
            std::memcpy(parts.data() + from + (still->matrix_at - still->start) + 36, at->second->pos, sizeof at->second->pos);
        }
        // children of the plane itself, before its own
        if (Get<uint32_t>(d, body->meshes_at)) throw std::runtime_error("a model is not as expected");
        uint32_t children = Get<uint32_t>(d, body->meshes_at + 4) + uint32_t(turning.size());
        std::memcpy(d.data() + body->meshes_at + 4, &children, sizeof children);
        d.insert(d.begin() + std::ptrdiff_t(body->meshes_at + 8), parts.begin(), parts.end());
        return RenameIn(d, [&](const std::string& s) { return Rename(s, i, false); });
    }

    const Names& names_;
    std::map<std::string, Bytes> files_;
    Records records_;
};

// ---- missions. Three of them ask which plane the player flies and only know the game's own planes. Both parts of Gauntlet
// end with one rule for each plane: without a rule, the player would win and nothing would happen. The new rules are copies of
// the Bandito's, without the landing and the two short films that show that plane. The sea cave has one list of planes, for
// which the gunboat moves on after the player leaves its gun.

const char* const kMissions[] = {"lc_gauntlet.sdb", "lc_gauntlet2.sdb", "sh_seacave.sdb"};
constexpr char kLike[] = "pf_bandito", kFlies[] = "PlayerUsingUnitType";

using Rule = std::vector<size_t>;  // the places of its groups: what sets it off, its conditions and its actions

std::vector<Rule> Rules(const Table& db) {
    std::vector<Rule> out;
    bool in = false;
    for (size_t at = 0; at < db.groups.size(); at++) {
        std::string name = db.NameOf(*db.groups[at]);
        if (name == "Trigger") out.push_back({at}), in = true;
        else if (in && (name == "Condition" || name == "Action")) out.back().push_back(at);
        else in = false;
    }
    return out;
}

std::vector<std::string> Flown(const Table& db, const Rule& rule) {
    std::vector<std::string> out;
    for (size_t k : rule)
        if (db.Text(*db.groups[k], "Type") == kFlies) out.push_back(Lower(db.Text(*db.groups[k], "UnitType")));
    return out;
}

void AddRule(Table& db, const char* action, const std::string& entry) {
    std::optional<Rule> found;
    for (const Rule& r : Rules(db)) {
        auto flown = Flown(db, r);
        if (flown.size() == 1 && flown[0] == kLike &&
            std::any_of(r.begin(), r.end(), [&](size_t k) { return db.Text(*db.groups[k], "Type") == action; })) {
            if (found) throw std::runtime_error("a mission has more rules than expected");
            found = r;
        }
    }
    if (!found) throw std::runtime_error("a mission has no rule for the Bandito");
    size_t at = found->back() + 1;
    for (size_t k : *found) {
        const Group& old = *db.groups[k];
        auto made = std::make_shared<Group>(old);
        std::string type = db.Text(old, "Type");
        if (type == kFlies) {
            db.Change(*made, {{"UnitType", entry}, {"Desc", "Player0 is using unit type " + entry + ",  And"}});
        } else if (type == "EngineCommand") {
            std::string command = db.Text(old, "Cmd");
            command = command.substr(0, command.rfind(' ')) + " " + entry;
            db.Change(*made, {{"Cmd", command}, {"Desc", "Execute engine command " + command + "."}});
        } else if (type == "PlayCinematic") {
            std::string film = db.Text(old, "Cinematic2");  // the story's own film, which follows the landing
            if (film.empty()) continue;
            db.Change(*made, {{"Cinematic", film}, {"Cinematic2", ""}, {"Desc", "Play cinematic " + film + "."}});
        }
        db.Insert(at++, made);
    }
}

void AddToMission(Table& db, const std::string& file, const std::vector<std::string>& entries) {
    if (file != "sh_seacave.sdb") {
        for (const std::string& entry : entries) AddRule(db, file == "lc_gauntlet.sdb" ? "LoadMission" : "EndMission", entry);
        return;
    }
    for (const Rule& r : Rules(db)) {
        if (Flown(db, r).size() != 6) continue;
        size_t last = 0;
        for (size_t k : r)
            if (db.Text(*db.groups[k], "Type") == kFlies) last = k;
        for (size_t n = 0; n < entries.size(); n++) {
            auto made = std::make_shared<Group>(*db.groups[last]);
            db.Change(*made, {{"UnitType", entries[n]}, {"Desc", "Player0 is using unit type " + entries[n] + ",  Or"}});
            db.Insert(last + 1 + n, made);
        }
        return;
    }
    throw std::runtime_error("the sea cave has no list of planes");
}

// ---- the hangar's stands: more arms on the carousel, evenly spaced, with the front one where it was. The number of stands is
// also in the game's code (campaign_hooks.cpp), and the two must match

constexpr int kFront = 4;
// the plane menu's entries after Arm9. The game takes every entry whose name starts with the right letters, in alphabetical
// order (Planes_NameLetters in campaign_hooks.cpp)
const char* const kMenu[kPlanes] = {"Arrow", "ArtistUI", "ArtistUI2", "ArtistUI3"};

void AddArms(Table& scene, int stands) {
    const std::string arm = "PA_carousel_body_PA_carousel_arm_";
    std::vector<std::pair<int, GroupRef>> arms;
    size_t last = 0;
    double front_x = 0, front_z = 0;
    for (size_t i = 0; i < scene.groups.size(); i++) {
        std::string name = scene.Text(*scene.groups[i], "Name");
        if (!Starts(Lower(name), Lower(arm))) continue;
        int number = std::atoi(name.c_str() + arm.size());
        arms.emplace_back(number, scene.groups[i]);
        if (number == 10) last = i;
        if (number == kFront) std::sscanf(scene.Text(*scene.groups[i], "Pos").c_str(), "%lf %*f %lf", &front_x, &front_z);
    }
    if (arms.size() != 10 || !last || !front_x) throw std::runtime_error("the hangar is not as expected");
    double radius = std::hypot(front_x, front_z);
    for (int number = 11; number <= stands; number++) {
        arms.emplace_back(number, std::make_shared<Group>(*scene.groups[last]));
        scene.Insert(last + size_t(number) - 10, arms.back().second);
    }
    for (auto& [number, group] : arms) {
        double angle = 360. / stands * (kFront - number) - 72, turn = angle * (std::numbers::pi / 180);
        char name[64];
        std::snprintf(name, sizeof name, "%s%02d", arm.c_str(), number);
        scene.Change(*group, {{"Name", name}, {"angles", Format("0 %.6f 0", angle)},
                              {"Pos", Format("%.6f 0 %.6f", -radius * std::cos(turn), radius * std::sin(turn))}});
    }
}

// The missions' enemy Furies are spawned from the names the player's Fury takes: before that, theirs are copied
void KeepEnemies(Table& db) {
    for (int i = 0; i < 2; i++) {
        const GroupRef was = db.Need(Entry(0, i != 0));
        db.CopyFrom(db, *was, kEnemyFury[i], {});
    }
}

}  // namespace

std::string Entry(int plane, bool upgraded) {
    if (plane == 0) return upgraded ? "AI_Fury_Navajo" : "AI_Fury_Cajun";
    return std::string("PF_") + kPlaneNames[plane] + (upgraded ? "_Upgrade" : "");
}

Outputs Build(const Inputs& in, const Progress& progress) {
    double done = 0;
    auto step = [&](double more, const char* what) {
        progress(std::min(done, 1.), what);
        done += more;
    };
    step(.05, "Reading the planes");
    Names names(in.names);
    std::vector<Plane> planes;
    planes.reserve(kPlanes);
    for (int i = 0; i < kPlanes; i++)
        if (!in.packs[i].empty()) planes.emplace_back(i, in.packs[i], names);
    if (planes.empty()) throw std::runtime_error("none of the four downloadable planes is there");

    std::map<std::string, Place> hangar = LevelTextures(in.bridge);
    auto texture = [&](const std::string& name) {
        auto it = hangar.find(Lower(name));
        if (it == hangar.end()) throw std::runtime_error("the hangar has no " + name);
        auto from = in.bridge.begin() + std::ptrdiff_t(it->second.at);
        return Bytes(from, from + std::ptrdiff_t(it->second.size));
    };
    Pictures stock;
    for (auto& [name, place] : hangar)
        if (Starts(name, "ui_pandora_stats_") || Starts(name, "ui_pandora_planestats_")) stock[name.substr(0, name.size() - 4)] = Decode(texture(name));

    Archive airplanes(in.airplanes);
    Records donor = LoadPlane(airplanes.Read(kRes + "PF_DesertFox_MP.bin"));
    auto donor_model = std::find_if(donor.begin(), donor.end(), [](const Record& r) { return r.kind == Record::Model; });
    if (donor_model == donor.end()) throw std::runtime_error("the Desert Fox has no model");
    const Bytes blades = Need(donor, "prop_devastator.tga").data;
    const Bytes like = Need(LoadPlane(airplanes.Read(kRes + "PF_DesertFox.bin")), "desertfox_pf~n.tga").data;  // a surface map

    Outputs out;
    out.bridge = in.bridge;
    std::map<std::string, Bytes> changed_planes;
    std::vector<std::pair<std::string, Bytes>> new_planes;
    for (const Plane& plane : planes) {
        std::vector<std::pair<std::string, Bytes>> pages, signs;
        for (int i = 0; i < 2; i++) {
            step(.09 / double(planes.size()) * 4, "Drawing the planes");
            Picture page = UpgradePage(stock, plane.name, plane.own.bars, i, plane.Drawn(i));
            pages.emplace_back(plane.picture[i], Encode(page, texture(plane.fury() ? plane.picture[i] : "ui_pandora_stats_desertfox.tga")));
            signs.emplace_back(plane.sign[i], Encode(Sign(stock, plane.name, plane.own.bars, i), texture("ui_pandora_planestats_pf_desertfox.tga")));
        }
        if (plane.fury()) {  // nothing moves in the hangar's file: a longer one crashed the hangar
            for (auto& [name, data] : pages) {
                Place place = hangar.at(Lower(name));
                if (data.size() != place.size) throw std::runtime_error("a picture has the wrong size");
                std::copy(data.begin(), data.end(), out.bridge.begin() + std::ptrdiff_t(place.at));
            }
            pages.clear();
        }
        for (int i = 0; i < 2; i++) {
            // both signs in both files: a plane upgraded in the hangar gets its new sign from the file that is loaded
            auto pictures = signs;
            pictures.insert(pictures.end(), pages.begin(), pages.end());
            Bytes file = plane.File(i, donor_model->data, blades, pictures, like);
            if (plane.fury()) changed_planes[Lower(kRes + plane.entry[i] + ".bin")] = std::move(file);
            else new_planes.emplace_back(kRes + plane.entry[i] + ".bin", std::move(file));
        }
    }
    const bool enemies_move = !planes.empty() && planes.front().fury();
    if (enemies_move)
        for (int i = 0; i < 2; i++) new_planes.emplace_back(kRes + kEnemyFury[i] + ".bin", airplanes.Read(kRes + Entry(0, i != 0) + ".bin"));
    out.airplanes = airplanes.With(std::move(changed_planes), new_planes);

    step(.1, "Adding the planes to the game's tables");
    Archive data(in.data);
    std::map<std::string, Bytes> changed;
    std::vector<std::pair<std::string, Bytes>> added;
    auto change = [&](const std::string& file, const std::function<void(Table&)>& how) {
        Table db(data.Read(kRes + file), names);
        how(db);
        if (Ends(file, ".db")) db.Check();  // in a mission the order of the groups is their meaning
        return db.Save();
    };
    auto each = [&](const std::string& file, void (Plane::*how)(Table&) const) {
        changed[kRes + file] = change(file, [&](Table& db) {
            for (const Plane& plane : planes) (plane.*how)(db);
        });
    };
    changed[kRes + "airplane.db"] = change("airplane.db", [&](Table& db) {
        if (enemies_move) KeepEnemies(db);
        for (const Plane& plane : planes) plane.Airplane(db);
    });
    for (int i = 0; enemies_move && i < 2; i++) {
        const std::string file = i ? "airplaneai_fury_navajo.db" : "airplaneai_fury_cajun.db";
        changed[kRes + file] = change(file, [&](Table& db) { db.Set("AirplaneSpawner", {{"Type", std::string(kEnemyFury[i])}}); });
    }
    each("guns.db", &Plane::Guns);
    each("projectiles.db", &Plane::Projectiles);
    each("game.db", &Plane::Game);
    each("pandoraplaneupgrade_screen.db", &Plane::UpgradeScreen);
    std::vector<std::string> entries;
    for (const Plane& plane : planes) {
        std::vector<std::pair<std::string, Bytes>> effects;
        for (int i = 0; i < 2; i++) {
            entries.push_back(plane.entry[i]);
            std::string from = Lower(plane.fury() ? "DesertFox" : plane.own.price);
            added.emplace_back(kRes + plane.model[i].substr(0, plane.model[i].size() - 2) + ".db",
                               change("airplanepf_" + from + Up(i) + ".db", [&](Table& db) {
                                   db.Set("Airplane", {{"Name", plane.root[i]}, {"Type", plane.entry[i]}});
                               }));
            if (plane.own.wreck) (plane.fury() ? effects : added).emplace_back(kRes + plane.effect[i] + ".db", plane.Effect(i));
        }
        added.insert(added.end(), effects.begin(), effects.end());
    }
    for (const char* file : kMissions) changed[kRes + file] = change(file, [&](Table& db) { AddToMission(db, file, entries); });
    changed[kRes + "pandoraplaneselect_screen.db"] = change("pandoraplaneselect_screen.db", [&](Table& db) {
        Values lines;
        for (size_t i = 0; i < planes.size(); i++) lines.emplace_back(kMenu[i], planes[i].line());
        db.Set("PandoraPlaneSelectChooser", lines);
    });
    changed[kRes + "pandorabridge.sdb"] = change("pandorabridge.sdb", [&](Table& db) { AddArms(db, 10 + int(planes.size())); });
    out.data = data.With(std::move(changed), added);
    step(0, "Done");
    return out;
}

Bytes BuildUpdate(const Bytes& names, const Bytes& update, uint32_t planes) {
    Archive archive(update);
    const Names known(names);
    Table db(archive.Read(kRes + "game.db"), known);
    for (int i = 0; i < kPlanes; i++)
        if (planes >> i & 1) db.Set("GlobalVars", {{std::string("g_PF_") + kPlaneNames[i], 1}});
    db.Check();
    return archive.With({{kRes + "game.db", db.Save()}}, {});
}

}  // namespace campaign
