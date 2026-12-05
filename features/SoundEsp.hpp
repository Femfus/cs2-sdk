#pragma once
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <imgui.h>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../math/Vector.hpp"
#include "../math/W2S.hpp"
#include "../render/Draw.hpp"
#include "../engine/TickContext.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Movement.hpp"

// Sound indicator rings: an expanding ring at an enemy's feet for every footstep it makes.
//
// Source: speed, not sound events. A player makes footstep sounds when it runs on the
// ground; walking (shift, 0.52 x max speed: 130 u/s with a knife, 112 with a rifle) and
// crouching are silent. So, once per game tick, every alive, non-dormant enemy pawn
// (EntityCache::g_slotPawn) is checked: horizontal speed from its origin change over the
// real time since the last tick (QPC; no velocity field needed, a jump of > 64 units is a
// teleport and ignored), smoothed over ~2 ticks, and FL_ONGROUND (C_BaseEntity::m_fFlags).
// Faster than kRunSpeed on the ground = running: a ring every kStepMs (about the game's
// step rate), and one on landing from a fall. A dormant pawn is never checked: the server
// stopped sending it, so its position (and any sound) is unknown. Fails closed: no local
// pawn or no team -> nothing.
//
// Threads: Tick (game thread) pushes ring events into a small queue under an SRW lock;
// Draw (render thread) takes them and animates them on GetTickCount64.
namespace SoundEsp {

    constexpr float     kRunSpeed  = 140.f;   // u/s: above shift-walk speed of every weapon
    constexpr ULONGLONG kStepMs    = 350;     // one ring per this while running
    constexpr ULONGLONG kLifeMs    = 900;     // a ring's life on screen
    constexpr int       kQueue     = 64;
    constexpr int       kMaxRings  = 96;

    inline std::atomic<long> g_rings{ 0 };    // rings made (tests: walking bot > 0, standing bot 0)
    inline std::atomic<long> g_drawn{ 0 };    // rings that reached the screen
    inline std::atomic<int>  g_live{ 0 };     // rings on screen now

    struct Ring { Vector3 pos; ULONGLONG born; bool drawn; };

    namespace detail {
        inline SRWLOCK g_lock = SRWLOCK_INIT;
        inline Ring    g_queue[kQueue];
        inline int     g_queued = 0;

        // game thread, per slot
        inline uintptr_t g_pawn[65] = {};
        inline Vector3   g_prev[65] = {};
        inline float     g_speed[65] = {};
        inline bool      g_ground[65] = {};
        inline ULONGLONG g_lastRing[65] = {};
        inline int64_t   g_lastQpc = 0;
        inline int       g_lastTick = -1;

        // render thread
        inline Ring g_list[kMaxRings];
        inline int  g_n = 0;

        inline void Push(const Vector3& p, ULONGLONG now) {
            AcquireSRWLockExclusive(&g_lock);
            if (g_queued < kQueue) g_queue[g_queued++] = { p, now, false };
            ReleaseSRWLockExclusive(&g_lock);
            g_rings.fetch_add(1);
        }
    }

    // Once per game tick (World::Tick calls it from hkCreateMove).
    inline void Tick(const TickContext& ctx) {
        using namespace detail;
        if (!g_cfg.world_sound || !ctx.pawn || !ctx.newTick || ctx.tick == g_lastTick) {
            if (!g_cfg.world_sound) { for (int i = 0; i < 65; ++i) g_pawn[i] = 0; g_lastQpc = 0; }
            return;
        }
        g_lastTick = ctx.tick;
        LARGE_INTEGER q, f;
        QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f);
        float dt = g_lastQpc && f.QuadPart ? (float)(q.QuadPart - g_lastQpc) / (float)f.QuadPart : 0.f;
        g_lastQpc = q.QuadPart;
        const int team = Read<uint8_t>(ctx.pawn + EO::m_iTeamNum);
        const ULONGLONG now = GetTickCount64();
        for (int i = 1; i <= 64; ++i) {
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn || team <= 1 || Read<uint8_t>(pawn + EO::m_iTeamNum) == team) { g_pawn[i] = 0; continue; }
            Vector3 o = GetAbsOrigin(pawn);
            bool ground = (Read<uint32_t>(pawn + Movement::m_fFlags) & Movement::FL_ONGROUND) != 0;
            if (g_pawn[i] != pawn || o.IsZero()) {   // new or respawned: start measuring
                g_pawn[i] = pawn; g_prev[i] = o; g_speed[i] = 0.f; g_ground[i] = ground;
                continue;
            }
            float d = (o - g_prev[i]).Length2D(), fall = g_prev[i].z - o.z;
            g_prev[i] = o;
            if (d > 64.f || !(dt > 0.004f && dt < 0.25f)) { g_speed[i] = 0.f; g_ground[i] = ground; continue; }   // teleport / hitch
            g_speed[i] = g_speed[i] * 0.5f + (d / dt) * 0.5f;
            bool landed = ground && !g_ground[i] && fall >= 0.f;
            g_ground[i] = ground;
            bool step = ground && g_speed[i] > kRunSpeed && now - g_lastRing[i] >= kStepMs;
            if (step || (landed && now - g_lastRing[i] >= kStepMs / 2)) { g_lastRing[i] = now; Push(o, now); }
        }
    }

    // Once per frame inside the ImGui frame (render thread).
    inline void Draw(const Matrix4x4& vm, int sw, int sh) {
        using namespace detail;
        Ring in[kQueue];
        int n = 0;
        AcquireSRWLockExclusive(&g_lock);
        n = g_queued;
        for (int i = 0; i < n; ++i) in[i] = g_queue[i];
        g_queued = 0;
        ReleaseSRWLockExclusive(&g_lock);
        if (!g_cfg.world_sound) { g_n = 0; g_live = 0; return; }
        for (int i = 0; i < n; ++i) {
            if (g_n == kMaxRings) { for (int k = 1; k < g_n; ++k) g_list[k - 1] = g_list[k]; --g_n; }
            g_list[g_n++] = in[i];
        }
        const ULONGLONG now = GetTickCount64();
        ImDrawList* dl = Draw::DL();
        int keep = 0;
        constexpr int kSeg = 32;
        for (int i = 0; i < g_n; ++i) {
            Ring r = g_list[i];
            ULONGLONG age = now - r.born;
            if (age >= kLifeMs) continue;
            float t = (float)age / (float)kLifeMs;
            float e = 1.f - (1.f - t) * (1.f - t);                         // ease out
            float rad = g_cfg.world_sound_radius * (0.2f + 0.8f * e);
            const float* c = g_cfg.world_col_sound;
            ImU32 col = ImGui::ColorConvertFloat4ToU32({ c[0], c[1], c[2], c[3] * (1.f - t) });
            Vector2 prev; bool havePrev = false, any = false;
            for (int k = 0; k <= kSeg; ++k) {
                float a = k * 6.2831853f / kSeg;
                Vector2 cur;
                bool ok = W2S(r.pos + Vector3(cosf(a) * rad, sinf(a) * rad, 2.f), cur, vm, sw, sh);
                if (ok && havePrev) { dl->AddLine({ prev.x, prev.y }, { cur.x, cur.y }, col, 2.f); any = true; }
                prev = cur; havePrev = ok;
            }
            if (any && !r.drawn) { r.drawn = true; g_drawn.fetch_add(1); }
            g_list[keep++] = r;
        }
        g_n = keep;
        g_live = keep;
    }
}
