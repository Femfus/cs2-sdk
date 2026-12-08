#pragma once
#include <cmath>
#include <Windows.h>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "EntityList.hpp"
#include "Skeleton.hpp"
#include "EntityCache.hpp"
#include "AntiAim.hpp"          // SaveFake, g_stop
#include "../engine/UserCmd.hpp"
#include "../engine/TickContext.hpp"
#include "../engine/Visibility.hpp"
#include "../input/Input.hpp"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef SDK_TESTS
#define SDK_TESTS SDK_DEBUG_CONSOLE   // as tests/Tests.hpp: the test hook below only in test builds
#endif

// Aimbot (ROADMAP R1): runs in CreateMove, after the original has built the command.
//
//   Normal: smoothing scaled by real time (CreateMove runs per frame + per tick). It goes into the command's view
//           angles (so this tick's shot uses it) and into dwViewAngles (so the camera
//           follows). Smoothing no longer depends on the frame rate.
//   Silent: only on ticks where attack is pressed, the command is aimed straight at the
//           target; the camera is left alone. Movement is rotated back so WASD still
//           follows the camera.
//
// In both modes the per-shot input history angles are rewritten too: the server uses
// those for subtick shots, not only the base command's angles.
//
// If the CreateMove hook is missing, Present falls back to the old per-frame RunFrame.
namespace Aimbot {

    inline Vector3 CalcAngle(const Vector3& src, const Vector3& dst) {
        Vector3 delta = dst - src;
        float yaw   =  atan2f(delta.y, delta.x) * (180.f / (float)M_PI);
        float pitch = -atan2f(delta.z, sqrtf(delta.x*delta.x + delta.y*delta.y))
                      * (180.f / (float)M_PI);
        return { pitch, yaw, 0.f };
    }

    // a - b in [-180, 180). Not finite: NaN, so the target is never picked (NaN < best is
    // false) and never aimed at (Clamp). The old while loops never ended on inf.
    inline float AngleDiff(float a, float b) {
        float d = a - b;
        if (!std::isfinite(d)) return NAN;
        d = fmodf(d + 180.f, 360.f);
        if (d < 0.f) d += 360.f;
        return d - 180.f;
    }

    inline float FOVDist(const Vector3& view_ang, const Vector3& target_ang) {
        float dp = AngleDiff(view_ang.x, target_ang.x);
        float dy = AngleDiff(view_ang.y, target_ang.y);
        return sqrtf(dp*dp + dy*dy);
    }

    // One smoothing step toward target (called once per tick, or per frame in the fallback)
    inline void Smooth(Vector3& current, const Vector3& target, float factor) {
        current.x += AngleDiff(target.x, current.x) / factor;
        current.y += AngleDiff(target.y, current.y) / factor;
    }

    inline bool Clamp(Vector3& a) {
        if (!std::isfinite(a.x) || !std::isfinite(a.y)) return false;
        a.x = a.x > 89.f ? 89.f : a.x < -89.f ? -89.f : a.x;
        a.y = AngleDiff(a.y, 0.f);
        a.z = 0.f;
        return true;
    }

    // The head, unless the visibility check says the head is hidden and another part is
    // visible: then that part (chest, stomach, legs, arms in that order, the same hitbox
    // centres the check traced to). Without a fresh visibility result: the head.
    inline Vector3 AimPoint(uintptr_t pawn, int slot) {
        int mask = Visibility::Mask(slot, pawn);
        if (mask > 0 && !(mask & Visibility::Bit(Visibility::Head))) {
            Vector3 pts[Visibility::PartCount];
            uint8_t have = Visibility::PartPoints(pawn, pts);
            for (int k = 0; k < Visibility::PartCount; ++k)
                if (mask & have & Visibility::Bit(k)) return pts[k];
        }
        Vector3 head;
        if (Skeleton::BonePos(pawn, Skeleton::Head, head)) return head;
        Vector3 origin = GetAbsOrigin(pawn);
        if (origin.IsZero()) return {};
        return origin + Vector3(0.f, 0.f, 64.f);
    }

#if SDK_TESTS
    // Test hook (tests/ScenariosRobust.hpp "legit"), like Movement::g_testHold: the aimbot key
    // counts as held until this GetTickCount64() time. A run unfocuses CS2, so the real key
    // never reads down; the run renews it every tick, so it lapses by itself 150 ms after a
    // run stops however it stops. Release builds (SDK_TESTS 0) have none of it.
    inline ULONGLONG g_testKeyUntil = 0;
#endif

    // cmdAttack: the command being built presses attack. With the default key (left mouse)
    // that is the key too: a tap released before this CreateMove call still fires.
    // weaponDef: the active weapon's definition index (read here if < -1).
    inline bool AllowedFor(uintptr_t client_base, uintptr_t local_pawn, bool alive, int weaponDef, bool cmdAttack) {
        if (!g_cfg.aimbot_enabled || !local_pawn || !alive) return false;
        if (g_cfg.rage_enabled) return false;   // the ragebot replaces it while on
        bool keyDown = Input::Down(g_cfg.aimbot_key) ||                       // focus-gated
                       (cmdAttack && g_cfg.aimbot_key == VK_LBUTTON && Input::Focused());
#if SDK_TESTS
        if (g_testKeyUntil && GetTickCount64() < g_testKeyUntil) keyDown = true;
#endif
        if (!keyDown) return false;
        if (weaponDef < -1) weaponDef = GetWeaponDefIndex(GetActiveWeapon(client_base, local_pawn));
        // don't fight the throw when a grenade is out
        if (g_cfg.aimbot_no_nade && IsGrenadeDef(weaponDef)) return false;
        // nothing to aim with a knife or the C4 (user decision 2026-12-07: always, no setting)
        if (IsKnifeDef(weaponDef) || IsC4Def(weaponDef)) return false;
        return true;
    }
    // Present fallback (no TickContext there).
    inline bool Allowed(uintptr_t client_base, uintptr_t local_pawn, bool cmdAttack = false) {
        return AllowedFor(client_base, local_pawn, local_pawn && IsAlive(local_pawn), -2, cmdAttack);
    }

    // C_CSPlayerPawn::m_bGunGameImmunity (bool, resolved by Ragebot::Resolve; 0 = not in the
    // schema: no check). Spawn protection: the player takes no damage, so it is never a target.
    inline uintptr_t m_bGunGameImmunity = 0;
    inline bool Immune(uintptr_t pawn) { return m_bGunGameImmunity && pawn && Read<bool>(pawn + m_bGunGameImmunity); }

    // ---- debug (read by Debug::Tick) ----
    inline volatile LONG g_aimTicks = 0;   // ticks where the command was aimed
    inline int           g_target   = 0;   // slot of the last target, 0 = none

    // Best target within the FOV, using the lock-free per-slot pawn view (game thread safe).
    inline bool PickTarget(uintptr_t local_pawn, const Vector3& cam, const Vector3& view,
                           Vector3& outAng, int& outSlot) {
        int   localTeam = Read<uint8_t>(local_pawn + EO::m_iTeamNum);
        float best      = g_cfg.aimbot_fov;
        outSlot = 0;
        for (int i = 1; i <= 64; ++i) {
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn || pawn == local_pawn || !IsAlive(pawn)) continue;
            // team check: off by itself on a deathmatch / FFA server (mp_teammates_are_enemies 1)
            if (g_cfg.aimbot_team_check && !GameState::IsEnemyTeam(Read<uint8_t>(pawn + EO::m_iTeamNum), localTeam)) continue;
            if (Immune(pawn)) continue;   // spawn protection: no damage
            // behind a wall: skip. Unknown (no trace / stale) still aims, like before.
            if (g_cfg.aimbot_vis_only &&
                Visibility::Get(i, pawn) == Visibility::State::Hidden) continue;

            Vector3 p = AimPoint(pawn, i);
            if (p.IsZero()) continue;
            Vector3 ang = CalcAngle(cam, p);
            float   fov = FOVDist(view, ang);
            if (fov < best) { best = fov; outAng = ang; outSlot = i; }
        }
        return outSlot != 0;
    }

    // Called from hkCreateMove after the original (game thread). Returns true if it aimed.
    inline bool OnCreateMove(TickContext& ctx) {
        g_target = 0;
        if (!ctx.active || AntiAim::g_stop || !ctx.cmd.Ok()) return false;
        // a click pressed and released inside one tick is only in the subtick steps
        bool attacking = ctx.cmd.Presses(UserCmd::IN_ATTACK);
        if (!AllowedFor(ctx.client, ctx.pawn, ctx.alive, ctx.weaponDef, attacking)) return false;
        if (g_cfg.aimbot_silent && !attacking) return false;   // silent only touches shots

        const Vector3& cam  = ctx.eye;
        const Vector3& view = ctx.view;

        Vector3 target; int slot = 0;
        if (!PickTarget(ctx.pawn, cam, view, target, slot)) return false;

        Vector3 aim = target;
        if (!g_cfg.aimbot_silent) {
            float factor = g_cfg.aimbot_smooth < 1.f ? 1.f : g_cfg.aimbot_smooth;
            // CreateMove is called every frame plus once per tick (measured: calls/s = fps + 64),
            // so a fixed step per call would depend on the frame rate again. Scale the step by
            // the real time since the last call: "Smooth" = the step for one 64-tick interval.
            static LARGE_INTEGER s_last{}, s_freq{};
            if (!s_freq.QuadPart) QueryPerformanceFrequency(&s_freq);
            LARGE_INTEGER now; QueryPerformanceCounter(&now);
            double dt = s_last.QuadPart ? double(now.QuadPart - s_last.QuadPart) / double(s_freq.QuadPart) : 1.0 / 64.0;
            s_last = now;
            if (dt <= 0.0 || dt > 0.1) dt = 1.0 / 64.0;   // first call of a new hold, or a stall
            float step = 1.f - powf(1.f - 1.f / factor, float(dt * 64.0));
            aim = view;
            aim.x += AngleDiff(target.x, view.x) * step;
            aim.y += AngleDiff(target.y, view.y) * step;
        }
        if (!Clamp(aim)) return false;

        // base + every input history entry (the server uses those for subtick shots), the
        // subtick mouse deltas stripped (they would re-add the pre-aim movement)
        Vector3 real;
        if (!ctx.cmd.SetViewAngles(aim.x, aim.y, UserCmd::ViewHistory | UserCmd::ViewStrip, &real)) return false;
        if (g_cfg.aimbot_silent) { ctx.cmd.FixMovement(real.y, aim.y); AntiAim::SaveFake(view.x, view.y, aim.x, aim.y); }
        else                     Write<Vector3>(ctx.client + offsets::client::dwViewAngles, aim);

        g_target = slot;
        InterlockedIncrement(&g_aimTicks);
        return true;
    }

    // Fallback when the CreateMove hook is not installed: old per-frame path (Present).
    inline void RunFrame(uintptr_t client_base, uintptr_t local_pawn) {
        if (!Allowed(client_base, local_pawn)) return;
        Vector3 cam  = GetAbsOrigin(local_pawn) + Read<Vector3>(local_pawn + EO::m_vecViewOffset);
        Vector3 view = Read<Vector3>(client_base + offsets::client::dwViewAngles);
        Vector3 target; int slot = 0;
        if (!PickTarget(local_pawn, cam, view, target, slot)) return;
        float factor = g_cfg.aimbot_smooth < 1.f ? 1.f : g_cfg.aimbot_smooth;
        Smooth(view, target, factor);
        if (!Clamp(view)) return;
        Write<Vector3>(client_base + offsets::client::dwViewAngles, view);
    }
}
