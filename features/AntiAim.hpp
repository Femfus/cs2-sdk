#pragma once
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstring>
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
    inline int   g_waterTick = -1;           // the last tick a call saw the player in water (LocalCanAA)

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
    //
    // Online (HvH server, real latency; log of 2026-12-05) the camera was pulled down: the
    // copy is not tied to "the first call on a new command" there. Prediction re-runs the
    // commands the server has not acknowledged yet whenever a packet comes in, and they carry
    // the angles they were sent with, so an OLDER fake can land in the camera, on any call,
    // also between two calls on the same command (which the check above skipped); and the
    // mouse adds its delta to a copied fake before we see it, so an exact compare with the
    // last fake missed it. Then the camera stayed on pitch 89 and every later "real" angle
    // was built from it. So, on EVERY call (RestoreView):
    //   - exact match with any of the last kRing fake angle pairs sent (any command), or
    //   - within kTol of anti-aim's newest fake (sent in the last kTolMs) on both axes, closer
    //     to it than to the real view, and that fake at least 2 x kTol away from the real view
    //     on one axis (so a camera merely near a fake that is near the real view, or a flick
    //     toward a silent-aim target, is never touched),
    // -> the camera goes back to the real view (+ the mouse delta on top of the fake, in the
    // tolerant case). The real view is the camera as the last call left it (NoteView).
    // g_camLeaks counts the restores that came on a later call of the same command (the
    // online case); g_leakFrames the frames Present saw a fake in the camera (SampleCamera:
    // what could reach the screen). tests/Scenarios.hpp "antiaim" (fakelag=N) checks both.
    constexpr int   kRing = 64;          // ~1 s of commands at 64 tick
    constexpr float kTol  = 12.f;        // deg: a mouse delta between the copy and our check
    constexpr ULONGLONG kTolMs = 250;
    constexpr float kSmallTol = 6.f;     // deg: the small-turn rule's limit (PutBack)
    inline float     g_aaFakeX = 0.f, g_aaFakeY = 0.f;  // anti-aim's newest sent angles
    inline ULONGLONG g_aaFakeMs = 0;
    inline std::atomic<ULONGLONG> g_lastFakeMs{ 0 };   // when any fake was last sent
    inline std::atomic<uint64_t> g_ring[kRing] = {};   // packed (pitch, yaw) floats; 0 = empty
    inline std::atomic<int>      g_ringPos{ 0 };
    inline std::atomic<ULONGLONG> g_ringMs[kRing] = {};  // when each was last sent
    constexpr ULONGLONG kRingMs = 1000;
    inline bool  g_viewKnown = false;
    inline float g_viewX = 0.f, g_viewY = 0.f;         // the real camera at the end of the last call
    inline volatile LONG g_camLeaks = 0;               // restores on a later call of the same command
    inline volatile LONG g_tolRestores = 0;            // restores by the tolerance rule (mouse delta on a fake)
    inline volatile LONG g_leakFrames = 0;             // frames Present saw a sent fake in the camera
    inline volatile LONG g_viewFixes  = 0;             // restores in OverrideView (a fake about to be drawn)
    // the angles each frame is drawn with (CViewSetup after OverrideView): a sent fake, the
    // real view, or something else (a mouse move since CreateMove, an aim)
    inline volatile LONG g_drawnLeaks = 0, g_drawnReal = 0, g_drawnOther = 0;
    constexpr uintptr_t kViewSetupAngles = 0x4B8;      // CViewSetup angles (QAngle)
    // the newest fake of any sender (the classic strafer turns the base yaw a few degrees)
    inline float     g_newFakeX = 0.f, g_newFakeY = 0.f;
    inline ULONGLONG g_newFakeMs = 0;
    inline const char*   g_why = "off";                // why anti-aim did not apply on the last call
    inline bool  g_fakeSent = false, g_savedThisCall = false, g_checkStale = false;
    inline void* g_fakeCmd = nullptr;      // command the last fake angles went into
    inline void* g_curCmd  = nullptr;      // command of the current call
    inline void* g_prevCmd = nullptr;      // command of the previous call
    inline float g_realX = 0.f, g_realY = 0.f, g_fakeX = 0.f, g_fakeY = 0.f;
    inline volatile bool g_stop = false;   // set by eject: send real angles from now on
    inline volatile LONG g_restores = 0;   // debug: times the camera had to be put back
    inline volatile LONG g_staleFixes = 0; // debug: commands started from fake angles

    inline float Normalize(float a) {
        if (!std::isfinite(a)) return 0.f;
        a = fmodf(a + 180.f, 360.f);
        if (a < 0.f) a += 360.f;
        return a - 180.f;
    }

    inline uint64_t Pack(float x, float y) {
        uint32_t a, b; memcpy(&a, &x, 4); memcpy(&b, &y, 4);
        return ((uint64_t)a << 32) | b;
    }
    inline void Unpack(uint64_t v, float& x, float& y) {
        uint32_t a = (uint32_t)(v >> 32), b = (uint32_t)v; memcpy(&x, &a, 4); memcpy(&y, &b, 4);
    }

    // Both components must match (UserCmd::SameAngles, 0.01 deg: copies are exact) so a
    // camera the game or the user moved (setang, teleport, spawn) is left alone.
    using UserCmd::SameAngles;

    inline void SaveFake(float realX, float realY, float fakeX, float fakeY) {
        if (!g_savedThisCall) { g_realX = realX; g_realY = realY; g_savedThisCall = true; }
        g_fakeX = fakeX; g_fakeY = fakeY;    // the last writer's angles are what gets sent
        g_fakeSent = true;
        g_fakeCmd  = g_curCmd;
        g_lastFakeMs.store(GetTickCount64(), std::memory_order_relaxed);
        // remember it (not when it is the real view itself: nothing to undo then)
        if (!SameAngles(fakeX, fakeY, realX, realY)) {
            g_newFakeX = fakeX; g_newFakeY = fakeY; g_newFakeMs = GetTickCount64();
            int last = (g_ringPos.load(std::memory_order_relaxed) + kRing - 1) % kRing;
            uint64_t p = Pack(fakeX, fakeY);
            if (g_ring[last].load(std::memory_order_relaxed) != p) {
                int pos = g_ringPos.load(std::memory_order_relaxed);
                g_ringMs[pos].store(g_newFakeMs, std::memory_order_relaxed);
                g_ring[pos].store(p, std::memory_order_relaxed);
                g_ringPos.store((pos + 1) % kRing, std::memory_order_release);
            } else {
                g_ringMs[last].store(g_newFakeMs, std::memory_order_relaxed);
            }
        }
    }

    // Index of a remembered fake the angles are exactly on, -1 none. Any thread. Only fakes
    // sent in the last kRingMs: the game copies the angles of commands still in flight, and
    // an old fake (the classic strafer sends one a tick, a few degrees off the view) could
    // otherwise match a real view the player later turned to (online_move.txt run 3:
    // 296 frames counted as drawn with a fake while the strafer ran and the view turned).
    inline int MatchFake(float x, float y, float* fx = nullptr, float* fy = nullptr) {
        ULONGLONG now = GetTickCount64();
        for (int i = 0; i < kRing; ++i) {
            uint64_t p = g_ring[i].load(std::memory_order_relaxed);
            if (!p) continue;
            if (now - g_ringMs[i].load(std::memory_order_relaxed) > kRingMs) continue;
            float a, b; Unpack(p, a, b);
            if (SameAngles(x, y, a, b)) { if (fx) *fx = a; if (fy) *fy = b; return i; }
        }
        return -1;
    }

    inline float AngDiff(float a, float b) { float d = fmodf(a - b + 540.f, 360.f) - 180.f; return d; }

    // End of hkCreateMove: the camera as this call leaves it is the real view (nothing of
    // ours puts a fake there; the legit aimbot's non-silent aim is real).
    inline void NoteView(uintptr_t client_base) {
        if (!client_base) return;
        Vector3 v = Read<Vector3>(client_base + offsets::client::dwViewAngles);
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) return;
        if (MatchFake(v.x, v.y) >= 0) return;   // should not happen: keep the last good one
        g_viewX = v.x; g_viewY = v.y; g_viewKnown = true;
    }

    // Present (render thread), every frame: a remembered fake in the camera now?
    inline void SampleCamera(uintptr_t client_base) {
        ULONGLONG lf = g_lastFakeMs.load(std::memory_order_relaxed);
        if (!client_base || !lf || GetTickCount64() - lf > 2000) return;
        Vector3 v = Read<Vector3>(client_base + offsets::client::dwViewAngles);
        if (!g_viewKnown || SameAngles(v.x, v.y, g_viewX, g_viewY)) return;
        if (MatchFake(v.x, v.y) >= 0) InterlockedIncrement(&g_leakFrames);
    }

    // OverrideView, after the original (game thread): the angles this frame is drawn with.
    // CViewSetup +0x4B8 = angles: ClientModeShared::OverrideView (client+0xD004A0, build
    // 2000951) writes sv_freeze_camera_origin to +0x4A0 and sv_freeze_camera_angles to +0x4B8.
    // Present (SampleCamera, g_leakFrames) reads the camera after the frame is drawn: online
    // the game copies the sent angles into it after the view setup and the next CreateMove
    // puts it back (log of 2026-12-05 14:38: 259 such frames, 0 seen in OverrideView), so
    // those are not what the screen shows. g_drawnReal > 0 also shows the offset is right.
    inline Vector3 g_drawnOrigin{};   // CViewSetup origin (+0x4A0) of the last frame (debug)
    inline void SampleDrawn(const void* viewSetup) {
        if (viewSetup) g_drawnOrigin = Read<Vector3>(reinterpret_cast<uintptr_t>(viewSetup) + 0x4A0);
        ULONGLONG lf = g_lastFakeMs.load(std::memory_order_relaxed);
        if (!viewSetup || !g_viewKnown || !lf || GetTickCount64() - lf > 2000) return;
        Vector3 a = Read<Vector3>(reinterpret_cast<uintptr_t>(viewSetup) + kViewSetupAngles);
        if (!std::isfinite(a.x) || !std::isfinite(a.y)) return;
        if (MatchFake(a.x, a.y) >= 0) InterlockedIncrement(&g_drawnLeaks);
        else if (SameAngles(a.x, a.y, g_viewX, g_viewY)) InterlockedIncrement(&g_drawnReal);
        else InterlockedIncrement(&g_drawnOther);
    }

    // Forget the remembered fakes (anti-aim / silent aim off, eject, map change).
    inline void ClearFakes() {
        for (auto& e : g_ring) e.store(0, std::memory_order_relaxed);
    }

    // The camera on a sent fake? Then back on the real view (+ the mouse delta on top of the
    // fake, in the tolerant cases). Game thread. `where`: 0 CreateMove (newCmd: the first call
    // on a command), 1 OverrideView. True if it wrote the camera.
    //   exact: any of the last kRing fakes;
    //   anti-aim: within kTol of its newest fake (sent in the last kTolMs) on both axes, closer
    //     to it than to the real view, and that fake at least 2 x kTol away on one axis;
    //   small yaw turns (the classic strafer, at most 22.5 deg): the newest fake of any sender
    //     with the real pitch, yaw at least 2 deg off; camera pitch within 1 deg of it and yaw
    //     within a third of that gap (at most kSmallTol) of the fake (a real mouse turn that
    //     size in one frame is a flick; it would lose one frame of turn, nothing more).
    inline bool PutBack(uintptr_t client_base, int where, bool newCmd) {
        uintptr_t va = client_base + offsets::client::dwViewAngles;
        Vector3 v = Read<Vector3>(va);
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) return false;
        if (g_viewKnown && SameAngles(v.x, v.y, g_viewX, g_viewY)) return false;   // on the real view

        float fx = 0.f, fy = 0.f, dx = 0.f, dy = 0.f;
        bool hit = MatchFake(v.x, v.y, &fx, &fy) >= 0;
        bool tol = false;
        ULONGLONG now = GetTickCount64();
        if (!hit && g_viewKnown && g_aaFakeMs && now - g_aaFakeMs <= kTolMs) {
            // anti-aim's newest fake + a mouse delta
            fx = g_aaFakeX; fy = g_aaFakeY;
            dx = v.x - fx; dy = AngDiff(v.y, fy);
            float rx = v.x - g_viewX, ry = AngDiff(v.y, g_viewY);
            float gapX = fabsf(fx - g_viewX), gapY = fabsf(AngDiff(fy, g_viewY));
            tol = fabsf(dx) <= kTol && fabsf(dy) <= kTol &&
                  (gapX >= 2.f * kTol || gapY >= 2.f * kTol) &&
                  fabsf(dx) + fabsf(dy) < fabsf(rx) + fabsf(ry);
        }
        if (!hit && !tol && g_viewKnown && g_newFakeMs && now - g_newFakeMs <= kTolMs &&
            fabsf(g_newFakeX - g_viewX) < 0.01f) {
            float gapY = fabsf(AngDiff(g_newFakeY, g_viewY));
            float ddx = v.x - g_newFakeX, ddy = AngDiff(v.y, g_newFakeY);
            float lim = gapY / 3.f < kSmallTol ? gapY / 3.f : kSmallTol;
            if (gapY >= 2.f && fabsf(ddx) <= 1.f && fabsf(ddy) <= lim) {
                tol = true; fx = g_newFakeX; fy = g_newFakeY; dx = ddx; dy = ddy;
            }
        }
        if (!hit && !tol) return false;
        float nx = g_viewX + (tol ? dx : 0.f), ny = g_viewY + (tol ? dy : 0.f);
        if (nx > 89.f) nx = 89.f;
        if (nx < -89.f) nx = -89.f;
        v.x = nx; v.y = Normalize(ny);
        Write<Vector3>(va, v);
        InterlockedIncrement(&g_restores);
        if (tol) InterlockedIncrement(&g_tolRestores);
        if (where == 1) InterlockedIncrement(&g_viewFixes);
        else if (!newCmd) InterlockedIncrement(&g_camLeaks);
        static ULONGLONG s_log = 0;
        if (now - s_log >= 2000) {
            s_log = now;
            Log::Info("[aa] camera was on sent angles (%.1f %.1f, %s%s): put back on the real view (%.1f %.1f)  restores=%ld same-cmd=%ld tol=%ld view=%ld",
                      fx, fy, tol ? "+ mouse delta" : "exact",
                      where == 1 ? ", before drawing" : (newCmd ? "" : ", mid-command"),
                      v.x, v.y, (long)g_restores, (long)g_camLeaks, (long)g_tolRestores, (long)g_viewFixes);
        }
        return true;
    }

    // Start of hkCreateMove, before the original (no TickContext yet). Every call.
    inline void RestoreView(uintptr_t client_base, void* cmd) {
        g_savedThisCall = false;
        g_checkStale    = false;
        g_curCmd        = cmd;
        bool newCmd = cmd != g_prevCmd;
        g_prevCmd = cmd;
        if (!client_base) return;
        // the first call on a new command may have been handed fake angles (FixStaleCmd)
        if (newCmd) g_checkStale = true;
        if (cmd != g_fakeCmd) g_fakeSent = false;
        if (!g_viewKnown) { g_viewX = g_realX; g_viewY = g_realY; }
        PutBack(client_base, 0, newCmd);
    }

    // OverrideView (game thread, every frame, before the view is set up from the camera).
    // Online the game copies the sent command's angles into the camera after CreateMove
    // returns (prediction of the commands in flight; online_move.txt on dm_nixware_mirage_d:
    // 120 frames in 4 s with a fake in the camera at Present though every CreateMove restored
    // it): this is the last point before that frame is drawn.
    inline void RestoreCamera(uintptr_t client_base) {
        if (!client_base || !g_viewKnown) return;
        ULONGLONG lf = g_lastFakeMs.load(std::memory_order_relaxed);
        if (!lf || GetTickCount64() - lf > 2000) return;
        PutBack(client_base, 1, false);
    }

    // hkCreateMove, right after the context is built: the first call on a new command may
    // have been handed earlier fake angles (see RestoreView; online: any of the last kRing).
    // The command's angles (base and the history entries that hold them) go back to the
    // camera's, unless the camera says those angles too. Only on the first call of a
    // command: later calls of it may legitimately carry this tick's own aim (a ragebot press
    // keeps its angles over the tick's calls).
    inline void FixStaleCmd(TickContext& ctx) {
        if (!ctx.client || !ctx.cmd.cmd || ctx.cmd.cmd != g_curCmd) return;
        // The original itself may have put a sent angle into the camera (a copy inside the
        // call): back to the real view now, and the command it built from it too (any call).
        {
            float fx, fy;
            if (g_viewKnown && MatchFake(ctx.view.x, ctx.view.y, &fx, &fy) >= 0 && !SameAngles(fx, fy, g_viewX, g_viewY)) {
                Vector3 v = ctx.view;
                v.x = g_viewX; v.y = g_viewY;
                Write<Vector3>(ctx.client + offsets::client::dwViewAngles, v);
                ctx.cmd.ReplaceViewAngles(fx, fy, v.x, v.y);
                ctx.view = v;
                InterlockedIncrement(&g_restores);
                InterlockedIncrement(&g_camLeaks);
                static ULONGLONG s_log = 0;
                if (GetTickCount64() - s_log >= 2000) {
                    s_log = GetTickCount64();
                    Log::Info("[aa] the game put sent angles (%.1f %.1f) into the camera during CreateMove: put back (%.1f %.1f)", fx, fy, v.x, v.y);
                }
            }
        }
        if (!g_checkStale) return;
        g_checkStale = false;
        Vector3 ca;
        if (!ctx.cmd.ViewAngles(ca)) return;
        float fx, fy;
        if (MatchFake(ca.x, ca.y, &fx, &fy) < 0) return;
        if (SameAngles(ctx.view.x, ctx.view.y, fx, fy)) return;   // camera says so too
        if (ctx.cmd.ReplaceViewAngles(fx, fy, ctx.view.x, ctx.view.y))
            InterlockedIncrement(&g_staleFixes);
    }

    inline bool LocalCanAA(const TickContext& ctx) {
        if (!ctx.pawn || !ctx.alive) return false;
        uint8_t mt = Read<uint8_t>(ctx.pawn + m_MoveType);
        if (mt == MOVETYPE_NOCLIP || mt == MOVETYPE_OBSERVER || mt == MOVETYPE_LADDER) return false;
        // swimming follows the sent angles (m_flWaterLevel). Per tick, not per call: at the
        // waterline the client's re-prediction flips the level within one tick (measured
        // 2026-12-08, move_env pool: first call 0.008 / 0.016, the last call 0.000), and the
        // last call's command is the one sent, so a tick seen wet on any call stays off.
        if (InWater(ctx.pawn)) { g_waterTick = ctx.tick; return false; }
        if (ctx.tick >= 0 && ctx.tick == g_waterTick) return false;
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
        g_aaFakeX = g_sentPitch; g_aaFakeY = g_sentYaw; g_aaFakeMs = GetTickCount64();
        return true;
    }

    // Why anti-aim did not apply (debug: one line per change, at most one a second).
    inline void SetWhy(const char* why) {
        g_why = why;
        static const char* s_logged = nullptr;
        static ULONGLONG s_t = 0;
        if (why == s_logged || !g_cfg.aa_enabled) return;
        ULONGLONG now = GetTickCount64();
        if (now - s_t < 1000) return;
        s_t = now; s_logged = why;
        Log::Info("[aa] %s", why);
    }
    // Spin state: the offset this tick, the speed it was stepped with, and whether spin was
    // the selected mode on the last Run call (anti-aim on, yaw Spin). Spin selected again after
    // anti-aim off or another yaw mode starts at 0; a shot, a ladder or a grenade (anti-aim
    // skipped for a while, spin still selected) does not restart it.
    inline float g_spin = 0.f, g_spinSpeed = 0.f;
    inline bool  g_spinSel = false;

    // Called from hkCreateMove after the original (while active). `buttonsAct`: the command's
    // attack / attack2 / use acts on this tick (features/AttackTick.hpp: a shot can go out, a
    // knife hit, alt fire, use), `actsWhy` the debug line for it (a string literal: SetWhy
    // compares pointers).
    inline void Run(TickContext& ctx, bool buttonsAct, const char* actsWhy) {
        g_active = false;
        bool spinWas = g_spinSel;
        g_spinSel = g_cfg.aa_enabled && !g_stop && g_cfg.aa_yaw == YawSpin;
        if (!g_cfg.aa_enabled) { g_why = "off"; return; }
        if (g_stop) { SetWhy("inactive: ejecting"); return; }
        if (!ctx.cmd.Ok()) { SetWhy("inactive: no command"); return; }
        if (g_cfg.aa_pitch == PitchNone && g_cfg.aa_yaw == YawNone) { SetWhy("inactive: pitch and yaw both Off"); return; }
        if (!ctx.pawn || !ctx.alive) { SetWhy("inactive: dead / no pawn"); return; }
        if (!LocalCanAA(ctx)) { SetWhy(IsGrenadeDef(ctx.weaponDef) ? "inactive: grenade out" : (g_waterLevel > kWaterSkip || ctx.tick == g_waterTick) ? "inactive: in water" : "inactive: noclip / ladder / observer"); return; }

        // never on a tick a shot / hit / use goes out: those must go where you actually look.
        // Only those ticks: a button merely held (an AWP cycling its bolt, an empty clip, M2 for
        // the scope) used to turn anti-aim off for as long as it was down (Presses = held).
        if (buttonsAct) { SetWhy(actsWhy ? actsWhy : "inactive: attack / use acts this tick"); return; }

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
        SetWhy(g_active ? "active" : "inactive: command angles / movement fix failed");
    }
}
