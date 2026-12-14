#pragma once
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cfloat>
#include <imgui.h>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../math/Vector.hpp"
#include "../render/Draw.hpp"
#include "../engine/TickContext.hpp"
#include "Movement.hpp"
#include "Ragebot.hpp"

// Velocity graph: a small testing aid for the bhop and the auto-strafe (features/Movement.hpp).
// Bottom-centre of the screen: the local player's horizontal speed per tick over the last
// velgraph_seconds (a ring of kCap samples, 4 s at 64 tick), the current speed above it,
//   dots: takeoff (green), landing (white), a landing with the bhop held that was still on
//         the ground on the next tick = lost bhop (red)
//   faint line: the weapon's max ground speed (Ragebot::MaxSpeed)
//   line colour: blue into a sample whose previous tick the strafer applied a plan (the speed
//                change from that tick's command)
// and two lines of text beside it: the last jump's takeoff -> landing speed (gain), and the
// strafe mode / what it did this tick (Movement::g_strafeWhy).
//
// Game thread (Tick, from hkCreateMove after the strafer, once per client tick): one sample
// into the ring, under g_lock (SRW, like HitFx). Render thread (Draw): copies the ring under
// the lock and draws. No pawn / dead / switched off: the ring is emptied.
// The sample of tick t is the speed after tick t-1's command, so its strafe mark and the strafe
// text are tick t-1's FINAL state (Movement::g_strafeDone / g_strafeWhyDone: the last call of a
// tick is the one sent; a later call may still yield or apply). Before, the mark was this tick's
// first call: one tick early, and wrong when a later call changed it (review finding 7).
namespace VelocityGraph {

    constexpr int kCap = 256;   // 4 s at 64 tick

    enum Flag : uint8_t { FTakeoff = 1, FLand = 2, FLost = 4, FStrafed = 8 };
    struct Sample { int tick; float speed; uint8_t flags; };

    // published by the game thread (also the tester's counters, tests/Script.hpp vg_*)
    inline std::atomic<long> g_samples{ 0 };   // samples taken
    inline std::atomic<long> g_jumps{ 0 };     // takeoffs seen
    inline std::atomic<long> g_lost{ 0 };      // lost bhops
    inline std::atomic<long> g_landed{ 0 };    // jumps with takeoff and landing (g_lastGain valid)
    inline std::atomic<long> g_strafed{ 0 };   // ticks the strafer applied a plan
    inline std::atomic<float> g_lastGain{ 0.f };   // landing - takeoff speed of the last landed jump
    inline std::atomic<float> g_vmax{ 0.f };       // max ground speed line (0 = unknown)

    namespace detail {
        inline SRWLOCK g_lock = SRWLOCK_INIT;
        // under g_lock
        inline Sample g_ring[kCap] = {};
        inline int    g_head = 0, g_count = 0;     // next write index, samples held
        inline float  g_takeoffSp = 0.f, g_landSp = 0.f;
        inline bool   g_haveJump = false;          // a takeoff -> landing pair to show
        inline int    g_mode = 0;                  // strafe mode at the last sample (3: classic)
        inline bool   g_acted = false;             // the strafer applied a plan on the tick before the last sample
        inline const char* g_why = "off";          // Movement::g_strafeWhy (string literals only)
        // game thread only
        inline int   g_lastTick = -1;
        inline int   g_prevGround = -1;            // -1 unknown
        inline float g_prevVz = 0.f, g_pendTakeoff = 0.f, g_prevSp = 0.f;
        inline bool  g_inJump = false;             // takeoff seen, landing not yet
        inline int   g_landTick = -1;              // landing tick waiting for the next tick's verdict
        inline bool  g_landHeld = false;           // bhop / jump held at that landing

        inline void ClearLocked() {
            g_head = g_count = 0; g_haveJump = false; g_acted = false; g_why = "off";
        }
        inline void Reset() {
            if (g_count || g_haveJump) {
                AcquireSRWLockExclusive(&g_lock);
                ClearLocked();
                ReleaseSRWLockExclusive(&g_lock);
            }
            g_lastTick = -1; g_prevGround = -1; g_prevVz = 0.f; g_inJump = false; g_landTick = -1;
            g_vmax = 0.f;
        }
        // the sample of `tick` in the ring, or null (g_lock held)
        inline Sample* FindLocked(int tick) {
            for (int i = 0; i < g_count; ++i) {
                Sample& s = g_ring[(g_head - 1 - i + kCap) % kCap];
                if (s.tick == tick) return &s;
                if (s.tick < tick) break;
            }
            return nullptr;
        }
    }

    // Once per client tick from hkCreateMove (game thread), after the auto-strafe.
    inline void Tick(const TickContext& ctx) {
        using namespace detail;
        if (!g_cfg.velgraph_enabled || !ctx.pawn || !ctx.alive || ctx.tick < 0) { Reset(); return; }
        if (ctx.tick == g_lastTick) return;
        if (g_lastTick >= 0 && ctx.tick != g_lastTick + 1) {   // ticks skipped: start over
            AcquireSRWLockExclusive(&g_lock); ClearLocked(); ReleaseSRWLockExclusive(&g_lock);
            g_prevGround = -1; g_inJump = false; g_landTick = -1;
        }
        g_lastTick = ctx.tick;

        Vector3 v = Read<Vector3>(ctx.pawn + Movement::m_vecAbsVelocity);
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return;
        float sp = sqrtf(v.x * v.x + v.y * v.y);
        bool gr = Movement::OnGround(ctx.pawn);
        bool held = Movement::g_bhopOn || Movement::g_rawJump;
        bool acted = Movement::g_strafeDone && Movement::g_strafeDoneTick == ctx.tick - 1;
        // takeoff: ground -> air, or straight out of the air (the bhop jumped at a mid-tick
        // landing: vz up by > 150 u/s in one tick; the same rule as tests/Script.hpp)
        bool airBefore = g_prevGround == 0;
        bool reJump = airBefore && !gr && v.z - g_prevVz > 150.f;
        bool takeoff = (g_prevGround == 1 && !gr) || reJump;
        bool landing = airBefore && gr;

        float vmax = 0.f;
        if (Ragebot::MaxSpeed(ctx.weapon, vmax)) g_vmax = vmax;

        uint8_t fl = (takeoff ? FTakeoff : 0) | (landing || reJump ? FLand : 0) | (acted ? FStrafed : 0);
        AcquireSRWLockExclusive(&g_lock);
        // the last landing: still on the ground one tick later with the bhop held = lost
        if (g_landTick >= 0 && g_landTick == ctx.tick - 1) {
            if (gr && g_landHeld) {
                if (Sample* s = FindLocked(g_landTick)) s->flags |= FLost;
                g_lost.fetch_add(1);
            }
            g_landTick = -1;
        }
        if ((landing || reJump) && g_inJump) {
            // a jump straight out of the air (at a mid-tick landing): this sample is already the
            // new takeoff's speed (the game scales it down to its bhop cap there), so the landing
            // speed is the last air sample's
            float land = reJump ? g_prevSp : sp;
            g_takeoffSp = g_pendTakeoff; g_landSp = land; g_haveJump = true;
            g_lastGain = land - g_pendTakeoff;
            g_landed.fetch_add(1);
        }
        if (landing) { g_landTick = ctx.tick; g_landHeld = held; }
        g_ring[g_head] = { ctx.tick, sp, fl };
        g_head = (g_head + 1) % kCap;
        if (g_count < kCap) ++g_count;
        // classic (sv_subtick_movement_view_angles 0, or the test hook) runs instead of the chosen
        // mode there: shown as its own mode (3), the way OnlineLog::StrafeName names it
        g_mode = (g_cfg.strafe_mode != 0 && Movement::g_sClassic) ? 3 : g_cfg.strafe_mode;
        g_acted = acted;
        g_why = Movement::g_strafeWhyDone ? Movement::g_strafeWhyDone : "-";
        ReleaseSRWLockExclusive(&g_lock);

        if (takeoff) { g_inJump = true; g_pendTakeoff = sp; g_jumps.fetch_add(1); }
        else if (landing) g_inJump = false;
        if (acted) g_strafed.fetch_add(1);
        g_samples.fetch_add(1);
        g_prevGround = gr ? 1 : 0;
        g_prevVz = v.z;
        g_prevSp = sp;
    }

    // Tests: the speed the graph holds for `tick` (false if it has no sample of it).
    inline bool SampleAt(int tick, float& speed) {
        using namespace detail;
        AcquireSRWLockShared(&g_lock);
        Sample* s = FindLocked(tick);
        bool ok = s != nullptr;
        if (ok) speed = s->speed;
        ReleaseSRWLockShared(&g_lock);
        return ok;
    }

    // ---------------------------------------------------------------- render thread
    namespace detail {
        inline void ShadowText(ImDrawList* dl, ImFont* font, float size, float x, float y, ImU32 col, const char* s) {
            dl->AddText(font, size, { x + 1.f, y + 1.f }, IM_COL32(0, 0, 0, 200), s);
            dl->AddText(font, size, { x, y }, col, s);
        }
    }

    // Once per frame inside the ImGui frame (render thread).
    inline void Draw(int sw, int sh) {
        using namespace detail;
        if (!g_cfg.velgraph_enabled || sw <= 0 || sh <= 0) return;

        static Sample s_buf[kCap];
        int want = (int)(g_cfg.velgraph_seconds * 64.f + 0.5f);
        if (want < 16) want = 16;
        if (want > kCap) want = kCap;
        int n = 0, mode = 0; bool haveJump = false, acted = false;
        float takeoffSp = 0.f, landSp = 0.f; const char* why = "-";
        AcquireSRWLockShared(&g_lock);
        n = g_count < want ? g_count : want;
        for (int i = 0; i < n; ++i) s_buf[i] = g_ring[(g_head - n + i + kCap) % kCap];   // oldest first
        haveJump = g_haveJump; takeoffSp = g_takeoffSp; landSp = g_landSp;
        mode = g_mode; acted = g_acted; why = g_why;
        ReleaseSRWLockShared(&g_lock);
        if (n < 2) return;

        ImDrawList* dl = Draw::DL();
        ImFont* font = ImGui::GetFont();
        const float w = 320.f, h = 64.f;
        float x0 = floorf(sw * 0.5f - w * 0.5f), y1 = floorf(sh - 120.f), y0 = y1 - h;
        float vmax = g_vmax.load();
        float top = vmax > 1.f ? vmax : 250.f;
        for (int i = 0; i < n; ++i) if (s_buf[i].speed > top) top = s_buf[i].speed;
        top = ceilf(top * 1.15f / 50.f) * 50.f;
        auto X = [&](int i) { return x0 + w * (float)(i + (want - n)) / (float)(want - 1); };
        auto Y = [&](float s) { float t = s / top; if (t > 1.f) t = 1.f; if (t < 0.f) t = 0.f; return y1 - h * t; };

        // baseline + max ground speed
        dl->AddLine({ x0, y1 }, { x0 + w, y1 }, IM_COL32(255, 255, 255, 40));
        if (vmax > 1.f) dl->AddLine({ x0, Y(vmax) }, { x0 + w, Y(vmax) }, IM_COL32(255, 210, 64, 60));

        // the speed line (blue where the strafer acted)
        const ImU32 cLine = IM_COL32(235, 235, 235, 210), cStrafe = IM_COL32(110, 180, 255, 230);
        for (int i = 1; i < n; ++i)
            dl->AddLine({ X(i - 1), Y(s_buf[i - 1].speed) }, { X(i), Y(s_buf[i].speed) },
                        (s_buf[i].flags & FStrafed) ? cStrafe : cLine, 1.5f);
        // takeoff / landing / lost bhop dots
        for (int i = 0; i < n; ++i) {
            uint8_t f = s_buf[i].flags;
            if (!(f & (FTakeoff | FLand | FLost))) continue;
            ImVec2 p{ X(i), Y(s_buf[i].speed) };
            if (f & FLost)         { dl->AddCircleFilled(p, 3.5f, IM_COL32(0, 0, 0, 180), 12); dl->AddCircleFilled(p, 2.6f, IM_COL32(255, 77, 77, 255), 12); }
            else if (f & FTakeoff) { dl->AddCircleFilled(p, 2.2f, IM_COL32(77, 242, 115, 230), 10); }
            else                   { dl->AddCircleFilled(p, 2.0f, IM_COL32(255, 255, 255, 200), 10); }
        }

        char buf[96];
        // current speed above the graph
        snprintf(buf, sizeof(buf), "%.0f", s_buf[n - 1].speed);
        ImVec2 ts = font->CalcTextSizeA(18.f, FLT_MAX, 0.f, buf);
        ShadowText(dl, font, 18.f, floorf(x0 + w * 0.5f - ts.x * 0.5f), floorf(y0 - ts.y - 4.f), IM_COL32(255, 255, 255, 235), buf);

        // beside it: last jump, strafe state
        float tx = x0 + w + 10.f, ty = y0 + 4.f;
        if (haveJump) {
            float g = landSp - takeoffSp;
            snprintf(buf, sizeof(buf), "%.0f -> %.0f (%+.0f)", takeoffSp, landSp, g);
            ShadowText(dl, font, 13.f, tx, ty, g >= 0.f ? IM_COL32(77, 242, 115, 230) : IM_COL32(255, 77, 77, 230), buf);
        } else ShadowText(dl, font, 13.f, tx, ty, IM_COL32(200, 200, 200, 160), "no jump yet");
        static const char* kModes[] = { "off", "directional", "subtick", "classic" };
        const char* m = (mode >= 0 && mode < 4) ? kModes[mode] : "?";
        if (mode == 0) snprintf(buf, sizeof(buf), "strafe off");
        else snprintf(buf, sizeof(buf), "strafe %s: %s", m, acted ? "on" : (why ? why : "-"));
        ShadowText(dl, font, 13.f, tx, ty + 16.f, acted ? IM_COL32(110, 180, 255, 230) : IM_COL32(200, 200, 200, 180), buf);
    }
}
