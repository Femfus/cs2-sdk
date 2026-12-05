#pragma once
#include <cmath>
#include <imgui.h>
#include "../Config.hpp"
#include "../render/Draw.hpp"

namespace Visuals {

    // Aimbot FOV circle at the crosshair. Converts the FOV (degrees from crosshair, the
    // same angle the aimbot compares with FOVDist, so it is already the half-angle) to a
    // pixel radius. CS2's fov 90 is horizontal at 4:3, i.e. vertical half-angle
    // tan = 0.75 regardless of aspect (Hor+):
    //   r = tan(fov) / 0.75 * (screenH/2)
    inline void AimFov(int sw, int sh) {
        if (!g_cfg.aimbot_enabled || !g_cfg.aimbot_draw_fov) return;
        if (!(g_cfg.aimbot_fov < 89.f)) return;   // tan blows up near 90 (circle covers the screen anyway)

        constexpr float kTanHalfVFov = 0.75f; // tan(45deg) * 3/4
        float deg2rad = 3.14159265f / 180.f;
        float radius = tanf(g_cfg.aimbot_fov * deg2rad) / kTanHalfVFov * (sh * 0.5f);
        if (radius < 1.f) return;

        ImVec2 center = { sw * 0.5f, sh * 0.5f };
        Draw::DL()->AddCircle(center, radius, Draw::Col(g_cfg.aimbot_fov_col), 96, 1.5f);
    }
}
