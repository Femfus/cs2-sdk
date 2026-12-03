#pragma once
#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <MinHook.h>
#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_dx11.h>

#include "../debug/Debug.hpp"
#include "../menu/Menu.hpp"
#include "../features/ESP.hpp"
#include "../features/Glow.hpp"
#include "../features/Aimbot.hpp"
#include "../features/Visuals.hpp"
#include "../features/Movement.hpp"
#include "../features/ThirdPerson.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace Hooks {

    // ---- globals ----
    inline ID3D11Device*           g_pDevice          = nullptr;
    inline ID3D11DeviceContext*    g_pContext          = nullptr;
    inline ID3D11RenderTargetView* g_pRenderTargetView = nullptr;
    inline HWND                    g_hWnd              = nullptr;
    inline bool                    g_ImGuiInit         = false;
    inline uintptr_t               g_client_base       = 0;

    // ---- SDL3 mouse control (CS2 reads the mouse through SDL relative mode) ----
    using tSetRelMouse = bool(__cdecl*)(void* window, bool enabled);
    using tSetGrab     = bool(__cdecl*)(void* window, bool grabbed);
    using tGetFocus    = void*(__cdecl*)();
    using tCursorFn    = bool(__cdecl*)();

    inline tSetRelMouse oSetRelMouse = nullptr; // trampoline (original)
    inline tCursorFn    oHideCursor  = nullptr; // trampoline (original)
    inline tSetGrab     pSetGrab     = nullptr;
    inline tGetFocus    pGetFocus    = nullptr;
    inline tCursorFn    pShowCursor  = nullptr;

    using tGetFlag = bool(__cdecl*)(void* window);
    inline tGetFlag  pGetRel     = nullptr;
    inline tGetFlag  pGetGrab    = nullptr;
    inline tCursorFn pCursorVis  = nullptr;

    // Real SDL window, cached from the game's own calls (never null once seen).
    // Default saved state to "in game" (relative on) so a restore can never freeze look.
    inline void* g_sdlWindow   = nullptr;
    inline bool  g_savedRel    = true;

    bool __cdecl hkSetRelMouse(void* window, bool enabled) {
        if (window) g_sdlWindow = window;        // guaranteed-correct window handle
        if (!Menu::g_open) g_savedRel = enabled;  // track what the game actually wants
        if (Menu::g_open) enabled = false;        // keep the cursor free while the menu is up
        return oSetRelMouse(window, enabled);
    }
    bool __cdecl hkHideCursor() {
        if (Menu::g_open) return true;            // ignore the game hiding the cursor while open
        return oHideCursor();
    }

    inline void* SdlWindow() {
        return g_sdlWindow ? g_sdlWindow : (pGetFocus ? pGetFocus() : nullptr);
    }

    // Release the mouse to the menu, or hand it straight back to the game.
    inline void ApplyMenuMouseState(bool menuOpen) {
        void* win = SdlWindow();
        if (!win) return;
        if (menuOpen) {
            if (oSetRelMouse) oSetRelMouse(win, false);
            if (pSetGrab)     pSetGrab(win, false);
            if (pShowCursor)  pShowCursor();
        } else {
            // restore what the game wants; default (true) can never leave look frozen
            if (oSetRelMouse) oSetRelMouse(win, g_savedRel);
            if (pSetGrab)     pSetGrab(win, g_savedRel);
            if (g_savedRel) { if (oHideCursor) oHideCursor(); }
            else            { if (pShowCursor) pShowCursor(); }
        }
    }

    // ---- Raw input (CS2 reads look through WM_INPUT; zero it while the menu is open) ----
    using tGetRawInputData = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
    inline tGetRawInputData oGetRawInputData = nullptr;

    UINT WINAPI hkGetRawInputData(HRAWINPUT h, UINT cmd, LPVOID data, PUINT sz, UINT hdr) {
        UINT ret = oGetRawInputData(h, cmd, data, sz, hdr);
        if (Menu::g_open && data && cmd == RID_INPUT) {
            RAWINPUT* ri = reinterpret_cast<RAWINPUT*>(data);
            if (ri->header.dwType == RIM_TYPEMOUSE) {
                ri->data.mouse.lLastX = 0;
                ri->data.mouse.lLastY = 0;
                ri->data.mouse.usButtonFlags = 0; // also swallow clicks so the menu doesn't shoot
            }
        }
        return ret;
    }

    // ---- WndProc ----
    inline WNDPROC g_oWndProc = nullptr;
    LRESULT WINAPI hkWndProc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (Menu::g_open) {
            ImGui_ImplWin32_WndProcHandler(hWnd, msg, wp, lp);
            // keep mouse input away from the game; let keyboard through so WASD still works
            if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL ||
                (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
                (msg >= WM_NCMOUSEMOVE && msg <= WM_NCXBUTTONDBLCLK)) return 0;
            // only block keys when actually typing in an ImGui field
            if (ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput &&
                (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR ||
                 msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)) return 0;
        }
        return CallWindowProcA(g_oWndProc, hWnd, msg, wp, lp);
    }

    // ---- Present hook ----
    using tPresent = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
    inline tPresent oPresent = nullptr;

    HRESULT WINAPI hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
        if (!g_ImGuiInit) {
            pSwapChain->GetDevice(__uuidof(ID3D11Device), (void**)&g_pDevice);
            g_pDevice->GetImmediateContext(&g_pContext);

            DXGI_SWAP_CHAIN_DESC sd;
            pSwapChain->GetDesc(&sd);
            g_hWnd = sd.OutputWindow;

            ID3D11Texture2D* pBackBuffer = nullptr;
            pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&pBackBuffer);
            if (pBackBuffer) {
                g_pDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_pRenderTargetView);
                pBackBuffer->Release();
            }

            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            io.IniFilename  = nullptr; // no imgui.ini spam

            Menu::ApplyTheme();

            ImGui_ImplWin32_Init(g_hWnd);
            ImGui_ImplDX11_Init(g_pDevice, g_pContext);

            // hook WndProc so ImGui gets keyboard/mouse
            g_oWndProc = (WNDPROC)SetWindowLongPtrA(g_hWnd, GWLP_WNDPROC, (LONG_PTR)hkWndProc);

            g_ImGuiInit = true;
            Log::Ok("first Present: device=%p hwnd=%p size=%ux%u rtv=%p wndproc_hooked=%s",
                    (void*)g_pDevice, (void*)g_hWnd, sd.BufferDesc.Width, sd.BufferDesc.Height,
                    (void*)g_pRenderTargetView, g_oWndProc ? "yes" : "NO");
        }

        // ---- run features ----
        g_client_base = GetModuleBase("client.dll");
        uintptr_t local_pawn = g_client_base
            ? Read<uintptr_t>(g_client_base + offsets::client::dwLocalPlayerPawn) : 0;

        Matrix4x4 vm = g_client_base
            ? Read<Matrix4x4>(g_client_base + offsets::client::dwViewMatrix)
            : Matrix4x4{};

        // get screen size from swap chain
        DXGI_SWAP_CHAIN_DESC sd; pSwapChain->GetDesc(&sd);
        int sw = (int)sd.BufferDesc.Width, sh = (int)sd.BufferDesc.Height;
        Debug::Tick(g_client_base, local_pawn, vm, sw, sh);

        // menu toggle: release / recapture the mouse on state change
        Menu::HandleToggle();
        ThirdPerson::Tick(Menu::g_open);
        static bool s_prevOpen = false;
        if (Menu::g_open != s_prevOpen) {
            s_prevOpen = Menu::g_open;
            ApplyMenuMouseState(Menu::g_open);
            Log::Info("menu %s  (sdl window=%p)  restore_rel=%d",
                      Menu::g_open ? "opened" : "closed", g_sdlWindow, g_savedRel);
        }
        ImGui::GetIO().MouseDrawCursor = Menu::g_open;

        // aimbot (before render); never while the menu has the mouse
        if (!Menu::g_open) Aimbot::Run(g_client_base, local_pawn);

        // bhop: only while CS2 is focused and the menu is closed
        Movement::Run(g_client_base, local_pawn,
                      !Menu::g_open && GetForegroundWindow() == g_hWnd);

        // glow (each frame); clear once when switched off
        static bool s_prevGlow = false;
        if (g_cfg.glow_enabled) Glow::Run(g_client_base, local_pawn);
        else if (s_prevGlow)    Glow::ClearAll(g_client_base);
        s_prevGlow = g_cfg.glow_enabled;

        // ---- ImGui frame ----
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        ESP::Run(g_client_base, local_pawn, vm, sw, sh);
        Visuals::AimFov(sw, sh);
        Menu::Render();

        ImGui::Render();
        g_pContext->OMSetRenderTargets(1, &g_pRenderTargetView, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        return oPresent(pSwapChain, SyncInterval, Flags);
    }

    // ---- ResizeBuffers hook (handle fullscreen / resolution changes) ----
    using tResizeBuffers = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
    inline tResizeBuffers oResizeBuffers = nullptr;

    HRESULT WINAPI hkResizeBuffers(IDXGISwapChain* pSwapChain, UINT bc, UINT w, UINT h,
                                    DXGI_FORMAT fmt, UINT flags)
    {
        if (g_pRenderTargetView) { g_pRenderTargetView->Release(); g_pRenderTargetView = nullptr; }
        HRESULT hr = oResizeBuffers(pSwapChain, bc, w, h, fmt, flags);
        ID3D11Texture2D* pBackBuffer = nullptr;
        pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&pBackBuffer);
        if (pBackBuffer) {
            g_pDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_pRenderTargetView);
            pBackBuffer->Release();
        }
        return hr;
    }

    // ---- Setup: create a temporary DX11 device to get the swap chain vtable ----
    inline bool Init() {
        WNDCLASSEXA wc = { sizeof(wc), 0, DefWindowProcA, 0, 0, GetModuleHandleA(nullptr),
                           nullptr, nullptr, nullptr, nullptr, "tmp_dx11", nullptr };
        RegisterClassExA(&wc);
        HWND hw = CreateWindowExA(0, "tmp_dx11", "", WS_OVERLAPPED, 0, 0, 100, 100,
                                   nullptr, nullptr, wc.hInstance, nullptr);

        DXGI_SWAP_CHAIN_DESC sd = {};
        sd.BufferCount              = 1;
        sd.BufferDesc.Format        = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferUsage              = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow             = hw;
        sd.SampleDesc.Count         = 1;
        sd.Windowed                 = TRUE;
        sd.SwapEffect               = DXGI_SWAP_EFFECT_DISCARD;

        IDXGISwapChain*    pSC  = nullptr;
        ID3D11Device*      pDev = nullptr;
        ID3D11DeviceContext* pCtx = nullptr;
        if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                nullptr, 0, D3D11_SDK_VERSION, &sd, &pSC, &pDev, nullptr, &pCtx)))
        {
            Log::Error("D3D11CreateDeviceAndSwapChain failed");
            DestroyWindow(hw); UnregisterClassA("tmp_dx11", wc.hInstance); return false;
        }

        void** vtable = *reinterpret_cast<void***>(pSC);
        // vtable[8] = Present,  vtable[13] = ResizeBuffers
        Log::Info("swapchain vtable=%p  Present=%p  ResizeBuffers=%p", (void*)vtable, vtable[8], vtable[13]);

        MH_STATUS st = MH_Initialize();
        if (st != MH_OK) Log::Error("MH_Initialize: %s", MH_StatusToString(st));
        st = MH_CreateHook(vtable[8],  &hkPresent,       reinterpret_cast<void**>(&oPresent));
        if (st != MH_OK) Log::Error("hook Present: %s", MH_StatusToString(st));
        st = MH_CreateHook(vtable[13], &hkResizeBuffers,  reinterpret_cast<void**>(&oResizeBuffers));
        if (st != MH_OK) Log::Error("hook ResizeBuffers: %s", MH_StatusToString(st));

        if (HMODULE sdl = GetModuleHandleA("SDL3.dll")) {
            pGetFocus   = (tGetFocus)GetProcAddress(sdl, "SDL_GetKeyboardFocus");
            pSetGrab    = (tSetGrab)GetProcAddress(sdl, "SDL_SetWindowMouseGrab");
            pShowCursor = (tCursorFn)GetProcAddress(sdl, "SDL_ShowCursor");
            pGetRel     = (tGetFlag)GetProcAddress(sdl, "SDL_GetWindowRelativeMouseMode");
            pGetGrab    = (tGetFlag)GetProcAddress(sdl, "SDL_GetWindowMouseGrab");
            pCursorVis  = (tCursorFn)GetProcAddress(sdl, "SDL_CursorVisible");
            void* fRel = (void*)GetProcAddress(sdl, "SDL_SetWindowRelativeMouseMode");
            void* fHide = (void*)GetProcAddress(sdl, "SDL_HideCursor");
            Log::Info("SDL3.dll=%p  focus=%p grab=%p show=%p rel=%p hide=%p",
                      (void*)sdl, (void*)pGetFocus, (void*)pSetGrab, (void*)pShowCursor, fRel, fHide);
            if (fRel) {
                st = MH_CreateHook(fRel, &hkSetRelMouse, reinterpret_cast<void**>(&oSetRelMouse));
                if (st != MH_OK) Log::Error("hook SDL rel mouse: %s", MH_StatusToString(st));
            }
            if (fHide) {
                st = MH_CreateHook(fHide, &hkHideCursor, reinterpret_cast<void**>(&oHideCursor));
                if (st != MH_OK) Log::Error("hook SDL hide cursor: %s", MH_StatusToString(st));
            }
        } else {
            Log::Warn("SDL3.dll not loaded: menu will not be able to release the mouse");
        }
        if (HMODULE u32 = GetModuleHandleA("user32.dll")) {
            if (void* f = (void*)GetProcAddress(u32, "GetRawInputData")) {
                st = MH_CreateHook(f, &hkGetRawInputData, reinterpret_cast<void**>(&oGetRawInputData));
                if (st != MH_OK) Log::Error("hook GetRawInputData: %s", MH_StatusToString(st));
                else Log::Info("GetRawInputData hooked @ %p", f);
            }
        }
        if (!ThirdPerson::Install()) Log::Warn("third person unavailable");
        st = MH_EnableHook(MH_ALL_HOOKS);
        if (st != MH_OK) Log::Error("MH_EnableHook: %s", MH_StatusToString(st));

        pCtx->Release(); pDev->Release(); pSC->Release();
        DestroyWindow(hw); UnregisterClassA("tmp_dx11", wc.hInstance);
        return true;
    }

    inline void Shutdown() {
        Menu::g_open = false;
        ApplyMenuMouseState(false);
        if (g_client_base) Glow::ClearAll(g_client_base);
        Movement::Release(g_client_base);   // never leave jump stuck down after eject
        ThirdPerson::Shutdown();
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
        if (g_ImGuiInit) {
            if (g_oWndProc) SetWindowLongPtrA(g_hWnd, GWLP_WNDPROC, (LONG_PTR)g_oWndProc);
            ImGui_ImplDX11_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
        }
        if (g_pRenderTargetView) g_pRenderTargetView->Release();
    }
}
