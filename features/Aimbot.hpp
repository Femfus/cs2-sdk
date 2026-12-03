#pragma once
#include <cmath>
#include <Windows.h>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "../engine/Visibility.hpp"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace Aimbot {

    inline Vector3 CalcAngle(const Vector3& src, const Vector3& dst) {
        Vector3 delta = dst - src;
        float yaw   =  atan2f(delta.y, delta.x) * (180.f / (float)M_PI);
        float pitch = -atan2f(delta.z, sqrtf(delta.x*delta.x + delta.y*delta.y))
                      * (180.f / (float)M_PI);
        return { pitch, yaw, 0.f };
    }

    inline float AngleDiff(float a, float b) {
        float d = a - b;
        while (d >  180.f) d -= 360.f;
        while (d < -180.f) d += 360.f;
        return d;
    }

    inline float FOVDist(const Vector3& view_ang, const Vector3& target_ang) {
        float dp = AngleDiff(view_ang.x, target_ang.x);
        float dy = AngleDiff(view_ang.y, target_ang.y);
        return sqrtf(dp*dp + dy*dy);
    }

    // Smooth view angles toward target by one step (call each frame while held)
    inline void Smooth(Vector3& current, const Vector3& target, float factor) {
        current.x += AngleDiff(target.x, current.x) / factor;
        current.y += AngleDiff(target.y, current.y) / factor;
    }

    inline void Run(uintptr_t client_base, uintptr_t local_pawn) {
        if (!g_cfg.aimbot_enabled) return;
        if (!(GetAsyncKeyState(g_cfg.aimbot_key) & 0x8000)) return;
        if (!local_pawn) return;

        // don't fight the throw when a grenade is out
        if (g_cfg.aimbot_no_nade) {
            uintptr_t wpn = GetActiveWeapon(client_base, local_pawn);
            if (IsGrenadeDef(GetWeaponDefIndex(wpn))) return;
        }

        Vector3 cam = GetAbsOrigin(local_pawn) + Read<Vector3>(local_pawn + EO::m_vecViewOffset);

        // current view angles
        Vector3 view_ang = Read<Vector3>(client_base + offsets::client::dwViewAngles);

        int   best_ent  = -1;
        float best_fov  = g_cfg.aimbot_fov;
        Vector3 best_ang;

        for (const CachedPlayer& pl : EntityCache::Alive()) {
            if (g_cfg.aimbot_team_check && !pl.enemy) continue;
            // behind a wall: skip. Unknown (no trace / stale) still aims, like before.
            if (g_cfg.aimbot_vis_only &&
                Visibility::Get(pl.slot, pl.pawn) == Visibility::State::Hidden) continue;
            const uintptr_t ent = pl.pawn;
            const int       i   = pl.slot;

            Vector3 head;
            if (!GetBonePos(ent, Bones::HEAD, head) || head.IsZero()) {
                Vector3 origin = pl.origin;
                if (origin.IsZero()) continue;
                head = origin + Vector3(0.f, 0.f, 76.f);
            }

            Vector3 target_ang = CalcAngle(cam, head);
            float   fov        = FOVDist(view_ang, target_ang);

            if (fov < best_fov) {
                best_fov = fov;
                best_ang = target_ang;
                best_ent = i;
            }
        }

        if (best_ent < 0) return;

        // apply with smoothing
        // factor < 1 would overshoot, 0 would divide by zero
        float factor = g_cfg.aimbot_smooth < 1.f ? 1.f : g_cfg.aimbot_smooth;
        Smooth(view_ang, best_ang, factor);
        if (!std::isfinite(view_ang.x) || !std::isfinite(view_ang.y)) return;
        view_ang.x = view_ang.x > 89.f ? 89.f : view_ang.x < -89.f ? -89.f : view_ang.x;
        view_ang.y = AngleDiff(view_ang.y, 0.f); // normalise to [-180, 180]
        view_ang.z = 0.f;
        Write<Vector3>(client_base + offsets::client::dwViewAngles, view_ang);
    }
}
