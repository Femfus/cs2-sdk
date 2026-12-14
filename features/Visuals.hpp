#pragma once
#include <cmath>
#include <imgui.h>
#include "../Config.hpp"
#include "../render/Draw.hpp"
#include "../math/Matrix.hpp"

namespace Visuals {

    // Aimbot FOV circle at the crosshair. Converts the FOV (degrees from crosshair, the
    // same angle the aimbot compares with FOVDist, so it is already the half-angle) to a
    // pixel radius:  r = tan(fov) / tanHalfVFov * (screenH/2).
    // tanHalfVFov is the camera's real one (scope zoom, fov changes), taken from the view
    // matrix: row 1 is the up axis scaled by 1/tanHalfVFov, row 3 the forward axis (length 1).
    // Without a usable matrix: CS2's fov 90 (horizontal at 4:3, i.e. tan = 0.75 vertical).
    inline void AimFovTan(int sw, int sh, float tanHalfVFov) {
        if (!g_cfg.aimbot_enabled || !g_cfg.aimbot_draw_fov) return;
        if (!(g_cfg.aimbot_fov < 89.f)) return;   // tan blows up near 90 (circle covers the screen anyway)
        if (!(tanHalfVFov > 0.01f && tanHalfVFov < 10.f)) tanHalfVFov = 0.75f;   // tan(45deg) * 3/4

        float deg2rad = 3.14159265f / 180.f;
        float radius = tanf(g_cfg.aimbot_fov * deg2rad) / tanHalfVFov * (sh * 0.5f);
        if (radius < 1.f) return;

        ImVec2 center = { sw * 0.5f, sh * 0.5f };
        Draw::DL()->AddCircle(center, radius, Draw::Col(g_cfg.aimbot_fov_col), 96, 1.5f);
    }

    inline void AimFov(const Matrix4x4& vm, int sw, int sh) {
        float up  = sqrtf(vm[1][0] * vm[1][0] + vm[1][1] * vm[1][1] + vm[1][2] * vm[1][2]);
        float fwd = sqrtf(vm[3][0] * vm[3][0] + vm[3][1] * vm[3][1] + vm[3][2] * vm[3][2]);
        AimFovTan(sw, sh, up > 1e-6f && std::isfinite(up) && std::isfinite(fwd) ? fwd / up : 0.f);
    }

    // no view matrix at hand: assumes fov 90
    inline void AimFov(int sw, int sh) { AimFovTan(sw, sh, 0.75f); }
}
