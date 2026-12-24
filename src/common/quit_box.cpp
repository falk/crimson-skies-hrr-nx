#include "quit_box.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <imgui.h>
#include <mutex>

#include "app/app.h"
#include "core/log.h"
#include "quit_box_logic.h"

namespace quit_box {

namespace {
// the window thread (keys), the render thread (buttons) and the game's threads (pads) all come here
std::mutex g_lock;
Logic g_logic;
bool g_closing = false;  // WM_CLOSE is on its way
bool g_was_open = false;

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// after anything that may have changed the box, with g_lock held; PostMessage doesn't wait
void Apply() {
    HWND window = static_cast<HWND>(app::Window());
    if (g_logic.open != g_was_open) {
        g_was_open = g_logic.open;
        PostMessageW(window, WM_NULL, 0, 0);  // kbm::Message shows or hides the cursor at the next message
    }
    if (g_logic.confirmed && !g_closing) {
        LOGR("quit box: quit to desktop");
        g_closing = PostMessageW(window, WM_CLOSE, 0, 0) != FALSE;
    }
}
}  // namespace

bool Open() {
    std::lock_guard lock(g_lock);
    return g_logic.open;
}

bool Message(void*, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    // letting go of Alt must not put a windowed game into its window menu, which would hold the next key back
    if (msg == WM_SYSCOMMAND && (wp & 0xFFF0) == SC_KEYMENU && !lp) {
        *result = 0;
        return true;
    }
    // with Alt still down the box's keys come as system keys; Alt + F4 stays Windows'
    if (msg != WM_KEYDOWN && !(msg == WM_SYSKEYDOWN && wp != VK_F4)) return false;
    bool first = !(lp & (1 << 30));  // not the key's auto-repeat
    std::lock_guard lock(g_lock);
    if (!g_logic.open) return false;
    if (first) {
        if (wp == VK_LEFT) g_logic.yes = true;
        else if (wp == VK_RIGHT) g_logic.yes = false;
        else if (wp == VK_RETURN) g_logic.Choose(g_logic.yes);
        else if (wp == 'Y') g_logic.Choose(true);
        else if (wp == VK_ESCAPE || wp == 'N') g_logic.Close();
    }
    Apply();
    *result = 0;
    return true;
}

void Pad(int port, input::Pad& pad) {
    std::lock_guard lock(g_lock);
    g_logic.Filter(port, pad, NowMs());
    Apply();
}

void Draw() {
    std::lock_guard lock(g_lock);
    bool keys = GetForegroundWindow() == static_cast<HWND>(app::Window()) && (GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
                (GetAsyncKeyState(VK_MENU) & 0x8000);
    g_logic.Keys(keys, NowMs());
    Apply();
    if (!g_logic.open) return;
    ImGuiIO& io = ImGui::GetIO();
    float scale = io.DisplaySize.y / 720.0f;
    if (scale < 1.0f) scale = 1.0f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(380 * scale, 0));
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##quit", nullptr, flags)) {
        ImGui::SetWindowFontScale(1.4f * scale);
        ImGui::TextUnformatted("Quit to desktop?");
        ImGui::SetWindowFontScale(scale);
        ImGui::TextWrapped("Progress since the last save is lost.");
        ImGui::Spacing();
        ImVec2 size((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f, 36 * scale);
        auto button = [&](const char* label, bool picked) {
            ImGui::PushStyleColor(ImGuiCol_Button, picked ? ImVec4(0.62f, 0.12f, 0.12f, 1.0f)
                                                          : ImVec4(0.25f, 0.25f, 0.25f, 1.0f));
            bool clicked = ImGui::Button(label, size);
            ImGui::PopStyleColor();
            return clicked;
        };
        bool yes = button("Yes (Y)", g_logic.yes);
        ImGui::SameLine();
        bool no = button("No (Esc)", !g_logic.yes);
        if (yes) g_logic.Choose(true);
        else if (no) g_logic.Close();
        Apply();
    }
    ImGui::End();
}

}  // namespace quit_box
