#pragma once
#include <algorithm>
#include <cmath>
#include <Windows.h>
#include "../Config.hpp"
#include "../render/Draw.hpp"
#include "../math/W2S.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Skeleton.hpp"
#include "../engine/Visibility.hpp"

#ifndef SDK_TESTS
#define SDK_TESTS SDK_DEBUG_CONSOLE   // as tests/Tests.hpp: the test hook below only in test builds
#endif

#if SDK_TESTS
// Test-only read hook (tests/ScenariosMoveVis.hpp "esp_align"): what ESP::Run drew in its last
// frame, per player (box, health bar, name, and the origin / head bone it had), with the view
// matrix and screen size of that frame. Filled on the render thread, copied out under a lock.
// Reads only: nothing here changes what is drawn.
namespace ESPTest {
    struct Rec {
        int       slot; uintptr_t pawn;
        float     x, y, w, h;          // the box as drawn (after smoothing)
        bool      box, bar, name, headOk;
        int       hp;                  // what the health bar was drawn with
        float     nameX, nameY, nameW, nameH;
        Vector3   origin, head;        // the cache's origin and the head bone of this frame
    };
    struct Frame { long frame = 0; Matrix4x4 vm{}; int sw = 0, sh = 0; int n = 0; Rec rec[64]; };
    inline SRWLOCK g_lock = SRWLOCK_INIT;
    inline Frame   g_cur, g_last;      // g_cur: render thread only; g_last: under g_lock
    inline long    g_frames = 0;       // frames ESP::Run completed with ESP on (render thread writes)
    inline void Begin(const Matrix4x4& vm, int sw, int sh) { g_cur.vm = vm; g_cur.sw = sw; g_cur.sh = sh; g_cur.n = 0; }
    inline Rec* Add() { return g_cur.n < 64 ? &g_cur.rec[g_cur.n++] : nullptr; }
    inline void End() {
        AcquireSRWLockExclusive(&g_lock);
        g_cur.frame = ++g_frames;
        g_last.frame = g_cur.frame; g_last.vm = g_cur.vm; g_last.sw = g_cur.sw; g_last.sh = g_cur.sh; g_last.n = g_cur.n;
        for (int k = 0; k < g_cur.n; ++k) g_last.rec[k] = g_cur.rec[k];
        ReleaseSRWLockExclusive(&g_lock);
    }
    // The last complete frame (any thread).
    inline void Snapshot(Frame& out) {
        AcquireSRWLockShared(&g_lock);
        out.frame = g_last.frame; out.vm = g_last.vm; out.sw = g_last.sw; out.sh = g_last.sh; out.n = g_last.n;
        for (int k = 0; k < g_last.n; ++k) out.rec[k] = g_last.rec[k];
        ReleaseSRWLockShared(&g_lock);
    }
}
#endif

namespace ESP {

    inline void Run(uintptr_t /*client_base*/, uintptr_t /*local_pawn*/,
                    const Matrix4x4& vm, int sw, int sh)
    {
        if (!g_cfg.esp_enabled) return;
#if SDK_TESTS
        ESPTest::Begin(vm, sw, sh);
        struct EndOnExit { ~EndOnExit() { ESPTest::End(); } } espTestEnd;
#endif

        for (const CachedPlayer& pl : EntityCache::Alive()) {
            const uintptr_t ent = pl.pawn;
            const int       i   = pl.slot;
            // teammates hidden: skip them before anything is drawn (pl.enemy: as glow / chams)
            if (!pl.enemy && !g_cfg.esp_team) continue;
            // no local pawn: everyone counts as enemy (colour only)
            const float* col = pl.enemy ? g_cfg.esp_col_enemy : g_cfg.esp_col_team;
            if (pl.enemy && g_cfg.esp_vis_check &&
                Visibility::Get(pl.slot, pl.pawn) == Visibility::State::Hidden)
                col = g_cfg.esp_col_hidden;
            ImColor ic = Draw::Col(col);

            // Project the skeleton bones (used for the skeleton, and as a box fallback).
            // One block read of the bone array per player, indices looked up by bone name.
            Skeleton::Pose pose;
            Vector2 bone2d[Skeleton::Count];
            bool    bok[Skeleton::Count] = {};
            float   bminx = 1e9f, bminy = 1e9f, bmaxx = -1e9f, bmaxy = -1e9f;
            int     valid = 0;
            if (Skeleton::ReadBones(ent, pose)) {
                for (int b = 0; b < Skeleton::Count; ++b) {
                    if (!pose.ok[b] || !W2S(pose.pos[b], bone2d[b], vm, sw, sh)) continue;
                    bok[b] = true;
                    ++valid;
                    bminx = (std::min)(bminx, bone2d[b].x); bmaxx = (std::max)(bmaxx, bone2d[b].x);
                    bminy = (std::min)(bminy, bone2d[b].y); bmaxy = (std::max)(bmaxy, bone2d[b].y);
                }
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
                // time-based: the same 0.45 per frame as before at 144 fps, independent of fps
                float dt = ImGui::GetIO().DeltaTime;
                dt = dt > 0.f ? (dt < 0.1f ? dt : 0.1f) : 1.f / 144.f;
                const float k = fresh ? 1.f : 1.f - expf(-86.f * dt);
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
                for (int p = 0; p < Skeleton::kPairCount; ++p) {
                    int a = Skeleton::kPairs[p][0], b = Skeleton::kPairs[p][1];
                    if (!bok[a] || !bok[b]) continue;
                    Draw::Line(bone2d[a], bone2d[b], ic, 1.f);
                }
            }

            // ---- name (m_iszPlayerName, read by the entity cache) ----
            if (g_cfg.esp_name && pl.name[0]) {
                float tw = ImGui::CalcTextSize(pl.name).x;
                Draw::Text(bx + width * 0.5f - tw * 0.5f, by - 15.f, ic, "%s", pl.name);
            }
#if SDK_TESTS
            if (ESPTest::Rec* t = ESPTest::Add()) {
                bool nm = g_cfg.esp_name && pl.name[0];
                ImVec2 ts = nm ? ImGui::CalcTextSize(pl.name) : ImVec2(0.f, 0.f);
                bool hk = bok[Skeleton::Head];   // read and projected this frame (pose is unset otherwise)
                *t = { i, ent, bx, by, width, height, g_cfg.esp_boxes, g_cfg.esp_health_bar, nm, hk,
                       pl.health, bx + width * 0.5f - ts.x * 0.5f, by - 15.f, ts.x, ts.y, origin,
                       hk ? pose.pos[Skeleton::Head] : Vector3{} };
            }
#endif
        }
    }

    // Debug: every alive player's hitboxes as capsules (centre line, a circle of the
    // radius at each end). PAGE UP toggles it in debug builds. Colour by shape type, so
    // the log's shape numbers can be matched to what is drawn.
    inline void DrawHitboxes(const Matrix4x4& vm, int sw, int sh) {
        if (!Skeleton::g_drawHitboxes) return;
        static const ImColor kShape[] = { ImColor(255, 255, 0), ImColor(0, 255, 0), ImColor(0, 255, 255), ImColor(255, 0, 255) };
        for (const CachedPlayer& pl : EntityCache::Alive()) {
            Skeleton::Capsule caps[Skeleton::kMaxBoxes];
            int n = Skeleton::HitboxPoints(pl.pawn, caps, Skeleton::kMaxBoxes);
            for (int i = 0; i < n; ++i) {
                const Skeleton::Capsule& c = caps[i];
                ImColor col = kShape[c.shape & 3];
                Vector2 a, b, ar, br;
                if (!W2S(c.a, a, vm, sw, sh) || !W2S(c.b, b, vm, sw, sh)) continue;
                // pixel radius: project a point one radius above each end
                float ra = 0.f, rb = 0.f;
                if (W2S(c.a + Vector3(0.f, 0.f, c.radius), ar, vm, sw, sh)) ra = fabsf(ar.y - a.y);
                if (W2S(c.b + Vector3(0.f, 0.f, c.radius), br, vm, sw, sh)) rb = fabsf(br.y - b.y);
                Draw::Line(a, b, col, 1.f);
                if (ra > 0.5f) Draw::DL()->AddCircle(ImVec2(a.x, a.y), ra, col, 16, 1.f);
                if (rb > 0.5f) Draw::DL()->AddCircle(ImVec2(b.x, b.y), rb, col, 16, 1.f);
            }
        }
    }
}
