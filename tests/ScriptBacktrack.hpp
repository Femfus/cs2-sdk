#pragma once
#include <string>
#include <cstdio>
#include <cmath>
#include "../features/Records.hpp"
#include "../features/ShotLog.hpp"
#include "../engine/ServerLog.hpp"

// Backtrack metrics for the test scripts (tests/scripts/rage_backtrack.txt; features/Records.hpp).
// Kept out of tests/Script.hpp (its metric chains are at MSVC's nesting limit, C1061): Script.hpp
// calls Bt::CaseStart at every case start, Bt::Metric first in Metric, Bt::Summary per case.
// Templates on the script State so this header needs nothing from Script.hpp.
//
// Per case (the case's ShotLog presses, paired with Records' shot ring by press tick):
//   bt_on            rage_backtrack now (1 / 0)
//   bt_presses       presses at an older record (age > 0); bt_live_presses the rest
//   bt_shots / bt_hits / bt_misses / bt_hitrate   of those presses that fired (server hit counter)
//   bt_age_min / bt_age_max / bt_age_avg          ticks behind the live record, over bt presses
//   bt_nolive        record looks with no visible live point (nothing / only a wallbang) since the case start
//   bt_picks         decisions that went to a record (Ragebot::BacktrackPick) since the case start
//   bt_applied / bt_apply_fail   presses whose attack history entry got / did not get the record's timing
//   bt_check_moved   presses whose lag-comp check fields (truth on) were moved to the record
//   bt_teleports     record histories thrown away for a jump since the case start
//   bt_still         record looks that skipped records of a target standing where it is now (Records::Still)
//   bt_evals / bt_traces   records looked at / traces spent on them since the case start
//   bt_age_seen      oldest usable record seen at a decision since the case start (ticks)
//   bt_records       records held now for the first enemy bot
// Server truth (truth on; ShotLog's server record of the shot):
//   bt_truth_n       bt shots with a server record
//   bt_lc_head_max / bt_lc_pos_max   the server's lag-compensated head / origin vs the record
//                    (the moved check fields): ~0 = the server rewound to the record. A shot
//                    with no "Head pos diff" line counts 0 (the line comes only on a difference)
//   bt_lc_fallback   bt shots the server lag-compensated by target time / clamped to sv_maxunlag
//                    instead of the history entry (ServerLog LcTarget / LcClamped)
//   live_lc_head_max the same head check over the live presses (baseline)
namespace Tests { namespace Script { namespace Bt {

    struct Base { long noLive = 0, picks = 0, applied = 0, applyFail = 0, teleports = 0, checkMoved = 0, evals = 0, traces = 0, still = 0; };
    inline Base g_base{};

    inline void CaseStart() {
        g_base.noLive = Records::g_noLive; g_base.picks = Records::g_picks; g_base.applied = Records::g_applied; g_base.applyFail = Records::g_applyFail;
        g_base.teleports = Records::g_teleports; g_base.checkMoved = Records::g_checkMoved;
        g_base.evals = Records::g_evals; g_base.traces = Records::g_btTraces; g_base.still = Records::g_stillSkips;
        Records::g_ageMaxSeen = 0;
    }

    struct Stats {
        int presses = 0, btP = 0, liveP = 0, btShots = 0, btHits = 0, btMiss = 0;
        int ageMin = 0, ageMax = 0; double ageSum = 0.0;
        int truthN = 0, fallback = 0; float headMax = 0.f, posMax = 0.f;
        int liveTruthN = 0; float liveHeadMax = 0.f;
    };

    template<class St> Stats BtCompute(const St& S) {
        Stats x;
        int count = ShotLog::g_count, start = S.cur.logStart <= count ? S.cur.logStart : count;
        for (int i = start; i < count && i < ShotLog::kMax; ++i) {
            const ShotLog::Shot& s = ShotLog::g_shots[i];
            ++x.presses;
            const Records::Shot* r = Records::ShotAtTick(s.in.tick);
            int age = r && r->slot == s.in.slot ? r->age : 0;
            bool fired = s.state == ShotLog::Hit || s.state == ShotLog::Miss;
            if (age <= 0) {
                ++x.liveP;
                if (s.truth) { ++x.liveTruthN; float h = s.lc ? s.lcHead : 0.f; if (h > x.liveHeadMax) x.liveHeadMax = h; }
                continue;
            }
            ++x.btP;
            if (x.btP == 1 || age < x.ageMin) x.ageMin = age;
            if (age > x.ageMax) x.ageMax = age;
            x.ageSum += age;
            if (fired) { ++x.btShots; if (s.state == ShotLog::Hit) ++x.btHits; else ++x.btMiss; }
            if (s.truth) {
                ++x.truthN;
                float h = s.lc ? s.lcHead : 0.f, p = s.lc ? s.lcPos : 0.f;
                if (h > x.headMax) x.headMax = h;
                if (p > x.posMax) x.posMax = p;
                if (s.lcMode == ServerLog::LcTarget || s.lcMode == ServerLog::LcClamped) ++x.fallback;
            }
        }
        return x;
    }

    // NaN (no samples): expect fails it as unavailable instead of comparing an unmeasured 0
    inline double None() { return std::nan(""); }

    template<class St> bool Metric(const St& S, uintptr_t local, const std::string& m, double& v) {
        if (m.compare(0, 3, "bt_") != 0 && m != "live_lc_head_max") return false;
        if (m == "bt_on") { v = g_cfg.rage_backtrack ? 1.0 : 0.0; return true; }
        if (m == "bt_nolive") { v = (double)(Records::g_noLive - g_base.noLive); return true; }
        if (m == "bt_picks") { v = (double)(Records::g_picks - g_base.picks); return true; }
        if (m == "bt_applied") { v = (double)(Records::g_applied - g_base.applied); return true; }
        if (m == "bt_apply_fail") { v = (double)(Records::g_applyFail - g_base.applyFail); return true; }
        if (m == "bt_check_moved") { v = (double)(Records::g_checkMoved - g_base.checkMoved); return true; }
        if (m == "bt_teleports") { v = (double)(Records::g_teleports - g_base.teleports); return true; }
        if (m == "bt_evals") { v = (double)(Records::g_evals - g_base.evals); return true; }
        if (m == "bt_still") { v = (double)(Records::g_stillSkips - g_base.still); return true; }
        if (m == "bt_traces") { v = (double)(Records::g_btTraces - g_base.traces); return true; }
        if (m == "bt_age_seen") { v = Records::g_ageMaxSeen; return true; }
        if (m == "bt_records") {
            v = 0.0;
            int team = local ? Read<uint8_t>(local + EO::m_iTeamNum) : 0;
            for (int i = 1; i <= 64; ++i) {
                uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                if (!p || p == local || Read<uint8_t>(p + EO::m_iTeamNum) == team) continue;
                v = Records::Count(i);
                break;
            }
            return true;
        }
        Stats x = Bt::BtCompute(S);
        if (m == "bt_presses") v = x.btP;
        else if (m == "bt_live_presses") v = x.liveP;
        else if (m == "bt_shots") v = x.btShots;
        else if (m == "bt_hits") v = x.btHits;
        else if (m == "bt_misses") v = x.btMiss;
        else if (m == "bt_hitrate") v = x.btShots ? 100.0 * x.btHits / x.btShots : None();
        else if (m == "bt_age_min") v = x.btP ? x.ageMin : None();
        else if (m == "bt_age_max") v = x.btP ? x.ageMax : None();
        else if (m == "bt_age_avg") v = x.btP ? x.ageSum / x.btP : None();
        else if (m == "bt_truth_n") v = x.truthN;
        else if (m == "bt_lc_head_max") v = x.truthN ? x.headMax : None();
        else if (m == "bt_lc_pos_max") v = x.truthN ? x.posMax : None();
        else if (m == "bt_lc_fallback") v = x.truthN ? x.fallback : None();
        else if (m == "live_lc_head_max") v = x.liveTruthN ? x.liveHeadMax : None();
        else return false;
        return true;
    }

    // One line per case ("" when backtrack never came up).
    template<class St> std::string Summary(const St& S) {
        Stats x = Bt::BtCompute(S);
        long picks = Records::g_picks - g_base.picks;
        if (!x.btP && !picks) return {};
        char b[320];
        int o = snprintf(b, sizeof(b), "  %-13s backtrack: %d/%d presses at a record (age %d..%d, avg %.1f t), fired %d hit %d | picks %ld applied %ld fail %ld",
                         "", x.btP, x.presses, x.ageMin, x.ageMax, x.btP ? x.ageSum / x.btP : 0.0, x.btShots, x.btHits,
                         picks, (long)(Records::g_applied - g_base.applied), (long)(Records::g_applyFail - g_base.applyFail));
        if (x.truthN && o > 0 && o < (int)sizeof(b) - 80)
            snprintf(b + o, sizeof(b) - o, " | truth %d: lc_head max %.2f pos max %.2f fallback %d", x.truthN, x.headMax, x.posMax, x.fallback);
        return b;
    }
}}}
