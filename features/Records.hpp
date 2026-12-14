#pragma once
#include <Windows.h>
#include <cmath>
#include <cstring>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "../interfaces/Schema.hpp"
#include "../engine/UserCmd.hpp"
#include "../engine/TickContext.hpp"
#include "../engine/GameState.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Skeleton.hpp"
#include "TickPose.hpp"        // tick-exact poses from the game's hitbox history (rage_tickpose)
#include "Movement.hpp"         // m_fFlags, m_vecAbsVelocity

// Ragebot records + backtrack (ROADMAP Phase 3 item 7; rage_backtrack / rage_bt_ms).
//
// How the server rewinds (server.dll build of 2026-12, player_lagcompensation.cpp, static
// strings; no decompile): StartLagCompensation reads the user command's attack history
// entry (CSGOUserCmdPB::attack1_start_history_index -> input_history[i],
// CSGOInputHistoryEntryPB). It logs
//   "cmd target time = [ #%d + %.3f ]"     the entry's render_tick_count + render_tick_fraction
//   "interp target time = [ #%d + %.3f ]"  from the entry's interpolation info (cl_interp.frac,
//                                          sv_interp0 / sv_interp1 {src_tick, dst_tick, frac})
//   "Lag comp using single interp" / "using full interp" (sv_csgo_shoot_use_full_interp 1)
//   "Lag comp - full interp info not valid, using target time."
//   "Lag comp - full interp info doesn't match target time, using target time instead."
//   "Lag comp - clamping to sv_max_unlag (%.3f), using target time."
//   "Lag comp cmd had no attack history information, using target time."
// So the time the other players are put back to is the attack entry's render tick +
// fraction, checked against its interpolation info, and clamped by sv_maxunlag (a replicated
// cvar, so the client reads the server's value; s2docs default 1 s, 0 - 1; Valve servers 0.2).
// player_tick_count / fraction and shoot_position are the shooter's own time and eye
// (AimPunch::At, the shoot position history): never touched here.
//
// Records: every ragebot tick (Capture, from Ragebot::OnCreateMove's decision), per enemy
// pawn, the capsules of that tick (Skeleton::HitboxPointsAt: the same capsules the scan aims
// at, so the cost is a copy of the cached ones), origin, head, velocity, flags, simulation
// time, and the timing of the newest input history entry of the command (the frame those
// bones were drawn on: render tick + fraction, cl_interp, sv_interp0 / 1). A record is used
// with exactly the timing it was drawn with, so the interpolation info always matches the
// target time (the fields were written by the game together).
// Thrown away: on death / dormancy / a new pawn in the slot, when the origin jumps more than
// kTeleport units between two records (the server's lag compensation does not rewind across a
// teleport, CS:GO's LAG_COMPENSATION_TELEPORTED_DISTANCE; assumed the same in CS2), and once
// older than the window (Usable).
//
// The shot (ApplyShot): when the ragebot chose a record (Ragebot::BacktrackPick), the press's
// attack history entry gets the record's render tick + fraction and interpolation info.
// target_head_pos_check / target_abs_pos_check (the client fills them only with
// cl_lagcompensation_test_*, the tests' "truth on"; the server compares them with its
// lag-compensated pose and logs "Head pos diff" when they differ) are moved by the record's
// offset from the live pose when the entry names our target, so the server-truth head check
// measures the record: lc_head ~0 = the server rewound to where the record said.
//
// Tick poses (rage_tickpose, T76; offsets and what is / isn't verified: features/TickPose.hpp).
// Instead of the rendered bones, a record is the game's own hitbox history entry of one SIM
// tick: one record per server tick of the target (keyed by m_flSimulationTime x 64, taken
// when the history's newest entry is that tick), capsules built from the entry's transforms
// with the model's hitbox set. The newest record also stands in for the live target
// (Skeleton::g_livePose), so every shot aims at a tick pose. While records are scanned the
// pawn's hitbox transform override points at the record's transforms (TickPose::Set), so the
// game's hitbox routines (and the engine traces / autowall, if they go through them: not
// verified) see the record; RestoreAll at the end of every decision.
// Shot timing (rage_tp_timing): 0 = the history timing of the frame the record was captured
// on (as before; the server's interp checks match, the target time is that frame's
// interpolated one), 1 = render tick = sim tick + 1, fraction 0, interp entries untouched (the
// reverie / euphoria convention). The server strings above show the target time is the attack
// entry's render tick + fraction, checked against its interp info, but the mapping from the
// target time to the pose of a sim tick (the "+1") was not followed in server.dll's code, so
// 1 is not the default: the A/B cases in rage_backtrack.txt / rage_aa_target.txt decide.
// Record priority (Pick): a record where the target fired (its weapon's m_fLastShotTime in
// (previous record's sim time, this one's]) and records with eye pitch < kPitchUp are looked
// at first and win a tie with the live pose (pitch-down anti-aim pitches up to shoot).
// Window: sv_maxunlag (up to 1 s = kMax records), rage_bt_ms as the user's limit.
namespace Records {

    constexpr int   kMax      = 65;      // records per slot (sv_maxunlag 1 s at 64 tick, + the live one)
    constexpr int   kPick     = 3;       // records Pick hands the ragebot per target
    constexpr float kPitchUp  = 10.f;    // eye pitch below this: the head is up (priority record)
    constexpr float kTeleport = 64.f;    // units between two records: a teleport
    constexpr float kStill    = 1.f;     // a record this close to the live origin: no gain (Pick)
    constexpr float kTickDt   = 1.f / 64.f;
    constexpr float kMargin   = 1.5f;    // ticks kept off the server's unlag limit (latency jitter)
    constexpr int   kShots    = 64;      // shot ring (OnlineLog / tests)

    struct Timing {
        bool  ok = false;
        int   renderTick = 0; float renderFrac = 0.f;
        int   playerTick = 0; float playerFrac = 0.f;
        bool  hasCl = false;  float clFrac = 0.f;
        bool  has0 = false;   int s0src = 0, s0dst = 0; float s0frac = 0.f;
        bool  has1 = false;   int s1src = 0, s1dst = 0; float s1frac = 0.f;
        float Render() const { return (float)renderTick + renderFrac; }
        float Player() const { return (float)playerTick + playerFrac; }
    };

    struct Record {
        int       tick = -1;          // command client_tick it was captured on
        uintptr_t pawn = 0;
        Vector3   origin{}, head{}, vel{};
        uint32_t  flags = 0;
        float     simTime = 0.f;
        Timing    t;
        int       n = 0;
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        // tick poses (tp): the history entry's sim tick and transforms (for the engine override)
        bool      tp = false;
        int       simTick = -1;
        bool      shooting = false;   // the target fired on this tick
        float     pitch = 0.f;        // its eye pitch then
        int       nx = 0;
        Skeleton::Transform xf[Skeleton::kMaxBoxes];
        bool Ground() const { return (flags & 1) != 0; }
        int  Priority() const { return shooting ? 2 : (pitch < kPitchUp ? 1 : 0); }
    };

    struct Track { uintptr_t pawn = 0; int next = 0, count = 0; Record rec[kMax]; };
    inline Track g_track[65];

    // the record chosen for this tick's decision (Ragebot::BacktrackPick)
    struct Sel {
        bool   active = false;
        bool   live = false;          // the live target's own tick record (rage_tickpose): timing only
        int    tick = -1;             // decision tick it belongs to
        int    slot = 0;
        float  age = 0.f;             // ticks behind the live record (render time)
        Record rec;
        bool   checkDone = false;     // the target check fields were worked out on this tick
        bool   haveHead = false, haveAbs = false;
        Vector3 headCheck{}, absCheck{};
    };
    inline Sel g_sel{};

    inline Timing g_live{};           // the newest history entry of this tick's command
    inline int    g_liveTick = -1;

    // ---- shots (Ragebot press -> OnlineLog / tests) ----
    struct Shot { LONG seq = 0; int tick = -1; int slot = 0; int age = 0; float ageF = 0.f; int recTick = -1;
                  int n = 0; Skeleton::Capsule caps[Skeleton::kMaxBoxes]; };
    inline Shot g_shots[kShots];

    // ---- counters (debug line, tests) ----
    inline volatile LONG g_captures = 0, g_teleports = 0, g_picks = 0, g_applied = 0, g_applyFail = 0,
                         g_checkMoved = 0, g_evals = 0, g_btTraces = 0, g_stillSkips = 0;
    // tick poses: records taken, newest history entry not the pawn's sim tick (not refreshed
    // yet / not updated), sim ticks skipped between two records, entries unreadable or of
    // another hitbox count, records shot with the tick + 1 timing, priority records picked,
    // record autowall calls / hits (with the engine override on)
    inline volatile LONG g_tpCaptures = 0, g_tpStale = 0, g_tpGaps = 0, g_tpFail = 0, g_tpTimed = 0,
                         g_prioPicks = 0, g_btAw = 0, g_btAwHits = 0, g_tpLiveShots = 0;
    inline bool g_trackTp = false;     // the tracks hold tick records (a switch clears them)
    // tests (dbg.tp_render_diff): render time - the interp target time of the newest history
    // entry (src + frac x (dst - src) of sv_interp0), summed per capture: the client's render vs
    // interp convention, the "+1" question
    inline double g_rdSum = 0.0; inline long g_rdN = 0;
    inline int  g_ageMaxSeen = 0;
    inline bool g_dbgForce = false;    // tests (dbg.bt_force 1): shoot a record whenever one has a point
    inline bool g_dbgPeek  = false;    // tests (dbg.bt_peek 1): the live pose counts as hidden (only records are shot)
    inline volatile LONG g_noLive = 0; // record looks with no visible live point (nothing, or only a wallbang)      // oldest usable record seen at a decision (ticks)

    // ---- fields ----
    inline uintptr_t m_flSimulationTime = 0;
    inline bool      g_fieldsTried = false;
    inline uintptr_t g_cvUnlag = 0;
    inline bool      g_unlagTried = false;

    inline uintptr_t m_fLastShotTime = 0;   // C_CSWeaponBase (priority records)
    inline void ResolveLazy() {
        if (g_fieldsTried) return;
        g_fieldsTried = true;
        int32_t o = Schema::Offset("C_BaseEntity", "m_flSimulationTime");
        m_flSimulationTime = o > 0 ? (uintptr_t)o : 0;
        int32_t l = Schema::Offset("C_CSWeaponBase", "m_fLastShotTime");
        m_fLastShotTime = l > 0 ? (uintptr_t)l : 0;
        Log::Info("[records] m_flSimulationTime %s (0x%X), m_fLastShotTime %s (0x%X: shooting records)",
                  m_flSimulationTime ? "found" : "missing", (unsigned)m_flSimulationTime,
                  m_fLastShotTime ? "found" : "missing", (unsigned)m_fLastShotTime);
    }
    // Tick poses in use now: verified offsets, the switch on, the sim time readable.
    inline bool TpOn() { return g_cfg.rage_tickpose && TickPose::g_ok && m_flSimulationTime != 0; }

    // sv_maxunlag in seconds (the server's, replicated); 0.2 when it can't be read.
    inline float MaxUnlag() {
        if (!g_unlagTried) { g_unlagTried = true; g_cvUnlag = GameState::detail::FindFloatCvar("sv_maxunlag"); }
        float v = GameState::detail::ReadFloatCvar(g_cvUnlag);
        if (!std::isfinite(v) || v <= 0.f || v > 1.f) v = 0.2f;
        return v;
    }

    // Timing of input history entry idx (-1 = the newest). Inside SEH.
    inline bool ReadTimingRaw(uintptr_t c, int idx, Timing& t) {
        CSGOUserCmdPB* pb = UserCmd::Raw::Pb(c);
        int n = pb->input_history.current_size;
        auto* rep = pb->input_history.rep;
        if (!rep || n <= 0 || n > UserCmd::kMaxSteps) return false;
        if (idx < 0) idx = n - 1;
        if (idx >= n) return false;
        CSGOInputHistoryEntryPB* e = rep->elements[idx];
        if (!e || e->render_tick_count <= 0) return false;
        t = Timing{};
        t.renderTick = e->render_tick_count; t.renderFrac = e->render_tick_fraction;
        t.playerTick = e->player_tick_count; t.playerFrac = e->player_tick_fraction;
        if (e->cl_interp)  { t.hasCl = true; t.clFrac = e->cl_interp->frac; }
        if (e->sv_interp0) { t.has0 = true; t.s0src = e->sv_interp0->src_tick; t.s0dst = e->sv_interp0->dst_tick; t.s0frac = e->sv_interp0->frac; }
        if (e->sv_interp1) { t.has1 = true; t.s1src = e->sv_interp1->src_tick; t.s1dst = e->sv_interp1->dst_tick; t.s1frac = e->sv_interp1->frac; }
        t.ok = std::isfinite(t.renderFrac) && t.renderFrac >= 0.f && t.renderFrac < 1.f;
        return t.ok;
    }
    inline bool ReadTiming(const UserCmd::Cmd& cmd, int idx, Timing& t) {
        if (!cmd.cmd) return false;
        __try { return ReadTimingRaw(cmd.C(), idx, t); }
        __except (EXCEPTION_EXECUTE_HANDLER) { t.ok = false; return false; }
    }

    inline void Clear(Track& tr) { tr.pawn = 0; tr.next = 0; tr.count = 0; }
    inline void LivePosesOff() { Skeleton::g_livePoseOn = false; for (auto& lp : Skeleton::g_livePose) lp = {}; }
    // Every track and this tick's choice (Ragebot::Reset: the ragebot off, dead; map change).
    inline void ClearAll() {
        for (Track& tr : g_track) Clear(tr);
        g_sel = {}; g_liveTick = -1; Skeleton::g_capsOverride = {};
        LivePosesOff(); TickPose::RestoreAll();
    }

    // A new map / reconnect (GameState::MapEpoch): ticks start again, so the tracks and the
    // shot ring (ShotAtTick looks up by tick number) are dropped. Every CreateMove call of the
    // ragebot (cheap: one compare).
    inline int g_epoch = -1;
    inline volatile LONG g_epochClears = 0;
    inline void CheckEpoch() {
        int e = GameState::MapEpoch();
        if (e == g_epoch) return;
        bool first = g_epoch < 0;
        g_epoch = e;
        ClearAll();
        for (Shot& s : g_shots) s = Shot{};
        if (!first) InterlockedIncrement(&g_epochClears);
    }

    // i = 0 the newest record, 1 the one before, ...; nullptr past the count
    inline const Record* At(int slot, int i) {
        if (slot < 1 || slot > 64) return nullptr;
        const Track& tr = g_track[slot];
        if (i < 0 || i >= tr.count) return nullptr;
        return &tr.rec[(tr.next - 1 - i + kMax * 2) % kMax];
    }
    inline int Count(int slot) { return slot >= 1 && slot <= 64 ? g_track[slot].count : 0; }

    // A record of the rendered bones (rage_tickpose off): one per decision tick.
    inline bool CaptureRender(Track& tr, uintptr_t pawn, int tick, const Vector3& org, const Timing& live) {
        if (tr.count) {
            const Record& last = tr.rec[(tr.next - 1 + kMax) % kMax];
            if (last.tick == tick) return false;   // this tick has its record
            if ((org - last.origin).Length() > kTeleport) { Clear(tr); tr.pawn = pawn; InterlockedIncrement(&g_teleports); }
        }
        // built aside: the slot at tr.next is the oldest live record when the ring is full,
        // and a capture without capsules must not overwrite it (or count as a record)
        Record r;
        r.n = Skeleton::HitboxPointsAt(pawn, tick, r.caps, Skeleton::kMaxBoxes);
        if (r.n <= 0) return false;
        r.tick = tick; r.pawn = pawn; r.origin = org;
        if (!Skeleton::BonePos(pawn, Skeleton::Head, r.head)) r.head = org + Vector3(0.f, 0.f, 64.f);
        r.vel = Read<Vector3>(pawn + Movement::m_vecAbsVelocity);
        r.flags = Read<uint32_t>(pawn + Movement::m_fFlags);
        r.simTime = m_flSimulationTime ? Read<float>(pawn + m_flSimulationTime) : 0.f;
        r.t = live;    // ok = false without a history entry: never used for a shot
        tr.rec[tr.next] = r;
        tr.next = (tr.next + 1) % kMax;
        if (tr.count < kMax) ++tr.count;
        InterlockedIncrement(&g_captures);
        return true;
    }

    // The target fired on the tick ending at simTime (after prevSim): its active weapon's last
    // shot time in (prevSim, simTime].
    inline bool Fired(uintptr_t pawn, float prevSim, float simTime) {
        if (!m_fLastShotTime) return false;
        uintptr_t w = GetActiveWeapon(Offsets::ClientBase(), pawn);
        if (!w) return false;
        float t = Read<float>(w + m_fLastShotTime);
        return std::isfinite(t) && t > prevSim + 1e-4f && t <= simTime + 1e-4f;
    }

    // A record of the game's hitbox history (rage_tickpose): one per sim tick of the target,
    // taken when the history's newest entry is the pawn's current sim tick. False: none taken
    // now (the newest record, if any, still stands).
    inline bool CaptureTick(Track& tr, uintptr_t pawn, int tick, const Vector3& org, const Timing& live) {
        float simTime = Read<float>(pawn + m_flSimulationTime);
        int simTick = TickPose::SimTick(simTime);
        Record r;
        TickPose::Entry e;
        if (!TickPose::CheckVtable(pawn)) return false;
        if (!TickPose::ReadEntry(pawn, 0, e)) { InterlockedIncrement(&g_tpFail); return false; }
        if (e.tick != simTick) { InterlockedIncrement(&g_tpStale); return false; }
        const Record* last = tr.count ? &tr.rec[(tr.next - 1 + kMax) % kMax] : nullptr;
        if (last && last->simTick == simTick) return false;   // this sim tick has its record
        int16_t bones[Skeleton::kMaxBoxes];
        r.n = TickPose::Capsules(pawn, e.xf, e.n, r.caps, Skeleton::kMaxBoxes, bones);
        if (r.n <= 0) { InterlockedIncrement(&g_tpFail); return false; }
        TickPose::LayoutCheck(pawn, e.xf, e.n, bones);
        if (!TickPose::g_ok) return false;
        if (last && (last->simTick > simTick || last->nx != e.n || (org - last->origin).Length() > kTeleport)) {
            if (last->simTick <= simTick && last->nx == e.n) InterlockedIncrement(&g_teleports);
            Clear(tr); tr.pawn = pawn; last = nullptr;
        }
        if (last && simTick - last->simTick > 1) InterlockedAdd(&g_tpGaps, simTick - last->simTick - 1);
        r.tp = true; r.simTick = simTick; r.nx = e.n;
        memcpy(r.xf, e.xf, sizeof(Skeleton::Transform) * (size_t)e.n);
        r.tick = tick; r.pawn = pawn; r.origin = org;
        r.head = org + Vector3(0.f, 0.f, 64.f);
        for (int i = 0; i < r.n; ++i)
            if (r.caps[i].group == 1) { r.head = Vector3(e.xf[i].px, e.xf[i].py, e.xf[i].pz); break; }   // the head hitbox's bone
        r.vel = Read<Vector3>(pawn + Movement::m_vecAbsVelocity);
        r.flags = Read<uint32_t>(pawn + Movement::m_fFlags);
        r.simTime = simTime;
        r.pitch = Read<Vector3>(pawn + EO::m_angEyeAngles).x;
        r.shooting = Fired(pawn, last ? last->simTime : simTime - kTickDt, simTime);
        r.t = live;
        tr.rec[tr.next] = r;
        tr.next = (tr.next + 1) % kMax;
        if (tr.count < kMax) ++tr.count;
        InterlockedIncrement(&g_captures);
        InterlockedIncrement(&g_tpCaptures);
        return true;
    }

    // Once per tick (the ragebot's decision tick), before the scan: a record for every
    // alive, non-dormant enemy. teamCheck: as the ragebot's (rage_team_check). Tick poses:
    // the newest tick record of each target becomes its live pose (Skeleton::g_livePose) and
    // the engine override of its skeleton (TickPose::Set) for this decision.
    inline void Capture(const TickContext& ctx, bool teamCheck) {
        ResolveLazy();
        int tick = ctx.tick;
        Timing live{};
        g_liveTick = ReadTiming(ctx.cmd, -1, live) ? tick : -1;
        g_live = live;
        if (live.ok && live.has0) {   // the client's render vs interp time (tests: tp_render_diff)
            float it = (float)live.s0src + live.s0frac * (float)(live.s0dst - live.s0src);
            g_rdSum += (double)(live.Render() - it); ++g_rdN;
        }
        bool tp = TpOn();
        if (tp != g_trackTp) { for (Track& tr : g_track) Clear(tr); g_trackTp = tp; }
        LivePosesOff();
        Skeleton::g_livePoseOn = tp;
        int localTeam = ctx.pawn ? Read<uint8_t>(ctx.pawn + EO::m_iTeamNum) : 0;
        for (int i = 1; i <= 64; ++i) {
            Track& tr = g_track[i];
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn || pawn == ctx.pawn || !IsAlive(pawn) || IsDormant(pawn) ||
                (teamCheck && !GameState::IsEnemyTeam(Read<uint8_t>(pawn + EO::m_iTeamNum), localTeam))) {
                if (tr.count) Clear(tr);
                continue;
            }
            if (tr.pawn != pawn) { Clear(tr); tr.pawn = pawn; }
            Vector3 org = GetAbsOrigin(pawn);
            if (org.IsZero()) continue;
            if (!tp) { CaptureRender(tr, pawn, tick, org, live); continue; }
            CaptureTick(tr, pawn, tick, org, live);
            if (!tr.count) continue;
            const Record& nw = tr.rec[(tr.next - 1 + kMax) % kMax];
            if (!nw.tp || nw.pawn != pawn) continue;
            Skeleton::g_livePose[i] = { pawn, nw.n, nw.caps };
            TickPose::Set(pawn, nw.xf, nw.nx);
        }
    }

    // Once per decision tick (Ragebot::OnCreateMove): forget last tick's choice, then records
    // on (rage_backtrack or rage_tickpose) or none kept.
    inline void Tick(const TickContext& ctx, bool on, bool teamCheck) {
        g_sel = {};
        Skeleton::g_capsOverride = {};
        TickPose::RestoreAll();
        if (!on) { for (Track& tr : g_track) if (tr.count) Clear(tr); g_liveTick = -1; LivePosesOff(); return; }
        Capture(ctx, teamCheck);
    }

    // Render time the shot of a record carries: tick + 1 with fraction 0 (rage_tp_timing 1, a
    // tick record), else the captured frame's.
    inline bool TickTiming(const Record& r) { return r.tp && g_cfg.rage_tp_timing == 1; }
    inline float RenderOf(const Record& r) { return TickTiming(r) ? (float)(r.simTick + 1) : r.t.Render(); }

    // Ticks the record is behind the live one (render time), and whether the server will
    // still rewind to it: within rage_bt_ms of the live record, and the shooter's time
    // (player tick, the server's clock for this command) minus its render time within
    // sv_maxunlag less kMargin ticks. Needs this tick's live timing.
    inline bool Usable(const Record& r, float* ageOut = nullptr) {
        if (g_liveTick < 0 || !g_live.ok || !(r.t.ok || TickTiming(r))) return false;
        float age = g_live.Render() - RenderOf(r);
        if (ageOut) *ageOut = age;
        if (!(age > 0.5f)) return false;                         // not older than the live one
        int ms = g_cfg.rage_bt_ms; if (ms > 1000) ms = 1000;
        if (age * kTickDt * 1000.f > (float)ms + 0.5f) return false;
        float back = g_live.Player() - RenderOf(r);              // what the server rewinds, in ticks
        if (back * kTickDt > MaxUnlag() - kMargin * kTickDt) return false;
        return true;
    }

    // A record of the target where it stands now (origin within kStill of the live record):
    // no gain. Its pose differs from the live one only by animation, and measured (T69,
    // rage / rage_quick, a standing bot shot from behind) that is the hit reaction: for ~10
    // ticks after each hit the head dips up to ~7 units forward / down, the line to its
    // centre meets the neck / upper back first and the head rule (GroupOk) drops the live
    // head, while the record from before the hit still has it upright, so every other shot
    // went to a 9-10 tick old record. The live pose is shot as soon as the flinch is over
    // (standing, backtrack off: 30 / 30 hits), and whether the server's rewind reproduces the
    // client's flinch is not measured: records of a stationary target are not used.
    inline bool Still(const Record& r, const Record& live) { return (r.origin - live.origin).Length() < kStill; }

    // Older records worth a look for slot (at most kPick): a priority record first (the
    // newest usable one where the target fired, else the newest with its eye pitch up, while
    // the live pose's is not: Record::Priority), then the oldest usable one, and the steadiest
    // other one (on the ground, slowest; a jumping / running enemy's older pose is a different
    // shape from the drawn one). Records where the target still stands (Still) are skipped,
    // except a priority one. Returns how many were written to out.
    inline int Pick(int slot, const Record** out) {
        int n = 0;
        const Record* oldest = nullptr; const Record* steady = nullptr; const Record* prio = nullptr;
        float steadyScore = 1e9f;
        int cnt = Count(slot);
        const Record* live = At(slot, 0);
        if (!live) return 0;
        int livePrio = live->tp ? live->Priority() : 0;
        bool still = false;
        for (int i = 1; i < cnt; ++i) {
            const Record* r = At(slot, i);
            float age = 0.f;
            if (!r || !Usable(*r, &age)) continue;
            if (r->tp && r->Priority() > livePrio && (!prio || r->Priority() > prio->Priority())) prio = r;   // newest of the best class
            if (Still(*r, *live)) { still = true; continue; }
            int a = (int)(age + 0.5f);
            if (a > g_ageMaxSeen) g_ageMaxSeen = a;
            oldest = r;    // later i = older
        }
        if (oldest == prio) oldest = nullptr;
        for (int i = 1; i < cnt; ++i) {
            const Record* r = At(slot, i);
            if (!r || r == oldest || r == prio || !Usable(*r) || Still(*r, *live)) continue;
            float sp = sqrtf(r->vel.x * r->vel.x + r->vel.y * r->vel.y) + (r->Ground() ? 0.f : 1000.f);
            if (sp < steadyScore) { steadyScore = sp; steady = r; }
        }
        if (still) InterlockedIncrement(&g_stillSkips);
        if (prio) out[n++] = prio;
        if (oldest) out[n++] = oldest;
        if (steady && n < kPick) out[n++] = steady;
        return n;
    }
    // slot's live record has an older priority record worth a look (Ragebot::BacktrackPick:
    // then records are looked at even with the live head visible)
    inline bool HasPriority(int slot) {
        const Record* live = At(slot, 0);
        if (!live || !live->tp) return false;
        int lp = live->Priority();
        for (int i = 1; i < Count(slot); ++i) {
            const Record* r = At(slot, i);
            if (r && r->Priority() > lp && Usable(*r)) return true;
        }
        return false;
    }

    // Use r for this tick's decision: its capsules stand in for the pawn's (Skeleton override)
    // until EndDecide.
    inline void Select(int tick, int slot, const Record& r) {
        g_sel = {};
        g_sel.active = true; g_sel.tick = tick; g_sel.slot = slot;
        g_sel.age = g_live.Render() - RenderOf(r);
        g_sel.rec = r;
        Skeleton::g_capsOverride = { r.pawn, g_sel.rec.n, g_sel.rec.caps };
        if (r.tp) TickPose::Set(r.pawn, g_sel.rec.xf, g_sel.rec.nx);
        if (r.tp && r.Priority()) InterlockedIncrement(&g_prioPicks);
        InterlockedIncrement(&g_picks);
    }
    // The live target's own newest tick record (rage_tickpose, no older record chosen): its
    // shot gets the record's timing too (ApplyShot; with rage_tp_timing 1 the tick + 1).
    inline void SelectLive(int tick, int slot) {
        if (g_sel.active || !TpOn()) return;
        const Record* r = At(slot, 0);
        if (!r || !r->tp || EntityCache::g_slotPawn[slot].load(std::memory_order_relaxed) != r->pawn) return;
        g_sel = {};
        g_sel.active = true; g_sel.live = true; g_sel.tick = tick; g_sel.slot = slot;
        g_sel.age = 0.f;
        g_sel.rec = *r;
        Skeleton::g_capsOverride = { r->pawn, g_sel.rec.n, g_sel.rec.caps };
        TickPose::Set(r->pawn, g_sel.rec.xf, g_sel.rec.nx);
    }
    // A record stands in for its pawn while the ragebot looks at it (nullptr: back to the
    // live pose; with tick poses that is the newest record, also for the engine override).
    // True when the engine's hitbox override shows the record (record autowall possible).
    inline bool Override(const Record* r) {
        if (r) {
            Skeleton::g_capsOverride = { r->pawn, r->n, r->caps };
            return r->tp && TickPose::Set(r->pawn, r->xf, r->nx);
        }
        uintptr_t pawn = Skeleton::g_capsOverride.pawn;
        Skeleton::g_capsOverride = {};
        if (!pawn) return false;
        for (int i = 1; i <= 64; ++i) {
            const Record* nw = g_track[i].pawn == pawn ? At(i, 0) : nullptr;
            if (nw && nw->tp && Skeleton::g_livePoseOn) return TickPose::Set(pawn, nw->xf, nw->nx);
        }
        TickPose::Clear(pawn);
        return false;
    }
    // End of the decision: no more capsule / engine override (the press keeps g_sel for ApplyShot).
    inline void EndDecide() { Skeleton::g_capsOverride = {}; TickPose::RestoreAll(); }
    inline void Unselect() { g_sel = {}; Skeleton::g_capsOverride = {}; }

    inline int EntIndexOf(uintptr_t ent) {
        uintptr_t id = ent ? Read<uintptr_t>(ent + 0x10) : 0;   // CEntityIdentity (engine/Visibility.hpp EntIndex)
        return id ? (int)(Read<uint32_t>(id + 0x10) & 0x7FFF) : -1;
    }

    inline bool ApplyRaw(uintptr_t c, Sel& s, int targetIdx, const Vector3& liveHead, const Vector3& liveOrg) {
        CSGOUserCmdPB* pb = UserCmd::Raw::Pb(c);
        int n = pb->input_history.current_size;
        auto* rep = pb->input_history.rep;
        int i = pb->attack1_start_history_index;
        if (!rep || n <= 0 || n > UserCmd::kMaxSteps || i < 0 || i >= n) return false;
        CSGOInputHistoryEntryPB* e = rep->elements[i];
        if (!e) return false;
        const Timing& t = s.rec.t;
        if (TickTiming(s.rec)) {
            // tick + 1, fraction 0; the interp entries are left as the game wrote them (the
            // server then uses the target time: "full interp info doesn't match")
            e->render_tick_count = s.rec.simTick + 1;
            e->render_tick_fraction = 0.f;
            e->has_bits |= CSGOINPUTHISTORYENTRYPB_BITS_RENDER_TICK_COUNT | CSGOINPUTHISTORYENTRYPB_BITS_RENDER_TICK_FRACTION;
        } else if (s.live) {
            // the live target with the frame timing: the game's own entry stays as it is
        } else {
            e->render_tick_count = t.renderTick;
            e->render_tick_fraction = t.renderFrac;
            e->has_bits |= CSGOINPUTHISTORYENTRYPB_BITS_RENDER_TICK_COUNT | CSGOINPUTHISTORYENTRYPB_BITS_RENDER_TICK_FRACTION;
            if (e->cl_interp && t.hasCl) {
                e->cl_interp->frac = t.clFrac;
                e->cl_interp->has_bits |= CSGOINTERPOLATIONINFOPB_CL_BITS_FRAC;
            }
            if (e->sv_interp0 && t.has0) {
                e->sv_interp0->src_tick = t.s0src; e->sv_interp0->dst_tick = t.s0dst; e->sv_interp0->frac = t.s0frac;
                e->sv_interp0->has_bits |= CSGOINTERPOLATIONINFOPB_BITS_FRAC | CSGOINTERPOLATIONINFOPB_BITS_SRC_TICK | CSGOINTERPOLATIONINFOPB_BITS_DST_TICK;
            }
            if (e->sv_interp1 && t.has1) {
                e->sv_interp1->src_tick = t.s1src; e->sv_interp1->dst_tick = t.s1dst; e->sv_interp1->frac = t.s1frac;
                e->sv_interp1->has_bits |= CSGOINTERPOLATIONINFOPB_BITS_FRAC | CSGOINTERPOLATIONINFOPB_BITS_SRC_TICK | CSGOINTERPOLATIONINFOPB_BITS_DST_TICK;
            }
        }
        // the lag-comp check fields (only when the client filled them for our target):
        // worked out once per tick from what the game wrote (live check + record - live pose)
        if (!s.checkDone) {
            s.checkDone = true;
            bool forUs = (e->has_bits & CSGOINPUTHISTORYENTRYPB_BITS_TARGET_ENT_INDEX) && e->target_ent_index == targetIdx;
            if (forUs && e->target_head_pos_check && (e->has_bits & CSGOINPUTHISTORYENTRYPB_BITS_TARGET_HEAD_POS_CHECK)) {
                Vector3 cur(e->target_head_pos_check->x, e->target_head_pos_check->y, e->target_head_pos_check->z);
                s.headCheck = cur + (s.rec.head - liveHead); s.haveHead = true;
            }
            if (forUs && e->target_abs_pos_check && (e->has_bits & CSGOINPUTHISTORYENTRYPB_BITS_TARGET_ABS_POS_CHECK)) {
                Vector3 cur(e->target_abs_pos_check->x, e->target_abs_pos_check->y, e->target_abs_pos_check->z);
                s.absCheck = cur + (s.rec.origin - liveOrg); s.haveAbs = true;
            }
            if ((s.haveHead || s.haveAbs) && !s.live) InterlockedIncrement(&g_checkMoved);
        }
        if (s.haveHead && e->target_head_pos_check) {
            e->target_head_pos_check->x = s.headCheck.x; e->target_head_pos_check->y = s.headCheck.y; e->target_head_pos_check->z = s.headCheck.z;
        }
        if (s.haveAbs && e->target_abs_pos_check) {
            e->target_abs_pos_check->x = s.absCheck.x; e->target_abs_pos_check->y = s.absCheck.y; e->target_abs_pos_check->z = s.absCheck.z;
        }
        return true;
    }

    // Every CreateMove call of the press's command, after the press (the attack entry is set):
    // the attack history entry goes back to the chosen record. False = nothing chosen / written.
    inline bool ApplyShot(UserCmd::Cmd& cmd, int tick) {
        if (!g_sel.active || g_sel.tick != tick || !cmd.cmd) return false;
        uintptr_t pawn = g_sel.rec.pawn;
        Vector3 liveHead{}, liveOrg = GetAbsOrigin(pawn);
        if (!Skeleton::BonePos(pawn, Skeleton::Head, liveHead)) liveHead = liveOrg + Vector3(0.f, 0.f, 64.f);
        int idx = EntIndexOf(pawn);
        bool first = !g_sel.checkDone;
        bool ok = false;
        cmd.Touch();
        __try { ok = ApplyRaw(cmd.C(), g_sel, idx, liveHead, liveOrg); }
        __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
        if (first) {
            if (!g_sel.live) InterlockedIncrement(ok ? &g_applied : &g_applyFail);
            else if (ok) InterlockedIncrement(&g_tpLiveShots);
            if (ok && TickTiming(g_sel.rec)) InterlockedIncrement(&g_tpTimed);
        }
        return ok;
    }

    // The ragebot pressed (g_shotSeq is now seq): what it shot at, for OnlineLog / the tests.
    inline void NoteShot(LONG seq, int tick, int slot) {
        Shot& s = g_shots[(unsigned)seq % kShots];
        s = Shot{};
        s.seq = seq; s.tick = tick; s.slot = slot;
        if (g_sel.active && !g_sel.live && g_sel.tick == tick && g_sel.slot == slot) {
            s.ageF = g_sel.age; s.age = (int)(g_sel.age + 0.5f); s.recTick = g_sel.rec.tick;
            s.n = g_sel.rec.n;
            memcpy(s.caps, g_sel.rec.caps, sizeof(Skeleton::Capsule) * (size_t)s.n);
        }
    }
    // The shot of press seq (nullptr if it fell out of the ring).
    inline const Shot* ShotOf(LONG seq) {
        const Shot& s = g_shots[(unsigned)seq % kShots];
        return s.seq == seq && s.tick >= 0 ? &s : nullptr;
    }
    // The shot pressed on tick (nullptr: none in the ring).
    inline const Shot* ShotAtTick(int tick) {
        for (const Shot& s : g_shots) if (s.tick == tick && s.seq) return &s;
        return nullptr;
    }
}
