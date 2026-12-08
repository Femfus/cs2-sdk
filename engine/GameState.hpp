#pragma once
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"

// Where the game is: main menu, loading a map, in a map. Readable from any thread (atomics,
// the map name under a short SRW lock).
//
// Fed by:
//   - Update(): the render thread (Present, hooks/Hooks.hpp Frame), at most every 100 ms; it
//     reads the engine and works out the state. Present runs at the main menu too.
//   - OnTick(): CreateMove (game thread), every call: the last tick time and whether the
//     local controller exists.
//   - SetGameRelMouse(): hkSetRelMouse, what the game wants the mouse to be (relative = it
//     looks with the mouse; off = a game UI with a cursor is up).
//
// Engine (engine2.dll "Source2EngineToClient001", checked on build 2000951; slots verified
// at load by their code, fails closed with one log line: then only the tick-based part):
//   slot 39 IsInGame:    mov rax,[rip+cl]; test rax,rax; jz; cmp byte [rax+X],0; jnz;
//                        cmp dword [rax+signon],6; jl; mov al,1; ret
//   slot 40 IsConnected: mov rax,[rip+cl]; test rax,rax; jz; cmp dword [rax+signon],2; setge al; ret
//     -> the client state global and the signon state offset are taken from slot 40 (and
//        must agree with slot 39): signon 0 none, 1 challenge, 2 connected, 3 new, 4
//        prespawn, 5 spawn, 6 full (in game), 7 changelevel.
//   slot 64 GetLevelName / slot 65 GetLevelNameShort ("maps/de_nuke.vpk" / "de_nuke"; slot 65
//   is what client.dll's own map-name getter calls, vtable +0x208):
//                        sub rsp,28; call IsDedicated; test al,al; jz; lea rax,[rip+"dedicated"]; ...; ret;
//                        mov rcx,[rip+cl]; test rcx,rcx; jz; cmp dword [rcx+signon],2; jl;
//                        mov rcx,[rcx+name]; lea rax,[rip+""]; test rcx,rcx; cmovnz rax,rcx; ...; ret
//     -> must use the same client state global and signon offset as slots 39/40; the short
//        name is taken from slot 65, else slot 64 (directory and extension stripped).
//     (slots 91/92, used before, return the build date string: "Nov 30 2026".)
//
// States:
//   MainMenu  not connected (signon 0); or the main menu's background map: signon 6 but not
//             IsInGame (slot 39 also checks a byte flag of the client state) and no CreateMove
//             tick (after "disconnect" the menu loads one, named "<empty>"; a real map reaches
//             IsInGame + ticks). Its level name is not published (map = ""), nor is any
//             "<...>" name while Loading. With no engine: no ticks
//             or no local controller. Covers the main menu, its lobby / inventory / loadout
//             screens: they can't be told apart from here (Panorama pages of the same menu).
//   Loading   connecting / loading a map / changelevel (signon 1..5, 7), or signon 6 and
//             ticking but no local controller yet / not IsInGame yet.
//   InMap     in game (IsInGame), local controller present and CreateMove ticked within 1.5 s.
//   NoTicks   in game, but no CreateMove tick for 1.5 s (game paused or stuck).
// menu_ui_open (MenuUiOpen): in a map, the game has freed the mouse (relative mouse mode off:
// pause menu, buy menu, inventory / loadout overlay, scoreboard with the mouse...). Our own
// menu does not count (hkSetRelMouse tracks what the game wants). Unknown until the game first
// changes the mouse mode after injection (assumed relative = no UI).
namespace GameState {

    enum State : int { MainMenu = 0, Loading = 1, InMap = 2, NoTicks = 3 };
    inline const char* Name(int s) {
        switch (s) { case MainMenu: return "MainMenu"; case Loading: return "Loading";
                     case InMap: return "InMap"; case NoTicks: return "NoTicks"; default: return "?"; }
    }
    constexpr ULONGLONG kTickFreshMs = 1500;

    // ---- engine ----
    inline bool      g_engineOk   = false;
    inline uintptr_t g_clGlobal   = 0;      // address of the client-state pointer
    inline int32_t   g_signonOff  = 0;
    using tBoolFn = bool(__fastcall*)(void*);
    using tStrFn  = const char*(__fastcall*)(void*);
    inline void*     g_engine     = nullptr;
    inline tBoolFn   g_isInGame   = nullptr;
    inline tStrFn    g_levelName[2] = {};   // slot 65 GetLevelNameShort, slot 64 GetLevelName

    // ---- published state ----
    inline std::atomic<int>       g_state{ MainMenu };
    inline std::atomic<int>       g_signon{ -1 };
    inline std::atomic<ULONGLONG> g_lastTickMs{ 0 };
    inline std::atomic<bool>      g_tickCtrl{ false };       // the last tick had a local controller
    inline std::atomic<bool>      g_gameRel{ true };         // the game wants relative mouse
    inline std::atomic<ULONGLONG> g_sinceMs{ 0 };            // when the state last changed
    inline std::atomic<int>       g_mapEpoch{ 0 };           // +1 on every entry into InMap (or a map change in it)
    inline SRWLOCK                g_mapLock = SRWLOCK_INIT;
    inline char                   g_map[64] = {};            // short level name, "" when none
    // threads (logged once: console commands at the menu go through the window thread)
    inline std::atomic<DWORD>     g_tidTick{ 0 }, g_tidWnd{ 0 }, g_tidPresent{ 0 };

    namespace detail {
        // bytes at p match pattern (0x100 = any)
        inline bool Match(uintptr_t p, const int* pat, size_t n) {
            for (size_t i = 0; i < n; ++i) {
                if (pat[i] == 0x100) continue;
                if (Read<uint8_t>(p + i) != (uint8_t)pat[i]) return false;
            }
            return true;
        }
        inline uintptr_t Rip(uintptr_t insn, int dispAt, int len) { return insn + len + Read<int32_t>(insn + dispAt); }

        inline bool SafeBool(tBoolFn fn, void* self, bool& out) {
            __try { out = fn(self); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        inline bool SafeStr(tStrFn fn, void* self, char* out, size_t n) {
            __try {
                const char* s = fn(self);
                size_t i = 0;
                if (s) for (; i + 1 < n && s[i]; ++i) out[i] = s[i];
                out[i] = 0;
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
        }
        // "maps/de_nuke.vpk" -> "de_nuke"
        inline void ShortName(const char* in, char* out, size_t n) {
            const char* b = in;
            for (const char* p = in; *p; ++p) if (*p == '/' || *p == '\\') b = p + 1;
            size_t i = 0;
            for (; i + 1 < n && b[i] && b[i] != '.'; ++i) out[i] = b[i];
            out[i] = 0;
        }
    }

    // Once at load (hooks/Hooks.hpp Init).
    inline bool Resolve() {
        using namespace detail;
        g_engineOk = false;
        HMODULE eng = GetModuleHandleA("engine2.dll");
        auto ci = eng ? reinterpret_cast<void*(__cdecl*)(const char*, int*)>(GetProcAddress(eng, "CreateInterface")) : nullptr;
        void* e = ci ? ci("Source2EngineToClient001", nullptr) : nullptr;
        uintptr_t vt = e ? Read<uintptr_t>((uintptr_t)e) : 0;
        if (!vt) { Log::Warn("[state] Source2EngineToClient001 not found: game state from ticks only (no Loading / map name)"); return false; }
        uintptr_t fIn = Read<uintptr_t>(vt + 39 * 8), fConn = Read<uintptr_t>(vt + 40 * 8);
        uintptr_t fN[2] = { Read<uintptr_t>(vt + 65 * 8), Read<uintptr_t>(vt + 64 * 8) };
        static const int kConn[] = { 0x48, 0x8B, 0x05, 0x100, 0x100, 0x100, 0x100, 0x48, 0x85, 0xC0, 0x74, 0x100,
                                     0x83, 0xB8, 0x100, 0x100, 0x100, 0x100, 0x02, 0x0F, 0x9D, 0xC0, 0xC3 };
        static const int kIn[]   = { 0x48, 0x8B, 0x05, 0x100, 0x100, 0x100, 0x100, 0x48, 0x85, 0xC0, 0x74, 0x100,
                                     0x80, 0xB8, 0x100, 0x100, 0x100, 0x100, 0x00, 0x75, 0x100,
                                     0x83, 0xB8, 0x100, 0x100, 0x100, 0x100, 0x06, 0x7C, 0x100, 0xB0, 0x01, 0xC3 };
        // GetLevelName(Short): client state at +28 (rip, insn at +25), signon at +39, name at +49
        static const int kName[] = { 0x48, 0x83, 0xEC, 0x28, 0xE8, 0x100, 0x100, 0x100, 0x100, 0x84, 0xC0, 0x74, 0x100,
                                     0x48, 0x8D, 0x05, 0x100, 0x100, 0x100, 0x100, 0x48, 0x83, 0xC4, 0x28, 0xC3,
                                     0x48, 0x8B, 0x0D, 0x100, 0x100, 0x100, 0x100, 0x48, 0x85, 0xC9, 0x74, 0x100,
                                     0x83, 0xB9, 0x100, 0x100, 0x100, 0x100, 0x02, 0x7C, 0x100,
                                     0x48, 0x8B, 0x89, 0x100, 0x100, 0x100, 0x100, 0x48, 0x8D, 0x05, 0x100, 0x100, 0x100, 0x100,
                                     0x48, 0x85, 0xC9, 0x48, 0x0F, 0x45, 0xC1, 0x48, 0x83, 0xC4, 0x28, 0xC3 };
        bool code = Pattern::InCode("engine2.dll", fIn) && Pattern::InCode("engine2.dll", fConn) &&
                    Pattern::InCode("engine2.dll", fN[0]) && Pattern::InCode("engine2.dll", fN[1]);
        if (!code || !Match(fConn, kConn, sizeof(kConn) / sizeof(int)) || !Match(fIn, kIn, sizeof(kIn) / sizeof(int)) ||
            !Match(fN[0], kName, sizeof(kName) / sizeof(int)) || !Match(fN[1], kName, sizeof(kName) / sizeof(int))) {
            Log::Warn("[state] engine vtable slots 39/40/64/65 changed (IsInGame / IsConnected / level name): game state from ticks only");
            return false;
        }
        uintptr_t cl = Rip(fConn, 3, 7), cl2 = Rip(fIn, 3, 7);
        int32_t off = Read<int32_t>(fConn + 14), off2 = Read<int32_t>(fIn + 23);
        if (cl != cl2 || off != off2 || off <= 0 || off > 0x10000) {
            Log::Warn("[state] IsInGame / IsConnected disagree (client state %p/%p, signon +0x%X/+0x%X): game state from ticks only",
                      (void*)cl, (void*)cl2, off, off2);
            return false;
        }
        for (uintptr_t f : fN) {
            uintptr_t cl3 = Rip(f + 25, 3, 7);
            int32_t off3 = Read<int32_t>(f + 39);
            if (cl3 != cl || off3 != off) {
                Log::Warn("[state] level name getters disagree with IsConnected (client state %p/%p, signon +0x%X/+0x%X): game state from ticks only",
                          (void*)cl3, (void*)cl, off3, off);
                return false;
            }
        }
        g_engine = e; g_clGlobal = cl; g_signonOff = off;
        g_isInGame = reinterpret_cast<tBoolFn>(fIn);
        g_levelName[0] = reinterpret_cast<tStrFn>(fN[0]);
        g_levelName[1] = reinterpret_cast<tStrFn>(fN[1]);
        g_engineOk = true;
        Log::Ok("[state] engine: IsInGame engine2+0x%llX, signon at [engine2+0x%llX]+0x%X, level name slots 65/64 (+0x%X/+0x%X)",
                (unsigned long long)(fIn - (uintptr_t)eng), (unsigned long long)(cl - (uintptr_t)eng), off,
                Read<int32_t>(fN[0] + 49), Read<int32_t>(fN[1] + 49));
        return true;
    }

    inline bool EngineOk() { return g_engineOk; }

    // ---- replicated server cvars (the client's copy) ----
    // client.dll registers its copy of a bool cvar as
    //   mov byte [rsp+37h], <default> ; lea rdx, "<name>" ; lea rcx, <handle> ; call
    // (the same site features/Movement.hpp uses for sv_subtick_movement_view_angles). The
    // game's own readers do mov rax,[handle+8] ; cmp byte [rax+58h],0 (mp_teammates_are_enemies:
    // client+0x8D9448 and a dozen more on build 2000951). A replicated cvar follows the
    // server's value while connected.
    namespace detail {
        inline uintptr_t g_cvFfa = 0;   // mp_teammates_are_enemies handle
        inline uintptr_t FindBoolCvar(const char* name) {
            Pattern::Range img = Pattern::Image("client.dll");
            if (!img.begin) return 0;
            size_t len = strlen(name) + 1;
            uintptr_t h = 0;
            Pattern::ForEach("client.dll", "C6 44 24 37 ? 48 8D 15 ? ? ? ? 48 8D 0D ? ? ? ? E8", [&](uintptr_t a) {
                uintptr_t s = Pattern::Rel(a + 5);
                if (s < img.begin || s + len > img.end) return true;
                if (memcmp(reinterpret_cast<const void*>(s), name, len) != 0) return true;
                h = Pattern::Rel(a + 12);
                return false;
            });
            return (h >= img.begin && h < img.end) ? h : 0;
        }
        inline int ReadBoolCvar(uintptr_t h) {
            if (!h) return -1;
            uintptr_t d = Read<uintptr_t>(h + 8);
            if (d < 0x10000) return -1;
            return Read<uint8_t>(d + 0x58) ? 1 : 0;
        }
        // A float cvar registers as
        //   movss xmm2, [<default>] ; lea rdx, "<name>" ; xor ecx, ecx ; ... ; lea rcx, <handle> ; call
        // (sv_airaccelerate: client+0xD81DA, the handle lea 66 bytes after the name's). The
        // movement code reads it as mov rax,[handle+8] ; movss xmm0,[rax+58h] (client+0x8E5ED0,
        // the air acceleration; build 2000951).
        inline uintptr_t FindFloatCvar(const char* name) {
            Pattern::Range img = Pattern::Image("client.dll");
            if (!img.begin) return 0;
            size_t len = strlen(name) + 1;
            uintptr_t h = 0;
            Pattern::ForEach("client.dll", "F3 0F 10 15 ? ? ? ? 48 8D 15 ? ? ? ? 33 C9", [&](uintptr_t a) {
                uintptr_t s = Pattern::Rel(a + 8);
                if (s < img.begin || s + len > img.end) return true;
                if (memcmp(reinterpret_cast<const void*>(s), name, len) != 0) return true;
                for (uintptr_t p = a + 15; p < a + 15 + 0x80 && p + 8 < img.end; ++p) {
                    const uint8_t* b = reinterpret_cast<const uint8_t*>(p);
                    if (b[0] == 0x48 && b[1] == 0x8D && b[2] == 0x0D && b[7] == 0xE8) { h = Pattern::Rel(p); break; }
                }
                return false;
            });
            return (h >= img.begin && h < img.end) ? h : 0;
        }
        // NaN when unknown.
        inline float ReadFloatCvar(uintptr_t h) {
            if (!h) return NAN;
            uintptr_t d = Read<uintptr_t>(h + 8);
            if (d < 0x10000) return NAN;
            float v = Read<float>(d + 0x58);
            return std::isfinite(v) ? v : NAN;
        }
        inline uintptr_t g_cvAirAccel = 0, g_cvAirCap = 0;   // sv_airaccelerate, sv_air_max_wishspeed
    }
    // Once at load (Hooks Init, after Resolve).
    inline void ResolveCvars() {
        detail::g_cvFfa = detail::FindBoolCvar("mp_teammates_are_enemies");
        Pattern::Range img = Pattern::Image("client.dll");
        if (detail::g_cvFfa)
            Log::Ok("[state] mp_teammates_are_enemies @ client+0x%llX (now %d)",
                    (unsigned long long)(detail::g_cvFfa - img.begin), detail::ReadBoolCvar(detail::g_cvFfa));
        else
            Log::Warn("[state] mp_teammates_are_enemies not found: team checks assume teams (0)");
        detail::g_cvAirAccel = detail::FindFloatCvar("sv_airaccelerate");
        detail::g_cvAirCap   = detail::FindFloatCvar("sv_air_max_wishspeed");
        if (detail::g_cvAirAccel && detail::g_cvAirCap)
            Log::Ok("[state] sv_airaccelerate @ client+0x%llX (now %.1f), sv_air_max_wishspeed @ client+0x%llX (now %.1f)",
                    (unsigned long long)(detail::g_cvAirAccel - img.begin), detail::ReadFloatCvar(detail::g_cvAirAccel),
                    (unsigned long long)(detail::g_cvAirCap - img.begin), detail::ReadFloatCvar(detail::g_cvAirCap));
        else
            Log::Warn("[state] sv_airaccelerate / sv_air_max_wishspeed not found: the strafer assumes 12 / 30");
    }
    // The server's air movement cvars (replicated): the value, or `def` when unknown or out of
    // a sane range. Logs a change once.
    inline float AirAccelerate() {
        float v = detail::ReadFloatCvar(detail::g_cvAirAccel);
        if (!(v > 0.f && v <= 100000.f)) v = 12.f;
        static std::atomic<float> s_last{ -1.f };
        float was = s_last.exchange(v, std::memory_order_relaxed);
        if (was != v) Log::Info("[state] sv_airaccelerate %.1f", v);
        return v;
    }
    inline float AirMaxWishspeed() {
        float v = detail::ReadFloatCvar(detail::g_cvAirCap);
        if (!(v > 0.f && v <= 10000.f)) v = 30.f;
        static std::atomic<float> s_last{ -1.f };
        float was = s_last.exchange(v, std::memory_order_relaxed);
        if (was != v) Log::Info("[state] sv_air_max_wishspeed %.1f", v);
        return v;
    }
    // mp_teammates_are_enemies (deathmatch / FFA servers): 1 = everyone is an enemy, 0 =
    // teams, -1 unknown (treated as 0). Any thread. Logs a change once.
    inline int TeammatesAreEnemies() {
        int v = detail::ReadBoolCvar(detail::g_cvFfa);
        static std::atomic<int> s_last{ -2 };
        int was = s_last.exchange(v, std::memory_order_relaxed);
        if (was != v && was != -2)
            Log::Info("[state] mp_teammates_are_enemies is %d: team checks %s", v,
                      v == 1 ? "off (everyone is an enemy)" : "on");
        return v;
    }
    // Is a player of `team` an enemy of a local player of `localTeam`? (team checks of the
    // ragebot, the aimbot and the visibility check)
    inline bool IsEnemyTeam(int team, int localTeam) {
        return team != localTeam || TeammatesAreEnemies() == 1;
    }

    // CreateMove, every call (game thread).
    inline void OnTick(bool haveController) {
        g_lastTickMs.store(GetTickCount64(), std::memory_order_relaxed);
        g_tickCtrl.store(haveController, std::memory_order_relaxed);
        if (!g_tidTick.load(std::memory_order_relaxed)) g_tidTick = GetCurrentThreadId();
    }
    inline void SetGameRelMouse(bool rel) { g_gameRel.store(rel, std::memory_order_relaxed); }
    inline void NoteWndThread()     { if (!g_tidWnd.load(std::memory_order_relaxed)) g_tidWnd = GetCurrentThreadId(); }
    inline void NotePresentThread() { if (!g_tidPresent.load(std::memory_order_relaxed)) g_tidPresent = GetCurrentThreadId(); }

    inline State Get()       { return (State)g_state.load(std::memory_order_relaxed); }
    inline bool  IsInMap()   { return Get() == InMap; }
    inline int   Signon()    { return g_signon.load(std::memory_order_relaxed); }
    inline bool  Connected() { return Signon() >= 2; }
    inline ULONGLONG TickAgeMs() {
        ULONGLONG t = g_lastTickMs.load(std::memory_order_relaxed);
        return t ? GetTickCount64() - t : ~0ull;
    }
    inline bool  MenuUiOpen() { return Get() != InMap || !g_gameRel.load(std::memory_order_relaxed); }

    // ---- game UI with input focus (chat, console, buy / pause menu) ----
    // While one is open the keys are text or menu input: the ragebot and the bhop pause (user
    // decision 2026-12-07; features/Ragebot.hpp, features/Movement.hpp). Two signals, either one:
    //   1. the game freed the mouse (relative mouse mode off, hkSetRelMouse): pause / buy menu,
    //      console, chat (input/Input.hpp: the cursor shows with the console, chat and esc menu);
    //   2. SDL text input is active on the game's window (SDL3 SDL_TextInputActive): the engine
    //      starts it while a text field has the keyboard (tier0.dll imports SDL_StartTextInput /
    //      SDL_StopTextInput / SDL_TextInputActive), i.e. chat and console typing. This one alone
    //      covers a text field with the mouse still relative.
    // SDL_TextInputActive only reads the window's flag (no lock, no event pump): safe on the game
    // thread. The window comes from the game's own SDL calls (hooks/Hooks.hpp), else
    // SDL_GetKeyboardFocus; unknown (no SDL / no window): signal 2 reads false.
    using tTextInputActive = bool(__cdecl*)(void* window);
    using tKeyboardFocus   = void*(__cdecl*)();
    inline tTextInputActive    g_sdlTextActive = nullptr;
    inline tKeyboardFocus      g_sdlFocus      = nullptr;
    inline std::atomic<void*>  g_sdlWindow{ nullptr };
    // Test runs (tests/): CS2 is unfocused, and what the game does with the mouse mode then was
    // never measured, so the gate only counts during a run whose script turned it on
    // (tests/scripts/edge.txt "set ui_gate 1"); outside runs it always counts.
    inline std::atomic<bool>   g_uiGateInRuns{ false };
    inline void SetSdl(tTextInputActive textActive, tKeyboardFocus focus) { g_sdlTextActive = textActive; g_sdlFocus = focus; }
    inline void NoteSdlWindow(void* w) { if (w) g_sdlWindow.store(w, std::memory_order_relaxed); }
    inline bool TextInputActive() {
        if (!g_sdlTextActive) return false;
        void* w = g_sdlWindow.load(std::memory_order_relaxed);
        if (!w && g_sdlFocus) {
            __try { w = g_sdlFocus(); } __except (EXCEPTION_EXECUTE_HANDLER) { w = nullptr; }
        }
        if (!w) return false;
        bool on = false;
        __try { on = g_sdlTextActive(w); } __except (EXCEPTION_EXECUTE_HANDLER) { on = false; }
        return on;
    }
    // In a map, a game UI has the keyboard / mouse (signal 1 or 2 above).
    inline bool GameUiInput() {
        if (Get() != InMap) return false;
        return !g_gameRel.load(std::memory_order_relaxed) || TextInputActive();
    }
    // Counts the entries into InMap (a map load, a reconnect, a map change): features that
    // switch themselves off after a fault in the game's code (engine/Trace.hpp,
    // engine/Autowall.hpp) try again on the next one.
    inline int   MapEpoch()   { return g_mapEpoch.load(std::memory_order_relaxed); }
    // The signon state read now (Update() publishes it only every 100 ms): -1 without the
    // engine part. Any thread (SEH-guarded reads). 6 = fully in game.
    inline int   SignonNow() {
        if (!g_engineOk) return -1;
        uintptr_t cl = Read<uintptr_t>(g_clGlobal);
        return cl ? Read<int32_t>(cl + g_signonOff) : 0;
    }
    // In a map right now: the published state is InMap and (with the engine part) the
    // signon state is still "full". Covers the up to 100 ms before Update() sees a
    // disconnect / map change. What the engine trace waits for (engine/Trace.hpp).
    inline bool  InWorldNow() {
        if (Get() != InMap) return false;
        int so = SignonNow();
        return so < 0 || so == 6;
    }
    inline void  Map(char* out, size_t n) {
        AcquireSRWLockShared(&g_mapLock);
        snprintf(out, n, "%s", g_map);
        ReleaseSRWLockShared(&g_mapLock);
    }
    inline bool  MapIs(const char* name) {
        char m[64]; Map(m, sizeof(m));
        char s[64]; detail::ShortName(name ? name : "", s, sizeof(s));
        return m[0] && !_stricmp(m, s);
    }
    // "InMap de_nuke" / "MainMenu" / "Loading de_nuke (signon 3)"
    inline void Summary(char* out, size_t n) {
        char m[64]; Map(m, sizeof(m));
        State s = Get();
        int so = Signon();
        if (s == Loading && so >= 0) snprintf(out, n, "%s%s%s (signon %d)", Name(s), m[0] ? " " : "", m, so);
        else snprintf(out, n, "%s%s%s", Name(s), m[0] ? " " : "", m);
    }

    // Present (render thread), every frame; does its work at most every 100 ms.
    inline void Update() {
        static ULONGLONG s_last = 0;
        ULONGLONG now = GetTickCount64();
        if (now - s_last < 100) return;
        s_last = now;

        int signon = -1;
        bool inGame = false;
        char full[128] = {}, shortName[64] = {};
        if (g_engineOk) {
            uintptr_t cl = Read<uintptr_t>(g_clGlobal);
            signon = cl ? Read<int32_t>(cl + g_signonOff) : 0;
            if (!detail::SafeBool(g_isInGame, g_engine, inGame)) {
                g_engineOk = false;
                Log::Error("[state] IsInGame faulted: game state from ticks only");
            }
            if (g_engineOk && signon >= 2) {
                for (tStrFn fn : g_levelName) {
                    if (!detail::SafeStr(fn, g_engine, full, sizeof(full))) { full[0] = 0; continue; }
                    if (full[0]) break;
                }
                detail::ShortName(full, shortName, sizeof(shortName));
            }
        }
        bool ticking = TickAgeMs() < kTickFreshMs;
        bool ctrl = g_tickCtrl.load(std::memory_order_relaxed);
        State s;
        if (g_engineOk) {
            if (signon <= 0) s = MainMenu;
            else if (signon == 6 && !inGame && !ticking) s = MainMenu;      // the main menu's background map
            else if (signon < 6 || signon > 6 || !inGame) s = Loading;
            else if (!ticking) s = NoTicks;
            else s = ctrl ? InMap : Loading;
        } else {
            s = ticking && ctrl ? InMap : MainMenu;
        }
        char bg[64] = {};                                       // the menu background map: logged, not published
        // (the menu loads "<empty>": never a real map, Loading or not)
        if (shortName[0] && (s == MainMenu || shortName[0] == '<')) { snprintf(bg, sizeof(bg), "%s", shortName); shortName[0] = 0; }
        g_signon = signon;
        AcquireSRWLockExclusive(&g_mapLock);
        bool mapChanged = strcmp(g_map, shortName) != 0;
        if (mapChanged) snprintf(g_map, sizeof(g_map), "%s", shortName);
        ReleaseSRWLockExclusive(&g_mapLock);
        State old = (State)g_state.exchange(s);
        if (s == InMap && (old != InMap || mapChanged)) g_mapEpoch.fetch_add(1, std::memory_order_relaxed);
        if (old != s || mapChanged) {
            ULONGLONG since = g_sinceMs.exchange(now);
            Log::Info("[state] %s -> %s  map=%s%s%s signon=%d in_game=%d tick_age=%lldms (%.1f s in %s)",
                      Name(old), Name(s), shortName[0] ? shortName : "-", bg[0] ? " menu_background=" : "", bg, signon, (int)inGame,
                      ticking ? (long long)TickAgeMs() : -1LL, since ? (now - since) / 1000.0 : 0.0, Name(old));
        }
        static bool s_tidLogged = false;
        if (!s_tidLogged && g_tidTick.load() && g_tidWnd.load() && g_tidPresent.load()) {
            s_tidLogged = true;
            Log::Info("[state] threads: createmove=%lu window(wndproc)=%lu present=%lu%s", g_tidTick.load(), g_tidWnd.load(),
                      g_tidPresent.load(), g_tidTick.load() == g_tidWnd.load() ? " (console commands at the menu: window thread = game thread)"
                                                                                : " (WARNING: window thread is not the game thread)");
        }
    }
    // ---- pause after a fault in the game's code, per map ----
    // For a feature that calls into the game (engine trace, autowall, penetration crosshair):
    // an exception pauses it instead of switching it off for the rest of the injection. It
    // comes back at the next entry into a map (MapEpoch), or after cooldownMs in the same map
    // while that map has had fewer than maxPerMap faults. Fault() / Paused() log one line each
    // (the caller adds its own detail to the fault line). Any thread.
    struct MapPause {
        const char* tag;
        ULONGLONG   cooldownMs;
        int         maxPerMap;
        std::atomic<bool>      paused{ false };
        std::atomic<int>       pauseEpoch{ -1 }, faultEpoch{ -1 }, mapFaults{ 0 };
        std::atomic<ULONGLONG> pauseMs{ 0 };
        std::atomic<long>      faults{ 0 }, resumes{ 0 };

        MapPause(const char* t, ULONGLONG cd, int mx) : tag(t), cooldownMs(cd), maxPerMap(mx) {}

        // Records a fault and pauses. Returns the faults on this map so far.
        int Fault() {
            int ep = MapEpoch();
            int n = faultEpoch.exchange(ep) == ep ? mapFaults.fetch_add(1) + 1 : (mapFaults.store(1), 1);
            faults.fetch_add(1);
            pauseEpoch.store(ep);
            pauseMs.store(GetTickCount64());
            paused.store(true, std::memory_order_release);
            return n;
        }
        // Until when a fault just recorded pauses (for the caller's log line).
        const char* Until() const { return mapFaults.load() >= maxPerMap ? "the next map" : "the next map or the cooldown"; }
        // Paused now? Resumes (one log line) when a map was entered since, or the cooldown is
        // over in the same map. Never while not in a map.
        bool Paused() {
            if (!paused.load(std::memory_order_acquire)) return false;
            if (!InWorldNow()) return true;
            bool newMap = MapEpoch() != pauseEpoch.load(std::memory_order_relaxed);
            bool cooled = GetTickCount64() - pauseMs.load(std::memory_order_relaxed) >= cooldownMs &&
                          mapFaults.load(std::memory_order_relaxed) < maxPerMap;
            if (!newMap && !cooled) return true;
            bool expect = true;
            if (paused.compare_exchange_strong(expect, false)) {
                resumes.fetch_add(1);
                char st[96]; Summary(st, sizeof(st));
                Log::Ok("[%s] back on (%s, %s; %ld fault(s) so far)", tag, newMap ? "new map" : "cooldown over", st, faults.load());
            }
            return false;
        }
    };
}
