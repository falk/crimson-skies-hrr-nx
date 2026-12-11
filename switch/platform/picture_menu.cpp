// The USA pause menu is a compiled database in data.zip. Extend its guest copy during
// loading, before the game resolves offsets. The disc and the profile stay untouched.
#include <algorithm>
#include <atomic>
#include <cmath>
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
Control crt, grade, style;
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

constexpr char kCrt[] = "CRTStrength", kGrade[] = "FilmicGrade", kStyle[] = "CRTStyle";
// Space for the new controls, labels, choices and their strings.
constexpr uint32_t kExtra = 13 * sizeof(Row) + 89 * sizeof(Entry) + 768;

void AddControls(uint8_t* db, uint32_t* header) {
    Group groups[5];
    Row rows[51];
    Entry fields[279];
    std::memcpy(groups, db + header[4], sizeof(groups));
    std::memcpy(rows, db + header[5], 38 * sizeof(Row));
    std::memcpy(fields, db + header[6], 190 * sizeof(Entry));
    if (rows[0].key != 0xf492 || rows[3].key != 0xe6a7 || rows[3].first != 81 ||
        rows[4].key != 0xe694 || rows[4].first != 15 || rows[9].first != 114 ||
        rows[21].key != 0xe6b4 || fields[168].key != 0xe403) return;

    uint32_t end = header[3];
    auto add = [&](const char* text) {
        uint32_t offset = end;
        size_t len = std::strlen(text) + 1;
        std::memcpy(db + end, text, len);
        end += len;
        return offset;
    };
    // Make room for eight rows between the title and the Save footer.
    auto position = [&](int widget, int chooser, int y) {
        char pos[16];
        std::snprintf(pos, sizeof(pos), "61 %d", y);
        fields[widget].value = add(pos);
        std::snprintf(pos, sizeof(pos), "242 %d", y);
        fields[chooser].value = add(pos);
    };
    position(100, 25, 118);  // Vibration
    position(103, 40, 153);  // Controls
    position(106, 58, 188);  // Voice
    position(109, 76, 223);  // Effects
    position(112, 94, 258);  // Music

    // ConfigNames.bin IDs count down from 0xffff. Reuse names from other
    // screens. All references are local to the pause settings resource.
    const auto styleName = add("SettingsMusicChooser");
    const auto crtName = add("SettingsSpeakerChooser");
    const auto gradeName = add("SettingsVibrationChooser");
    fields[87].value = styleName;   // Music down
    fields[22].value = gradeName;   // Vibration up

    auto slider = [&](int first, uint32_t up, uint32_t down, const char* pos, const char* var) {
        Entry* dst = fields + first;
        std::copy_n(fields + 81, 18, dst);
        dst[1].value = 5;
        dst[6].value = down;
        dst[7].value = up;
        dst[13].value = add(pos);
        dst[17].value = add(var);
    };
    slider(190, styleName, gradeName, "242 328", kCrt);
    slider(208, crtName, fields[3].value, "242 363", kGrade);

    fields[168].value = add("CRT Strength");
    auto label = [&](int first, const char* name, const char* pos, const char* title) {
        std::copy_n(fields + 114, 3, fields + first);
        fields[first].value = add(name);
        fields[first + 1].value = add(pos);
        std::copy_n(fields + 167, 3, fields + first + 3);
        fields[first + 4].value = add(title);
    };
    label(226, "SettingsSpeakerText", "61 363", "Color Grade");
    label(232, "SettingsControlText", "61 293", "CRT Filter");

    // Reuse Vibration's two-choice selector.
    Entry* spin = fields + 238;
    std::copy_n(fields + 15, 15, spin);
    spin[4].value = add("112 1");
    spin[6].value = crtName;
    spin[7].value = fields[8].value;
    spin[8].value = add(kStyle);
    spin[10].value = add("242 293");

    // Keep each group's rows sorted by descending ID for the game's lookup.
    int count = 38;
    auto insert = [&](int group, Row row) {
        auto& g = groups[group];
        int i = g.first;
        while (i < g.first + g.count && rows[i].key > row.key) ++i;
        std::move_backward(rows + i, rows + count, rows + count + 1);
        rows[i] = row;
        ++count;
        ++g.count;
        for (auto& other : groups) if (other.first > g.first) ++other.first;
    };
    insert(0, {0xe69b, 190, 18, 0});
    insert(0, {0xe696, 208, 18, 0});
    insert(4, {0xe687, 226, 3, 0});
    insert(2, {0xe69a, 229, 3, 0});

    insert(4, {0xe68d, 232, 3, 0});
    insert(2, {0xe6b6, 235, 3, 0});
    insert(0, {0xe6a9, 238, 15, 0});

    // Each choice has a group plus a highlighted and a normal text row.
    constexpr uint16_t ids[] = {0xf8fd, 0xf8f9};
    constexpr const char* titles[] = {"Off", "Phosphor"};
    for (int i = 0; i < 2; ++i) {
        auto name = [&](const char* suffix) {
            char text[32];
            std::snprintf(text, sizeof(text), "Difficulty%d_%s", i, suffix);
            return add(text);
        };
        spin[i].value = name("Group");
        const uint16_t first = 253 + i * 10;
        std::copy_n(fields + 178, 2, fields + first);
        fields[first].value = name("High");
        fields[first + 1].value = name("Normal");
        std::copy_n(fields + 134, 8, fields + first + 2);
        fields[first + 4].value = fields[first + 8].value = add(titles[i]);
        insert(1, {ids[i], first, 2, 0});
        insert(2, {uint16_t(ids[i] - 1), uint16_t(first + 2), 4, 0});
        insert(2, {uint16_t(ids[i] - 2), uint16_t(first + 6), 4, 0});
    }

    std::move_backward(fields + 15, fields + 273, fields + 279);
    fields[15] = {0xf810, 4, styleName};
    fields[16] = {0xf80e, 4, crtName};
    fields[17] = {0xf80c, 4, gradeName};
    fields[18] = {0xf7e9, 4, add("SettingsWidgetControl")};
    fields[19] = {0xf7e8, 4, add("SettingsWidgetDifficulty")};
    fields[20] = {0xf7e7, 4, add("SettingsWidgetSpeaker")};
    std::sort(fields, fields + 21, [](Entry a, Entry b) { return a.key > b.key; });
    rows[0].count = 21;
    for (int i = 1; i < count; ++i) rows[i].first += 6;
    if (end + sizeof(groups) + sizeof(rows) + sizeof(fields) > header[2] + kExtra) return;
    header[3] = header[4] = end;
    header[5] = end + sizeof(groups);
    header[6] = header[5] + sizeof(rows);
    header[2] = header[6] + sizeof(fields);
    header[9] = count;
    header[10] = 279;
    std::memcpy(db + header[4], groups, sizeof(groups));
    std::memcpy(db + header[5], rows, sizeof(rows));
    std::memcpy(db + header[6], fields, sizeof(fields));
    LOGI("settings: picture controls added");
}
}  // namespace

void Switch_MenuSize(X86Context& ctx, uint8_t* base) {
    if (!std::memcmp(base + ctx.esp + 8, kHeader, sizeof(kHeader))) ctx.edx += kExtra;
}

void Switch_MenuLoaded(X86Context& ctx, uint8_t* base) {
    uint32_t h[11];
    std::memcpy(h, base + ctx.esp + 8, sizeof(h));
    if (std::memcmp(h, kHeader, sizeof(h))) return;
    if (!value_va) value_va = mem::AllocSystem(12);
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
    Control* control;
    if (!std::strcmp(key, kCrt)) control = &crt;
    else if (!std::strcmp(key, kGrade)) {
        control = &grade;
        buffer += 4;
    } else if (!std::strcmp(key, kStyle)) {
        control = &style;
        buffer += 8;
    } else return false;
    if (write) {
        const uint32_t value = X86_MEM32(ctx.esp + 8);
        if (value) {
            const int v = std::clamp(std::atoi(reinterpret_cast<const char*>(base + value)), 0, control == &style ? 1 : 100);
            if (control->current.exchange(v) != v) control->pending.store(v);
        }
    } else {
        std::snprintf(reinterpret_cast<char*>(base + buffer), 4, "%d", control->current.load());
        ctx.eax = buffer;
    }
    return true;
}

platform::PictureChanges platform::TakePictureChanges() {
    return {crt.pending.exchange(-1), grade.pending.exchange(-1), style.pending.exchange(-1)};
}
void platform::SetPictureSliders(const Quality& q) {
    crt.load(int(std::lround(q.crt_strength * 100)));
    grade.load(int(std::lround(q.filmic_grade * 100)));
    style.load(q.crt_style);
}
float platform::CrtStrength() { return style.current.load() ? crt.current.load() / 100.0f : 0.0f; }
float platform::FilmicGrade() { return grade.current.load() / 100.0f; }
