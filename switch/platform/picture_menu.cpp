// The USA pause menu is a compiled database in data.zip. Extend its guest copy during
// loading, before the game resolves offsets. The disc and the profile stay untouched.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/memory.h"
#include "quality.h"

namespace {
// Database header at esp+8. Restrict the layout below to the known InGameSettings resource.
constexpr uint32_t kHeader[] = {203, 58140, 3285, 1421, 1421, 1461, 1765, 0, 5, 38, 190};

struct Control {
    std::atomic<int> current{0}, pending{-1};
    void load(int v) {
        if (pending.load() < 0) current.store(v);
    }
};
Control ssao, smaa, af, shadows, soft, resolution;
constexpr int kAniso[] = {0, 2, 4, 8, 16};
std::atomic<uint32_t> value_va{0};

struct Entry {
    uint16_t key, type;
    uint32_t value;
};
struct Group {
    uint16_t key, name, first, count;
};
struct Row {
    uint16_t key, first, count, reserved;
};
static_assert(sizeof(Group) == 8 && sizeof(Entry) == 8 && sizeof(Row) == 8);

struct Binding {
    const char* name;
    Control* control;
    int max;
};
const Binding bindings[] = {
    {"SwitchSSAO", &ssao, 1},
    {"SwitchSMAA", &smaa, 1},
    {"SwitchAF", &af, 4},
    {"SwitchShadows", &shadows, 3},
    {"SwitchSoft", &soft, 1},
    {"SwitchDRS", &resolution, 2},
};

// Space for the new controls, labels, choices and their strings.
constexpr uint32_t kRows = 86, kFields = 434;
constexpr uint32_t kExtra = (kRows - 38) * sizeof(Row) + (kFields - 190) * sizeof(Entry) + 3072;

void AddControls(uint8_t* db, uint32_t* header) {
    Group groups[5];
    Row rows[kRows];
    Entry fields[kFields];
    std::memcpy(groups, db + header[4], sizeof(groups));
    std::memcpy(rows, db + header[5], 38 * sizeof(Row));
    std::memcpy(fields, db + header[6], 190 * sizeof(Entry));
    if (rows[0].key != 0xf492 || rows[3].key != 0xe6a7 || rows[3].first != 81 || rows[4].key != 0xe694 || rows[4].first != 15 ||
        rows[9].first != 114 || rows[21].key != 0xe6b4 || fields[168].key != 0xe403)
        return;

    uint32_t end = header[3];
    auto add = [&](const char* text) {
        uint32_t offset = end;
        size_t len = std::strlen(text) + 1;
        std::memcpy(db + end, text, len);
        end += len;
        return offset;
    };
    // Place the original controls in the left column.
    auto position = [&](int widget, int chooser, int y) {
        char pos[16];
        std::snprintf(pos, sizeof(pos), "-64 %d", y);
        fields[widget].value = add(pos);
        std::snprintf(pos, sizeof(pos), "106 %d", y);
        fields[chooser].value = add(pos);
    };
    fields[118].value = add("-64 35");
    position(100, 25, 133); // Vibration
    position(103, 40, 176); // Controls
    position(106, 58, 219); // Voice
    position(109, 76, 262); // Effects
    position(112, 94, 305); // Music

    auto label = [&](int first, const char* name, const char* pos, const char* title) {
        std::copy_n(fields + 114, 3, fields + first);
        fields[first].value = add(name);
        fields[first + 1].value = add(pos);
        std::copy_n(fields + 167, 3, fields + first + 3);
        fields[first + 4].value = add(title);
    };
    // Keep each group's rows sorted by descending ID for the game's lookup.
    int count = 38;
    auto insert = [&](int group, Row row) {
        auto& g = groups[group];
        int i = g.first;
        while (i < g.first + g.count && rows[i].key > row.key)
            ++i;
        std::move_backward(rows + i, rows + count, rows + count + 1);
        rows[i] = row;
        ++count;
        ++g.count;
        for (auto& other : groups)
            if (other.first > g.first) ++other.first;
    };
    // Each choice has a group plus a highlighted and a normal text row.
    uint16_t next = 190;
    auto choice = [&](const char* prefix, int i, uint16_t id, const char* text) {
        auto name = [&](const char* suffix) {
            char key[32];
            std::snprintf(key, sizeof(key), "%s%d_%s", prefix, i, suffix);
            return add(key);
        };
        std::copy_n(fields + 178, 2, fields + next);
        fields[next].value = name("High");
        fields[next + 1].value = name("Normal");
        std::copy_n(fields + 134, 8, fields + next + 2);
        fields[next + 4].value = fields[next + 8].value = add(text);
        insert(1, {id, next, 2, 0});
        insert(2, {uint16_t(id - 1), uint16_t(next + 2), 4, 0});
        insert(2, {uint16_t(id - 2), uint16_t(next + 6), 4, 0});
        next += 10;
        return name("Group");
    };
    // The second column uses native spin choosers. Each name below is an unused
    // ConfigNames.bin entry in this screen, paired with its lookup ID.
    struct Name {
        uint16_t id;
        const char* text;
    };
    struct Option {
        Name chooser, widget, text;
        uint16_t drawChooser, drawWidget;
        const char* label;
        const char* variable;
        int choices;
        int values[5];
    };
    constexpr Option opts[] = {
        {{0xe6b9, "SettingsAppearChooser"},
         {0xfd1a, "Bullet1Widget"},
         {0xfe6d, "AnonymousText"},
         0xf80a,
         0xf7e5,
         "SSAO",
         "SwitchSSAO",
         2,
         {}},
        {{0xe6b7, "SettingsChooser"}, {0xfd18, "Bullet2Widget"}, {0xfd8c, "BestText"}, 0xf808, 0xf7e4, "SMAA", "SwitchSMAA", 2, {}},
        {{0xe6b3, "SettingsEffectsChooser"},
         {0xfd16, "Bullet3Widget"},
         {0xfcc1, "CancelText"},
         0xf805,
         0xf7e3,
         "Anisotropic",
         "SwitchAF",
         5,
         {0, 1, 2, 3, 4}},
        {{0xe6ad, "SettingsInvertChooser"},
         {0xfd14, "Bullet4Widget"},
         {0xfa9f, "ComingSoonText"},
         0xf801,
         0xf7e2,
         "Shadow Scale",
         "SwitchShadows",
         4,
         {5, 1, 6, 2}},
        {{0xe692, "SettingsVoiceChooser"},
         {0xff35, "AircraftSelectTitleWidget"},
         {0xf96e, "DetailText"},
         0xf7ff,
         0xf7e1,
         "Soft Shadows",
         "SwitchSoft",
         2,
         {}},
        {{0xe695, "SettingsVibrationNewPlayerChooser"},
         {0xfd46, "BossSummaryTitleWidget"},
         {0xf719, "FlagsText"},
         0xf7f6,
         0xf7e0,
         "Handheld Res",
         "SwitchDRS",
         3,
         {7, 8, 9}},
    };
    constexpr uint16_t groupIds[] = {0xf18b, 0xf175, 0xf171, 0xf16e, 0xf16b, 0xf168, 0xf165, 0xf162, 0xf15f, 0xf15c};
    constexpr const char* values[] = {"Game", "2x", "4x", "8x", "16x", "1x", "3x", "Auto", "Sharp", "Fixed"};
    uint32_t names[10];
    for (int i = 0; i < 10; ++i)
        names[i] = choice("LIVEPlayer", i, groupIds[i], values[i]);

    Entry draw[12];
    constexpr uint16_t choiceKeys[] = {0xfb1e, 0xfb13, 0xfb09, 0xfb08, 0xfb07};
    for (int i = 0; i < 6; ++i) {
        const auto& o = opts[i];
        draw[i * 2] = {o.drawChooser, 4, add(o.chooser.text)};
        draw[1 + i * 2] = {o.drawWidget, 4, add(o.widget.text)};
    }
    fields[22].value = draw[10].value; // Vibration up
    fields[87].value = draw[0].value; // Music down
    for (int i = 0; i < 6; ++i) {
        const auto& o = opts[i];
        char pos[20];
        int y = 133 + i * 43;
        std::snprintf(pos, sizeof(pos), "383 %d", y);
        label(next, o.text.text, pos, o.label);
        insert(4, {o.widget.id, next, 3, 0});
        insert(2, {o.text.id, uint16_t(next + 3), 3, 0});
        next += 6;
        // The two On/Off entries come directly from Vibration. Other selectors
        // use the same fields after a variable number of ChoiceN entries.
        Entry* dst = fields + next;
        std::copy_n(fields + 15, 2, dst);
        if (o.choices > 2)
            for (int j = 0; j < o.choices; ++j)
                dst[j] = {choiceKeys[j], 4, names[o.values[j]]};
        Entry* common = dst + o.choices;
        std::copy_n(fields + 17, 13, common);
        common[2].value = add("97 1");
        common[4].value = i == 5 ? fields[3].value : draw[2 + i * 2].value;
        common[5].value = i == 0 ? fields[8].value : draw[2 * i - 2].value;
        common[6].value = add(o.variable);
        std::snprintf(pos, sizeof(pos), "565 %d", y);
        common[8].value = add(pos);
        insert(0, {o.chooser.id, next, uint16_t(o.choices + 13), 0});
        next += o.choices + 13;
    }
    if (next + std::size(draw) != kFields || count != kRows) return;
    std::move_backward(fields + 15, fields + next, fields + kFields);
    std::copy_n(draw, std::size(draw), fields + 15);
    std::sort(fields, fields + 15 + std::size(draw), [](Entry a, Entry b) { return a.key > b.key; });
    rows[0].count = 15 + std::size(draw);
    for (int i = 1; i < count; ++i)
        rows[i].first += std::size(draw);
    if (end + sizeof(groups) + sizeof(rows) + sizeof(fields) > header[2] + kExtra) return;
    header[3] = header[4] = end;
    header[5] = end + sizeof(groups);
    header[6] = header[5] + sizeof(rows);
    header[2] = header[6] + sizeof(fields);
    header[9] = count;
    header[10] = kFields;
    std::memcpy(db + header[4], groups, sizeof(groups));
    std::memcpy(db + header[5], rows, sizeof(rows));
    std::memcpy(db + header[6], fields, sizeof(fields));
    LOGI("settings: picture controls added");
}
} // namespace

void Switch_MenuSize(X86Context& ctx, uint8_t* base) {
    if (!std::memcmp(base + ctx.esp + 8, kHeader, sizeof(kHeader))) ctx.edx += kExtra;
}

void Switch_MenuLoaded(X86Context& ctx, uint8_t* base) {
    uint32_t h[11];
    std::memcpy(h, base + ctx.esp + 8, sizeof(h));
    if (std::memcmp(h, kHeader, sizeof(h))) return;
    if (!value_va) value_va = mem::AllocSystem(std::size(bindings) * 4);
    if (!value_va) return;
    AddControls(base + X86_MEM32(ctx.esi + 0x38), h);
    std::memcpy(base + ctx.esp + 8, h, sizeof(h));
}

// The controls use the same getVar/setVar calls as the volume controls. Keep the
// display preference out of the Xbox save, including its variable namespace.
bool platform::PictureVariable(X86Context& ctx, uint8_t* base, bool write) {
    uint32_t buffer = value_va.load();
    if (!buffer) return false;
    const uint32_t name = X86_MEM32(ctx.esp + 4);
    if (!name) return false;
    const auto* key = reinterpret_cast<const char*>(base + name);
    const auto* binding =
        std::find_if(std::begin(bindings), std::end(bindings), [&](const Binding& b) { return !std::strcmp(key, b.name); });
    if (binding == std::end(bindings)) return false;
    Control* control = binding->control;
    buffer += 4 * (binding - bindings);
    if (write) {
        const uint32_t value = X86_MEM32(ctx.esp + 8);
        if (value) {
            const int v = std::clamp(std::atoi(reinterpret_cast<const char*>(base + value)), 0, binding->max);
            if (control->current.exchange(v) != v) control->pending.store(v);
        }
    } else {
        std::snprintf(reinterpret_cast<char*>(base + buffer), 4, "%d", control->current.load());
        ctx.eax = buffer;
    }
    return true;
}

platform::PictureChanges platform::TakePictureChanges() {
    const int index = af.pending.exchange(-1), scale = shadows.pending.exchange(-1);
    return {ssao.pending.exchange(-1),  smaa.pending.exchange(-1),  index < 0 ? -1 : kAniso[index],
            scale < 0 ? -1 : scale + 1, soft.pending.exchange(-1),  resolution.pending.exchange(-1)};
}
void platform::SetPictureControls(const Quality& q) {
    ssao.load(q.ssao);
    smaa.load(q.smaa);
    af.load(std::lower_bound(std::begin(kAniso), std::end(kAniso), int(q.aniso)) - kAniso);
    shadows.load(q.shadow_scale - 1);
    soft.load(q.shadow_soft);
    resolution.load(int(q.handheld));
}
