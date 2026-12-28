#include "campaign_planes.h"

#include "game_path.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <utility>

#include "app/app.h"
#include "campaign_build.h"
#include "campaign_hooks.h"
#include "campaign_scenes.h"
#include "campaign_paint.h"
#include "core/log.h"
#include "data_root.h"
#include "dlc.h"
#include "file_tools.h"
#include "gpu/texturedumper.h"
#include "kernel/disc.h"
#include "kernel/kernel.h"

namespace fs = std::filesystem;

namespace campaign_planes {

bool g_on = false;

namespace {

using campaign::Bytes;
using file_tools::ReadFile;

constexpr char kRecipe[] = "campaign planes 3";  // another value makes the files again

struct GameFile {
    const char* name;
    const char* sha1;  // the same in every edition of the game this was made for
    uintmax_t size;
    Bytes campaign::Inputs::*in;
};
constexpr GameFile kInputs[] = {{"ConfigNames.bin", "742e052ec426c9cbf2767f49207d4d349f61e629", 150892, &campaign::Inputs::names},
                                {"PandoraBridge.bin", "7d76ba7a1fe435d312ac1c5e03fb1c2e3110f969", 19529163, &campaign::Inputs::bridge},
                                {"airplanes.zip", "56b6c37f4a9800d0aef312ad438e51b24329aa10", 70614336, &campaign::Inputs::airplanes},
                                {"data.zip", "23a066ee200d91c9697ddb80214d75c7dac381ad", 15113257, &campaign::Inputs::data}};
struct MadeFile {
    const char* name;
    Bytes campaign::Outputs::*out;
};
constexpr MadeFile kOutputs[] = {{"PandoraBridge.bin", &campaign::Outputs::bridge},
                                 {"airplanes.zip", &campaign::Outputs::airplanes},
                                 {"data.zip", &campaign::Outputs::data}};

fs::path Folder() { return DataRoot() / "mods" / "campaign-planes"; }

std::string ProcessId() {
#ifdef _WIN32
    return std::to_string(GetCurrentProcessId());
#else
    return std::to_string(getpid());
#endif
}
bool WriteFile(const fs::path& path, const void* data, size_t size) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(static_cast<const char*>(data), std::streamsize(size));
    return bool(f.flush());
}

std::string ReadText(const fs::path& path) {
    Bytes b;
    return ReadFile(path, b) ? std::string(b.begin(), b.end()) : std::string();
}

// ---- the packs

struct Packs {
    Bytes zip[campaign::kPlanes];
    uint32_t have = 0, damaged = 0;  // one bit for each plane
};
Packs ReadPacks() {
    Packs p;
    for (int i = 0; i < campaign::kPlanes; i++) {
        switch (dlc::ReadPlane(campaign::kPlaneNames[i], p.zip[i])) {
            case dlc::Plane::Whole: p.have |= 1u << i; break;
            case dlc::Plane::Damaged: p.damaged |= 1u << i; break;
            case dlc::Plane::Missing: break;
        }
    }
    return p;
}

constexpr uint32_t kAll = (1u << campaign::kPlanes) - 1;

std::string Names(uint32_t planes) {
    std::string s;
    for (int i = 0; i < campaign::kPlanes; i++)
        if (planes >> i & 1) s += (s.empty() ? "" : ", ") + std::string(campaign::kPlaneNames[i]);
    return s;
}

std::string LacksText(const Packs& p) {
    std::string s;
    if (uint32_t missing = kAll & ~p.have & ~p.damaged) s = "Not imported: " + Names(missing) + ".";
    if (p.damaged) s += (s.empty() ? "" : " ") + std::string("Damaged, import the DLC again: ") + Names(p.damaged) + ".";
    return s;
}

// ---- the made files: done.txt is the recipe and the packs, then a line for each file with its size

std::string Recipe(const Packs& packs) {
    std::string s = kRecipe;
    for (int i = 0; i < campaign::kPlanes; i++)
        if (packs.have >> i & 1) s += "\n" + std::string(campaign::kPlaneNames[i]) + " " + app::Sha1(packs.zip[i]);
    return s + "\n";
}

bool IsXbe(const fs::path& path) { return HasExtension(path, ".xbe"); }

// An extracted game may have been changed by hand since our files were made. Comparing sizes finds most changes without
// reading 100 MB at each start. When a size differs, Make checks the SHA-1s and says what is wrong.
bool SameGame() {
    if (kernel::MountedDisc()) return true;
    fs::path path = GamePath();
    std::error_code ec;
    if (fs::is_regular_file(path, ec)) {
        if (!IsXbe(path)) return true;  // a disc image
        path = path.parent_path();
    }
    for (const GameFile& f : kInputs) {
        uintmax_t size = fs::file_size(GameChild(path, f.name), ec);
        if (!ec && size != f.size) return false;
    }
    return true;
}

bool Ready(const std::string& recipe) {
    std::string done = recipe;
    for (const MadeFile& f : kOutputs) {
        std::error_code ec;
        uintmax_t size = fs::file_size(Folder() / f.name, ec);
        if (ec) return false;
        done += std::string(f.name) + " " + std::to_string(size) + "\n";
    }
    return SameGame() && ReadText(Folder() / "done.txt") == done;
}

struct TempFolder {  // removed at the end of the scope
    fs::path path;
    ~TempFolder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// Writes the files and done.txt to a temporary folder and then renames it, so an interrupted run leaves no half set. The old
// files are never overwritten, because the emulated hard disk may have hard links to them.
void PutInPlace(const fs::path& folder, const std::vector<std::pair<std::string, const Bytes*>>& files, const std::string& done,
                const std::function<void(const fs::path&)>& more = {}) {
    fs::path temp = folder;
    temp += "-" + ProcessId() + ".tmp";
    const TempFolder remove_at_end{temp};
    std::error_code ec;
    fs::remove_all(temp, ec);
    // leftovers of interrupted runs. Newer than an hour they may belong to another copy of the game that is still writing
    for (const auto& e : fs::directory_iterator(folder.parent_path(), ec)) {
        const fs::path::string_type name = e.path().filename().native(), own = folder.filename().native() + fs::path("-").native();
        std::error_code gone;
        if (name.starts_with(own) && name.find(fs::path(".tmp").native()) != name.npos &&
            fs::file_time_type::clock::now() - fs::last_write_time(e.path(), gone) > std::chrono::hours(1) && !gone)
            fs::remove_all(e.path(), gone);
    }
    fs::create_directories(temp, ec);
    bool good = !ec;
    if (good && more) more(temp);
    for (const auto& [name, data] : files) good = good && WriteFile(temp / name, data->data(), data->size());
    if (!good || !WriteFile(temp / "done.txt", done.data(), done.size()))
        throw std::runtime_error("the files could not be written: check the free space (120 MB) beside the game");
    fs::path old = temp;
    old += ".old";
    if (fs::exists(folder, ec)) fs::rename(folder, old, ec);
    if (!ec) {
        fs::rename(temp, folder, ec);
        std::error_code back;
        if (ec && fs::exists(old, back)) fs::rename(old, folder, back);
    }
    if (ec) throw std::runtime_error("the files could not be put in place, as another copy of the game may be using them");
    fs::remove_all(old, ec);
}

// the game's file from the disc image that is open, or from the folder of the extracted game
bool ReadGame(const kernel::Disc* disc, const char* name, Bytes& out) {
    if (disc) return disc->Load(name, out);
    fs::path path = GamePath();
    std::error_code ec;
    if (fs::is_regular_file(path, ec)) path = path.parent_path();
    return ReadFile(GameChild(path, name), out);
}

// the disc image of the settings, null for an extracted game; why: it could not be opened
std::unique_ptr<kernel::Disc> OpenGame(std::string& why) {
    fs::path path = GamePath();
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || IsXbe(path)) return nullptr;
    auto disc = std::make_unique<kernel::Disc>();
    if (!disc->Open(path, why)) disc.reset();
    return disc;
}

// ---- finer paint: pictures for the renderer's texture list, named by the texture each stands in for. Windows only: the
// other renderer backends have no texture replacement, and the planes wear the download's paint

#ifdef _WIN32
constexpr char kPaint[] = "paint";
constexpr char kPaintRecipe[] = "paint 1, realesrgan-x4plus x4\n";

struct Com {  // WIC writes the pictures
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

std::vector<uint8_t> Bgra(campaign::Picture p) {
    for (size_t i = 0; i < p.px.size(); i += 4) std::swap(p.px[i], p.px[i + 2]);
    return std::move(p.px);
}

bool WritePaints(const campaign::Paints& paints, const fs::path& folder, const std::function<campaign::Picture(const campaign::Paint&)>& enlarge,
                 const campaign::Picture& cards) {
    namespace td = gpu::texturedumper;
    Com com;
    std::vector<campaign::Picture> done(paints.paints.size());
    for (size_t i = 0; i < done.size(); i++) {
        const campaign::Paint& p = paints.paints[i];
        done[i] = size_t(p.skin) == i ? campaign::FinishPaint(p, enlarge(p), paints.cards, cards) : campaign::WreckPaint(p, done[size_t(p.skin)]);
        gpu::TextureDesc desc;  // the game's 1 and 5 are the console's DXT1 and DXT5
        desc.format = p.texture.at(7) == 1 ? 0x0C : 0x0F;
        desc.width = uint32_t(p.texture[0] | p.texture[1] << 8);
        desc.height = uint32_t(p.texture[2] | p.texture[3] << 8);
        const uint64_t key = td::KeyOf(desc, campaign::Levels(p.texture).at(0).data());
        if (!td::WriteBgra(folder / (p.name + "_" + td::NameOf(key, desc)), Bgra(done[i]), uint32_t(done[i].w), uint32_t(done[i].h))) return false;
    }
    return true;
}

fs::path AiPaintMark() { return app::ExeDir() / "textures" / "ai" / "campaign-planes.txt"; }
#endif

// throws with the reason
void Make(Packs& packs, const std::string& recipe, const kernel::Disc* disc, const campaign::Progress& progress) {
    campaign::Inputs in;
    for (const GameFile& f : kInputs) {
        progress(0, "Reading the game");
        if (!ReadGame(disc, f.name, in.*f.in)) throw std::runtime_error(std::string("the game has no ") + f.name);
        if (app::Sha1(in.*f.in) != f.sha1)
            throw std::runtime_error(std::string(f.name) + " is not as on the USA disc or in the Australian Store version, the two this works with");
    }
    for (int i = 0; i < campaign::kPlanes; i++) in.packs[i] = std::move(packs.zip[i]);
    campaign::Outputs made = campaign::Build(in, progress);

    std::vector<std::pair<std::string, const Bytes*>> files;
    std::string done = recipe;
    for (const MadeFile& f : kOutputs) {
        files.emplace_back(f.name, &(made.*f.out));
        done += std::string(f.name) + " " + std::to_string((made.*f.out).size()) + "\n";
    }
#ifndef _WIN32
    PutInPlace(Folder(), files, done);
#else
    PutInPlace(Folder(), files, done, [&](const fs::path& folder) {
        progress(.9, "Making finer paint");
        const campaign::Paints paints = campaign::FindPaints(in.airplanes, made.airplanes);
        std::error_code ec;
        fs::create_directories(folder / kPaint, ec);
        if (!WritePaints(paints, folder / kPaint, [](const campaign::Paint& p) { return campaign::Enlarge(campaign::Decode(p.texture)); },
                         campaign::Enlarge(paints.cards)))
            LOGW("campaign planes: the finer paint could not be written, the planes wear the download's");
    });
#endif
}

// ---- switching. The game keeps copies of the disc's files on its cache drive and may use them again, so the cache is cleared
// whenever the files in use differ from the last start. The state of an unfinished mission, checkpoint.dat, stays: the game
// opens it in one place, at the start of a mission, and empties it there ("w+b"), so an old one is never read. Saves are kept
// elsewhere.

bool Switch(const std::string& now) {
    fs::path stamp = dlc::HddFolder() / "campaign-planes.txt";
    std::error_code ec;
    if (ReadText(stamp) == now) return true;
    bool gone = true;
    for (const char* name : {"data.zip", "Pandorabridge.bin", "cache_good.txt", "dvdcontent.bin"}) {
        fs::remove(dlc::HddFolder() / "Z" / name, ec);
        gone = gone && !ec;
    }
    if (!gone) {
        LOGE("campaign planes: the game's cache could not be cleared");
        return false;
    }
    if (now.empty()) {
        fs::remove(stamp, ec);
    } else {
        fs::create_directories(dlc::HddFolder(), ec);
        if (!WriteFile(stamp, now.data(), now.size())) return false;
    }
    LOGR("campaign planes: other files than at the last start, the game's cache is cleared");
    return true;
}

// tells the player and the log why the planes are left out; the game starts without them
void Without(const std::string& why) {
    LOGE("campaign planes: off, %s", why.c_str());
    app::PostNote("The campaign planes mod is off: " + why);
}

}  // namespace

bool On() {
    return dlc::HasArgument(L"--no-campaign-planes") ? false : dlc::HasArgument(L"--campaign-planes") ? true : g_on;
}

std::string Lacks() { return LacksText(ReadPacks()); }

#ifdef _WIN32
bool PaintReady() {
    if (!On()) return true;
    const Packs packs = ReadPacks();
    return !packs.have || ReadText(AiPaintMark()) == kPaintRecipe + Recipe(packs);
}

bool MakePaint(const std::function<bool(const fs::path&, const fs::path&)>& upscale, std::string& why) {
    namespace td = gpu::texturedumper;
    try {
        Packs packs = ReadPacks();
        const std::string recipe = Recipe(packs);
        std::unique_ptr<kernel::Disc> disc = OpenGame(why);
        if (!why.empty()) return false;
        if (!Ready(recipe)) Make(packs, recipe, disc.get(), [](double, const char*) {});
        Bytes game, made;
        if (!ReadGame(disc.get(), "airplanes.zip", game) || !ReadFile(Folder() / "airplanes.zip", made)) throw std::runtime_error("airplanes.zip could not be read");
        const campaign::Paints paints = campaign::FindPaints(game, made);

        const fs::path ai = AiPaintMark().parent_path(), work = ai.parent_path() / ("planes-work-" + std::to_string(GetCurrentProcessId()));
        const TempFolder remove_at_end{work};
        std::error_code ec;
        for (const fs::path& dir : {ai, work / "in", work / "up"}) fs::create_directories(dir, ec);
        Com com;
        auto give = [&](const std::string& name, campaign::Picture p) {
            for (size_t i = 3; i < p.px.size(); i += 4) p.px[i] = 255;
            const uint32_t w = uint32_t(p.w), h = uint32_t(p.h);
            if (!td::WriteBgra(work / "in" / (name + ".png"), Bgra(std::move(p)), w, h)) throw std::runtime_error("a picture could not be written");
        };
        auto take = [&](const std::string& name) {
            std::vector<uint8_t> bgra;
            uint32_t w = 0, h = 0;
            if (!td::ReadBgra(work / "up" / (name + ".png"), bgra, w, h)) throw std::runtime_error("an upscaled picture is missing");
            campaign::Picture p{int(w), int(h)};
            p.px = std::move(bgra);
            p.px = Bgra(std::move(p));
            p.w = int(w), p.h = int(h);
            return p;
        };
        for (size_t i = 0; i < paints.paints.size(); i++)
            if (size_t(paints.paints[i].skin) == i) give(paints.paints[i].name, campaign::Decode(paints.paints[i].texture));
        give("cards", paints.cards);
        if (!upscale(work / "in", work / "up")) throw std::runtime_error("Real-ESRGAN failed (a Vulkan graphics driver is needed)");
        const std::string done = kPaintRecipe + recipe;
        if (!WritePaints(paints, ai, [&](const campaign::Paint& p) { return take(p.name); }, take("cards")) ||
            !WriteFile(AiPaintMark(), done.data(), done.size()))
            throw std::runtime_error("the paint could not be written (disk full?)");
        return true;
    } catch (const std::exception& e) {
        why = e.what();
        return false;
    }
}
#endif

// ---- the title update. Its archive has its own list of starting values, which replaces the disc's while the DLC is on, and a
// new game would then own none of the planes. So a changed copy of that archive is made too, and dlc::Prepare puts the copy
// on the emulated hard disk instead of the imported one. Without the copy the planes are off, and the other way round.
// The program restarts for each mission, so a good copy is reused. UpdateMark holds what it was made from.
constexpr char kUpdateRecipe[] = "update 1\n";  // another value makes the copy again

// not in the copy's own folder: everything in there goes onto the emulated hard disk
fs::path UpdateMark() { return Folder() / "update.txt"; }

std::string UpdateDone(const Bytes& imported, const Bytes& meta, const Bytes& zip) {
    return "update " + app::Sha1(imported) + "\ncontentmeta.xbx " + app::Sha1(meta) + "\nautoupdate.zip " + app::Sha1(zip) + "\n";
}

// hashes both files, so a changed or damaged one is noticed
bool UpdateReady(const fs::path& folder, const std::string& recipe, const Bytes& imported) {
    Bytes zip, meta;
    if (!ReadFile(folder / "autoupdate.zip", zip) || !ReadFile(folder / "contentmeta.xbx", meta)) return false;
    const std::string done = UpdateDone(imported, meta, zip);
    return ReadText(folder / "done.txt") == done && ReadText(UpdateMark()) == kUpdateRecipe + recipe + done;
}

// throws with the reason
void PrepareUpdate(const std::string& recipe, uint32_t planes) {
    Bytes zip, meta, names;
    if (!dlc::ReadUpdate(zip, meta)) throw std::runtime_error("the imported title update is damaged");
    if (!ReadGame(kernel::MountedDisc(), kInputs[0].name, names) || app::Sha1(names) != kInputs[0].sha1)
        throw std::runtime_error(std::string("the game's ") + kInputs[0].name + " is not a known one");
    const fs::path folder = DataRoot() / "mods" / "campaign-planes-update";
    if (!UpdateReady(folder, recipe, meta)) {
        const Bytes imported = meta, made = campaign::BuildUpdate(names, zip, planes);
        if (!dlc::Relist(meta, zip, made)) throw std::runtime_error("the title update's list of files is not as expected");
        const std::string done = UpdateDone(imported, meta, made), mark = kUpdateRecipe + recipe + done;
        PutInPlace(folder, {{"autoupdate.zip", &made}, {"contentmeta.xbx", &meta}}, done);
        WriteFile(UpdateMark(), mark.data(), mark.size());  // without it the copy is made again at the next start
        LOGR("campaign planes: the changed copy of the title update's data is made");
    }
    if (!dlc::UseUpdateCopy(folder)) throw std::runtime_error("the title update on the emulated hard disk was not put there by the port");
}

// what Prepare decided, for Start
uint32_t g_planes = 0;  // one bit each
bool g_scenes = false;
std::string g_why;      // the planes are asked for and left out

void Prepare(const Bytes& xbe) {
    g_planes = 0, g_scenes = false, g_why.clear();
    try {
        std::string why, recipe;
        uint32_t planes = 0;
        if (On()) {
            Packs packs = ReadPacks();
            if (packs.damaged) {
                const std::string names = Names(packs.damaged);
                LOGE("campaign planes: damaged and left out: %s", names.c_str());
                if (packs.have) app::PostNote("Damaged, so not in the campaign: " + names + ". Import the DLC again.");
            }
            recipe = Recipe(packs);
            if (!packs.have) {
                why = packs.damaged ? "the imported planes are damaged. Import the DLC again." : "none of the four downloadable planes is imported.";
            } else if (!campaign_hooks::Fits(xbe)) {
                why = "this edition of the game is not one they work with.";
            } else {
                planes = packs.have;
                try {
                    if (!Ready(recipe)) {
                        LOGR("campaign planes: making the files");
                        Make(packs, recipe, kernel::MountedDisc(), [](double, const char*) {});
                    }
                    if (dlc::Merged()) PrepareUpdate(recipe, planes);
                } catch (const std::exception& e) {
                    why = std::string(e.what()) + ".";
                    planes = 0;
                }
            }
        }
        if (!Switch(planes ? recipe : std::string())) {
            if (planes) why = "the game's cache could not be cleared.";
            planes = 0;
        }
        g_planes = planes;
        g_scenes = planes && campaign_scenes::Fits(xbe);
        g_why = why;
    } catch (const std::exception& e) {
        g_why = e.what();
        Switch({});  // the made files may be in the game's cache still
    }
    if (!g_planes) dlc::UseUpdateCopy({});
}

void Start(bool update_good) {
    if (g_planes && !update_good) {
        g_planes = 0;
        g_why = "the title update's data could not be put on the emulated hard disk.";
        Switch({});
    }
    if (g_planes) {
        for (const MadeFile& f : kOutputs) kernel::OverlayFile(f.name, (Folder() / f.name).string());
#ifdef _WIN32
        gpu::texturedumper::AddFolder(Folder() / kPaint);
#endif
        LOGR("campaign planes: on (%s)", Names(g_planes).c_str());
    } else if (!g_why.empty()) {
        Without(g_why);
    }
    campaign_hooks::Set(g_planes);
    campaign_scenes::Set(g_scenes ? g_planes : 0);
}

#ifdef _WIN32
bool Wanted() { return dlc::HasArgument(L"--prepare") && dlc::HasArgument(L"--campaign-planes"); }

int Run(const std::string& game) {
    std::freopen("NUL", "w", stderr);  // the log also writes to stderr: the output is only our own lines
    auto say = [](double done, const char* text) {
        std::printf("progress %.3f %s\n", done, text);
        std::fflush(stdout);
    };
    std::string why;
    try {
        say(0, "Reading the downloadable planes");
        if (Packs p = ReadPacks(); !p.have || p.damaged) {  // damaged ones are replaced when the download is at hand
            dlc::Result r = dlc::ImportGiven();
            if (!r.ok && !p.have) why = r.message;
        }
        Packs packs = ReadPacks();
        const uint32_t have = packs.have;
        if (why.empty() && !have) why = "There is no plane among the imported DLC.";
        if (why.empty() && !Ready(Recipe(packs))) {
            std::unique_ptr<kernel::Disc> disc = OpenGame(why);
            if (why.empty()) Make(packs, Recipe(packs), disc.get(), say);
        }
        if (why.empty()) {
            g_on = true;
            std::string named = std::exchange(app::Get().game_path, game);
            app::Save();
            app::Get().game_path = named;
            std::string text = "Campaign planes: " + Names(have) + ".";
            if (std::string lacks = LacksText(packs); !lacks.empty()) text += " " + lacks;
            say(1, text.c_str());
            return 0;
        }
    } catch (const std::exception& e) {
        why = e.what();
    }
    std::printf("progress 1.000 Failed: %s\n", why.c_str());
    return 1;
}
#endif

}  // namespace campaign_planes
