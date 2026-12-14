#pragma once
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../interfaces/Schema.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Skeleton.hpp"
#include "Ragebot.hpp"
#include "../engine/Visibility.hpp"
#include "../engine/TickContext.hpp"
#include "../engine/ServerLog.hpp"
#include "../engine/Seed.hpp"

// Shot log: every ragebot attack press, resolved to hit / miss, with a best-effort miss
// reason. Used by the in-game tests (tests/), reusable for hit markers / "body aim after
// N misses" later. Off (no cost) unless g_enabled; game thread only (Tick runs from the
// test harness's per-tick hook, tests/Tests.hpp, after the ragebot; the online log,
// features/OnlineLog.hpp, uses its helpers but not its Tick).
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
//             Fallback when the counter is unavailable or stuck at its 255 cap (the server
//             counts no further; a long test session gets there): a health drop of the
//             shot's target.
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
//                  the resolution while it stood still (its hitboxes turned) AND the shot was
//                  accurate (JudgeAccuracy below: no spread, a server-confirmed seed hit, or
//                  recoil index low + cone >= 95 %); resolverConfident marks the hard-evidence
//                  ones. Mostly n/a vs bot_stop bots.
//   unknown        none of the above (e.g. centre line on the target, no spread: the server
//                  disagreed about the target's pose or the punch on the shot tick).
//   wall           (shots the ragebot fired through a wall, Ragebot::ShotInfo::wall) the
//                  autowall predicted damage but no hit registered. Such shots are never
//                  "occlusion" (hidden was the point). Kept as RUnknown + Shot::wallMiss so
//                  the reason table stays the size tests/OverlayDraw.hpp mirrors; use
//                  ReasonName() for the text.
//
// Server truth (engine/ServerLog.hpp live, tests/Script.hpp "truth on"): each press gets the
// server's own record of the bullet (FireBullets line: seed, inaccuracy, spread, speed; the
// lag-comp head check; shoot-position error; lag-comp fallback), paired in order: a record
// goes to the oldest press of the last kFireWindow ticks that has none. Then:
//   - a press is predicted at the press tick: the exact bullet (engine/Seed.hpp: the seed of
//     the sent angles + the tick, the spread draws, the shot-tick inaccuracy; 0 / 0 when the
//     script set weapon_accuracy_nospread 1, g_noSpread) against the target's capsules ->
//     predHit. "agree" = predHit equals the server's verdict.
//   - a shot resolves kTruthTicks ticks after its record arrived (not kResolveTicks); a hit
//     counter rise that finds no pending shot turns the newest such early miss (<= kLateTicks
//     old) into a hit (lateHit), so an early resolve never loses a hit.
//   - every miss gets a truth class (TClass, first match): nofire (no record: the server did
//     not fire), seed (server seed != predicted), accuracy (inaccuracy / spread off by more
//     than max(5e-4, 5 %)), eye (shoot position mismatch line), lagcomp_time (the server fell
//     back to target time / clamped), pose_angle (head check abs angle diff > 1 deg: the
//     resolver class), pose_position (abs origin diff > 0.25 u), pose_anim (head diff > 0.5 u
//     with origin + angles equal), predicted (the prediction said miss: spread, expected),
//     hitbox (none of these: capsule model / occlusion). seed / accuracy are skipped with
//     no spread. Without truth the old reason above stays the only one.
namespace ShotLog {

    enum Reason : int { RNone = 0, ROcclusion, RMoved, RRecoil, RSpread, RResolver, RUnknown, RCount };
    inline const char* kReasonNames[RCount] = { "-", "occlusion", "lagcomp/moved", "recoil", "spread", "resolver", "unknown" };
    enum State : int { Pending = 0, Hit, Miss, NoFire };
    // truth classes of a miss (server truth on), see the top
    enum TClass : int { TNone = 0, TNoFire, TSeed, TAccuracy, TEye, TLagTime, TPoseAngle, TPosePos, TPoseAnim,
                        TPredicted, THitbox, TCount };
    inline const char* kTClassNames[TCount] = { "-", "nofire", "seed", "accuracy", "eye", "lagcomp_time", "pose_angle",
                                                "pose_position", "pose_anim", "predicted", "hitbox" };

    constexpr int kFireTicks    = 4;    // a press must fire within this many ticks
    constexpr int kResolveTicks = 16;   // no hit by then (250 ms): miss
    constexpr int kHeadDrop     = 5;    // health drop >= this = head (test damage scales only)
    constexpr int kPathTicks    = 2;    // ticks after the press the target's path is checked
    constexpr float kPathDev    = 2.f;  // units off the press velocity's line: "moved"
    constexpr float kLagFrac    = 0.5f; // the centre line must hit the target shifted by this much of a tick's movement
    constexpr float kTeleport   = 400.f;// u/s: faster is a teleport, not movement
    constexpr int kTruthTicks   = 2;    // truth: a shot resolves this many ticks after its server record
    constexpr int kTruthWait    = 8;    // truth: fired with no record this many ticks after: nofire
    constexpr int kFireWindow   = 16;   // a record pairs with a press at most this many ticks old
    constexpr int kLateTicks    = 8;    // a late hit may still turn a truth-resolved miss this old
    constexpr float kTpJump     = 64.f; // units in one tick: the target teleported (tpPress)
    constexpr int kTpTicks      = 3;
    constexpr int kMax          = 1024;

    // ---- accuracy judge of a miss whose centre line was on a capsule (T71) ----
    // The one place both this log and features/OnlineLog.hpp decide whether such a miss can be
    // blamed on the target's hitboxes ("resolver") or on our own bullet. A real session (no
    // anti-aim, enemy yaw ~1 deg) labelled 95 of 166 misses "resolver" because the exact seed
    // said hit: online the seed prediction is not verified (no server truth), and rifle sprays
    // add the recoil pattern and moving / firing inaccuracy the seed path does not pin down.
    // So "accurate" (the hitbox really was where we aimed, the bullet really went there) needs:
    //   no spread at all ("no spread"), or a seed the server confirmed hit ("seed hit"), or
    //   recoil index <= kJudgeRecoilIdx and the spread cone at the press inaccuracy hitting
    //   >= kJudgeCone % of its samples ("cone 97%"; the aim punch is already in the centre line).
    // Otherwise, first match: recoil (recoil index > kJudgeRecoilIdx: a spray bullet), inaccuracy
    // (inaccuracy > kJudgeInaccFrac x spread and > kJudgeInacc: moving / jumping / firing), spread.
    // confident: accurate by the seed / no spread, or a cone >= kJudgeCone with the recoil index
    // read. Resolver memory (t67) should learn only from misses labelled resolver AND confident.
    constexpr float kJudgeCone      = 95.f;   // % of the cone's samples on a capsule
    constexpr float kJudgeRecoilIdx = 2.f;    // m_flRecoilIndex above this: a spray bullet
    constexpr float kJudgeInaccFrac = 2.f;
    constexpr float kJudgeInacc     = 0.01f;
    enum JudgeLabel : int { JAccurate = 0, JSpread, JRecoil, JInacc };
    struct Judge {
        int  label;        // JudgeLabel
        bool confident;    // JAccurate on hard evidence (see above)
        char why[40];      // "seed hit", "cone 97%", "recoil idx 4.0, cone 41%", ...
    };
    // conePct: % of the cone at (spread, inacc) along sent + punch on a capsule, -1 unknown.
    // recoilIdx: m_flRecoilIndex at the press, < 0 unknown. seedHit: the exact seed said hit;
    // seedVerified: the server's seed matched it (server truth), else the seed is only a hint.
    inline Judge JudgeAccuracy(float spread, float inacc, int conePct, float recoilIdx, bool seedHit, bool seedVerified) {
        Judge j{};
        j.label = JSpread;
        if (!(spread + inacc > 1e-4f)) { j.label = JAccurate; j.confident = true; snprintf(j.why, sizeof(j.why), "%s", "no spread"); return j; }
        if (seedHit && seedVerified)   { j.label = JAccurate; j.confident = true; snprintf(j.why, sizeof(j.why), "%s", "seed hit"); return j; }
        if (recoilIdx > kJudgeRecoilIdx) {
            j.label = JRecoil;
            snprintf(j.why, sizeof(j.why), "recoil idx %.1f, cone %d%%%s", recoilIdx, conePct, seedHit ? ", seed" : "");
            return j;
        }
        if (conePct >= 0 && (float)conePct >= kJudgeCone) {
            j.label = JAccurate; j.confident = recoilIdx >= 0.f;
            snprintf(j.why, sizeof(j.why), "cone %d%%%s", conePct, seedHit ? ", seed" : "");
            return j;
        }
        if (inacc > kJudgeInaccFrac * spread && inacc > kJudgeInacc) j.label = JInacc;
        snprintf(j.why, sizeof(j.why), "inacc %.4f, cone %d%%%s", inacc, conePct, seedHit ? ", seed" : "");
        return j;
    }
    // m_flRecoilIndex of a weapon, -1 unreadable.
    inline float RecoilIndex(uintptr_t weapon) {
        if (!weapon || !Ragebot::m_flRecoilIndex) return -1.f;
        float r = Read<float>(weapon + Ragebot::m_flRecoilIndex);
        return std::isfinite(r) && r >= 0.f && r < 100.f ? r : -1.f;
    }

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
        int     btAge;         // a backtrack press: ticks the record was behind the live one (0 = live);
                               // centreEff / centreAim / centreLag / hc / predHit use the record's capsules
        float   punchLen;      // |punch| in degrees
        float   recoilIdx;     // m_flRecoilIndex at the press (-1 unreadable)
        bool    resolverConfident; // reason resolver on hard evidence (JudgeAccuracy): the only misses resolver memory may learn from
        char    judgeWhy[40];  // JudgeAccuracy's detail of a centre-line-on miss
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
        // prediction at the press (exact seed)
        bool    havePred;      // predHit / seedPred computed
        bool    noSpread;      // g_noSpread at the press
        bool    predHit;       // the predicted bullet hits a capsule
        int32_t seedPred;      // predicted seed
        float   predInacc, predSpread;
        bool    tpPress;       // pressed within kTpTicks ticks of the target jumping > kTpJump / appearing
        // server truth (engine/ServerLog.hpp)
        bool    truth;         // a server record is attached
        int     truthTick;     // tick it was attached
        int32_t svSeed;
        float   svInacc, svSpread, svVel;
        int     svMode;
        bool    lc;            // a head-check line (any difference)
        float   lcHead, lcPos, lcAng;
        bool    shootErr;
        float   shootDiff;
        int     lcMode;        // ServerLog::LcMode
        int     tclass;        // TClass (misses)
        int     resolveTick;
        bool    lateHit;       // resolved as a miss early, then the hit counter came
    };

    // Miss reason text of a shot ("wall" for wallbang misses, see the top).
    inline const char* ReasonName(const Shot& s) {
        if (s.wallMiss) return "wall";
        return s.reason >= 0 && s.reason < RCount ? kReasonNames[s.reason] : "?";
    }

    inline bool      g_enabled = false;
    inline bool      g_noSpread = false;       // the script set weapon_accuracy_nospread 1 (prediction: no spread)
    inline int       g_truthExtra = 0;         // server records no press took (other shooters, late)
    inline int       g_truthOther = 0;         // server records fired by another player (ServerLog::ShooterIs), skipped
    inline int       g_seedLogs = 0;           // seed mismatch diagnostics printed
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
    // (a backtrack press: the record's capsules, through Skeleton::g_capsOverride, see Tick)
    inline bool LineHits(uintptr_t pawn, const Vector3& eye, const Vector3& ang, float range, const Vector3& off = {}) {
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        const Skeleton::CapsOverride& ov = Skeleton::g_capsOverride;
        int n = 0;
        if (pawn && pawn == ov.pawn && ov.caps) {
            n = ov.n < Skeleton::kMaxBoxes ? ov.n : Skeleton::kMaxBoxes;
            memcpy(caps, ov.caps, sizeof(Skeleton::Capsule) * (size_t)(n > 0 ? n : 0));
        } else n = Skeleton::HitboxPoints(pawn, caps, Skeleton::kMaxBoxes);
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
    inline bool      g_hitsSatLogged = false;
    constexpr int    kHitsMax = 255;    // m_totalHitsOnServer stops here (a byte on the server)
    inline int       g_lastNextAttack = 0;
    inline uintptr_t g_lastWeapon = 0;
    inline int       g_hp[65] = {};
    inline uintptr_t g_hpPawn[65] = {};
    inline Vector3   g_pos[65] = {};

    inline int       g_jumpTick[65] = {};
    inline bool      g_fullLogged = false;   // the "log full" line was printed (presses past kMax are not kept)

    inline void Reset() {
        g_count = 0; g_hitsBySignal[0] = g_hitsBySignal[1] = 0;
        g_truthExtra = g_truthOther = g_seedLogs = 0;
        memset(g_jumpTick, 0, sizeof(g_jumpTick));
        g_lastTick = -1; g_lastSeq = Ragebot::g_shotSeq; g_lastHits = -1; g_lastWeapon = 0;
        memset(g_hp, 0, sizeof(g_hp)); memset(g_hpPawn, 0, sizeof(g_hpPawn));
        g_hitsSatLogged = false; g_fullLogged = false;
    }

    // A miss past occlusion / moved / centre-line recoil: JudgeAccuracy decides. Spread and
    // recoil-index misses stay RSpread here (RRecoil keeps meaning "the centre line was off",
    // what the rage scripts' misses.recoil == 0 checks), the detail goes to judgeWhy. Resolver
    // needs an accurate shot AND the target's yaw turned > 15 deg (as before); an accurate
    // shot whose target did not turn is spread with spread on, else unknown.
    inline int CentreReason(Shot& s, float dyaw) {
        bool seedOk = s.truth && s.havePred && s.svSeed == s.seedPred;   // server truth confirmed the seed
        Judge j = JudgeAccuracy(s.spread, s.inacc, s.hc, s.recoilIdx, s.havePred && s.predHit, seedOk);
        memcpy(s.judgeWhy, j.why, sizeof(s.judgeWhy));
        bool spreadOn = s.spread + s.inacc > 1e-4f;
        if (j.label != JAccurate) return RSpread;
        if (dyaw > 15.f) { s.resolverConfident = j.confident; return RResolver; }
        return spreadOn && s.centreEff ? RSpread : RUnknown;
    }

    inline void ResolveMiss(Shot& s, uintptr_t client_base) {
        s.state = Miss;
        uintptr_t pawn = s.in.pawn;
        bool same = pawn && s.in.slot >= 1 && s.in.slot <= 64 && EntityCache::g_slotPawn[s.in.slot].load(std::memory_order_relaxed) == pawn && IsAlive(pawn);
        float yawNow = same ? Read<Vector3>(pawn + EO::m_angEyeAngles).y : s.tYaw;
        float dyaw = fabsf(Aimbot::AngleDiff(yawNow, s.tYaw));
        (void)client_base;
        float speed = s.tVel.Length();
        bool moved = speed > kTeleport || s.tDev > kPathDev || (speed > 10.f && s.centreEff && !s.centreLag);
        if (s.btAge) moved = false;   // a backtrack press: the server puts the target back on the record, wherever it went since
        if (s.in.wall) {
            // fired through a wall on purpose: not occlusion
            s.wallMiss = s.in.dmg > 0.f;
            s.reason   = RUnknown;
            if (!s.wallMiss) {
                if (moved)                                         s.reason = RMoved;
                else if (!s.centreEff && s.punchLen > 0.05f)       s.reason = RRecoil;
                else if (s.centreEff || dyaw > 15.f)               s.reason = CentreReason(s, dyaw);
            }
            return;
        }
        if (!s.visible)                                            s.reason = ROcclusion;
        else if (moved)                                            s.reason = RMoved;
        else if (!s.centreEff && s.punchLen > 0.05f)               s.reason = RRecoil;
        else if (s.centreEff || dyaw > 15.f)                       s.reason = CentreReason(s, dyaw);
        else                                                       s.reason = RUnknown;
    }

    inline bool AccOff(float sv, float pred) {
        float d = fabsf(sv - pred), tol = 0.05f * fabsf(sv);
        return d > (tol > 5e-4f ? tol : 5e-4f);
    }
    // TClass of a resolved miss (truth on), first match (see the top).
    inline int Classify(const Shot& s) {
        if (!s.truth) return TNoFire;
        if (!s.noSpread && s.havePred && s.svSeed != s.seedPred) return TSeed;
        if (!s.noSpread && s.havePred && (AccOff(s.svInacc, s.predInacc) || AccOff(s.svSpread, s.predSpread))) return TAccuracy;
        if (s.shootErr) return TEye;
        if (s.lcMode == ServerLog::LcTarget || s.lcMode == ServerLog::LcClamped) return TLagTime;
        if (s.lcAng > 1.f) return TPoseAngle;
        if (s.lcPos > 0.25f) return TPosePos;
        if (s.lcHead > 0.5f) return TPoseAnim;
        if (s.havePred && !s.predHit) return TPredicted;
        return THitbox;
    }

    // Seed mismatch: which inputs would have given the server's seed (OPEN-7: attack tick,
    // angles with / without punch, digest word, byte order, CS:GO's & 0xFF (+1)). Logged for
    // the first few mismatches of a run.
    inline void SeedDiag(const Shot& s) {
        if (g_seedLogs >= 6) return;
        ++g_seedLogs;
        const Vector3 angs[2] = { s.in.ang, s.in.ang + s.in.punch };
        for (int a = 0; a < 2; ++a)
            for (int dt = -3; dt <= 3; ++dt)
                for (int w = 0; w < 5; ++w)
                    for (int be = 0; be < 2; ++be) {
                        int32_t v = Seed::Compute(angs[a].x, angs[a].y, s.in.tick + dt, { w, be != 0 });
                        if (v == s.svSeed || (v & 0xFF) == s.svSeed || (v & 0xFF) + 1 == s.svSeed) {
                            Log::Warn("[shotlog] seed mismatch (server %d, predicted %d): matches angles %s, tick %+d, digest word %d %s%s",
                                      s.svSeed, s.seedPred, a ? "sent+punch" : "sent", dt, w, be ? "big-endian" : "little-endian",
                                      v == s.svSeed ? "" : ((v & 0xFF) == s.svSeed ? " (& 0xFF)" : " ((& 0xFF) + 1)"));
                            return;
                        }
                    }
        Log::Warn("[shotlog] seed mismatch (server %d, predicted %d, tick %d, ang %.3f %.3f): no tried variant matches",
                  s.svSeed, s.seedPred, s.in.tick, s.in.ang.x, s.in.ang.y);
    }

    // A server record: to the oldest press of the last kFireWindow ticks without one that
    // the client saw fire; else the oldest unfired / nofire one (the client missed it).
    // A record whose shooter name is someone else's is skipped (unknown name: attached).
    inline void Attach(const ServerLog::Rec& r, int tick, const char* localName) {
        if (ServerLog::ShooterIs(r, localName) == 0) { ++g_truthOther; return; }
        Shot* best = nullptr;
        Shot* other = nullptr;
        for (int i = g_count - 1; i >= 0; --i) {
            Shot& s = g_shots[i];
            if (tick - s.in.tick > kFireWindow) break;
            if (s.truth || s.in.tick > r.tick) continue;
            if (s.state == Pending && s.fired) best = &s;             // keep going: the oldest wins
            else if (s.state == Pending || s.state == NoFire) other = &s;
        }
        if (!best) best = other;
        if (!best) { ++g_truthExtra; return; }
        Shot& s = *best;
        s.truth = true; s.truthTick = tick;
        if (s.state == NoFire) s.state = Pending;                     // the client missed seeing it fire
        if (!s.fired) { s.fired = true; s.fireTick = tick; }
        s.svSeed = r.seed; s.svInacc = r.inacc; s.svSpread = r.spread; s.svVel = r.vel; s.svMode = r.mode;
        s.lc = r.lc; s.lcHead = r.lcHead; s.lcPos = r.lcPos; s.lcAng = r.lcAng;
        s.shootErr = r.shootErr; s.shootDiff = r.shootDiff; s.lcMode = r.lcMode;
        if (s.havePred && !s.noSpread && s.svSeed != s.seedPred) SeedDiag(s);
    }

    // Once per tick, after Ragebot::OnCreateMove.
    inline void Tick(const TickContext& ctx) {
        int tick = ctx.tick;
        uintptr_t client_base = ctx.client, local = ctx.pawn;
        ServerLog::Pump(tick);   // server truth lines (nothing when off)
        if (!g_enabled || tick == g_lastTick || !local) return;
        bool firstTick = g_lastTick < 0;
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
                if ((o - g_pos[i]).Length() > kTpJump) g_jumpTick[i] = tick;
            } else if (!firstTick) g_jumpTick[i] = tick;   // (re)appeared: spawn / respawn / back from dormant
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
                s.recoilIdx = RecoilIndex(ctx.weapon);
                int slot = s.in.slot >= 1 && s.in.slot <= 64 ? s.in.slot : 0;
                s.tOrigin = s.in.pawn ? GetAbsOrigin(s.in.pawn) : Vector3{};
                s.tVel = slot ? vel[slot] : Vector3{};
                s.tYaw = s.in.pawn ? Read<Vector3>(s.in.pawn + EO::m_angEyeAngles).y : 0.f;
                s.visible = Visibility::PointVisible(local, s.in.eye, s.in.point, s.in.pawn);
                // a backtrack press (features/Records.hpp) aimed at an older record: the centre
                // line, hit chance and seed are judged against that record's capsules (the pose
                // the server rewinds the target to), not the pawn's live ones, or a spread miss
                // whose line misses the live pose reads as "recoil"
                const Records::Shot* bt = Records::ShotOf(seq);
                s.btAge = (bt && bt->age > 0 && bt->n > 0 && bt->slot == s.in.slot) ? bt->age : 0;
                if (s.btAge) Skeleton::g_capsOverride = { s.in.pawn, bt->n, bt->caps };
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
                s.tpPress = slot && g_jumpTick[slot] && s.in.tick - g_jumpTick[slot] >= 0 && s.in.tick - g_jumpTick[slot] <= kTpTicks;
                // the exact bullet of this press (seed of the sent angles + tick)
                s.noSpread = g_noSpread;
                s.predInacc = g_noSpread ? 0.f : s.inacc;
                s.predSpread = g_noSpread ? 0.f : s.spread;
                if (w && s.in.pawn && s.hc >= 0) {
                    s.predHit = Ragebot::SeedHits(w, s.in.pawn, s.in.eye, s.in.ang, s.in.punch, s.in.tick,
                                                  s.predSpread, s.predInacc, &s.seedPred);
                    s.havePred = true;
                }
                if (s.btAge) Skeleton::g_capsOverride = {};
            } else if (!g_fullLogged) {
                g_fullLogged = true;
                Log::Warn("[shotlog] %d shots logged: later presses are not kept until the next Reset", kMax);
            }
        }

        // server records of fired bullets (truth on)
        bool truthLive = ServerLog::IsLive();
        if (truthLive) {
            // the local player's name (as OnlineLog reads names): who fired a record
            char localName[32] = "";
            if (ctx.controller) {
                struct N { char c[32]; };
                N nm = Read<N>(ctx.controller + EO::m_iszPlayerName);
                nm.c[31] = 0;
                memcpy(localName, nm.c, sizeof(localName));
            }
            ServerLog::Rec rec;
            while (ServerLog::Pop(tick, rec)) Attach(rec, tick, localName);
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
        // The server stops counting at kHitsMax (measured: stuck at 255 after ~255 hits in one
        // session, while the bot still lost health): from there on every hit looked like a
        // miss (truth.txt: "teleport" 4-6/30, "seed_ak" / "seedhc_ssg" 0 hits, whatever ran
        // before them). A saturated counter is treated as unavailable: health drops decide.
        int hits = HitCounter(local);
        bool saturated = hits >= kHitsMax;
        if (saturated && !g_hitsSatLogged) {
            g_hitsSatLogged = true;
            Log::Warn("[shotlog] the server hit counter is at %d and counts no more: hits from health drops from now on", hits);
        }
        int k = (!saturated && g_lastHits >= 0 && hits > g_lastHits) ? hits - g_lastHits : 0;
        if (hits >= 0) g_lastHits = hits;
        int src = 0;
        if (hits < 0 || saturated) {
            // fallback: a drop on the target of a pending shot
            for (int i = g_count - 1; i >= 0 && !k; --i) {
                const Shot& s = g_shots[i];
                if (s.state == Pending && s.fired && s.in.slot >= 1 && s.in.slot <= 64 && drop[s.in.slot]) { k = 1; src = 1; }
            }
        }
        for (int pass = 0; pass < 2 && k > 0; ++pass)
        for (int i = g_count - 1; i >= 0 && k > 0; --i) {
            Shot& s = g_shots[i];
            if (pass == 0 && (s.state != Pending || !s.fired || s.in.tick >= tick)) continue;
            // pass 1: nothing pending took it: a miss resolved early on server truth
            if (pass == 1 && (s.state != Miss || !s.truth || tick - s.resolveTick > kLateTicks || s.in.tick >= tick)) continue;
            if (pass == 1) { s.lateHit = true; s.reason = RNone; s.tclass = TNone; s.wallMiss = false; }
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
            bool miss = false;
            if (!s.fired && !s.truth && tick - s.in.tick > kFireTicks) { s.state = NoFire; continue; }
            if (truthLive && s.truth) miss = tick - s.truthTick >= kTruthTicks;
            else if (truthLive && s.fired) miss = tick - s.fireTick > kTruthWait;
            else miss = s.fired && tick - s.in.tick > kResolveTicks;
            if (!miss) continue;
            ResolveMiss(s, client_base);
            s.resolveTick = tick;
            s.tclass = truthLive ? Classify(s) : TNone;
        }
    }
}
