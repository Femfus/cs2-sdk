#pragma once
#include <Windows.h>
#include <MinHook.h>
#include <cstddef>
#include "../debug/Log.hpp"
#include "../debug/Profile.hpp"
#include "../memory/Pattern.hpp"
#include "../offsets/patterns.hpp"
#include "../features/Movement.hpp"
#include "../features/AntiAim.hpp"
#include "../features/Aimbot.hpp"
#include "../features/Ragebot.hpp"
#include "../features/AttackTick.hpp"
#include "../features/HitFx.hpp"
#include "../features/PenCrosshair.hpp"
#include "../features/VelocityGraph.hpp"
#include "../features/EntityCache.hpp"
#include "../offsets/Runtime.hpp"
#include "../engine/Visibility.hpp"
#include "../engine/TickContext.hpp"
#include "../engine/GameState.hpp"
#include "../engine/Console.hpp"
#include "../tests/Tests.hpp"
#include "InFlight.hpp"

// CCSGOInput::CreateMove (client.dll, verified on the 2026-11 build):
//   void* CreateMove(CCSGOInput* input, int slot, CUserCmd* cmd)
// Runs once per game tick on the game thread, and again on every frame inside the tick
// on the same command. Features that must act per tick (bhop, aimbot, anti-aim, later
// strafe) hook in here instead of Present. The command layout and every edit of it:
// engine/UserCmd.hpp; what the features get per call: engine/TickContext.hpp (O3).

namespace CreateMove {

    using tCreateMove = void*(__fastcall*)(void* input, int slot, void* cmd);
    inline tCreateMove oCreateMove = nullptr;
    inline bool        g_installed = false;
    inline void*       g_target    = nullptr;   // hooked function (unload checks the patch)
    inline volatile LONG g_ticks   = 0;   // debug: ticks seen
    // dwViewAngles may be written (camera put back, legit aim, anti-aim). Set by Install,
    // after Offsets::Resolve: off when the camera global is not verified on this build.
    inline bool        g_camWritable = false;

    inline void* __fastcall hkCreateMove(void* input, int slot, void* cmd) {
        InFlight::Guard inflight(InFlight::CreateMove);   // R7: unload waits for this hook to return
        if (InFlight::g_unloading.load()) return oCreateMove(input, slot, cmd);
        InterlockedIncrement(&g_ticks);
        // Present refreshes the players; if it stopped, their pointers may be freed by now
        if (!EntityCache::Fresh()) EntityCache::ClearSlots();
        // profiler (ROADMAP O1): "tick" = our own work per CreateMove, the game's excluded
        PROFILE_ZONE_PTR(pzTick, "tick",      "game");
        PROFILE_ZONE_PTR(pzBhop, "bhop",      "game");
        PROFILE_ZONE_PTR(pzAim,  "aimbot",    "game");
        PROFILE_ZONE_PTR(pzRage, "ragebot",   "game");
        PROFILE_ZONE_PTR(pzAA,   "antiaim",   "game");
        PROFILE_ZONE_PTR(pzVis,  "visibility","game");
        PROFILE_ZONE_PTR(pzHit,  "hitfx",     "game");
        PROFILE_ZONE_PTR(pzPen,  "pencross",  "game");
        PROFILE_ZONE_PTR(pzVg,   "velgraph",  "game");

        // our work before + after the original, recorded as one sample (so max is per tick):
        // "pre" is what runs before the original (the camera restore)
        int64_t t0 = pzTick ? Profile::Now() : 0;
        // undo fake angles the game copied into the camera (0: bookkeeping only, no write)
        AntiAim::RestoreView(g_camWritable ? Offsets::ClientBase() : 0, cmd);
        int64_t pre = pzTick ? Profile::Now() - t0 : 0;
        void* ret = oCreateMove(input, slot, cmd);
        int64_t t1 = pzTick ? Profile::Now() : 0;

        // One context for the whole call (ROADMAP O3): local player, eye, view, weapon,
        // tick and the command, read once here instead of by each feature.
        // g_active (menu closed + focused) is refreshed by Present, which may stop while the
        // game keeps ticking (minimized): check focus here too.
        // A test run (tests/) drives the game from a shell: it runs unfocused too.
        static int s_lastTick = -1;
        TickContext ctx;
        ctx.Build(input, cmd, (Movement::g_active && Input::Focused()) || Tests::Active(), s_lastTick);
        GameState::OnTick(ctx.controller != 0);   // ticks running + local controller (engine/GameState.hpp)
        Console::Pump();                          // console lines queued by other threads
        if (g_camWritable) AntiAim::FixStaleCmd(ctx);   // command started from the last fake angles
        Tests::PreCmd(ctx);          // keys a test run holds, before any feature reads the command
        Tests::ApplyMove(ctx);       // movement a test run simulates, before Movement / Ragebot

        // Post-original: edit the finished command (buttons, angles, movement) through
        // ctx.cmd; the CRC is refreshed once at the end (ctx.cmd.Finish).
        // Bhop first: it only touches the jump button, which anti-aim's movement fix keeps.
        // Aimbot before anti-aim: anti-aim skips ticks where a shot goes out, so shots keep the aim.
        { Profile::Scope z(pzBhop); Movement::OnCreateMove(ctx); }
        bool silentAimed = false;
        // Ragebot (when enabled) instead of the legit aimbot: Aimbot::Allowed is false then.
        {
            Profile::Scope z(pzRage);
            int64_t r0 = Tests::Active() ? Profile::Now() : 0;
            silentAimed = Ragebot::OnCreateMove(ctx);
            if (r0) Tests::AddRageCost(Profile::Now() - r0);
        }
        // tests: shot log + the running scenario's step (after the ragebot decided)
        Tests::OnCreateMove(ctx);
        Tests::ApplyCmd(ctx);
        if (!g_cfg.rage_enabled && g_camWritable)
        { Profile::Scope z(pzAim); silentAimed = Aimbot::OnCreateMove(ctx) && g_cfg.aimbot_silent; }
        // Does attack / attack2 / use act on this tick (a shot can go out, a knife hit, a throw, a
        // use)? Anti-aim steps aside and the strafer yields only then, not while a button is
        // merely held (features/AttackTick.hpp). After the ragebot: its presses / strips count.
        int acts = AttackTick::Acts(ctx);
        {
            Profile::Scope z(pzAA);
            if (ctx.active && g_camWritable) AntiAim::Run(ctx, acts != AttackTick::None, AttackTick::kWhyNames[acts]);
            else AntiAim::g_active = false;
            AttackTick::Note(ctx, acts);
            // movement keys not rotated this tick: undo the last rotated command's keys
            if (!silentAimed && !AntiAim::g_active) ctx.cmd.SyncKeys();
        }
        // Auto-strafe last: the ragebot, aimbot and anti-aim each strip the subtick step
        // angles (ViewStrip), and the strafer moves through those angles (Movement::Strafe),
        // so it runs after them and leaves their base angles alone. It yields on a tick where
        // the ragebot drives the movement (ground auto-stop, air stop, slow walk).
        {
            Profile::Scope z(pzBhop);
            bool rageOwns = Ragebot::g_stopNow || Ragebot::g_plan != Ragebot::PlanNone;
            float fric = -1.f;
            if (g_cfg.strafe_mode && ctx.pawn && Ragebot::m_pMovementServices && Ragebot::m_flSurfaceFriction) {
                uintptr_t ms = Read<uintptr_t>(ctx.pawn + Ragebot::m_pMovementServices);
                if (ms) fric = Read<float>(ms + Ragebot::m_flSurfaceFriction);
            }
            bool attackActs = acts != AttackTick::None && acts != AttackTick::Use;   // use: the strafer never yielded to it
            Movement::Strafe(ctx, rageOwns, attackActs, fric, [&](float& v) { return Ragebot::MaxSpeed(ctx.weapon, v); });
        }
        // One CRC refresh for every edit above. Each edit sets the dirty flag before its
        // first write, so an edit a fault cut short is covered too.
        ctx.cmd.Finish();
        // Line-of-sight for ESP / aimbot: the engine trace must run on the game thread.
        { Profile::Scope z(pzVis); Visibility::Update(ctx); }
        // Hit feedback + penetration crosshair: read the game here, the render thread draws.
        { Profile::Scope z(pzHit); HitFx::Tick(ctx); }
        { Profile::Scope z(pzPen); PenCrosshair::Tick(ctx); }
        { Profile::Scope z(pzVg);  VelocityGraph::Tick(ctx); }   // after the auto-strafe: sees whether it acted
        AntiAim::NoteView(ctx.client);   // the real camera as this call leaves it (RestoreView's target)
        if (pzTick) pzTick->Add(pre + (Profile::Now() - t1), true);
        return ret;
    }

    // Creates the hook (enabled later by MH_EnableHook(MH_ALL_HOOKS)).
    // Body check (build 2000951, client+0xCFF7A0): within the first 0x80 bytes the function
    // hands its own (input, slot, cmd) on to a call:
    //   mov r8, r13 ; mov edx, ebx ; mov rcx, r14 ; call ...
    // The prologue alone is an ordinary MSVC one that another function can share.
    inline constexpr const char* kSigBody = "4D 8B C5 8B D3 49 8B CE E8";

    inline bool Install() {
        g_camWritable = Offsets::Trusted("dwViewAngles");
        if (!g_camWritable)
            Log::Warn("[createmove] dwViewAngles not verified on this build: legit aimbot, anti-aim and camera restore off");
        uintptr_t fn = 0;
        int matches = 0;
        Pattern::ForEach("client.dll", CREATEMOVE_PATTERN, [&](uintptr_t a) { if (!matches) fn = a; return ++matches < 2; });
        if (matches != 1) {
            Log::Warn("[createmove] pattern %s: per-tick features fall back to per-frame",
                      matches ? "matches more than once" : "not found");
            return false;
        }
        if (!Pattern::FindIn(fn, 0x80, kSigBody)) {
            Log::Warn("[createmove] body check failed at client+0x%llX (not CreateMove?): per-tick features fall back to per-frame",
                      (unsigned long long)(fn - Offsets::ClientBase()));
            return false;
        }
        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(fn), reinterpret_cast<void*>(&hkCreateMove),
                                     reinterpret_cast<void**>(&oCreateMove));
        if (st != MH_OK) { Log::Error("[createmove] MH_CreateHook: %s", MH_StatusToString(st)); return false; }
        g_installed = true;
        g_target = reinterpret_cast<void*>(fn);
        Log::Ok("[createmove] hooked @ client+0x%llX",
                (unsigned long long)(fn - (uintptr_t)GetModuleHandleA("client.dll")));
        return true;
    }
}
