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
namespace Records {

    constexpr int   kMax      = 16;      // records per slot (16 ticks = 250 ms at 64 tick)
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
        bool Ground() const { return (flags & 1) != 0; }
    };

    struct Track { uintptr_t pawn = 0; int next = 0, count = 0; Record rec[kMax]; };
    inline Track g_track[65];

    // the record chosen for this tick's decision (Ragebot::BacktrackPick)
    struct Sel {
        bool   active = false;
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
    inline int  g_ageMaxSeen = 0;
    inline bool g_dbgForce = false;    // tests (dbg.bt_force 1): shoot a record whenever one has a point
    inline bool g_dbgPeek  = false;    // tests (dbg.bt_peek 1): the live pose counts as hidden (only records are shot)
    inline volatile LONG g_noLive = 0; // record looks with no visible live point (nothing, or only a wallbang)      // oldest usable record seen at a decision (ticks)

    // ---- fields ----
    inline uintptr_t m_flSimulationTime = 0;
    inline bool      g_fieldsTried = false;
    inline uintptr_t g_cvUnlag = 0;
    inline bool      g_unlagTried = false;

    inline void ResolveLazy() {
        if (g_fieldsTried) return;
        g_fieldsTried = true;
        int32_t o = Schema::Offset("C_BaseEntity", "m_flSimulationTime");
        m_flSimulationTime = o > 0 ? (uintptr_t)o : 0;
        Log::Info("[records] m_flSimulationTime %s (0x%X)", m_flSimulationTime ? "found" : "missing", (unsigned)m_flSimulationTime);
    }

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
    // Every track and this tick's choice (Ragebot::Reset: the ragebot off, dead; map change).
    inline void ClearAll() { for (Track& tr : g_track) Clear(tr); g_sel = {}; g_liveTick = -1; Skeleton::g_capsOverride = {}; }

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

    // Once per tick (the ragebot's decision tick), before the scan: a record for every
    // alive, non-dormant enemy. teamCheck: as the ragebot's (rage_team_check).
    inline void Capture(const TickContext& ctx, bool teamCheck) {
        ResolveLazy();
        int tick = ctx.tick;
        Timing live{};
        g_liveTick = ReadTiming(ctx.cmd, -1, live) ? tick : -1;
        g_live = live;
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
            if (tr.count) {
                const Record& last = tr.rec[(tr.next - 1 + kMax) % kMax];
                if (last.tick == tick) continue;   // this tick has its record
                if ((org - last.origin).Length() > kTeleport) { Clear(tr); tr.pawn = pawn; InterlockedIncrement(&g_teleports); }
            }
            // built aside: the slot at tr.next is the oldest live record when the ring is full,
            // and a capture without capsules must not overwrite it (or count as a record)
            Record r;
            r.n = Skeleton::HitboxPointsAt(pawn, tick, r.caps, Skeleton::kMaxBoxes);
            if (r.n <= 0) continue;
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
        }
    }

    // Once per decision tick (Ragebot::OnCreateMove): forget last tick's choice, then records
    // on (rage_backtrack) or none kept.
    inline void Tick(const TickContext& ctx, bool on, bool teamCheck) {
        g_sel = {};
        Skeleton::g_capsOverride = {};
        if (!on) { for (Track& tr : g_track) if (tr.count) Clear(tr); g_liveTick = -1; return; }
        Capture(ctx, teamCheck);
    }

    // Ticks the record is behind the live one (render time), and whether the server will
    // still rewind to it: within rage_bt_ms of the live record, and the shooter's time
    // (player tick, the server's clock for this command) minus its render time within
    // sv_maxunlag less kMargin ticks. Needs this tick's live timing.
    inline bool Usable(const Record& r, float* ageOut = nullptr) {
        if (g_liveTick < 0 || !g_live.ok || !r.t.ok) return false;
        float age = g_live.Render() - r.t.Render();
        if (ageOut) *ageOut = age;
        if (!(age > 0.5f)) return false;                         // not older than the live one
        int ms = g_cfg.rage_bt_ms; if (ms > 200) ms = 200;
        if (age * kTickDt * 1000.f > (float)ms + 0.5f) return false;
        float back = g_live.Player() - r.t.Render();             // what the server rewinds, in ticks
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

    // Older records worth a look for slot (at most 2): the oldest usable one, and the
    // steadiest other one (on the ground, slowest; a jumping / running enemy's older pose
    // is a different shape from the drawn one). Records where the target still stands
    // (Still) are skipped. Returns how many were written to out.
    inline int Pick(int slot, const Record** out) {
        int n = 0;
        const Record* oldest = nullptr; const Record* steady = nullptr;
        float steadyScore = 1e9f;
        int cnt = Count(slot);
        const Record* live = At(slot, 0);
        if (!live) return 0;
        bool still = false;
        for (int i = 1; i < cnt; ++i) {
            const Record* r = At(slot, i);
            float age = 0.f;
            if (!r || !Usable(*r, &age)) continue;
            if (Still(*r, *live)) { still = true; continue; }
            int a = (int)(age + 0.5f);
            if (a > g_ageMaxSeen) g_ageMaxSeen = a;
            oldest = r;    // later i = older
        }
        for (int i = 1; i < cnt; ++i) {
            const Record* r = At(slot, i);
            if (!r || r == oldest || !Usable(*r) || Still(*r, *live)) continue;
            float sp = sqrtf(r->vel.x * r->vel.x + r->vel.y * r->vel.y) + (r->Ground() ? 0.f : 1000.f);
            if (sp < steadyScore) { steadyScore = sp; steady = r; }
        }
        if (still) InterlockedIncrement(&g_stillSkips);
        if (oldest) out[n++] = oldest;
        if (steady) out[n++] = steady;
        return n;
    }

    // Use r for this tick's decision: its capsules stand in for the pawn's (Skeleton override)
    // until EndDecide.
    inline void Select(int tick, int slot, const Record& r) {
        g_sel = {};
        g_sel.active = true; g_sel.tick = tick; g_sel.slot = slot;
        g_sel.age = g_live.Render() - r.t.Render();
        g_sel.rec = r;
        Skeleton::g_capsOverride = { r.pawn, g_sel.rec.n, g_sel.rec.caps };
        InterlockedIncrement(&g_picks);
    }
    inline void Override(const Record* r) {
        if (r) Skeleton::g_capsOverride = { r->pawn, r->n, r->caps };
        else   Skeleton::g_capsOverride = {};
    }
    // End of the decision: no more capsule override (the press keeps g_sel for ApplyShot).
    inline void EndDecide() { Skeleton::g_capsOverride = {}; }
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
            if (s.haveHead || s.haveAbs) InterlockedIncrement(&g_checkMoved);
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
        if (first) InterlockedIncrement(ok ? &g_applied : &g_applyFail);
        return ok;
    }

    // The ragebot pressed (g_shotSeq is now seq): what it shot at, for OnlineLog / the tests.
    inline void NoteShot(LONG seq, int tick, int slot) {
        Shot& s = g_shots[(unsigned)seq % kShots];
        s = Shot{};
        s.seq = seq; s.tick = tick; s.slot = slot;
        if (g_sel.active && g_sel.tick == tick && g_sel.slot == slot) {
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
