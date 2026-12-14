#pragma once
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <climits>
#include <imgui.h>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../math/Vector.hpp"
#include "../render/Draw.hpp"
#include "../engine/Autowall.hpp"
#include "../engine/Trace.hpp"
#include "../engine/TickContext.hpp"
#include "Ragebot.hpp"

// Penetration crosshair: a dot at the screen centre that says whether a bullet fired along
// the view right now goes through the wall in front of you.
//   green  = gets through with at least the minimum damage (rage_mindmg)
//   yellow = gets through, with less
//   red    = stops in the wall (or nothing hit behind it within the weapon's range)
//   hidden = no wall in front, no gun, dead, or the autowall is unavailable (fails closed)
//
// Game thread (Tick, from hkCreateMove): every kEveryTicks ticks one run of the game's bullet
// chain (engine/Autowall.hpp, the same calls and buffers Damage() uses, ~20-50 us) along the
// view angles, with no target: Damage() stops at a target entity, here we need the bullet's
// damage after the first wall instead. Records with flags & 1 are the wall (solid) segments;
// the damage (+8) of the first open record after the first solid run is what is left behind
// that wall (raw: generic hitgroup, no armor, x pellets). Only solid records behind it: the
// last one's damage. Nothing after the wall, or 0: stopped. The record semantics behind
// the wall are inferred from Autowall.hpp, not yet checked in game (tester: compare g_dmg
// with Autowall::Damage on a player behind the same wall).
// Render thread (Draw): reads the published state (atomics) and fades / blends the dot.
namespace PenCrosshair {

    enum State : int { Hidden = 0, Red, Yellow, Green };
    inline const char* kStateNames[] = { "hidden", "red", "yellow", "green" };

    // published by the game thread (also the tester's counters)
    inline std::atomic<int>  g_state{ Hidden };
    inline std::atomic<int>  g_dmg{ 0 };      // predicted damage behind the wall
    inline std::atomic<int>  g_walls{ 0 };    // solid records before it
    inline std::atomic<long> g_runs{ 0 };     // bullet chain runs
    inline std::atomic<long> g_drawn{ 0 };    // frames the dot was drawn

    constexpr int kEveryTicks = 4;            // 16 runs per second at 64 tick

    namespace detail {
        inline GameState::MapPause g_pause{ "pen", 10000, 3 };   // an exception in the chain: paused (next map / 10 s)
        inline int    g_lastRun = INT_MIN / 2;
        inline int    g_logged  = -1;            // last state logged
        inline double g_usSum = 0.0; inline long g_usN = 0; inline float g_usMax = 0.f;

        struct PenOut { int records; int firstSolid; int walls; float dmg; int after; };

        // Autowall::detail::RawRun without a target: SEH-guarded, POD only. 1 = ran, -1 = exception.
        inline int RawPen(uintptr_t skip, const Vector3* eye, const Vector3* delta, float dmg, float pen,
                          float rangeMod, int team, PenOut* out) {
            using namespace Autowall::detail;
            out->records = 0; out->firstSolid = -1; out->walls = 0; out->dmg = 0.f; out->after = -1;
            volatile bool built = false;   // the trace data was initialised: a fault after it still runs its destructor
            __try {
                uint8_t* td = g_td;
                uint8_t* f  = g_filter;
                memset(f, 0, sizeof(g_filter));
                fInitTraceData(td);
                built = true;
                fInitFilter(f, reinterpret_cast<void*>(skip), Trace::kMaskShot, 3, 0x0F);
                f[o_fOrByte] |= v_fOrByte;
                *reinterpret_cast<uint64_t*>(f + o_fOrQword) |= v_fOrQword;
                fCreateTrace(td, eye, delta, f, Autowall::kMaxPen, 1);
                fPenetrateAll(td, dmg, pen, rangeMod, Autowall::kMaxPen, team, nullptr);

                int n = *reinterpret_cast<int*>(td + o_count);
                uint8_t* recs = *reinterpret_cast<uint8_t**>(td + o_updates);
                if (n < 0) n = 0;
                if (n > 256) n = 256;
                out->records = n;
                for (int i = 0; i < n && recs; ++i) {
                    bool solid = (recs[(size_t)i * kEntryStride + 0x14] & 1) != 0;
                    if (solid) { if (out->firstSolid < 0) out->firstSolid = i; ++out->walls; continue; }
                    if (out->firstSolid >= 0) { out->after = i; break; }   // first open segment behind the wall
                }
                // only solid records behind it: the deepest one reached (records may be surfaces only)
                if (out->firstSolid >= 0 && out->after < 0 && n - 1 > out->firstSolid) { out->after = n - 1; --out->walls; }
                if (out->after >= 0 && recs)
                    out->dmg = *reinterpret_cast<float*>(recs + (size_t)out->after * kEntryStride + 8);
                built = false;
                fDtor(td);
                return 1;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                // the chain faulted part way: release what the trace data holds (its own guard: the
                // half-built state may fault again) before the shared buffer is initialised over it
                if (built) { __try { fDtor(g_td); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
                return -1;
            }
        }

        inline void Publish(int st, int dmg, int walls) {
            g_state = st; g_dmg = dmg; g_walls = walls;
            static ULONGLONG s_last = 0;   // state changes, at most 4 lines a second
            if (st != g_logged && GetTickCount64() - s_last >= 250) {
                g_logged = st; s_last = GetTickCount64();
                Log::Info("[pen] %s dmg=%d walls=%d", kStateNames[st], dmg, walls);
            }
        }
    }

    // Once per tick from hkCreateMove (game thread), after the ragebot.
    inline void Tick(const TickContext& ctx) {
        using namespace detail;
        if (!g_cfg.pen_enabled || g_pause.Paused() || !Autowall::Ok() || !ctx.alive || ctx.tick < 0 ||
            !Ragebot::IsGunDef(ctx.weaponDef)) {
            if (g_state.load() != Hidden) Publish(Hidden, 0, 0);
            g_lastRun = INT_MIN / 2;
            return;
        }
        if (ctx.tick >= g_lastRun && ctx.tick - g_lastRun < kEveryTicks) return;
        g_lastRun = ctx.tick;

        if (!Autowall::Begin(ctx.pawn, ctx.weapon)) { Publish(Hidden, 0, 0); return; }
        const Autowall::Weapon& w = Autowall::g_weapon;
        const float kDeg = 0.017453292f;
        float sp = sinf(ctx.view.x * kDeg), cp = cosf(ctx.view.x * kDeg);
        float sy = sinf(ctx.view.y * kDeg), cy = cosf(ctx.view.y * kDeg);
        Vector3 delta = Vector3(cp * cy, cp * sy, -sp) * w.range;
        if (!std::isfinite(delta.x) || !std::isfinite(delta.z)) { Publish(Hidden, 0, 0); return; }

        LARGE_INTEGER f, t0, t1;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        PenOut o;
        int rc = RawPen(ctx.pawn, &ctx.eye, &delta, w.damage, w.pen, w.rangeMod, Autowall::detail::g_team, &o);
        QueryPerformanceCounter(&t1);
        g_runs.fetch_add(1);
        float us = (float)((double)(t1.QuadPart - t0.QuadPart) * 1e6 / (double)f.QuadPart);
        g_usSum += us; ++g_usN; if (us > g_usMax) g_usMax = us;
        if (rc < 0) {
            int n = g_pause.Fault();
            Log::Error("[pen] exception inside the game's bullet code: penetration crosshair paused until %s (fault %d on this map)",
                       g_pause.Until(), n);
            Publish(Hidden, 0, 0);
            return;
        }
        if (o.firstSolid < 0) { Publish(Hidden, 0, 0); return; }   // no wall in front
        float d = (o.after >= 0 && std::isfinite(o.dmg) && o.dmg > 0.f) ? o.dmg * (float)w.bullets : 0.f;
        int dmg = (int)(d + 0.5f);
        int st = dmg <= 0 ? Red : dmg >= g_cfg.rage_mindmg ? Green : Yellow;
        Publish(st, dmg, o.walls);
    }

    // Average / max microseconds per run since the last call (debug line).
    inline void TakeCost(float& avg, float& mx, long& n) {
        n   = detail::g_usN;
        avg = n ? (float)(detail::g_usSum / (double)n) : 0.f;
        mx  = detail::g_usMax;
        detail::g_usSum = 0.0; detail::g_usN = 0; detail::g_usMax = 0.f;
    }

    // ---------------------------------------------------------------- render thread
    namespace detail {
        inline float g_alpha = 0.f;
        inline float g_col[3] = { 1.f, 1.f, 1.f };
        inline int   g_shownDmg = 0;

        inline void StateColor(int st, float out[3]) {
            switch (st) {
                case Green:  out[0] = 0.30f; out[1] = 0.95f; out[2] = 0.45f; break;
                case Yellow: out[0] = 1.00f; out[1] = 0.82f; out[2] = 0.25f; break;
                default:     out[0] = 1.00f; out[1] = 0.30f; out[2] = 0.30f; break;
            }
        }
    }

    // Once per frame inside the ImGui frame (render thread).
    inline void Draw(int sw, int sh) {
        using namespace detail;
        float dt = ImGui::GetIO().DeltaTime;
        if (!(dt > 0.f) || dt > 0.25f) dt = 0.016f;
        int st = g_cfg.pen_enabled ? g_state.load() : Hidden;

        // fade in / out (~100 ms), colour blends (~80 ms)
        float target = st != Hidden ? 1.f : 0.f;
        g_alpha += (target - g_alpha) * (1.f - expf(-dt * 22.f));
        if (st != Hidden) {
            float c[3]; StateColor(st, c);
            float k = 1.f - expf(-dt * 28.f);
            for (int i = 0; i < 3; ++i) g_col[i] += (c[i] - g_col[i]) * (g_alpha < 0.05f ? 1.f : k);
            g_shownDmg = g_dmg.load();
        }
        if (g_alpha < 0.02f) return;

        ImDrawList* dl = Draw::DL();
        float cx = floorf(sw * 0.5f), cy = floorf(sh * 0.5f), a = g_alpha;
        ImU32 col = ImGui::ColorConvertFloat4ToU32({ g_col[0], g_col[1], g_col[2], a });
        dl->AddCircleFilled({ cx, cy }, 4.f, IM_COL32(0, 0, 0, (int)(180.f * a)), 16);
        dl->AddCircleFilled({ cx, cy }, 2.8f, col, 16);
        if (g_cfg.pen_show_dmg && g_shownDmg > 0) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%d", g_shownDmg);
            ImFont* font = ImGui::GetFont();
            float size = 13.f;
            ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.f, buf);
            float tx = cx + 8.f, ty = floorf(cy - ts.y * 0.5f);
            ImU32 sh2 = IM_COL32(0, 0, 0, (int)(200.f * a));
            dl->AddText(font, size, { tx + 1.f, ty + 1.f }, sh2, buf);
            dl->AddText(font, size, { tx, ty }, col, buf);
        }
        g_drawn.fetch_add(1, std::memory_order_relaxed);
    }
}
