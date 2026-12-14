#pragma once
#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <MinHook.h>
#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_dx11.h>

#include "../debug/Debug.hpp"
#include "../debug/Profile.hpp"
#include "../menu/Menu.hpp"
#include "../features/ESP.hpp"
#include "../features/Glow.hpp"
#include "../features/Chams.hpp"
#include "../features/World.hpp"
#include "../features/WorldScene.hpp"
#include "../features/Aimbot.hpp"
#include "../features/Visuals.hpp"
#include "../features/Movement.hpp"
#include "../features/ThirdPerson.hpp"
#include "../features/ClanTag.hpp"
#include "../features/EntityCache.hpp"
#include "CreateMove.hpp"
#include "../input/Input.hpp"
#include "InFlight.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "../offsets/Runtime.hpp"
#include "../offsets/SchemaTable.hpp"
#include "../interfaces/Schema.hpp"
#include "../engine/Trace.hpp"
#include "../engine/Console.hpp"
#include "../engine/GameState.hpp"
#include "../features/AimPunch.hpp"
#include "../features/ShotLog.hpp"
#include "../features/HitFx.hpp"
#include "../features/PenCrosshair.hpp"
#include "../features/VelocityGraph.hpp"
#include "../features/Skins.hpp"
#include "../tests/Tests.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace Hooks {

    // ---- globals ----
    inline ID3D11Device*           g_pDevice          = nullptr;
    inline ID3D11DeviceContext*    g_pContext          = nullptr;
    inline ID3D11RenderTargetView* g_pRenderTargetView = nullptr;
    inline HWND                    g_hWnd              = nullptr;
    inline bool                    g_ImGuiInit         = false;
    inline uintptr_t               g_client_base       = 0;
    inline std::atomic<bool>&      g_unloading        = InFlight::g_unloading; // set by the eject thread
    inline volatile bool           g_cleanedUp         = false; // set once teardown is done (render or eject thread)
    inline bool                    g_wndProcRestored   = true;  // false: someone subclassed over us, DLL must stay
    inline bool                    g_wndProcInstalled  = false; // SetWindowLongPtrW really put hkWndProc in
    inline bool                    g_imguiAlive        = false; // teardown could not shut ImGui down yet
    inline IDXGISwapChain*         g_pSwapChain        = nullptr; // the one ImGui draws on (not AddRef'd)

    // Held by Present (our part of the frame), ResizeBuffers and teardown, so the eject
    // thread's fallback teardown can never run while a frame or a resize uses ImGui or the
    // RTV, and teardown runs exactly once (whoever gets the lock first and sees !g_cleanedUp).
    inline CRITICAL_SECTION        g_renderLock;
    inline bool                    g_renderLockInit    = false;
    struct RenderLock {
        RenderLock()  { EnterCriticalSection(&g_renderLock); }
        ~RenderLock() { LeaveCriticalSection(&g_renderLock); }
        RenderLock(const RenderLock&) = delete;
        RenderLock& operator=(const RenderLock&) = delete;
    };

    // WndProc calls currently inside ImGui code; teardown waits for 0 before DestroyContext.
    inline std::atomic<int>        g_wndInImGui{ 0 };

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

    // Real SDL window, cached from the game's own calls (never null once seen).
    // g_savedRel: what the game wants; read from SDL when the menu takes the mouse, then
    // kept current by the game's own calls. Default "in game" so a restore never freezes look.
    inline void* g_sdlWindow     = nullptr;
    inline bool  g_savedRel      = true;
    inline bool  g_menuMouseHeld = false;   // the menu took the mouse; it must be handed back

    bool __cdecl hkSetRelMouse(void* window, bool enabled) {
        InFlight::Guard inflight(InFlight::SetRelMouse);   // R7: unload waits for this hook to return
        if (window) g_sdlWindow = window;        // guaranteed-correct window handle
        // every call here is the game's (ours go through the trampoline), also while the menu
        // is open: ESC opens the pause menu (rel off) and closing our menu must keep that
        g_savedRel = enabled;
        GameState::SetGameRelMouse(enabled);      // off in a map = a game UI with a cursor is up
        if (Menu::g_open) enabled = false;        // keep the cursor free while the menu is up
        return oSetRelMouse(window, enabled);
    }
    bool __cdecl hkHideCursor() {
        InFlight::Guard inflight(InFlight::HideCursor);    // R7: unload waits for this hook to return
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
        g_menuMouseHeld = menuOpen;
        if (menuOpen) {
            if (pGetRel) g_savedRel = pGetRel(win);   // the real state, not just the last call we saw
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
        InFlight::Guard inflight(InFlight::RawInput);   // R7: unload waits for this hook to return
        UINT ret = oGetRawInputData(h, cmd, data, sz, hdr);
        // only a whole mouse packet is read or edited (ret = bytes copied, or -1 on error)
        bool mousePacket = data && cmd == RID_INPUT && ret != (UINT)-1 &&
                           ret >= sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE) &&
                           reinterpret_cast<RAWINPUT*>(data)->header.dwType == RIM_TYPEMOUSE;
        if (mousePacket)
            Input::OnRawMouse(reinterpret_cast<RAWINPUT*>(data)->data.mouse.usButtonFlags);  // before the menu swallows it
        if (Menu::g_open && mousePacket) {
            RAWINPUT* ri = reinterpret_cast<RAWINPUT*>(data);
            if (ri->header.dwType == RIM_TYPEMOUSE) {
                ri->data.mouse.lLastX = 0;
                ri->data.mouse.lLastY = 0;
                // swallow presses so the menu doesn't shoot, but keep releases so a button
                // held while opening the menu can't get stuck down in the game
                constexpr USHORT kUpFlags = RI_MOUSE_BUTTON_1_UP | RI_MOUSE_BUTTON_2_UP |
                    RI_MOUSE_BUTTON_3_UP | RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP;
                ri->data.mouse.usButtonFlags &= kUpFlags;
                ri->data.mouse.usButtonData = 0;
            }
        }
        return ret;
    }

    // ---- WndProc ----
    inline WNDPROC g_oWndProc = nullptr;

    // Messages ImGui must not lose (button / key releases, focus loss: else a slider or key
    // stays held) that came while the render thread held g_renderLock past WndProc's wait:
    // handed to ImGui, in order, by whoever takes the lock next (the next WndProc call or the
    // next frame). Caller of DrainLateMsgs holds g_renderLock and checked ImGui is alive.
    struct LateMsg { HWND h; UINT msg; WPARAM wp; LPARAM lp; };
    inline SRWLOCK g_lateLock = SRWLOCK_INIT;
    inline LateMsg g_late[32] = {};
    inline int     g_lateN = 0;
    inline bool KeepIfLate(UINT msg) {
        return msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP || msg == WM_XBUTTONUP ||
               msg == WM_KEYUP || msg == WM_SYSKEYUP || msg == WM_KILLFOCUS;
    }
    inline void QueueLateMsg(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        AcquireSRWLockExclusive(&g_lateLock);
        if (g_lateN < (int)(sizeof(g_late) / sizeof(g_late[0]))) g_late[g_lateN++] = { h, msg, wp, lp };
        ReleaseSRWLockExclusive(&g_lateLock);
    }
    inline void DrainLateMsgs() {
        LateMsg q[32]; int n = 0;
        AcquireSRWLockExclusive(&g_lateLock);
        n = g_lateN;
        for (int i = 0; i < n; ++i) q[i] = g_late[i];
        g_lateN = 0;
        ReleaseSRWLockExclusive(&g_lateLock);
        for (int i = 0; i < n; ++i) ImGui_ImplWin32_WndProcHandler(q[i].h, q[i].msg, q[i].wp, q[i].lp);
    }
    LRESULT WINAPI hkWndProc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp) {
        InFlight::Guard inflight(InFlight::WndProc);   // R7: unload waits for this hook to return
        Input::OnWndProc(msg, wp, lp);   // ROADMAP R6: record every key/button, even ones we swallow
        GameState::NoteWndThread();
        Console::Pump();                 // console lines queued off the game thread (main menu: no CreateMove)
        bool swallow = false;
        // Announce ImGui use before checking g_unloading (seq_cst on both sides): either
        // teardown sees the count and waits before DestroyContext, or this call sees
        // g_unloading and passes straight through. Not held across the game's WndProc,
        // which can sit in a modal loop (window drag) for as long as the user likes.
        g_wndInImGui.fetch_add(1);
        if (!g_unloading.load() && Menu::g_open) {
            // ImGui is not thread-safe: Present runs NewFrame / Render under g_renderLock, so
            // the handler and the io read take it too (recursive on the render thread). Only
            // a bounded try: teardown holds the lock while it waits for g_wndInImGui to drop,
            // and the render thread must never be able to stall the window thread for long.
            bool locked = TryEnterCriticalSection(&g_renderLock) != FALSE;
            for (ULONGLONG end = GetTickCount64() + 100; !locked && GetTickCount64() < end; )
                { Sleep(1); locked = TryEnterCriticalSection(&g_renderLock) != FALSE; }
            bool wantText = false;
            if (locked) {
                if (g_ImGuiInit && !g_cleanedUp && ImGui::GetCurrentContext()) {
                    DrainLateMsgs();   // releases that missed an earlier wait go first
                    ImGui_ImplWin32_WndProcHandler(hWnd, msg, wp, lp);
                    wantText = ImGui::GetIO().WantTextInput;
                }
                LeaveCriticalSection(&g_renderLock);
            }
            else if (KeepIfLate(msg)) QueueLateMsg(hWnd, msg, wp, lp);   // never drop a release: next lock holder hands it on
            // keep mouse input away from the game; let keyboard through so WASD still works
            if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL ||
                (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
                (msg >= WM_NCMOUSEMOVE && msg <= WM_NCXBUTTONDBLCLK)) swallow = true;
            // only block keys when actually typing in an ImGui field
            else if (wantText &&
                (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR ||
                 msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)) swallow = true;
        }
        g_wndInImGui.fetch_sub(1);
        if (swallow) return 0;
        // g_oWndProc is set before the hook goes in; DefWindowProc only as a last resort
        if (!g_oWndProc) return DefWindowProcW(hWnd, msg, wp, lp);
        return CallWindowProcW(g_oWndProc, hWnd, msg, wp, lp);
    }

    // ---- Present hook ----
    using tPresent = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
    inline tPresent oPresent = nullptr;

    // Runs on the render thread so nothing is torn down while a frame is using it.
    // Normally runs on the render thread (from Present); the eject thread runs it only when
    // no frame came for 2 s. Caller holds g_renderLock and checked !g_cleanedUp.
    inline void TeardownOnRenderThread() {
        Menu::g_open = false;
        // only hand the mouse back if the menu took it: otherwise the game's state is untouched
        if (g_menuMouseHeld) ApplyMenuMouseState(false);
        if (g_client_base && SchemaTable::GlowTrusted()) Glow::ClearAll(g_client_base);
        Chams::Stop();                               // the scene draw hook passes everything through
        World::Stop(g_client_base ? g_client_base : Offsets::ClientBase());   // post-processing volumes back to the map's exposure
        EntityCache::ClearSlots();                   // nothing may use the last frame's players now
        if (g_ImGuiInit) {
            if (g_wndProcInstalled) {
                // only unhook if we are still the window's WndProc; if something subclassed on
                // top of us it still calls hkWndProc, so the DLL has to stay loaded
                if (GetWindowLongPtrW(g_hWnd, GWLP_WNDPROC) == (LONG_PTR)hkWndProc)
                    SetWindowLongPtrW(g_hWnd, GWLP_WNDPROC, (LONG_PTR)g_oWndProc);
                else {
                    g_wndProcRestored = false;
                    Log::Error("unload: WndProc was subclassed over ours (now %p); leaving it in place",
                               (void*)GetWindowLongPtrW(g_hWnd, GWLP_WNDPROC));
                }
            }
            // a WndProc call that entered before g_unloading may still be inside ImGui
            bool wndIdle = false;
            for (int i = 0; i < 400; ++i) {
                if (g_wndInImGui.load() == 0) { wndIdle = true; break; }
                Sleep(5);
            }
            if (wndIdle) {
                ImGui_ImplDX11_Shutdown();
                ImGui_ImplWin32_Shutdown();
                ImGui::DestroyContext();
            } else {
                // retried in Shutdown once every hook call has returned
                g_imguiAlive = true;
                Log::Error("unload: WndProc still inside ImGui after 2 s; ImGui shutdown deferred");
            }
            g_ImGuiInit = false;
        }
        if (g_pRenderTargetView) { g_pRenderTargetView->Release(); g_pRenderTargetView = nullptr; }
        // GetDevice / GetImmediateContext each added a reference
        if (g_pContext) { g_pContext->Release(); g_pContext = nullptr; }
        if (g_pDevice)  { g_pDevice->Release();  g_pDevice  = nullptr; }
        g_cleanedUp = true;
    }

    inline int g_screenW = 0, g_screenH = 0;   // back-buffer size, kept current by hkResizeBuffers

    // Debug line for hit feedback / penetration crosshair / third-person zoom (once a second,
    // only while one of them is on). Counters the in-game tester checks.
    inline void LogVisuals() {
#if SDK_DEBUG_CONSOLE
        static ULONGLONG s_last = 0;
        ULONGLONG now = GetTickCount64();
        if (now - s_last < 1000) return;
        s_last = now;
        if (!(g_cfg.hitfx_marker || g_cfg.hitfx_numbers || g_cfg.pen_enabled || g_cfg.thirdperson_enabled)) return;
        float pAvg, pMax; long pN;
        PenCrosshair::TakeCost(pAvg, pMax, pN);
        Log::Info("visuals: hitfx spawned=%ld merged=%ld drawn=%ld live=%d last=%d@%d  |  pen=%s state=%s dmg=%d walls=%d runs=%ld cost avg=%.1fus max=%.1fus n=%ld  |  tp zoom=%.0f leaving=%d",
                  HitFx::g_spawned.load(), HitFx::g_merged.load(), HitFx::g_drawn.load(), HitFx::g_live.load(),
                  HitFx::g_lastDmg.load(), HitFx::g_lastSlot.load(),
                  !g_cfg.pen_enabled ? "off" : (Autowall::Ok() ? "on" : "UNAVAILABLE"),
                  PenCrosshair::kStateNames[PenCrosshair::g_state.load() & 3], PenCrosshair::g_dmg.load(),
                  PenCrosshair::g_walls.load(), PenCrosshair::g_runs.load(), pAvg, pMax, pN,
                  ThirdPerson::detail::g_zoom, (int)ThirdPerson::detail::g_leaving.load());
#endif
    }

    // Our part of a frame; hkPresent holds g_renderLock around it.
    inline void Frame(IDXGISwapChain* pSwapChain) {
        if (g_unloading) {
            if (!g_cleanedUp) TeardownOnRenderThread();   // once: the eject thread checks the same under the lock
            return;
        }
        // the hook sits in shared DXGI code: other swap chains (overlays, tools) pass through
        if (g_ImGuiInit && pSwapChain != g_pSwapChain) return;
        if (!g_ImGuiInit) {
            if (FAILED(pSwapChain->GetDevice(__uuidof(ID3D11Device), (void**)&g_pDevice)) || !g_pDevice) {
                g_pDevice = nullptr;   // not a D3D11 swap chain: wait for the game's
                return;
            }
            g_pDevice->GetImmediateContext(&g_pContext);
            g_pSwapChain = pSwapChain;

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
            Input::g_hwnd = g_hWnd;
            Console::g_wakeWnd = g_hWnd;   // Console::Queue wakes the window thread with WM_NULL
            // the old proc is read first: a message can reach hkWndProc as soon as it is in.
            // W functions: the A ones would mark the (Unicode, SDL3) window ANSI and turn
            // non-ANSI text typed into the game's chat / console into '?'.
            g_oWndProc = (WNDPROC)GetWindowLongPtrW(g_hWnd, GWLP_WNDPROC);
            SetLastError(0);
            WNDPROC prev = (WNDPROC)SetWindowLongPtrW(g_hWnd, GWLP_WNDPROC, (LONG_PTR)hkWndProc);
            if (prev || GetLastError() == 0) {
                if (prev) g_oWndProc = prev;
                g_wndProcInstalled = true;
            } else {
                Log::Error("SetWindowLongPtrW(GWLP_WNDPROC) failed: %lu (menu gets no input)", GetLastError());
            }

            g_screenW = (int)sd.BufferDesc.Width;
            g_screenH = (int)sd.BufferDesc.Height;
            g_ImGuiInit = true;
            Log::Ok("first Present: device=%p hwnd=%p size=%ux%u rtv=%p wndproc_hooked=%s",
                    (void*)g_pDevice, (void*)g_hWnd, sd.BufferDesc.Width, sd.BufferDesc.Height,
                    (void*)g_pRenderTargetView, g_wndProcInstalled ? "yes" : "NO");
        }

        // ---- run features ----
        // profiler zones (ROADMAP O1); "frame" first so it prints first: our total per Present
        PROFILE_ZONE_PTR(pzFrame,  "frame",  "render");
        PROFILE_ZONE_PTR(pzCache,  "cache",  "render");
        PROFILE_ZONE_PTR(pzDebug,  "debug",  "render");
        PROFILE_ZONE_PTR(pzAim,    "aimbot", "render");
        PROFILE_ZONE_PTR(pzGlow,   "glow",   "render");
        PROFILE_ZONE_PTR(pzEsp,    "esp",    "render");
        PROFILE_ZONE_PTR(pzHitFx,  "hitfx",  "render");
        PROFILE_ZONE_PTR(pzPen,    "pencross", "render");
        PROFILE_ZONE_PTR(pzVg,     "velgraph", "render");
        PROFILE_ZONE_PTR(pzWorld,  "world",  "render");
        PROFILE_ZONE_PTR(pzMenu,   "menu",   "render");
        PROFILE_ZONE_PTR(pzTestOv, "testoverlay", "render");
        PROFILE_ZONE_PTR(pzDraw,   "imgui",  "render");
        Profile::Scope frameScope(pzFrame);

        g_client_base = Offsets::ClientBase();
        GameState::NotePresentThread();
        GameState::Update();                         // main menu / loading / in a map (engine/GameState.hpp)
        AntiAim::SampleCamera(g_client_base);        // a sent fake angle in the camera now? (counted, tests)
        { Profile::Scope z(pzCache);
        EntityCache::Update(g_client_base); }        // the one entity-list walk per frame
        uintptr_t local_pawn = EntityCache::g_localPawn;
        Skeleton::Frame(local_pawn);                 // forget cached models when the map changes

        Matrix4x4 vm = g_client_base
            ? Read<Matrix4x4>(g_client_base + offsets::client::dwViewMatrix)
            : Matrix4x4{};

        // screen size: cached at init and on every resize (ROADMAP O8), not queried per frame
        int sw = g_screenW, sh = g_screenH;
        { Profile::Scope z(pzDebug); Debug::Tick(g_client_base, local_pawn, vm, sw, sh); LogVisuals(); }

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

        // aimbot runs per tick in CreateMove (ROADMAP R1); per frame only if that hook is missing
        if (!Menu::g_open && !CreateMove::g_installed && CreateMove::g_camWritable)
        { Profile::Scope z(pzAim); Aimbot::RunFrame(g_client_base, local_pawn); }

        // bhop (CreateMove): only while CS2 is focused and the menu is closed
        Movement::g_active = !Menu::g_open && GetForegroundWindow() == g_hWnd;

        // glow (each frame); clear once when switched off
        Profile::Scope glowScope(pzGlow);
        static bool s_prevGlow = false;
        static bool s_prevGlowTeam = false;
        static const bool s_glowOk = SchemaTable::GlowTrusted();   // never write through unverified offsets
        if (s_glowOk && g_cfg.glow_enabled) {
            // team glow switched off: clear everyone once, Run re-applies enemies this frame
            if (s_prevGlowTeam && !g_cfg.glow_team) Glow::ClearAll(g_client_base);
            Glow::Run(g_client_base, local_pawn);
        }
        else if (s_glowOk && s_prevGlow) Glow::ClearAll(g_client_base);
        s_prevGlow = g_cfg.glow_enabled;
        s_prevGlowTeam = g_cfg.glow_team;
        glowScope.End();

        Chams::Frame(g_client_base, local_pawn);    // player snapshot + settings for the scene draw hook
        { Profile::Scope z(pzWorld); World::Frame(g_client_base); WorldScene::Frame(); }   // exposure volumes + light settings for the light hook

        ClanTag::Tick();
        Tests::OnFrame();                            // test keys (F6 / F7) and tests/run.txt

        // ---- ImGui frame ----
        DrainLateMsgs();   // releases WndProc could not hand to ImGui (render lock busy)
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        { Profile::Scope z(pzEsp);  ESP::Run(g_client_base, local_pawn, vm, sw, sh); ESP::DrawHitboxes(vm, sw, sh); Visuals::AimFov(vm, sw, sh);
          Ragebot::DrawDebug([&](const Vector3& w, Vector2& o) { return W2S(w, o, vm, sw, sh); }, Draw::DL()); }
        { Profile::Scope z(pzHitFx); HitFx::Draw(vm, sw, sh); }
        { Profile::Scope z(pzPen);   PenCrosshair::Draw(sw, sh); }
        { Profile::Scope z(pzVg);    VelocityGraph::Draw(sw, sh); }
        { Profile::Scope z(pzTestOv); TestOverlay::Draw(vm, sw, sh); }   // test runner panel + shot markers (tests/Overlay.hpp)
        { Profile::Scope z(pzMenu); Menu::Render(); }

        {
            Profile::Scope z(pzDraw);
            ImGui::Render();
            if (g_pRenderTargetView) g_pContext->OMSetRenderTargets(1, &g_pRenderTargetView, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        }
        frameScope.End();   // the game's own Present is not ours to count
    }

    HRESULT WINAPI hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
        InFlight::Guard inflight(InFlight::Present);   // R7: unload waits for this hook to return
        { RenderLock renderLock; Frame(pSwapChain); }   // not held across the game's own Present
        return oPresent(pSwapChain, SyncInterval, Flags);
    }

    // ---- ResizeBuffers hook (handle fullscreen / resolution changes) ----
    using tResizeBuffers = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
    inline tResizeBuffers oResizeBuffers = nullptr;

    HRESULT WINAPI hkResizeBuffers(IDXGISwapChain* pSwapChain, UINT bc, UINT w, UINT h,
                                    DXGI_FORMAT fmt, UINT flags)
    {
        InFlight::Guard inflight(InFlight::ResizeBuffers);   // R7: unload waits for this hook to return
        RenderLock renderLock;   // teardown can't release the RTV / device halfway through
        // not initialised yet, or another swap chain: nothing of ours references its back buffer
        if (!g_pDevice || !g_pContext || pSwapChain != g_pSwapChain)
            return oResizeBuffers(pSwapChain, bc, w, h, fmt, flags);
        if (g_unloading) {
            // teardown not run yet: our RTV still holds back buffer 0, so drop it first
            g_pContext->OMSetRenderTargets(0, nullptr, nullptr);
            if (g_pRenderTargetView) { g_pRenderTargetView->Release(); g_pRenderTargetView = nullptr; }
            return oResizeBuffers(pSwapChain, bc, w, h, fmt, flags);
        }

        // unbind our RTV first, otherwise ResizeBuffers fails with DXGI_ERROR_INVALID_CALL
        g_pContext->OMSetRenderTargets(0, nullptr, nullptr);
        if (g_pRenderTargetView) { g_pRenderTargetView->Release(); g_pRenderTargetView = nullptr; }
        HRESULT hr = oResizeBuffers(pSwapChain, bc, w, h, fmt, flags);
        if (FAILED(hr)) { Log::Error("ResizeBuffers failed: 0x%08X", (unsigned)hr); return hr; }
        {   // w/h may be 0 ("use the window size"): ask the swap chain for the real size
            DXGI_SWAP_CHAIN_DESC sd; pSwapChain->GetDesc(&sd);
            g_screenW = (int)sd.BufferDesc.Width;
            g_screenH = (int)sd.BufferDesc.Height;
        }
        ID3D11Texture2D* pBackBuffer = nullptr;
        pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&pBackBuffer);
        if (pBackBuffer) {
            g_pDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_pRenderTargetView);
            pBackBuffer->Release();
        }
        return hr;
    }

    // ---- MinHook targets this file installs, checked before unhooking ----
    struct OurHook { void* target; void* detour; const char* name; };
    inline OurHook g_ourHooks[16] = {};
    inline int     g_ourHookN    = 0;
    inline void NoteHook(void* target, void* detour, const char* name) {
        if (target && g_ourHookN < (int)(sizeof(g_ourHooks) / sizeof(g_ourHooks[0])))
            g_ourHooks[g_ourHookN++] = { target, detour, name };
    }
    // Is MinHook's patch still the first thing at target? (jmp rel32 -> relay "jmp [rip+0]"
    // -> detour; or the hot-patch form, a short jmp back to that jmp.) If an overlay or
    // capture tool hooked the function after us, its trampoline holds a copy of our jmp:
    // unhooking would cut its hook off and the copy would jump into the freed DLL.
    inline bool PatchIsOurs(void* target, void* detour) {
        uintptr_t t = (uintptr_t)target;
        if (Read<uint8_t>(t) == 0xEB && Read<int8_t>(t + 1) == -7) t -= 5;
        if (Read<uint8_t>(t) != 0xE9) return false;
        uintptr_t relay = t + 5 + (intptr_t)Read<int32_t>(t + 1);
        return Read<uint16_t>(relay) == 0x25FF && Read<uint32_t>(relay + 2) == 0 &&
               Read<uintptr_t>(relay + 6) == (uintptr_t)detour;
    }

    // ---- Setup: create a temporary DX11 device to get the swap chain vtable ----
    inline bool Init() {
        if (!g_renderLockInit) { InitializeCriticalSection(&g_renderLock); g_renderLockInit = true; }
        // Resolve everything features read before any hook can run them.
        Offsets::Resolve();        // client.dll globals by signature (offsets/Runtime.hpp)
        Schema::Init();            // schema system, waits for client.dll's bindings
        SchemaTable::Apply();      // field offsets by class/field name
        Ragebot::Resolve();        // weapon / tick base / scope / immunity fields
        Skeleton::Init();          // CModel bone-name offsets, checked against the game's accessors
        Trace::Resolve();          // engine trace (camera collision + visibility)
        AimPunch::Resolve();       // recoil: the game's aim punch function (ragebot recoil compensation)
        ShotLog::Resolve();        // server hit counter (shot log / tests)
        Console::Resolve();        // client console commands (tests)
        GameState::Resolve();      // main menu / loading / in a map: engine IsInGame, signon, level name
        GameState::ResolveCvars(); // mp_teammates_are_enemies (FFA team checks), sv_airaccelerate / sv_air_max_wishspeed (strafer)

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

        auto cleanupTmp = [&] {
            pCtx->Release(); pDev->Release(); pSC->Release();
            DestroyWindow(hw); UnregisterClassA("tmp_dx11", wc.hInstance);
        };

        MH_STATUS st = MH_Initialize();
        if (st != MH_OK) {
            Log::Error("MH_Initialize: %s", MH_StatusToString(st));
            cleanupTmp(); return false;
        }
        st = MH_CreateHook(vtable[8],  &hkPresent,       reinterpret_cast<void**>(&oPresent));
        if (st != MH_OK) {
            // without Present nothing works (menu, ESP, teardown), so bail out
            Log::Error("hook Present: %s", MH_StatusToString(st));
            MH_Uninitialize(); cleanupTmp(); return false;
        }
        NoteHook(vtable[8], (void*)&hkPresent, "Present");
        st = MH_CreateHook(vtable[13], &hkResizeBuffers,  reinterpret_cast<void**>(&oResizeBuffers));
        if (st != MH_OK) Log::Error("hook ResizeBuffers: %s", MH_StatusToString(st));
        else NoteHook(vtable[13], (void*)&hkResizeBuffers, "ResizeBuffers");

        if (HMODULE sdl = GetModuleHandleA("SDL3.dll")) {
            pGetFocus   = (tGetFocus)GetProcAddress(sdl, "SDL_GetKeyboardFocus");
            pSetGrab    = (tSetGrab)GetProcAddress(sdl, "SDL_SetWindowMouseGrab");
            pShowCursor = (tCursorFn)GetProcAddress(sdl, "SDL_ShowCursor");
            pGetRel     = (tGetFlag)GetProcAddress(sdl, "SDL_GetWindowRelativeMouseMode");
            void* fRel = (void*)GetProcAddress(sdl, "SDL_SetWindowRelativeMouseMode");
            void* fHide = (void*)GetProcAddress(sdl, "SDL_HideCursor");
            Log::Info("SDL3.dll=%p  focus=%p grab=%p show=%p rel=%p hide=%p",
                      (void*)sdl, (void*)pGetFocus, (void*)pSetGrab, (void*)pShowCursor, fRel, fHide);
            if (fRel) {
                st = MH_CreateHook(fRel, &hkSetRelMouse, reinterpret_cast<void**>(&oSetRelMouse));
                if (st != MH_OK) Log::Error("hook SDL rel mouse: %s", MH_StatusToString(st));
                else NoteHook(fRel, (void*)&hkSetRelMouse, "SDL_SetWindowRelativeMouseMode");
            }
            if (fHide) {
                st = MH_CreateHook(fHide, &hkHideCursor, reinterpret_cast<void**>(&oHideCursor));
                if (st != MH_OK) Log::Error("hook SDL hide cursor: %s", MH_StatusToString(st));
                else NoteHook(fHide, (void*)&hkHideCursor, "SDL_HideCursor");
            }
        } else {
            Log::Warn("SDL3.dll not loaded: menu will not be able to release the mouse");
        }
        if (HMODULE u32 = GetModuleHandleA("user32.dll")) {
            if (void* f = (void*)GetProcAddress(u32, "GetRawInputData")) {
                st = MH_CreateHook(f, &hkGetRawInputData, reinterpret_cast<void**>(&oGetRawInputData));
                if (st != MH_OK) Log::Error("hook GetRawInputData: %s", MH_StatusToString(st));
                else { NoteHook(f, (void*)&hkGetRawInputData, "GetRawInputData"); Log::Info("GetRawInputData hooked @ %p", f); }
            }
        }
        // the camera back on the real view before each frame is set up from it (online the
        // game copies sent anti-aim / strafe angles into it after CreateMove)
        // (nothing once unloading; no camera write unless dwViewAngles is verified)
        ThirdPerson::g_beforeView = [] { if (!g_unloading && CreateMove::g_camWritable) AntiAim::RestoreCamera(g_client_base); };
        ThirdPerson::g_afterView  = [](const void* vs) { if (!g_unloading) AntiAim::SampleDrawn(vs); };
        if (!ThirdPerson::Install()) Log::Warn("third person unavailable");
        if (CreateMove::Install()) NoteHook(CreateMove::g_target, (void*)&CreateMove::hkCreateMove, "CreateMove");
        if (!Chams::Install()) Log::Warn("chams unavailable");
        if (!World::Install()) Log::Warn("world visuals unavailable");
        if (World::g_lightReady) NoteHook(World::detail::g_target, (void*)&World::detail::hkLight, "SceneLight");
        if (!WorldScene::Install()) Log::Warn("world colour / sky / smoke removal unavailable");
        if (WorldScene::g_aggReady)   NoteHook(WorldScene::detail::g_tAgg, (void*)&WorldScene::detail::hkAgg, "WorldAggregate");
        if (WorldScene::g_meshReady)  NoteHook(WorldScene::detail::g_tMesh, (void*)&WorldScene::detail::hkMesh, "WorldMesh");
        if (WorldScene::g_skyReady)   NoteHook(WorldScene::detail::g_tSky, (void*)&WorldScene::detail::hkSky, "WorldSky");
        if (WorldScene::g_smokeReady) NoteHook(WorldScene::detail::g_tSmoke, (void*)&WorldScene::detail::hkSmoke, "RenderSmoke");
        if (!Skins::Install()) Log::Warn("skins unavailable");
        else NoteHook(Skins::detail::g_target, (void*)&Skins::detail::hkFrameStageNotify, "FrameStageNotify");
        st = MH_EnableHook(MH_ALL_HOOKS);
        cleanupTmp();
        if (st != MH_OK) {
            Log::Error("MH_EnableHook: %s", MH_StatusToString(st));
            MH_Uninitialize(); return false;
        }
        return true;
    }

    // Called from the eject thread. Teardown that touches ImGui, the window or SDL is
    // handed to the render thread; this thread only waits and then removes the hooks.
    // Returns false if a hook was still running after the wait: the DLL must then stay loaded.
    inline bool Shutdown() {
        // Fake angles stop first, while CreateMove is still hooked: the last commands go
        // out with the real angles, so the camera is not left on fake ones after unhooking.
        // The camera only gets the real view back from RestoreView on the next command, so
        // wait (up to 2 s: the game may be paused or hitching) until no fake angle is pending.
        // The first 100 ms also let a call that read g_stop before it was set finish.
        // Online, prediction can copy a fake into the camera up to a round trip later
        // (AntiAim::RestoreView), so also until the last fake is 500 ms old.
        AntiAim::g_stop = true;
        Sleep(100);
        auto pending = []() {
            ULONGLONG lf = AntiAim::g_lastFakeMs.load();
            return *(volatile bool*)&AntiAim::g_fakeSent || (lf && GetTickCount64() - lf < 500);
        };
        for (int i = 0; i < 38 && pending(); ++i) Sleep(50);
        if (*(volatile bool*)&AntiAim::g_fakeSent)
            Log::Warn("unload: fake angles still pending after 2 s (no new command); the camera may keep them");
        WorldScene::BeginShutdown();   // world colour / smoke off; the sky hook puts the sky back while it still runs
        World::BeginShutdown();   // the light hook and Present put the world's colours back while they still run
        g_unloading = true;
        for (int i = 0; i < 40 && !g_cleanedUp; ++i) Sleep(50); // up to 2 s for a frame
        {
            RenderLock renderLock;   // waits out a frame or resize in progress; a late Present then sees g_cleanedUp
            if (!g_cleanedUp) {
                Log::Warn("no frame presented during unload; tearing down from the eject thread");
                TeardownOnRenderThread();
            }
        }
        ThirdPerson::Shutdown();
        for (int i = 0; i < g_ourHookN; ++i) {
            if (!PatchIsOurs(g_ourHooks[i].target, g_ourHooks[i].detour)) {
                Log::Error("unload: %s was hooked again on top of ours (overlay / capture tool?); staying loaded to avoid a crash",
                           g_ourHooks[i].name);
                return false;
            }
        }
        MH_STATUS dst = MH_DisableHook(MH_ALL_HOOKS);
        if (dst != MH_OK) {
            // some hook may still be patched in: freeing the DLL would leave a jump into nothing
            Log::Error("unload: MH_DisableHook: %s; staying loaded to avoid a crash", MH_StatusToString(dst));
            return false;
        }
        // no new call can enter a hook now; wait for the ones already inside (R7)
        bool idle = InFlight::WaitIdle(10000);
        if (!idle) {
            // MH_Uninitialize would free the trampolines a running call may still return
            // through, so leave everything in place and keep the DLL loaded.
            char busy[256]; InFlight::Busy(busy, sizeof(busy));
            Log::Error("unload: hook call(s) still running after 10 s (%s); staying loaded to avoid a crash", busy);
            return false;
        }
        World::FinishShutdown();   // lights the hook did not see again (out of view): put back directly
        WorldScene::FinishShutdown();   // sky objects the hook did not see again: put back directly
        if (!g_wndProcRestored) {
            Log::Error("unload: our WndProc is still in the window's chain; staying loaded to avoid a crash");
            return false;
        }
        if (g_imguiAlive) {
            // teardown timed out waiting for WndProc; every hook call has returned by now
            RenderLock renderLock;
            if (g_wndInImGui.load() != 0) {
                Log::Error("unload: WndProc still inside ImGui; staying loaded to avoid a crash");
                return false;
            }
            ImGui_ImplDX11_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            g_imguiAlive = false;
        }
        // tier0 would still call our logging listener ("truth on", engine/ServerLog.hpp) after
        // the DLL is gone: unregister it and wait until no thread is inside it
        if (!ServerLog::Shutdown()) {
            Log::Error("unload: the server-truth logging listener could not be removed; staying loaded to avoid a crash");
            return false;
        }
        MH_Uninitialize();
        if (g_renderLockInit) { DeleteCriticalSection(&g_renderLock); g_renderLockInit = false; }
        Log::Ok("unload: all hooks returned");
        return true;
    }
}
