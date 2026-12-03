#pragma once
#include <algorithm>
#include <cmath>
#include <Windows.h>
#include "../Config.hpp"
#include "../render/Draw.hpp"
#include "../math/W2S.hpp"
#include "../offsets/offsets.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "../engine/Visibility.hpp"

namespace ESP {

    inline void Run(uintptr_t /*client_base*/, uintptr_t /*local_pawn*/,
                    const Matrix4x4& vm, int sw, int sh)
    {
        if (!g_cfg.esp_enabled) return;

        for (const CachedPlayer& pl : EntityCache::Alive()) {
            const uintptr_t ent = pl.pawn;
            const int       i   = pl.slot;
            // no local pawn: everyone counts as enemy (colour only)
            const float* col = pl.enemy ? g_cfg.esp_col_enemy : g_cfg.esp_col_team;
            if (pl.enemy && g_cfg.esp_vis_check &&
                Visibility::Get(pl.slot, pl.pawn) == Visibility::State::Hidden)
                col = g_cfg.esp_col_hidden;
            ImColor ic = Draw::Col(col);

            // Project the skeleton bones (used for the skeleton, and as a box fallback).
            constexpr int MAX_BONE = 32;
            Vector2 bone2d[MAX_BONE];
            bool    bok[MAX_BONE] = {};
            float   bminx = 1e9f, bminy = 1e9f, bmaxx = -1e9f, bmaxy = -1e9f;
            int     valid = 0;
            for (int u = 0; u < Bones::USED_COUNT; ++u) {
                int b = Bones::USED[u];
                Vector3 bp;
                if (!GetBonePos(ent, b, bp) || bp.IsZero()) continue;
                if (!W2S(bp, bone2d[b], vm, sw, sh)) continue;
                bok[b] = true;
                ++valid;
                bminx = (std::min)(bminx, bone2d[b].x); bmaxx = (std::max)(bmaxx, bone2d[b].x);
                bminy = (std::min)(bminy, bone2d[b].y); bmaxy = (std::max)(bmaxy, bone2d[b].y);
            }

            // Box: project all 8 corners of the collision AABB (resizes with crouch,
            // correct from any angle). Falls back to bones, then to a fixed-height guess.
            float bx = 0.f, by = 0.f, width = 0.f, height = 0.f;
            bool  have = false;
            Vector3 origin = pl.origin;
            Vector3 mins, maxs;
            if (!origin.IsZero() && GetCollisionBounds(ent, mins, maxs)) {
                float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
                bool all = true;
                for (int c = 0; c < 8 && all; ++c) {
                    Vector3 corner = origin + Vector3((c & 1) ? maxs.x : mins.x,
                                                      (c & 2) ? maxs.y : mins.y,
                                                      (c & 4) ? maxs.z : mins.z);
                    Vector2 s2;
                    if (!W2S(corner, s2, vm, sw, sh)) { all = false; break; }
                    minx = (std::min)(minx, s2.x); maxx = (std::max)(maxx, s2.x);
                    miny = (std::min)(miny, s2.y); maxy = (std::max)(maxy, s2.y);
                }
                if (all) {
                    // the 3D AABB's projection is a bit wide; trim width so it hugs the body
                    float cx = (minx + maxx) * 0.5f, w = (maxx - minx) * 0.8f;
                    bx = cx - w * 0.5f; by = miny; width = w; height = maxy - miny;
                    have = true;
                }
            }
            if (!have && valid >= 4) {
                float boneH = bmaxy - bminy;
                width  = boneH * 0.42f;
                height = boneH * 1.06f;
                by     = bminy - boneH * 0.06f;
                bx     = (bminx + bmaxx) * 0.5f - width * 0.5f;
                have   = true;
            }
            if (!have) continue;
            if (width < 2.f || height < 4.f) continue;

            // Smooth toward the new box to remove per-frame jitter; snap on big jumps
            // (teleport, respawn, entity slot reuse).
            {
                static float s_box[65][4] = {};
                static ULONGLONG s_seen[65] = {};
                ULONGLONG now = GetTickCount64();
                float* p = s_box[i];
                bool fresh = now - s_seen[i] > 200 ||
                             fabsf(p[0] - bx) > width || fabsf(p[1] - by) > height ||
                             fabsf(p[3] - height) > height * 0.5f;
                const float k = fresh ? 1.f : 0.45f;
                p[0] += (bx - p[0]) * k;  p[1] += (by - p[1]) * k;
                p[2] += (width - p[2]) * k; p[3] += (height - p[3]) * k;
                s_seen[i] = now;
                bx = p[0]; by = p[1]; width = p[2]; height = p[3];
            }

            // ---- box ----
            if (g_cfg.esp_boxes) {
                Draw::BoxStyled(bx, by, width, height, ic,
                                g_cfg.esp_box_style, g_cfg.esp_box_corner,
                                g_cfg.esp_box_outline, g_cfg.esp_box_inline);
            }

            // ---- health bar ----
            if (g_cfg.esp_health_bar) Draw::HealthBar(bx, by, height, pl.health);

            // ---- armor bar ----
            if (g_cfg.esp_armor_bar && pl.armor > 0) Draw::ArmorBar(bx, by, width, height, pl.armor);

            // ---- skeleton ----
            if (g_cfg.esp_skeleton) {
                for (int p = 0; p < Bones::PAIR_COUNT; ++p) {
                    int a = Bones::PAIRS[p][0], b = Bones::PAIRS[p][1];
                    if (a >= MAX_BONE || b >= MAX_BONE || !bok[a] || !bok[b]) continue;
                    Draw::Line(bone2d[a], bone2d[b], ic, 1.f);
                }
            }

            // ---- name (m_iszPlayerName, read by the entity cache) ----
            if (g_cfg.esp_name && pl.name[0]) {
                float tw = ImGui::CalcTextSize(pl.name).x;
                Draw::Text(bx + width * 0.5f - tw * 0.5f, by - 15.f, ic, "%s", pl.name);
            }
        }
    }
}
