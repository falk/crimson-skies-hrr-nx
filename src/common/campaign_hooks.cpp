// More than ten planes in the hangar.
//
// The game's carousel is written for ten planes. Ten instructions and two constants hold that number: loop limits, the size of
// the plane list, the angle of one step and the names of the menu entries. The hooks below redo each instruction with the
// current number of stands. With the option off they return at once. default.xbe is not changed, so switching the option does
// not translate the game again.
//
// The title update (xbe_merge.h) has its own versions of five of these functions at other addresses. Both are hooked.
//
// A save keeps the name of the selected plane. When that plane is not available, the game flies a Devastator, but its missions
// still ask for the plane by the old name and Gauntlet would not go on. So the name is read as the Devastator until the
// plane is available again. The save itself keeps the name, and what the player owns and upgraded.
#include "campaign_hooks.h"

#include <atomic>
#include <cstring>
#include <mutex>
#include <numbers>

#include "cheats.h"
#include "core/log.h"
#include "cpu/x86_context.h"
#include "file_tools.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace {

using file_tools::U32;

constexpr uint32_t kOwnStands = 10;
constexpr uint32_t kPlaneBytes = 32;  // one plane in the game's list

uint32_t g_stands = 0;  // 0: as on the disc
uint32_t g_planes = 0;  // one bit each
std::atomic<bool> g_better{false};  // the player's Devastator is upgraded

const campaign_hooks::Place kPlaces[] = {
    {0x1048B9, 0x36D189, {0x83, 0xFD, 0x0A}},                                // cmp ebp, 10
    {0x105AC5, 0x36D625, {0x83, 0xF8, 0x0B}},                                // cmp eax, 11
    {0x105D04, 0x36D864, {0xC7, 0x83, 0x58, 1, 0, 0, 0x0A, 0, 0, 0}},        // mov dword [ebx+158h], 10
    {0x1075CB, 0x36DE2B, {0x81, 0xFE, 0x40, 1, 0, 0}},                       // cmp esi, 320
    {0x107641, 0x36DEA1, {0x83, 0xFE, 0x0A}},                                // cmp esi, 10
    {0x108262, 0x108262, {0x6A, 0x03}},                                      // push 3
    {0x10985E, 0x36E03E, {0x83, 0xF8, 0x0A}},                                // cmp eax, 10
    {0x109871, 0x36E051, {0xB9, 0x0A, 0, 0, 0}},                             // mov ecx, 10
    {0x109E99, 0x109E99, {0x83, 0xF8, 0x0A}},                                // cmp eax, 10
    {0x109EA2, 0x109EA2, {0xB9, 0x0A, 0, 0, 0}},                             // mov ecx, 10
    {0x2C2EC0, 0x2C2EC0, {0, 0, 0x10, 0x42}},                                // 36.0f: degrees of one step
    {0x2C2F1C, 0x2C2F1C, {0x7C, 0xD9, 0x20, 0x3F}},                          // the same in radians
};
constexpr uint32_t kStepDegrees = 0x2C2EC0, kStepRadians = 0x2C2F1C;
constexpr uint32_t kUpdateCode = 0x34A000;  // where the merged program has the update's functions

// what cmp a, b leaves in the flags
void Compare(X86Context& ctx, uint32_t a, uint32_t b) {
    uint32_t r = a - b;
    ctx.cf = a < b;
    ctx.zf = r == 0;
    ctx.sf = r >> 31;
    ctx.of = ((a ^ b) & (a ^ r)) >> 31;
    ctx.pf = !__builtin_parity(r & 0xFF);
}

// the entries of the added planes, two each, in the order of the bits (campaign_build.h makes them)
const char* const kEntries[][2] = {{"AI_Fury_Cajun", "AI_Fury_Navajo"},
                                   {"PF_Firebrand", "PF_Firebrand_Upgrade"},
                                   {"PF_Hellhound", "PF_Hellhound_Upgrade"},
                                   {"PF_Vampire", "PF_Vampire_Upgrade"}};

}  // namespace

namespace campaign_hooks {

bool StartsWith(const uint8_t* s, const char* text) {
    for (; *text; s++, text++) {
        auto low = [](uint8_t c) { return c >= 'A' && c <= 'Z' ? uint8_t(c + 32) : c; };
        if (low(*s) != low(uint8_t(*text))) return false;
    }
    return true;
}
bool Is(const uint8_t* s, const char* text) { return StartsWith(s, text) && !s[std::strlen(text)]; }

bool Holds(const std::vector<uint8_t>& xbe, const Place& place, uint32_t& where) {
    uint32_t base = U32(xbe, 0x104), count = U32(xbe, 0x11C), table = U32(xbe, 0x120) - base;
    auto section = [&](uint32_t i) { return size_t(table) + i * 56; };
    where = place.disc;
    for (uint32_t i = 0; i < count && i < 64; i++)
        if (U32(xbe, section(i) + 4) == kUpdateCode) where = place.update;
    for (uint32_t i = 0; i < count && i < 64; i++) {
        uint32_t start = U32(xbe, section(i) + 4), raw = U32(xbe, section(i) + 12), size = U32(xbe, section(i) + 16);
        if (where < start || where - start >= size) continue;
        size_t at = size_t(raw) + (where - start);
        return at + place.bytes.size() <= xbe.size() && std::memcmp(xbe.data() + at, place.bytes.begin(), place.bytes.size()) == 0;
    }
    return false;
}

bool Fits(const std::vector<uint8_t>& xbe) {
    uint32_t where;
    for (const Place& p : kPlaces)
        if (!Holds(xbe, p, where)) {
            LOGE("campaign planes: the program at %08X is not as in the known versions of the game", where);
            return false;
        }
    return true;
}

void Set(uint32_t planes) {
    g_planes = planes;
    g_stands = planes ? kOwnStands + uint32_t(__builtin_popcount(planes)) : 0;
}

void Loaded() {
    if (!g_stands) return;
    const float degrees = 360.0f / float(g_stands), radians = float(2 * std::numbers::pi / g_stands);
    std::memcpy(kernel::HostPtr(kStepDegrees), &degrees, sizeof degrees);
    std::memcpy(kernel::HostPtr(kStepRadians), &radians, sizeof radians);
    LOGR("campaign planes: %u stands in the hangar", g_stands);
}

bool GetVar(X86Context& ctx, uint8_t* base) {
    uint32_t caller, name;
    std::memcpy(&caller, base + ctx.esp, 4);
    std::memcpy(&name, base + ctx.esp + 4, 4);
    if (!name || !ctx.eax || cheats::Manager(caller)) return false;
    if (!Is(base + name, "g_Player0Plane") && !Is(base + name, "g_LC_GauntletPlane")) return false;
    for (size_t i = 0; i < std::size(kEntries); i++) {
        if (g_planes >> i & 1) continue;
        for (const char* entry : kEntries[i]) {
            if (!Is(base + ctx.eax, entry)) continue;
            static std::once_flag once;
            static uint32_t answers = 0;
            std::call_once(once, [&] {
                static const char kPlain[] = "PF_Devastator", kUpgraded[] = "PF_Devastator_Upgrade";
                answers = mem::AllocSystem(64);
                if (!answers) return;
                std::memcpy(base + answers, kPlain, sizeof kPlain);
                std::memcpy(base + answers + 32, kUpgraded, sizeof kUpgraded);
                LOGR("campaign planes: the save's plane is %s, which is not in use: the Devastator is flown", entry);
            });
            if (!answers) return false;
            ctx.eax = answers + (g_better ? 32 : 0);
            return true;
        }
    }
    return false;
}

void SetVar(X86Context& ctx, uint8_t* base) {
    uint32_t name, value;
    std::memcpy(&name, base + ctx.esp + 4, 4);
    std::memcpy(&value, base + ctx.esp + 8, 4);
    if (name && value && Is(base + name, "g_PF_Devastator")) g_better = base[value] == '2';
}

}  // namespace campaign_hooks

// each after the instruction it is named for

// planes turned with the carousel, one a round: while ebp <= stands
void Planes_TurnLimit(X86Context& ctx, uint8_t*) {
    if (g_stands) Compare(ctx, ctx.ebp, g_stands);
}
// one stand on; past the last it is the first again: eax == stands + 1
void Planes_ScrollOn(X86Context& ctx, uint8_t*) {
    if (g_stands) Compare(ctx, ctx.eax, g_stands + 1);
}
// one stand back, before the first: the last
void Planes_ScrollBack(X86Context& ctx, uint8_t* base) {
    if (g_stands) std::memcpy(base + uint32_t(ctx.ebx + 0x158), &g_stands, sizeof g_stands);
}
// a plane put on each stand; esi counts the bytes of the list
void Planes_FillLimit(X86Context& ctx, uint8_t*) {
    if (g_stands) Compare(ctx, ctx.esi, g_stands * kPlaneBytes);
}
// the arms behind the front one raised: while esi <= stands
void Planes_ArmLimit(X86Context& ctx, uint8_t*) {
    if (g_stands) Compare(ctx, ctx.esi, g_stands);
}
// how many letters of "Arm" a menu entry's name must start with: 2 instead of 3. The game's own name table only has Arm0 to
// Arm9, so the added entries use other names from it: Arrow, ArtistUI and so on (kMenu in campaign_build.cpp)
void Planes_NameLetters(X86Context& ctx, uint8_t* base) {
    const uint32_t letters = 2;
    if (g_stands) std::memcpy(base + ctx.esp, &letters, sizeof letters);
}
// is there a free place in the plane list, and how many
void Planes_ListFull(X86Context& ctx, uint8_t*) {
    if (g_stands) Compare(ctx, ctx.eax, g_stands);
}
void Planes_ListRoom(X86Context& ctx, uint8_t*) {
    if (g_stands) ctx.ecx = g_stands;
}
