// Game input for the belt sequence. Everything goes through SendInput (the
// game ignores posted window messages); mouse events carry absolute
// coordinates so a click lands where it was aimed even if the cursor moved.
#pragma once

#include <Windows.h>

namespace BeltToggle::Input {

void KeyDown(int vk);
void KeyUp(int vk);

// Absolute move / button events at screen coordinates (multi-monitor safe).
void MoveMouse(int screenX, int screenY);
void LeftDown(int screenX, int screenY);
void LeftUp(int screenX, int screenY);

// Key-up for every key and mouse button that is physically held right now, so
// a held Shift, movement key or move click cannot change what the sequence
// does. Keys that are not down are left alone.
void ReleaseHeldModifiersAndButtons();

// Blocks the player's own (non-injected) mouse and keyboard input while
// active. Esc always passes so a running sequence can be cancelled.
class HumanInputBlocker {
public:
    ~HumanInputBlocker() { Uninstall(); }
    bool Install();
    void Uninstall();
    bool Installed() const { return m_mouse != nullptr || m_keyboard != nullptr; }

private:
    static LRESULT CALLBACK MouseProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK KeyboardProc(int code, WPARAM wParam, LPARAM lParam);
    HHOOK m_mouse = nullptr;
    HHOOK m_keyboard = nullptr;
};

} // namespace BeltToggle::Input
