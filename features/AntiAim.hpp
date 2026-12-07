#pragma once
#include <Windows.h>
#include <cmath>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "../engine/UserCmd.hpp"
#include "../engine/TickContext.hpp"
#include "EntityList.hpp"

// Base anti-aim. Runs on the game thread AFTER the original CreateMove has built the
// command, rewrites the angles that get sent and fixes movement so WASD still follows the
// camera (UserCmd::Cmd::FixMovement: forward/left rotated as analog values, the movement
// keys re-sent as the nearest of 8 directions; the measurements are with
// UserCmd::Raw::RemapKeys / FixMovement). The move CRC is refreshed once at the end of hkCreateMove.
//
// Only for -insecure / HvH servers. Valve servers clamp and validate sent angles.
namespace AntiAim {

    // ---- schema ----
    inline uintptr_t m_MoveType = 0x525;          // C_BaseEntity, MoveType_t (uint8), schema-resolved
    constexpr uint8_t   MOVETYPE_NOCLIP = 7, MOVETYPE_OBSERVER = 8, MOVETYPE_LADDER = 9;
    // C_BaseEntity::m_flWaterLevel (float32; resolved by Ragebot::Resolve, 0 = not in the schema:
    // no water check). Swimming moves along the sent pitch, so pitch down (89) dived the player
    // and kept them in a pool (move_env pool, aa: z max -13 in 6 s); and a fake yaw with the
    // keys rotated back flips the vertical part of a swim. So in water anti-aim is off, as on a ladder.
    inline uintptr_t m_flWaterLevel = 0;
    constexpr float kWaterSkip = 0.f;        // above this: in water (feet wet, wading included)
    inline float g_waterLevel = -1.f;        // the last tick's (debug / tests), -1 unknown

    inline bool InWater(uintptr_t pawn) {
        if (!m_flWaterLevel || !pawn) { g_waterLevel = -1.f; return false; }
        float w = Read<float>(pawn + m_flWaterLevel);
        g_waterLevel = w;
        return std::isfinite(w) && w > kWaterSkip;
    }

    enum Pitch : int { PitchNone = 0, PitchDown, PitchUp, PitchZero, PitchCount };
    enum Yaw   : int { YawNone = 0, YawBackward, YawJitter, YawSpin, YawCount };
    inline const char* kPitchNames = "Off\0Down\0Up\0Zero\0";
    inline const char* kYawNames   = "Off\0Backward\0Jitter\0Spin\0";

    inline bool  g_active      = false;   // AA applied on the last tick
    inline float g_sentYaw     = 0.f;     // for debug / third-person model angles later
    inline float g_sentPitch   = 0.f;

    // ---- keeping the camera on the real angles ----
    // CreateMove runs once per tick on a new command and again on every frame inside the
    // tick on that same command. When the game moves on to the next command it copies
    // the finished command's view angles into the camera (dwViewAngles) and starts the
    // new command from them; the first call of the new tick (measured: the original does
    // not refresh the angles on that call) then hands us a command that still holds the
    // fake angles of the last one.
    //
    // Before the fix only the camera was put back. With several calls per tick the later
    // calls rebuilt the command from the camera, so the stale angles were never sent. But
    // a tick with a single call (a hitch: bot_place, map load, low fps) sent "real = last
    // fake": the fake of the fake was finished and copied back, and the restore then put
    // the camera on the old fake (pitch 89, yaw turned around), where it stayed.
    //
    // Whoever sends fake angles (anti-aim, silent aim) records them with SaveFake. At the
    // first call on a new command, RestoreView puts the camera back on the real angles if
    // it took the fake ones, and FixStaleCmd (after the original) puts the real angles
    // into the command if it was started from the fake ones, so every feature (and a
    // command nobody edits, e.g. menu open or shooting) starts from the real view.
    inline bool  g_fakeSent = false, g_savedThisCall = false, g_checkStale = false;
    inline void* g_fakeCmd = nullptr;      // command the last fake angles went into
    inline void* g_curCmd  = nullptr;      // command of the current call
    inline float g_realX = 0.f, g_realY = 0.f, g_fakeX = 0.f, g_fakeY = 0.f;
    inline float g_staleX = 0.f, g_staleY = 0.f;
    inline volatile bool g_stop = false;   // set by eject: send real angles from now on
    inline volatile LONG g_restores = 0;   // debug: times the camera had to be put back
    inline volatile LONG g_staleFixes = 0; // debug: commands started from fake angles

    inline void SaveFake(float realX, float realY, float fakeX, float fakeY) {
        if (!g_savedThisCall) { g_realX = realX; g_realY = realY; g_savedThisCall = true; }
        g_fakeX = fakeX; g_fakeY = fakeY;    // the last writer's angles are what gets sent
        g_fakeSent = true;
        g_fakeCmd  = g_curCmd;
    }

    // Both components must match (UserCmd::SameAngles, 0.01 deg: copies are exact) so a
    // camera the game or the user moved (setang, teleport, spawn) is left alone.
    using UserCmd::SameAngles;

    // Start of hkCreateMove, before the original (no TickContext yet).
    inline void RestoreView(uintptr_t client_base, void* cmd) {
        g_savedThisCall = false;
        g_checkStale    = false;
        g_curCmd        = cmd;
        if (!g_fakeSent || !client_base) return;
        if (cmd == g_fakeCmd) return;        // same command: not finished, nothing copied yet
        g_fakeSent = false;
        g_checkStale = true; g_staleX = g_fakeX; g_staleY = g_fakeY;
        uintptr_t va = client_base + offsets::client::dwViewAngles;
        Vector3 v = Read<Vector3>(va);
        if (SameAngles(v.x, v.y, g_fakeX, g_fakeY)) {
            v.x = g_realX; v.y = g_realY;
            Write<Vector3>(va, v);
            InterlockedIncrement(&g_restores);
        }
    }

    // hkCreateMove, right after the context is built: the first call on a new command may
    // have been handed the previous command's fake angles (see RestoreView). The command's
    // angles (base and the history entries that hold them) go back to the camera's, unless
    // the camera says the stale angles too.
    inline void FixStaleCmd(TickContext& ctx) {
        if (!g_checkStale || !ctx.client || !ctx.cmd.cmd || ctx.cmd.cmd != g_curCmd) return;
        g_checkStale = false;
        if (SameAngles(ctx.view.x, ctx.view.y, g_staleX, g_staleY)) return;   // camera says so too
        if (ctx.cmd.ReplaceViewAngles(g_staleX, g_staleY, ctx.view.x, ctx.view.y))
            InterlockedIncrement(&g_staleFixes);
    }

    inline float Normalize(float a) {
        if (!std::isfinite(a)) return 0.f;
        a = fmodf(a + 180.f, 360.f);
        if (a < 0.f) a += 360.f;
        return a - 180.f;
    }

    inline bool LocalCanAA(const TickContext& ctx) {
        if (!ctx.pawn || !ctx.alive) return false;
        uint8_t mt = Read<uint8_t>(ctx.pawn + m_MoveType);
        if (mt == MOVETYPE_NOCLIP || mt == MOVETYPE_OBSERVER || mt == MOVETYPE_LADDER) return false;
        if (InWater(ctx.pawn)) return false;   // swimming follows the sent angles (m_flWaterLevel)
        // never while a grenade is out: the throw would go in the fake direction
        if (IsGrenadeDef(ctx.weaponDef)) return false;
        return true;
    }

    // Sends (pitchOut, real yaw + yawOut): angles, mouse deltas stripped (they would leak
    // the real angles), movement rotated back to the real yaw. False if the command has no
    // angles or the movement fix faulted (nothing recorded as sent then).
    //
    // yawOutNext: the offset the next tick will send (jitter flips, spin steps). The button
    // state is mapped for it (UserCmd FixMovement nextSentYaw): the server starts the next
    // tick on this command's keys, so they must already be that tick's keys. Before, every
    // jitter flip needed two key steps at when = 0 (W at +-90: release L, press R) and with
    // W held and no mouse the command had one spare step object, so the keys alternated
    // "none, R, none, R" and the player walked on every other tick (antiaim jitter180:
    // 79.6 units vs 115.4 with anti-aim off). Backward and spin 45 change at most one key a
    // tick, so they fitted.
    inline bool Apply(TickContext& ctx, float pitchOut, float yawOut, float yawOutNext) {
        Vector3 real;
        if (!ctx.cmd.ViewAngles(real)) return false;
        float yaw = Normalize(real.y + yawOut);
        if (!ctx.cmd.SetViewAngles(pitchOut, yaw, UserCmd::ViewStrip)) return false;   // NaN pitch = keep real pitch
        if (!ctx.cmd.FixMovement(real.y, yaw, Normalize(real.y + yawOutNext))) return false;
        g_sentPitch = std::isfinite(pitchOut) ? pitchOut : real.x;
        g_sentYaw   = yaw;
        SaveFake(real.x, real.y, g_sentPitch, g_sentYaw);
        return true;
    }

    // Spin state: the offset this tick, the speed it was stepped with, and whether spin was
    // the selected mode on the last Run call (anti-aim on, yaw Spin). Spin selected again after
    // anti-aim off or another yaw mode starts at 0; a shot, a ladder or a grenade (anti-aim
    // skipped for a while, spin still selected) does not restart it.
    inline float g_spin = 0.f, g_spinSpeed = 0.f;
    inline bool  g_spinSel = false;

    // Called from hkCreateMove after the original (while active).
    inline void Run(TickContext& ctx) {
        g_active = false;
        bool spinWas = g_spinSel;
        g_spinSel = g_cfg.aa_enabled && !g_stop && g_cfg.aa_yaw == YawSpin;
        if (!g_cfg.aa_enabled || g_stop || !ctx.cmd.Ok()) return;
        if (g_cfg.aa_pitch == PitchNone && g_cfg.aa_yaw == YawNone) return;
        if (!LocalCanAA(ctx)) return;

        // never while shooting or using: those must go where you actually look
        if (ctx.cmd.Presses(UserCmd::IN_ATTACK | UserCmd::IN_ATTACK2 | UserCmd::IN_USE)) return;

        // ---- pitch ----
        float pitch = NAN;
        switch (g_cfg.aa_pitch) {
            case PitchDown: pitch =  89.f; break;
            case PitchUp:   pitch = -89.f; break;
            case PitchZero: pitch =   0.f; break;
            default: break;
        }

        // ---- yaw (offset from the real view yaw) ----
        // Jitter and spin step once per tick. Run is called on every CreateMove call, and
        // there are several per tick (one per frame); stepping per call made the spin
        // speed scale with the frame rate (measured: 100 deg/tick at 400 fps, 40 at 64
        // fps, set to 20) and froze jitter on one side when a tick had an even number of
        // calls (64 fps: +20 on every tick). (Its own tick memory, not ctx.newTick: the
        // step also comes when anti-aim starts on a later call of a tick.)
        static bool  s_flip = false;
        static int   s_tick = -1;
        int  tick    = ctx.tick;
        bool newTick = tick != s_tick;
        s_tick = tick;
        // yawNext: the offset the next tick will send (same real yaw assumed), for the keys
        // the server starts that tick on (Apply)
        float yawOff = 0.f, yawNext = 0.f;
        switch (g_cfg.aa_yaw) {
            case YawBackward:
                yawOff = yawNext = 180.f + g_cfg.aa_yaw_offset;
                break;
            case YawJitter: {
                if (newTick) s_flip = !s_flip;
                float half = g_cfg.aa_jitter * 0.5f;
                yawOff  = 180.f + g_cfg.aa_yaw_offset + (s_flip ? half : -half);
                yawNext = 180.f + g_cfg.aa_yaw_offset + (s_flip ? -half : half);
                break;
            }
            case YawSpin:
                // The spin starts at offset 0 every time it starts (and when its speed changes),
                // not where an earlier spin left it. The keys can only say 8 directions (45 deg
                // apart), so the walk is off by the offset's distance to the nearest multiple of
                // 45: at speeds that cycle through many offsets that averages out, but at 45 a
                // tick the offset keeps one phase for good. Carried over from a spin at 20 a tick
                // (default) that phase was 15 and the player walked 15 deg off for the whole
                // spin (antiaim spin45: "sent yaw - view 15..165", off by 15.0 in 3 of 5 runs).
                if (!spinWas || g_cfg.aa_spin_speed != g_spinSpeed) { g_spin = 0.f; g_spinSpeed = g_cfg.aa_spin_speed; }
                else if (newTick) g_spin = Normalize(g_spin + g_cfg.aa_spin_speed);
                yawOff  = g_spin;
                yawNext = Normalize(g_spin + g_cfg.aa_spin_speed);
                break;
            default:
                break;
        }

        g_active = Apply(ctx, pitch, yawOff, yawNext);
    }
}
