#include "Input.h"

#include "SequenceRules.h"

#include <atomic>
#include <chrono>
#include <system_error>
#include <vector>

namespace BeltToggle::Input {
namespace {

bool IsExtendedKey(int vk) {
    switch (vk) {
        case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_DIVIDE: case VK_NUMLOCK:
        case VK_RCONTROL: case VK_RMENU: case VK_LWIN: case VK_RWIN: case VK_APPS:
            return true;
        default:
            return false;
    }
}

void SendKey(int vk, bool up) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = static_cast<WORD>(vk);
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0u) | (IsExtendedKey(vk) ? KEYEVENTF_EXTENDEDKEY : 0u);
    SendInput(1, &in, sizeof(INPUT));
}

void SendMouse(int x, int y, DWORD buttonFlags) {
    int vsX = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vsY = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vsW = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vsH = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vsW <= 1) { vsX = 0; vsW = GetSystemMetrics(SM_CXSCREEN); }
    if (vsH <= 1) { vsY = 0; vsH = GetSystemMetrics(SM_CYSCREEN); }
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = static_cast<LONG>((static_cast<double>(x - vsX) * 65535.0) / (vsW > 1 ? vsW - 1 : 1));
    in.mi.dy = static_cast<LONG>((static_cast<double>(y - vsY) * 65535.0) / (vsH > 1 ? vsH - 1 : 1));
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | buttonFlags;
    SendInput(1, &in, sizeof(INPUT));
}

// The left button up where the cursor is, without moving it.
void SendLeftUpInPlace() {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(1, &in, sizeof(INPUT));
}

bool Held(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

void MoveMouse(int x, int y) { SendMouse(x, y, 0); }

void ReleaseHeldModifiersAndButtons() {
    std::vector<INPUT> inputs;
    for (int vk = 0x08; vk <= 0xFE; ++vk) {
        // Generic Shift/Ctrl/Alt are covered by their left/right codes.
        if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || !Held(vk)) continue;
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = static_cast<WORD>(vk);
        in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC));
        in.ki.dwFlags = KEYEVENTF_KEYUP | (IsExtendedKey(vk) ? KEYEVENTF_EXTENDEDKEY : 0u);
        inputs.push_back(in);
    }
    const struct { int vk; DWORD flag; DWORD data; } buttons[] = {
        { VK_LBUTTON, MOUSEEVENTF_LEFTUP, 0 }, { VK_RBUTTON, MOUSEEVENTF_RIGHTUP, 0 },
        { VK_MBUTTON, MOUSEEVENTF_MIDDLEUP, 0 }, { VK_XBUTTON1, MOUSEEVENTF_XUP, XBUTTON1 },
        { VK_XBUTTON2, MOUSEEVENTF_XUP, XBUTTON2 },
    };
    for (const auto& b : buttons) {
        if (!Held(b.vk)) continue;
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = b.flag;
        in.mi.mouseData = b.data;
        inputs.push_back(in);
    }
    if (!inputs.empty()) SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

// Shared by the plugin (the overlay's thread) and the guard's thread.
struct SequenceGuard::State {
    std::atomic<bool> blocking{ false };
    std::atomic<bool> expired{ false };
    std::atomic<int64_t> deadlineMs{ 0 };
    std::atomic<int> heldKey{ 0 };       // 0: none
    std::atomic<bool> heldLeft{ false };
    HANDLE stop = nullptr;    // set by Finish
    HANDLE ready = nullptr;   // set once the hooks are in place

    ~State() {
        if (stop) CloseHandle(stop);
        if (ready) CloseHandle(ready);
    }

    // Each press is released once, by whoever comes first.
    void ReleaseHeld() {
        if (const int vk = heldKey.exchange(0)) SendKey(vk, true);
        if (heldLeft.exchange(false)) SendLeftUpInPlace();
    }
};

namespace {
// The longest Start waits for the hooks (the overlay's thread stands still meanwhile).
constexpr DWORD kHooksReadyMs = 50;
}

// The hooks run on the guard's own thread: each guard sees its own state.
static thread_local const std::atomic<bool>* t_blocking = nullptr;
static thread_local const std::atomic<int64_t>* t_deadlineMs = nullptr;

void SequenceGuard::Start(bool blockPlayerInput) {
    Shutdown();   // the previous sequence's thread was told to end, or ran out of its deadline
    m_state = std::make_shared<State>();
    m_state->blocking.store(blockPlayerInput);
    Beat();
    m_state->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_state->ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_state->stop || !m_state->ready) return;
    try {
        m_thread = std::thread(&SequenceGuard::Run, m_state, blockPlayerInput);
    } catch (const std::system_error&) {
        return;
    }
    if (blockPlayerInput) WaitForSingleObject(m_state->ready, kHooksReadyMs);
}

void SequenceGuard::Beat() {
    if (m_state) m_state->deadlineMs.store(NowMs() + kGuardDeadlineMs);
}

bool SequenceGuard::Expired() const { return m_state && m_state->expired.load(); }

void SequenceGuard::Finish() {
    if (!m_state) return;
    m_state->blocking.store(false);
    if (m_state->stop) SetEvent(m_state->stop);
}

void SequenceGuard::Shutdown() {
    Finish();
    if (m_thread.joinable()) m_thread.join();
}

// The press is recorded after it was sent and the deadline looked at after that: whichever of the
// two threads comes last sees the other's half, so a press sent while the deadline ran out is
// released too.
void SequenceGuard::PressKey(int vk) {
    if (!m_state) return;
    SendKey(vk, false);
    m_state->heldKey.store(vk);
    if (m_state->expired.load()) m_state->ReleaseHeld();
}

void SequenceGuard::ReleaseKey() {
    if (!m_state) return;
    if (const int vk = m_state->heldKey.exchange(0)) SendKey(vk, true);
}

void SequenceGuard::PressLeft(int x, int y) {
    if (!m_state) return;
    SendMouse(x, y, MOUSEEVENTF_LEFTDOWN);
    m_state->heldLeft.store(true);
    if (m_state->expired.load()) m_state->ReleaseHeld();
}

void SequenceGuard::ReleaseLeft(int x, int y) {
    if (m_state && m_state->heldLeft.exchange(false)) SendMouse(x, y, MOUSEEVENTF_LEFTUP);
}

void SequenceGuard::ReleaseHeld() {
    if (m_state) m_state->ReleaseHeld();
}

void SequenceGuard::Run(std::shared_ptr<State> state, bool blockPlayerInput) {
    HHOOK mouse = nullptr, keyboard = nullptr;
    if (blockPlayerInput) {
        t_blocking = &state->blocking;
        t_deadlineMs = &state->deadlineMs;
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&SequenceGuard::MouseProc), &self);
        mouse = SetWindowsHookExW(WH_MOUSE_LL, &SequenceGuard::MouseProc, self, 0);
        keyboard = SetWindowsHookExW(WH_KEYBOARD_LL, &SequenceGuard::KeyboardProc, self, 0);
    }
    SetEvent(state->ready);
    for (;;) {
        const int64_t left = state->deadlineMs.load() - NowMs();
        if (left <= 0) {
            state->expired.store(true);
            break;
        }
        const DWORD r = MsgWaitForMultipleObjects(1, &state->stop, FALSE, static_cast<DWORD>(left), QS_ALLINPUT);
        if (r == WAIT_OBJECT_0 || r == WAIT_FAILED) break;
        // The hook procedures are called from here.
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    if (mouse) UnhookWindowsHookEx(mouse);
    if (keyboard) UnhookWindowsHookEx(keyboard);
    if (state->expired.load()) state->ReleaseHeld();
}

LRESULT CALLBACK SequenceGuard::MouseProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0 && t_blocking) {
        const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        if (info && SwallowsInput(t_blocking->load(), t_deadlineMs->load(), NowMs(), (info->flags & LLMHF_INJECTED) != 0, false))
            return 1;
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK SequenceGuard::KeyboardProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0 && t_blocking) {
        const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (info && SwallowsInput(t_blocking->load(), t_deadlineMs->load(), NowMs(), (info->flags & LLKHF_INJECTED) != 0,
                                  info->vkCode == VK_ESCAPE))
            return 1;
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

} // namespace BeltToggle::Input
