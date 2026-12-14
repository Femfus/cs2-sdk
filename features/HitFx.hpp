#pragma once
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <climits>
#include <algorithm>
#include <imgui.h>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../math/Vector.hpp"
#include "../math/W2S.hpp"
#include "../render/Draw.hpp"
#include "../engine/TickContext.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Skeleton.hpp"
#include "Ragebot.hpp"
#include "ShotLog.hpp"
#include "AimPunch.hpp"
#include "OnlineLog.hpp"

// Hit feedback: a hitmarker at the crosshair and a floating damage number at the hit, for
// every hit the local player lands (manual, legit aimbot or ragebot alike).
//
// Game thread (Tick, from hkCreateMove once per tick):
//   - our hits:  CCSPlayer_BulletServices::m_totalHitsOnServer of the local pawn goes up
//                (ShotLog::HitCounter, the server's verdict). Each rise is a "credit".
//   - damage:    the health drop of every other player per tick (exact damage; a drop to 0
//                or the pawn leaving the alive list = kill, damage = the health it had left).
//   - pairing:   credits and drops wait up to kWindow ticks for each other (the two fields
//                can arrive in different snapshots); each credit releases one waiting drop,
//                the ragebot's target first, then the drop whose pawn lies closest to our
//                shot line. Only enemies' drops are kept (teammates are never credited).
//                Drops nobody claims (others' hits, falls, grenades) expire. Without the
//                counter: every enemy drop within kWindow ticks of our own shot (weapon's
//                next attack tick moved forward).
//   - position:  the ragebot's aimed point when its last shot went to that target, else the
//                point on the target's hitbox capsules closest to the line of our last shot
//                (eye + view angles + aim punch). Headshot = that capsule is hitgroup 1 (or
//                the ragebot aimed at the head).
//   Events go into a small queue under g_lock.
// Render thread (Draw, from Present inside the ImGui frame): takes the queue, keeps up to
// kMaxNums numbers (several hits on one target within the stack window merge into one rising
// total) and one hitmarker, animates them on ImGui's clock and projects the 3D anchors with
// this frame's view matrix.
namespace HitFx {

    struct Event {
        Vector3 pos;
        int     slot;
        int     dmg;
        bool    head;
        bool    kill;
        bool    exact;   // the ragebot's aimed point (else the closest capsule to the shot line)
    };

    // ---- test / debug counters ----
    inline std::atomic<long> g_spawned{ 0 };   // events made on the game thread
    inline std::atomic<long> g_merged{ 0 };    // events stacked into a number already on screen
    inline std::atomic<long> g_drawn{ 0 };     // numbers + hitmarkers that reached the screen (first frame drawn)
    inline std::atomic<int>  g_live{ 0 };      // numbers alive right now
    inline std::atomic<int>  g_lastDmg{ 0 };   // damage of the last event
    inline std::atomic<int>  g_lastSlot{ 0 };

    constexpr int kQueue    = 32;
    constexpr int kMaxNums  = 32;
    constexpr int kWindow   = 4;      // ticks a credit / a drop waits for the other half
    constexpr int kShotAge  = 32;     // ticks a recorded shot direction stays usable for positions

    namespace detail {
        inline SRWLOCK g_lock = SRWLOCK_INIT;
        inline Event   g_queue[kQueue];
        inline int     g_queued = 0;

        // ---- game thread ----
        struct Drop { int slot; uintptr_t pawn; int dmg; bool kill; int age; };
        inline Drop      g_drops[16];
        inline int       g_nDrops = 0;
        inline int       g_lastTick = -1;
        inline int       g_lastHits = -1;
        inline int       g_credits = 0, g_creditAge = 0;
        inline uintptr_t g_pawn[65] = {};
        inline int       g_hp[65] = {};
        inline uintptr_t g_lastWeapon = 0;
        inline int       g_lastNextAttack = 0;
        inline int       g_fireTick = INT_MIN / 2;
        inline Vector3   g_fireEye{}, g_fireAng{};
        inline LONG      g_seenShotSeq = 0;
        inline int       g_rageTick = INT_MIN / 2;
        inline Ragebot::ShotInfo g_rage{};

        inline float Clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }

        inline void Reset() {
            g_nDrops = 0; g_lastTick = -1; g_lastHits = -1; g_credits = 0; g_creditAge = 0;
            memset(g_pawn, 0, sizeof(g_pawn)); memset(g_hp, 0, sizeof(g_hp));
            g_lastWeapon = 0; g_lastNextAttack = 0;
            g_fireTick = g_rageTick = INT_MIN / 2;
            g_seenShotSeq = Ragebot::g_shotSeq;
        }

        // Closest points of segments p1q1 / p2q2 (Ericson, Real-Time Collision Detection 5.1.9).
        inline void ClosestSegSeg(const Vector3& p1, const Vector3& q1, const Vector3& p2, const Vector3& q2,
                                  Vector3& c1, Vector3& c2) {
            Vector3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
            float a = d1.Dot(d1), e = d2.Dot(d2), f = d2.Dot(r), s = 0.f, t = 0.f;
            const float eps = 1e-6f;
            if (a <= eps && e <= eps) { s = t = 0.f; }
            else if (a <= eps) { s = 0.f; t = Clamp01(f / e); }
            else {
                float c = d1.Dot(r);
                if (e <= eps) { t = 0.f; s = Clamp01(-c / a); }
                else {
                    float b = d1.Dot(d2), den = a * e - b * b;
                    s = den != 0.f ? Clamp01((b * f - c * e) / den) : 0.f;
                    t = (b * s + f) / e;
                    if (t < 0.f)      { t = 0.f; s = Clamp01(-c / a); }
                    else if (t > 1.f) { t = 1.f; s = Clamp01((b - c) / a); }
                }
            }
            c1 = p1 + d1 * s; c2 = p2 + d2 * t;
        }

        // Where on `pawn` the shot along eye/ang most likely landed; head = hitgroup 1.
        // `miss` (optional): how far the shot line passes outside the closest capsule (<= 0 = through
        // it); 1e30 when the pawn has no readable hitboxes.
        inline Vector3 HitPoint(uintptr_t pawn, const Vector3& eye, const Vector3& ang, bool& head, float* miss = nullptr) {
            head = false;
            Skeleton::Capsule caps[Skeleton::kMaxBoxes];
            int n = Skeleton::HitboxPoints(pawn, caps, Skeleton::kMaxBoxes);
            const float kDeg = 0.017453292f;
            float sp = sinf(ang.x * kDeg), cp = cosf(ang.x * kDeg), sy = sinf(ang.y * kDeg), cy = cosf(ang.y * kDeg);
            Vector3 end = eye + Vector3(cp * cy, cp * sy, -sp) * 8192.f;
            float best = 1e30f; Vector3 out{};
            for (int i = 0; i < n; ++i) {
                if (!(caps[i].radius > 0.f)) continue;
                Vector3 onRay, onAxis;
                ClosestSegSeg(eye, end, caps[i].a, caps[i].b, onRay, onAxis);
                float d = (onRay - onAxis).Length();
                float score = d - caps[i].radius;
                if (score < best) {
                    best = score;
                    out  = d <= caps[i].radius ? onRay : onAxis + (onRay - onAxis) * (caps[i].radius / d);
                    head = caps[i].group == 1;
                }
            }
            if (miss) *miss = best;
            if (best < 1e29f && std::isfinite(out.x) && std::isfinite(out.z)) return out;
            return GetAbsOrigin(pawn) + Vector3(0.f, 0.f, 48.f);   // no hitboxes: chest height
        }

        inline void Push(const Event& e) {
            AcquireSRWLockExclusive(&g_lock);
            if (g_queued == kQueue) { memmove(g_queue, g_queue + 1, sizeof(Event) * (kQueue - 1)); --g_queued; }
            g_queue[g_queued++] = e;
            ReleaseSRWLockExclusive(&g_lock);
        }

        inline bool RageOwns(const Drop& d, const TickContext& ctx) {
            bool rageLast = ctx.tick - g_rageTick <= kShotAge && g_rageTick >= g_fireTick - ShotLog::kFireTicks;
            return rageLast && g_rage.slot == d.slot && g_rage.pawn == d.pawn;
        }

        // How well a drop matches our last shot (lower = better): the ragebot's target first,
        // then the distance from the shot line to the pawn's hitboxes.
        inline float MatchScore(const Drop& d, const TickContext& ctx) {
            if (RageOwns(d, ctx)) return -1e30f;
            bool recent = ctx.tick - g_fireTick <= kShotAge, head = false;
            float miss = 1e30f;
            HitPoint(d.pawn, recent ? g_fireEye : ctx.eye, recent ? g_fireAng : ctx.view, head, &miss);
            return std::isfinite(miss) ? miss : 1e30f;
        }

        inline void Emit(const Drop& d, const TickContext& ctx) {
            Event e{};
            e.slot = d.slot; e.dmg = d.dmg; e.kill = d.kill;
            if (RageOwns(d, ctx)) {
                e.pos = g_rage.point; e.head = g_rage.hitbox == Ragebot::HbHead; e.exact = true;
            } else {
                bool recent = ctx.tick - g_fireTick <= kShotAge;
                e.pos = HitPoint(d.pawn, recent ? g_fireEye : ctx.eye, recent ? g_fireAng : ctx.view, e.head);
            }
            Push(e);
            g_spawned.fetch_add(1);
            g_lastDmg = e.dmg; g_lastSlot = e.slot;
            Log::Info("[hitfx] hit slot=%d dmg=%d%s%s at (%.0f %.0f %.0f) %s", e.slot, e.dmg,
                      e.head ? " head" : "", e.kill ? " kill" : "", e.pos.x, e.pos.y, e.pos.z,
                      e.exact ? "rage point" : "shot line");
        }

        inline void AddDrop(int slot, uintptr_t pawn, int dmg, bool kill, int localTeam) {
            if (dmg <= 0) return;
            if (!GameState::IsEnemyTeam(Read<uint8_t>(pawn + EO::m_iTeamNum), localTeam)) return;   // never credit teammates
            if (g_nDrops == (int)(sizeof(g_drops) / sizeof(g_drops[0]))) {
                memmove(g_drops, g_drops + 1, sizeof(Drop) * (g_nDrops - 1)); --g_nDrops;
            }
            g_drops[g_nDrops++] = { slot, pawn, dmg, kill, 0 };
        }
    }

    // Once per tick from hkCreateMove (game thread), after the ragebot.
    inline void Tick(const TickContext& ctx) {
        using namespace detail;
        OnlineLog::Tick(ctx);   // the online log ([olog] lines): its own once-per-tick work, before the hit feedback's early return
        if (!(g_cfg.hitfx_marker || g_cfg.hitfx_numbers) || !ctx.pawn || ctx.tick < 0) {
            if (g_lastTick != -1) Reset();
            return;
        }
        int tick = ctx.tick;
        if (tick == g_lastTick) return;
        g_lastTick = tick;

        // our last shot: direction for positions (weapon's next attack tick moved forward)
        uintptr_t w = ctx.weapon;
        int na = (w && ShotLog::m_nNextPrimaryAttackTick) ? Read<int32_t>(w + ShotLog::m_nNextPrimaryAttackTick) : 0;
        if (w && w == g_lastWeapon && na > g_lastNextAttack) {
            Vector3 punch{};
            AimPunch::Get(ctx.pawn, punch);
            g_fireTick = tick; g_fireEye = ctx.eye; g_fireAng = ctx.view + punch;
        }
        g_lastWeapon = w; g_lastNextAttack = na;
        LONG seq = Ragebot::g_shotSeq;
        if (seq != g_seenShotSeq) { g_seenShotSeq = seq; g_rage = Ragebot::g_shot; g_rageTick = tick; }

        // health drops of every other player (enemies only, see AddDrop)
        int localTeam = Read<uint8_t>(ctx.pawn + EO::m_iTeamNum);
        for (int i = 1; i <= 64; ++i) {
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn) {
                if (g_pawn[i]) {   // left the alive list since last tick: died now, or went dormant
                    int hp = Read<int32_t>(g_pawn[i] + EO::m_iHealth);
                    if ((hp <= 0 || !IsAlive(g_pawn[i])) && g_hp[i] > 0)
                        AddDrop(i, g_pawn[i], g_hp[i], true, localTeam);   // dead: the damage is what it had left
                }
                g_pawn[i] = 0;
                continue;
            }
            int hp = Read<int32_t>(pawn + EO::m_iHealth);
            if (g_pawn[i] == pawn && hp < g_hp[i] && g_hp[i] > 0)
                AddDrop(i, pawn, g_hp[i] - (hp > 0 ? hp : 0), hp <= 0, localTeam);
            g_pawn[i] = pawn; g_hp[i] = hp;
        }

        // credits: rises of the server's hit counter
        int hits = ShotLog::HitCounter(ctx.pawn);
        if (hits >= 0) {
            if (g_lastHits >= 0 && hits > g_lastHits) { g_credits += hits - g_lastHits; g_creditAge = 0; }
            g_lastHits = hits;   // a drop (new round, respawn) just resyncs
        } else if (g_nDrops && tick - g_fireTick <= kWindow) {
            g_credits = g_nDrops; g_creditAge = 0;   // no counter: every drop right after our own shot
        }

        // each credit releases one drop, best match to our shot first; unspent credits and
        // unclaimed drops keep waiting (the other half can arrive a snapshot later)
        if (g_credits > 0 && g_nDrops > 0) {
            int n = g_credits < g_nDrops ? g_credits : g_nDrops;
            if (n < g_nDrops) {
                float score[16];
                for (int i = 0; i < g_nDrops; ++i) score[i] = MatchScore(g_drops[i], ctx);
                for (int a = 0; a < n; ++a) {   // partial selection sort: best n to the front
                    int b = a;
                    for (int i = a + 1; i < g_nDrops; ++i) if (score[i] < score[b]) b = i;
                    std::swap(score[a], score[b]); std::swap(g_drops[a], g_drops[b]);
                }
            }
            for (int i = 0; i < n; ++i) Emit(g_drops[i], ctx);
            memmove(g_drops, g_drops + n, sizeof(Drop) * (g_nDrops - n));
            g_nDrops -= n; g_credits -= n;
        }

        // expire what found no partner
        int k = 0;
        for (int i = 0; i < g_nDrops; ++i) if (++g_drops[i].age <= kWindow) g_drops[k++] = g_drops[i];
        g_nDrops = k;
        if (g_credits > 0 && ++g_creditAge > kWindow) g_credits = 0;
    }

    // ---------------------------------------------------------------- render thread
    namespace detail {
        struct Num {
            Vector3  pos;
            int      slot;
            int      total;
            bool     head, kill, merged, drawn;
            double   born;
            float    drift;      // horizontal drift in px at the end of the rise (size 1)
        };
        inline Num      g_nums[kMaxNums];
        inline int      g_nNums = 0;
        inline uint32_t g_seq = 0;

        struct Marker { double born = -1.0; bool head = false, kill = false, drawn = false; };
        inline Marker g_marker;

        inline float EaseOutCubic(float u) { u = Clamp01(u); float v = 1.f - u; return 1.f - v * v * v; }
        // overshoots to ~1.1 and settles at 1
        inline float EaseOutBack(float u) {
            u = Clamp01(u);
            const float c1 = 1.70158f, c3 = c1 + 1.f;
            float v = u - 1.f;
            return 1.f + c3 * v * v * v + c1 * v * v;
        }
        inline float Smooth(float u) { u = Clamp01(u); return u * u * (3.f - 2.f * u); }

        inline ImU32 WithAlpha(const float c[4], float a) {
            return ImGui::ColorConvertFloat4ToU32({ c[0], c[1], c[2], c[3] * Clamp01(a) });
        }

        // text with a 1 px black outline, centred on (x, y)
        inline void OutlinedText(ImDrawList* dl, ImFont* font, float size, float x, float y, ImU32 col, float a, const char* s) {
            ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.f, s);
            float tx = floorf(x - ts.x * 0.5f), ty = floorf(y - ts.y * 0.5f);
            ImU32 sh = IM_COL32(0, 0, 0, (int)(200.f * Clamp01(a)));
            dl->AddText(font, size, { tx - 1.f, ty }, sh, s);
            dl->AddText(font, size, { tx + 1.f, ty }, sh, s);
            dl->AddText(font, size, { tx, ty - 1.f }, sh, s);
            dl->AddText(font, size, { tx, ty + 1.f }, sh, s);
            dl->AddText(font, size, { tx, ty }, col, s);
        }

        inline void Spawn(const Event& e, double now) {
            if (g_cfg.hitfx_marker) {
                bool keepKill = g_marker.kill && g_marker.born >= 0.0 && now - g_marker.born < 0.15;
                g_marker = { now, e.head, e.kill || keepKill, false };
            }
            if (!g_cfg.hitfx_numbers) return;
            float life = g_cfg.hitfx_duration;
            if (g_cfg.hitfx_stack) {
                // several hits on one target in quick succession: one rising total
                for (int i = 0; i < g_nNums; ++i) {
                    Num& n = g_nums[i];
                    if (n.slot != e.slot || now - n.born > (double)(life * 0.6f)) continue;
                    n.total += e.dmg; n.head |= e.head; n.kill |= e.kill;
                    n.pos = e.pos; n.born = now; n.merged = true;
                    g_merged.fetch_add(1);
                    return;
                }
            }
            if (g_nNums == kMaxNums) { memmove(g_nums, g_nums + 1, sizeof(Num) * (kMaxNums - 1)); --g_nNums; }
            uint32_t h = (++g_seq) * 2654435761u;
            float drift = ((float)((h >> 8) & 0xFF) / 255.f) * 2.f - 1.f;   // -1..1
            drift = (drift < 0.f ? -1.f : 1.f) * (6.f + fabsf(drift) * 14.f);
            g_nums[g_nNums++] = { e.pos, e.slot, e.dmg, e.head, e.kill, false, false, now, drift };
        }

        inline void DrawMarker(ImDrawList* dl, float cx, float cy, double now) {
            Marker& m = g_marker;
            if (m.born < 0.0) return;
            float life = (std::max)(0.2f, (std::min)(1.2f, g_cfg.hitfx_duration * 0.45f));
            float age = (float)(now - m.born);
            if (age >= life || age < 0.f) { m.born = -1.0; return; }
            float t = age / life, k = g_cfg.hitfx_size;
            float a = t < 0.5f ? 1.f : 1.f - Smooth((t - 0.5f) / 0.5f);
            // pop: starts 50% bigger and snaps in, then the arms drift outwards a little
            float pop = 1.f + 0.5f * (1.f - EaseOutCubic(age / 0.12f));
            float gap = (m.kill ? 5.f : 4.f) * k * (1.f + 0.35f * EaseOutCubic(t)) * pop;
            float len = (m.kill ? 10.f : m.head ? 8.5f : 7.f) * k * pop;
            float th  = (m.kill ? 2.6f : 2.f) * k;
            const float* c = m.kill ? g_cfg.hitfx_col_kill : m.head ? g_cfg.hitfx_col_head : g_cfg.hitfx_col_normal;
            ImU32 col = WithAlpha(c, a), sh = IM_COL32(0, 0, 0, (int)(150.f * a));
            const float r2 = 0.70710678f;
            const float dx[4] = { -r2, r2, -r2, r2 }, dy[4] = { -r2, -r2, r2, r2 };
            for (int pass = 0; pass < 2; ++pass)
                for (int i = 0; i < 4; ++i) {
                    ImVec2 p0 = { cx + dx[i] * gap, cy + dy[i] * gap };
                    ImVec2 p1 = { cx + dx[i] * (gap + len), cy + dy[i] * (gap + len) };
                    if (pass == 0) dl->AddLine(p0, p1, sh, th + 2.f);
                    else           dl->AddLine(p0, p1, col, th);
                }
            if (m.kill) {   // kill: a thin ring expands and fades around the cross
                float rr = (gap + len) * (1.f + 0.6f * EaseOutCubic(t));
                dl->AddCircle({ cx, cy }, rr, WithAlpha(c, a * (1.f - t)), 32, 1.5f * k);
            }
            if (!m.drawn) { m.drawn = true; g_drawn.fetch_add(1); }
        }

        inline void DrawNumbers(ImDrawList* dl, const Matrix4x4& vm, int sw, int sh, double now) {
            ImFont* font = ImGui::GetFont();
            float life = g_cfg.hitfx_duration, k = g_cfg.hitfx_size;
            int keep = 0;
            for (int i = 0; i < g_nNums; ++i) {
                Num& n = g_nums[i];
                float age = (float)(now - n.born);
                if (age >= life || age < 0.f) continue;
                g_nums[keep++] = n;
                Num& m = g_nums[keep - 1];
                Vector2 s;
                if (!W2S(m.pos, s, vm, sw, sh)) continue;
                float t = age / life;
                float rise = EaseOutCubic(t);
                float x = s.x + m.drift * k * rise;
                float y = s.y - 46.f * k * rise;
                // pop in: overshoot from 40%; a merge pops from 135% back down instead
                float scale = m.merged ? 1.f + 0.35f * (1.f - EaseOutCubic(age / 0.16f))
                                       : 0.4f + 0.6f * EaseOutBack(age / 0.18f);
                float a = (m.merged ? 1.f : Clamp01(age / 0.05f)) * (t < 0.55f ? 1.f : 1.f - Smooth((t - 0.55f) / 0.45f));
                float size = 18.f * k * (m.kill ? 1.4f : m.head ? 1.3f : 1.f) * scale;
                const float* c = m.kill ? g_cfg.hitfx_col_kill : m.head ? g_cfg.hitfx_col_head : g_cfg.hitfx_col_normal;
                char buf[16];
                snprintf(buf, sizeof(buf), "%d", m.total);
                OutlinedText(dl, font, size, x, y, WithAlpha(c, a), a, buf);
                if (!m.drawn) { m.drawn = true; g_drawn.fetch_add(1); }
            }
            g_nNums = keep;
            g_live = keep;
        }
    }

    // Once per frame inside the ImGui frame (render thread).
    inline void Draw(const Matrix4x4& vm, int sw, int sh) {
        using namespace detail;
        Event ev[kQueue];
        int n = 0;
        AcquireSRWLockExclusive(&g_lock);
        n = g_queued;
        if (n) memcpy(ev, g_queue, sizeof(Event) * n);
        g_queued = 0;
        ReleaseSRWLockExclusive(&g_lock);

        double now = ImGui::GetTime();
        for (int i = 0; i < n; ++i) Spawn(ev[i], now);
        if (!g_cfg.hitfx_numbers) { g_nNums = 0; g_live = 0; }
        if (!g_cfg.hitfx_marker) g_marker.born = -1.0;
        if (!g_nNums && g_marker.born < 0.0) return;

        ImDrawList* dl = Draw::DL();
        DrawNumbers(dl, vm, sw, sh, now);
        DrawMarker(dl, sw * 0.5f, sh * 0.5f, now);
    }
}
