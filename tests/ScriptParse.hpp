#pragma once
// Script scenarios, the text part: parse + expand a tests/scripts/*.txt file into a flat list
// of instructions (tests/Script.hpp runs them). No game code here, so it can be compiled and
// checked on its own. Syntax: tests/README.md "Scripts".
//
//   one instruction per line: <verb> <args...>; '#' at the start of a line or after a space
//     starts a comment
//   $name / ${name}: a variable: a loop variable, else key=value from the request, else a
//     "param <name> <default>" given earlier; $$ = '$'
//   repeat <n> ... end      the block n times, $i = 1..n
//   for <var> <v1> <v2> ... end   the block once per value, $var = the value
// A bad line fails the run with "line N: ..." (never a crash: no exceptions, all bounded).
#include <cstdint>
#include <string>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <cctype>
#include <functional>
#include <cstdio>

namespace Tests { namespace Script {

    enum Verb {
        VMap, VSpot, VSetup, VCmd, VSet, VBots, VBotMove, VPlace, VWeapon, VHold, VMove, VCrouch, VWalk,
        VBhop, VJump, VStrafe, VCircle, VLeash, VWait, VFire, VCase, VExpect, VExpectBinom, VPrint,
        VWallSpot, VAim, VSetFrom, VMark, VTruth, VMimic, VExpectAgree, VArena, VMate, VTurn, VSpeed, VAimKey, VCount
    };
    struct VerbInfo { const char* name; const char* usage; };
    inline const VerbInfo kVerbs[VCount] = {
        { "map",          "map <name>" },
        { "spot",         "spot nuke | here | <x> <y> <z> <yaw>" },
        { "setup",        "setup" },
        { "cmd",          "cmd <console line>" },
        { "set",          "set <cfg field> <value>" },
        { "bots",         "bots <n 1..10>" },
        { "botmove",      "botmove on|off" },
        { "place",        "place bot <dist>|wall [side] [now] (now: on to the next line once there, not settled)" },
        { "weapon",       "weapon <name> (ak47, deagle, awp, ssg08, ...)" },
        { "hold",         "hold <keys> <seconds>" },
        { "move",         "move <keys>|off [seconds]" },
        { "crouch",       "crouch on|off" },
        { "walk",         "walk on|off" },
        { "bhop",         "bhop on|off" },
        { "jump",         "jump | jump on [period ticks] | jump off" },
        { "strafe",       "strafe on|<seconds> [ticks per side] | strafe off" },
        { "circle",       "circle on|off|<seconds>" },
        { "leash",        "leash <units> (0 = off)" },
        { "wait",         "wait <seconds> | <N>t | still [max seconds]" },
        { "fire",         "fire <shots> [timeout seconds: then the step ends, no fail]" },
        { "case",         "case <name> [description]" },
        { "expect",       "expect <metric> <op> <value>" },
        { "expect_binom", "expect_binom hits <p 0..1 | N%> [alpha]" },
        { "print",        "print <text>" },
        { "wallspot",     "wallspot thin|thick [min enter] [max enter] [start yaw]" },
        { "aim",          "aim bot|mate head|chest|point [yaw offset] [pitch offset] | sky | down | wall (point: the legit aimbot's own aim point)" },
        { "set_from",     "set_from <cfg field> <metric> [offset]" },
        { "mark",         "mark (the case's per-tick samples start again: ticks, speed, air, duck, bot, visuals)" },
        { "truth",        "truth on|off (server truth: logging cvars + listener, engine/ServerLog.hpp)" },
        { "mimic",        "mimic on <yaw offset> | mimic off (the bot copies our commands: bot_mimic)" },
        { "expect_agree", "expect_agree <max disagreeing shots> (predicted hit/miss == the server's, per shot)" },
        { "arena",        "arena [radius 64..4000, default 600] [reach along its open direction] | arena off (an open flat floor, re-centred while moving; tests/Arena.hpp)" },
        { "mate",         "mate <dist> [side] (a team-mate bot, added if there is none, put dist units in front of the spot)" },
        { "turn",         "turn <deg per tick, -45..45> | turn off (the view yaw turns every tick: setang)" },
        { "speed",        "speed <1..4> (host_timescale from here; timescale=N in the request replaces every speed > 1; speed 1 = 1x only, movement / timing)" },
        { "aimkey",       "aimkey on|off (the legit aimbot's key held by the harness: Aimbot::g_testKey)" },
    };

    // Keys for hold / move, joined with '+': "w+a+jump". Bits = UserCmd's InputBitMask_t
    // (checked against UserCmd in tests/Script.hpp).
    struct KeyName { const char* name; uint64_t bit; float fwd, left; };
    inline constexpr KeyName kKeys[] = {
        { "w", 1ull << 3, 1.f, 0.f }, { "s", 1ull << 4, -1.f, 0.f }, { "a", 1ull << 9, 0.f, 1.f }, { "d", 1ull << 10, 0.f, -1.f },
        { "forward", 1ull << 3, 1.f, 0.f }, { "back", 1ull << 4, -1.f, 0.f }, { "left", 1ull << 9, 0.f, 1.f }, { "right", 1ull << 10, 0.f, -1.f },
        { "jump", 1ull << 1, 0.f, 0.f }, { "duck", 1ull << 2, 0.f, 0.f }, { "crouch", 1ull << 2, 0.f, 0.f },
        { "walk", 1ull << 16, 0.f, 0.f }, { "speed", 1ull << 16, 0.f, 0.f }, { "attack", 1ull << 0, 0.f, 0.f },
        { "attack2", 1ull << 11, 0.f, 0.f }, { "use", 1ull << 5, 0.f, 0.f },
    };
    inline bool ParseKeys(const std::string& spec, uint64_t& bits, float& fwd, float& left) {
        bits = 0; fwd = left = 0.f;
        size_t p = 0;
        while (p <= spec.size()) {
            size_t e = spec.find('+', p);
            if (e == std::string::npos) e = spec.size();
            std::string k = spec.substr(p, e - p);
            bool ok = false;
            for (auto& n : kKeys) if (k == n.name) { bits |= n.bit; fwd += n.fwd; left += n.left; ok = true; }
            if (!ok) return false;
            p = e + 1;
        }
        return bits != 0;
    }

    // Guns for "weapon" (item definition indices).
    struct Gun { const char* name; int def; };
    inline const Gun kGuns[] = {
        { "deagle", 1 }, { "elite", 2 }, { "fiveseven", 3 }, { "glock", 4 }, { "ak47", 7 }, { "aug", 8 }, { "awp", 9 },
        { "famas", 10 }, { "g3sg1", 11 }, { "galilar", 13 }, { "m249", 14 }, { "m4a1", 16 }, { "mac10", 17 }, { "p90", 19 },
        { "ump45", 24 }, { "xm1014", 25 }, { "bizon", 26 }, { "mag7", 27 }, { "negev", 28 }, { "sawedoff", 29 }, { "tec9", 30 },
        { "hkp2000", 32 }, { "mp7", 33 }, { "mp9", 34 }, { "nova", 35 }, { "p250", 36 }, { "scar20", 38 }, { "sg556", 39 },
        { "ssg08", 40 }, { "m4a1_silencer", 60 }, { "usp_silencer", 61 }, { "cz75a", 63 }, { "revolver", 64 },
        { "knife", 42 },   // any knife we carry (42 / 59 / skins), selected only
    };
    inline const Gun* FindGun(std::string n) {
        if (n.compare(0, 7, "weapon_") == 0) n = n.substr(7);
        for (auto& g : kGuns) if (n == g.name) return &g;
        return nullptr;
    }

    // Metrics for expect (per case; Script.hpp computes them).
    inline const char* kMetrics[] = {
        "presses", "shots", "hits", "misses", "nofire", "pending", "head", "killed", "hitrate", "headrate", "latency_max",
        "misses.occlusion", "misses.moved", "misses.recoil", "misses.spread", "misses.resolver", "misses.unknown",
        "air_presses", "speed_at_press_max", "speed_at_press_avg", "shot_speed_max", "ticks_to_press_median",
        "ticks_to_press_max", "target_ticks", "rage_ticks", "ticks", "speed", "grounded", "bot_dist", "nofire_rate",
        "view_pitch", "view_yaw", "console_ok", "trace_ok", "aimpunch_ok", "hitcounter",
        // game state (engine/GameState.hpp; game_state 0 MainMenu, 1 Loading, 2 InMap, 3 NoTicks), and
        // map.<name> (1 on that map, e.g. map.de_nuke)
        "game_state", "in_map", "connected", "signon", "state_engine_ok", "menu_ui_open", "tick_age_ms",
        // movement conditions (sampled once per tick over the case)
        "air_ticks", "duck_ticks", "walking_ticks", "takeoffs", "landings", "alive_ticks", "speed_max", "speed_avg",
        "speed_ratio_max", "dir_err_avg", "dir_err_max", "along_speed_avg", "dir_n", "bot_duck_ticks", "bot_air_ticks", "bot_speed_max", "bot_dmg", "bot_deaths", "bot_hp",
        "bot_armor", "bot_visible", "air_frac", "duck_frac", "walking_frac", "bot_duck_frac", "bot_air_frac",
        // auto-strafe (features/Movement.hpp Strafe; tests/scripts/strafe.txt)
        "strafe_ticks", "strafe_segs_avg", "strafe_segs_min", "steps_max", "strafe_pool_capped", "strafe_free_ticks", "strafe_segs_min_free", "strafe_uncapped_short", "strafe_pool_unused",
        "strafe_pool_min", "strafe_pool_max", "strafe_pool_avg", "strafe_pool_gap", "dv2_air_avg", "dv2_air_min", "dv2_air_n",
        "air_dir_err_avg", "air_dir_err_max", "strafe_model_err_max", "jumps", "jump_gain_avg", "jump_gain_min", "jump_capped",
        "takeoff_speed_last", "ground_ticks_max", "ground_ticks_avg", "gate_fail", "strafe_starved", "strafe_yields",
        // movement stability (tests/Script.hpp StabCompute / StabVerdict; tests/scripts/stability.txt)
        "stab_gain_pct", "stab_kept_pct", "stab_model_pct", "stab_cv", "stab_lost_pct", "stab_ground_pct", "stab_drop_max",
        "stab_dir_p95", "stab_wish_p95", "stab_wish_max", "stab_wish_n", "stab_jumps", "stab_stable", "strafe_yaw_ref",
        // velocity graph (features/VelocityGraph.hpp; tests/scripts/velgraph.txt)
        "vg_samples", "vg_matched", "vg_speed_err_max", "vg_jumps", "vg_jumps_diff", "vg_lost_bhops", "vg_strafed",
        "vg_landed", "vg_gain_avg", "vg_gain_min", "vg_cut", "vg_vmax",
        // ragebot counters (since the case started) and per-press details
        "slow_speed_max", "slow_speed_ticks", "walk_held_after", "tick_held", "air_held", "fallbacks", "air_stop_ticks", "slow_ticks", "model_err_max", "model_err_avg",
        "model_err_n", "takeoff_presses", "landing_presses", "window_presses", "airnext_presses", "air_nowindow", "pspeed_max", "pspeed_ratio_max", "pspeed_err_max",
        "fallback_presses", "wall_presses", "open_presses", "air_shots", "air_hits", "wall_shots", "wall_hits", "wall_misses",
        "pred_dmg_min", "pred_dmg_max", "aw_err_max", "aw_err_avg", "aw_err_n", "aw_err_le1", "aw_signed_avg",
        // autowall right now, at the first enemy bot (Autowall::Damage / OpenDamage)
        "aw_ok", "aw_head", "aw_chest", "aw_open_head", "aw_open_chest", "aw_walls_head", "aw_walls_chest",
        "aw_hg_head", "aw_hg_chest", "aw_us", "aw_ratio_head", "aw_ratio_chest", "aw_fuzz",
        // visuals
        "hitfx_spawned", "hitfx_extra", "pen_vs_aw_chest", "hitfx_merged", "hitfx_dmg", "hitfx_multi", "hitfx_dmg_diff", "pen_state", "pen_dmg",
        "pen_walls", "pen_runs", "pen_hidden_ticks", "pen_red_ticks", "pen_yellow_ticks", "pen_green_ticks",
        "tp_zoom", "tp_zoom_min", "tp_zoom_max", "tp_leaving", "tp_leaving_ticks",
        // chams (features/Chams.hpp; tests/scripts/chams.txt)
        "chams_enemy_draws", "chams_team_draws", "chams_xqz_draws", "chams_draws_frame", "chams_hooked",
        "chams_material_ok", "chams_owner_ok", "chams_active", "chams_entities", "chams_enemies", "chams_mates",
        "chams_styles_ok", "chams_style_ok", "chams_passes", "chams_col_r", "chams_col_g", "chams_col_b", "chams_col_a",
        "chams_col_changes", "chams_remade", "chams_ov_draws", "chams_ov_xqz_draws", "chams_orig_draws", "chams_ov_col_changes",
        "chams_tex_missing", "chams_ov_passes", "chams_ov_ok", "chams_ovs_ok", "chams_ov_col_r", "chams_ov_col_g", "chams_ov_col_b",
        "chams_textures_ok", "chams_tex_check", "chams_test_missing", "chams_test_noflat", "chams_test_slow",
        "chams_remake_live", "chams_remake_pending", "chams_pairs_made", "chams_layers", "chams_layers_other", "chams_views",
        "chams_color_ok", "chams_owner_fail",
        // exact prediction + server truth (features/ShotLog.hpp, engine/ServerLog.hpp)
        "agree", "disagree", "predicted", "predicted_hits", "truth_ok", "truth_lines", "truth_missing", "truth_extra",
        "late_hits", "seed_match", "seed_n", "inacc_err_max", "spread_err_max", "lc_checked", "lc_head_max", "lc_head_p95",
        "lc_pos", "lc_pos_max", "lc_pos_p95", "lc_ang", "lc_ang_max", "lc_ang_p95", "shootpos_err_n", "lc_fallback_n",
        "tp_held", "tp_presses", "seed_held", "self_tp_waits",
        // ragebot cost per decision, autowall calls / skips, 2D vs 3D hit chance (dbg.hc_verify 1),
        // presses kept on an off tick, landing holds; rage_gun.<def> (1 = the ragebot uses that gun)
        "decisions", "dec_us_avg", "dec_us_max", "rage_aw_calls", "rage_aw_per_dec", "rage_aw_skip_dmg", "rage_aw_skip_hc",
        "hc_eq_max", "hc_eq_n", "kept_presses", "land_held",
        "misses.nofire", "misses.seed", "misses.accuracy", "misses.eye", "misses.lagcomp_time", "misses.pose_angle",
        "misses.pose_position", "misses.pose_anim", "misses.predicted", "misses.hitbox",
        // bug-fix checks (tests/Tests.hpp FixChecks; tests/scripts/fixes.txt)
        "spare_calls", "spare_objs", "spare_stale", "spare_stale_calls", "sim_ticks", "dead_ticks", "dead_attack_ticks",
        "dead_speed_ticks", "deaths", "deaths_held", "respawn_attack_ticks", "respawns", "respawn_tp", "attack_now",
        // open arena + environment retries (tests/Arena.hpp, tests/Script.hpp "arena")
        "arena_ok", "arena_on", "arena_clear", "arena_reach", "arena_resets", "env_retries",
        // legit aimbot (features/Aimbot.hpp; tests/scripts/legit.txt), since the case start / mark: ticks with the
        // key held, ticks a target was aimed, aimed CreateMove calls, the view's largest distance from where it
        // was at the mark / largest one-tick change (deg), the smoothing factor measured per tick (median) and its
        // tick count; now: the view's distance from the aimbot's own point / the bot's head / chest hitbox centre /
        // the team mate's aim point (deg, -1 = none), the key held (aimkey), host_timescale of the run (speed)
        "legit_ticks", "legit_target_ticks", "legit_aim_calls", "view_moved", "view_step_max", "smooth_est", "smooth_est_n",
        "aim_err", "aim_err_head", "aim_err_chest", "aim_err_mate", "aimkey", "timescale",
    };
    inline bool KnownMetric(const std::string& m) {
        if (m.size() > 4 && m.compare(0, 4, "map.") == 0) return true;   // map.<name>
        if (m.size() > 9 && m.compare(0, 9, "rage_gun.") == 0) return true;   // rage_gun.<def>
        for (auto* k : kMetrics) if (m == k) return true;
        return false;
    }
    inline bool KnownOp(const std::string& o) { return o == "<" || o == "<=" || o == ">" || o == ">=" || o == "==" || o == "!="; }
    inline bool Compare(double v, const std::string& op, double x) {
        if (op == "<") return v < x;   if (op == "<=") return v <= x;
        if (op == ">") return v > x;   if (op == ">=") return v >= x;
        if (op == "==") return fabs(v - x) < 1e-6;
        return fabs(v - x) >= 1e-6;
    }

    // Smallest hit count k that passes "hits >= k" for n shots at true rate p with a false-fail
    // chance <= alpha: the largest k with P(X < k) <= alpha, X ~ Binomial(n, p).
    inline int BinomFloor(int n, double p, double alpha) {
        if (n <= 0) return 0;
        if (p <= 0.0) return 0;
        if (p >= 1.0) return n;
        double cdf = 0.0;                                     // P(X <= k - 1)
        int k = 0;
        for (; k <= n; ++k) {
            double lp = lgamma(n + 1.0) - lgamma(k + 1.0) - lgamma(n - k + 1.0) + k * log(p) + (n - k) * log(1.0 - p);
            if (cdf + exp(lp) > alpha) break;                 // P(X < k + 1) > alpha: k is the floor
            cdf += exp(lp);
        }
        return k;
    }

    inline bool Num(const std::string& s, double& v) {
        if (s.empty()) return false;
        char* e = nullptr;
        v = strtod(s.c_str(), &e);
        return e && !*e && std::isfinite(v);
    }
    inline bool Int(const std::string& s, int& v, int lo, int hi) {
        double d;
        if (!Num(s, d) || d != floor(d) || d < lo || d > hi) return false;
        v = (int)d;
        return true;
    }

    // expect_binom's rate: "0.62" (a fraction, 0 < p <= 1) or "62%" (percent, 0 < p <= 100).
    // A plain number above 1 is an error, so "1" is always 100 % and never 1 %.
    inline bool Rate(const std::string& s, double& p) {
        double d;
        if (!s.empty() && s.back() == '%') {
            if (!Num(s.substr(0, s.size() - 1), d) || d <= 0.0 || d > 100.0) return false;
            p = d / 100.0;
            return true;
        }
        if (!Num(s, d) || d <= 0.0 || d > 1.0) return false;
        p = d;
        return true;
    }

    // host_timescale ("speed" / timescale=N): 1..4. Above 4 the frame rate drops under the overlay check's
    // 25 frames a second on a typical PC (more ticks per frame), and prediction / server agreement was never
    // measured there. tests/README.md "Speed".
    constexpr double kMaxTimescale = 4.0;

    struct Instr {
        int line = 0;
        float ts = 1.f;               // host_timescale while this instruction runs (ResolveSpeed)
        Verb v = VCount;
        std::vector<std::string> a;   // a[0] = verb
        std::string text;             // the line after substitution
        std::string tail1, tail2;     // the text after the verb / after the first argument
    };
    struct Program {
        std::vector<Instr> code;
        std::vector<std::string> cleanup;   // "cleanup <cmd>" lines (console, sent at the end)
        int   cases = 0;
        float need = 0.f;                   // farthest "place bot" distance (spot's line of sight)
        float tsStart = 1.f;                // host_timescale from the start (timescale=N with no "speed" line first)
        bool  tsLocked = false;             // a "speed 1" line: the script (from there) runs at 1x only
        std::string speedNote;              // why timescale=N was not used (printed at the start)
    };
    using Vars = std::vector<std::pair<std::string, std::string>>;
    // set <field> <value>: is the value valid (err otherwise)? From tests/Script.hpp (CfgSet).
    using SetCheck = std::function<bool(const std::string&, const std::string&, std::string&)>;

    constexpr size_t kMaxInstrs = 20000, kMaxFile = 256 * 1024;

    namespace detail {
        inline std::string Trim(const std::string& s) {
            size_t b = 0, e = s.size();
            while (b < e && isspace((unsigned char)s[b])) ++b;
            while (e > b && isspace((unsigned char)s[e - 1])) --e;
            return s.substr(b, e - b);
        }
        inline std::vector<std::string> Split(const std::string& s) {
            std::vector<std::string> out;
            size_t p = 0;
            while (p < s.size()) {
                while (p < s.size() && isspace((unsigned char)s[p])) ++p;
                size_t b = p;
                while (p < s.size() && !isspace((unsigned char)s[p])) ++p;
                if (p > b) out.push_back(s.substr(b, p - b));
            }
            return out;
        }
        // the text after the first k words
        inline std::string After(const std::string& s, int k) {
            size_t p = 0;
            for (int i = 0; i < k; ++i) {
                while (p < s.size() && isspace((unsigned char)s[p])) ++p;
                while (p < s.size() && !isspace((unsigned char)s[p])) ++p;
            }
            return Trim(s.substr(p < s.size() ? p : s.size()));
        }
        // '#' at the start of a line, or after a space / tab, starts a comment
        inline std::string StripComment(const std::string& s) {
            for (size_t i = 0; i < s.size(); ++i)
                if (s[i] == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) return Trim(s.substr(0, i));
            return Trim(s);
        }
        inline std::string FirstWord(const std::string& s) { auto w = Split(s); return w.empty() ? "" : w[0]; }

        struct Line { int num; std::string text; };

        struct Expander {
            const Vars& params;                 // the request's key=value
            Vars defaults;                      // param <name> <default>
            Vars loop;                          // loop variables, innermost last
            SetCheck check;
            Program& out;
            std::string err;

            bool Fail(int line, const std::string& msg) { err = "line " + std::to_string(line) + ": " + msg; return false; }

            bool Lookup(const std::string& n, std::string& v) const {
                for (size_t i = loop.size(); i-- > 0;) if (loop[i].first == n) { v = loop[i].second; return true; }
                for (size_t i = params.size(); i-- > 0;) if (params[i].first == n) { v = params[i].second; return true; }   // the last one wins
                for (auto& p : defaults) if (p.first == n) { v = p.second; return true; }
                return false;
            }
            bool Subst(int line, const std::string& in, std::string& o) {
                o.clear();
                for (size_t i = 0; i < in.size(); ++i) {
                    if (in[i] != '$') { o += in[i]; continue; }
                    if (i + 1 < in.size() && in[i + 1] == '$') { o += '$'; ++i; continue; }
                    std::string n;
                    if (i + 1 < in.size() && in[i + 1] == '{') {
                        size_t e = in.find('}', i + 2);
                        if (e == std::string::npos) return Fail(line, "unclosed ${");
                        n = in.substr(i + 2, e - i - 2);
                        i = e;
                    } else {
                        size_t j = i + 1;
                        while (j < in.size() && (isalnum((unsigned char)in[j]) || in[j] == '_')) ++j;
                        n = in.substr(i + 1, j - i - 1);
                        i = j - 1;
                    }
                    std::string v;
                    if (n.empty()) return Fail(line, "'$' without a name ($$ for a dollar sign)");
                    if (!Lookup(n, v)) return Fail(line, "unknown variable $" + n + " (give it as " + n + "=... or declare: param " + n + " <default>)");
                    o += v;
                }
                return true;
            }

            bool Check(Instr& in) {
                const auto& a = in.a;
                size_t n = a.size() - 1;              // arguments
                double d; int iv;
                auto usage = [&]() { return Fail(in.line, std::string("usage: ") + kVerbs[in.v].usage); };
                auto onoff = [&](size_t k) { return n > k - 1 && (a[k] == "on" || a[k] == "off"); };
                switch (in.v) {
                case VMap:     return n == 1 ? true : usage();
                case VSpot:
                    if (n == 1 && (a[1] == "nuke" || a[1] == "here")) return true;
                    if (n == 4) { for (int k = 1; k <= 4; ++k) if (!Num(a[k], d)) return usage(); return true; }
                    return usage();
                case VSetup:   return n == 0 ? true : usage();
                case VCmd: case VPrint: return n >= 1 ? true : usage();
                case VSet: {
                    if (n < 2) return usage();
                    std::string e;
                    if (check && !check(a[1], in.tail2, e)) return Fail(in.line, e);
                    return true;
                }
                case VBots:    return n == 1 && Int(a[1], iv, 1, 10) ? true : usage();
                case VBotMove: case VCrouch: case VWalk: case VBhop: return n == 1 && onoff(1) ? true : usage();
                case VPlace: {
                    size_t m = n > 0 && a[n] == "now" ? n - 1 : n;   // arguments before "now"
                    if (m >= 2 && m <= 3 && a[1] == "bot" && a[2] == "wall") return m == 2 || Num(a[3], d) ? true : usage();
                    if (m < 2 || m > 3 || a[1] != "bot" || !Num(a[2], d) || d < 0.f || d > 4000.f) return usage();
                    double side = 0.0;
                    if (m == 3 && !Num(a[3], side)) return usage();
                    float reach = (float)sqrt(d * d + side * side);
                    if (reach > out.need) out.need = reach;
                    return true;
                }
                case VTurn:
                    if (n != 1) return usage();
                    return a[1] == "off" || (Num(a[1], d) && d >= -45.0 && d <= 45.0) ? true : usage();
                case VMate: {
                    double side = 0.0;
                    if (n < 1 || n > 2 || !Num(a[1], d) || d < 0.f || d > 4000.f || (n == 2 && !Num(a[2], side))) return usage();
                    return true;
                }
                case VWeapon:  return n == 1 && FindGun(a[1]) ? true : Fail(in.line, "unknown weapon \"" + (n ? a[1] : "") + "\" (" + kVerbs[in.v].usage + ")");
                case VHold: {
                    uint64_t b; float f, l;
                    if (n != 2 || !ParseKeys(a[1], b, f, l)) return Fail(in.line, "usage: hold <keys> <seconds>, keys w a s d jump duck walk attack attack2 use joined with +");
                    return Num(a[2], d) && d > 0.0 && d <= 600.0 ? true : usage();
                }
                case VMove: {
                    uint64_t b; float f, l;
                    if (n < 1 || n > 2) return usage();
                    if (a[1] != "off" && !ParseKeys(a[1], b, f, l)) return Fail(in.line, "usage: move <keys>|off [seconds], keys w a s d jump duck walk attack attack2 use joined with +");
                    if (n == 2 && (a[1] == "off" || !Num(a[2], d) || d <= 0.0 || d > 600.0)) return usage();
                    return true;
                }
                case VJump:
                    if (n == 0) return true;
                    if (a[1] == "off") return n == 1 ? true : usage();
                    if (a[1] != "on" || n > 2) return usage();
                    return n == 1 || Int(a[2], iv, 4, 1000) ? true : usage();
                case VStrafe:
                    if (n < 1 || n > 2) return usage();
                    if (a[1] == "off") return n == 1 ? true : usage();
                    if (a[1] != "on" && (!Num(a[1], d) || d <= 0.0 || d > 600.0)) return usage();
                    return n == 1 || Int(a[2], iv, 1, 1000) ? true : usage();
                case VCircle:
                    if (n != 1) return usage();
                    return onoff(1) || (Num(a[1], d) && d > 0.0 && d <= 600.0) ? true : usage();
                case VLeash:   return n == 1 && Num(a[1], d) && d >= 0.0 ? true : usage();
                case VWait:
                    if (n == 0 || n > 2) return usage();
                    if (a[1] == "still") return n == 1 || (Num(a[2], d) && d > 0.0 && d <= 600.0) ? true : usage();
                    if (n != 1) return usage();
                    if (a[1].size() > 1 && a[1].back() == 't') return Int(a[1].substr(0, a[1].size() - 1), iv, 1, 64 * 600) ? true : usage();
                    return Num(a[1], d) && d >= 0.0 && d <= 600.0 ? true : usage();
                case VFire:
                    if (n < 1 || n > 2 || !Int(a[1], iv, 1, 500)) return usage();
                    return n == 1 || (Num(a[2], d) && d > 0.0 && d <= 3600.0) ? true : usage();
                case VCase:
                    if (n < 1) return usage();
                    ++out.cases;
                    return true;
                case VExpect:
                    if (n != 3) return usage();
                    if (!KnownMetric(a[1])) {
                        std::string list;
                        for (auto* k : kMetrics) { if (!list.empty()) list += ", "; list += k; }
                        return Fail(in.line, "unknown metric \"" + a[1] + "\"; metrics: " + list);
                    }
                    if (!KnownOp(a[2])) return Fail(in.line, "unknown operator \"" + a[2] + "\" (< <= > >= == !=)");
                    return Num(a[3], d) ? true : usage();
                case VExpectBinom:
                    if (n < 2 || n > 3 || a[1] != "hits") return usage();
                    if (!Rate(a[2], d)) return Fail(in.line, "expect_binom: bad rate \"" + a[2] + "\": a fraction 0 < p <= 1 (0.62) or a percentage with % (62%)");
                    return n == 2 || (Num(a[3], d) && d > 0.0 && d < 1.0) ? true : usage();
                case VWallSpot:
                    if (n < 1 || n > 4 || (a[1] != "thin" && a[1] != "thick")) return usage();
                    for (size_t k = 2; k <= n && k <= 3; ++k) if (!Num(a[k], d) || d < 16.0 || d > 3000.0) return usage();
                    if (n == 4 && (!Num(a[4], d) || d < -360.0 || d > 360.0)) return usage();
                    return true;
                case VAim:
                    if (n >= 2 && n <= 4 && (a[1] == "bot" || a[1] == "mate") && (a[2] == "head" || a[2] == "chest" || a[2] == "point")) {
                        for (size_t k = 3; k <= n; ++k) if (!Num(a[k], d) || d < -45.0 || d > 45.0) return usage();
                        return true;
                    }
                    return n == 1 && (a[1] == "sky" || a[1] == "down" || a[1] == "wall") ? true : usage();
                case VSpeed:   return n == 1 && Num(a[1], d) && d >= 1.0 && d <= kMaxTimescale ? true : usage();
                case VAimKey:  return n == 1 && onoff(1) ? true : usage();
                case VMark: return n == 0 ? true : usage();
                case VSetFrom: {
                    if (n < 2 || n > 3 || !KnownMetric(a[2]) || (n == 3 && !Num(a[3], d))) return usage();
                    std::string e;
                    if (check && !check(a[1], "1", e)) return Fail(in.line, e);
                    return true;
                }
                case VTruth:   return n == 1 && onoff(1) ? true : usage();
                case VMimic:
                    if (n == 1 && a[1] == "off") return true;
                    return n == 2 && a[1] == "on" && Num(a[2], d) && d >= -180.0 && d <= 180.0 ? true : usage();
                case VExpectAgree: return n == 1 && Int(a[1], iv, 0, 10000) ? true : usage();
                case VArena:
                    if (n == 1 && a[1] == "off") return true;
                    if (n > 2) return usage();
                    if (n >= 1 && (!Num(a[1], d) || d < 64.0 || d > 4000.0)) return usage();
                    if (n == 2 && (!Num(a[2], d) || d < 0.0 || d > 3000.0)) return usage();
                    return true;
                default: return usage();
                }
            }

            bool Expand(const std::vector<Line>& src, size_t b, size_t e, int depth) {
                if (depth > 16) return Fail(src[b > 0 ? b - 1 : 0].num, "loops nested more than 16 deep");
                for (size_t i = b; i < e; ++i) {
                    std::string raw = StripComment(src[i].text);
                    int ln = src[i].num;
                    if (raw.empty() || raw[0] == '#') continue;
                    std::string word = FirstWord(raw);
                    if (word == "end") return Fail(ln, "\"end\" without repeat / for");
                    if (word == "repeat" || word == "for") {
                        // the matching end (the first word of a line is never a variable)
                        size_t j = i + 1; int nest = 1;
                        for (; j < e; ++j) {
                            std::string w = FirstWord(Trim(src[j].text));
                            if (w == "repeat" || w == "for") ++nest;
                            else if (w == "end" && --nest == 0) break;
                        }
                        if (j >= e) return Fail(ln, "\"" + word + "\" without its \"end\"");
                        std::string line;
                        if (!Subst(ln, raw, line)) return false;
                        auto t = Split(line);
                        if (word == "repeat") {
                            int cnt;
                            if (t.size() != 2 || !Int(t[1], cnt, 0, 10000)) return Fail(ln, "usage: repeat <n 0..10000> ... end");
                            for (int k = 1; k <= cnt; ++k) {
                                loop.push_back({ "i", std::to_string(k) });
                                bool ok = Expand(src, i + 1, j, depth + 1);
                                loop.pop_back();
                                if (!ok) return false;
                            }
                        } else {
                            if (t.size() < 3) return Fail(ln, "usage: for <var> <value> [value ...] ... end");
                            for (size_t k = 2; k < t.size(); ++k) {
                                loop.push_back({ t[1], t[k] });
                                bool ok = Expand(src, i + 1, j, depth + 1);
                                loop.pop_back();
                                if (!ok) return false;
                            }
                        }
                        i = j;
                        continue;
                    }
                    std::string line;
                    if (!Subst(ln, raw, line)) return false;
                    auto t = Split(line);
                    if (t.empty()) continue;
                    if (t[0] == "param") {
                        if (t.size() < 3) return Fail(ln, "usage: param <name> <default>");
                        std::string v;
                        bool have = false;
                        for (auto& p : params) if (p.first == t[1]) have = true;
                        for (auto& p : defaults) if (p.first == t[1]) have = true;
                        if (!have) defaults.push_back({ t[1], After(line, 2) });
                        continue;
                    }
                    if (t[0] == "cleanup") {
                        if (t.size() < 2) return Fail(ln, "usage: cleanup <console line>");
                        out.cleanup.push_back(After(line, 1));
                        continue;
                    }
                    Instr in;
                    in.line = ln; in.a = t; in.text = line;
                    in.tail1 = After(line, 1); in.tail2 = After(line, 2);
                    for (int v = 0; v < VCount; ++v) if (t[0] == kVerbs[v].name) in.v = (Verb)v;
                    if (in.v == VCount) {
                        std::string list = "param, cleanup, repeat, for";
                        for (auto& k : kVerbs) { list += ", "; list += k.name; }
                        return Fail(ln, "unknown verb \"" + t[0] + "\"; verbs: " + list);
                    }
                    if (!Check(in)) return false;
                    out.code.push_back(std::move(in));
                    if (out.code.size() > kMaxInstrs) return Fail(ln, "more than 20000 instructions after expanding the loops");
                }
                return true;
            }
        };
    }

    // Instructions that move the player, make the bots move or time against the server: they run at 1x only
    // (host_timescale changes how many ticks a wall-clock second holds, and the movement / strafer / auto-stop /
    // jump timing and the lag-compensation checks were all measured at 64 ticks a game second, with the
    // client's prediction in step with the server: at timescale 2 the rage hit rate broke, tests/README.md).
    // A "hold" of attack / attack2 / use only is no movement.
    inline bool MovementVerb(const Instr& in) {
        const auto& a = in.a;
        size_t n = a.size() - 1;
        switch (in.v) {
        case VHold: {
            uint64_t b = 0; float f, l;
            ParseKeys(a[1], b, f, l);
            return (b & ~((1ull << 0) | (1ull << 11) | (1ull << 5))) != 0;   // anything but attack / attack2 / use
        }
        case VMove: case VStrafe: case VCircle: case VTurn: return n >= 1 && a[1] != "off";
        case VJump:   return n == 0 || a[1] != "off";
        case VArena:  return !(n == 1 && a[1] == "off");
        case VCrouch: case VWalk: case VBhop: case VBotMove: case VMimic: case VTruth: return n >= 1 && a[1] == "on";
        default: return false;
        }
    }

    // host_timescale per instruction (Instr::ts) from the "speed" lines and the request's timescale=N:
    //   before any "speed" line: timescale=N (default 1);
    //   "speed N" (N > 1): N, or timescale=M when given (timescale=1 runs it at 1x: the equivalence baseline);
    //   "speed 1": 1 from there whatever the request says (movement / timing scripts start with it).
    // A movement verb (MovementVerb) while the timescale is above 1 is an error (the run fails at once).
    inline bool ResolveSpeed(Program& p, const Vars& params, std::string& err) {
        double req = 0.0;
        for (size_t i = params.size(); i-- > 0;)
            if (params[i].first == "timescale") {
                if (!Num(params[i].second, req) || req < 1.0 || req > kMaxTimescale) {
                    char b[96]; snprintf(b, sizeof(b), "timescale=%s: 1..%g", params[i].second.c_str(), kMaxTimescale);
                    err = b; return false;
                }
                break;
            }
        float cur = req > 0.0 ? (float)req : 1.f;
        for (Instr& in : p.code) {
            if (in.v == VSpeed) {
                double d = 1.0; Num(in.a[1], d);
                if (d <= 1.0) {
                    if (req > 1.0 && !p.tsLocked) {
                        char b[160];
                        snprintf(b, sizeof(b), "timescale=%g not used from line %d on: \"speed 1\" (movement / timing: 1x only)", req, in.line);
                        p.speedNote = b;
                    }
                    p.tsLocked = true;
                    cur = 1.f;
                } else cur = req > 0.0 ? (float)req : (float)d;
            }
            in.ts = cur;
            if (cur > 1.f && MovementVerb(in)) {
                char b[200];
                snprintf(b, sizeof(b), "line %d: \"%s\" at host_timescale %g: movement / timing verbs run at 1x only "
                         "(start the script with \"speed 1\", or run it without timescale=)", in.line, in.a[0].c_str(), cur);
                err = b; return false;
            }
        }
        p.tsStart = p.code.empty() ? 1.f : p.code.front().ts;
        return true;
    }

    // text -> out (code expanded). False with err = "line N: ..." on the first problem.
    inline bool Parse(const std::string& text, const Vars& params, const SetCheck& check, Program& out, std::string& err) {
        out = Program{};
        if (text.size() > kMaxFile) { err = "script larger than 256 KB"; return false; }
        std::vector<detail::Line> src;
        size_t p = 0; int num = 0;
        while (p < text.size()) {
            size_t e = text.find('\n', p);
            if (e == std::string::npos) e = text.size();
            std::string l = text.substr(p, e - p);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            src.push_back({ ++num, l });
            p = e + 1;
        }
        if (!src.empty() && src[0].text.compare(0, 3, "\xEF\xBB\xBF") == 0) src[0].text = src[0].text.substr(3);   // UTF-8 BOM
        detail::Expander x{ params, {}, {}, check, out, {} };
        if (!x.Expand(src, 0, src.size(), 0)) { err = x.err; return false; }
        if (out.code.empty()) { err = "the script has no instructions"; return false; }
        return ResolveSpeed(out, params, err);
    }
}}
