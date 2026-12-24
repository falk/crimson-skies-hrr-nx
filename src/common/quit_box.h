// "Quit to desktop?" over the game: Ctrl + Alt held 3 s, or Back + Start held on a controller (issue #15; the
// game's menus have no quit option). Yes closes the window the same way Alt+F4 does.
#pragma once
#include <cstdint>

namespace input {
struct Pad;
}

namespace quit_box {

bool Open();
// GameInfo::message: while the box is open it takes Left, Right, Enter, Esc, Y and N
bool Message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);
// GameInfo::pad, after the keyboard, mouse and flight stick have added to the pad
void Pad(int port, input::Pad& pad);
// GameInfo::ui: watches Ctrl + Alt and draws it, inside the ImGui frame
void Draw();

}  // namespace quit_box
