#pragma once
// Included by tests/Tests.hpp after namespace Tests (SDK_TESTS only). Failure diagnostics
// (T39): every press that did not fire, every miss and every lost strafe tick gets a reason
// with numbers, so a FAIL line says why (tests/README.md "Why a check failed").
//
// Read-only: nothing here changes a feature's decision or the command, except the test's own
// probe press (Probe*, the "diag" scenario), which presses attack the way the player would.
// Every read is SEH-guarded (Read<>, the __try helpers below); a field the schema does not
// have reads as "unknown" (-1) and its reason is never chosen.
//
// Sources (game thread, Tests::OnCreateMove: after the ragebot, before anti-aim / strafe):
//   - presses: ShotLog's (one Rec per ShotLog::g_shots index) and the probe's;
//   - the command of tick T as it was SENT (after anti-aim / the strafer): read at the first
//     call of tick T + 1 through the pointer kept from tick T (the game's command ring keeps
//     it; Tests::FixChecks relies on the same);
//   - the command right after the ragebot (this call), for "cancelled";
//   - weapon / pawn / round state at the press and on the ticks after it (kTrack).
namespace Diag {

    // ---- reasons ----
    // A press that did not fire (first match, in this order; README "No-fire reasons").
    // wait_no_attack (m_bWaitForNoAttack: the pawn waits for attack to be let go, e.g. after a
    // respawn) is its own label, not freeze (T44 R1-5); unread: the press tick's sent command
    // could not be read, so nothing about the gate is known (T44 R1-3, was attack_gate).
    enum NoFire : int { NfNone = 0, NfFreeze, NfWaitNoAttack, NfRevolver, NfDeploy, NfReload, NfAnim, NfBurst, NfCooldown,
                        NfDetect, NfCredit, NfUnread, NfGate, NfCancelled, NfServerReject, NfUnknown, NfCount };
    inline const char* kNoFireNames[NfCount] = { "-", "freeze", "wait_no_attack", "revolver", "deploy", "reload", "anim", "burst", "cooldown",
                                                 "detect", "credit", "unread", "attack_gate", "cancelled", "server_reject", "unknown" };
    // A miss, on top of ShotLog's reason (first match; README "Miss diagnostics").
    enum MissDiag : int { MdNone = 0, MdSeed, MdLagcomp, MdPunch, MdAnim, MdResolver, MdLag, MdCount };
    inline const char* kMissNames[MdCount] = { "-", "seed", "lagcomp", "punch", "anim", "resolver", "lag" };
    // A tick that lost speed in a movement case (first match; README "Speed-loss reasons").
    enum Loss : int { LsLanding = 0, LsGround, LsMisfit, LsStepAlloc, LsAaRemap, LsYawBudget, LsWishClamp, LsOff, LsUnknown, LsCount };
    inline const char* kLossNames[LsCount] = { "landing", "ground_tick", "misfit", "step_alloc", "aa_key_remap", "yaw_budget",
                                               "wish_clamp", "off", "unknown" };

    constexpr int   kTrack       = 8;       // ticks after a press its weapon / round state is watched
    constexpr int   kDeployTicks = 96;      // a press within this many ticks of the weapon's deploy tick, not ready: deploy
    constexpr int   kSwitchTicks = 4;       // the active weapon changed this close to the press: deploy
    constexpr int   kLagWindow   = 13;      // ticks: sv_maxunlag 0.2 s at 64 tick (12.8)
    constexpr float kPunchTol    = 0.05f;   // deg: RCS punch vs the shot's own
    constexpr float kYawTol      = 15.f;    // deg: the target's eye yaw press -> resolve (ShotLog's resolver line)
    constexpr int   kPingLag     = 100;     // ms: our ping at the shot, over it: "lag"
    constexpr uintptr_t kShotPunch = 0x1D9C;// C_CSWeaponBase: the punch the predicted shot used (T33; not in the schema, plausibility-checked)

    // ---- schema (lazy, 0 = missing: that check reads unknown) ----
    struct Off { bool tried = false; uintptr_t deployTick = 0, animState = 0, inspect = 0, hauled = 0, burst = 0, postpone = 0, lastShot = 0,
                 waitNoAttack = 0, simTime = 0, ping = 0; };
    inline Off g_off;
    inline uintptr_t Field(const char* cls, const char* f) {
        int32_t o = Schema::Offset(cls, f);
        return (o > 0 && o < 0x10000) ? (uintptr_t)o : 0;
    }
    inline void Resolve() {
        if (g_off.tried) return;
        g_off.tried = true;
        g_off.deployTick   = Field("C_CSWeaponBase", "m_nDeployTick");
        g_off.animState    = Field("C_CSWeaponBase", "m_iWeaponGameplayAnimState");
        g_off.inspect      = Field("C_CSWeaponBase", "m_bInspectPending");
        g_off.hauled       = Field("C_CSWeaponBase", "m_bIsHauledBack");
        g_off.burst        = Field("C_CSWeaponBase", "m_bBurstMode");
        g_off.postpone     = Field("C_CSWeaponBase", "m_nPostponeFireReadyTicks");
        g_off.lastShot     = Field("C_CSWeaponBase", "m_fLastShotTime");
        g_off.waitNoAttack = Field("C_CSPlayerPawn", "m_bWaitForNoAttack");
        g_off.simTime      = Field("C_BaseEntity", "m_flSimulationTime");
        g_off.ping         = Field("CCSPlayerController", "m_iPing");
        Log::Info("[diag] fields: deploy 0x%X anim 0x%X inspect 0x%X hauled 0x%X burst 0x%X postpone 0x%X lastshot 0x%X waitnoattack 0x%X simtime 0x%X ping 0x%X",
                  (unsigned)g_off.deployTick, (unsigned)g_off.animState, (unsigned)g_off.inspect, (unsigned)g_off.hauled,
                  (unsigned)g_off.burst, (unsigned)g_off.postpone, (unsigned)g_off.lastShot, (unsigned)g_off.waitNoAttack,
                  (unsigned)g_off.simTime, (unsigned)g_off.ping);
    }

    // ---- a command, as read back ----
    struct CmdInfo {
        bool ok = false;
        int  tick = -1;
        bool atkBit = false, atkChg = false;   // IN_ATTACK in value / changed
        bool atkStep = false; float atkWhen = -1.f;   // a pressed IN_ATTACK step and its time
        int  steps = 0, borrowed = 0;          // live steps; button steps that also carry view deltas (a mouse step that took a button)
        int  hist = -1, histN = 0;             // attack1_start_history_index, input history entries
        int  renderTick = -1, playerTick = -1, targetEnt = -1;   // the attack's history entry
        bool jumpBit = false, jumpStep = false; float jumpWhen = -1.f;
    };
    inline bool ReadCmd(uintptr_t c, CmdInfo& o) {
        o = CmdInfo{};
        if (!c) return false;
        __try {
            CSGOUserCmdPB* pb = UserCmd::Raw::Pb(c);
            CBaseUserCmdPB* base = pb->base;
            if (!base) return false;
            o.tick = base->client_tick;
            uint64_t v = *UserCmd::Raw::Value(c), ch = *UserCmd::Raw::Changed(c);
            o.atkBit = (v & UserCmd::IN_ATTACK) != 0; o.atkChg = (ch & UserCmd::IN_ATTACK) != 0;
            o.jumpBit = (v & UserCmd::IN_JUMP) != 0;
            auto& f = base->subtick_moves;
            int n = f.current_size;
            if (n < 0 || n > UserCmd::kMaxSteps || (n > 0 && !f.rep)) return false;
            o.steps = n;
            for (int i = 0; i < n; ++i) {
                const CSubtickMoveStep* st = f.rep->elements[i];
                if (!st) continue;
                bool views = (st->has_bits & (CSUBTICKMOVESTEP_BITS_PITCH_DELTA | CSUBTICKMOVESTEP_BITS_YAW_DELTA)) != 0 &&
                             (st->pitch_delta != 0.f || st->yaw_delta != 0.f);
                if (st->button && views) ++o.borrowed;
                if (st->pressed && (st->button & UserCmd::IN_ATTACK) && !o.atkStep) { o.atkStep = true; o.atkWhen = st->when; }
                if (st->pressed && (st->button & UserCmd::IN_JUMP) && !o.jumpStep) { o.jumpStep = true; o.jumpWhen = st->when; }
            }
            o.hist = pb->attack1_start_history_index;
            int hn = pb->input_history.current_size;
            o.histN = (hn >= 0 && hn <= UserCmd::kMaxSteps) ? hn : 0;
            // hist -1: the command names no attack entry; entry 0 is NOT it (T44 R1-5)
            int hi = o.hist;
            if (hi >= 0 && pb->input_history.rep && o.histN > 0 && hi < o.histN) {
                const CSGOInputHistoryEntryPB* e = pb->input_history.rep->elements[hi];
                if (e) { o.renderTick = e->render_tick_count; o.playerTick = e->player_tick_count; o.targetEnt = e->target_ent_index; }
            }
            o.ok = true;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) { o.ok = false; return false; }
    }

    // ---- one press (ragebot's or the probe's) ----
    struct Rec {
        bool      used = false;
        int       src = 0;              // 0 ragebot (ShotLog index), 1 probe
        int       tick = -1;
        uintptr_t weapon = 0, target = 0;
        int       def = -1, slot = 0;
        // weapon / round state at the press (-1 / -1000: unknown)
        int       ready = -1000; float ratio = -1.f, when = 0.f;
        int       clip = -1, reload = -1, anim = -1, inspect = -1, hauled = -1, burst = -1, postpone = -1;
        int       deployAgo = -1;       // tick base - m_nDeployTick
        int       deployTick = -1;      // m_nDeployTick
        int       switchAgo = 1 << 20;  // ticks since the active weapon changed
        int       freeze = -1, waitNoAttack = -1;
        float     lastShot0 = -1.f;
        int       mode = 0; float recoil = 99.f;   // weapon mode / recoil index (seed direction)
        int       ping = -1;            // ms
        int       simAge = -1000;       // target: our tick base - its simulation tick
        int       tgtEnt = -1;          // target pawn's entity index
        bool      tgtGround = false, tgtGroundPrev = false, tgtDuck = false, tgtDuckPrev = false;
        // the command
        int       afterRage = -1;       // attack pressed in the command right after the ragebot (last call of the tick)
        CmdInfo   fin;                  // as sent (read at the next tick)
        bool      prevHeld = false;     // the tick before's sent command held attack
        bool      gap = false;          // the press tick's own sent command could not be read (label "unread")
        // after the press
        int       readyAt = -1;         // first tick after the press the weapon was ready (ticks after the press)
        int       freezeAny = 0, reloadAny = 0, switchedAfter = 0, animAny = 0;
        int       shotMovedAt = -1;     // m_fLastShotTime moved (ticks after the press)
        int       naMovedAt = -1;       // m_nNextPrimaryAttackTick moved (probe's own fire check)
        int       lastNa = 0;
        bool      tgtLanded = false, tgtDuckChanged = false;
        Vector3   shotPunch{}; bool havePunch = false; float punchDiff = -1.f;
        float     yawEnd = 0.f; bool haveYaw = false;
        bool      lagTick = false;      // a skipped tick within the press's window (our frame / net stall)
    };
    inline Rec  g_rec[ShotLog::kMax];   // by ShotLog index
    inline int  g_seen = 0;             // ShotLog entries taken
    constexpr int kProbes = 64;
    inline Rec  g_probe[kProbes];
    inline int  g_probeN = 0;

    // ---- per tick ----
    // What the last finished tick did (read at the first call of the next one; tests: SampleStrafe).
    struct TickInfo {
        int  tick = -1;
        bool ok = false;
        CmdInfo cmd;                     // as sent
        long restores = 0, allocShort = 0, dropped = 0, made = 0;   // counter deltas over that tick
        bool aa = false;                 // anti-aim applied
        const char* strafeWhy = "-";
        bool strafed = false, capped = false;
        int  segs = 0, want = 0, pool = 0;
        float predSpeed = 0.f;
        int  bhopMode = 0; float bhopWhen = 0.f;
    };
    inline TickInfo g_last;
    inline uintptr_t g_curCmd = 0;
    inline int       g_curTick = -1;
    inline CmdInfo   g_prevFin;          // the sent command of the tick before g_last's
    inline long      g_c0[4] = {};       // restores / short / dropped / made at the current tick's start
    inline uintptr_t g_lastWeapon = 0;
    inline int       g_switchTick = -1000;
    inline bool      g_weaponInit = false;   // a weapon was seen (the first one is no switch)
    inline uint32_t  g_flags[65] = {}, g_flagsPrev[65] = {};

    // probe (the diag scenario): press attack on one tick, let go on the next
    inline int  g_probeArm = 0;          // 1 = press on the next tick
    inline int  g_probeTick = -1;        // the tick it pressed on
    inline int  g_probeRelease = -1;     // let go on the first tick >= this one
    inline int  g_probeRelTick = -1;     // the tick the release was written on (-1: not yet)
    // diag "gate": the probe's press is left out of the command (recorded as a press, never
    // written), the way a press a feature drops before the command goes out looks: after_rage 0,
    // sent 0 -> attack_gate. Off again with Reset / Stop (every run's start and end) / the case's end.
    inline bool g_probeDrop = false;

    inline void Reset() {
        for (int i = 0; i < ShotLog::kMax; ++i) g_rec[i] = Rec{};
        for (int i = 0; i < kProbes; ++i) g_probe[i] = Rec{};
        g_seen = 0; g_probeN = 0; g_probeArm = 0; g_probeTick = g_probeRelease = g_probeRelTick = -1;
        g_probeDrop = false;
    }
    // A probe pressed and not let go yet (a run ended / a new one started in between): the
    // release goes out the Hold way (Tests::g_releaseButtons, a release step for a few ticks,
    // written by PreCmd with or without a run), so attack is never left held (T44 #11).
    inline void Stop() {
        if (g_probeTick >= 0 && g_probeRelTick < 0 && !g_probeDrop) { Tests::g_releaseButtons |= UserCmd::IN_ATTACK; Tests::g_releaseTick = -1; }
        g_probeArm = 0; g_probeTick = g_probeRelease = g_probeRelTick = -1;
        g_probeDrop = false;
    }

    inline int TickBase(uintptr_t ctrl) { return (ctrl && Ragebot::m_nTickBase) ? (int)Read<uint32_t>(ctrl + Ragebot::m_nTickBase) : -1; }
    inline int EntIndex(uintptr_t ent) {
        uintptr_t id = ent ? Read<uintptr_t>(ent + 0x10) : 0;   // CEntityInstance::m_pEntity -> CEntityIdentity (+0x10: handle)
        uint32_t h = id ? Read<uint32_t>(id + 0x10) : 0xFFFFFFFF;
        return h == 0xFFFFFFFF ? -1 : (int)(h & 0x7FFF);
    }
    // -1 on a missing field AND on a fault (Read<> gives 0 there, which read as "clip 0" ->
    // reload; T44 R1-3)
    template<typename T> inline bool TryRead(uintptr_t a, T& out) {
        if (a < 0x10000) return false;
        __try { out = *reinterpret_cast<const T*>(a); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    inline int ReadI(uintptr_t base, uintptr_t off) { int32_t v = 0; return (base && off && TryRead(base + off, v)) ? v : -1; }
    inline int ReadB(uintptr_t base, uintptr_t off) { uint8_t v = 0; return (base && off && TryRead(base + off, v)) ? (v ? 1 : 0) : -1; }

    // The press's state at the press tick (this call: after the ragebot).
    inline void Snap(Rec& r, TickContext& ctx, uintptr_t client) {
        Resolve();
        uintptr_t w = ctx.weapon;
        r.used = true; r.weapon = w; r.def = ctx.weaponDef;
        r.ready = Ragebot::ReadyIn(ctx.controller, w);
        r.ratio = (w && Ragebot::m_flNextPrimaryAttackTickRatio) ? Read<float>(w + Ragebot::m_flNextPrimaryAttackTickRatio) : -1.f;
        r.clip = ReadI(w, Ragebot::m_iClip1);
        r.reload = ReadB(w, Ragebot::m_bInReload);
        r.anim = (w && g_off.animState) ? (int)Read<uint16_t>(w + g_off.animState) : -1;
        r.inspect = ReadB(w, g_off.inspect);
        r.hauled = ReadB(w, g_off.hauled);
        r.burst = ReadB(w, g_off.burst);
        r.postpone = ReadI(w, g_off.postpone);
        int tb = TickBase(ctx.controller);
        int dt = ReadI(w, g_off.deployTick);
        r.deployAgo = (tb >= 0 && dt > 0) ? tb - dt : -1;
        r.deployTick = dt;
        r.switchAgo = ctx.tick - g_switchTick;
        r.lastShot0 = (w && g_off.lastShot) ? Read<float>(w + g_off.lastShot) : -1.f;
        r.lastNa = (w && Ragebot::m_nNextPrimaryAttackTick) ? Read<int32_t>(w + Ragebot::m_nNextPrimaryAttackTick) : 0;
        r.mode = (w && Ragebot::m_weaponMode) ? Read<int32_t>(w + Ragebot::m_weaponMode) : 0;
        r.recoil = (w && Ragebot::m_flRecoilIndex) ? Read<float>(w + Ragebot::m_flRecoilIndex) : 99.f;
        r.waitNoAttack = ReadB(ctx.pawn, g_off.waitNoAttack);
        Tests::RoundState rs = Tests::ReadRound(client);
        r.freeze = rs.ok ? (rs.freeze ? 1 : 0) : -1;
        r.ping = ReadI(ctx.controller, g_off.ping);
        r.prevHeld = g_last.ok && g_last.cmd.ok && g_last.tick == ctx.tick - 1 && g_last.cmd.atkBit;
        if (r.target) {
            float st = g_off.simTime ? Read<float>(r.target + g_off.simTime) : -1.f;
            if (tb >= 0 && std::isfinite(st) && st > 0.f) r.simAge = tb - (int)floorf(st * 64.f + 0.5f);
            r.tgtEnt = EntIndex(r.target);
        }
        if (r.slot >= 1 && r.slot <= 64) {
            r.tgtGround = (g_flags[r.slot] & 1u) != 0;     r.tgtGroundPrev = (g_flagsPrev[r.slot] & 1u) != 0;
            r.tgtDuck   = (g_flags[r.slot] & 2u) != 0;     r.tgtDuckPrev   = (g_flagsPrev[r.slot] & 2u) != 0;
            r.tgtLanded = r.tgtGround != r.tgtGroundPrev;  r.tgtDuckChanged = r.tgtDuck != r.tgtDuckPrev;
        }
    }

    // The ticks after a press.
    inline void Follow(Rec& r, TickContext& ctx, int tick, const Tests::RoundState& rs, int tb) {
        int d = tick - r.tick;
        if (d <= 0 || d > kTrack) return;
        uintptr_t w = ctx.weapon;
        if (w != r.weapon) ++r.switchedAfter;
        if (w == r.weapon && w) {
            if (r.readyAt < 0 && Ragebot::ReadyIn(ctx.controller, w) <= 0 && Ragebot::ReadyIn(ctx.controller, w) > -1000) r.readyAt = d;
            if (r.shotMovedAt < 0 && g_off.lastShot) {
                float ls = Read<float>(w + g_off.lastShot);
                if (std::isfinite(ls) && ls > r.lastShot0 + 1e-4f) r.shotMovedAt = d;
            }
            int na = Ragebot::m_nNextPrimaryAttackTick ? Read<int32_t>(w + Ragebot::m_nNextPrimaryAttackTick) : 0;
            if (r.naMovedAt < 0 && na > r.lastNa) r.naMovedAt = d;
            if (ReadB(w, Ragebot::m_bInReload) == 1) ++r.reloadAny;
            int an = g_off.animState ? (int)Read<uint16_t>(w + g_off.animState) : -1;
            if (an == 1000 || an == 1001 || an == 600 || an == 601) ++r.animAny;
        }
        if (rs.ok && rs.freeze) ++r.freezeAny;
        (void)tb;
        if (r.slot >= 1 && r.slot <= 64 && d <= 2) {
            if (((g_flags[r.slot] ^ g_flagsPrev[r.slot]) & 1u) != 0) r.tgtLanded = true;
            if (((g_flags[r.slot] ^ g_flagsPrev[r.slot]) & 2u) != 0) r.tgtDuckChanged = true;
        }
    }

    inline void Tick(TickContext& ctx) {
        if (!Tests::g_active) return;
        int tick = ctx.tick;
        if (tick < 0) return;
        uintptr_t client = ctx.client;
        // ShotLog::Reset (a script's "setup"): its indices start again
        if (g_seen > 0 && (ShotLog::g_count < g_seen || g_rec[g_seen - 1].tick != ShotLog::g_shots[g_seen - 1].in.tick)) g_seen = 0;

        if (tick != g_curTick) {
            // the last tick's command is final now
            bool gap = g_curTick >= 0 && tick != g_curTick + 1;
            TickInfo t;
            t.tick = g_curTick;
            t.ok = g_curTick >= 0 && g_curCmd && ReadCmd(g_curCmd, t.cmd) && t.cmd.tick == g_curTick;
            long c1[4] = { (long)Movement::g_strafeRestores, (long)StepAlloc::g_short, (long)UserCmd::g_stepsDropped, (long)StepAlloc::g_made };
            t.restores = c1[0] - g_c0[0]; t.allocShort = c1[1] - g_c0[1]; t.dropped = c1[2] - g_c0[2]; t.made = c1[3] - g_c0[3];
            for (int i = 0; i < 4; ++i) g_c0[i] = c1[i];
            t.aa = AntiAim::g_active;
            t.strafeWhy = Movement::g_strafeWhy ? Movement::g_strafeWhy : "-";
            t.strafed = g_curTick >= 0 && Movement::g_strafeApplied == g_curTick;
            t.capped = Movement::g_strafeCapped; t.segs = Movement::g_strafeSegs; t.want = Movement::g_strafeWant;
            t.pool = Movement::g_strafePool; t.predSpeed = Movement::g_strafePredSpeed;
            t.bhopMode = Movement::g_mode; t.bhopWhen = Movement::g_when;
            g_prevFin = g_last.cmd;
            g_last = t;
            // presses of that tick: their sent command
            auto attach = [&](Rec& r) {
                if (!r.used || r.tick != t.tick) return;
                r.fin = t.cmd; r.fin.ok = t.ok;
                r.gap = !t.ok;                   // only the press tick's own command unread (a skipped tick after it: lagTick)
            };
            for (int i = 0; i < g_seen; ++i) attach(g_rec[i]);
            for (int i = 0; i < g_probeN; ++i) attach(g_probe[i]);
            if (gap) {   // a skipped tick: our frame or the net stalled near these presses
                for (int i = 0; i < g_seen; ++i) if (g_rec[i].used && tick - g_rec[i].tick <= kTrack) g_rec[i].lagTick = true;
            }
            // weapon switch, slot flags
            if (ctx.weapon != g_lastWeapon) { if (g_weaponInit) g_switchTick = tick; g_lastWeapon = ctx.weapon; g_weaponInit = true; }
            for (int i = 1; i <= 64; ++i) {
                uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                g_flagsPrev[i] = g_flags[i];
                g_flags[i] = p ? Read<uint32_t>(p + Movement::m_fFlags) : 0;
            }
            g_curTick = tick;
            // the ticks after the presses
            bool any = false;
            for (int i = g_seen - 1; i >= 0 && tick - g_rec[i].tick <= kTrack; --i) if (g_rec[i].used) { any = true; break; }
            for (int i = 0; i < g_probeN && !any; ++i) if (tick - g_probe[i].tick <= kTrack) any = true;
            if (any) {
                Tests::RoundState rs = Tests::ReadRound(client);
                int tb = TickBase(ctx.controller);
                for (int i = g_seen - 1; i >= 0 && tick - g_rec[i].tick <= kTrack; --i) if (g_rec[i].used) Follow(g_rec[i], ctx, tick, rs, tb);
                for (int i = 0; i < g_probeN; ++i) Follow(g_probe[i], ctx, tick, rs, tb);
            }
            // probe: let go / press
            if (g_probeArm && ctx.pawn && ctx.alive && g_probeN < kProbes) {
                g_probeArm = 0;
                g_probeTick = tick;
                Rec& r = g_probe[g_probeN++];
                r = Rec{};
                r.src = 1; r.tick = tick;
                Snap(r, ctx, client);
            }
        }
        g_curCmd = ctx.cmd.Ok() ? ctx.cmd.C() : 0;

        // the probe's press / release on every call of its ticks
        // The release goes on the first tick >= g_probeRelease (every call of it), not only on
        // exactly press + 1: a skipped tick no longer leaves attack held (T44 #11). No command
        // that tick: the Hold-style release (Stop) instead.
        if (g_probeTick == tick && g_probeRelTick < 0) {
            if (ctx.cmd.Ok() && !g_probeDrop) ctx.cmd.Press(UserCmd::IN_ATTACK);
            g_probeRelease = tick + 1;
        } else if (g_probeRelease >= 0 && tick >= g_probeRelease) {
            if (g_probeRelTick < 0) g_probeRelTick = tick;
            if (tick == g_probeRelTick) {
                if (g_probeDrop) {}                                  // nothing was pressed
                else if (ctx.cmd.Ok()) ctx.cmd.Release(UserCmd::IN_ATTACK);
                else { Tests::g_releaseButtons |= UserCmd::IN_ATTACK; Tests::g_releaseTick = -1; }
            } else { g_probeRelease = -1; g_probeTick = -1; g_probeRelTick = -1; }
        }

        // new ragebot presses (ShotLog took them this call)
        for (; g_seen < ShotLog::g_count && g_seen < ShotLog::kMax; ++g_seen) {
            Rec& r = g_rec[g_seen];
            r = Rec{};
            const ShotLog::Shot& s = ShotLog::g_shots[g_seen];
            r.src = 0; r.tick = s.in.tick; r.target = s.in.pawn; r.slot = s.in.slot; r.when = s.in.when;
            Snap(r, ctx, client);
            r.ready = s.in.ready; r.ratio = s.in.ratio;   // the ragebot's own reads at the decision
        }
        // the command right after the ragebot, for the presses of this tick (the last call wins)
        CmdInfo now;
        bool haveNow = false;
        auto after = [&](Rec& r) {
            if (!r.used || r.tick != tick) return;
            if (!haveNow) { haveNow = true; ReadCmd(ctx.cmd.Ok() ? ctx.cmd.C() : 0, now); }
            r.afterRage = now.ok ? ((now.atkBit || now.atkStep) ? 1 : 0) : -1;
        };
        for (int i = g_seen - 1; i >= 0 && g_rec[i].tick >= tick; --i) after(g_rec[i]);
        if (g_probeN > 0) after(g_probe[g_probeN - 1]);

        // fired shots: the punch the shot stored (the tick after it fired); misses: the target's yaw
        for (int i = g_seen - 1; i >= 0 && tick - g_rec[i].tick <= ShotLog::kResolveTicks + 8; --i) {
            Rec& r = g_rec[i];
            const ShotLog::Shot& s = ShotLog::g_shots[i];
            if (!r.used) continue;
            if (s.fired && !r.havePunch && tick >= s.fireTick && ctx.weapon == r.weapon && r.weapon) {   // fireTick: the tick after the shot's command
                Vector3 p = Read<Vector3>(r.weapon + kShotPunch);
                if (std::isfinite(p.x) && std::isfinite(p.y) && fabsf(p.x) < 45.f && fabsf(p.y) < 45.f) {
                    r.shotPunch = p; r.havePunch = true;
                    r.punchDiff = fmaxf(fabsf(p.x - s.in.punch.x), fabsf(p.y - s.in.punch.y));
                }
            }
            if (s.state == ShotLog::Miss && !r.haveYaw) {
                uintptr_t pawn = s.in.pawn;
                bool same = pawn && s.in.slot >= 1 && s.in.slot <= 64 && EntityCache::g_slotPawn[s.in.slot].load(std::memory_order_relaxed) == pawn && IsAlive(pawn);
                r.yawEnd = same ? Read<Vector3>(pawn + EO::m_angEyeAngles).y : s.tYaw;
                r.haveYaw = true;
            }
        }
    }

    // ---- classification ----
    // The cause of a press that did not fire (r: its record; shot: its ShotLog entry or null).
    inline int ClassifyNoFire(const Rec& r, int shotIdx) {
        if (!r.used) return NfUnknown;
        if (r.freeze == 1 || r.freezeAny > 0) return NfFreeze;
        if (r.waitNoAttack == 1) return NfWaitNoAttack;
        if (r.def == Ragebot::kRevolverDef) return NfRevolver;
        bool notReady = r.ready > 0 && r.ready > -1000;
        // deployed recently and not fired since (a shot after the deploy makes it a cycle: cooldown)
        bool noShotSince = r.lastShot0 < 0.f || r.deployTick <= 0 || r.lastShot0 * 64.f < (float)r.deployTick;
        if ((r.anim == 11 && notReady) || r.switchAgo <= kSwitchTicks || r.switchedAfter > 0 ||
            (notReady && noShotSince && r.deployAgo >= 0 && r.deployAgo <= kDeployTicks)) return NfDeploy;
        if (r.reload == 1 || r.clip == 0 || (r.anim >= 800 && r.anim <= 803) || r.reloadAny > 0) return NfReload;
        if (r.anim == 1000 || r.anim == 1001 || r.anim == 600 || r.anim == 601 || r.inspect == 1 || r.hauled == 1 || r.animAny > 0) return NfAnim;
        if (r.burst == 1 && notReady) return NfBurst;
        if (notReady || (r.ready == 0 && r.ratio > 0.f && r.when + 1e-4f < r.ratio)) return NfCooldown;
        if (r.shotMovedAt >= 0) return NfDetect;
        // unverified: the fire seen on the next press's own tick went to that press (ShotLog
        // credits the newest unfired press)
        if (shotIdx >= 0) {
            for (int j = shotIdx + 1; j < ShotLog::g_count && j < shotIdx + 8; ++j) {
                const ShotLog::Shot& n = ShotLog::g_shots[j];
                if (n.in.tick - r.tick > ShotLog::kFireTicks) break;
                if (n.fired && n.fireTick == n.in.tick) return NfCredit;
            }
        }
        if (r.gap || !r.fin.ok) return NfUnread;                       // no sent command read for the press tick: unknown, not the gate
        if (r.afterRage == 0) return NfGate;                           // the press was not in the command after the ragebot
        if (r.afterRage == 1 && !r.fin.atkBit && !r.fin.atkStep) return NfCancelled;
        if (!r.fin.atkBit && !r.fin.atkStep) return NfGate;            // sent with neither: the press never went out
        // bit only, no pressed step: NOT the gate. Measured (T50, diag bitonly): the game fires
        // such a press on its own tick, so a bit-only press that did not fire has another cause
        if (!r.fin.atkStep) return NfUnknown;
        if (!(r.fin.atkWhen >= 0.f && r.fin.atkWhen < 1.f)) return NfGate;
        if (r.fin.hist < 0 || r.fin.hist >= r.fin.histN) return NfGate;   // unverified: no attack history entry
        return NfUnknown;
    }
    // A short text of what the classification saw (FAIL / why lines, per press output).
    inline std::string NoFireDetail(const Rec& r) {
        char b[360];
        snprintf(b, sizeof(b), "ready %d (ready after %d t) ratio %.3f when %.3f clip %d reload %d anim %d inspect %d deploy_ago %d switch_ago %d "
                 "freeze %d waitnoatk %d | cmd: sent %d bit %d chg %d step %d@%.3f hist %d/%d steps %d prev_held %d after_rage %d%s",
                 r.ready, r.readyAt, r.ratio, r.when, r.clip, r.reload, r.anim, r.inspect, r.deployAgo,
                 r.switchAgo > 9999 ? -1 : r.switchAgo, r.freeze, r.waitNoAttack,
                 r.fin.ok ? 1 : 0, r.fin.atkBit ? 1 : 0, r.fin.atkChg ? 1 : 0, r.fin.atkStep ? 1 : 0, r.fin.atkWhen,
                 r.fin.hist, r.fin.histN, r.fin.steps, r.prevHeld ? 1 : 0, r.afterRage, r.gap ? " gap" : "");
        return b;
    }
    // The reason of ShotLog press i that did not fire (NfNone when it fired).
    inline int NoFireOf(int i) {
        if (i < 0 || i >= ShotLog::g_count || i >= ShotLog::kMax) return NfUnknown;
        const ShotLog::Shot& s = ShotLog::g_shots[i];
        if (s.state != ShotLog::NoFire) {
            // fired on the client, the server had no record of it (server truth only)
            if (s.state == ShotLog::Miss && s.tclass == ShotLog::TNoFire && ServerLog::IsLive()) return NfServerReject;
            return NfNone;
        }
        return i < g_seen ? ClassifyNoFire(g_rec[i], i) : NfUnknown;
    }

    // Miss diagnostics (first match), with the numbers each one used. `seedErr`: the angle
    // between the predicted bullet and the one of the server's seed (deg, -1 without truth).
    struct MissInfo { int why = MdNone; float seedErr = -1.f, yawDelta = 0.f, punchDiff = -1.f; int simAge = -1000, renderAge = -1, ping = -1;
                      bool entMismatch = false, landed = false, duck = false, lagTick = false; };
    inline MissInfo MissOf(int i) {
        MissInfo m;
        if (i < 0 || i >= ShotLog::g_count || i >= g_seen) return m;
        const ShotLog::Shot& s = ShotLog::g_shots[i];
        const Rec& r = g_rec[i];
        if (s.state != ShotLog::Miss || !r.used) return m;
        if (s.truth && s.havePred && !s.noSpread && s.svSeed != s.seedPred) {
            Vector3 a = s.in.ang + s.in.punch;
            Vector3 d0 = Seed::Direction(a, Seed::Draw(s.seedPred), s.predInacc, s.predSpread, r.def, r.mode, r.recoil);
            Vector3 d1 = Seed::Direction(a, Seed::Draw(s.svSeed), s.predInacc, s.predSpread, r.def, r.mode, r.recoil);
            float dot = d0.x * d1.x + d0.y * d1.y + d0.z * d1.z;
            dot = dot > 1.f ? 1.f : (dot < -1.f ? -1.f : dot);
            m.seedErr = acosf(dot) / 0.017453292f;
        }
        m.simAge = r.simAge;
        m.renderAge = (r.fin.ok && r.fin.renderTick > 0 && r.fin.playerTick > 0) ? r.fin.playerTick - r.fin.renderTick : -1;
        m.entMismatch = r.fin.ok && r.fin.targetEnt > 0 && r.tgtEnt > 0 && r.fin.targetEnt != r.tgtEnt;
        m.punchDiff = r.havePunch ? r.punchDiff : -1.f;
        m.landed = r.tgtLanded; m.duck = r.tgtDuckChanged;
        m.yawDelta = r.haveYaw ? fabsf(Aimbot::AngleDiff(r.yawEnd, s.tYaw)) : 0.f;
        m.ping = r.ping; m.lagTick = r.lagTick;
        if (m.seedErr >= 0.f) m.why = MdSeed;
        else if (m.simAge > kLagWindow || m.renderAge > kLagWindow || m.entMismatch) m.why = MdLagcomp;
        else if (m.punchDiff > kPunchTol) m.why = MdPunch;
        else if (m.landed || m.duck) m.why = MdAnim;
        else if (m.yawDelta > kYawTol) m.why = MdResolver;
        else if (m.ping > kPingLag || m.lagTick) m.why = MdLag;
        return m;
    }

    // Why a tick lost speed. airBefore / gr / takeoff as tests/Script.hpp SampleStrafe;
    // sp: the speed now; t: what the tick before did (g_last).
    inline int ClassifyLoss(bool airBefore, bool gr, bool takeoff, float sp, const TickInfo& t) {
        if (!airBefore) return LsGround;                       // the tick started on the ground: friction
        if (gr || takeoff) return LsLanding;                   // it landed in the tick (a takeoff at a mid-tick landing too)
        if (!t.ok && !t.strafed) return LsUnknown;
        if (t.restores > 0) return LsMisfit;
        // counted when it happened (T44 R1-2): the allocator had no object for a step
        // (StepAlloc::g_short: the only way into AddStep's StepOntoFree / StepRetime borrow
        // path, bar dbg.no_alloc and a full 32-step list) or a key change was dropped. Not
        // inferred from yaw deltas on button steps any more (the game's own mouse steps carry
        // buttons and deltas on almost every strafed tick).
        if (t.allocShort > 0 || t.dropped > 0) return LsStepAlloc;
        if (t.aa) return LsAaRemap;
        if (t.strafed && (t.capped || t.segs < t.want)) return LsYawBudget;
        if (!t.strafed && t.strafeWhy && (!strcmp(t.strafeWhy, "no steps") || !strcmp(t.strafeWhy, "landing"))) return LsYawBudget;
        if (t.strafed && t.predSpeed > 0.f && sp < t.predSpeed - 2.f) return LsWishClamp;   // unverified: below the model
        if (!t.strafed) return LsOff;
        return LsUnknown;
    }

    // "a 140 (76 %), b 20, c 5" (the top 3 of n[], percentages of total for the first)
    inline std::string Top3(const int* n, const char* const* names, int count, int total) {
        int idx[32]; int k = 0;
        for (int i = 0; i < count && k < 32; ++i) if (n[i] > 0) idx[k++] = i;
        std::sort(idx, idx + k, [n](int a, int b) { return n[a] > n[b]; });
        std::string o;
        for (int j = 0; j < k && j < 3; ++j) {
            char b[64];
            if (total > 0) snprintf(b, sizeof(b), "%s%s %d (%.0f %%)", j ? ", " : "", names[idx[j]], n[idx[j]], 100.0 * n[idx[j]] / total);
            else snprintf(b, sizeof(b), "%s%s %d", j ? ", " : "", names[idx[j]], n[idx[j]]);
            o += b;
        }
        if (k > 3) { char b[32]; snprintf(b, sizeof(b), " (+%d more)", k - 3); o += b; }
        return o.empty() ? "-" : o;
    }
    // No-fire / miss-diag counts over ShotLog [from, to).
    struct Counts { int nf[NfCount] = {}; int md[MdCount] = {}; int nofire = 0, presses = 0, misses = 0; };
    inline Counts Count(int from, int to) {
        Counts c;
        if (from < 0) from = 0;
        if (to > ShotLog::g_count) to = ShotLog::g_count;
        for (int i = from; i < to; ++i) {
            ++c.presses;
            int nf = NoFireOf(i);
            if (nf != NfNone) ++c.nf[nf];
            if (ShotLog::g_shots[i].state == ShotLog::NoFire) ++c.nofire;
            if (ShotLog::g_shots[i].state == ShotLog::Miss) { ++c.misses; ++c.md[MissOf(i).why]; }
        }
        return c;
    }
    // The no-fire counts without server_reject (a press the CLIENT fired: never part of "did
    // not fire" lists, T44 R1-5).
    inline void NoFireCounts(const Counts& c, int* n) { for (int i = 0; i < NfCount; ++i) n[i] = i == NfServerReject ? 0 : c.nf[i]; }
    inline std::string NoFireTop3(const Counts& c) { int n[NfCount]; NoFireCounts(c, n); return Top3(n, kNoFireNames, NfCount, c.nofire); }
    // "165/185 presses did not fire: attack_gate 140 (76 %), cooldown 20, unknown 5"
    inline std::string NoFireWhy(const Counts& c) {
        char b[96];
        snprintf(b, sizeof(b), "%d/%d presses did not fire: ", c.nofire, c.presses);
        int n[NfCount]; NoFireCounts(c, n);
        std::string o = b + Top3(n, kNoFireNames, NfCount, c.nofire);
        if (c.nf[NfServerReject]) { snprintf(b, sizeof(b), "; server_reject %d (client fired, no server record)", c.nf[NfServerReject]); o += b; }
        return o;
    }
    inline std::string MissWhy(const Counts& c) {
        char b[64];
        snprintf(b, sizeof(b), "%d misses, diagnosed: ", c.misses);
        int n[MdCount]; for (int i = 0; i < MdCount; ++i) n[i] = c.md[i];
        n[MdNone] = 0;
        return b + Top3(n, kMissNames, MdCount, c.misses);
    }
    // Any miss with a diagnosis (the [why] miss line is printed only then).
    inline bool MissDiagnosed(const Counts& c) { for (int i = 1; i < MdCount; ++i) if (c.md[i]) return true; return false; }
    inline bool NoFireKnown(const std::string& s) { for (auto* n : kNoFireNames) if (s == n) return true; return false; }
    inline bool MissKnown(const std::string& s)   { for (auto* n : kMissNames) if (s == n) return true; return false; }
    inline bool LossKnown(const std::string& s)   { for (auto* n : kLossNames) if (s == n) return true; return false; }
    inline int  NameIndex(const char* const* names, int count, const std::string& s) {
        for (int i = 0; i < count; ++i) if (s == names[i]) return i;
        return -1;
    }

    // ---- probe (the diag scenario) ----
    inline void ProbeArm() { g_probeArm = 1; }
    inline bool ProbeBusy() { return g_probeArm || g_probeTick >= 0; }
    // The deploy label came through the m_nDeployTick path alone (not the switch-tick or
    // deploy-animation shortcuts): the press is > kSwitchTicks after the switch, no switch
    // after it, and the weapon was not ready with no shot since its deploy tick (T44 R1-4).
    inline bool DeployByTick(const Rec& r) {
        bool notReady = r.ready > 0 && r.ready > -1000;
        bool noShotSince = r.lastShot0 < 0.f || r.deployTick <= 0 || r.lastShot0 * 64.f < (float)r.deployTick;
        return r.switchAgo > kSwitchTicks && r.switchedAfter == 0 && notReady && noShotSince &&
               r.deployTick > 0 && r.deployAgo > kSwitchTicks && r.deployAgo <= kDeployTicks;
    }
    inline const Rec* ProbeLast() { return g_probeN > 0 ? &g_probe[g_probeN - 1] : nullptr; }
    // The last probe: done (its window is over) with fired / its reason.
    inline bool ProbeResult(int tick, bool& fired, int& reason, std::string& detail) {
        if (g_probeN <= 0 || g_probeArm) return false;
        const Rec& r = g_probe[g_probeN - 1];
        if (tick - r.tick <= ShotLog::kFireTicks + 1) return false;
        fired = r.naMovedAt >= 0 && r.naMovedAt <= ShotLog::kFireTicks;
        reason = fired ? NfNone : ClassifyNoFire(r, -1);
        detail = NoFireDetail(r);
        return true;
    }
}
