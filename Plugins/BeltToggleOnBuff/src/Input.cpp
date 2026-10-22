#include "Input.h"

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

bool Held(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

} // namespace

void KeyDown(int vk) { SendKey(vk, false); }
void KeyUp(int vk) { SendKey(vk, true); }
void MoveMouse(int x, int y) { SendMouse(x, y, 0); }
void LeftDown(int x, int y) { SendMouse(x, y, MOUSEEVENTF_LEFTDOWN); }
void LeftUp(int x, int y) { SendMouse(x, y, MOUSEEVENTF_LEFTUP); }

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

// ---- input blocker ----------------------------------------------------------
// Low-level hooks run on the installing thread (the overlay's render thread),
// which pumps messages every frame. The procedures only read one flag.
namespace {
HumanInputBlocker* g_active = nullptr;
}

bool HumanInputBlocker::Install() {
    if (Installed()) return true;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&HumanInputBlocker::MouseProc), &self);
    m_mouse = SetWindowsHookExW(WH_MOUSE_LL, &HumanInputBlocker::MouseProc, self, 0);
    m_keyboard = SetWindowsHookExW(WH_KEYBOARD_LL, &HumanInputBlocker::KeyboardProc, self, 0);
    if (Installed()) g_active = this;
    return Installed();
}

void HumanInputBlocker::Uninstall() {
    if (m_mouse) UnhookWindowsHookEx(m_mouse);
    if (m_keyboard) UnhookWindowsHookEx(m_keyboard);
    m_mouse = m_keyboard = nullptr;
    if (g_active == this) g_active = nullptr;
}

LRESULT CALLBACK HumanInputBlocker::MouseProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0 && g_active) {
        const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        if (info && (info->flags & LLMHF_INJECTED) == 0) return 1;
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK HumanInputBlocker::KeyboardProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0 && g_active) {
        const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (info && info->vkCode != VK_ESCAPE && (info->flags & LLKHF_INJECTED) == 0) return 1;
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

} // namespace BeltToggle::Input
