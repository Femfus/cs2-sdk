#pragma once
#include "../Config.hpp"
#include "../render/Draw.hpp"
#include "../math/W2S.hpp"
#include "../offsets/offsets.hpp"
#include "EntityList.hpp"

namespace ESP {

    inline void Run(uintptr_t client_base, uintptr_t local_pawn,
                    const Matrix4x4& vm, int sw, int sh)
    {
        if (!g_cfg.esp_enabled) return;

        int local_team = local_pawn
            ? Read<uint8_t>(local_pawn + EO::m_iTeamNum) : -1;

        for (int i = 1; i <= 64; ++i) {
            uintptr_t ent = GetPawnFromController(client_base, GetEntityByIndex(client_base, i));
            if (!ent || ent == local_pawn) continue;
            if (!IsAlive(ent)) continue;

            int team = Read<uint8_t>(ent + EO::m_iTeamNum);
            bool enemy = (team != local_team);
            const float* col = enemy ? g_cfg.esp_col_enemy : g_cfg.esp_col_team;
            ImColor ic = Draw::Col(col);

            Vector3 foot = GetAbsOrigin(ent);
            if (foot.IsZero()) continue;

            // head: try bone, fall back to foot + player height
            Vector3 head;
            if (!GetBonePos(ent, Bones::HEAD, head))
                head = foot + Vector3(0.f, 0.f, 76.f);

            Vector2 s_foot, s_head;
            if (!W2S(foot, s_foot, vm, sw, sh)) continue;
            if (!W2S(head, s_head, vm, sw, sh)) continue;

            float height = s_foot.y - s_head.y;
            float width  = height * 0.5f;
            float bx = s_head.x - width * 0.5f;

            // ---- box ----
            if (g_cfg.esp_boxes) {
                Draw::BoxStyled(bx, s_head.y, width, height, ic,
                                g_cfg.esp_box_style, g_cfg.esp_box_corner,
                                g_cfg.esp_box_outline, g_cfg.esp_box_inline);
            }

            // ---- health bar ----
            if (g_cfg.esp_health_bar) {
                int hp = Read<int32_t>(ent + EO::m_iHealth);
                Draw::HealthBar(bx, s_head.y, height, hp);
            }

            // ---- armor bar ----
            if (g_cfg.esp_armor_bar) {
                int armor = Read<int32_t>(ent + EO::m_ArmorValue);
                if (armor > 0) Draw::ArmorBar(bx, s_head.y, width, height, armor);
            }

            // ---- skeleton ----
            if (g_cfg.esp_skeleton) {
                for (int p = 0; p < Bones::PAIR_COUNT; ++p) {
                    Vector3 ba, bb;
                    if (!GetBonePos(ent, Bones::PAIRS[p][0], ba)) continue;
                    if (!GetBonePos(ent, Bones::PAIRS[p][1], bb)) continue;
                    Vector2 sa, sb;
                    if (!W2S(ba, sa, vm, sw, sh)) continue;
                    if (!W2S(bb, sb, vm, sw, sh)) continue;
                    Draw::Line(sa, sb, ic, 1.f);
                }
            }

            // ---- name (placeholder, CS2 player names need extra resolution) ----
            if (g_cfg.esp_name) {
                Draw::Text(s_head.x, s_head.y - 14.f, ic, "player");
            }
        }
    }
}
