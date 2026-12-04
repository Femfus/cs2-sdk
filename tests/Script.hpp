#pragma once
// Included by tests/Tests.hpp after Scenarios.hpp (SDK_TESTS only).
//
// Script scenarios: %APPDATA%\MollySDK\tests\scripts\<name>.txt (tests/run.py copies
// tests/scripts there), read and parsed when the run starts, so editing one needs no rebuild
// and no reinject. tests/ScriptParse.hpp turns the text into a flat list of instructions
// (loops expanded, variables filled in, every line checked); here every instruction becomes
// one runner step (its name = the line, shown by the overlay) built from the verbs below,
// which reuse the C++ scenarios' helpers (PlaceBot, SelectWeapon, TestConfig, kNukeSpot).
// Syntax and the verb list: tests/README.md "Scripts".
//
// Every step first samples the tick (Sample): the case's ticks, ticks with a target, the
// ragebot's presses (speed, in the air, ticks from target found to the press), and keeps
// "circle" facing the bot and "leash" (player back on the spot). Movement conditions
// (crouch, walk, bhop, jump, move, strafe, circle) are Tests::g_cond* and are applied by
// ApplyMove to every command, so they keep going while "fire" runs.
//
// Server truth ("truth on", engine/ServerLog.hpp): the server's per-shot lines are paired
// with the presses (features/ShotLog.hpp), each press is predicted exactly from its seed,
// and the metrics agree / seed_match / lc_* / misses.<truth class> check them per shot.
// Speed: "bots N" keeps bots that are already right (no kick), "spot nuke" kicks only when
// the line of sight is blocked, "setup" keeps the bots, a placed standing bot counts as
// settled after kSettleTicks still ticks (not 600 / 500 ms).
#include <deque>
#include <algorithm>
#include "ScriptParse.hpp"

namespace Tests { namespace Script {

    static_assert(kKeys[0].bit == UserCmd::IN_FORWARD && kKeys[1].bit == UserCmd::IN_BACK && kKeys[2].bit == UserCmd::IN_MOVELEFT &&
                  kKeys[3].bit == UserCmd::IN_MOVERIGHT && kKeys[8].bit == UserCmd::IN_JUMP && kKeys[9].bit == kInDuck &&
                  kKeys[11].bit == kInSpeed && kKeys[13].bit == UserCmd::IN_ATTACK && kKeys[14].bit == UserCmd::IN_ATTACK2 &&
                  kKeys[15].bit == UserCmd::IN_USE, "tests/ScriptParse.hpp kKeys out of sync with UserCmd");

    struct Press { float speed, after; bool air; int toPress; };
    struct CaseRun {
        std::string name = "-", desc;
        int idx = -1, logStart = 0, ticks = 0, rageTicks = 0, targetTicks = 0;
        std::vector<Press> presses;
        LONG tpHeld0 = 0, seedHeld0 = 0;    // Ragebot counters at the case start
    };
    constexpr int kSettleTicks = 2;         // a standing bot at its place this many ticks: settled

    struct State {
        Program prog;
        std::string file;
        std::deque<std::string> names;      // step names (the runner keeps const char*)
        std::vector<int> caseWant;          // shots of the fire lines per case (overlay)
        RageState rs;                       // spot, bot slot, target, place bookkeeping (Scenarios.hpp)
        bool haveSpot = false, placed = false, botMoves = false, mapTried = false, setupDone = false, botMoveClean = false;
        bool spotKicked = false, truthClean = false, mimicClean = false, mimic = false;
        int  settleFrom = -1;               // tick the placed bot was first seen at settlePos (-1 = not)
        Vector3 settlePos{};
        ULONGLONG mapAt = 0;
        float leash = 300.f;
        ULONGLONG lastLeash = 0;
        CaseRun cur;
        int nextCase = 0;
        std::vector<std::string> table;     // one line per finished case
        int lastTick = -1, foundTick = -1;
        bool needAfter = false;
        // the running step's scratch
        int gave = 0, counter = 0, fireStart = 0, lostTicks = 0, standTicks = 0;
        ULONGLONG stillSince = 0;
        Vector3 botPrev{};
        bool haveBot = false;
        float botSpeed = 0.f;
    };

    // ---- case statistics ----
    struct Stats {
        int presses = 0, shots = 0, hits = 0, misses = 0, nofire = 0, pending = 0, head = 0, killed = 0, latMax = 0;
        int reasons[ShotLog::RCount] = {};
        int air = 0, spN = 0, ttpMed = -1, ttpMax = -1;
        float spMax = 0.f, spSum = 0.f, afterMax = 0.f;
        // exact prediction + server truth (resolved shots)
        int predN = 0, agree = 0, predHits = 0, truthN = 0, truthMissing = 0, seedN = 0, seedMatch = 0;
        int lcChecked = 0, shootErrN = 0, lcFallbackN = 0, lateHits = 0, tpPresses = 0;
        int tclass[ShotLog::TCount] = {};
        float inaccErrMax = 0.f, spreadErrMax = 0.f;
        float lcHeadMax = 0.f, lcHeadP95 = 0.f, lcPosMax = 0.f, lcPosP95 = 0.f, lcAngMax = 0.f, lcAngP95 = 0.f;
    };
    // value at the 95th percentile (nearest rank) of v (sorted here), 0 for none
    inline float P95(std::vector<float>& v) {
        if (v.empty()) return 0.f;
        std::sort(v.begin(), v.end());
        size_t k = (size_t)ceil(0.95 * (double)v.size());
        return v[k ? k - 1 : 0];
    }
    inline Stats Compute(const State& S) {
        Stats x;
        int count = ShotLog::g_count, start = S.cur.logStart <= count ? S.cur.logStart : count;
        for (int i = start; i < count; ++i) {
            const ShotLog::Shot& s = ShotLog::g_shots[i];
            ++x.presses;
            switch (s.state) {
                case ShotLog::Pending: ++x.pending; break;
                case ShotLog::NoFire:  ++x.nofire; break;
                case ShotLog::Hit:
                    ++x.shots; ++x.hits;
                    if (s.killed) ++x.killed; else if (s.head) ++x.head;
                    if (s.latency > x.latMax) x.latMax = s.latency;
                    break;
                default: ++x.shots; ++x.misses; if (s.reason >= 0 && s.reason < ShotLog::RCount) ++x.reasons[s.reason];
                    if (s.tclass > 0 && s.tclass < ShotLog::TCount) ++x.tclass[s.tclass];
                    break;
            }
            if (s.tpPress) ++x.tpPresses;
            if (s.state != ShotLog::Hit && s.state != ShotLog::Miss) continue;
            if (s.lateHit) ++x.lateHits;
            if (s.havePred) {
                ++x.predN;
                if (s.predHit) ++x.predHits;
                if (s.predHit == (s.state == ShotLog::Hit)) ++x.agree;
            }
            if (!s.truth) { ++x.truthMissing; continue; }
            ++x.truthN;
            if (s.havePred) {
                ++x.seedN;
                if (s.svSeed == s.seedPred) ++x.seedMatch;
                x.inaccErrMax  = fmaxf(x.inaccErrMax, fabsf(s.svInacc - s.inacc));
                x.spreadErrMax = fmaxf(x.spreadErrMax, fabsf(s.svSpread - s.spread));
            }
            if (s.lc) ++x.lcChecked;
            if (s.shootErr) ++x.shootErrN;
            if (s.lcMode == ServerLog::LcTarget || s.lcMode == ServerLog::LcClamped) ++x.lcFallbackN;
        }
        {   // lag-comp head check: a shot with no line agreed exactly (0)
            std::vector<float> h, p, a;
            for (int i = start; i < count; ++i) {
                const ShotLog::Shot& s = ShotLog::g_shots[i];
                if (!s.truth || (s.state != ShotLog::Hit && s.state != ShotLog::Miss)) continue;
                h.push_back(s.lcHead); p.push_back(s.lcPos); a.push_back(s.lcAng);
                x.lcHeadMax = fmaxf(x.lcHeadMax, s.lcHead); x.lcPosMax = fmaxf(x.lcPosMax, s.lcPos); x.lcAngMax = fmaxf(x.lcAngMax, s.lcAng);
            }
            x.lcHeadP95 = P95(h); x.lcPosP95 = P95(p); x.lcAngP95 = P95(a);
        }
        std::vector<int> ttp;
        for (const Press& p : S.cur.presses) {
            if (p.air) ++x.air;
            x.spMax = fmaxf(x.spMax, p.speed); x.spSum += p.speed; ++x.spN;
            x.afterMax = fmaxf(x.afterMax, p.after);
            if (p.toPress >= 0) ttp.push_back(p.toPress);
        }
        std::sort(ttp.begin(), ttp.end());
        if (!ttp.empty()) { x.ttpMed = ttp[ttp.size() / 2]; x.ttpMax = ttp.back(); }
        return x;
    }
    inline float HitRate(const Stats& x) { return x.shots ? 100.f * x.hits / x.shots : 0.f; }

    inline bool Metric(const State& S, const Run& r, const std::string& m, double& v) {
        Stats x = Compute(S);
        static const char* kReason[ShotLog::RCount] = { "-", "occlusion", "moved", "recoil", "spread", "resolver", "unknown" };
        if (m.compare(0, 7, "misses.") == 0) {
            for (int k = 1; k < ShotLog::RCount; ++k) if (m.compare(7, std::string::npos, kReason[k]) == 0) { v = x.reasons[k]; return true; }
            for (int k = 1; k < ShotLog::TCount; ++k)
                if (m.compare(7, std::string::npos, ShotLog::kTClassNames[k]) == 0) { v = x.tclass[k]; return true; }
            return false;
        }
        if (m == "presses") v = x.presses;          else if (m == "shots") v = x.shots;
        else if (m == "hits") v = x.hits;           else if (m == "misses") v = x.misses;
        else if (m == "nofire") v = x.nofire;       else if (m == "pending") v = x.pending;
        else if (m == "head") v = x.head;           else if (m == "killed") v = x.killed;
        else if (m == "hitrate") v = HitRate(x);
        else if (m == "headrate") v = x.hits > x.killed ? 100.0 * x.head / (x.hits - x.killed) : 0.0;
        else if (m == "latency_max") v = x.latMax;  else if (m == "air_presses") v = x.air;
        else if (m == "speed_at_press_max") v = x.spMax;
        else if (m == "speed_at_press_avg") v = x.spN ? x.spSum / x.spN : 0.0;
        else if (m == "shot_speed_max") v = x.afterMax;
        else if (m == "ticks_to_press_median") v = x.ttpMed;
        else if (m == "ticks_to_press_max") v = x.ttpMax;
        else if (m == "target_ticks") v = S.cur.targetTicks;
        else if (m == "rage_ticks") v = S.cur.rageTicks;
        else if (m == "ticks") v = S.cur.ticks;
        else if (m == "speed") v = r.local ? Speed2D(Velocity(r.local)) : 0.0;
        else if (m == "grounded") v = r.local && Grounded(r.local) ? 1.0 : 0.0;
        else if (m == "bot_dist") {
            uintptr_t pawn = 0;
            v = r.local && EnemySlot(r.local, pawn) ? Dist2D(GetAbsOrigin(pawn), GetAbsOrigin(r.local)) : -1.0;
        }
        else if (m == "nofire_rate") v = x.presses ? 100.0 * x.nofire / x.presses : 0.0;
        else if (m == "view_pitch") v = ViewAngles(r.client).x;
        else if (m == "view_yaw") v = ViewAngles(r.client).y;
        else if (m == "console_ok") v = Console::Ok() ? 1.0 : 0.0;
        else if (m == "trace_ok") v = Trace::Ok() ? 1.0 : 0.0;
        else if (m == "aimpunch_ok") { Vector3 p{}; v = r.local && AimPunch::Get(r.local, p) ? 1.0 : 0.0; }
        else if (m == "hitcounter") v = ShotLog::HitCounter(r.local);
        else if (m == "agree") v = x.agree;          else if (m == "disagree") v = x.predN - x.agree;
        else if (m == "predicted") v = x.predN;      else if (m == "predicted_hits") v = x.predHits;
        else if (m == "truth_ok") v = ServerLog::IsLive() ? 1.0 : 0.0;
        else if (m == "truth_lines") v = x.truthN;   else if (m == "truth_missing") v = x.truthMissing;
        else if (m == "truth_extra") v = ShotLog::g_truthExtra;
        else if (m == "late_hits") v = x.lateHits;
        else if (m == "seed_match") v = x.seedMatch; else if (m == "seed_n") v = x.seedN;
        else if (m == "inacc_err_max") v = x.inaccErrMax;
        else if (m == "spread_err_max") v = x.spreadErrMax;
        else if (m == "lc_checked") v = x.lcChecked;
        else if (m == "lc_head_max") v = x.lcHeadMax; else if (m == "lc_head_p95") v = x.lcHeadP95;
        else if (m == "lc_pos" || m == "lc_pos_max") v = x.lcPosMax; else if (m == "lc_pos_p95") v = x.lcPosP95;
        else if (m == "lc_ang" || m == "lc_ang_max") v = x.lcAngMax; else if (m == "lc_ang_p95") v = x.lcAngP95;
        else if (m == "shootpos_err_n") v = x.shootErrN;
        else if (m == "lc_fallback_n") v = x.lcFallbackN;
        else if (m == "tp_held") v = (double)(Ragebot::g_tpHeld - S.cur.tpHeld0);
        else if (m == "tp_presses") v = x.tpPresses;
        else if (m == "seed_held") v = (double)(Ragebot::g_seedHeld - S.cur.seedHeld0);
        else return false;
        return true;
    }

    inline const char* kTableHead =
        "case            press shots  hits   hit%  nofir  air |  occl moved recoil spread resolv unkn | spd max shot max  f>p";
    inline std::string Summary(const State& S) {
        Stats x = Compute(S);
        char b[256];
        snprintf(b, sizeof(b), "%-15s %5d %5d %5d %5.0f%% %6d %4d | %5d %5d %6d %6d %6d %4d | %7.0f %8.0f %4d",
                 S.cur.name.substr(0, 15).c_str(), x.presses, x.shots, x.hits, HitRate(x), x.nofire, x.air,
                 x.reasons[ShotLog::ROcclusion], x.reasons[ShotLog::RMoved], x.reasons[ShotLog::RRecoil],
                 x.reasons[ShotLog::RSpread], x.reasons[ShotLog::RResolver], x.reasons[ShotLog::RUnknown], x.spMax, x.afterMax, x.ttpMed);
        return b;
    }

    // The active movement conditions, for the overlay's case line.
    inline std::string CondText(const State& S) {
        std::string o;
        auto add = [&](const std::string& s) { if (!o.empty()) o += "  \xC2\xB7  "; o += s; };
        if (g_condKeys) {
            std::string k;
            for (int i : { 0, 1, 2, 3, 8, 9, 11, 13, 14, 15 })   // w s a d jump duck walk attack attack2 use
                if (g_condKeys & kKeys[i].bit) { if (!k.empty()) k += "+"; k += kKeys[i].name; }
            add("move " + (k.empty() ? std::string("keys") : k));
        }
        if (g_condCrouch) add("crouch");
        if (g_condWalk)   add("walk");
        if (g_condBhop)   add("bhop");
        if (g_condJumpEvery) add("jump/" + std::to_string(g_condJumpEvery) + "t");
        if (g_condStrafe) add("strafe " + std::to_string(g_condStrafe) + "t");
        if (g_condCircle) add("circle");
        if (S.botMoves)   add("bot walks");
        if (S.mimic)      add("bot mimics");
        if (o.empty()) o = "standing";
        return o;
    }

    // The case's prediction / server truth line ("" when nothing was predicted).
    inline std::string TruthSummary(const State& S) {
        Stats x = Compute(S);
        if (!x.predN && !x.truthN) return {};
        char b[400];
        int o = snprintf(b, sizeof(b), "  %-13s agree %d/%d  truth %d (missing %d)  seed %d/%d  inacc_err %.4f  lc head %.2f/%.2f pos %.2f ang %.2f  shootpos %d  fallback %d  tp %d/%d  miss:",
                         "", x.agree, x.predN, x.truthN, x.truthMissing, x.seedMatch, x.seedN, x.inaccErrMax,
                         x.lcHeadMax, x.lcHeadP95, x.lcPosMax, x.lcAngMax, x.shootErrN, x.lcFallbackN,
                         (int)(Ragebot::g_tpHeld - S.cur.tpHeld0), x.tpPresses);
        for (int k = 1; k < ShotLog::TCount && o > 0 && o < (int)sizeof(b) - 24; ++k)
            if (x.tclass[k]) o += snprintf(b + o, sizeof(b) - o, " %s %d", ShotLog::kTClassNames[k], x.tclass[k]);
        return b;
    }

    inline void CloseCase(Run& r, State& S) {
        if (S.cur.idx < 0 && S.cur.presses.empty() && S.cur.logStart >= ShotLog::g_count) return;   // nothing in the implicit case
        std::string line = Summary(S);
        S.table.push_back(line);
        r.Out("%s", line.c_str());
        std::string t = TruthSummary(S);
        if (!t.empty()) { S.table.push_back(t); r.Out("%s", t.c_str()); }
    }
    inline void StartCase(Run& r, State& S, const std::string& name, const std::string& desc) {
        CloseCase(r, S);
        S.cur = CaseRun{};
        S.cur.name = name; S.cur.desc = desc;
        S.cur.idx = S.nextCase++;
        S.cur.logStart = ShotLog::g_count;
        S.cur.tpHeld0 = Ragebot::g_tpHeld; S.cur.seedHeld0 = Ragebot::g_seedHeld;
        S.foundTick = -1; S.needAfter = false;
        ShotLog::g_tag = S.cur.idx;
        int want = S.cur.idx < (int)S.caseWant.size() ? S.caseWant[S.cur.idx] : 0;
        TestOverlay::SetCase(S.cur.idx, S.prog.cases, name.c_str(), desc.c_str(), CondText(S).c_str(), want, S.cur.logStart);
        r.Out("---- case %d/%d %s%s%s", S.cur.idx + 1, S.prog.cases, name.c_str(), desc.empty() ? "" : ": ", desc.c_str());
    }
    inline void RefreshCase(State& S) {   // the overlay's condition text after it changed
        if (S.cur.idx < 0) return;
        int want = S.cur.idx < (int)S.caseWant.size() ? S.caseWant[S.cur.idx] : 0;
        TestOverlay::SetCase(S.cur.idx, S.prog.cases, S.cur.name.c_str(), S.cur.desc.c_str(), CondText(S).c_str(), want, S.cur.logStart);
    }

    // Once per tick, before the step: the case's samples, circle facing, leash.
    inline void Sample(Run& r, State& S) {
        if (r.tick == S.lastTick) return;
        S.lastTick = r.tick;
        ++S.cur.ticks;
        if (!r.local || !IsAlive(r.local)) return;
        float sp = Speed2D(Velocity(r.local));
        if (S.needAfter) { if (!S.cur.presses.empty()) S.cur.presses.back().after = sp; S.needAfter = false; }
        if (g_cfg.rage_enabled) {
            ++S.cur.rageTicks;
            if (Ragebot::g_target) { ++S.cur.targetTicks; if (S.foundTick < 0) S.foundTick = r.tick; }
        } else S.foundTick = -1;
        if (Ragebot::g_pressNow) {
            S.cur.presses.push_back({ sp, -1.f, !Grounded(r.local), S.foundTick >= 0 ? r.tick - S.foundTick : -1 });
            S.needAfter = true;
            S.foundTick = -1;                     // the next press counts from the target found again
        }
        Vector3 o = GetAbsOrigin(r.local);
        if (g_condCircle && (r.tick % 4) == 0) {  // strafing left around the bot, facing it
            uintptr_t pawn = 0;
            if (EnemySlot(r.local, pawn)) {
                Vector3 d = GetAbsOrigin(pawn) - o;
                Console::ExecF("setang 0 %.1f 0", atan2f(d.y, d.x) * 57.29578f);
            }
        }
        bool moving = g_condKeys || g_condStrafe || g_condCircle || g_condBhop || g_condJumpEvery;
        ULONGLONG now = GetTickCount64();
        if (moving && S.haveSpot && S.leash > 0.f && Dist2D(o, Vector3(S.rs.spot.x, S.rs.spot.y, 0.f)) > S.leash && now - S.lastLeash > 1000) {
            S.lastLeash = now;
            Console::ExecF("setpos %.1f %.1f %.1f", S.rs.spot.x, S.rs.spot.y, S.rs.spot.z);
            Log::Info("[test] leash: %.0f units from the spot, put back", Dist2D(o, Vector3(S.rs.spot.x, S.rs.spot.y, 0.f)));
        }
    }

    inline void ResetForRestart(State& S) {
        S.cur = CaseRun{};
        S.cur.logStart = ShotLog::g_count;
        S.nextCase = 0; S.table.clear();
        S.placed = S.botMoves = S.mimic = S.spotKicked = false;
        S.settleFrom = -1;
        S.lastTick = S.foundTick = -1; S.needAfter = false;
        CondReset();
        Hold(0);
    }

    inline bool OnOff(const std::string& s) { return s == "on"; }

    // A standing bot (bot_stop 1) is still the tick after setpos_player: settled once its
    // origin has stayed within 0.5 u for kSettleTicks ticks (steps run once per tick).
    inline bool Settled(Run& r, State& S, uintptr_t pawn) {
        Vector3 o = GetAbsOrigin(pawn);
        if (S.settleFrom < 0 || r.tick < S.settleFrom || (o - S.settlePos).Length() > 0.5f) {
            S.settleFrom = r.tick; S.settlePos = o;
            return false;
        }
        S.settlePos = o;
        return r.tick - S.settleFrom >= kSettleTicks;
    }

    // ---- the verbs ----
    inline Res Exec(Run& r, State& S, const Instr& in) {
        const auto& a = in.a;
        size_t n = a.size() - 1;
        ULONGLONG now = GetTickCount64();
        double d = 0.0;
        int iv = 0;
        switch (in.v) {
        case VMap:
            if (r.First()) { r.Cmd("map %s", a[1].c_str()); S.mapAt = now; return Wait; }
            if (now - S.mapAt < 8000 || !r.local || !IsAlive(r.local)) return Wait;
            S.mapAt = 0;
            return Next;

        case VSpot: {
            Spot& sp = S.rs.spot;
            if (r.First()) {
                if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
                if (a[1] == "here") {
                    Vector3 o = GetAbsOrigin(r.local);
                    sp = { o.x, o.y, o.z, ViewAngles(r.client).y };
                    S.haveSpot = true;
                    r.Out("spot here (%.0f %.0f %.0f) yaw %.0f", o.x, o.y, o.z, sp.yaw);
                    return Next;
                }
                if (a[1] == "nuke") sp = kNukeSpot;
                else { double v[4]; for (int k = 0; k < 4; ++k) Num(a[k + 1], v[k]); sp = { (float)v[0], (float)v[1], (float)v[2], (float)v[3] }; }
                S.haveSpot = true;
                S.spotKicked = false;                    // bots stay unless they block the line of sight (below)
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", sp.x, sp.y, sp.z, sp.yaw);
                return Wait;
            }
            if (S.mapAt) {
                // the map we asked for: CreateMove pauses while it loads; then the script again
                if (now - S.mapAt < 8000 || !r.local || !IsAlive(r.local)) return Wait;
                S.mapAt = 0;
                ResetForRestart(S);
                r.Out("map loaded: the script starts again");
                r.Goto(0);
                return Wait;
            }
            if (r.StepMs() < 400) return Wait;
            Vector3 o = GetAbsOrigin(r.local);
            bool at = Dist2D(o, Vector3(sp.x, sp.y, 0.f)) < 24.f;
            if (!at && r.StepMs() < 2000 && (r.tick % 16) == 0)
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", sp.x, sp.y, sp.z, sp.yaw);
            if (a[1] != "nuke") {
                if (at) { r.Out("spot (%.0f %.0f %.0f) yaw %.0f", o.x, o.y, o.z, sp.yaw); return Next; }
                return r.StepMs() > 3000 ? r.Failf("not on the spot (%.0f %.0f) after 3 s", sp.x, sp.y) : Wait;
            }
            if (!Trace::Ok()) return r.Failf("engine trace unavailable");
            float need = S.prog.need;
            Vector3 eye = EyePos(r.local), low = o; low.z += 40.f;
            float free = FreeDist(r.local, eye, sp.yaw, need + 64.f), freeLow = FreeDist(r.local, low, sp.yaw, need + 64.f);
            if (at && free >= need + 32.f && freeLow >= need + 32.f) {
                r.Out("spot (%.0f %.0f %.0f) yaw %.0f: clear for %.0f units", o.x, o.y, o.z, sp.yaw, free);
                return Next;
            }
            if (at && !S.spotKicked) {
                // blocked: a bot may stand in the way; kick them and look again
                S.spotKicked = true;
                r.Cmd("bot_kick; bot_quota 0");
                r.Out("spot: line of sight %.0f / %.0f of %.0f units: bots kicked, checking again", free, freeLow, need);
                return Wait;
            }
            if (r.StepMs() < 2000) return Wait;
            if (!S.mapTried) {
                S.mapTried = true;
                r.Out("spot not usable here (at=%d free=%.0f low=%.0f): loading de_nuke", at, free, freeLow);
                r.Cmd("map de_nuke");
                S.mapAt = now;
                return Wait;
            }
            return r.Failf("spot (%.0f %.0f) yaw %.0f not usable: at=%d, clear %.0f / %.0f of %.0f units", sp.x, sp.y, sp.yaw, at, free, freeLow, need);
        }

        case VSetup:
            if (!Console::Ok()) return r.Failf("console commands unavailable (see the [console] line at injection)");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first (offline with bots)");
            if (!Trace::Ok()) return r.Failf("engine trace unavailable");
            // the rage scenarios' server (PushRageSetup): no damage that kills, endless warmup, still bots.
            // Bots already there stay ("bots N" kicks only a wrong count / team).
            r.Cmd("sv_cheats 1; engine_no_focus_sleep 0; mp_ignore_round_win_conditions 1; mp_respawn_on_death_t 1; "
                  "mp_respawn_on_death_ct 1; mp_autoteambalance 0; mp_limitteams 0; bot_dont_shoot 1; bot_stop 1; "
                  "sv_infinite_ammo 1; mp_freezetime 0; mp_respawn_immunitytime 0");
            r.Cmd("mp_warmup_pausetimer 1; mp_warmup_start");
            r.Cmd("mp_damage_scale_ct_head 0.05; mp_damage_scale_t_head 0.05; mp_damage_scale_ct_body 0.02; mp_damage_scale_t_body 0.02");
            ShotLog::Reset();
            ShotLog::g_enabled = true;
            ShotLog::g_noSpread = false;
            S.cur.logStart = 0;
            if (!S.setupDone) {
                S.setupDone = true;
                r.cleanup.push_back("host_timescale 1");
                r.cleanup.push_back("weapon_accuracy_nospread 0");
                r.cleanup.push_back("mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1");
            }
            r.Out("setup: aimpunch %s, hit counter %s", AimPunch::Ok() ? "ok" : "OFF", ShotLog::HitCounter(r.local) >= 0 ? "ok" : "OFF (health fallback)");
            return Next;

        case VCmd: {
            r.Cmd("%s", in.tail1.c_str());
            // the exact prediction needs to know about no-spread (ShotLog::g_noSpread)
            size_t p = in.tail1.find("weapon_accuracy_nospread");
            if (p != std::string::npos) {
                const char* q = in.tail1.c_str() + p + 24;
                while (*q == ' ' || *q == '\t' || *q == '"') ++q;
                ShotLog::g_noSpread = atoi(q) != 0;
            }
            return Next;
        }

        case VSet: {
            std::string err, v;
            if (!CfgSet(g_cfg, a[1].c_str(), in.tail2.c_str(), err)) return r.Failf("set: %s", err.c_str());
            CfgGet(g_cfg, a[1].c_str(), v);
            r.Out("set %s = %s", a[1].c_str(), v.c_str());
            return Next;
        }

        case VBots: {
            Int(a[1], iv, 1, 10);
            if (!r.local) return r.Failf("no local player");
            int team = Read<uint8_t>(r.local + EO::m_iTeamNum), alive = 0;
            if (r.First()) {
                // already right (the exact count of enemies, no team mates): keep them, no kick
                int enemies = 0, friends = 0;
                for (int i = 1; i <= 64; ++i) {
                    uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                    if (!p || p == r.local) continue;
                    if (Read<uint8_t>(p + EO::m_iTeamNum) != team) ++enemies; else ++friends;
                }
                if (enemies == iv && !friends) {
                    uintptr_t pawn = 0;
                    S.rs.botSlot = EnemySlot(r.local, pawn);
                    if (S.rs.botSlot) { r.Out("%d enemy bot(s) already there (kept), the first in slot %d", enemies, S.rs.botSlot); return Next; }
                }
                r.Cmd("bot_kick; bot_quota 0"); S.rs.lastAdd = 0; return Wait;
            }
            if (r.StepMs() < 600) return Wait;
            for (int i = 1; i <= 64; ++i) {
                uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                if (p && p != r.local && Read<uint8_t>(p + EO::m_iTeamNum) != team && IsAlive(p)) ++alive;
            }
            if (alive < iv) {
                if (now - S.rs.lastAdd > 1500) { S.rs.lastAdd = now; r.Cmd(team == 2 ? "bot_add_ct" : "bot_add_t"); }
                return Wait;
            }
            uintptr_t pawn = 0;
            S.rs.botSlot = EnemySlot(r.local, pawn);
            r.Out("%d enemy bot(s), the first in slot %d", alive, S.rs.botSlot);
            return Next;
        }

        case VBotMove:
            S.botMoves = OnOff(a[1]);
            // bot_stop 0 alone: the bot stands aiming at us; ignoring players it walks its route
            r.Cmd(S.botMoves ? "bot_ignore_players 1; bot_stop 0" : "bot_stop 1; bot_ignore_players 0");
            if (S.botMoves && !S.botMoveClean) { S.botMoveClean = true; r.cleanup.push_back("bot_stop 1; bot_ignore_players 0"); }
            RefreshCase(S);
            return Next;

        case VPlace: {
            RageState& st = S.rs;
            if (r.First()) {
                if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player");
                if (!S.haveSpot) {
                    Vector3 o = GetAbsOrigin(r.local);
                    st.spot = { o.x, o.y, o.z, ViewAngles(r.client).y };
                    S.haveSpot = true;
                }
                double dist = 0.0, side = 0.0;
                Num(a[2], dist);
                if (n >= 3 && a[3] != "now") Num(a[3], side);
                const float kDeg = 0.017453292f;
                float c = cosf(st.spot.yaw * kDeg), s = sinf(st.spot.yaw * kDeg);
                // forward (c, s), right (s, -c)
                st.target = Vector3(st.spot.x + c * (float)dist + s * (float)side, st.spot.y + s * (float)dist - c * (float)side, 0.f);
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st.spot.x, st.spot.y, st.spot.z, st.spot.yaw);
                st.placeTries = 0; st.stillSince = 0; S.settleFrom = -1;
                if (st.idxMode < 0) st.idxMode = 0;
                uintptr_t pawn = 0;
                int slot = EnemySlot(r.local, pawn);
                if (slot) st.botSlot = slot;
                if (!st.botSlot) return r.Failf("place bot: no enemy bot (\"bots 1\" first)");
                PlaceBot(r, st, st.botSlot);
                return Wait;
            }
            uintptr_t pawn = 0;
            int slot = EnemySlot(r.local, pawn);
            if (!slot) { st.stillSince = 0; return Wait; }      // dead: respawns (mp_respawn_on_death)
            st.botSlot = slot;
            if (Dist2D(GetAbsOrigin(pawn), st.target) > 32.f) {
                st.stillSince = 0;
                if (now - st.lastPlace > 700) {
                    if (st.placeTries >= 2 && st.placeTries % 2 == 0) st.idxMode ^= 1;   // setpos_player's index (Scenarios.hpp)
                    PlaceBot(r, st, slot);
                }
                return Wait;
            }
            if (!st.stillSince) st.stillSince = now;
            if (a.back() == "now") { S.placed = true; return Next; }   // teleport tests: fire while it lands
            if (S.botMoves) { if (now - st.stillSince < 600) return Wait; }
            else {
                // bot_stop 1: kSettleTicks ticks still at the place (was 600 ms)
                if (!Settled(r, S, pawn)) return Wait;
            }
            S.placed = true;
            return Next;
        }

        case VWeapon: {
            const Gun* g = FindGun(a[1]);
            if (!r.local) return r.Failf("no local player");
            std::string item = std::string("weapon_") + g->name;
            return SelectWeapon(r, item.c_str(), g->def, S.gave);
        }

        case VHold: {
            if (r.First()) {
                uint64_t b; float f, l;
                ParseKeys(a[1], b, f, l);
                Hold(b, (b & UserCmd::kMoveKeys) != 0, f, l);
                return Wait;
            }
            Num(a[2], d);
            if (r.StepMs() < (ULONGLONG)(d * 1000.0)) return Wait;
            Hold(0);
            return Next;
        }

        case VMove: {
            if (a[1] == "off") { g_condKeys = 0; g_condFwd = g_condLeft = 0.f; RefreshCase(S); return Next; }
            if (r.First()) {
                uint64_t b; float f, l;
                ParseKeys(a[1], b, f, l);
                g_condKeys = b; g_condFwd = f; g_condLeft = l;
                RefreshCase(S);
                if (n == 1) return Next;
                return Wait;
            }
            Num(a[2], d);
            if (r.StepMs() < (ULONGLONG)(d * 1000.0)) return Wait;
            g_condKeys = 0; g_condFwd = g_condLeft = 0.f;
            RefreshCase(S);
            return Next;
        }

        case VCrouch: g_condCrouch = OnOff(a[1]); RefreshCase(S); return Next;
        case VWalk:   g_condWalk = OnOff(a[1]);   RefreshCase(S); return Next;
        case VBhop:
            g_condBhop = OnOff(a[1]);
            g_cfg.bhop_enabled = g_condBhop;          // Movement's bhop, its key "held" (g_testHold)
            Movement::g_testHold = g_condBhop;
            RefreshCase(S);
            return Next;

        case VJump:
            if (n == 0) { g_condJumpReq = true; return Next; }
            if (a[1] == "off") g_condJumpEvery = 0;
            else { g_condJumpEvery = 48; if (n == 2) Int(a[2], g_condJumpEvery, 4, 1000); g_condJumpT0 = -1; }
            RefreshCase(S);
            return Next;

        case VStrafe:
        case VCircle: {
            bool strafe = in.v == VStrafe;
            auto set = [&](bool on) {
                if (strafe) {
                    int per = 32;
                    if (on && n == 2) Int(a[2], per, 1, 1000);
                    g_condStrafe = on ? per : 0; g_condStrafeT0 = -1;
                } else g_condCircle = on;
                RefreshCase(S);
            };
            if (a[1] == "on" || a[1] == "off") { set(a[1] == "on"); return Next; }
            if (r.First()) { set(true); return Wait; }
            Num(a[1], d);
            if (r.StepMs() < (ULONGLONG)(d * 1000.0)) return Wait;
            set(false);
            return Next;
        }

        case VLeash:
            Num(a[1], d);
            S.leash = (float)d;
            return Next;

        case VWait:
            if (a[1] == "still") {
                if (!r.local) return Wait;
                bool still = Grounded(r.local) && Speed2D(Velocity(r.local)) < 1.f;
                if (r.First() || !still) { S.stillSince = still ? now : 0; return Wait; }
                if (!S.stillSince) S.stillSince = now;
                return now - S.stillSince >= 300 ? Next : Wait;
            }
            if (a[1].back() == 't') {
                if (r.First()) Int(a[1].substr(0, a[1].size() - 1), S.counter, 1, 64 * 600);
                return --S.counter <= 0 ? Next : Wait;
            }
            Num(a[1], d);
            return r.StepMs() >= (ULONGLONG)(d * 1000.0) ? Next : Wait;

        case VFire: {
            Int(a[1], iv, 1, 500);
            int want = iv;
            RageState& st = S.rs;
            if (r.First()) {
                if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player");
                ShotLog::g_enabled = true;
                ShotLog::g_tag = S.cur.idx >= 0 ? S.cur.idx : 0;
                S.fireStart = ShotLog::g_count;
                st.stillSince = now - 1000;            // "place" waited for it already
                {   // "place" waited for it already: settled where it stands now
                    uintptr_t bp = 0;
                    if (EnemySlot(r.local, bp)) { S.settlePos = GetAbsOrigin(bp); S.settleFrom = r.tick - kSettleTicks; }
                    else S.settleFrom = -1;
                }
                S.lostTicks = S.standTicks = 0; S.haveBot = false;
                RefreshCase(S);
                g_cfg.rage_enabled = true;
                return Wait;
            }
            if (ShotLog::g_count >= ShotLog::kMax) return r.Failf("ShotLog full (%d presses since setup): use fewer shots or another setup", ShotLog::kMax);
            int fired = 0, pending = 0;
            for (int i = S.fireStart; i < ShotLog::g_count; ++i) {
                const ShotLog::Shot& s = ShotLog::g_shots[i];
                if (s.state == ShotLog::Pending) ++pending; else if (s.state != ShotLog::NoFire) ++fired;
            }
            bool press = Ragebot::g_pressNow;         // never off on a press tick: the tick's later calls would release it
            // an explicit timeout ends the step without failing the run (expect shots >= N checks it)
            if (n == 2 && !press && !pending && Num(a[2], d) && r.StepMs() > (ULONGLONG)(d * 1000.0)) {
                g_cfg.rage_enabled = false;
                r.Out("fire: timed out after %.0f s with %d/%d shots (%s)", d, fired, want, CondText(S).c_str());
                return Next;
            }
            uintptr_t pawn = 0;
            int slot = r.local ? EnemySlot(r.local, pawn) : 0;
            bool more = fired + pending < want;
            if (S.botMoves) {
                // a walking bot (rage_moving): shoot while it walks, put it back in front when lost
                if (slot) {
                    Vector3 o = GetAbsOrigin(pawn);
                    if (S.haveBot) S.botSpeed = Dist2D(o, S.botPrev) * 64.f;
                    if (S.botSpeed > 400.f) S.botSpeed = -1.f;
                    S.botPrev = o; S.haveBot = true;
                } else S.haveBot = false;
                S.lostTicks = Ragebot::g_target ? 0 : S.lostTicks + 1;
                bool walking = slot && S.botSpeed > 20.f;
                S.standTicks = walking ? 0 : S.standTicks + 1;
                if (S.placed && slot && now - st.lastPlace > 1500) {
                    bool tooFar = Dist2D(GetAbsOrigin(pawn), GetAbsOrigin(r.local)) > 1400.f;
                    if (S.standTicks > 192 || S.lostTicks > 40 || tooFar) { PlaceBot(r, st, slot); S.standTicks = S.lostTicks = 0; }
                }
                g_cfg.rage_enabled = (more && walking) || press;
            } else if (S.placed) {
                // the bot died / respawned elsewhere: stop, put it back, let it settle, go on
                bool there = slot && Dist2D(GetAbsOrigin(pawn), st.target) < 32.f;
                if (!there && more) {
                    if (!press) g_cfg.rage_enabled = false;
                    st.stillSince = 0; S.settleFrom = -1;
                    if (slot && now - st.lastPlace > 700) PlaceBot(r, st, slot);
                    return Wait;
                }
                // back at its place: kSettleTicks still ticks (was 500 ms)
                if (!Settled(r, S, pawn) && more) { if (!press) g_cfg.rage_enabled = false; return Wait; }
                g_cfg.rage_enabled = more || press;
            } else g_cfg.rage_enabled = more || press;
            if (fired < want || pending) return Wait;
            g_cfg.rage_enabled = false;
            int hits = 0;
            for (int i = S.fireStart; i < ShotLog::g_count; ++i) if (ShotLog::g_shots[i].state == ShotLog::Hit) ++hits;
            r.Out("fire: %d/%d hits (%s)", hits, fired, CondText(S).c_str());
            return Next;
        }

        case VCase:
            StartCase(r, S, a[1], in.tail2);
            return Next;

        case VExpect: {
            double v = 0.0, x = 0.0;
            Num(a[3], x);
            if (!Metric(S, r, a[1], v)) return r.Failf("metric %s unavailable", a[1].c_str());
            r.AddCheck(Compare(v, a[2], x), "%s: %s = %g (%s %g) [line %d]", S.cur.name.c_str(), a[1].c_str(), v, a[2].c_str(), x, in.line);
            return Next;
        }

        case VExpectBinom: {
            double p = 0.0, alpha = 0.001;
            Num(a[2], p);
            if (p > 1.0) p /= 100.0;
            if (n == 3) Num(a[3], alpha);
            Stats x = Compute(S);
            int k = BinomFloor(x.shots, p, alpha);
            r.AddCheck(x.hits >= k, "%s: hits %d/%d (>= %d: binomial floor at p %.2f, alpha %g) [line %d]",
                       S.cur.name.c_str(), x.hits, x.shots, k, p, alpha, in.line);
            return Next;
        }

        case VPrint:
            r.Out("%s", in.tail1.c_str());
            return Next;

        case VTruth:
            if (a[1] == "off") {
                ServerLog::Disable();
                r.Cmd("weapon_accuracy_logging 0; sv_csgo_shoot_assert_lagcompensation_error 0; cl_lagcompensation_test_auto_target 0");
                r.Out("truth off");
                return Next;
            }
            if (r.First()) {
                // the server's per-shot lines (resolver/NOTES.txt sec. 1a), then the listener + echo probe
                r.Cmd("weapon_accuracy_logging 1; log_verbosity Shooting detailed; sv_csgo_shoot_assert_lagcompensation_error 1; "
                      "sv_csgo_shoot_lagcompensation_max_error 0; cl_lagcompensation_test_auto_target 1; "
                      "cl_lagcompensation_test_target -1; mp_respawn_immunitytime 0");
                if (!S.truthClean) {
                    S.truthClean = true;
                    r.cleanup.push_back("weapon_accuracy_logging 0; sv_csgo_shoot_assert_lagcompensation_error 0; "
                                        "sv_csgo_shoot_lagcompensation_max_error 1; cl_lagcompensation_test_auto_target 0; "
                                        "log_verbosity Shooting default");
                }
                if (!ServerLog::Enable()) return r.Failf("server truth unavailable: %s", ServerLog::Why());
                return Wait;
            }
            if (ServerLog::Get() == ServerLog::Failed) return r.Failf("server truth unavailable: %s", ServerLog::Why());
            if (!ServerLog::IsLive()) return Wait;
            r.Out("truth on: listener live (%ld lines so far, %ld dropped)", ServerLog::g_lines, ServerLog::Drops());
            return Next;

        case VMimic:
            if (a[1] == "off") {
                r.Cmd("bot_mimic 0; bot_mimic_yaw_offset 0");
                S.mimic = false;
                RefreshCase(S);
                return Next;
            }
            // the bot copies our commands (angles + yaw offset, movement, buttons): knives only,
            // so the copied attack does not shoot (resolver/NOTES.txt sec. 3b)
            r.Cmd("bot_knives_only 1; bot_mimic 1; bot_mimic_yaw_offset %s", a[2].c_str());
            if (!S.mimicClean) { S.mimicClean = true; r.cleanup.push_back("bot_mimic 0; bot_mimic_yaw_offset 0; bot_knives_only 0"); }
            S.mimic = true;
            RefreshCase(S);
            return Next;

        case VExpectAgree: {
            Int(a[1], iv, 0, 10000);
            Stats x = Compute(S);
            int dis = x.predN - x.agree;
            r.AddCheck(x.predN > 0 && dis <= iv, "%s: predicted == server on %d/%d shots (disagree %d <= %d) [line %d]",
                       S.cur.name.c_str(), x.agree, x.predN, dis, iv, in.line);
            return Next;
        }

        default:
            return r.Failf("verb %d not implemented", (int)in.v);
        }
    }

    // Step timeout per instruction (ms, 0 = none).
    inline DWORD TimeoutOf(const Instr& in) {
        double d = 0.0;
        int iv = 0;
        size_t n = in.a.size() - 1;
        switch (in.v) {
        case VMap: case VSpot: return 90000;
        case VSetup:  return 3000;
        case VTruth:  return 5000;      // the probe: 64 ticks + console latency
        case VBots:   Int(in.a[1], iv, 1, 10); return 10000 + 3000 * iv;
        case VPlace:  return 8000;
        case VWeapon: return 5000;
        case VHold:   Num(in.a[2], d); return (DWORD)(d * 1000.0) + 5000;
        case VMove:   if (n == 2) { Num(in.a[2], d); return (DWORD)(d * 1000.0) + 5000; } return 1000;
        case VStrafe: case VCircle: if (Num(in.a[1], d)) return (DWORD)(d * 1000.0) + 5000; return 1000;
        case VWait:
            if (in.a[1] == "still") { if (n == 2) { Num(in.a[2], d); return (DWORD)(d * 1000.0); } return 5000; }
            if (in.a[1].back() == 't') { Int(in.a[1].substr(0, in.a[1].size() - 1), iv, 1, 64 * 600); return (DWORD)iv * 40 + 5000; }
            Num(in.a[1], d); return (DWORD)(d * 1000.0) + 5000;
        case VFire:
            if (n == 2) { Num(in.a[2], d); return (DWORD)(d * 1000.0) + 10000; }   // the verb ends it itself (no fail)
            Int(in.a[1], iv, 1, 500); return (DWORD)iv * 2000 + 20000;
        default: return 2000;
        }
    }

    // run.txt "<name>.txt" (or a name no C++ scenario has): %APPDATA%\MollySDK\tests\scripts\<name>.txt.
    inline int Build(Run& r) {
        std::string name = r.scenario;
        if (name.size() <= 4 || _stricmp(name.c_str() + name.size() - 4, ".txt")) name += ".txt";
        if (name.find_first_of("\\/:") != std::string::npos || name.find("..") != std::string::npos) {
            r.failMsg = "script \"" + name + "\": give a file name only (it is read from " + Dir("scripts") + ")";
            return -1;
        }
        std::string dir = Dir("scripts");
        if (dir.empty()) return 0;
        std::string path = dir + "\\" + name;
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "rb") || !f) return 0;
        std::string text;
        char buf[4096]; size_t got;
        while ((got = fread(buf, 1, sizeof(buf), f)) > 0 && text.size() <= kMaxFile) text.append(buf, got);
        fclose(f);

        auto S = std::make_shared<State>();
        S->file = name;
        std::string err;
        SetCheck check = [](const std::string& field, const std::string& value, std::string& e) {
            Config c = g_cfg;
            return CfgSet(c, field.c_str(), value.c_str(), e);
        };
        if (!Parse(text, r.params, check, S->prog, err)) { r.failMsg = "script " + name + ", " + err; return -1; }
        for (auto& c : S->prog.cleanup) r.cleanup.push_back(c);
        for (const Instr& in : S->prog.code) {
            if (in.v == VCase) S->caseWant.push_back(0);
            else if (in.v == VFire && !S->caseWant.empty()) { int k = 0; Int(in.a[1], k, 1, 500); S->caseWant.back() += k; }
        }

        r.steps.push_back({ "start", [S](Run& r) -> Res {
            TestConfig(r);                     // the scenarios' starting config, then cfg.<field>= from the request
            S->cur.logStart = ShotLog::g_count;
            S->lastTick = r.tick;
            r.Out("script %s: %zu instructions, %d case(s)", S->file.c_str(), S->prog.code.size(), S->prog.cases);
            return Next;
        }, 1000 });
        for (size_t k = 0; k < S->prog.code.size(); ++k) {
            const Instr& in = S->prog.code[k];
            char nm[40];
            snprintf(nm, sizeof(nm), "%s", in.text.c_str());
            S->names.push_back(nm);
            r.steps.push_back({ S->names.back().c_str(), [S, k](Run& r) -> Res {
                Sample(r, *S);
                return Exec(r, *S, S->prog.code[k]);
            }, TimeoutOf(in) });
        }
        r.steps.push_back({ "end", [S](Run& r) -> Res {
            g_cfg.rage_enabled = false;
            CloseCase(r, *S);
            if (!S->table.empty()) {
                r.Out("%s", kTableHead);
                for (auto& l : S->table) r.Out("%s", l.c_str());
                r.Out("(press = ragebot presses, shots = fired and resolved, air = presses in the air, spd max = speed at a press, "
                      "shot max = speed the tick after, f>p = ticks from target found to the press, median)");
            }
            return Next;
        }, 1000 });
        return 1;
    }
}

    inline int BuildScript(Run& r) { return Script::Build(r); }
}
