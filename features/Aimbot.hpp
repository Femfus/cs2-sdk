#pragma once
#include <cmath>
#include <Windows.h>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "../offsets/Runtime.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "EntityList.hpp"
#include "Skeleton.hpp"
#include "EntityCache.hpp"
#include "AntiAim.hpp"          // RefreshCrc, FixMovement, StripViewDeltas, Normalize
#include "../engine/Visibility.hpp"
#include "../input/Input.hpp"

#ifndef M_PI
#define M_PI 3.14159265358979323846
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

    // cmdAttack: the command being built presses attack. With the default key (left mouse)
    // that is the key too: a tap released before this CreateMove call still fires.
    inline bool Allowed(uintptr_t client_base, uintptr_t local_pawn, bool cmdAttack = false) {
        if (!g_cfg.aimbot_enabled || !local_pawn || !IsAlive(local_pawn)) return false;
        if (g_cfg.rage_enabled) return false;   // the ragebot replaces it while on
        bool keyDown = Input::Down(g_cfg.aimbot_key) ||                       // focus-gated
                       (cmdAttack && g_cfg.aimbot_key == VK_LBUTTON && Input::Focused());
        if (!keyDown) return false;
        // don't fight the throw when a grenade is out
        if (g_cfg.aimbot_no_nade &&
            IsGrenadeDef(GetWeaponDefIndex(GetActiveWeapon(client_base, local_pawn)))) return false;
        return true;
    }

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
            if (g_cfg.aimbot_team_check && Read<uint8_t>(pawn + EO::m_iTeamNum) == localTeam) continue;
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

    // Writes the angles into the base command and every input history entry. `touched` is
    // set before the first write, so a fault halfway still gets the CRC refreshed.
    inline bool WriteCmdSeh(void* cmd, const Vector3& ang, float& realYawOut, volatile bool& touched) {
        __try {
            uintptr_t c = reinterpret_cast<uintptr_t>(cmd);
            auto* pb   = reinterpret_cast<CSGOUserCmdPB*>(c + 0x10);
            auto* base = pb->base;
            if (!base || !base->viewangles) return false;
            touched = true;

            realYawOut = base->viewangles->y;
            base->viewangles->x = ang.x;
            base->viewangles->y = ang.y;
            base->viewangles->has_bits |= CMSGQANGLE_BITS_X | CMSGQANGLE_BITS_Y;
            base->has_bits |= CBASEUSERCMDPB_BITS_VIEWANGLES;

            int n = pb->input_history.current_size;
            auto* rep = pb->input_history.rep;
            if (rep && n > 0 && n <= 64) {
                for (int i = 0; i < n; ++i) {
                    CSGOInputHistoryEntryPB* e = rep->elements[i];
                    if (!e || !e->view_angles) continue;
                    e->view_angles->x = ang.x;
                    e->view_angles->y = ang.y;
                    e->view_angles->has_bits |= CMSGQANGLE_BITS_X | CMSGQANGLE_BITS_Y;
                    e->has_bits |= CSGOINPUTHISTORYENTRYPB_BITS_VIEW_ANGLES;
                }
            }
            // the subtick mouse deltas would otherwise re-add the pre-aim movement
            AntiAim::StripViewDeltas(base);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    inline void FixMoveSeh(void* cmd, float realYaw, float sentYaw) {
        __try {
            auto* base = *reinterpret_cast<CBaseUserCmdPB**>(reinterpret_cast<uintptr_t>(cmd) + AntiAim::kCmdBase);
            if (base) AntiAim::FixMovement(cmd, base, realYaw, sentYaw);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // Called from hkCreateMove after the original (game thread). Returns true if it aimed.
    inline bool OnCreateMove(void* input, void* cmd, bool active) {
        g_target = 0;
        if (!active || AntiAim::g_stop || !input || !cmd) return false;
        uintptr_t client_base = Offsets::ClientBase();
        uintptr_t local_pawn  = GetLocalPawn(client_base);
        // a click pressed and released inside one tick is only in the subtick steps
        bool attacking = AntiAim::PressesSeh(cmd, AntiAim::IN_ATTACK);
        if (!Allowed(client_base, local_pawn, attacking)) return false;
        if (g_cfg.aimbot_silent && !attacking) return false;   // silent only touches shots

        Vector3 cam  = GetAbsOrigin(local_pawn) + Read<Vector3>(local_pawn + EO::m_vecViewOffset);
        Vector3 view = Read<Vector3>(client_base + offsets::client::dwViewAngles);

        Vector3 target; int slot = 0;
        if (!PickTarget(local_pawn, cam, view, target, slot)) return false;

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

        float realYaw = 0.f;
        volatile bool touched = false;
        if (!WriteCmdSeh(cmd, aim, realYaw, touched)) {
            if (touched) AntiAim::RefreshCrc(input, cmd);
            return false;
        }
        if (g_cfg.aimbot_silent) { FixMoveSeh(cmd, realYaw, aim.y); AntiAim::SaveFake(view.x, view.y, aim.x, aim.y); }
        else                     Write<Vector3>(client_base + offsets::client::dwViewAngles, aim);
        AntiAim::RefreshCrc(input, cmd);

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
