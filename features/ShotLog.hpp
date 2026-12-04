#pragma once
#include <Windows.h>
#include <cmath>
#include <cstring>
#include "../debug/Log.hpp"
#include "../debug/Profile.hpp"
#include "../memory/Memory.hpp"
#include "../interfaces/Schema.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Skeleton.hpp"
#include "Ragebot.hpp"
#include "../engine/Visibility.hpp"
#include "../engine/TickContext.hpp"

// Shot log: every ragebot attack press, resolved to hit / miss, with a best-effort miss
// reason. Used by the in-game tests (tests/), reusable for hit markers / "body aim after
// N misses" later. Off (no cost) unless g_enabled; game thread only (Tick from
// hkCreateMove, after the ragebot).
//
// Signals (all read from the local client, no game-event listener yet):
//   - press:  Ragebot::g_shotSeq / g_shot (filled when the ragebot decides to press).
//   - fired:  the active weapon's m_nNextPrimaryAttackTick moves forward within
//             kFireTicks of the press (the client predicted the shot). Presses that never
//             fire (weapon not ready after all, press lost) are counted as "nofire".
//   - hit:    C_CSPlayerPawn::m_pBulletServices -> CCSPlayer_BulletServices::
//             m_totalHitsOnServer (schema; +0x48 in build 2000951) of the local player goes
//             up. It is the server's count of our bullets that hit a player, networked
//             back, so it is the server's verdict, not a client guess. A rise of k at tick T
//             is given to the k most recent fired, unresolved shots pressed at least one
//             tick before T. That is right as long as the server's answer comes back
//             faster than the weapon fires again (offline: 1-3 ticks against 6+ between
//             AK shots); the observed delay is printed (latency) so a wrong pairing shows.
//             Fallback when the counter is unavailable: a health drop of the shot's target.
//   - damage / headshot: the target's m_iHealth drop seen on the same tick. With the test
//             damage scales (tests/Scenarios.hpp: head x0.05, body x0.02) a head hit takes
//             >= kHeadDrop health and a body hit at most ~3, for every gun tested. A hit that
//             kills only shows the health that was left: those are flagged `killed` and left
//             out of the headshot rate.
//   - miss:   no hit kResolveTicks after the press.
//
// Miss reasons (checked at the press tick unless said otherwise; first match wins):
//   occlusion      the eye -> aimed point trace (bullet mask) no longer reaches the target.
//   lagcomp/moved  judged around the press only (a miss resolves ~16 ticks later, by then
//                  a walking target has always moved): the target was teleported at the
//                  press (> 400 u/s: no lag compensation history), its path left the
//                  straight line of its press velocity by more than 2 units within
//                  kPathTicks ticks after the press (turned, stopped, started: the record
//                  the server rewinds to may not be where we saw it), or it was moving and
//                  the centre line only hits it where it was at the press, not shifted by
//                  kLagFrac of a tick of its movement either way (the shot depended on
//                  sub-tick timing). A target walking steadily whose capsules the centre
//                  line still hits after that shift is not "moved": the miss is spread.
//   recoil         the bullet's centre line (sent angles + aim punch) misses every hitbox
//                  capsule, and the punch is over 0.05 deg: recoil moved it off.
//   spread         the centre line hits a capsule and the weapon has spread/inaccuracy:
//                  the random spread offset took the bullet off the target.
//   resolver       the target's eye yaw changed by more than 15 deg between the press and
//                  the resolution while it stood still (its hitboxes turned). Mostly n/a vs
//                  bot_stop bots.
//   unknown        none of the above (e.g. centre line on the target, no spread: the server
//                  disagreed about the target's pose or the punch on the shot tick).
//   wall           (shots the ragebot fired through a wall, Ragebot::ShotInfo::wall) the
//                  autowall predicted damage but no hit registered. Such shots are never
//                  "occlusion" (hidden was the point). Kept as RUnknown + Shot::wallMiss so
//                  the reason table stays the size tests/OverlayDraw.hpp mirrors; use
//                  ReasonName() for the text.
namespace ShotLog {

    enum Reason : int { RNone = 0, ROcclusion, RMoved, RRecoil, RSpread, RResolver, RUnknown, RCount };
    inline const char* kReasonNames[RCount] = { "-", "occlusion", "lagcomp/moved", "recoil", "spread", "resolver", "unknown" };
    enum State : int { Pending = 0, Hit, Miss, NoFire };

    constexpr int kFireTicks    = 4;    // a press must fire within this many ticks
    constexpr int kResolveTicks = 16;   // no hit by then (250 ms): miss
    constexpr int kHeadDrop     = 5;    // health drop >= this = head (test damage scales only)
    constexpr int kPathTicks    = 2;    // ticks after the press the target's path is checked
    constexpr float kPathDev    = 2.f;  // units off the press velocity's line: "moved"
    constexpr float kLagFrac    = 0.5f; // the centre line must hit the target shifted by this much of a tick's movement
    constexpr float kTeleport   = 400.f;// u/s: faster is a teleport, not movement
    constexpr int kMax          = 1024;

    struct Shot {
        Ragebot::ShotInfo in;
        float   dist;          // eye -> aimed point
        float   spread, inacc; // weapon getters at the press
        int     hc;            // exact hit chance % of the shot's real direction (-1 unavailable)
        Vector3 tOrigin;       // target origin at the press
        Vector3 tVel;          // target velocity estimate at the press (origin delta per tick)
        float   tDev;          // most the target left the press velocity's line within kPathTicks ticks
        bool    centreLag;     // centre line still hits the target shifted by +-kLagFrac tick of movement
        float   tYaw;          // target eye yaw at the press
        bool    visible;       // trace eye -> point reached the target at the press
        bool    centreEff;     // centre line (sent + punch) hits a capsule
        bool    centreAim;     // centre line along the sent angles hits a capsule
        float   punchLen;      // |punch| in degrees
        bool    fired;
        int     fireTick;
        int     state;         // State
        int     dmg;           // health drop seen with the hit (0 = none seen)
        bool    head;
        bool    killed;        // the hit killed the target: its drop is only the health it had left, so head is unknown
        int     reason;        // Reason (misses)
        int     latency;       // ticks from the press to the hit
        int     tag;           // caller's label (test case index), g_tag at the press
        bool    wallMiss;      // a wall shot (in.wall) with predicted damage > 0 that missed: reason "wall"
    };

    // Miss reason text of a shot ("wall" for wallbang misses, see the top).
    inline const char* ReasonName(const Shot& s) {
        if (s.wallMiss) return "wall";
        return s.reason >= 0 && s.reason < RCount ? kReasonNames[s.reason] : "?";
    }

    inline bool      g_enabled = false;
    inline int       g_tag     = 0;
    inline Shot      g_shots[kMax];
    inline int       g_count   = 0;
    inline int       g_hitsBySignal[2] = {};   // [0] server hit counter, [1] health fallback

    // schema
    inline uintptr_t m_pBulletServices = 0, m_totalHitsOnServer = 0, m_nNextPrimaryAttackTick = 0;

    inline bool Resolve() {
        int32_t bs = Schema::Offset("C_CSPlayerPawn", "m_pBulletServices");
        int32_t th = Schema::Offset("CCSPlayer_BulletServices", "m_totalHitsOnServer");
        int32_t na = Schema::Offset("C_BasePlayerWeapon", "m_nNextPrimaryAttackTick");
        m_pBulletServices   = bs > 0 && bs < 0x10000 ? (uintptr_t)bs : 0;
        m_totalHitsOnServer = th > 0 && th < 0x1000  ? (uintptr_t)th : 0;
        m_nNextPrimaryAttackTick = na > 0 && na < 0x10000 ? (uintptr_t)na : 0;
        if (m_pBulletServices && m_totalHitsOnServer)
            Log::Ok("[shotlog] hits: pawn+0x%X -> bullet services +0x%X (m_totalHitsOnServer)", bs, th);
        else
            Log::Warn("[shotlog] m_pBulletServices / m_totalHitsOnServer not in the schema: hits from health drops only");
        return m_pBulletServices && m_totalHitsOnServer;
    }

    inline int HitCounter(uintptr_t local) {
        if (!m_pBulletServices || !m_totalHitsOnServer || !local) return -1;
        uintptr_t bs = Read<uintptr_t>(local + m_pBulletServices);
        return bs ? Read<int32_t>(bs + m_totalHitsOnServer) : -1;
    }

    // Does the line from eye along `ang` hit one of the pawn's hitbox capsules?
    // off: shift every capsule by this much (the target somewhere else along its path).
    inline bool LineHits(uintptr_t pawn, const Vector3& eye, const Vector3& ang, float range, const Vector3& off = {}) {
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPoints(pawn, caps, Skeleton::kMaxBoxes);
        const float kDeg = 0.017453292f;
        float sp = sinf(ang.x * kDeg), cp = cosf(ang.x * kDeg), sy = sinf(ang.y * kDeg), cy = cosf(ang.y * kDeg);
        Vector3 end = eye + Vector3(cp * cy, cp * sy, -sp) * range;
        for (int i = 0; i < n; ++i)
            if (caps[i].radius > 0.f && Ragebot::SegSegDist2(eye, end, caps[i].a + off, caps[i].b + off) <= caps[i].radius * caps[i].radius)
                return true;
        return false;
    }

    // ---- per-tick state ----
    inline int       g_lastTick = -1;
    inline LONG      g_lastSeq  = 0;
    inline int       g_lastHits = -1;
    inline int       g_lastNextAttack = 0;
    inline uintptr_t g_lastWeapon = 0;
    inline int       g_hp[65] = {};
    inline uintptr_t g_hpPawn[65] = {};
    inline Vector3   g_pos[65] = {};

    inline void Reset() {
        g_count = 0; g_hitsBySignal[0] = g_hitsBySignal[1] = 0;
        g_lastTick = -1; g_lastSeq = Ragebot::g_shotSeq; g_lastHits = -1; g_lastWeapon = 0;
        memset(g_hp, 0, sizeof(g_hp)); memset(g_hpPawn, 0, sizeof(g_hpPawn));
    }

    inline void ResolveMiss(Shot& s, uintptr_t client_base) {
        s.state = Miss;
        uintptr_t pawn = s.in.pawn;
        bool same = pawn && EntityCache::g_slotPawn[s.in.slot].load(std::memory_order_relaxed) == pawn && IsAlive(pawn);
        float yawNow = same ? Read<Vector3>(pawn + EO::m_angEyeAngles).y : s.tYaw;
        float dyaw = fabsf(Aimbot::AngleDiff(yawNow, s.tYaw));
        (void)client_base;
        float speed = s.tVel.Length();
        bool moved = speed > kTeleport || s.tDev > kPathDev || (speed > 10.f && s.centreEff && !s.centreLag);
        if (s.in.wall) {
            // fired through a wall on purpose: not occlusion
            s.wallMiss = s.in.dmg > 0.f;
            s.reason   = RUnknown;
            if (!s.wallMiss) {
                if (moved)                                         s.reason = RMoved;
                else if (!s.centreEff && s.punchLen > 0.05f)       s.reason = RRecoil;
                else if (s.centreEff && s.spread + s.inacc > 1e-4f) s.reason = RSpread;
                else if (dyaw > 15.f)                              s.reason = RResolver;
            }
            return;
        }
        if (!s.visible)                                            s.reason = ROcclusion;
        else if (moved)                                            s.reason = RMoved;
        else if (!s.centreEff && s.punchLen > 0.05f)               s.reason = RRecoil;
        else if (s.centreEff && s.spread + s.inacc > 1e-4f)        s.reason = RSpread;
        else if (dyaw > 15.f)                                      s.reason = RResolver;
        else                                                       s.reason = RUnknown;
    }

    // Once per tick, after Ragebot::OnCreateMove.
    inline void Tick(const TickContext& ctx) {
        int tick = ctx.tick;
        uintptr_t client_base = ctx.client, local = ctx.pawn;
        if (!g_enabled || tick == g_lastTick || !local) return;
        int dt = g_lastTick >= 0 ? tick - g_lastTick : 1;
        if (dt <= 0 || dt > 64) dt = 1;
        g_lastTick = tick;

        // per-slot health and position
        int drop[65] = {};
        Vector3 vel[65];
        for (int i = 1; i <= 64; ++i) {
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn) { g_hpPawn[i] = 0; continue; }
            int hp = Read<int32_t>(pawn + EO::m_iHealth);
            Vector3 o = GetAbsOrigin(pawn);
            if (g_hpPawn[i] == pawn) {
                if (hp < g_hp[i]) drop[i] = g_hp[i] - hp;
                vel[i] = (o - g_pos[i]) * (64.f / (float)dt);
            }
            g_hpPawn[i] = pawn; g_hp[i] = hp; g_pos[i] = o;
        }

        // new press
        LONG seq = Ragebot::g_shotSeq;
        if (seq != g_lastSeq) {
            g_lastSeq = seq;
            if (g_count < kMax) {
                Shot& s = g_shots[g_count++];
                memset(&s, 0, sizeof(s));
                s.in = Ragebot::g_shot;
                s.tag = g_tag;
                s.dist = (s.in.point - s.in.eye).Length();
                s.punchLen = sqrtf(s.in.punch.x * s.in.punch.x + s.in.punch.y * s.in.punch.y);
                int slot = s.in.slot >= 1 && s.in.slot <= 64 ? s.in.slot : 0;
                s.tOrigin = s.in.pawn ? GetAbsOrigin(s.in.pawn) : Vector3{};
                s.tVel = slot ? vel[slot] : Vector3{};
                s.tYaw = s.in.pawn ? Read<Vector3>(s.in.pawn + EO::m_angEyeAngles).y : 0.f;
                s.visible = Visibility::PointVisible(local, s.in.eye, s.in.point, s.in.pawn);
                float range = s.dist + 128.f;
                s.centreEff = LineHits(s.in.pawn, s.in.eye, s.in.ang + s.in.punch, range);
                s.centreAim = LineHits(s.in.pawn, s.in.eye, s.in.ang, range);
                Vector3 shift = s.tVel * (kLagFrac / 64.f);
                s.centreLag = s.centreEff && LineHits(s.in.pawn, s.in.eye, s.in.ang + s.in.punch, range, shift) &&
                              LineHits(s.in.pawn, s.in.eye, s.in.ang + s.in.punch, range, shift * -1.f);
                // exact hit chance along the bullet's real direction (sent + punch); this
                // also refreshes the weapon's spread / inaccuracy
                uintptr_t w = ctx.weapon;
                int hcSave = Ragebot::g_hc;
                s.hc = -1;
                if (w && s.in.pawn) {
                    Ragebot::g_hc = -1;
                    Ragebot::HitChanceOk(w, s.in.pawn, s.in.eye, s.in.ang + s.in.punch, true);
                    s.hc = Ragebot::g_hc;
                }
                Ragebot::g_hc = hcSave;
                s.spread = Ragebot::g_hcSpread; s.inacc = Ragebot::g_hcInacc;
            }
        }

        // the target's path right after the press, against the press velocity's straight line
        for (int i = g_count - 1; i >= 0; --i) {
            Shot& s = g_shots[i];
            int d = tick - s.in.tick;
            if (d > kPathTicks) break;
            int slot = s.in.slot >= 1 && s.in.slot <= 64 ? s.in.slot : 0;
            if (d <= 0 || !slot || g_hpPawn[slot] != s.in.pawn) continue;
            float dev = (g_pos[slot] - (s.tOrigin + s.tVel * ((float)d / 64.f))).Length();
            if (dev > s.tDev) s.tDev = dev;
        }

        // fired? the weapon's next attack tick moved forward
        uintptr_t w = ctx.weapon;
        int na = (w && m_nNextPrimaryAttackTick) ? Read<int32_t>(w + m_nNextPrimaryAttackTick) : 0;
        bool firedNow = w && w == g_lastWeapon && na > g_lastNextAttack;
        g_lastWeapon = w; g_lastNextAttack = na;
        if (firedNow) {
            for (int i = g_count - 1; i >= 0; --i) {
                Shot& s = g_shots[i];
                if (s.state != Pending || s.fired) continue;
                if (tick - s.in.tick > kFireTicks) break;
                s.fired = true; s.fireTick = tick;
                break;
            }
        }

        // hits from the server counter
        int hits = HitCounter(local);
        int k = (g_lastHits >= 0 && hits > g_lastHits) ? hits - g_lastHits : 0;
        if (hits >= 0) g_lastHits = hits;
        int src = 0;
        if (hits < 0) {
            // fallback: a drop on the target of a pending shot
            for (int i = g_count - 1; i >= 0 && !k; --i) {
                const Shot& s = g_shots[i];
                if (s.state == Pending && s.fired && s.in.slot >= 1 && s.in.slot <= 64 && drop[s.in.slot]) { k = 1; src = 1; }
            }
        }
        for (int i = g_count - 1; i >= 0 && k > 0; --i) {
            Shot& s = g_shots[i];
            if (s.state != Pending || !s.fired || s.in.tick >= tick) continue;
            s.state = Hit; --k;
            s.latency = tick - s.in.tick;
            int slot = s.in.slot >= 1 && s.in.slot <= 64 ? s.in.slot : 0;
            if (slot && drop[slot]) { s.dmg = drop[slot]; drop[slot] = 0; }
            uintptr_t now = slot ? EntityCache::g_slotPawn[slot].load(std::memory_order_relaxed) : 0;
            s.killed = !now || now != s.in.pawn || g_hp[slot] <= 0;
            s.head = s.dmg >= kHeadDrop;
            ++g_hitsBySignal[src];
        }

        // timeouts
        for (int i = 0; i < g_count; ++i) {
            Shot& s = g_shots[i];
            if (s.state != Pending) continue;
            if (!s.fired && tick - s.in.tick > kFireTicks) s.state = NoFire;
            else if (s.fired && tick - s.in.tick > kResolveTicks) ResolveMiss(s, client_base);
        }
    }

    inline int PendingCount() {
        int n = 0;
        for (int i = 0; i < g_count; ++i) if (g_shots[i].state == Pending) ++n;
        return n;
    }
}
