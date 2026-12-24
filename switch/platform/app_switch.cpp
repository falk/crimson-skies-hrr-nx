// The host side on the Switch: no window, no launcher. The game's options come from settings.toml beside the nro
// (sdmc:/switch/crimsonskies/settings.toml, kGame.options by key, plus language), the language defaults to the
// system's when the game has it, and the frame is shown 16:9 (the console reports a widescreen TV).
#include <switch.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <filesystem>
#include <mutex>
#include <toml++/toml.hpp>

#include "app/app.h"
#include "core/log.h"
#include "quality.h"

namespace platform {
HandheldScale LaunchScale(HandheldScale saved) {
    if (const char* mode = std::getenv("CS_HANDHELD_DRS")) {
        if (!std::strcmp(mode, "fixed")) return HandheldScale::Fixed;
        if (!std::strcmp(mode, "adaptive")) return HandheldScale::Adaptive;
        if (!std::strcmp(mode, "legacy")) return HandheldScale::Legacy;
    }
    return saved;
}

Quality& GetQuality() {
    static Quality q;
    return q;
}

// the picture options of a parsed settings.toml (a toml::table); absent keys take the defaults
static Quality ParsedQuality(const toml::table& t) {
    Quality q;
    if (auto v = t["handheld_drs"].value<int64_t>()) q.handheld = HandheldScale(std::clamp<int64_t>(*v, 0, 2));
    if (auto v = t["anisotropic_filtering"].value<int64_t>()) q.aniso = uint32_t(std::clamp<int64_t>(*v, 0, 16));
    if (auto v = t["shadow_scale"].value<int64_t>()) q.shadow_scale = uint32_t(std::clamp<int64_t>(*v, 1, 4));
    if (auto v = t["soft_shadows"].value<bool>()) q.shadow_soft = *v;
    if (auto v = t["smaa"].value<bool>()) q.smaa = *v;
    if (auto v = t["ssao"].value<bool>()) q.ssao = *v;
    if (auto v = t["light_barriers"].value<bool>()) q.light_barriers = *v;
    if (auto v = t["display_gamma"].value<double>()) q.display_gamma = float(std::clamp(*v, 0.5, 2.0));
    return q;
}

void ParseQuality(const void* table) { GetQuality() = ParsedQuality(*static_cast<const toml::table*>(table)); }

constexpr char kSettings[] = "sdmc:/switch/crimsonskies/settings.toml";

// Preserve comments and other keys. Only replace the scalar the parser located.
// Runs on the existing settings poll thread, away from the render and game threads.
static bool EditValue(const toml::table& table, std::string& text, const char* key, const char* value) {
    if (const auto* node = table.get(key)) {
        const auto& src = node->source();
        if ((!node->is_number() && !node->is_boolean()) || src.begin.line != src.end.line) return false;
        size_t pos = 0;
        for (unsigned line = 1; line < src.begin.line; ++line) pos = text.find('\n', pos) + 1;
        pos += src.begin.column - 1;
        if (pos >= text.size()) return false;
        text.replace(pos, src.end.column - src.begin.column, value);
    } else {
        text.insert(0, std::string(key) + " = " + value + "\n");
    }
    return true;
}

static bool SavePicture(toml::table& table, std::string& text, PictureChanges changes) {
    bool edited = false;
    enum Format { Number, Boolean };
    auto edit = [&](const char* key, int n, Format format = Number) {
        if (n < 0) return true;
        // An earlier change may have moved this key.
        if (edited) table = toml::parse(text);
        edited = true;
        char value[16];
        if (format == Boolean) return EditValue(table, text, key, n ? "true" : "false");
        std::snprintf(value, sizeof(value), "%d", n);
        return EditValue(table, text, key, value);
    };
    if (!edit("ssao", changes.ssao, Boolean) ||
        !edit("smaa", changes.smaa, Boolean) || !edit("anisotropic_filtering", changes.aniso) ||
        !edit("shadow_scale", changes.shadows) || !edit("soft_shadows", changes.soft, Boolean) ||
        !edit("handheld_drs", changes.handheld)) return false;
    const char* tmp = "sdmc:/switch/crimsonskies/settings.toml.tmp";
    FILE* f = std::fopen(tmp, "wb");
    if (!f) return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (std::fclose(f) != 0 || !ok) return false;
    // Horizon cannot rename over an existing file. Keep the old contents until
    // the replacement is in place and restore them if the second rename fails.
    if (std::rename(tmp, kSettings) == 0) return true;
    constexpr char backup[] = "sdmc:/switch/crimsonskies/settings.toml.picture-backup";
    if (std::rename(kSettings, backup) != 0) return false;
    if (std::rename(tmp, kSettings) != 0) {
        std::rename(backup, kSettings);
        return false;
    }
    std::remove(backup);
    return true;
}

// settings.toml read again (the renderer's poll thread, once a second): true when its text changed since the last
// read, the picture options then parsed into out
bool ReloadQuality(Quality& out) {
    static std::string last;
    static bool first = true;
    // A launch override survives unrelated menu edits until a resolution selection replaces it.
    static bool override_drs = std::getenv("CS_HANDHELD_DRS") != nullptr;
    std::string text;
    if (FILE* f = std::fopen(kSettings, "rb")) {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && text.size() < 65536) text.append(buf, n);
        const bool ok = std::feof(f) && !std::ferror(f) && text.size() < 65536;
        std::fclose(f);
        if (!ok) return false;
    } else if (errno != ENOENT) return false;
    const auto changes = TakePictureChanges();
    const bool reload = !first && text != last;
    first = false;
    if (!reload && !changes.any()) {
        last = std::move(text);
        return false;
    }
    last = text;
    try {
        toml::table t = toml::parse(text);
        out = ParsedQuality(t);
        if (changes.handheld >= 0) override_drs = false;
        if (override_drs) out.handheld = LaunchScale(out.handheld);
        if (changes.any()) {
            if (changes.ssao >= 0) out.ssao = changes.ssao;
            if (changes.smaa >= 0) out.smaa = changes.smaa;
            if (changes.aniso >= 0) out.aniso = changes.aniso;
            if (changes.shadows >= 0) out.shadow_scale = changes.shadows;
            if (changes.soft >= 0) out.shadow_soft = changes.soft;
            if (changes.handheld >= 0) out.handheld = HandheldScale(changes.handheld);
            if (SavePicture(t, text, changes)) last = std::move(text);
            else LOGI("settings: could not save picture settings");
        }
    } catch (const toml::parse_error&) {
        return false;
    }
    return true;
}
}  // namespace platform

namespace app {

Settings& Get() {
    static Settings s;
    return s;
}

namespace {

// XC_LANGUAGE of the system language, among those the USA disc has (English, German, French, Korean, Chinese)
uint32_t SystemLanguage() {
    u64 code = 0;
    SetLanguage lang = SetLanguage_ENUS;
    if (R_FAILED(setInitialize())) return 1;
    if (R_SUCCEEDED(setGetSystemLanguage(&code))) setMakeLanguage(code, &lang);
    setExit();
    switch (lang) {
        case SetLanguage_DE: return 3;
        case SetLanguage_FR:
        case SetLanguage_FRCA: return 4;
        case SetLanguage_KO: return 7;
        case SetLanguage_ZHTW:
        case SetLanguage_ZHHANT: return 8;
        default: return 1;
    }
}

}  // namespace

void Load() {
    Settings& s = Get();
    s.language = SystemLanguage();
    const std::string path = (ExeDir() / kGame.settings).string();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        LOGI("settings: no %s, defaults", kGame.settings);
        return;
    }
    toml::table t;
    try {
        t = toml::parse_file(path);
    } catch (const toml::parse_error& e) {
        LOGI("settings: %s not read (%s), defaults", kGame.settings, std::string(e.description()).c_str());
        return;
    }
    for (const Option& o : kGame.options) {
        if (o.flag)
            if (auto v = t[o.key].value<bool>()) *o.flag = *v;
        if (o.value)
            if (auto v = t[o.key].value<int64_t>()) *o.value = uint32_t(*v);
    }
    if (auto v = t["language"].value<int64_t>()) s.language = uint32_t(*v);
    if (auto v = t["fit_hud"].value<bool>()) s.fit_hud = *v;
    platform::ParseQuality(&t);
    if (kGame.load) kGame.load(&t);
}

void Save() {}
void LogSettings() {}
void LogSystem() {}
void ApplyDisplay() {}
Mode Desktop() { return {1280, 720}; }
Mode Output() { return Desktop(); }
float RenderScale(uint32_t) { return 1.0f; }
bool Widescreen() { return true; }
float PresentAspect() { return 16.0f / 9.0f; }

std::filesystem::path ExeDir() { return "sdmc:/switch/crimsonskies"; }
int Instance() { return 0; }
Renderer DefaultRenderer() { return Renderer::Vulkan; }  // unread: this port has the one
void* Window() { return nullptr; }

bool OpenSplash() { return false; }
void SplashFirstFrame() {}
void CloseSplash() {}
void OpenGameWindow(bool) {}
bool StartHandover() { return false; }
bool HandingOver() { return false; }
void FinishHandover() {}

std::recursive_mutex& UiLock() {
    static std::recursive_mutex m;
    return m;
}

// the swapchain paces presents to the display, the game its own frames
void Pace() {}
void WaitForFocus() {}  // the system stops a game in the background itself

// no overlay draws notes on the Switch yet: the log has them
void PostNote(const std::string& text, bool) { LOGI("note: %s", text.c_str()); }
std::string TakeNote() { return {}; }

}  // namespace app
