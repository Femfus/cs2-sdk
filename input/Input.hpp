#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>

// One input layer (ROADMAP R6).
//
// Key and mouse state is recorded from the window messages (hkWndProc) and raw mouse
// input (hkGetRawInputData) as they arrive, instead of each feature polling
// GetAsyncKeyState. Polling only sees a key that is held at the moment of the poll, so a
// short tap between two polls was lost (seen in testing: the menu toggle missed 5 ms taps).
//
//   Input::Down(vk)          held right now, and CS2 has focus
//   Input::Edge e; e.Pressed(vk)   true once per press, never misses a tap
//
// Both are safe from any thread (render, game, main). Everything reads as "up" while
// another window has focus, so nothing fires while alt-tabbed.
namespace Input {

    inline std::atomic<uint8_t>  g_down[256]    = {};
    inline std::atomic<uint32_t> g_presses[256] = {};
    inline HWND                  g_hwnd         = nullptr;   // CS2 window, set when WndProc is hooked
    inline std::atomic<bool>     g_seenMessage{ false };     // the WndProc hook delivered a key/button message

    // CS2 is the foreground window. Before the WndProc hook knows the window (first
    // Present), any foreground window of this process counts, so INSERT typed into another
    // app can't eject during injection.
    inline bool Focused() {
        HWND fg = GetForegroundWindow();
        if (!fg) return false;
        if (g_hwnd) return fg == g_hwnd;
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        return pid == GetCurrentProcessId();
    }

    inline void Set(int vk, bool down) {
        if (vk <= 0 || vk > 255) return;
        uint8_t was = g_down[vk].exchange(down ? 1 : 0, std::memory_order_relaxed);
        if (down && !was) g_presses[vk].fetch_add(1, std::memory_order_relaxed);
    }

    // Focus lost: drop everything so no key stays "held" while the game is in the background.
    inline void ClearAll() {
        for (auto& d : g_down) d.store(0, std::memory_order_relaxed);
    }

    // Before the WndProc hook exists (or if it never sees a message) fall back to polling,
    // so input never goes dead. Only window messages end the fallback: raw mouse input
    // arrives before the WndProc hook exists, and ending polling on it left the keyboard
    // (INSERT included) dead until the first Present.
    inline bool Fallback() { return !g_seenMessage.load(std::memory_order_relaxed); }

    // Mouse buttons are also polled. CS2 (SDL3) reads the mouse through raw input, and an
    // app can register it so the legacy WM_*BUTTON* messages are suppressed; in testing the
    // messages did arrive, but polling held buttons costs nothing and keeps the aimbot key
    // working if a future build changes that.
    inline bool IsMouse(int vk) {
        return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
    }

    inline bool Down(int vk) {
        if (vk <= 0 || vk > 255) return false;
        bool async = (GetAsyncKeyState(vk) & 0x8000) != 0;
        if (Fallback()) return async && Focused();
        bool msg = g_down[vk].load(std::memory_order_relaxed) != 0;
        return (msg || (IsMouse(vk) && async)) && Focused();
    }

    // The game is showing its own cursor: console, chat, pause menu or buy menu is open and
    // keys are text or menu input, not hotkeys. In play CS2 hides the cursor and clips it
    // to a 1x1 rect (checked: hidden in play; shown with the console, chat and the esc menu).
    inline bool GameCursorShown() {
        CURSORINFO ci{ sizeof(ci) };
        return GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING);
    }

    inline uint32_t Presses(int vk) {
        return (vk > 0 && vk <= 255) ? g_presses[vk].load(std::memory_order_relaxed) : 0;
    }

    // Edge detector for one call site: `static Input::Edge e; if (e.Pressed(VK_HOME)) ...`
    // Counters start at 0 when the DLL loads, so `seen = 0` means every press since
    // injection counts, including one made before this call site first ran.
    struct Edge {
        uint32_t seen = 0;
        bool     lastPoll = false;    // only used in fallback mode
        bool Pressed(int vk) {
            if (Fallback() || IsMouse(vk)) {   // mouse: polled edge (see IsMouse)
                bool d = Down(vk);
                bool p = d && !lastPoll;
                lastPoll = d;
                return p;
            }
            uint32_t c = Presses(vk);
            if (c == seen) return false;
            seen = c;
            return Focused();
        }
    };

    // ---- feeders ----

    // From hkWndProc, before anything can swallow the message.
    inline void OnWndProc(UINT msg, WPARAM wp, LPARAM lp) {
        if ((msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST))
            g_seenMessage.store(true, std::memory_order_relaxed);
        switch (msg) {
        case WM_KEYDOWN: case WM_SYSKEYDOWN: {
            int vk = (int)wp;
            // the generic modifier codes also update their left/right versions
            if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) {
                bool ext = (lp >> 24) & 1;
                int lr = vk == VK_SHIFT ? (int)MapVirtualKeyA((lp >> 16) & 0xFF, MAPVK_VSC_TO_VK_EX)
                       : vk == VK_CONTROL ? (ext ? VK_RCONTROL : VK_LCONTROL)
                       : (ext ? VK_RMENU : VK_LMENU);
                Set(lr, true);
            }
            Set(vk, true);
            break;
        }
        case WM_KEYUP: case WM_SYSKEYUP: {
            int vk = (int)wp;
            if (vk == VK_SHIFT)   { Set(VK_LSHIFT, false); Set(VK_RSHIFT, false); }
            if (vk == VK_CONTROL) { Set(VK_LCONTROL, false); Set(VK_RCONTROL, false); }
            if (vk == VK_MENU)    { Set(VK_LMENU, false); Set(VK_RMENU, false); }
            Set(vk, false);
            break;
        }
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: Set(VK_LBUTTON, true);  break;
        case WM_LBUTTONUP:                          Set(VK_LBUTTON, false); break;
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: Set(VK_RBUTTON, true);  break;
        case WM_RBUTTONUP:                          Set(VK_RBUTTON, false); break;
        case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: Set(VK_MBUTTON, true);  break;
        case WM_MBUTTONUP:                          Set(VK_MBUTTON, false); break;
        case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK:
            Set(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2, true);  break;
        case WM_XBUTTONUP:
            Set(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2, false); break;
        case WM_KILLFOCUS:
            ClearAll(); break;
        case WM_ACTIVATEAPP:
            if (!wp) ClearAll();
            break;
        default: break;
        }
    }

    // From hkGetRawInputData. In relative mouse mode the game may read buttons from raw
    // input only, so mouse buttons are recorded here too (Set ignores repeats).
    inline void OnRawMouse(USHORT flags) {
        if (flags & RI_MOUSE_BUTTON_1_DOWN) Set(VK_LBUTTON, true);
        if (flags & RI_MOUSE_BUTTON_1_UP)   Set(VK_LBUTTON, false);
        if (flags & RI_MOUSE_BUTTON_2_DOWN) Set(VK_RBUTTON, true);
        if (flags & RI_MOUSE_BUTTON_2_UP)   Set(VK_RBUTTON, false);
        if (flags & RI_MOUSE_BUTTON_3_DOWN) Set(VK_MBUTTON, true);
        if (flags & RI_MOUSE_BUTTON_3_UP)   Set(VK_MBUTTON, false);
        if (flags & RI_MOUSE_BUTTON_4_DOWN) Set(VK_XBUTTON1, true);
        if (flags & RI_MOUSE_BUTTON_4_UP)   Set(VK_XBUTTON1, false);
        if (flags & RI_MOUSE_BUTTON_5_DOWN) Set(VK_XBUTTON2, true);
        if (flags & RI_MOUSE_BUTTON_5_UP)   Set(VK_XBUTTON2, false);
    }
}
