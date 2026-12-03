#pragma once
#include <algorithm>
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

            // Project only the known skeleton bones; box and skeleton share this so they
            // stay aligned, and garbage bone slots can't blow out the box bounds.
            constexpr int MAX_BONE = 32;
            Vector2 bone2d[MAX_BONE];
            bool    bok[MAX_BONE] = {};
            float   minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
            int     valid = 0;
            for (int u = 0; u < Bones::USED_COUNT; ++u) {
                int b = Bones::USED[u];
                Vector3 bp;
                if (!GetBonePos(ent, b, bp) || bp.IsZero()) continue;
                if (!W2S(bp, bone2d[b], vm, sw, sh)) continue;
                bok[b] = true;
                ++valid;
                minx = (std::min)(minx, bone2d[b].x); maxx = (std::max)(maxx, bone2d[b].x);
                miny = (std::min)(miny, bone2d[b].y); maxy = (std::max)(maxy, bone2d[b].y);
            }

            // Box bounds: prefer bones (smooth, matches skeleton); fall back to origin.
            float bx, by, width, height;
            if (valid >= 4) {
                float cx = (minx + maxx) * 0.5f;
                float boneH = maxy - miny;
                width  = boneH * 0.42f;        // stable width from height, centered on bones
                height = boneH * 1.06f;         // pad head/feet a touch
                by     = miny - boneH * 0.06f;
                bx     = cx - width * 0.5f;
            } else {
                Vector3 foot = GetAbsOrigin(ent);
                if (foot.IsZero()) continue;
                Vector3 head = foot + Vector3(0.f, 0.f, 76.f);
                Vector2 s_foot, s_head;
                if (!W2S(foot, s_foot, vm, sw, sh)) continue;
                if (!W2S(head, s_head, vm, sw, sh)) continue;
                height = s_foot.y - s_head.y;
                width  = height * 0.5f;
                bx = s_head.x - width * 0.5f;
                by = s_head.y;
            }

            // ---- box ----
            if (g_cfg.esp_boxes) {
                Draw::BoxStyled(bx, by, width, height, ic,
                                g_cfg.esp_box_style, g_cfg.esp_box_corner,
                                g_cfg.esp_box_outline, g_cfg.esp_box_inline);
            }

            // ---- health bar ----
            if (g_cfg.esp_health_bar) {
                int hp = Read<int32_t>(ent + EO::m_iHealth);
                Draw::HealthBar(bx, by, height, hp);
            }

            // ---- armor bar ----
            if (g_cfg.esp_armor_bar) {
                int armor = Read<int32_t>(ent + EO::m_ArmorValue);
                if (armor > 0) Draw::ArmorBar(bx, by, width, height, armor);
            }

            // ---- skeleton ----
            if (g_cfg.esp_skeleton) {
                for (int p = 0; p < Bones::PAIR_COUNT; ++p) {
                    int a = Bones::PAIRS[p][0], b = Bones::PAIRS[p][1];
                    if (a >= MAX_BONE || b >= MAX_BONE || !bok[a] || !bok[b]) continue;
                    Draw::Line(bone2d[a], bone2d[b], ic, 1.f);
                }
            }

            // ---- name (placeholder, CS2 player names need extra resolution) ----
            if (g_cfg.esp_name) {
                Draw::Text(bx, by - 14.f, ic, "player");
            }
        }
    }
}
