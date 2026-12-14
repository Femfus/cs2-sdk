#pragma once
#include <string>
#include <cmath>
#include <limits>
#include "../features/Ragebot.hpp"
#include "../features/ShotLog.hpp"
#include "../engine/UserCmd.hpp"

// Counter metrics for the test scripts, kept out of tests/Script.hpp (its metric chains are at
// MSVC's nesting limit, C1061), hooked in like tests/ScriptBacktrack.hpp: Script.hpp calls
// Ctr::CaseStart at every case start and Ctr::Metric first in MetricRaw. Templates on the
// script State so this header needs nothing from Script.hpp.
//
// Per case (counters since the case start):
//   ground0_pct      % of the measured jumps (stab tracking) whose landing had no grounded tick
//                    (ground run 0); unavailable with no measured jump
//   jump_cancels     ragebot presses taken back because a jump appeared on a later call (Ragebot::g_jumpCancels)
//   user_strips      ticks the player's own attack was stripped (Ragebot::g_userStrips)
//   seed_tick_diff   presses whose attack player_tick differed from client_tick (the seed's tick; Ragebot::g_seedTickDiff)
//   fb_traces        fallback traces spent (Ragebot::g_fbTraces)
//   gate_dropped     subtick steps the step gate (Cmd::EnforceGate) dropped (UserCmd::g_gateDropped)
//   gate_unfixable   commands the step gate could not fix (UserCmd::g_gateUnfixable)
//   truth_other      server records fired by another player, skipped (ShotLog::g_truthOther; truth on)
namespace Tests { namespace Script { namespace Ctr {

    struct Base { long jumpCancels = 0, userStrips = 0, seedTickDiff = 0, fbTraces = 0, gateDropped = 0, gateUnfixable = 0; };
    inline Base g_base{};

    inline void CaseStart() {
        g_base.jumpCancels   = Ragebot::g_jumpCancels;
        g_base.userStrips    = Ragebot::g_userStrips;
        g_base.seedTickDiff  = Ragebot::g_seedTickDiff;
        g_base.fbTraces      = Ragebot::g_fbTraces;
        g_base.gateDropped   = UserCmd::g_gateDropped;
        g_base.gateUnfixable = UserCmd::g_gateUnfixable;
    }

    template<class St> bool Metric(const St& S, const std::string& m, double& v) {
        if (m == "ground0_pct") {
            // the per-jump log (capped at 512 entries) holds each measured jump's ground run
            const auto& log = S.cur.st.jumpLog;
            if (log.empty()) { v = std::numeric_limits<double>::quiet_NaN(); return true; }   // metric unavailable
            int zero = 0;
            for (const auto& j : log) if (j.ground == 0) ++zero;
            v = 100.0 * zero / (double)log.size();
            return true;
        }
        if (m == "jump_cancels")   { v = (double)(Ragebot::g_jumpCancels - g_base.jumpCancels); return true; }
        if (m == "user_strips")    { v = (double)(Ragebot::g_userStrips - g_base.userStrips); return true; }
        if (m == "seed_tick_diff") { v = (double)(Ragebot::g_seedTickDiff - g_base.seedTickDiff); return true; }
        if (m == "fb_traces")      { v = (double)(Ragebot::g_fbTraces - g_base.fbTraces); return true; }
        if (m == "gate_dropped")   { v = (double)(UserCmd::g_gateDropped - g_base.gateDropped); return true; }
        if (m == "gate_unfixable") { v = (double)(UserCmd::g_gateUnfixable - g_base.gateUnfixable); return true; }
        if (m == "truth_other")    { v = (double)ShotLog::g_truthOther; return true; }
        return false;
    }

}}}
