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

namespace Tests { namespace BoneDiff { inline bool Known(const std::string& m); } }   // tests/BoneDiff.hpp (bd_* metrics)

namespace Tests { namespace Script {

    enum Verb {
        VMap, VSpot, VSetup, VCmd, VSet, VBots, VBotMove, VPlace, VWeapon, VHold, VMove, VCrouch, VWalk,
        VBhop, VJump, VStrafe, VCircle, VLeash, VWait, VFire, VCase, VExpect, VExpectBinom, VPrint,
        VWallSpot, VAim, VSetFrom, VMark, VTruth, VMimic, VExpectAgree, VArena, VMate, VTurn, VShow, VBoneDiff, VCount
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
        { "aim",          "aim bot head|chest | sky | down | wall" },
        { "set_from",     "set_from <cfg field> <metric> [offset]" },
        { "mark",         "mark (the case's per-tick samples start again: ticks, speed, air, duck, bot, visuals)" },
        { "truth",        "truth on|off (server truth: logging cvars + listener, engine/ServerLog.hpp)" },
        { "mimic",        "mimic on <yaw offset> | mimic off (the bot copies our commands: bot_mimic)" },
        { "expect_agree", "expect_agree <max disagreeing shots> (predicted hit/miss == the server's, per shot)" },
        { "arena",        "arena [radius 64..4000, default 600] [reach along its open direction] | arena off (an open flat floor, re-centred while moving; tests/Arena.hpp)" },
        { "mate",         "mate <dist> [side] (a team-mate bot, added if there is none, put dist units in front of the spot)" },
        { "turn",         "turn <deg per tick, -45..45> | turn off (the view yaw turns every tick: setang)" },
        { "show",         "show <metric> (prints its value, [INFO]: no check, never counted as a pass)" },
        { "bonediff",     "bonediff on|off (client vs server bones of the bot, bd_* metrics: tests/BoneDiff.hpp)" },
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
        "presses", "shots", "hits", "misses", "nofire", "pending", "head", "killed", "hitrate", "headrate", "latency_max", "latency_min",
        "misses.occlusion", "misses.moved", "misses.recoil", "misses.spread", "misses.resolver", "misses.unknown", "misses.wall",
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
        // anti-aim targets (tests/scripts/rage_aa_target.txt): the bot's pose now / over the case / at the
        // presses, head-aimed presses whose line meets another hit group first, hits not on the head
        "bot_pitch", "bot_yaw_rel", "bot_pitch_min", "bot_pitch_max", "bot_yaw_rel_min", "bot_yaw_rel_max",
        "press_pitch_min", "press_pitch_max", "press_yaw_rel_min", "press_yaw_rel_max",
        "head_presses", "neck_presses", "body_first", "body_first_n", "enemy_bots", "mate_bots", "esp_drawn", "esp_mates_drawn",
        "drop_head_n", "drop_head_kill", "drop_head_min", "drop_head_max", "drop_neck_n", "drop_neck_kill", "drop_neck_min", "drop_neck_max", "drop_chest_n", "drop_chest_kill", "drop_chest_min", "drop_chest_max", "drop_stomach_n", "drop_stomach_kill", "drop_stomach_min", "drop_stomach_max", "aw_first_n", "aw_body_first", "body_hits", "group_rejects",
        // online log (features/OnlineLog.hpp; tests/scripts/shotlog.txt)
        "olog_on", "olog_shots", "olog_hits", "olog_misses", "olog_nofire", "olog_unknown", "olog_headers",
        "olog_shot_err", "olog_hit_err", "olog_miss_err", "olog_nofire_err", "olog_acc_misses",
        // auto-strafe (features/Movement.hpp Strafe; tests/scripts/strafe.txt)
        "strafe_ticks", "strafe_segs_avg", "strafe_segs_min", "steps_max", "strafe_pool_capped", "strafe_free_ticks", "strafe_segs_min_free", "strafe_uncapped_short", "strafe_pool_unused",
        "strafe_pool_min", "strafe_pool_max", "strafe_pool_avg", "strafe_pool_gap", "dv2_air_avg", "dv2_air_min", "dv2_air_n",
        "air_dir_err_avg", "air_dir_err_max", "strafe_model_err_max", "jumps", "jump_gain_avg", "jump_gain_min", "jump_capped",
        "takeoff_speed_last", "ground_ticks_max", "ground_ticks_avg", "gate_fail", "strafe_starved", "strafe_yields",
        "strafe_classic_ticks", "strafe_classic_turns", "subtick_view_angles", "aa_restores", "aa_cam_leaks", "aa_leak_frames", "aa_view_fixes", "aa_drawn_leaks", "aa_drawn_real", "view_pitch_absmax",
        "trace_faults", "trace_resumes", "ffa",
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
        "tp_zoom", "tp_zoom_min", "tp_zoom_max", "tp_leaving", "tp_leaving_ticks", "tp_cam", "tp_cam_min", "tp_off_ticks",
        // chams (features/Chams.hpp; tests/scripts/chams.txt)
        "chams_enemy_draws", "chams_team_draws", "chams_xqz_draws", "chams_draws_frame", "chams_hooked",
        "chams_material_ok", "chams_owner_ok", "chams_active", "chams_entities", "chams_enemies", "chams_mates",
        "chams_styles_ok", "chams_style_ok", "chams_passes", "chams_col_r", "chams_col_g", "chams_col_b", "chams_col_a",
        "chams_col_changes", "chams_remade", "chams_ov_draws", "chams_ov_xqz_draws", "chams_orig_draws", "chams_ov_col_changes",
        "chams_tex_missing", "chams_ov_passes", "chams_ov_ok", "chams_ovs_ok", "chams_ov_col_r", "chams_ov_col_g", "chams_ov_col_b",
        "chams_textures_ok", "chams_tex_check", "chams_test_missing", "chams_test_noflat", "chams_test_slow",
        "chams_remake_live", "chams_remake_pending", "chams_pairs_made", "chams_pairs_total", "chams_pairs_at_case", "chams_remade_total", "chams_layers", "chams_layers_other", "chams_views",
        "chams_color_ok", "chams_owner_fail",
        // skin changer (features/Skins.hpp; tests/ScriptSkins.hpp, tests/scripts/skins.txt)
        "skins_ready", "skins_sigs", "skins_sigs_total", "skins_knife_ok", "skins_gloves_ok", "skins_mask_ok", "skins_econ_ok",
        "skins_kits", "skins_active_def", "skins_active_kit", "skins_active_fallback", "skins_knife_def", "skins_knife_kit",
        "skins_glove_def", "skins_glove_kit", "skins_applies", "skins_knife_applies", "skins_glove_applies", "skins_faults", "skins_runs",
        "skins_build_ok", "skins_builds", "skins_type_skips", "skins_glove_reapply", "skins_glove_world", "skins_want_kit",
        "skins_parses", "skins_parse_waits", "skins_glove_consumed", "skins_glove_respawns", "skins_glove_pending",
        "skins_glove_built_kit", "skins_glove_default", "skins_glove_hides", "skins_body_ok", "skins_glove_hud", "skins_hud_children",
        // skins_fault_<site>[_code|_addr|_obj] are checked in KnownMetric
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
        // failure diagnostics (tests/Diag.hpp): speed-loss ticks and the worst loss; nofire.<reason>,
        // missdiag.<reason>, loss.<reason> are checked in KnownMetric
        "loss_n", "loss_worst",
        // backtrack (features/Records.hpp; tests/ScriptBacktrack.hpp, tests/scripts/rage_backtrack.txt)
        "bt_on", "bt_presses", "bt_live_presses", "bt_shots", "bt_hits", "bt_misses", "bt_hitrate", "bt_age_min", "bt_age_max", "bt_age_avg", "bt_nolive", "bt_picks", "bt_applied", "bt_apply_fail", "bt_check_moved", "bt_teleports", "bt_still", "bt_evals", "bt_traces", "bt_age_seen", "bt_records", "bt_truth_n", "bt_lc_head_max", "bt_lc_pos_max", "bt_lc_fallback", "live_lc_head_max",
        "live_lc_head_avg", "live_truth_n", "live_shots", "live_hits", "live_hitrate",
        "bt_tp_on", "bt_tp_ok", "bt_tp_captures", "bt_tp_stale", "bt_tp_gaps", "bt_tp_fail", "bt_tp_timed", "bt_tp_live_shots",
        "bt_prio_picks", "bt_aw", "bt_aw_hits", "bt_ovr_sets", "bt_ovr_busy", "bt_render_diff",
        // counters (tests/ScriptCounters.hpp)
        "ground0_pct", "jump_cancels", "user_strips", "seed_tick_diff", "fb_traces", "gate_dropped", "gate_unfixable", "truth_other",
        "aa_ticks", "aa_active_pct", "aa_yield_ticks", "aa_fires", "aa_fire_fake",
        // world visuals (features/World.hpp; tests/ScriptWorld.hpp, tests/scripts/world.txt, world_eject.txt)
        "world_light_ok", "world_pp_ok", "world_on", "world_light_calls", "world_light_writes", "world_light_restores",
        "world_lights_applied", "world_light_scale", "world_light_ratio", "world_light_ratio_err", "world_vt_other",
        "world_leftover", "world_table_full", "world_faults", "world_pp_live", "world_pp_tracked", "world_pp_applied",
        "world_pp_err", "world_pp_exposure", "world_pp_marked", "world_pp_restores", "world_pp_restore_fail",
        "world_pp_leftover", "world_us_avg", "world_us_max", "world_hook_ns_avg",
    };
    inline bool KnownMetric(const std::string& m) {
        if (m.size() > 4 && m.compare(0, 4, "map.") == 0) return true;   // map.<name>
        if (m.size() > 9 && m.compare(0, 9, "rage_gun.") == 0) return true;   // rage_gun.<def>
        if (m.size() > 12 && m.compare(0, 12, "olog_reason.") == 0) return true;   // olog_reason.<name>
        if (m.size() > 12 && m.compare(0, 12, "skins_fault_") == 0) return true;   // skins_fault_<site>[_code|_addr|_obj] (tests/ScriptSkins.hpp)
        if (BoneDiff::Known(m)) return true;                                  // bd_* (tests/BoneDiff.hpp)
        // why presses did not fire / shots missed / ticks lost speed (tests/Diag.hpp)
        if (m.size() > 7 && m.compare(0, 7, "nofire.") == 0) return Diag::NameIndex(Diag::kNoFireNames, Diag::NfCount, m.substr(7)) > 0;
        if (m.size() > 9 && m.compare(0, 9, "missdiag.") == 0) return Diag::NameIndex(Diag::kMissNames, Diag::MdCount, m.substr(9)) > 0;
        if (m.size() > 5 && m.compare(0, 5, "loss.") == 0) return Diag::NameIndex(Diag::kLossNames, Diag::LsCount, m.substr(5)) >= 0;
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

    struct Instr {
        int line = 0;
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
                    if (n == 2 && a[1] == "bot" && (a[2] == "head" || a[2] == "chest")) return true;
                    return n == 1 && (a[1] == "sky" || a[1] == "down" || a[1] == "wall") ? true : usage();
                case VMark: return n == 0 ? true : usage();
                case VSetFrom: {
                    if (n < 2 || n > 3 || !KnownMetric(a[2]) || (n == 3 && !Num(a[3], d))) return usage();
                    std::string e;
                    if (check && !check(a[1], "1", e)) return Fail(in.line, e);
                    return true;
                }
                case VTruth:   return n == 1 && onoff(1) ? true : usage();
                case VBoneDiff: return n == 1 && onoff(1) ? true : usage();
                case VMimic:
                    if (n == 1 && a[1] == "off") return true;
                    return n == 2 && a[1] == "on" && Num(a[2], d) && d >= -180.0 && d <= 180.0 ? true : usage();
                case VExpectAgree: return n == 1 && Int(a[1], iv, 0, 10000) ? true : usage();
                case VShow: return n == 1 && KnownMetric(a[1]) ? true : usage();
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
        return true;
    }
}}
