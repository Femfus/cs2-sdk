#pragma once
// Included by tests/Script.hpp (SDK_TESTS only).
//
// Edge-state checks (tests/scripts/edge.txt, edge_move.txt; tests/README.md "Edge states"):
// per-tick counters sampled by Script::Sample on the first CreateMove call of every tick, after
// Movement (bhop) and the ragebot ran and before the legit aimbot, anti-aim and the auto-strafe.
// Every count is measured here from the game, independent of the features' own reasons:
//   game UI   ui_input (now): engine/GameState.hpp GameUiInput (mouse freed or SDL text input);
//             ui_ticks with it on; ui_rage_ticks: of those, the ragebot aimed or pressed;
//             ui_bhop_ticks: the bhop edited the jump (Movement::Apply ran)
//   movement  water_ticks (m_flWaterLevel > 0), swim_ticks (and off the ground), ladder_ticks,
//             noclip_ticks (movetype); env_strafe_ticks: the auto-strafe edited a tick that was
//             ladder / noclip / swimming / game UI; env_jump_cut: such a tick whose held jump
//             (the command before the features) went out released; ladder_leaves: ladder ->
//             another movetype; z_rise: the highest origin z - the first one (since the case / mark)
//   ragebot   water_stop_ticks: in water with a ragebot stop / air stop / slow walk planned;
//             rage_paused_ticks: Ragebot::g_pauseTicks; defuse_ticks / defuse_rage_ticks (aimed
//             or pressed while defusing)
//   legit     legit_aim_ticks (Aimbot::g_aimTicks); immune_ticks (the enemy bot spawn-protected);
//             immune_aim_ticks (the aimbot's target was spawn-protected)
//   glow      glow_enemy_on (now: enemies glowing in the enemy colour); glow_mate_stale: ticks
//             with a team mate glowing in the enemy colour while team glow is off; glow_cleared
//   ESP       spectator (now), observed (now: an observed player), esp_frames (new ESP frames
//             sampled), esp_recs (players drawn), esp_observed_boxes (the observed player drawn),
//             esp_enemy_wrong (drawn in the enemy colour or not against: the local team, or on the
//             spectator team the observed player's team, nobody without one)
// Test hooks ("set <name> 0|1", Script VSet): aim_key (the legit aimbot key held), ui_gate
// (the game-UI pause counts during this run: GameState::g_uiGateInRuns), switch_team (1: jointeam
// to the other of T / CT now).

namespace Tests { namespace Edge {

    struct Counters {
        long ticks = 0, uiTicks = 0, uiRage = 0, uiBhop = 0;
        long water = 0, swim = 0, ladder = 0, noclip = 0, envStrafe = 0, envJumpCut = 0, ladderLeaves = 0;
        long waterStop = 0, defuse = 0, defuseRage = 0, immune = 0, immuneAim = 0, mateStale = 0;
        long espFrames = 0, espRecs = 0, espObserved = 0, espWrong = 0;
    };
    inline Counters g_c;
    inline LONG  g_aim0 = 0, g_pause0 = 0, g_glowClr0 = 0;
    inline bool  g_aimKey = false;
    inline bool  g_prevEnv = false, g_havePrev = false;
    inline int   g_prevMt = -1;
    inline float g_z0 = NAN, g_zMax = -1e9f;
    inline long  g_espLast = 0;

    // A case / mark starts the counts again.
    inline void Mark() {
        g_c = Counters{};
        g_aim0 = Aimbot::g_aimTicks; g_pause0 = Ragebot::g_pauseTicks; g_glowClr0 = (LONG)Glow::g_cleared;
        g_z0 = NAN; g_zMax = -1e9f;
        g_havePrev = false; g_prevMt = -1;
    }
    // Run start (Script::Build): hooks off, counts reset.
    inline void Reset() {
        g_aimKey = false;
        GameState::g_uiGateInRuns = false;
        Mark();
    }

    inline int LocalTeam(const Run& r) {
        uintptr_t ctrl = GetLocalController(r.client);
        int t = ctrl ? Read<uint8_t>(ctrl + EO::m_iTeamNum) : -1;
        if ((t < 1 || t > 3) && r.local) t = Read<uint8_t>(r.local + EO::m_iTeamNum);
        return t;
    }
    // The pawn the local player spectates (0 none): measured here from the schema fields, as
    // EntityCache resolves them (0 offsets: unknown).
    inline uintptr_t Observed(const Run& r) {
        uintptr_t ctrl = GetLocalController(r.client);
        if (!ctrl || (r.local && IsAlive(r.local))) return 0;
        uintptr_t obs = EntityCache::m_hObserverPawn ? GetEntityFromHandle(r.client, Read<uint32_t>(ctrl + EntityCache::m_hObserverPawn)) : 0;
        uintptr_t t = EntityCache::ObserverTarget(r.client, obs);
        if (!t) t = EntityCache::ObserverTarget(r.client, r.local);
        return t == r.local ? 0 : t;
    }
    inline bool Defusing(uintptr_t pawn) { return pawn && Ragebot::m_bIsDefusing && Read<bool>(pawn + Ragebot::m_bIsDefusing); }
    inline bool BotImmune(const Run& r) {
        uintptr_t p = 0;
        return r.local && EnemySlot(r.local, p) && Aimbot::Immune(p);
    }

    inline void Sample(Run& r) {
        ++g_c.ticks;
        if (g_aimKey) Aimbot::g_testKeyUntil = GetTickCount64() + 150;   // the aimbot runs later in this call
        bool ui = GameState::GameUiInput();
        bool alive = r.local && IsAlive(r.local);
        // ---- ESP (render thread's last frame; spectating included, so before the alive check) ----
        {
            ESPTest::Frame f;
            ESPTest::Snapshot(f);
            if (f.frame != g_espLast && g_cfg.esp_enabled) {
                g_espLast = f.frame;
                ++g_c.espFrames;
                int lt = LocalTeam(r);
                bool spec = lt == 0 || lt == 1;
                uintptr_t obs = Observed(r);
                int ref = lt;
                if (spec) { int ot = obs ? Read<uint8_t>(obs + EO::m_iTeamNum) : -1; ref = (ot == 2 || ot == 3) ? ot : -2; }
                for (int k = 0; k < f.n; ++k) {
                    const ESPTest::Rec& x = f.rec[k];
                    ++g_c.espRecs;
                    if (obs && x.pawn == obs) ++g_c.espObserved;
                    int team = Read<uint8_t>(x.pawn + EO::m_iTeamNum);
                    bool want = ref == -1 || (ref != -2 && GameState::IsEnemyTeam(team, ref));
                    if (x.enemy != want) ++g_c.espWrong;
                }
            }
        }
        // ---- glow: a team mate in the enemy colour (team glow off) ----
        if (g_cfg.glow_enabled && !g_cfg.glow_team && r.local) {
            int lt = LocalTeam(r);
            uint32_t enemyCol = Glow::PackColor(g_cfg.glow_col_enemy);
            bool stale = false;
            for (int i = 1; i <= 64 && !stale; ++i) {
                uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                if (!p || p == r.local || GameState::IsEnemyTeam(Read<uint8_t>(p + EO::m_iTeamNum), lt)) continue;
                uintptr_t g = p + EO::m_Glow;
                stale = Read<int32_t>(g + Glow::GP::m_iGlowType) == 3 && Read<bool>(g + Glow::GP::m_bGlowing) &&
                        Read<uint32_t>(g + Glow::GP::m_glowColorOverride) == enemyCol;
            }
            if (stale) ++g_c.mateStale;
        }
        if (!alive || !r.ctx) { g_havePrev = false; g_prevMt = -1; return; }
        // ---- movement ----
        uint8_t mt = Read<uint8_t>(r.local + AntiAim::m_MoveType);
        bool water = AntiAim::InWater(r.local), ground = Grounded(r.local);
        bool swim = water && !ground;
        bool ladder = mt == AntiAim::MOVETYPE_LADDER, noclip = mt == AntiAim::MOVETYPE_NOCLIP || mt == AntiAim::MOVETYPE_OBSERVER;
        bool uiGate = ui && GameState::g_uiGateInRuns.load(std::memory_order_relaxed);
        bool env = ladder || noclip || swim || uiGate;
        if (water) ++g_c.water;
        if (swim) ++g_c.swim;
        if (ladder) ++g_c.ladder;
        if (noclip) ++g_c.noclip;
        if (g_prevMt == AntiAim::MOVETYPE_LADDER && !ladder) ++g_c.ladderLeaves;
        g_prevMt = mt;
        // the strafer runs after this sample: the tick it applied last is the previous one
        if (g_havePrev && g_prevEnv && Movement::g_strafeApplied == r.tick - 1) ++g_c.envStrafe;
        g_prevEnv = env; g_havePrev = true;
        // the held jump (Movement::g_rawJump: the command before the features) released on such a tick
        if (env && Movement::g_rawJump && !(r.ctx->cmd.Buttons() & UserCmd::IN_JUMP)) ++g_c.envJumpCut;
        Vector3 o = GetAbsOrigin(r.local);
        if (std::isnan(g_z0)) g_z0 = o.z;
        if (o.z > g_zMax) g_zMax = o.z;
        // ---- ragebot / bhop under a game UI, in water, defusing ----
        bool rageActs = Ragebot::g_aimNow || Ragebot::g_pressNow;
        if (ui) {
            ++g_c.uiTicks;
            if (rageActs) ++g_c.uiRage;
            if (Movement::g_tick == r.tick) ++g_c.uiBhop;
        }
        if (water && (Ragebot::g_stopNow || Ragebot::g_plan != Ragebot::PlanNone)) ++g_c.waterStop;
        if (Defusing(r.local)) { ++g_c.defuse; if (rageActs) ++g_c.defuseRage; }
        // ---- legit aimbot: its target (the last call's) spawn-protected ----
        if (BotImmune(r)) ++g_c.immune;
        int ts = Aimbot::g_target;
        if (ts > 0 && ts <= 64 && Aimbot::Immune(EntityCache::g_slotPawn[ts].load(std::memory_order_relaxed))) ++g_c.immuneAim;
    }

    // Test hooks of "set" (Script VSet). True when `name` is one.
    inline bool IsHook(const std::string& name) { return name == "aim_key" || name == "ui_gate" || name == "switch_team"; }
    inline void SetHook(Run& r, const std::string& name, int v) {
        if (name == "aim_key") { g_aimKey = v != 0; if (!g_aimKey) Aimbot::g_testKeyUntil = 0; }
        else if (name == "ui_gate") GameState::g_uiGateInRuns = v != 0;
        else if (name == "switch_team" && v) {
            int t = LocalTeam(r);
            r.Cmd("jointeam %d 1", t == 3 ? 2 : 3);
        }
    }

    // Metrics (their own chain: Script::Metric's is at MSVC's nesting limit, C1061).
    inline bool Metric(const Run& r, const std::string& m, double& v) {
        const Counters& c = g_c;
        if (m == "ui_input") v = GameState::GameUiInput() ? 1.0 : 0.0;
        else if (m == "ui_text") v = GameState::TextInputActive() ? 1.0 : 0.0;
        else if (m == "ui_ticks") v = c.uiTicks;
        else if (m == "ui_rage_ticks") v = c.uiRage;
        else if (m == "ui_bhop_ticks") v = c.uiBhop;
        else if (m == "rage_paused_ticks") v = (double)(Ragebot::g_pauseTicks - g_pause0);
        else if (m == "water_ticks") v = c.water;
        else if (m == "swim_ticks") v = c.swim;
        else if (m == "ladder_ticks") v = c.ladder;
        else if (m == "noclip_ticks") v = c.noclip;
        else if (m == "env_strafe_ticks") v = c.envStrafe;
        else if (m == "env_jump_cut") v = c.envJumpCut;
        else if (m == "ladder_leaves") v = c.ladderLeaves;
        else if (m == "z_rise") v = std::isnan(g_z0) ? std::numeric_limits<double>::quiet_NaN() : (double)(g_zMax - g_z0);
        else if (m == "water_stop_ticks") v = c.waterStop;
        else if (m == "legit_aim_ticks") v = (double)(Aimbot::g_aimTicks - g_aim0);
        else if (m == "weapon_def") v = r.local ? GetWeaponDefIndex(GetActiveWeapon(r.client, r.local)) : -1.0;
        else if (m == "alive") v = r.local && IsAlive(r.local) ? 1.0 : 0.0;
        else if (m == "bot_immune") v = BotImmune(r) ? 1.0 : 0.0;
        else if (m == "immune_ticks") v = c.immune;
        else if (m == "immune_aim_ticks") v = c.immuneAim;
        else if (m == "defusing") v = Defusing(r.local) ? 1.0 : 0.0;
        else if (m == "defuse_ticks") v = c.defuse;
        else if (m == "defuse_rage_ticks") v = c.defuseRage;
        else if (m == "local_team") v = LocalTeam(r);
        else if (m == "glow_enemy_on") {
            int n = 0, lt = LocalTeam(r);
            uint32_t enemyCol = Glow::PackColor(g_cfg.glow_col_enemy);
            for (int i = 1; i <= 64; ++i) {
                uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                if (!p || p == r.local || !GameState::IsEnemyTeam(Read<uint8_t>(p + EO::m_iTeamNum), lt)) continue;
                uintptr_t g = p + EO::m_Glow;
                if (Read<int32_t>(g + Glow::GP::m_iGlowType) == 3 && Read<uint32_t>(g + Glow::GP::m_glowColorOverride) == enemyCol) ++n;
            }
            v = n;
        }
        else if (m == "glow_mate_stale") v = c.mateStale;
        else if (m == "glow_cleared") v = (double)((LONG)Glow::g_cleared - g_glowClr0);
        else if (m == "spectator") { int t = LocalTeam(r); v = (t == 0 || t == 1) ? 1.0 : 0.0; }
        else if (m == "observed") v = Observed(r) ? 1.0 : 0.0;
        else if (m == "esp_frames") v = c.espFrames;
        else if (m == "esp_recs") v = c.espRecs;
        else if (m == "esp_observed_boxes") v = c.espObserved;
        else if (m == "esp_enemy_wrong") v = c.espWrong;
        else return false;
        return true;
    }
}}
