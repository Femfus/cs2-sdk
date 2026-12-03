#pragma once
#include <cmath>
#include <imgui.h>
#include "../Config.hpp"
#include "../render/Draw.hpp"

namespace Visuals {

    // Aimbot FOV circle at the crosshair. Converts the FOV (degrees from crosshair)
    // to a pixel radius assuming CS2's default 90 deg view fov:
    //   r = tan(fov/2) / tan(viewfov/2) * (screenH/2), tan(45) = 1
    inline void AimFov(int sw, int sh) {
        if (!g_cfg.aimbot_enabled || !g_cfg.aimbot_draw_fov) return;

        constexpr float viewFov = 90.f;
        float deg2rad = 3.14159265f / 180.f;
        float radius = tanf(g_cfg.aimbot_fov * 0.5f * deg2rad)
                     / tanf(viewFov       * 0.5f * deg2rad) * (sh * 0.5f);
        if (radius < 1.f) return;

        ImVec2 center = { sw * 0.5f, sh * 0.5f };
        Draw::DL()->AddCircle(center, radius, Draw::Col(g_cfg.aimbot_fov_col), 96, 1.5f);
    }
}
