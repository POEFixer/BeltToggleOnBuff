// Game input for the belt sequence. Everything goes through SendInput (the
// game ignores posted window messages); mouse events carry absolute
// coordinates so a click lands where it was aimed even if the cursor moved.
#pragma once

#include <Windows.h>

#include <memory>
#include <thread>

namespace BeltToggle::Input {

// Absolute move at screen coordinates (multi-monitor safe).
void MoveMouse(int screenX, int screenY);

// Key-up for every key and mouse button that is physically held right now, so
// a held Shift, movement key or move click cannot change what the sequence
// does. Keys that are not down are left alone.
void ReleaseHeldModifiersAndButtons();

// The sequence's own key and button presses, and a dead-man switch beside them:
// a short-lived thread per sequence that can block the player's own
// (non-injected) mouse and keyboard, Esc excepted. The overlay's thread calls
// Beat() on every pass while the sequence runs. When it has not for
// kGuardDeadlineMs (a frame stuck in the graphics driver, a plugin paused by the
// host), the player's input passes at once and what the sequence holds down is
// released. The hooks live on that thread, never on the overlay's: Windows makes
// every input event of the PC wait for the thread a low-level hook was set on.
class SequenceGuard {
public:
    SequenceGuard() = default;
    ~SequenceGuard() { Shutdown(); }
    SequenceGuard(const SequenceGuard&) = delete;
    SequenceGuard& operator=(const SequenceGuard&) = delete;

    // Starts guarding a sequence. With blockPlayerInput it waits for the hooks, at most
    // kHooksReadyMs (Input.cpp); without a thread or hooks the sequence runs unblocked.
    void Start(bool blockPlayerInput);
    void Beat();
    // The deadline ran out since Start: the player has had the input since.
    bool Expired() const;
    // The player's input passes at once. Never waits: the thread ends by itself.
    void Finish();
    // Finish, and wait until the thread has ended (before the DLL can unload).
    void Shutdown();

    void PressKey(int vk);
    void ReleaseKey();
    void PressLeft(int screenX, int screenY);
    void ReleaseLeft(int screenX, int screenY);
    // Releases whatever is still held, where the cursor is.
    void ReleaseHeld();

private:
    struct State;
    static void Run(std::shared_ptr<State> state, bool blockPlayerInput);
    static LRESULT CALLBACK MouseProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK KeyboardProc(int code, WPARAM wParam, LPARAM lParam);

    std::shared_ptr<State> m_state;   // of the latest sequence; shared with its thread
    std::thread m_thread;
};

} // namespace BeltToggle::Input
