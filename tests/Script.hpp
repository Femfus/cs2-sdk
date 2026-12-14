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
#include <limits>
#include <algorithm>
#include "ScriptParse.hpp"
#include "BoneDiff.hpp"
#include "Arena.hpp"
#include "../engine/Autowall.hpp"
#include "../features/HitFx.hpp"
#include "../features/OnlineLog.hpp"
#include "../features/PenCrosshair.hpp"
#include "../features/ThirdPerson.hpp"
#include "../features/VelocityGraph.hpp"
#include "../features/Chams.hpp"
#include "ScriptBacktrack.hpp"   // bt_* metrics (backtrack, features/Records.hpp)
#include "ScriptCounters.hpp"    // ground0_pct, jump_cancels, gate_* ... (counter metrics)
#include "ScriptWorld.hpp"       // world_* metrics (features/World.hpp)
#include "ScriptSkins.hpp"

namespace Tests { namespace Script {

    static_assert(kKeys[0].bit == UserCmd::IN_FORWARD && kKeys[1].bit == UserCmd::IN_BACK && kKeys[2].bit == UserCmd::IN_MOVELEFT &&
                  kKeys[3].bit == UserCmd::IN_MOVERIGHT && kKeys[8].bit == UserCmd::IN_JUMP && kKeys[9].bit == kInDuck &&
                  kKeys[11].bit == kInSpeed && kKeys[13].bit == UserCmd::IN_ATTACK && kKeys[14].bit == UserCmd::IN_ATTACK2 &&
                  kKeys[15].bit == UserCmd::IN_USE, "tests/ScriptParse.hpp kKeys out of sync with UserCmd");

    // A press counts as in the apex window when its predicted air term is at most this (rad):
    // the tick before the window has ~0.0005 (vz 19.1 vs the window's 18.87).
    constexpr float kWindowAir = 0.001f;
    struct Press {
        float speed, after; bool air; int toPress;
        bool groundNow; int groundAfter;          // on the ground before the press command / after it (-1 unknown)
        float pspeed, vmax; bool window, fallback, wall; float dmg; bool airNext; float pair, pvz; int hc;   // Ragebot::g_shot / g_acc at the press
        // anti-aim targets (rage_aa_target.txt): the aimed hitbox, the hit group the eye -> point
        // line enters first (client capsules; -1 none) and the engine's (autowall trace; -1 not
        // asked / unavailable), the target's eye pitch and its yaw off the target -> us line
        int aimHb = -1, firstGroup = -1, awGroup = -1;
        float bPitch = NAN, bYawRel = NAN;
        int tick = -1;                            // the press's client tick (pairs it with its ShotLog shot)
    };
    struct CaseRun {
        std::string name = "-", desc;
        int idx = -1, logStart = 0, ticks = 0, rageTicks = 0, targetTicks = 0;
        std::vector<Press> presses;
        // the player, sampled once per tick
        int aliveTicks = 0, airTicks = 0, duckTicks = 0, walkingTicks = 0, takeoffs = 0, landings = 0, prevGround = -1;
        float spSum = 0.f, spMax = 0.f, spRatioMax = 0.f, vmax = 0.f;
        // the first enemy bot
        int botSamples = 0, botDuckTicks = 0, botAirTicks = 0, botDmg = 0, botDeaths = 0, botHp = -1;
        float botSpMax = 0.f;
        // its eye pitch and yaw off the bot -> us line (0 facing us, 180 its back to us), per tick
        long groupRej0 = 0;                 // Ragebot::g_groupRejects at the case start
        long ologShots0 = 0, ologHits0 = 0, ologMiss0 = 0, ologNoFire0 = 0, ologUnk0 = 0;   // OnlineLog counters at the case start
        long ologReason0[OnlineLog::RCount] = {};                                           // OnlineLog::g_reason at the case start
        int botAngN = 0; float botPitchMin = 1e9f, botPitchMax = -1e9f, botYawRelMin = 1e9f, botYawRelMax = -1e9f;
        uintptr_t botPawn = 0;
        Vector3 botPrev{};
        bool botHave = false;
        // ragebot counters at the case start, model error
        long held0 = 0, airHeld0 = 0, fb0 = 0, airStop0 = 0, slow0 = 0;
        float errMax = 0.f; double errSum = 0.0; int errN = 0;
        // visuals
        long hfx0 = 0, hfxMerged0 = 0, hfxLast = -1, penRuns0 = 0;
        int hfxDmg = 0, hfxMulti = 0;
        int penTicks[4] = {};
        float tpMin = 1e9f, tpMax = -1.f; int tpLeaving = 0; float tpCamMin = -1.f; int tpOffTicks = 0;
        long chE0 = 0, chT0 = 0, chX0 = 0;   // chams draw counters at the case start / mark
        long chCC0 = 0, chR0 = 0;            // chams colour changes / material remakes at the case start / mark
        long chO0 = 0, chOX0 = 0, chOr0 = 0, chOC0 = 0, chTM0 = 0;   // chams overlay draws (visible / xqz), original-material draws, overlay colour changes, missing textures
        long chRL0 = 0, chPM0 = 0, chPM0Case = 0;   // chPM0Case: g_pairsMade at the case start (no mark moves it)           // chams remade pairs gone live, material pairs made
        // slow walk: speed on ticks with the plan on for 10+ ticks in a row
        int slowStreak = 0, slowSpTicks = 0; float slowSpMax = 0.f;
        // movement direction vs the held keys (anti-aim sweep): ticks >= 50 u/s on the ground
        int dirN = 0; float dirMax = 0.f; double dirSum = 0.0, alongSum = 0.0;
        LONG tpHeld0 = 0, seedHeld0 = 0;    // Ragebot counters at the case start
        long selfTp0 = 0;                   // Ragebot::g_selfTpWaits at the case start
        // ragebot cost / reliability counters at the case start (rage_cost metrics)
        long dec0 = 0, aw0 = 0, awSkipDmg0 = 0, awSkipHc0 = 0, hcEqN0 = 0, kept0 = 0, landHeld0 = 0;
        int64_t decQpc0 = 0;
        // bug-fix checks (Tests::FixChecks, tests/scripts/fixes.txt): counters at the case start
        long spCalls0 = 0, spObjs0 = 0, spStale0 = 0, spStaleCalls0 = 0;
        long simTicks0 = 0, simDead0 = 0, simDeadAtk0 = 0, simDeadSpd0 = 0, simDeaths0 = 0, simDeathsHeld0 = 0, simRespAtk0 = 0;
        int respawns = 0, respawnTp = 0, prevAlive = -1;
        // open arena: re-centres in this case; env = given up for environment reasons (ENV, not FAIL)
        int arenaResets = 0;
        bool env = false;
        bool stabFrozen = false;            // the stability numbers taken at "bhop off" / the first expect of the case (StabFreeze)
        bool marked = false;                // a "mark" ran in the case (else its samples start at the case start)
        int speedDrops = 0;                 // verbose: one-tick speed losses logged (SampleStrafe)
        // auto-strafe (Movement::Strafe): sampled on the tick after a strafed tick, and per
        // jump (a takeoff: ground -> air, or straight out of the air when the bhop jumped at
        // a mid-tick landing: vz up by > 150 u/s in one tick)
        struct StrafeRun {
            int ticks = 0, segSum = 0, segMin = 99, stepsMax = 0;
            // the step-object pool (Movement::g_strafePool / g_strafeCapped): segments on ticks the
            // pool did not cap, spare objects per strafed tick, pool-capped ticks
            int segMinFree = 99, freeTicks = 0, capped = 0, poolMin = 99, poolMax = 0, poolN = 0, poolSum = 0;
            int poolHist[6] = {};           // 0, 1, 2, 3, 4, 5+ spare objects
            int uncappedShort = 0;          // not pool-capped, yet fewer segments than wanted: a planning failure
            int poolUnused = 0;             // fewer segments than min(spare objects, wanted)
            int usableSum = 0;              // min(spare objects, wanted) summed per strafed tick
            int dv2N = 0; double dv2Sum = 0.0; float dv2Min = 1e9f;
            int adirN = 0; double adirSum = 0.0; float adirMax = 0.f;
            float modelErrMax = 0.f;
            int jumps = 0, gainN = 0; double gainSum = 0.0; float gainMin = 1e9f, takeoffSp = 0.f;
            int groundRun = 0, groundN = 0, groundSum = 0, groundMax = 0;
            float prevSp = 0.f, prevVz = 0.f; bool havePrev = false;
            bool chainBroken = false;       // an arena re-centre since the last takeoff: no gain / ground run across it
            // each measured jump (takeoff -> next takeoff): printed for the worst 3 with verbose=1
            struct Jump { int n, tick, sinceReset, ground; float from, to, peak; bool capped; float x, y; };
            std::vector<Jump> jumpLog;
            int takeoffTick = -1;
            // the game's takeoff cap: the air speed peak since the takeoff, the highest takeoff
            // speed of the case, and the jumps left out of jump_gain_* because both their takeoffs
            // sat on it (jump_capped)
            float airPeak = 0.f, takeoffMax = 0.f, takeoffX = 0.f, takeoffY = 0.f;
            int capJumps = 0, chainCuts = 0;
            float capMin = 1e9f;            // the least gain of the capped jumps (jump_gain_min when only they were measured)
            long gate0 = 0, starved0 = 0, yields0 = 0, classic0 = 0, turns0 = 0;
            long aaRest0 = 0, aaLeak0 = 0, aaFrames0 = 0, aaView0 = 0, aaDrawn0 = 0, aaDrawnReal0 = 0;   // anti-aim camera counters (AntiAim::RestoreView / SampleCamera / RestoreCamera)
            float pitchAbsMax = 0.f;                         // |view pitch| over the case's sampled ticks (anti-aim camera checks)
            // velocity graph (features/VelocityGraph.hpp): its sample of the last tick vs the
            // speed read here then (the graph samples after the script in the same call)
            int vgTick = -1, vgN = 0; float vgSp = 0.f, vgErrMax = 0.f;
            long vgSamples0 = 0, vgJumps0 = 0, vgLost0 = 0, vgStrafed0 = 0, vgLanded = 0;
            int vgGainN = 0; double vgGainSum = 0.0; float vgGainMin = 1e9f;
            long vgSkipUpTo = -1;           // landings up to this g_landed count span an arena re-centre: left out
            int vgCut = 0;
            struct VgJump { int tick; float from, to; bool cut; float x, y; };
            std::vector<VgJump> vgLog;      // each landed jump the graph saw (verbose=1 prints them)
            // stability (the [stab] line at the case end, stab_* metrics; StabVerdict)
            int sampN = 0, groundTicks = 0;         // sampled ticks, grounded ones
            int airN = 0, airPos = 0;               // whole air ticks, those with d(v^2) > 0
            int modelN = 0, modelOk = 0;            // strafed whole air ticks, within kStabModelTol of the plan's speed
            double dv2Sq = 0.0;                     // sum of d(v^2)^2 over the strafed whole air ticks (dv2N / dv2Sum: the cv)
            int keptN = 0, keptOk = 0, lostN = 0;   // measured jumps, kept >= kStabKeepRatio of the takeoff speed, grounded 2+ ticks
            float dropMax = 0.f; int dropKind = -1; // the largest one-tick speed loss (0 air, 1 takeoff, 2 ground / landing)
            int capDrops = 0;                       // takeoffs the game scaled down to its bhop cap (not counted as drops)
            // whole air ticks without gain, by the strafer's reason for the tick before (Movement::g_strafeWhy)
            static constexpr int kWhyMax = 8;
            const char* whyName[kWhyMax] = {}; int whyN[kWhyMax] = {};
            std::vector<float> adirVals;            // air heading errors (dir p95)
            std::vector<float> wishVals;            // one-segment ticks: velocity change direction vs the plan's wish (deg)
            float prevVx = 0.f, prevVy = 0.f;
            // speed lost, by why (tests/Diag.hpp ClassifyLoss): ticks that lost > kLossMin, the worst one
            int lossN[Diag::LsCount] = {};
            struct LossTick { int tick = -1, why = -1, groundRun = 0; float from = 0.f, to = 0.f; bool airBefore = false, gr = false;
                              Diag::TickInfo t; bool tOk = false; } lossWorst;
        } st;
        StrafeRun stabSt;                   // st as it was when frozen (stabFrozen)
    };
    inline void StrafeBaseline(CaseRun& c) {
        c.st = {};
        c.st.gate0 = Movement::g_strafeGateFails; c.st.starved0 = Movement::g_strafeStarved;
        c.st.yields0 = Movement::g_strafeYields;
        c.st.classic0 = Movement::g_strafeClassicTicks; c.st.turns0 = Movement::g_strafeClassicTurns;
        c.st.aaRest0 = AntiAim::g_restores; c.st.aaLeak0 = AntiAim::g_camLeaks; c.st.aaFrames0 = AntiAim::g_leakFrames; c.st.aaView0 = AntiAim::g_viewFixes; c.st.aaDrawn0 = AntiAim::g_drawnLeaks; c.st.aaDrawnReal0 = AntiAim::g_drawnReal;
        c.st.vgSamples0 = VelocityGraph::g_samples.load(); c.st.vgJumps0 = VelocityGraph::g_jumps.load();
        c.st.vgLost0 = VelocityGraph::g_lost.load(); c.st.vgStrafed0 = VelocityGraph::g_strafed.load();
        c.st.vgLanded = VelocityGraph::g_landed.load();
    }
    inline void Baseline(CaseRun& c) {
        StrafeBaseline(c);
        c.held0 = Ragebot::g_tickHeld; c.airHeld0 = Ragebot::g_airHeld; c.fb0 = Ragebot::g_fallbacks;
        c.airStop0 = Ragebot::g_airStopTicks; c.slow0 = Ragebot::g_slowTicks;
        c.hfx0 = HitFx::g_spawned.load(); c.hfxMerged0 = HitFx::g_merged.load(); c.hfxLast = c.hfx0;
        c.penRuns0 = PenCrosshair::g_runs.load();
        c.chE0 = Chams::g_enemyDraws.load(); c.chT0 = Chams::g_teamDraws.load(); c.chX0 = Chams::g_xqzDraws.load();
        c.chCC0 = Chams::g_colChanges.load(); c.chR0 = Chams::g_remade.load(); c.chO0 = Chams::g_ovDraws.load(); c.chOX0 = Chams::g_ovXqzDraws.load(); c.chOr0 = Chams::g_origDraws.load(); c.chOC0 = Chams::g_ovColChanges.load(); c.chTM0 = Chams::g_texMissing.load();
        c.chRL0 = Chams::g_remakeLive.load(); c.chPM0 = c.chPM0Case = Chams::g_pairsMade.load();
        c.selfTp0 = Ragebot::g_selfTpWaits;
        c.dec0 = Ragebot::g_decN; c.decQpc0 = Ragebot::g_decQpc; Ragebot::g_decMaxQpc = 0;
        c.aw0 = Autowall::Calls(); c.awSkipDmg0 = Ragebot::g_awSkipDmg; c.awSkipHc0 = Ragebot::g_awSkipHc;
        c.hcEqN0 = Ragebot::g_hcEqN; Ragebot::g_hcEqMax = 0.f;
        c.kept0 = Ragebot::g_keptPresses; c.landHeld0 = Ragebot::g_landHeld;
        c.spCalls0 = Tests::g_spareCalls; c.spObjs0 = Tests::g_spareObjs; c.spStale0 = Tests::g_spareStale;
        c.spStaleCalls0 = Tests::g_spareStaleCalls;
        c.simTicks0 = Tests::g_simTicks; c.simDead0 = Tests::g_simDeadTicks; c.simDeadAtk0 = Tests::g_simDeadAttack;
        c.simDeadSpd0 = Tests::g_simDeadSpeed; c.simDeaths0 = Tests::g_simDeaths; c.simDeathsHeld0 = Tests::g_simDeathsHeld;
        c.simRespAtk0 = Tests::g_simAfterRespawnAttack;
    }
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
        ULONGLONG mapAt = 0, joinAt = 0;
        int mateSlot = 0, mateTries = 0; ULONGLONG mateAdd = 0, matePlace = 0; Vector3 mateTarget{};   // "mate"
        float leash = 300.f;
        ULONGLONG lastLeash = 0;
        int leashTick = -1000;              // tick the leash last put the player back (setpos)
        CaseRun cur;
        int nextCase = 0;
        std::vector<std::string> table;     // one line per finished case
        int lastTick = -1, foundTick = -1;
        bool needAfter = false;
        LONG lastSeq = 0;                   // Ragebot::g_shotSeq seen (presses)
        float prevSp = 0.f; bool prevGr = true;   // the last tick's sample
        // the running step's scratch
        int gave = 0, counter = 0, fireStart = 0, lostTicks = 0, standTicks = 0;
        ULONGLONG stillSince = 0;
        Vector3 botPrev{};
        bool haveBot = false;
        float botSpeed = 0.f;
        // wallspot: the wall found (place bot wall puts the bot behind it)
        bool haveWall = false;
        float wallEnter = 0.f, wallExit = 0.f, wallBot = 0.f;
        // open arena ("arena"): the spot in use (rs.spot is set to it while on) and the running step
        struct ArenaRun {
            struct Pt { float x, y, zTop, drop; int src; };   // src 1 cache, 2 candidate, 3 search, 4 refine
            std::vector<Pt> q;
            size_t qi = 0;
            int phase = 0;              // 0 queue, 1 checking spots, 2 teleport, 3 watch
            bool searched = false;
            float R = 600.f, reach = 0.f, horizon = 900.f;
            Arena::Spot best;
            float bestScore = -1.f;
            int bestSrc = 0, evals = 0, rejects = 0, atTicks = 0, airTicks = 0, hp0 = 0, sentTick = -1000;
            int outside = 0;            // spots passed over: farther than maxDist from every anchor
            int refines = 0;            // hill-climb rounds around the best spot after the search
            float refFrom = -1.f;       // the best score when the last round was queued
            float knownScore = -1.f;    // the cache holds a whole search's best for this request: its score then
            bool fullWatch = false, clip = true;
            float maxDist = 2500.f, bestDist = -1.f;
            ULONGLONG t0 = 0, tWatch = 0;
            std::string map;
        } ar;
        Arena::Spot arena;
        bool arenaOn = false, arenaOk = false, preArenaHave = false;
        float arenaR = 0.f;
        Spot preArenaSpot{};
        int lastReset = -1000, excludeUntil = -1, quietUntil = -1;
        // environment vs project failures: detectors (Sample) and the case's retries (EnvHandle)
        std::string envWhy;                 // set by a detector: handled before the step runs
        size_t caseStep = 0, caseChecks0 = 0;
        int caseRetries = 0, envRetries = 0;
        bool retrying = false;
        std::vector<size_t> nextCaseStep;   // per runner step: the next "case" step (or "end")
        int hpPrev = -1, stuckTicks = 0, hiddenChecks = 0;
        float prevSpEnv = 0.f;
        Vector3 prevVel{}, prevO{};
        bool havePrevO = false;
        // spawn points seen (Arena::AddSpawn): per slot, ticks alive since dead (-1 unknown, 8+ settled)
        int slotAlive[65];
        State() { for (int& a : slotAlive) a = -1; }
    };

    // ---- case statistics ----
    struct Stats {
        int presses = 0, shots = 0, hits = 0, misses = 0, nofire = 0, pending = 0, head = 0, killed = 0, latMax = 0, latMin = -1;
        int reasons[ShotLog::RCount] = {};
        int air = 0, spN = 0, ttpMed = -1, ttpMax = -1;
        float spMax = 0.f, spSum = 0.f, afterMax = 0.f;
        // presses: takeoff / landing ticks, apex window, predicted speed, fallbacks, wall points
        int takeoffP = 0, landingP = 0, windowP = 0, fallbackP = 0, wallP = 0, airNextP = 0, airNoWin = 0;
        float pspeedMax = 0.f, pspeedRatioMax = 0.f, pspeedErrMax = 0.f, predMin = -1.f, predMax = -1.f;
        // shots (ShotLog)
        int airShots = 0, airHits = 0, wallShots = 0, wallHits = 0, wallMisses = 0;
        int awN = 0, awLe1 = 0; float awErrMax = 0.f; double awErrSum = 0.0, awSigned = 0.0;
        // exact prediction + server truth (resolved shots)
        int predN = 0, agree = 0, predHits = 0, truthN = 0, truthMissing = 0, seedN = 0, seedMatch = 0;
        int lcChecked = 0, shootErrN = 0, lcFallbackN = 0, lateHits = 0, tpPresses = 0;
        int tclass[ShotLog::TCount] = {};
        float inaccErrMax = 0.f, spreadErrMax = 0.f;
        float lcHeadMax = 0.f, lcHeadP95 = 0.f, lcPosMax = 0.f, lcPosP95 = 0.f, lcAngMax = 0.f, lcAngP95 = 0.f;
        Diag::Counts why;                   // no-fire / miss reasons (tests/Diag.hpp)
        // anti-aim targets: head- / neck-aimed presses, those whose line meets another group
        // first (client capsules / the engine's autowall trace), the target's pose at the presses
        int headP = 0, neckP = 0, bodyFirst = 0, awFirstN = 0, awBodyFirst = 0, poseN = 0;
        float pPitchMin = 1e9f, pPitchMax = -1e9f, pYawRelMin = 1e9f, pYawRelMax = -1e9f;
        int firstGroups[11] = {};           // head- / neck-aimed presses by the group met first (0: none)
        int awGroups[11] = {};              // the same by the engine's trace (autowall hitgroup)
        // health drop per hit by the group the press's line met first (T64 neck damage): hits
        // that did not kill (n, min, max), kills (kill)
        struct GroupDrop { int n = 0, kill = 0, min = 0, max = 0; };
        GroupDrop drop[11];
    };
    // value at the 95th percentile (nearest rank) of v (sorted here), 0 for none
    inline float P95(std::vector<float>& v) {
        if (v.empty()) return 0.f;
        std::sort(v.begin(), v.end());
        size_t k = (size_t)ceil(0.95 * (double)v.size());
        return v[k ? k - 1 : 0];
    }
    // ---- movement stability (the [stab] line, stab_* metrics; tests/scripts/stability.txt) ----
    // Thresholds of the STABLE / UNSTABLE verdict. Every case with jumps: 2+ jumps measured and
    // the largest one-tick speed loss; with the auto-strafe on also: jumps kept (next takeoff
    // >= 98 % of the takeoff speed), air ticks that gain, ticks within 2 u/s of the strafer's own model, lost bhops
    // (grounded 2+ ticks), the heading error p95, the gain's coefficient of variation, and on
    // one-segment ticks the velocity change's direction vs the planned wish.
    constexpr float kStabKeepRatio = 0.98f;   // a jump "kept": next takeoff >= this x the takeoff speed
    constexpr float kStabModelTol  = 2.f;     // u/s: "model +-2u"
    constexpr double kStabMinGain  = 95.0;    // % of whole air ticks with d(v^2) > 0 (strafing)
    constexpr double kStabMinKept  = 95.0;    // % of jumps kept
    constexpr double kStabMinModel = 95.0;    // % of strafed air ticks within kStabModelTol
    constexpr double kStabMaxLost  = 5.0;     // % of jumps grounded 2+ ticks (strafing)
    constexpr double kStabMaxDrop  = 20.0;    // u/s: the largest one-tick speed loss
    constexpr double kStabMaxDirP95 = 10.0;   // deg: air heading error p95 (strafing)
    constexpr double kStabMaxCv    = 1.0;     // std / mean of d(v^2) per strafed air tick
    constexpr double kStabMaxWishP95 = 5.0;   // deg: one-segment ticks, velocity change vs the wish
    constexpr int    kStabMinJumps = 2;
    constexpr float  kLossMin      = 0.5f;    // u/s: a tick that lost more gets a speed-loss reason (tests/Diag.hpp)

    struct StabNums {
        double gain = -1.0, kept = -1.0, model = -1.0, cv = -1.0, lost = -1.0, ground = -1.0, drop = 0.0;
        double dirP95 = -1.0, wishP95 = -1.0, wishMax = -1.0;
        int jumps = 0, strafeTicks = 0, wishN = 0, dropKind = -1;
    };
    // The stability numbers stop at "bhop off" or the case's first expect (whichever comes first):
    // the ticks after them (the last landing without a jump, standing) are not the movement under test.
    inline void StabFreeze(CaseRun& c) { if (!c.stabFrozen) { c.stabSt = c.st; c.stabFrozen = true; } }
    inline const CaseRun::StrafeRun& StabSt(const CaseRun& c) { return c.stabFrozen ? c.stabSt : c.st; }
    inline StabNums StabCompute(const CaseRun::StrafeRun& st) {
        StabNums x;
        auto pct = [](int a, int n) { return n > 0 ? 100.0 * a / n : -1.0; };
        x.gain = pct(st.airPos, st.airN);
        x.kept = pct(st.keptOk, st.keptN);
        x.model = pct(st.modelOk, st.modelN);
        x.lost = pct(st.lostN, st.keptN);
        x.ground = pct(st.groundTicks, st.sampN);
        x.drop = st.dropMax; x.dropKind = st.dropKind;
        x.jumps = st.keptN; x.strafeTicks = st.ticks;
        if (st.dv2N > 1) {
            double m = st.dv2Sum / st.dv2N, var = st.dv2Sq / st.dv2N - m * m;
            x.cv = m > 0.0 ? sqrt(var > 0.0 ? var : 0.0) / m : -1.0;
        }
        if (!st.adirVals.empty()) { std::vector<float> v = st.adirVals; x.dirP95 = P95(v); }
        if (!st.wishVals.empty()) {
            std::vector<float> v = st.wishVals; x.wishP95 = P95(v); x.wishMax = v.back(); x.wishN = (int)v.size();
        }
        return x;
    }
    // Speed lost in the case, by why (tests/Diag.hpp ClassifyLoss): the top 3 and the worst tick
    // (speed before / after, what the tick before sent). "" when nothing lost > kLossMin.
    inline std::string LossWhy(const CaseRun::StrafeRun& st) {
        int total = 0;
        for (int n : st.lossN) total += n;
        if (!total) return {};
        std::string o = "speed lost on " + std::to_string(total) + " tick(s): " + Diag::Top3(st.lossN, Diag::kLossNames, Diag::LsCount, total);
        const auto& w = st.lossWorst;
        if (w.tick >= 0) {
            char b[400];
            int k = snprintf(b, sizeof(b), "; worst tick %d: %.1f -> %.1f u/s (%s, %s -> %s, ground run %d", w.tick, w.from, w.to,
                             w.why >= 0 && w.why < Diag::LsCount ? Diag::kLossNames[w.why] : "?", w.airBefore ? "air" : "ground",
                             w.gr ? "ground" : "air", w.groundRun);
            if (w.tOk && k > 0 && k < (int)sizeof(b)) {
                const Diag::TickInfo& t = w.t;
                static const char* kBhop[] = { "release", "press ground", "press air", "repress", "hold" };
                k += snprintf(b + k, sizeof(b) - k, "; tick before: sent %d, steps %d (%d borrowed), jump bit %d step %d@%.2f, bhop %s@%.2f, "
                              "strafer '%s' segs %d/%d pool %d%s, aa %d, restores %ld, steps dropped %ld, alloc short %ld",
                              t.ok ? 1 : 0, t.cmd.steps, t.cmd.borrowed, t.cmd.jumpBit ? 1 : 0, t.cmd.jumpStep ? 1 : 0, t.cmd.jumpWhen,
                              t.bhopMode >= 0 && t.bhopMode <= 4 ? kBhop[t.bhopMode] : "?", t.bhopWhen, t.strafeWhy ? t.strafeWhy : "-",
                              t.segs, t.want, t.pool, t.capped ? " capped" : "", t.aa ? 1 : 0, t.restores, t.dropped, t.allocShort);
            }
            if (k > 0 && k < (int)sizeof(b)) snprintf(b + k, sizeof(b) - k, ")");
            o += b;
        }
        return o;
    }
    // STABLE (true) or UNSTABLE with the reasons in `why`.
    inline bool StabVerdict(const StabNums& x, std::string& why) {
        char b[96];
        auto bad = [&](const char* fmt, double v, double lim) { snprintf(b, sizeof(b), fmt, v, lim); if (!why.empty()) why += ", "; why += b; };
        if (x.jumps < kStabMinJumps) bad("%.0f jumps measured < %.0f", x.jumps, kStabMinJumps);
        if (x.drop > kStabMaxDrop) bad("drop %.1f u/s > %.0f", x.drop, kStabMaxDrop);
        // strafe off: W-only hops settle where a landing's friction equals the ground speed-up
        // (~140 u/s, +-4 a jump), so "kept" and "lost" only mean something with the strafer on
        if (x.strafeTicks > 0) {
            if (x.jumps >= kStabMinJumps && x.kept < kStabMinKept) bad("jumps kept %.1f%% < %.0f%%", x.kept, kStabMinKept);
            if (x.gain < kStabMinGain) bad("gain+ %.1f%% < %.0f%%", x.gain, kStabMinGain);
            if (x.model < kStabMinModel) bad("model %.1f%% < %.0f%%", x.model, kStabMinModel);
            if (x.jumps >= kStabMinJumps && x.lost > kStabMaxLost) bad("lost %.1f%% > %.0f%%", x.lost, kStabMaxLost);
            if (x.dirP95 > kStabMaxDirP95) bad("dir p95 %.1f > %.0f deg", x.dirP95, kStabMaxDirP95);
            if (x.cv > kStabMaxCv || x.cv < 0.0) bad("cv %.2f > %.2f", x.cv, kStabMaxCv);
            if (x.wishN >= 10 && x.wishP95 > kStabMaxWishP95) bad("wish p95 %.1f > %.0f deg", x.wishP95, kStabMaxWishP95);
        }
        return why.empty();
    }
    inline std::string StabLine(const CaseRun& c) {
        StabNums x = StabCompute(StabSt(c));
        std::string why;
        bool ok = StabVerdict(x, why);
        static const char* kKind[] = { "air", "takeoff", "ground" };
        char b[640];
        int o = snprintf(b, sizeof(b), "[stab] %s: gain+ %.1f%% | jumps kept %.0f%% (%d) | model +-2u %.1f%% | cv %.2f | lost %.0f%% | ground %.1f%% | drop max %.1f u/s (%s) | dir p95 %.1f",
                         c.name.c_str(), x.gain, x.kept, x.jumps, x.model, x.cv, x.lost, x.ground, x.drop,
                         x.dropKind >= 0 && x.dropKind <= 2 ? kKind[x.dropKind] : "-", x.dirP95);
        if (x.wishN > 0 && o > 0 && o < (int)sizeof(b)) o += snprintf(b + o, sizeof(b) - o, " | wish p95 %.1f max %.1f (%d)", x.wishP95, x.wishMax, x.wishN);
        if (o > 0 && o < (int)sizeof(b)) o += snprintf(b + o, sizeof(b) - o, " | %s%s%s%s", ok ? "STABLE" : "UNSTABLE", ok ? "" : " (", why.c_str(), ok ? "" : ")");
        if (!c.marked && o > 0 && o < (int)sizeof(b)) snprintf(b + o, sizeof(b) - o, " [no mark: from the case start]");
        std::string line = b;
        if (!ok) {   // why it is unstable: the speed lost, by reason (tests/Diag.hpp)
            const CaseRun::StrafeRun& st = StabSt(c);
            int total = 0; for (int n : st.lossN) total += n;
            if (total) line += " why: " + Diag::Top3(st.lossN, Diag::kLossNames, Diag::LsCount, total);
        }
        return line;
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
                    if (x.latMin < 0 || s.latency < x.latMin) x.latMin = s.latency;
                    break;
                default:
                    ++x.shots; ++x.misses;
                    if (s.wallMiss) ++x.wallMisses;
                    else if (s.reason >= 0 && s.reason < ShotLog::RCount) ++x.reasons[s.reason];
                    if (s.tclass > 0 && s.tclass < ShotLog::TCount) ++x.tclass[s.tclass];
                    break;
            }
            bool shot = s.state != ShotLog::Pending && s.state != ShotLog::NoFire;
            if (shot && s.in.air)  { ++x.airShots;  if (s.state == ShotLog::Hit) ++x.airHits; }
            if (shot && s.in.wall) { ++x.wallShots; if (s.state == ShotLog::Hit) ++x.wallHits; }
            // autowall prediction vs the health the bot lost (hits that did not kill)
            if (s.state == ShotLog::Hit && !s.killed && s.dmg > 0 && s.in.dmg >= 0.f) {
                float e = s.in.dmg - (float)s.dmg;
                ++x.awN; x.awSigned += e; x.awErrSum += fabsf(e);
                x.awErrMax = fmaxf(x.awErrMax, fabsf(e));
                if (fabsf(e) <= 1.f) ++x.awLe1;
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
            if (p.groundNow && p.groundAfter == 0) ++x.takeoffP;
            if (!p.groundNow && p.groundAfter == 1) ++x.landingP;
            if (p.window) ++x.windowP;
            if (p.airNext) { ++x.airNextP; if (!p.window) ++x.airNoWin; }
            if (p.fallback) ++x.fallbackP;
            if (p.wall) ++x.wallP;
            x.pspeedMax = fmaxf(x.pspeedMax, p.pspeed);
            if (p.after >= 0.f && p.pspeed >= 0.f) x.pspeedErrMax = fmaxf(x.pspeedErrMax, fabsf(p.pspeed - p.after));
            if (p.vmax > 1.f) x.pspeedRatioMax = fmaxf(x.pspeedRatioMax, p.pspeed / p.vmax);
            if (p.dmg >= 0.f) {
                x.predMin = x.predMin < 0.f ? p.dmg : fminf(x.predMin, p.dmg);
                x.predMax = fmaxf(x.predMax, p.dmg);
            }
            if (p.air) ++x.air;
            x.spMax = fmaxf(x.spMax, p.speed); x.spSum += p.speed; ++x.spN;
            x.afterMax = fmaxf(x.afterMax, p.after);
            if (p.toPress >= 0) ttp.push_back(p.toPress);
            if (p.aimHb == Ragebot::HbHead || p.aimHb == Ragebot::HbNeck) {
                int aimed = Ragebot::AimGroup(p.aimHb);
                ++(p.aimHb == Ragebot::HbHead ? x.headP : x.neckP);
                // another group first, not the head (a neck point may meet it first) nor none
                if (p.firstGroup > 1 && p.firstGroup != aimed) ++x.bodyFirst;
                ++x.firstGroups[p.firstGroup >= 1 && p.firstGroup <= 10 ? p.firstGroup : 0];
                if (p.awGroup >= 0) {
                    ++x.awGroups[p.awGroup <= 10 ? p.awGroup : 0];
                    // the engine's trace reports a neck hit as group 2 (chest, rage_neck_dmg.txt):
                    // it can't tell neck-first from chest-first, so neck presses stay out of aw_body_first
                    if (aimed == 1) { ++x.awFirstN; if (p.awGroup != 1) ++x.awBodyFirst; }
                }
            }
            if (std::isfinite(p.bPitch)) {
                ++x.poseN;
                x.pPitchMin = fminf(x.pPitchMin, p.bPitch); x.pPitchMax = fmaxf(x.pPitchMax, p.bPitch);
                x.pYawRelMin = fminf(x.pYawRelMin, p.bYawRel); x.pYawRelMax = fmaxf(x.pYawRelMax, p.bYawRel);
            }
        }
        std::sort(ttp.begin(), ttp.end());
        if (!ttp.empty()) { x.ttpMed = ttp[ttp.size() / 2]; x.ttpMax = ttp.back(); }
        for (int i = start; i < count; ++i) {   // health drop per hit by the first group (press of the same tick)
            const ShotLog::Shot& s = ShotLog::g_shots[i];
            if (s.state != ShotLog::Hit) continue;
            int g = -1;
            for (const Press& p : S.cur.presses) if (p.tick == s.in.tick) { g = p.firstGroup; break; }
            if (g < 1 || g > 10) continue;
            Stats::GroupDrop& d = x.drop[g];
            if (s.killed) { ++d.kill; continue; }
            if (s.dmg <= 0) continue;
            d.min = d.n && d.min < s.dmg ? d.min : s.dmg; d.max = d.max > s.dmg ? d.max : s.dmg; ++d.n;
        }
        x.why = Diag::Count(start, count);
        return x;
    }
    inline float HitRate(const Stats& x) { return x.shots ? 100.f * x.hits / x.shots : 0.f; }

    // The bot's eye pitch (m_angEyeAngles.x, + = down) and how far its eye yaw is turned off the
    // line from it to `local` (0 = facing us, 180 = its back to us). False without a pawn.
    inline bool BotPose(uintptr_t local, uintptr_t pawn, float& pitch, float& yawRel) {
        if (!local || !pawn) return false;
        Vector3 ea = Read<Vector3>(pawn + EO::m_angEyeAngles);
        if (!std::isfinite(ea.x) || !std::isfinite(ea.y)) return false;
        float toUs = Aimbot::CalcAngle(GetAbsOrigin(pawn), GetAbsOrigin(local)).y;
        pitch = ea.x;
        yawRel = fabsf(Aimbot::AngleDiff(ea.y, toUs));
        return true;
    }

    // The hit group the line eye -> point enters first on the target's capsules (client
    // model, the press tick's capsule cache): what a bullet along it registers. -1 none.
    inline int FirstGroup(uintptr_t pawn, int tick, const Vector3& eye, const Vector3& point) {
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = pawn ? Skeleton::HitboxPointsAt(pawn, tick, caps, Skeleton::kMaxBoxes) : 0;
        Vector3 d = point - eye;
        float len = d.Length();
        if (n <= 0 || !(len > 1.f)) return -1;
        int i = Ragebot::FirstCapsule(eye, d * (1.f / len), len + 64.f, caps, n);
        return i >= 0 ? caps[i].group : -1;
    }

    // A capsule centre of the bot's head (HbHead) or chest (HbChest): the ragebot's own points.
    inline bool BotPoint(uintptr_t pawn, const Vector3& eye, int hb, Vector3& p, int& group) {
        int save = g_cfg.rage_hitboxes;
        g_cfg.rage_hitboxes = 1 << hb;
        Ragebot::Point pts[Ragebot::kMaxPoints];
        int n = Ragebot::BuildPoints(pawn, eye, false, pts, Ragebot::kMaxPoints);
        g_cfg.rage_hitboxes = save;
        if (n <= 0) return false;
        p = pts[0].pos; group = pts[0].group;
        return true;
    }
    // Autowall right now from our eye to the bot's head / chest centre.
    struct AwNow { bool ok; float dmg, open, us; int walls, hg; };
    inline AwNow AwAt(const Run& r, int hb) {
        AwNow o{};
        uintptr_t pawn = 0;
        if (!r.local || !r.ctx || !EnemySlot(r.local, pawn)) return o;
        if (!Autowall::Begin(r.local, r.ctx->weapon)) return o;
        Vector3 eye = EyePos(r.local), p; int group = 0;
        if (!BotPoint(pawn, eye, hb, p, group)) return o;
        LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
        o.dmg = Autowall::Damage(eye, p, pawn, o.hg, o.walls);
        QueryPerformanceCounter(&t1);
        o.us = (float)((double)(t1.QuadPart - t0.QuadPart) * 1e6 / (double)f.QuadPart);
        o.open = Autowall::OpenDamage(eye, p, pawn, group);
        o.ok = true;
        return o;
    }

    // The step-object pool and the open arena (apart: MSVC limits the length of an else-if chain).
    inline bool MetricArenaPool(const State& S, const std::string& m, double& v) {
        const CaseRun& c = S.cur;
        // auto-strafe's step-object pool (features/Movement.hpp g_strafePool / g_strafeCapped)
        if (m == "strafe_pool_capped") v = c.st.capped;
        else if (m == "strafe_free_ticks") v = c.st.freeTicks;
        else if (m == "strafe_uncapped_short") v = c.st.uncappedShort;
        else if (m == "strafe_pool_unused") v = c.st.poolUnused;
        else if (m == "strafe_segs_min_free") v = c.st.freeTicks ? c.st.segMinFree : -1.0;
        else if (m == "strafe_pool_min") v = c.st.poolN ? c.st.poolMin : -1.0;
        else if (m == "strafe_pool_max") v = c.st.poolN ? c.st.poolMax : -1.0;
        else if (m == "strafe_pool_avg") v = c.st.poolN ? (double)c.st.poolSum / c.st.poolN : -1.0;
        // segments the pool allowed (min(spare objects, wanted)) minus the ones planned, per tick on
        // average: 0 = the strafer used every object it could
        else if (m == "strafe_pool_gap") v = c.st.poolN ? (double)(c.st.usableSum - c.st.segSum) / c.st.poolN : -1.0;
        // open arena (tests/Arena.hpp): on / passed its check at the radius asked for, its smallest
        // clearance and the one along its open direction, re-centres in this case, retries in this run
        else if (m == "arena_on") v = S.arenaOn ? 1.0 : 0.0;
        else if (m == "arena_ok") v = S.arenaOn && S.arenaOk ? 1.0 : 0.0;
        else if (m == "arena_clear") v = S.arenaOn ? S.arena.clear : 0.0;
        else if (m == "arena_reach") v = S.arenaOn ? S.arena.clearYaw : 0.0;
        else if (m == "arena_resets") v = c.arenaResets;
        else if (m == "env_retries") v = S.envRetries;
        else return false;
        return true;
    }

    // chams test hooks set like settings (`set chams_test_missing 1`): not in the config, off at
    // every script start. nullptr = not a test hook.
    inline std::atomic<int>* ChamsTestHook(const std::string& name) {
        if (name == "chams_test_missing") return &Chams::g_testMissing;   // the overlay is a material with a missing texture (1; 2 with a fallback; 3 a missing g_tMask2)
        if (name == "chams_test_noflat")  return &Chams::g_testNoFlat;    // the Flat material counts as unavailable
        if (name == "chams_test_slow")    return &Chams::g_testSlow;      // remade pairs read "still loading" for 1 s
        return nullptr;
    }

    // chams (features/Chams.hpp): draws since the case start / mark, state now
    inline bool MetricChams(const State& S, const std::string& m, double& v) {
        const CaseRun& c = S.cur;
        if (m == "chams_enemy_draws") v = Chams::g_enemyDraws.load() - c.chE0;
        else if (m == "chams_team_draws") v = Chams::g_teamDraws.load() - c.chT0;
        else if (m == "chams_xqz_draws") v = Chams::g_xqzDraws.load() - c.chX0;
        else if (m == "chams_draws_frame") v = Chams::g_drawsFrame.load();
        else if (m == "chams_hooked") v = Chams::g_installed ? 1.0 : 0.0;
        else if (m == "chams_material_ok") v = Chams::g_matOk.load();
        else if (m == "chams_owner_ok") v = Chams::g_ownerOk.load() ? 1.0 : 0.0;
        else if (m == "chams_active") v = Chams::g_active.load() ? 1.0 : 0.0;
        else if (m == "chams_entities") v = Chams::g_entities.load();
        else if (m == "chams_enemies") v = Chams::g_enemies.load();
        else if (m == "chams_mates") v = Chams::g_mates.load();
        else if (m == "chams_styles_ok") { int k = 0; for (auto& s : Chams::g_styleOk) k += s.load() ? 1 : 0; v = k; }
        else if (m == "chams_style_ok") { int s = g_cfg.chams_material; v = s >= 0 && s < Chams::StyleCount && Chams::g_styleOk[s].load() ? 1.0 : 0.0; }
        else if (m == "chams_passes") v = Chams::g_passes.load();
        else if (m == "chams_col_r") v = Chams::g_colShown.load() & 0xFF;
        else if (m == "chams_col_g") v = (Chams::g_colShown.load() >> 8) & 0xFF;
        else if (m == "chams_col_b") v = (Chams::g_colShown.load() >> 16) & 0xFF;
        else if (m == "chams_col_a") v = (Chams::g_colShown.load() >> 24) & 0xFF;
        else if (m == "chams_col_changes") v = Chams::g_colChanges.load() - c.chCC0;
        else if (m == "chams_remade") v = Chams::g_remade.load() - c.chR0;
        else if (m == "chams_ov_draws") v = Chams::g_ovDraws.load() - c.chO0;
        else if (m == "chams_ov_xqz_draws") v = Chams::g_ovXqzDraws.load() - c.chOX0;
        else if (m == "chams_orig_draws") v = Chams::g_origDraws.load() - c.chOr0;
        else if (m == "chams_ov_col_changes") v = Chams::g_ovColChanges.load() - c.chOC0;
        else if (m == "chams_tex_missing") v = Chams::g_texMissing.load() - c.chTM0;
        else if (m == "chams_ov_passes") v = Chams::g_ovPasses.load();
        else if (m == "chams_ov_ok") { int o = g_cfg.chams_ov_type; v = o >= 0 && o < Chams::OverlayCount && Chams::g_ovOk[o].load() ? 1.0 : 0.0; }
        else if (m == "chams_ovs_ok") { int k = 0; for (auto& o : Chams::g_ovOk) k += o.load() ? 1 : 0; v = k; }
        else if (m == "chams_ov_col_r") v = Chams::g_ovColShown.load() & 0xFF;
        else if (m == "chams_ov_col_g") v = (Chams::g_ovColShown.load() >> 8) & 0xFF;
        else if (m == "chams_ov_col_b") v = (Chams::g_ovColShown.load() >> 16) & 0xFF;
        else if (m == "chams_textures_ok") v = Chams::g_texturesOk.load();
        else if (m == "chams_tex_check") v = Chams::g_texCheck.load() ? 1.0 : 0.0;
        else if (m == "chams_test_missing") v = Chams::g_testMissing.load();
        else if (m == "strafe_yaw_ref") v = Movement::g_testYawRef;
        else if (m == "chams_test_noflat") v = Chams::g_testNoFlat.load();
        else if (m == "chams_test_slow") v = Chams::g_testSlow.load();
        else if (m == "chams_remake_live") v = Chams::g_remakeLive.load() - c.chRL0;
        else if (m == "chams_remake_pending") v = Chams::g_remakePending.load();
        else if (m == "chams_pairs_made") v = Chams::g_pairsMade.load() - c.chPM0;
        // T44 B6/B7: absolute counts since injection (no mark), and the pairs made before the case
        else if (m == "chams_pairs_total") v = Chams::g_pairsMade.load();
        else if (m == "chams_pairs_at_case") v = c.chPM0Case;
        else if (m == "chams_remade_total") v = Chams::g_remade.load();
        else if (m == "chams_layers") v = Chams::g_layers.load();
        else if (m == "chams_views") v = Chams::g_views.load();
        else if (m == "chams_layers_other") v = Chams::g_layersOther.load();
        else if (m == "chams_color_ok") v = Chams::g_colorOk.load();
        else if (m == "chams_owner_fail") v = Chams::g_ownerFail.load() ? 1.0 : 0.0;
        else return false;
        return true;
    }

    // A metric with nothing measured behind it (loss.* / loss_n / loss_worst with no sampled
    // tick, nofire.* with no press): expect fails it as "metric unavailable" instead of
    // comparing a 0 that was never measured (T44 R1-5).
    constexpr ULONGLONG kSetupWaitMaxMs = 40000;   // "setup": the warmup freeze time + a live pawn, at most (VSetup)
    inline const double kNoSamples = std::numeric_limits<double>::quiet_NaN();
    inline bool NoSamples(double v) { return std::isnan(v); }
    // Averages, maxima, rates and fractions mean nothing with no samples behind them (review M6,
    // README "metric unavailable"): MetricRaw gives 0 / -1 / -9999 then, which an upper bound
    // ("dir_err_avg <= 9.5", "lc_head_max <= 0.25") passed. Metric reads kNoSamples for them when
    // their sample count is 0, so expect fails "metric unavailable" whatever the operator.
    enum SampleSrc { SsPresses, SsAw, SsErr, SsDec, SsAlive, SsHits, SsSpN, SsDir, SsBot, SsStTicks, SsAdir,
                     SsVg, SsGround, SsLc, SsDv2, SsGain, SsVgGain };
    struct SampleReq { const char* metric; SampleSrc src; };
    inline const SampleReq kSampleReqs[] = {
        { "nofire_rate", SsPresses },
        { "aw_err_avg", SsAw }, { "aw_err_max", SsAw }, { "aw_signed_avg", SsAw },
        { "model_err_avg", SsErr }, { "model_err_max", SsErr },
        { "dec_us_avg", SsDec }, { "rage_aw_per_dec", SsDec },
        { "speed_avg", SsAlive }, { "air_frac", SsAlive }, { "duck_frac", SsAlive }, { "walking_frac", SsAlive },
        { "headrate", SsHits },
        { "speed_at_press_avg", SsSpN }, { "speed_at_press_max", SsSpN },
        { "along_speed_avg", SsDir }, { "dir_err_avg", SsDir }, { "dir_err_max", SsDir },
        { "bot_duck_frac", SsBot }, { "bot_air_frac", SsBot },
        { "strafe_model_err_max", SsStTicks }, { "strafe_segs_avg", SsStTicks }, { "strafe_segs_min", SsStTicks },
        { "air_dir_err_avg", SsAdir }, { "air_dir_err_max", SsAdir },
        { "vg_speed_err_max", SsVg },
        { "ground_ticks_max", SsGround }, { "ground_ticks_avg", SsGround },
        { "lc_head_max", SsLc }, { "lc_head_p95", SsLc }, { "lc_pos", SsLc }, { "lc_pos_max", SsLc }, { "lc_pos_p95", SsLc },
        { "lc_ang", SsLc }, { "lc_ang_max", SsLc }, { "lc_ang_p95", SsLc },
        { "dv2_air_avg", SsDv2 }, { "dv2_air_min", SsDv2 },
        { "jump_gain_avg", SsGain },
        { "vg_gain_avg", SsVgGain }, { "vg_gain_min", SsVgGain },
    };
    // The sample count behind metric m (-1: not a metric that needs one).
    inline double MetricSamples(const State& S, const std::string& m) {
        const SampleReq* q = nullptr;
        for (const auto& k : kSampleReqs) if (m == k.metric) { q = &k; break; }
        if (!q) return -1.0;
        const CaseRun& c = S.cur;
        switch (q->src) {
        case SsErr:     return c.errN;
        case SsDec:     return (double)(Ragebot::g_decN - S.cur.dec0);
        case SsAlive:   return c.aliveTicks;
        case SsDir:     return c.dirN;
        case SsBot:     return c.botSamples;
        case SsStTicks: return c.st.ticks;
        case SsAdir:    return c.st.adirN;
        case SsVg:      return c.st.vgN;
        case SsGround:  return c.st.groundN;
        case SsDv2:     return c.st.dv2N;
        case SsGain:    return c.st.gainN;
        case SsVgGain:  return c.st.vgGainN;
        default: break;
        }
        Stats x = Compute(S);
        switch (q->src) {
        case SsPresses: return x.presses;
        case SsAw:      return x.awN;
        case SsHits:    return x.hits - x.killed;
        case SsSpN:     return x.spN;
        case SsLc:      return x.lcChecked;
        default:        return -1.0;
        }
    }
    inline bool MetricRaw(const State& S, const Run& r, const std::string& m, double& v);
    inline bool Metric(const State& S, const Run& r, const std::string& m, double& v) {
        if (!MetricRaw(S, r, m, v)) return false;
        if (!NoSamples(v) && MetricSamples(S, m) == 0.0) v = kNoSamples;
        return true;
    }
    inline bool MetricRaw(const State& S, const Run& r, const std::string& m, double& v) {
        if (MetricArenaPool(S, m, v)) return true;
        if (MetricChams(S, m, v)) return true;
        if (Bt::Metric(S, r.local, m, v)) return true;
        if (Ctr::Metric(S, m, v)) return true;
        if (Wld::Metric(m, v)) return true;
        if (MetricSkins(r.client, r.local, m, v)) return true;
        if (BoneDiff::Metric(m, v)) return true;
        Stats x = Compute(S);
        const CaseRun& c = S.cur;
        // autowall now
        if (m.compare(0, 3, "aw_") == 0 && m.compare(0, 7, "aw_err_") != 0 && m != "aw_signed_avg") {
            if (m == "aw_ok") { v = Autowall::Ok() ? 1.0 : 0.0; return true; }
            if (m == "aw_fuzz") {
                // 500 random rays from the eye at the bot (any direction): no exception, still on
                uintptr_t pawn = 0;
                v = 0.0;
                if (!r.local || !r.ctx || !EnemySlot(r.local, pawn) || !Autowall::Begin(r.local, r.ctx->weapon)) return true;
                Vector3 eye = EyePos(r.local);
                uint32_t seed = 12345u;
                auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.f; };
                int hg = 0, walls = 0;
                for (int i = 0; i < 500 && Autowall::Ok(); ++i) {
                    float yaw = rnd() * 6.2831853f, pitch = (rnd() - 0.5f) * 3.1f;
                    Vector3 d(cosf(pitch) * cosf(yaw), cosf(pitch) * sinf(yaw), sinf(pitch));
                    Autowall::Damage(eye, eye + d * 512.f, pawn, hg, walls);
                }
                v = Autowall::Ok() ? 1.0 : 0.0;
                return true;
            }
            bool head = m.find("head") != std::string::npos;
            if (m == "aw_us") {
                AwNow a = AwAt(r, Ragebot::HbHead), b = AwAt(r, Ragebot::HbChest);
                v = (a.ok && b.ok) ? (a.us + b.us) / 2.0 : -1.0;
                return true;
            }
            AwNow a = AwAt(r, head ? Ragebot::HbHead : Ragebot::HbChest);
            if (!a.ok) { v = -1.0; return true; }
            if (m.compare(0, 8, "aw_open_") == 0) v = a.open;
            else if (m.compare(0, 9, "aw_ratio_") == 0) v = a.open > 0.f ? a.dmg / a.open : -1.0;
            else if (m.compare(0, 9, "aw_walls_") == 0) v = a.walls;
            else if (m.compare(0, 6, "aw_hg_") == 0) v = a.hg;
            else v = a.dmg;
            return true;
        }
        auto botNow = [&](uintptr_t& pawn) { return r.local && EnemySlot(r.local, pawn); };
        uintptr_t bp = 0;
        // classic strafe and anti-aim camera metrics: their own chain (the one below is at
        // MSVC's nesting limit, C1061)
        {
            bool hit = true;
            if (m == "strafe_classic_ticks") v = Movement::g_strafeClassicTicks - c.st.classic0;
            else if (m == "strafe_classic_turns") v = Movement::g_strafeClassicTurns - c.st.turns0;
            else if (m == "subtick_view_angles") v = Movement::SubtickViewAngles();
            // anti-aim camera (features/AntiAim.hpp): restores, mid-command restores, frames with a fake in the camera
            else if (m == "aa_restores") v = AntiAim::g_restores - c.st.aaRest0;
            else if (m == "aa_cam_leaks") v = AntiAim::g_camLeaks - c.st.aaLeak0;
            else if (m == "aa_leak_frames") v = AntiAim::g_leakFrames - c.st.aaFrames0;
            else if (m == "aa_view_fixes") v = AntiAim::g_viewFixes - c.st.aaView0;
            else if (m == "aa_drawn_leaks") v = AntiAim::g_drawnLeaks - c.st.aaDrawn0;
            else if (m == "aa_drawn_real") v = AntiAim::g_drawnReal - c.st.aaDrawnReal0;
            else if (m == "view_pitch_absmax") v = c.st.pitchAbsMax;
            else hit = false;
            if (hit) return true;
        }
        // online log (features/OnlineLog.hpp): its shot / outcome lines this case, and how far they
        // are from the shot log's own count (presses, hits, misses): their own chain (C1061)
        {
            bool hit = true;
            long ls = OnlineLog::g_shots - c.ologShots0, lh = OnlineLog::g_hits - c.ologHits0;
            long lm = OnlineLog::g_misses - c.ologMiss0, ln = OnlineLog::g_nofire - c.ologNoFire0;
            if (m == "olog_on") v = g_cfg.online_log ? 1.0 : 0.0;
            else if (m == "olog_shots") v = ls;
            else if (m == "olog_hits") v = lh;
            else if (m == "olog_misses") v = lm;
            else if (m == "olog_nofire") v = ln;
            else if (m == "olog_unknown") v = OnlineLog::g_unknown - c.ologUnk0;
            else if (m == "olog_headers") v = OnlineLog::g_headers;
            // misses by the online log's reason this case (olog_reason.spread, .recoil, .inaccuracy,
            // .resolver, ...), olog_acc_misses = spread + recoil + inaccuracy (T71 misslabel.txt)
            else if (m.compare(0, 12, "olog_reason.") == 0) {
                int k = -1;
                for (int i = 0; i < OnlineLog::RCount; ++i) if (m.compare(12, std::string::npos, OnlineLog::kReasonNames[i]) == 0) k = i;
                if (k < 0) return false;
                v = OnlineLog::g_reason[k] - c.ologReason0[k];
            }
            else if (m == "olog_acc_misses") {
                long a = 0;
                for (int k : { (int)OnlineLog::RSpread, (int)OnlineLog::RRecoil, (int)OnlineLog::RInacc }) a += OnlineLog::g_reason[k] - c.ologReason0[k];
                v = a;
            }
            else if (m == "olog_shot_err" || m == "olog_hit_err" || m == "olog_miss_err" || m == "olog_nofire_err") {
                Stats x = Compute(S);
                long a = m == "olog_shot_err" ? ls : m == "olog_hit_err" ? lh : m == "olog_miss_err" ? lm : ln;
                long b = m == "olog_shot_err" ? x.presses : m == "olog_hit_err" ? x.hits : m == "olog_miss_err" ? x.misses : x.nofire;
                v = (double)(a > b ? a - b : b - a);
            }
            else hit = false;
            if (hit) return true;
        }
        // anti-aim target metrics: their own chain too (C1061)
        {
            bool hit = true;
            // anti-aim targets (rage_aa_target.txt): the bot's pose now / over the case's ticks / at
            // the presses, and head-aimed presses whose line meets another hit group first
            if (m == "bot_pitch" || m == "bot_yaw_rel") {
                float bp2 = 0.f, by2 = 0.f;
                v = botNow(bp) && BotPose(r.local, bp, bp2, by2) ? (m == "bot_pitch" ? bp2 : by2) : kNoSamples;
            }
            else if (m == "bot_pitch_min") v = c.botAngN ? c.botPitchMin : kNoSamples;
            else if (m == "bot_pitch_max") v = c.botAngN ? c.botPitchMax : kNoSamples;
            else if (m == "bot_yaw_rel_min") v = c.botAngN ? c.botYawRelMin : kNoSamples;
            else if (m == "bot_yaw_rel_max") v = c.botAngN ? c.botYawRelMax : kNoSamples;
            else if (m == "press_pitch_min") v = x.poseN ? x.pPitchMin : kNoSamples;
            else if (m == "press_pitch_max") v = x.poseN ? x.pPitchMax : kNoSamples;
            else if (m == "press_yaw_rel_min") v = x.poseN ? x.pYawRelMin : kNoSamples;
            else if (m == "press_yaw_rel_max") v = x.poseN ? x.pYawRelMax : kNoSamples;
            else if (m == "head_presses") v = x.headP;
            else if (m == "neck_presses") v = x.neckP;
            else if (m == "body_first") v = x.headP + x.neckP ? x.bodyFirst : kNoSamples;
            else if (m == "body_first_n") v = x.bodyFirst;
            else if (m.compare(0, 5, "drop_") == 0) {   // drop_<head|neck|chest>_<n|kill|min|max>: health drop by first group
                size_t u = m.find('_', 5);
                std::string gn = u == std::string::npos ? "" : m.substr(5, u - 5), f = u == std::string::npos ? "" : m.substr(u + 1);
                int g = gn == "head" ? 1 : gn == "chest" ? 2 : gn == "stomach" ? 3 : gn == "neck" ? 8 : -1;
                if (g < 0 || (f != "n" && f != "kill" && f != "min" && f != "max")) hit = false;
                else {
                    const Stats::GroupDrop& d = x.drop[g];
                    v = f == "n" ? d.n : f == "kill" ? d.kill : (d.n ? (f == "min" ? d.min : d.max) : kNoSamples);
                }
            }   // the same, 0 without a head / neck press (hold-fire cases)
            else if (m == "aw_first_n") v = x.awFirstN;
            else if (m == "aw_body_first") v = x.awFirstN ? x.awBodyFirst : kNoSamples;
            else if (m == "body_hits") v = x.hits - x.head - x.killed;
            else if (m == "group_rejects") v = (double)(Ragebot::g_groupRejects - c.groupRej0);
            else if (m == "enemy_bots" || m == "mate_bots") {   // live pawns on the other team / ours (not us), now
                int team = r.local ? Read<uint8_t>(r.local + EO::m_iTeamNum) : 0, en = 0, mt = 0;
                for (int i = 1; i <= 64; ++i) {
                    uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                    if (!p || p == r.local || !IsAlive(p)) continue;
                    if (Read<uint8_t>(p + EO::m_iTeamNum) != team) ++en; else ++mt;
                }
                v = m == "enemy_bots" ? en : mt;
            }
            else if (m == "esp_drawn" || m == "esp_mates_drawn") {   // players in the last ESP frame (ESPTest) / of them, on our team
                auto f = std::make_unique<ESPTest::Frame>();
                ESPTest::Snapshot(*f);
                int team = r.local ? Read<uint8_t>(r.local + EO::m_iTeamNum) : -1, mt = 0;
                for (int k = 0; k < f->n; ++k)
                    if (f->rec[k].pawn && Read<uint8_t>(f->rec[k].pawn + EO::m_iTeamNum) == team) ++mt;
                v = m == "esp_drawn" ? f->n : mt;
            }
            else hit = false;
            if (hit) return true;
        }
        if (m == "air_ticks") v = c.airTicks;               else if (m == "duck_ticks") v = c.duckTicks;
        else if (m == "walking_ticks") v = c.walkingTicks;  else if (m == "takeoffs") v = c.takeoffs;
        else if (m == "landings") v = c.landings;           else if (m == "alive_ticks") v = c.aliveTicks;
        else if (m == "speed_max") v = c.spMax;             else if (m == "speed_avg") v = c.aliveTicks ? c.spSum / c.aliveTicks : 0.0;
        else if (m == "speed_ratio_max") v = c.spRatioMax;
        else if (m == "dir_err_avg") v = c.dirN ? c.dirSum / c.dirN : -1.0;
        else if (m == "dir_err_max") v = c.dirN ? c.dirMax : -1.0;
        else if (m == "along_speed_avg") v = c.dirN ? c.alongSum / c.dirN : 0.0;
        else if (m == "dir_n") v = c.dirN;
        // auto-strafe (-1 / -9999 = no such tick / jump)
        else if (m == "strafe_ticks") v = c.st.ticks;
        else if (m == "strafe_segs_avg") v = c.st.ticks ? (double)c.st.segSum / c.st.ticks : -1.0;
        else if (m == "strafe_segs_min") v = c.st.ticks ? c.st.segMin : -1.0;
        else if (m == "steps_max") v = c.st.stepsMax;
        else if (m == "dv2_air_avg") v = c.st.dv2N ? c.st.dv2Sum / c.st.dv2N : -9999.0;
        else if (m == "dv2_air_min") v = c.st.dv2N ? c.st.dv2Min : -9999.0;
        else if (m == "dv2_air_n") v = c.st.dv2N;
        else if (m == "air_dir_err_avg") v = c.st.adirN ? c.st.adirSum / c.st.adirN : -1.0;
        else if (m == "air_dir_err_max") v = c.st.adirN ? c.st.adirMax : -1.0;
        else if (m == "strafe_model_err_max") v = c.st.ticks ? c.st.modelErrMax : -1.0;
        else if (m == "jumps") v = c.st.jumps;
        else if (m == "jump_gain_avg") v = c.st.gainN ? c.st.gainSum / c.st.gainN : -9999.0;
        else if (m == "jump_gain_min") v = c.st.gainN ? c.st.gainMin : (c.st.capJumps ? c.st.capMin : -9999.0);   // only capped ones: their ~0
        else if (m == "jump_capped") v = c.st.capJumps;
        else if (m == "takeoff_speed_last") v = c.st.jumps ? c.st.takeoffSp : -1.0;
        else if (m == "ground_ticks_max") v = c.st.groundN ? c.st.groundMax : -1.0;
        else if (m == "ground_ticks_avg") v = c.st.groundN ? (double)c.st.groundSum / c.st.groundN : -1.0;
        else if (m == "gate_fail") v = Movement::g_strafeGateFails - c.st.gate0;
        else if (m == "strafe_starved") v = Movement::g_strafeStarved - c.st.starved0;
        else if (m == "strafe_yields") v = Movement::g_strafeYields - c.st.yields0;
        // stability (StabCompute; -1 = no such tick / jump)
        else if (m.compare(0, 5, "stab_") == 0) {
            StabNums sx = StabCompute(StabSt(c));
            if (m == "stab_gain_pct") v = sx.gain;
            else if (m == "stab_kept_pct") v = sx.kept;
            else if (m == "stab_model_pct") v = sx.model;
            else if (m == "stab_cv") v = sx.cv;
            else if (m == "stab_lost_pct") v = sx.lost;
            else if (m == "stab_ground_pct") v = sx.ground;
            else if (m == "stab_drop_max") v = sx.drop;
            else if (m == "stab_dir_p95") v = sx.dirP95;
            else if (m == "stab_wish_p95") v = sx.wishP95;
            else if (m == "stab_wish_max") v = sx.wishMax;
            else if (m == "stab_wish_n") v = sx.wishN;
            else if (m == "stab_jumps") v = sx.jumps;
            else if (m == "stab_stable") { std::string why; v = StabVerdict(sx, why) ? 1.0 : 0.0; }
            else return false;
        }
        // speed lost, by why (tests/Diag.hpp; the same ticks as stab_*)
        // no sampled tick: kNoSamples (expect fails "metric unavailable", T44 R1-5), not 0
        else if (m.compare(0, 5, "loss.") == 0) {
            int k = Diag::NameIndex(Diag::kLossNames, Diag::LsCount, m.substr(5));
            if (k < 0) return false;
            v = StabSt(c).sampN ? StabSt(c).lossN[k] : kNoSamples;
        }
        else if (m == "loss_n") { int t = 0; for (int n : StabSt(c).lossN) t += n; v = StabSt(c).sampN ? t : kNoSamples; }
        else if (m == "loss_worst") { const auto& w = StabSt(c).lossWorst; v = !StabSt(c).sampN ? kNoSamples : w.tick >= 0 ? w.from - w.to : 0.0; }
        // velocity graph (-1 / -9999 = no sample / landed jump)
        else if (m == "vg_samples") v = VelocityGraph::g_samples.load() - c.st.vgSamples0;
        else if (m == "vg_matched") v = c.st.vgN;
        else if (m == "vg_speed_err_max") v = c.st.vgN ? c.st.vgErrMax : -1.0;
        else if (m == "vg_jumps") v = VelocityGraph::g_jumps.load() - c.st.vgJumps0;
        else if (m == "vg_jumps_diff") v = fabs((double)(VelocityGraph::g_jumps.load() - c.st.vgJumps0) - c.st.jumps);
        else if (m == "vg_lost_bhops") v = VelocityGraph::g_lost.load() - c.st.vgLost0;
        else if (m == "vg_strafed") v = VelocityGraph::g_strafed.load() - c.st.vgStrafed0;
        else if (m == "vg_landed") v = c.st.vgGainN;
        else if (m == "vg_gain_avg") v = c.st.vgGainN ? c.st.vgGainSum / c.st.vgGainN : -9999.0;
        else if (m == "vg_gain_min") v = c.st.vgGainN ? c.st.vgGainMin : -9999.0;
        else if (m == "vg_cut") v = c.st.vgCut;
        else if (m == "vg_vmax") v = VelocityGraph::g_vmax.load();
        else if (m == "air_frac") v = c.aliveTicks ? (double)c.airTicks / c.aliveTicks : 0.0;
        else if (m == "duck_frac") v = c.aliveTicks ? (double)c.duckTicks / c.aliveTicks : 0.0;
        else if (m == "walking_frac") v = c.aliveTicks ? (double)c.walkingTicks / c.aliveTicks : 0.0;
        else if (m == "bot_duck_frac") v = c.botSamples ? (double)c.botDuckTicks / c.botSamples : 0.0;
        else if (m == "bot_air_frac") v = c.botSamples ? (double)c.botAirTicks / c.botSamples : 0.0;
        else if (m == "bot_duck_ticks") v = c.botDuckTicks; else if (m == "bot_air_ticks") v = c.botAirTicks;
        else if (m == "bot_speed_max") v = c.botSpMax;      else if (m == "bot_dmg") v = c.botDmg;
        else if (m == "bot_deaths") v = c.botDeaths;
        else if (m == "bot_hp") v = botNow(bp) ? Read<int32_t>(bp + EO::m_iHealth) : -1.0;
        else if (m == "bot_armor") v = botNow(bp) ? Read<int32_t>(bp + EO::m_ArmorValue) : -1.0;
        else if (m == "bot_visible") {
            v = -1.0;
            if (botNow(bp)) {
                Vector3 eye = EyePos(r.local);
                int save = g_cfg.rage_hitboxes;
                g_cfg.rage_hitboxes = Ragebot::kAllHitboxes;
                Ragebot::Point pts[Ragebot::kMaxPoints];
                int n = Ragebot::BuildPoints(bp, eye, false, pts, Ragebot::kMaxPoints);
                g_cfg.rage_hitboxes = save;
                v = 0.0;
                for (int i = 0; i < n; ++i) if (Visibility::PointVisible(r.local, eye, pts[i].pos, bp)) v += 1.0;
            }
        }
        else if (m == "slow_speed_max") v = c.slowSpMax;
        else if (m == "slow_speed_ticks") v = c.slowSpTicks;
        else if (m == "walk_held_after") v = (r.ctx && (r.ctx->cmd.Buttons() & kInSpeed)) ? 1.0 : 0.0;
        else if (m == "tick_held") v = Ragebot::g_tickHeld - c.held0;
        else if (m == "air_held") v = Ragebot::g_airHeld - c.airHeld0;
        else if (m == "fallbacks") v = Ragebot::g_fallbacks - c.fb0;
        else if (m == "air_stop_ticks") v = Ragebot::g_airStopTicks - c.airStop0;
        else if (m == "slow_ticks") v = Ragebot::g_slowTicks - c.slow0;
        else if (m == "model_err_max") v = c.errMax;
        else if (m == "model_err_avg") v = c.errN ? c.errSum / c.errN : 0.0;
        else if (m == "model_err_n") v = c.errN;
        else if (m == "takeoff_presses") v = x.takeoffP;   else if (m == "landing_presses") v = x.landingP;
        else if (m == "window_presses") v = x.windowP;
        else if (m == "airnext_presses") v = x.airNextP;  else if (m == "air_nowindow") v = x.airNoWin;     else if (m == "pspeed_max") v = x.pspeedMax;
        else if (m == "pspeed_ratio_max") v = x.pspeedRatioMax;
        else if (m == "pspeed_err_max") v = x.pspeedErrMax;
        else if (m == "fallback_presses") v = x.fallbackP; else if (m == "wall_presses") v = x.wallP;
        else if (m == "open_presses") v = x.presses - x.wallP;
        else if (m == "air_shots") v = x.airShots;         else if (m == "air_hits") v = x.airHits;
        else if (m == "wall_shots") v = x.wallShots;       else if (m == "wall_hits") v = x.wallHits;
        else if (m == "wall_misses") v = x.wallMisses;
        else if (m == "pred_dmg_min") v = x.predMin;       else if (m == "pred_dmg_max") v = x.predMax;
        else if (m == "aw_err_max") v = x.awErrMax;        else if (m == "aw_err_avg") v = x.awN ? x.awErrSum / x.awN : 0.0;
        else if (m == "aw_err_n") v = x.awN;               else if (m == "aw_err_le1") v = x.awLe1;
        else if (m == "aw_signed_avg") v = x.awN ? x.awSigned / x.awN : 0.0;
        else if (m == "hitfx_spawned") v = HitFx::g_spawned.load() - c.hfx0;
        else if (m == "hitfx_extra") v = (double)(HitFx::g_spawned.load() - c.hfx0) - x.hits;   // events - hits (0)
        else if (m == "pen_vs_aw_chest") { AwNow a = AwAt(r, Ragebot::HbChest); v = (a.ok && a.dmg > 0.f) ? PenCrosshair::g_dmg.load() / a.dmg : -1.0; }
        else if (m == "hitfx_merged") v = HitFx::g_merged.load() - c.hfxMerged0;
        else if (m == "hitfx_dmg") v = c.hfxDmg;           else if (m == "hitfx_multi") v = c.hfxMulti;
        else if (m == "hitfx_dmg_diff") v = abs(c.hfxDmg - c.botDmg);
        else if (m == "pen_state") v = PenCrosshair::g_state.load();
        else if (m == "pen_dmg") v = PenCrosshair::g_dmg.load();
        else if (m == "pen_walls") v = PenCrosshair::g_walls.load();
        else if (m == "pen_runs") v = PenCrosshair::g_runs.load() - c.penRuns0;
        else if (m == "pen_hidden_ticks") v = c.penTicks[0];  else if (m == "pen_red_ticks") v = c.penTicks[1];
        else if (m == "pen_yellow_ticks") v = c.penTicks[2];  else if (m == "pen_green_ticks") v = c.penTicks[3];
        else if (m == "tp_zoom") v = ThirdPerson::detail::g_zoom;
        else if (m == "tp_zoom_min") v = c.tpMax < 0.f ? -1.0 : c.tpMin;
        else if (m == "tp_zoom_max") v = c.tpMax;
        else if (m == "tp_leaving") v = ThirdPerson::detail::g_leaving.load() ? 1.0 : 0.0;
        else if (m == "tp_leaving_ticks") v = c.tpLeaving;
        else if (m == "tp_cam") v = ThirdPerson::detail::g_camDist.load(std::memory_order_relaxed);
        else if (m == "tp_cam_min") v = c.tpCamMin;
        else if (m == "tp_off_ticks") v = c.tpOffTicks;
        else goto base;
        return true;
    base:
        static const char* kReason[ShotLog::RCount] = { "-", "occlusion", "moved", "recoil", "spread", "resolver", "unknown" };
        if (m == "misses.wall") { v = x.wallMisses; return true; }
        // why presses did not fire / shots missed (tests/Diag.hpp)
        if (m.compare(0, 7, "nofire.") == 0) {
            int k = Diag::NameIndex(Diag::kNoFireNames, Diag::NfCount, m.substr(7));
            if (k < 1) return false;
            v = x.presses ? x.why.nf[k] : kNoSamples; return true;   // no press: unavailable, not 0
        }
        if (m.compare(0, 9, "missdiag.") == 0) {
            int k = Diag::NameIndex(Diag::kMissNames, Diag::MdCount, m.substr(9));
            if (k < 1) return false;
            v = x.why.md[k]; return true;
        }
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
        else if (m == "latency_max") v = x.latMax;
        else if (m == "latency_min") v = x.latMin >= 0 ? x.latMin : kNoSamples;   // no hit: unavailable (T44 B4)
        else if (m == "air_presses") v = x.air;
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
        // game state (engine/GameState.hpp): 0 MainMenu, 1 Loading, 2 InMap, 3 NoTicks
        else if (m == "game_state") v = (double)GameState::Get();
        else if (m == "in_map") v = GameState::IsInMap() ? 1.0 : 0.0;
        else if (m == "connected") v = GameState::Connected() ? 1.0 : 0.0;
        else if (m == "signon") v = GameState::Signon();
        else if (m == "state_engine_ok") v = GameState::EngineOk() ? 1.0 : 0.0;
        else if (m == "menu_ui_open") v = GameState::MenuUiOpen() ? 1.0 : 0.0;
        else if (m == "tick_age_ms") { ULONGLONG a = GameState::TickAgeMs(); v = a == ~0ull ? -1.0 : (double)a; }
        else if (m.compare(0, 4, "map.") == 0) v = GameState::MapIs(m.c_str() + 4) ? 1.0 : 0.0;   // map.de_nuke: 1 on that map
        else if (m == "trace_ok") v = Trace::Ok() ? 1.0 : 0.0;
        else if (m == "trace_faults") v = Trace::Faults();
        else if (m == "trace_resumes") v = Trace::Resumes();
        else if (m == "ffa") v = GameState::TeammatesAreEnemies();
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
        else if (m == "self_tp_waits") v = (double)(Ragebot::g_selfTpWaits - S.cur.selfTp0);
        // ragebot cost per decision (one per tick it ran; us), autowall calls / skips, the 2D
        // hit chance vs 3D (dbg.hc_verify 1), presses kept on an off tick, landing holds
        else if (m == "decisions") v = (double)(Ragebot::g_decN - S.cur.dec0);
        else if (m == "dec_us_avg") {
            long n = Ragebot::g_decN - S.cur.dec0;
            v = n > 0 ? (double)(Ragebot::g_decQpc - S.cur.decQpc0) * Profile::UsPerTick() / n : 0.0;
        }
        else if (m == "dec_us_max") v = (double)Ragebot::g_decMaxQpc * Profile::UsPerTick();
        else if (m == "rage_aw_calls") v = (double)(Autowall::Calls() - S.cur.aw0);
        else if (m == "rage_aw_per_dec") {
            long n = Ragebot::g_decN - S.cur.dec0;
            v = n > 0 ? (double)(Autowall::Calls() - S.cur.aw0) / n : 0.0;
        }
        else if (m == "rage_aw_skip_dmg") v = (double)(Ragebot::g_awSkipDmg - S.cur.awSkipDmg0);
        else if (m == "rage_aw_skip_hc") v = (double)(Ragebot::g_awSkipHc - S.cur.awSkipHc0);
        else if (m == "hc_eq_max") v = Ragebot::g_hcEqMax;
        else if (m == "hc_eq_n") v = (double)(Ragebot::g_hcEqN - S.cur.hcEqN0);
        else if (m == "kept_presses") v = (double)(Ragebot::g_keptPresses - S.cur.kept0);
        else if (m == "land_held") v = (double)(Ragebot::g_landHeld - S.cur.landHeld0);
        else if (m.compare(0, 9, "rage_gun.") == 0) v = Ragebot::RageGunDef(atoi(m.c_str() + 9)) ? 1.0 : 0.0;   // rage_gun.64: 0
        // bug-fix checks (Tests::FixChecks; respawns: Sample)
        else if (m == "spare_calls") v = (double)(Tests::g_spareCalls - S.cur.spCalls0);
        else if (m == "spare_objs") v = (double)(Tests::g_spareObjs - S.cur.spObjs0);
        else if (m == "spare_stale") v = (double)(Tests::g_spareStale - S.cur.spStale0);
        else if (m == "spare_stale_calls") v = (double)(Tests::g_spareStaleCalls - S.cur.spStaleCalls0);
        else if (m == "sim_ticks") v = (double)(Tests::g_simTicks - S.cur.simTicks0);
        else if (m == "dead_ticks") v = (double)(Tests::g_simDeadTicks - S.cur.simDead0);
        else if (m == "dead_attack_ticks") v = (double)(Tests::g_simDeadAttack - S.cur.simDeadAtk0);
        else if (m == "dead_speed_ticks") v = (double)(Tests::g_simDeadSpeed - S.cur.simDeadSpd0);
        else if (m == "deaths") v = (double)(Tests::g_simDeaths - S.cur.simDeaths0);
        else if (m == "deaths_held") v = (double)(Tests::g_simDeathsHeld - S.cur.simDeathsHeld0);
        else if (m == "respawn_attack_ticks") v = (double)(Tests::g_simAfterRespawnAttack - S.cur.simRespAtk0);
        else if (m == "respawns") v = S.cur.respawns;
        else if (m == "respawn_tp") v = S.cur.respawnTp;
        else if (m == "attack_now") v = (r.ctx && (r.ctx->cmd.Buttons() & UserCmd::IN_ATTACK)) ? 1.0 : 0.0;
        else return false;
        return true;
    }

    inline const char* kTableHead =
        "case            press shots  hits   hit%  nofir  air |  occl moved recoil spread resolv unkn | spd max shot max  f>p";
    inline std::string Summary(const State& S) {
        Stats x = Compute(S);
        char b[256];
        if (S.cur.env) {   // given up for environment reasons: no numbers to compare
            snprintf(b, sizeof(b), "%-15s ENV (environment, not a failure: see the [ENV] lines)", S.cur.name.substr(0, 15).c_str());
            return b;
        }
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
        if (g_condTurn != 0.f) { char t[32]; snprintf(t, sizeof(t), "turn %.1f/t", g_condTurn); add(t); }
        if (S.botMoves)   add("bot walks");
        if (S.mimic)      add("bot mimics");
        if (o.empty()) o = "standing";
        return o;
    }

    // The case's anti-aim target line ("" without a head- / neck-aimed press): head hits / hits
    // that did not kill, body hits, the head- / neck-aimed presses whose line met another group first
    // (client capsules, by group; the engine's autowall trace), the bot's pose at the presses.
    inline std::string AaSummary(const State& S) {
        Stats x = Compute(S);
        if (!x.headP && !x.neckP) return {};
        char b[512];
        int o = snprintf(b, sizeof(b), "  %-13s head %d/%d  body %d  killed %d  neck_presses %d  body_first %d/%d (",
                         "", x.head, x.hits - x.killed, x.hits - x.head - x.killed, x.killed, x.neckP, x.bodyFirst, x.headP + x.neckP);
        static const char* kG[11] = { "none", "head", "chest", "stomach", "arm_l", "arm_r", "leg_l", "leg_r", "neck", "g9", "g10" };
        bool first = true;
        for (int g = 0; g <= 10 && o > 0 && o < (int)sizeof(b) - 32; ++g)
            if (x.firstGroups[g]) { o += snprintf(b + o, sizeof(b) - o, "%s%s %d", first ? "" : " ", kG[g], x.firstGroups[g]); first = false; }
        if (o > 0 && o < (int)sizeof(b) - 160) {   // the engine's trace, by group too
            o += snprintf(b + o, sizeof(b) - o, ")  aw_body_first %d/%d (", x.awBodyFirst, x.awFirstN);
            bool f2 = true;
            for (int g = 0; g <= 10 && o > 0 && o < (int)sizeof(b) - 32; ++g)
                if (x.awGroups[g]) { o += snprintf(b + o, sizeof(b) - o, "%s%s %d", f2 ? "" : " ", kG[g], x.awGroups[g]); f2 = false; }
        }
        if (o > 0 && o < (int)sizeof(b) - 160)
            o += snprintf(b + o, sizeof(b) - o, ")  group_rejects %ld  pose pitch %.0f..%.0f yaw_rel %.0f..%.0f", (long)(Ragebot::g_groupRejects - S.cur.groupRej0),
                          x.poseN ? x.pPitchMin : 0.f, x.poseN ? x.pPitchMax : 0.f,
                          x.poseN ? x.pYawRelMin : 0.f, x.poseN ? x.pYawRelMax : 0.f);
        return b;
    }

    // The case's health drop per hit by the group its line met first ("" without such a hit, T64).
    inline std::string DropSummary(const State& S) {
        Stats x = Compute(S);
        static const char* kG[11] = { "none", "head", "chest", "stomach", "arm_l", "arm_r", "leg_l", "leg_r", "neck", "g9", "g10" };
        char b[400]; int o = 0; bool any = false;
        o += snprintf(b, sizeof(b), "  %-13s drop by first group:", "");
        for (int g = 1; g <= 10 && o > 0 && o < (int)sizeof(b) - 48; ++g) {
            const Stats::GroupDrop& d = x.drop[g];
            if (!d.n && !d.kill) continue;
            any = true;
            o += snprintf(b + o, sizeof(b) - o, "  %s %d hit(s) %d..%d, %d kill(s)", kG[g], d.n, d.min, d.max, d.kill);
        }
        return any ? std::string(b) : std::string();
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

    // Why a failing expect failed (tests/Diag.hpp), by its metric: presses that did not fire,
    // misses, or the speed lost (movement metrics). "" when there is nothing to say.
    inline std::string WhyFor(const State& S, const std::string& m) {
        auto is = [&](const char* p) { return m.compare(0, strlen(p), p) == 0; };
        if (is("nofire") || m == "shots" || m == "presses") {
            Stats x = Compute(S);
            return x.why.nofire || x.why.nf[Diag::NfServerReject] ? Diag::NoFireWhy(x.why) : std::string();
        }
        if (is("misses") || is("missdiag") || is("hitrate") || m == "hits") {
            Stats x = Compute(S);
            return x.why.misses ? Diag::MissWhy(x.why) : std::string();
        }
        if (is("stab_") || is("jump_gain") || is("jumps") || is("vg_gain") || is("vg_lost") || is("loss") || is("ground_ticks"))
            return LossWhy(StabSt(S.cur));
        return {};
    }

    inline void CloseCase(Run& r, State& S) {
        if (S.cur.idx < 0 && S.cur.presses.empty() && S.cur.logStart >= ShotLog::g_count) return;   // nothing in the implicit case
        // autowall shots: predicted damage vs the health the bot lost, one line per 8 shots
        std::string aw;
        int k = 0;
        for (int i = S.cur.logStart; i < ShotLog::g_count; ++i) {
            const ShotLog::Shot& s = ShotLog::g_shots[i];
            if (s.in.dmg < 0.f || s.state == ShotLog::Pending || s.state == ShotLog::NoFire) continue;
            char b[64];
            if (s.state == ShotLog::Hit) snprintf(b, sizeof(b), " %s%.2f/%d%s%s", s.in.wall ? "W" : "", s.in.dmg, s.dmg, s.killed ? "k" : "",
                                                  s.in.hitbox == Ragebot::HbHead ? "h" : "");
            else snprintf(b, sizeof(b), " %s%.2f/miss:%s", s.in.wall ? "W" : "", s.in.dmg, ShotLog::ReasonName(s));
            aw += b;
            if (++k % 8 == 0) { r.Out("  %s pred/got:%s", S.cur.name.c_str(), aw.c_str()); aw.clear(); }
        }
        if (!aw.empty()) r.Out("  %s pred/got:%s", S.cur.name.c_str(), aw.c_str());
        if (r.ParamI("verbose", 0))
            for (const Press& p : S.cur.presses)
                r.Out("  press: speed %.1f predicted %.1f after %.1f (vmax %.0f) ground %d->%d airNext %d window %d (air term %.4f, vz after %.1f) hc %d fallback %d wall %d dmg %.1f found->press %d",
                      p.speed, p.pspeed, p.after, p.vmax, p.groundNow ? 1 : 0, p.groundAfter, p.airNext ? 1 : 0, p.window ? 1 : 0, p.pair, p.pvz, p.hc,
                      p.fallback ? 1 : 0, p.wall ? 1 : 0, p.dmg, p.toPress);
        {   // auto-strafe: segments and the step-object pool (spare objects per strafed tick)
            const CaseRun::StrafeRun& st = S.cur.st;
            if (st.ticks > 0)
                r.Out("  %s strafe: %d ticks, segs avg %.2f min %d (min %d on %d not pool-capped ticks), pool-capped %d, short when not capped %d, under the pool %d; spare objects min %d avg %.2f max %d (0:%d 1:%d 2:%d 3:%d 4:%d 5+:%d)",
                      S.cur.name.c_str(), st.ticks, (double)st.segSum / st.ticks, st.segMin, st.freeTicks ? st.segMinFree : -1, st.freeTicks, st.capped, st.uncappedShort, st.poolUnused,
                      st.poolMin, st.poolN ? (double)st.poolSum / st.poolN : 0.0, st.poolMax,
                      st.poolHist[0], st.poolHist[1], st.poolHist[2], st.poolHist[3], st.poolHist[4], st.poolHist[5]);
            if (st.ticks > 0 && st.poolN)
                r.Out("  %s strafe: segments the pool allowed %.2f per tick, planned %.2f (gap %.3f)", S.cur.name.c_str(),
                      (double)st.usableSum / st.poolN, (double)st.segSum / st.ticks, (double)(st.usableSum - st.segSum) / st.poolN);
            if (st.vgCut) r.Out("  %s: %d velocity-graph jump(s) across an arena re-centre left out of vg_gain_*", S.cur.name.c_str(), st.vgCut);
            if (r.ParamI("verbose", 0))
                for (auto& v : st.vgLog)
                    r.Out("  %s velocity graph: landed at tick %d near (%.0f %.0f), takeoff %.2f -> landing %.2f u/s (gain %+.2f)%s", S.cur.name.c_str(), v.tick, v.x, v.y,
                          v.from, v.to, v.to - v.from, v.cut ? " [across a re-centre: left out]" : "");
            if (r.ParamI("verbose", 0) && st.jumps > 0)
                r.Out("  %s jumps: %d takeoff(s), %zu gain(s) measured (%d at the takeoff cap), %d takeoff(s) after an arena re-centre start a new chain",
                      S.cur.name.c_str(), st.jumps, st.jumpLog.size(), st.capJumps, st.chainCuts);
            if (r.ParamI("verbose", 0) && !st.jumpLog.empty()) {
                // the 3 jumps with the least gain (takeoff -> next takeoff speed)
                std::vector<CaseRun::StrafeRun::Jump> j = st.jumpLog;
                std::sort(j.begin(), j.end(), [](const auto& a, const auto& b) { return a.to - a.from < b.to - b.from; });
                for (size_t i = 0; i < j.size() && i < 3; ++i)
                    r.Out("  %s jump %d (of %zu measured): takeoff at tick %d (%d after the last re-centre / arena), %.2f -> %.2f u/s (gain %+.3f), air peak %.2f, %d grounded tick(s) before the next, from (%.0f %.0f)%s",
                          S.cur.name.c_str(), j[i].n, st.jumpLog.size(), j[i].tick, j[i].sinceReset, j[i].from, j[i].to, j[i].to - j[i].from, j[i].peak, j[i].ground, j[i].x, j[i].y,
                          j[i].capped ? " [at the takeoff cap: left out of jump_gain_*]" : "");
            }
        }
        // stability verdict of a movement case (a case with jumps or strafed ticks)
        if (!S.cur.env && (S.cur.st.jumps > 0 || S.cur.st.ticks > 0)) {
            std::string sl = StabLine(S.cur);
            r.Out("%s", sl.c_str());
            const CaseRun::StrafeRun& fs = StabSt(S.cur);
            std::string why;
            for (int i = 0; i < CaseRun::StrafeRun::kWhyMax && fs.whyName[i]; ++i) {
                char b[64]; snprintf(b, sizeof(b), "%s%s %d", why.empty() ? "" : ", ", fs.whyName[i], fs.whyN[i]); why += b;
            }
            r.Out("  %s stability: %d whole air ticks, %d without gain (by the strafer's reason the tick before: %s); %d takeoff(s) scaled to the game's bhop cap",
                  S.cur.name.c_str(), fs.airN, fs.airN - fs.airPos, why.empty() ? "-" : why.c_str(), fs.capDrops);
        }
        {   // why (tests/Diag.hpp): presses that did not fire, misses by diagnosis, speed lost
            Stats wx = Compute(S);
            if (wx.why.nofire || wx.why.nf[Diag::NfServerReject]) r.Out("[why] %s: %s", S.cur.name.c_str(), Diag::NoFireWhy(wx.why).c_str());
            if (Diag::MissDiagnosed(wx.why)) r.Out("[why] %s: %s", S.cur.name.c_str(), Diag::MissWhy(wx.why).c_str());
            if (!S.cur.env && (S.cur.st.jumps > 0 || S.cur.st.ticks > 0)) {
                std::string lw = LossWhy(StabSt(S.cur));
                if (!lw.empty()) r.Out("[why] %s: %s", S.cur.name.c_str(), lw.c_str());
            }
            if (r.ParamI("verbose", 0) || wx.why.nofire) {   // each press that did not fire (12 at most)
                int shown = 0;
                for (int i = S.cur.logStart; i < ShotLog::g_count && shown < 12; ++i) {
                    if (ShotLog::g_shots[i].state != ShotLog::NoFire) continue;
                    ++shown;
                    r.Out("  nofire: tick %d %s: %s", ShotLog::g_shots[i].in.tick, Diag::kNoFireNames[Diag::NoFireOf(i)],
                          i < Diag::g_seen ? Diag::NoFireDetail(Diag::g_rec[i]).c_str() : "(no diagnostics)");
                }
            }
            if (r.ParamI("verbose", 0))   // each miss's diagnosis numbers
                for (int i = S.cur.logStart; i < ShotLog::g_count; ++i) {
                    if (ShotLog::g_shots[i].state != ShotLog::Miss) continue;
                    Diag::MissInfo mi = Diag::MissOf(i);
                    r.Out("  miss: tick %d %s / %s: seed err %.3f deg, target sim age %d t, render age %d t, ent mismatch %d, punch diff %.3f, "
                          "target landed %d duck %d, yaw delta %.1f, ping %d, skipped tick %d", ShotLog::g_shots[i].in.tick,
                          ShotLog::ReasonName(ShotLog::g_shots[i]), Diag::kMissNames[mi.why], mi.seedErr, mi.simAge, mi.renderAge,
                          mi.entMismatch ? 1 : 0, mi.punchDiff, mi.landed ? 1 : 0, mi.duck ? 1 : 0, mi.yawDelta, mi.ping, mi.lagTick ? 1 : 0);
                }
        }
        std::string line = Summary(S);
        S.table.push_back(line);
        r.Out("%s", line.c_str());
        std::string t = TruthSummary(S);
        if (!t.empty()) { S.table.push_back(t); r.Out("%s", t.c_str()); }
        std::string a = AaSummary(S);
        if (!a.empty()) { S.table.push_back(a); r.Out("%s", a.c_str()); }
        std::string d = DropSummary(S);
        if (!d.empty()) { S.table.push_back(d); r.Out("%s", d.c_str()); }
        std::string bt = Bt::Summary(S);
        if (!bt.empty()) { S.table.push_back(bt); r.Out("%s", bt.c_str()); }
        std::string bd = BoneDiff::Line(S.cur.name);
        if (!bd.empty()) { S.table.push_back(bd); r.Out("%s", bd.c_str()); }
    }
    // A fresh case `idx` (its stats from now on). StartCase: the next case; a retry after an
    // environment problem (EnvHandle) starts the same one again.
    inline void InitCase(State& S, const std::string& name, const std::string& desc, int idx) {
        S.cur = CaseRun{};
        Baseline(S.cur);
        S.cur.name = name; S.cur.desc = desc;
        S.cur.idx = idx;
        S.cur.logStart = ShotLog::g_count;
        BoneDiff::ResetCase();
        S.cur.tpHeld0 = Ragebot::g_tpHeld; S.cur.seedHeld0 = Ragebot::g_seedHeld;
        S.cur.groupRej0 = Ragebot::g_groupRejects;
        Bt::CaseStart();
        Ctr::CaseStart();
        Wld::CaseStart();
        S.cur.ologShots0 = OnlineLog::g_shots; S.cur.ologHits0 = OnlineLog::g_hits; S.cur.ologMiss0 = OnlineLog::g_misses;
        S.cur.ologNoFire0 = OnlineLog::g_nofire; S.cur.ologUnk0 = OnlineLog::g_unknown;
        for (int k = 0; k < OnlineLog::RCount; ++k) S.cur.ologReason0[k] = OnlineLog::g_reason[k];
        S.foundTick = -1; S.needAfter = false;
        S.stuckTicks = S.hiddenChecks = 0;
        ShotLog::g_tag = S.cur.idx;
        int want = S.cur.idx < (int)S.caseWant.size() ? S.caseWant[S.cur.idx] : 0;
        TestOverlay::SetCase(S.cur.idx, S.prog.cases, name.c_str(), desc.c_str(), CondText(S).c_str(), want, S.cur.logStart);
    }
    inline void StartCase(Run& r, State& S, const std::string& name, const std::string& desc) {
        CloseCase(r, S);
        InitCase(S, name, desc, S.nextCase++);
        r.Out("---- case %d/%d %s%s%s", S.cur.idx + 1, S.prog.cases, name.c_str(), desc.empty() ? "" : ": ", desc.c_str());
    }
    inline void RefreshCase(State& S) {   // the overlay's condition text after it changed
        if (S.cur.idx < 0) return;
        int want = S.cur.idx < (int)S.caseWant.size() ? S.caseWant[S.cur.idx] : 0;
        TestOverlay::SetCase(S.cur.idx, S.prog.cases, S.cur.name.c_str(), S.cur.desc.c_str(), CondText(S).c_str(), want, S.cur.logStart);
    }

    // Auto-strafe samples (before c.prevGround is updated). Movement::g_strafe* describe the
    // last applied plan: on the first call of tick t (where the script samples, before the
    // strafer runs) that is tick t - 1's when g_strafeApplied == t - 1.
    inline void SampleStrafe(Run& r, CaseRun& c, float sp, bool gr, int lastReset) {
        CaseRun::StrafeRun& s = c.st;
        Vector3 vel = Velocity(r.local);
        bool airBefore = c.prevGround == 0;
        bool takeoff = (c.prevGround == 1 && !gr) || (s.havePrev && airBefore && !gr && vel.z - s.prevVz > 150.f);
        bool strafed = Movement::g_strafeApplied == r.tick - 1;
        bool wholeAir = airBefore && !gr && !takeoff && s.havePrev;   // no landing / takeoff in it
        ++s.sampN;
        if (gr) ++s.groundTicks;
        if (wholeAir) {
            ++s.airN;
            if (sp * sp - s.prevSp * s.prevSp > 0.f) ++s.airPos;
            else {   // no gain: by the reason the strafer gave for the tick before ("air" = it planned)
                const char* why = Movement::g_strafeWhy ? Movement::g_strafeWhy : "-";
                for (int i = 0; i < CaseRun::StrafeRun::kWhyMax; ++i)
                    if (!s.whyName[i] || !strcmp(s.whyName[i], why)) { s.whyName[i] = why; ++s.whyN[i]; break; }
            }
        }
        if (s.havePrev && s.prevSp > sp) {
            // a takeoff scaled down to the game's bhop cap (knife: 286 u/s, with the air speed peak
            // above it) is the game's rule, not a loss of the strafer / bhop: counted apart
            bool cap = takeoff && s.airPeak > sp + 1.f && sp >= 0.98f * fmaxf(s.takeoffMax, sp);
            if (cap) ++s.capDrops;
            else {
                if (s.prevSp - sp > s.dropMax) { s.dropMax = s.prevSp - sp; s.dropKind = takeoff ? 1 : ((gr || !airBefore) ? 2 : 0); }
                // why (tests/Diag.hpp): by what the tick before did (its sent command, the strafer, the counters)
                if (s.prevSp - sp > kLossMin) {
                    bool tOk = Diag::g_last.tick == r.tick - 1;
                    Diag::TickInfo none;
                    int why = Diag::ClassifyLoss(airBefore, gr, takeoff, sp, tOk ? Diag::g_last : none);
                    ++s.lossN[why];
                    if (s.prevSp - sp > s.lossWorst.from - s.lossWorst.to)
                        s.lossWorst = { r.tick, why, s.groundRun, s.prevSp, sp, airBefore, gr, tOk ? Diag::g_last : none, tOk };
                }
            }
        }
        if (gr) ++s.groundRun;
        else if (!takeoff) s.airPeak = fmaxf(s.airPeak, sp);
        if (takeoff && r.ParamI("verbose", 0) >= 2 && s.havePrev) {
            // verbose=2: each takeoff with the yaw the last command was sent with vs the heading
            float hd = atan2f(vel.y, vel.x) / 0.017453292f;
            r.Out("  %s takeoff: %.1f -> %.1f u/s, heading %.1f, sent yaw %.1f (off %.1f), view %.1f, ground run %d",
                  c.name.c_str(), s.prevSp, sp, hd, Movement::g_sBaseYaw, AntiAim::Normalize(Movement::g_sBaseYaw - hd),
                  ViewAngles(r.client).y, s.groundRun);
        }
        if (takeoff) {
            s.takeoffMax = fmaxf(s.takeoffMax, sp);
            if (s.chainBroken) ++s.chainCuts;
            if (s.jumps > 0 && !s.chainBroken) {
                float g = sp - s.takeoffSp;
                // capped: the air gained (peak over this takeoff's speed by > 1 u/s), yet both
                // takeoffs are at the case's top takeoff speed: the game scaled the speed down to its
                // bhop cap at the takeoff (knife: 286 u/s measured), so the gain reads ~0 (+-0.03)
                bool cap = s.airPeak > sp + 1.f && sp >= s.takeoffMax - 0.1f && fabsf(g) < 0.5f;
                if (cap) { ++s.capJumps; s.capMin = fminf(s.capMin, g); }
                else { s.gainSum += g; s.gainMin = fminf(s.gainMin, g); ++s.gainN; }
                ++s.keptN;
                if (sp >= kStabKeepRatio * s.takeoffSp) ++s.keptOk;
                if (s.groundRun >= 2) ++s.lostN;
                s.groundSum += s.groundRun; s.groundMax = s.groundRun > s.groundMax ? s.groundRun : s.groundMax; ++s.groundN;
                if (s.jumpLog.size() < 512) s.jumpLog.push_back({ s.jumps, s.takeoffTick, s.takeoffTick - lastReset, s.groundRun, s.takeoffSp, sp, s.airPeak, cap, s.takeoffX, s.takeoffY });
            }
            s.takeoffSp = sp; ++s.jumps; s.takeoffTick = r.tick; s.airPeak = 0.f;
            { Vector3 o = GetAbsOrigin(r.local); s.takeoffX = o.x; s.takeoffY = o.y; }
            s.groundRun = 0;
            s.chainBroken = false;
        }
        if (strafed) {
            ++s.ticks;
            s.segSum += Movement::g_strafeSegs;
            if (Movement::g_strafeSegs < s.segMin) s.segMin = Movement::g_strafeSegs;
            if (Movement::g_strafeTotal > s.stepsMax) s.stepsMax = Movement::g_strafeTotal;
            if (Movement::g_strafeCapped) ++s.capped;
            else {
                ++s.freeTicks;
                if (Movement::g_strafeSegs < s.segMinFree) s.segMinFree = Movement::g_strafeSegs;
                if (Movement::g_strafeSegs < Movement::g_strafeWant) ++s.uncappedShort;
            }
            int pool = Movement::g_strafePool < 0 ? 0 : Movement::g_strafePool;
            if (Movement::g_strafeSegs < (pool < Movement::g_strafeWant ? pool : Movement::g_strafeWant)) ++s.poolUnused;
            s.poolMin = pool < s.poolMin ? pool : s.poolMin; s.poolMax = pool > s.poolMax ? pool : s.poolMax;
            s.poolSum += pool; ++s.poolN; ++s.poolHist[pool < 5 ? pool : 5];
            s.usableSum += pool < Movement::g_strafeWant ? pool : Movement::g_strafeWant;
            // a whole air tick (no landing / takeoff in it): its gain and the model's error
            if (airBefore && !gr && !takeoff && s.havePrev) {
                float d = sp * sp - s.prevSp * s.prevSp;
                s.dv2Sum += d; s.dv2Min = fminf(s.dv2Min, d); ++s.dv2N; s.dv2Sq += (double)d * d;
                float me = fabsf(sp - Movement::g_strafePredSpeed);
                s.modelErrMax = fmaxf(s.modelErrMax, me);
                ++s.modelN; if (me <= kStabModelTol) ++s.modelOk;
                // one segment: the velocity change points along the wish direction the segment moved
                // with (air acceleration only adds along it), so its angle shows which yaw the server
                // used for the step (engine/UserCmd.hpp ApplyYawPlan: the running yaw's reference)
                float dvx = vel.x - s.prevVx, dvy = vel.y - s.prevVy;
                if (Movement::g_strafeSegs == 1 && dvx * dvx + dvy * dvy > 1.f && s.wishVals.size() < 4096)
                    s.wishVals.push_back(fabsf(AntiAim::Normalize(atan2f(dvy, dvx) / 0.017453292f - Movement::g_strafePlanWish)));
            }
            // heading vs the wish direction (the held keys relative to the real view yaw, none:
            // the view), not while strafe / circle turn the keys
            if (!gr && sp >= 50.f && !g_condStrafe && !g_condCircle) {
                const float kRad = 0.017453292f;
                float intent = Movement::StrafeWishYaw(ViewAngles(r.client).y, g_condKeys);   // strafe_follow 1: the view only
                float e = fabsf(AntiAim::Normalize(atan2f(vel.y, vel.x) / kRad - intent));
                ++s.adirN; s.adirSum += e; s.adirMax = fmaxf(s.adirMax, e);
                if (s.adirVals.size() < 8192) s.adirVals.push_back(e);
            }
        }
        // verbose: a tick that lost > 20 u/s of 2D speed (a collision or a landing penalty), logged
        // where it happened (up to 6 per case, before and after mark)
        if (s.havePrev && s.prevSp - sp > 20.f && c.speedDrops < 6 && r.ParamI("verbose", 0)) {
            ++c.speedDrops;
            Vector3 o = GetAbsOrigin(r.local);
            r.Out("  %s: speed %.1f -> %.1f u/s in one tick at (%.0f %.0f %.0f), %s -> %s, vz %.1f -> %.1f, strafed %d",
                  c.name.c_str(), s.prevSp, sp, o.x, o.y, o.z, airBefore ? "air" : "ground", gr ? "ground" : "air", s.prevVz, vel.z, strafed ? 1 : 0);
        }
        s.prevSp = sp; s.prevVz = vel.z; s.havePrev = true; s.prevVx = vel.x; s.prevVy = vel.y;
        // velocity graph: last tick's sample vs the speed read then; each landed jump's gain
        float gs = 0.f;
        if (s.vgTick >= 0 && s.vgTick == r.tick - 1 && VelocityGraph::SampleAt(s.vgTick, gs)) {
            s.vgErrMax = fmaxf(s.vgErrMax, fabsf(gs - s.vgSp)); ++s.vgN;
        }
        s.vgTick = r.tick; s.vgSp = sp;
        long landed = VelocityGraph::g_landed.load();
        if (landed != s.vgLanded) {
            s.vgLanded = landed;
            float g = VelocityGraph::g_lastGain.load();
            bool cut = landed <= s.vgSkipUpTo;        // its takeoff was before an arena re-centre
            if (cut) ++s.vgCut;
            else { s.vgGainSum += g; s.vgGainMin = fminf(s.vgGainMin, g); ++s.vgGainN; }
            if (s.vgLog.size() < 256) {
                Vector3 o = GetAbsOrigin(r.local);
                s.vgLog.push_back({ r.tick, VelocityGraph::detail::g_takeoffSp, VelocityGraph::detail::g_landSp, cut, o.x, o.y });
            }
        }
    }

    // The case's per-tick samples of the player, the bot, the ragebot's model and the visuals.
    inline void SampleConditions(Run& r, State& S, float sp, bool gr) {
        CaseRun& c = S.cur;
        ++c.aliveTicks;
        c.st.pitchAbsMax = fmaxf(c.st.pitchAbsMax, fabsf(ViewAngles(r.client).x));
        SampleStrafe(r, c, sp, gr, S.lastReset);
        if (c.prevGround == 1 && !gr) ++c.takeoffs;
        if (c.prevGround == 0 && gr) ++c.landings;
        c.prevGround = gr ? 1 : 0;
        if (!gr) ++c.airTicks;
        float vo = Read<Vector3>(r.local + EO::m_vecViewOffset).z;
        if (vo > 1.f && vo < 56.f) ++c.duckTicks;               // eye 64 standing, 46 crouched
        if (Ragebot::m_bIsWalking && Read<bool>(r.local + Ragebot::m_bIsWalking)) ++c.walkingTicks;
        c.spSum += sp; c.spMax = fmaxf(c.spMax, sp);
        const Ragebot::Acc& acc = Ragebot::g_acc;
        if (acc.ok && acc.vmax > 1.f) c.vmax = acc.vmax;
        if (c.vmax > 1.f) c.spRatioMax = fmaxf(c.spRatioMax, sp / c.vmax);
        if (g_cfg.rage_enabled && Ragebot::g_plan == Ragebot::PlanSlow) ++c.slowStreak; else c.slowStreak = 0;
        if (c.slowStreak >= 10) { c.slowSpMax = fmaxf(c.slowSpMax, sp); ++c.slowSpTicks; }
        // direction: velocity heading vs the intended one (the held move keys relative to the
        // real view yaw; not while strafe / circle turn it), ground ticks >= 50 u/s
        if (gr && sp >= 50.f && (g_condKeys & UserCmd::kMoveKeys) && !g_condStrafe && !g_condCircle &&
            (g_condFwd != 0.f || g_condLeft != 0.f)) {
            const float kRad = 0.017453292f;
            float intent = ViewAngles(r.client).y * kRad + atan2f(g_condLeft, g_condFwd);
            Vector3 vel = Velocity(r.local);
            float e = atan2f(vel.y, vel.x) - intent;
            e = fmodf(e, 6.2831853f); if (e > 3.1415927f) e -= 6.2831853f; if (e < -3.1415927f) e += 6.2831853f;
            float ed = fabsf(e) / kRad;
            ++c.dirN; c.dirSum += ed; c.dirMax = fmaxf(c.dirMax, ed);
            c.alongSum += vel.x * cosf(intent) + vel.y * sinf(intent);
        }
        if (acc.ok && std::isfinite(acc.modelErr)) { c.errMax = fmaxf(c.errMax, acc.modelErr); c.errSum += acc.modelErr; ++c.errN; }
        // the bot: crouched, in the air, speed, health lost (deaths: the health it had left)
        uintptr_t pawn = 0;
        EnemySlot(r.local, pawn);
        BoneDiff::Sample(r.local, pawn);          // "bonediff on" only
        if (c.botPawn) {
            int hp = Read<int32_t>(c.botPawn + EO::m_iHealth);
            bool dead = !IsAlive(c.botPawn) || hp <= 0;
            if (c.botHp > 0) {
                int now = dead ? 0 : hp;
                if (now < c.botHp) { c.botDmg += c.botHp - now; if (now == 0) ++c.botDeaths; }
            }
            c.botHp = dead ? 0 : hp;
        }
        if (pawn && pawn != c.botPawn) { c.botPawn = pawn; c.botHp = Read<int32_t>(pawn + EO::m_iHealth); c.botHave = false; }
        if (pawn) {
            Vector3 o = GetAbsOrigin(pawn);
            if (c.botHave) { float bs = Dist2D(o, c.botPrev) * 64.f; if (bs < 400.f) c.botSpMax = fmaxf(c.botSpMax, bs); }
            c.botPrev = o; c.botHave = true;
            ++c.botSamples;
            float bvo = Read<Vector3>(pawn + EO::m_vecViewOffset).z;
            if (bvo > 1.f && bvo < 56.f) ++c.botDuckTicks;
            if (!Grounded(pawn)) ++c.botAirTicks;
            float bp = 0.f, by = 0.f;
            if (BotPose(r.local, pawn, bp, by)) {
                ++c.botAngN;
                c.botPitchMin = fminf(c.botPitchMin, bp); c.botPitchMax = fmaxf(c.botPitchMax, bp);
                c.botYawRelMin = fminf(c.botYawRelMin, by); c.botYawRelMax = fmaxf(c.botYawRelMax, by);
            }
        } else c.botHave = false;
        // hit feedback: the damage of each new event (a tick with 2+ events: counted apart)
        long hs = HitFx::g_spawned.load();
        if (c.hfxLast >= 0 && hs > c.hfxLast) { if (hs - c.hfxLast == 1) c.hfxDmg += HitFx::g_lastDmg.load(); else ++c.hfxMulti; }
        c.hfxLast = hs;
        ++c.penTicks[PenCrosshair::g_state.load() & 3];
        float z = ThirdPerson::detail::g_zoom;
        if (g_cfg.thirdperson_enabled || z > 0.f) { c.tpMin = fminf(c.tpMin, z); c.tpMax = fmaxf(c.tpMax, z); }
        if (ThirdPerson::detail::g_leaving.load()) ++c.tpLeaving;
        if (g_cfg.thirdperson_enabled) {   // third person wanted: the camera distance, and ticks it was not applied
            float cd = ThirdPerson::detail::g_camDist.load(std::memory_order_relaxed);
            c.tpCamMin = c.tpCamMin < 0.f ? cd : fminf(c.tpCamMin, cd);
            if (!ThirdPerson::detail::g_applied.load()) ++c.tpOffTicks;
        }
    }

    // ---- open arena: leash (re-centre) and the environment detectors ----
    // A case is guarded while the arena is on: what happens to the player there that is not the
    // feature's doing (a wall, a fall, world damage, stuck, the bot hidden by geometry) is an
    // environment problem: the case is retried (EnvHandle), never passed or failed on it.
    inline bool Guarded(const State& S) { return S.arenaOn && S.cur.idx >= 0 && !S.cur.env; }
    inline void EnvSet(State& S, const char* fmt, ...) {
        if (!S.envWhy.empty()) return;            // the first reason of the tick wins
        char b[320];
        va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a);
        S.envWhy = b;
    }

    // Back into the arena: to the far side of the centre from where the player is heading (half
    // the clearance behind it), at the same height above the floor (a jump goes on), the view
    // and (with setpos) the speed kept. The next ticks are left out of the samples (Sample) and
    // the jump chain is cut, so no gain / grounded run is measured across it.
    inline void ArenaReset(Run& r, State& S, const Vector3& o, const Vector3& vel, float sp, const char* why, float ahead) {
        const Arena::Spot& A = S.arena;
        const float kDeg = 0.017453292f;
        float dx, dy;
        if (sp > 1.f) { dx = vel.x / sp; dy = vel.y / sp; }
        else { float y = ViewAngles(r.client).y * kDeg; dx = cosf(y); dy = sinf(y); }
        float back = 0.5f * Arena::ClearAt(A, atan2f(-dy, -dx) / kDeg);
        float tx = A.x - dx * back, ty = A.y - dy * back;
        float ft = Arena::FloorAt(r.local, tx, ty, A.z + 40.f, 120.f);
        if (std::isnan(ft) || fabsf(ft - A.z) > Arena::kRise) { tx = A.x; ty = A.y; ft = A.z; }
        float fh = Arena::FloorAt(r.local, o.x, o.y, o.z + 2.f, 400.f);
        float above = std::isnan(fh) ? 0.f : fmaxf(0.f, o.z - fh);
        Console::ExecF("setpos %.1f %.1f %.1f", tx, ty, ft + above + 1.f);
        ++S.cur.arenaResets;
        S.lastReset = S.leashTick = r.tick;
        S.excludeUntil = r.tick + 6;              // the console line lands a tick or two later
        S.quietUntil = r.tick + 16;
        S.lastLeash = GetTickCount64();
        if (ahead > 0.f) r.Out("arena: re-centred (%s, %.0f units, %.0f u/s) from (%.0f %.0f) to (%.0f %.0f)", why, ahead, sp, o.x, o.y, tx, ty);
        else r.Out("arena: re-centred (%s, %.0f u/s) from (%.0f %.0f) to (%.0f %.0f)", why, sp, o.x, o.y, tx, ty);
    }

    inline void ArenaTick(Run& r, State& S, const Vector3& o, float sp, bool gr, bool moving) {
        const Arena::Spot& A = S.arena;
        const float kDeg = 0.017453292f;
        Vector3 vel = Velocity(r.local);
        int hp = Read<int32_t>(r.local + EO::m_iHealth);
        bool quiet = r.tick <= S.quietUntil;
        bool keys = (g_condKeys & UserCmd::kMoveKeys) || g_condStrafe || g_condCircle;
        if (Guarded(S) && !quiet && S.envWhy.empty()) {
            if (S.hpPrev > 0 && hp < S.hpPrev)
                EnvSet(S, "took world damage (health %d -> %d) at (%.0f %.0f %.0f)", S.hpPrev, hp, o.x, o.y, o.z);
            else if (o.z < A.z - 48.f)
                EnvSet(S, "fell off the arena (z %.0f, its floor %.0f) at (%.0f %.0f)", o.z, A.z, o.x, o.y);
            else if (moving && S.havePrevO && S.prevSpEnv >= 120.f && sp < 0.5f * S.prevSpEnv) {
                // a speed collapse with geometry right ahead in the old direction: a wall
                float ps = Speed2D(S.prevVel);
                if (ps > 1.f) {
                    Vector3 d(S.prevVel.x / ps, S.prevVel.y / ps, 0.f), c = o + Vector3(0.f, 0.f, 34.f);
                    float f = Arena::Frac(r.local, c, c + d * 32.f, 14.f);
                    if (f < 1.f) EnvSet(S, "blocked by a wall: speed %.0f -> %.0f u/s with geometry %.0f units ahead at (%.0f %.0f %.0f)",
                                        S.prevSpEnv, sp, f * 32.f, o.x, o.y, o.z);
                }
            }
            if (S.envWhy.empty()) {
                // stuck: move keys held on the ground (not while the ragebot may stop us) without moving
                if (keys && gr && !g_cfg.rage_enabled && S.havePrevO && Dist2D(o, S.prevO) < 0.15f) {
                    if (++S.stuckTicks >= 64) EnvSet(S, "stuck: move keys held for 1 s without moving at (%.0f %.0f %.0f)", o.x, o.y, o.z);
                } else S.stuckTicks = 0;
            }
            if (S.envWhy.empty() && S.placed && !S.botMoves && g_cfg.rage_enabled && (r.tick % 8) == 0) {
                // the placed bot's head hidden by geometry while the ragebot runs
                uintptr_t pawn = 0;
                Vector3 eye = EyePos(r.local), p; int g = 0;
                if (EnemySlot(r.local, pawn) && Dist2D(GetAbsOrigin(pawn), S.rs.target) < 32.f && BotPoint(pawn, eye, Ragebot::HbHead, p, g)) {
                    bool vis = Visibility::PointVisible(r.local, eye, p, pawn);
                    if (!vis && Trace::Ok()) {
                        if (++S.hiddenChecks >= 12) EnvSet(S, "the bot's head hidden by geometry for 1.5 s (bot %.0f units away)", Dist2D(GetAbsOrigin(pawn), o));
                    } else S.hiddenChecks = 0;
                } else S.hiddenChecks = 0;
            }
            int maxResets = r.ParamI("arena_maxresets", 25);
            if (S.envWhy.empty() && S.cur.arenaResets > maxResets)
                EnvSet(S, "the arena re-centred the player %d times in this case (> %d): an obstacle its check missed?", S.cur.arenaResets, maxResets);
        }
        S.hpPrev = hp; S.prevSpEnv = sp; S.prevVel = vel; S.prevO = o; S.havePrevO = true;
        // leash: near the edge of the cleared area, or geometry ahead in the move direction
        if (moving && !S.needAfter && S.envWhy.empty() && r.tick - S.lastReset > 16) {
            float rx = o.x - A.x, ry = o.y - A.y, dist = sqrtf(rx * rx + ry * ry);
            float cl = Arena::ClearAt(A, atan2f(ry, rx) / kDeg);
            float limit = cl - fminf(150.f, 0.4f * cl);
            if (dist > 16.f && dist > limit) { ArenaReset(r, S, o, vel, sp, "edge", 0.f); return; }
            if (sp > 50.f) {
                Vector3 d(vel.x / sp, vel.y / sp, 0.f), c = o + Vector3(0.f, 0.f, 34.f);
                float look = 100.f + sp * 0.15f;
                float f = Arena::Frac(r.local, c, c + d * look, 14.f);
                if (f < 1.f) ArenaReset(r, S, o, vel, sp, "wall ahead", fmaxf(1.f, f * look));
            }
        }
    }

    // Spawn points (the open arena's play-area anchors, Arena::AddSpawn): a player's origin on
    // the first tick it is alive after a dead one. The first scan of a run only notes who is
    // alive: a player alive then may stand anywhere (a placed bot, the last arena spot).
    inline void ScanSpawns(State& S) {
        std::string map;
        for (int i = 1; i <= 64; ++i) {
            uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            bool alive = p && IsAlive(p);
            int& st = S.slotAlive[i];               // -1 unknown, 0 dead, 1.. ticks alive since
            if (!alive) { st = 0; continue; }
            if (st < 0 || st >= 8) { st = st < 0 ? 8 : st; continue; }
            if (++st == 2) {                        // the 2nd alive tick: the spawn's origin is in
                Vector3 o = GetAbsOrigin(p);
                // not where the script puts players: a bot "place" moves a respawned bot within
                // ticks (de_nuke: a placed bot 800 units along the arena's yaw was taken for a spawn)
                bool placed = Dist2D(o, S.rs.target) < 96.f || (S.arenaOn && Dist2D(o, Vector3(S.arena.x, S.arena.y, 0.f)) < 1200.f);
                if (map.empty()) { char m[64]; GameState::Map(m, sizeof(m)); map = m; }
                if (!placed && !map.empty() && (o.x != 0.f || o.y != 0.f) && Arena::AddSpawn(map, o.x, o.y, o.z))
                    Log::Info("[test] arena: spawn point seen on %s at (%.0f %.0f %.0f) (slot %d): a play-area anchor", map.c_str(), o.x, o.y, o.z, i);
            }
        }
    }

    // Once per tick, before the step: the case's samples, circle facing, leash.
    inline void Sample(Run& r, State& S) {
        if (r.tick == S.lastTick) return;
        S.lastTick = r.tick;
        ++S.cur.ticks;
        ScanSpawns(S);
        {   // respawn: the first alive tick after a dead one starts the self-teleport settle wait
            int alive = (r.local && IsAlive(r.local)) ? 1 : 0;
            if (S.cur.prevAlive == 0 && alive) {
                ++S.cur.respawns;
                bool tp = Ragebot::g_selfTpTick == r.tick;
                if (tp) ++S.cur.respawnTp;
                Log::Info("[test] respawn at tick %d: self-teleport wait tick %d (%s)", r.tick, Ragebot::g_selfTpTick, tp ? "started" : "NOT started");
            }
            if (S.cur.prevAlive == 1 && !alive && Guarded(S) && r.tick > S.quietUntil) EnvSet(S, "the local player died in the arena");
            S.cur.prevAlive = alive;
        }
        if (!r.local || !IsAlive(r.local)) return;
        float sp = Speed2D(Velocity(r.local));
        bool gr = Grounded(r.local);
        // the leash's setpos within the last 2 ticks, or an arena re-centre's excluded ticks (its
        // console line lands a tick or two later): this tick's speed is the teleport's, not the
        // press's (after = -1, unknown: left out of pspeed_err_max / shot_speed_max)
        bool leashed = r.tick >= S.leashTick && (r.tick - S.leashTick <= 2 || r.tick <= S.excludeUntil);
        if (S.needAfter) {
            if (!S.cur.presses.empty()) {
                S.cur.presses.back().after = leashed ? -1.f : sp;
                S.cur.presses.back().groundAfter = leashed ? -1 : (gr ? 1 : 0);
            }
            S.needAfter = false;
        }
        if (r.tick <= S.excludeUntil) {
            // just re-centred by the arena: the teleport's ticks are left out, and the first tick
            // after them has no "last tick" (no speed / ground change across the teleport)
            CaseRun& c = S.cur;
            c.prevGround = -1; c.st.havePrev = false; c.st.chainBroken = true; c.st.groundRun = 0; c.st.vgTick = -1;
            // the velocity graph's jump in flight (or landed in these ticks) spans the teleport:
            // its gain is left out like jump_gain's (vg_cut counts them)
            long landed = VelocityGraph::g_landed.load();
            long skip = landed + (VelocityGraph::detail::g_inJump ? 1 : 0);
            if (skip > c.st.vgSkipUpTo) c.st.vgSkipUpTo = skip;
            c.botHave = false;
        } else SampleConditions(r, S, sp, gr);
        if (g_cfg.rage_enabled) {
            ++S.cur.rageTicks;
            if (Ragebot::g_target) { ++S.cur.targetTicks; if (S.foundTick < 0) S.foundTick = r.tick; }
        } else S.foundTick = -1;
        // a press: on this tick (before this step) or after the last tick's step (a later
        // CreateMove call of that tick: judged on that tick's state, this tick's is the shot's)
        LONG seq = Ragebot::g_shotSeq;
        if (seq != S.lastSeq) {
            S.lastSeq = seq;
            bool now = Ragebot::g_pressNow;
            const Ragebot::ShotInfo& si = Ragebot::g_shot;
            const Ragebot::Acc& acc = Ragebot::g_acc;
            float psp = now ? sp : S.prevSp;
            bool pgr = now ? gr : S.prevGr;
            S.cur.presses.push_back({ psp, now || leashed ? -1.f : sp, !pgr, S.foundTick >= 0 ? r.tick - S.foundTick : -1,
                                      pgr, now || leashed ? -1 : (gr ? 1 : 0), si.pspeed, acc.vmax > 1.f ? acc.vmax : S.cur.vmax,
                                      si.air && si.pred && si.pair <= kWindowAir, si.fallback, si.wall, si.dmg, si.air, si.pair, si.pvz, si.hc });
            {   // anti-aim targets: the aimed group vs the group the line meets first, the target's pose
                Press& pr = S.cur.presses.back();
                pr.aimHb = si.hitbox;
                pr.firstGroup = FirstGroup(si.pawn, si.tick, si.eye, si.point);
                pr.tick = si.tick;
                float bp = 0.f, by = 0.f;
                if (BotPose(r.local, si.pawn, bp, by)) { pr.bPitch = bp; pr.bYawRel = by; }
                if ((si.hitbox == Ragebot::HbHead || si.hitbox == Ragebot::HbNeck) && !si.wall && r.ctx && Autowall::Begin(r.local, r.ctx->weapon)) {
                    int hg = 0, walls = 0;
                    float d = Autowall::Damage(si.eye, si.point, si.pawn, hg, walls);
                    if (d > 0.f && walls == 0) pr.awGroup = hg;
                }
            }
            S.needAfter = now;
            S.foundTick = -1;                     // the next press counts from the target found again
        }
        S.prevSp = sp; S.prevGr = gr;
        Vector3 o = GetAbsOrigin(r.local);
        if (g_condTurn != 0.f) {                  // the view turning every tick (a mouse turn), through setang
            if (!g_condTurnInit) { Vector3 va = ViewAngles(r.client); g_condTurnYaw = va.y; g_condTurnPitch = va.x; g_condTurnInit = true; }
            g_condTurnYaw = AntiAim::Normalize(g_condTurnYaw + g_condTurn);
            Console::ExecF("setang %.3f %.3f 0", g_condTurnPitch, g_condTurnYaw);
        }
        if (g_condCircle && (r.tick % 4) == 0) {  // strafing left around the bot, facing it
            uintptr_t pawn = 0;
            if (EnemySlot(r.local, pawn)) {
                Vector3 d = GetAbsOrigin(pawn) - o;
                Console::ExecF("setang 0 %.1f 0", atan2f(d.y, d.x) * 57.29578f);
            }
        }
        bool moving = g_condKeys || g_condStrafe || g_condCircle || g_condBhop || g_condJumpEvery;
        ULONGLONG now = GetTickCount64();
        // the arena's own leash and checks replace the plain leash while it is on
        if (S.arenaOn) { ArenaTick(r, S, o, sp, gr, moving); return; }
        // not while a press waits for its speed after (next tick): the setpos would be measured
        if (moving && !S.needAfter && S.haveSpot && S.leash > 0.f && Dist2D(o, Vector3(S.rs.spot.x, S.rs.spot.y, 0.f)) > S.leash && now - S.lastLeash > 1000) {
            S.lastLeash = now; S.leashTick = r.tick;
            Console::ExecF("setpos %.1f %.1f %.1f", S.rs.spot.x, S.rs.spot.y, S.rs.spot.z);
            Log::Info("[test] leash: %.0f units from the spot, put back", Dist2D(o, Vector3(S.rs.spot.x, S.rs.spot.y, 0.f)));
        }
    }

    inline void ResetForRestart(State& S) {
        S.cur = CaseRun{};
        Baseline(S.cur);
        S.cur.logStart = ShotLog::g_count;
        S.nextCase = 0; S.table.clear();
        S.placed = S.botMoves = S.mimic = S.spotKicked = false;
        BoneDiff::g_on = false;
        S.settleFrom = -1;
        S.lastTick = S.foundTick = -1; S.needAfter = false;
        S.lastSeq = Ragebot::g_shotSeq;
        S.arenaOn = S.retrying = false; S.caseStep = 0; S.envWhy.clear();
        S.excludeUntil = S.quietUntil = -1; S.lastReset = -1000;
        CondReset();
        Hold(0);
    }

    inline bool OnOff(const std::string& s) { return s == "on"; }

    inline Res Exec(Run& r, State& S, const Instr& in);

    // The settings / conditions of an instruction of a case given up as ENV, applied at once so
    // the next case starts with the state the script meant (set, cmd, leash, botmove, mimic, the
    // conditions' on / off forms, arena off). Everything else (waits, fire, expect, ...) is skipped.
    inline void Replay(Run& r, State& S, const Instr& in) {
        size_t n = in.a.size() - 1;
        switch (in.v) {
        case VSet: case VCmd: case VLeash: case VBotMove: case VMimic: case VCrouch: case VWalk: case VBhop: case VBoneDiff:
            Exec(r, S, in); return;
        case VJump:   if (n >= 1) Exec(r, S, in); return;                                     // not a single "jump"
        case VStrafe: case VCircle: if (in.a[1] == "on" || in.a[1] == "off") Exec(r, S, in); return;
        case VArena:  if (n == 1 && in.a[1] == "off") Exec(r, S, in); return;
        case VTurn:   Exec(r, S, in); return;
        case VMove:
            if (in.a[1] == "off") { Exec(r, S, in); return; }
            if (n == 1) {
                uint64_t b; float f, l;
                if (ParseKeys(in.a[1], b, f, l)) { g_condKeys = b; g_condFwd = f; g_condLeft = l; }
            }
            return;
        default: return;
        }
    }

    // An environment problem (S.envWhy, from a detector or a verb): "[ENV] <reason>". Inside a case:
    // the case starts again in the arena (its checks so far dropped), up to envretries=N times
    // (default 2); then it is reported as ENV (counted apart from FAIL in the DONE line, never
    // passed) and the run goes on with the next case. Outside a case the run ends as ENV.
    inline Res EnvHandle(Run& r, State& S) {
        std::string why;
        why.swap(S.envWhy);
        r.Out("[ENV] %s: %s", S.cur.idx >= 0 ? S.cur.name.c_str() : "-", why.c_str());
        CondReset();
        Hold(0);
        g_cfg.rage_enabled = false;
        g_cfg.bhop_enabled = false;
        Movement::g_testHold = false;
        S.stuckTicks = S.hiddenChecks = 0;
        S.quietUntil = r.tick + 32;
        S.hpPrev = -1; S.havePrevO = false;
        if (S.cur.idx < 0 || !S.caseStep) {
            r.envFail = true;
            return r.Failf("[ENV] %s (outside a case: the run can't go on)", why.c_str());
        }
        size_t dropped = r.checks.size() > S.caseChecks0 ? r.checks.size() - S.caseChecks0 : 0;
        if (r.checks.size() > S.caseChecks0) r.checks.resize(S.caseChecks0);
        int maxRetries = r.ParamI("envretries", 2);
        if (S.caseRetries < maxRetries) {
            ++S.caseRetries; ++S.envRetries;
            r.Out("[ENV] %s: retry %d/%d in the arena (%zu check(s) of the attempt dropped)", S.cur.name.c_str(), S.caseRetries, maxRetries, dropped);
            if (S.arenaOn) r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", S.arena.x, S.arena.y, S.arena.z + 1.f, S.arena.yaw);
            S.retrying = true;
            r.Goto(S.caseStep);
            return Wait;
        }
        ++r.env;
        S.cur.env = true;
        r.Out("[ENV] case %s: environment problem in %d attempt(s), last: %s. Reported as ENV (not a project failure, not a pass)",
              S.cur.name.c_str(), S.caseRetries + 1, why.c_str());
        size_t to = r.i < S.nextCaseStep.size() ? S.nextCaseStep[r.i] : r.steps.size() - 1;
        for (size_t st = r.i; st < to && st >= 1 && st - 1 < S.prog.code.size(); ++st) Replay(r, S, S.prog.code[st - 1]);
        if (S.arenaOn) r.Cmd("setpos %.1f %.1f %.1f", S.arena.x, S.arena.y, S.arena.z + 1.f);
        r.Goto(to);
        return Wait;
    }

    // arena [radius] [reach] | arena off: see tests/Arena.hpp and README "Open arena".
    inline Res ArenaStep(Run& r, State& S, const Instr& in) {
        const auto& a = in.a;
        size_t n = a.size() - 1;
        State::ArenaRun& A = S.ar;
        ULONGLONG now = GetTickCount64();
        S.quietUntil = r.tick + 16;
        if (n == 1 && a[1] == "off") {
            if (S.arenaOn) {
                S.arenaOn = false;
                S.rs.spot = S.preArenaSpot; S.haveSpot = S.preArenaHave;
                r.Out("arena off: back to the script's spot (%.0f %.0f %.0f)", S.rs.spot.x, S.rs.spot.y, S.rs.spot.z);
            }
            return Next;
        }
        auto envFail = [&](const char* fmt, ...) -> Res {
            char b[320];
            va_list v; va_start(v, fmt); vsnprintf(b, sizeof(b), fmt, v); va_end(v);
            S.envWhy = std::string("arena: ") + b;
            return EnvHandle(r, S);
        };
        if (r.First()) {
            if (!Console::Ok()) return r.Failf("arena: console commands unavailable");
            if (!Trace::Ok()) return r.Failf("arena: engine trace unavailable");
            A = State::ArenaRun{};
            double d = 0.0;
            if (n >= 1 && Num(a[1], d)) A.R = (float)d;
            // reach: given, else the farthest "place bot" of the script + 64 (as "spot nuke")
            if (n >= 2 && Num(a[2], d)) A.reach = (float)d;
            else if (S.prog.need > 0.f) A.reach = S.prog.need + 64.f;
            // the traces' range: a clearance is the wall / edge distance minus the player's half
            // width (16), so it has to reach past the radius / reach by that to ever meet them
            A.horizon = fminf(fmaxf(fmaxf(1.5f * A.R, A.R + 32.f), A.reach + 32.f), 3232.f);
            A.clip = Arena::g_useClip = r.ParamI("arena_clip", 1) != 0;
            A.maxDist = r.ParamF("arena_maxdist", 2500.f);
            char m[64]; GameState::Map(m, sizeof(m));
            A.map = m;
            A.t0 = now;
            r.Cmd("sv_cheats 1");
            return Wait;
        }
        if (!r.local || !IsAlive(r.local)) {
            if (now - A.t0 > 6000) return envFail("no live local player for 6 s");
            return Wait;                                  // respawning
        }
        if (!Trace::Ok()) return r.Failf("arena: engine trace unavailable");
        Vector3 o = GetAbsOrigin(r.local);
        auto score = [&](const Arena::Spot& s) { return fminf(s.clear / A.R, A.reach > 0.f ? s.clearYaw / A.reach : 1e9f); };
        auto reject = [&](const char* why) -> Res {
            Arena::MarkBad(A.map, A.best.x, A.best.y);
            r.Out("arena: spot (%.0f %.0f %.0f) rejected after the teleport: %s", A.best.x, A.best.y, A.best.z, why);
            if (++A.rejects >= 4) return envFail("%d spots rejected after the teleport, the last: %s", A.rejects, why);
            A.phase = 0;
            return Wait;
        };

        if (A.phase == 0) {                               // the cached spot and the map's candidates first
            A.q.clear(); A.qi = 0; A.searched = false;
            A.best = {}; A.bestScore = -1.f; A.bestSrc = 0;
            if (const Arena::Cached* c = Arena::Find(A.map, A.clip)) {
                A.q.push_back({ c->s.x, c->s.y, c->s.z + 64.f, 400.f, 1 });
                if (c->searched && c->R == A.R && c->reach == A.reach && c->anchors == Arena::SpawnCount(A.map)) A.knownScore = c->score;
            }
            for (auto& c : Arena::kCands) if (A.map == c.map) A.q.push_back({ c.x, c.y, c.z + 64.f, 400.f, 2 });
            A.phase = 1;
        }
        if (A.phase == 1) {
            LARGE_INTEGER f, t0, t1;
            QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
            bool verbose = r.ParamI("verbose", 0) != 0;
            while (A.qi < A.q.size() && A.evals < 2500) {
                State::ArenaRun::Pt p = A.q[A.qi++];
                if (Arena::IsBad(A.map, p.x, p.y)) continue;
                // the play area: within maxDist of an anchor (a candidate / a spawn seen), when the map has any
                // and inside the map's overview (radar) rectangle, when it is listed (Arena::kOverviews)
                float ad = Arena::AnchorDist(A.map, p.x, p.y);
                bool inMap = Arena::InOverview(A.map, p.x, p.y);
                if (!inMap || (A.maxDist > 0.f && ad > A.maxDist)) {
                    ++A.outside;
                    if (verbose && p.src != 3)
                        r.Out("  arena candidate (%.0f %.0f): outside the play area (%s; %.0f units from the nearest anchor, at most %.0f)", p.x, p.y,
                              inMap ? "inside the map's overview" : "outside the map's overview", ad, A.maxDist);
                    continue;
                }
                float beat = p.src >= 3 && A.bestScore >= 1.f ? A.bestScore * A.R : -1.f;
                Arena::Eval e = Arena::Evaluate(r.local, p.x, p.y, p.zTop, p.drop, A.horizon, beat);
                ++A.evals;
                if (verbose && p.src != 3)
                    r.Out("  arena candidate (%.0f %.0f): %s clear %.0f, %.0f along yaw %.0f", p.x, p.y, e.ok ? "ok" : e.why, e.s.clear, e.s.clearYaw, e.s.yaw);
                if (e.ok && score(e.s) > A.bestScore) { A.bestScore = score(e.s); A.best = e.s; A.bestSrc = p.src; A.bestDist = ad; }
                if (p.src >= 3 && A.bestScore >= 1.f && A.best.clear >= A.horizon * 0.95f - 16.f) { A.qi = A.q.size(); break; }   // as open as it gets
                QueryPerformanceCounter(&t1);
                if ((double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart > 3.0) return Wait;   // 3 ms per tick
            }
            if (A.bestScore < 1.f && !A.searched && A.knownScore >= 0.f && A.bestSrc == 1 && A.bestScore >= A.knownScore - 0.01f) {
                // the same request as the search that found the cached spot, and it still scores
                // that (traced again above): the search would find it again
                A.searched = true; A.refines = 99;
                if (verbose) r.Out("  arena: the cached spot is the best a search found for this radius / reach (score %.2f): no new search", A.bestScore);
            }
            if (A.bestScore < 1.f && !A.searched) {
                // search: rings (320 units apart, out to 2,560) around the script's spot and the
                // candidates (the player only on a map with neither: where the last run left it
                // would make the result depend on the run order); each point from high above
                // (roofs: "on top of the map") and from near the seed's height
                A.searched = true;
                std::vector<Vector3> seeds;
                if (S.haveSpot && !S.arenaOn) seeds.push_back(Vector3(S.rs.spot.x, S.rs.spot.y, S.rs.spot.z));
                for (auto& c : Arena::kCands) if (A.map == c.map) seeds.push_back(Vector3(c.x, c.y, c.z));
                if (seeds.empty()) seeds.push_back(o);
                std::vector<Vector3> uniq;
                for (auto& s : seeds) {
                    bool dup = false;
                    for (auto& u : uniq) if (Dist2D(s, u) < 256.f) dup = true;
                    if (!dup) uniq.push_back(s);
                }
                A.q.clear(); A.qi = 0;
                for (int k = 0; k <= 8; ++k)
                    for (auto& s : uniq) {
                        int cnt = k ? 6 * k : 1;
                        for (int j = 0; j < cnt; ++j) {
                            float ang = 6.2831853f * j / cnt + 0.37f * k, rr = 320.f * k;
                            float x = s.x + cosf(ang) * rr, y = s.y + sinf(ang) * rr;
                            A.q.push_back({ x, y, s.z + 700.f, 1800.f, 3 });
                            A.q.push_back({ x, y, s.z + 100.f, 500.f, 3 });
                        }
                    }
                r.Out("arena: no candidate on %s with %.0f units clear%s: searching %zu points", A.map.empty() ? "?" : A.map.c_str(), A.R,
                      A.reach > 0.f ? " and the reach" : "", A.q.size());
                return Wait;
            }
            if (A.qi < A.q.size() && A.evals < 2500) return Wait;
            // the search's rings are 320 units apart: hill-climb around the best spot (8 directions
            // at 192 / 96 / 48 units) while a round improves it, up to 8 rounds
            if (A.searched && A.bestScore > 0.f && A.bestScore < 1.f && A.refines < 8 && A.bestScore > A.refFrom + 0.002f && A.evals < 2500) {
                A.refFrom = A.bestScore; ++A.refines;
                A.q.clear(); A.qi = 0;
                for (float rr : { 192.f, 96.f, 48.f })
                    for (int j = 0; j < 8; ++j) {
                        float ang = 6.2831853f * j / 8.f + (rr < 100.f ? 0.3927f : 0.f);
                        A.q.push_back({ A.best.x + cosf(ang) * rr, A.best.y + sinf(ang) * rr, A.best.z + 64.f, 200.f, 4 });
                    }
                return Wait;
            }
            if (A.bestScore < 0.5f)
                return envFail("no open area on %s: wanted %.0f units clear around (reach %.0f), the best of %d spots %.0f (%.0f along its yaw); %d outside the play area",
                               A.map.c_str(), A.R, A.reach, A.evals, fmaxf(0.f, A.best.clear), fmaxf(0.f, A.best.clearYaw), A.outside);
            A.phase = 2; A.t0 = now; A.atTicks = 0; A.sentTick = -1000;
        }
        Arena::Spot& b = A.best;
        if (A.phase == 2) {                               // teleport and stand there
            bool at = Dist2D(o, Vector3(b.x, b.y, 0.f)) < 16.f && Grounded(r.local) && fabsf(o.z - b.z) < 16.f;
            if (!at && r.tick - A.sentTick >= 32) {
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", b.x, b.y, b.z + 1.f, b.yaw);
                A.sentTick = r.tick;
            }
            if (!at) { A.atTicks = 0; return now - A.t0 > 3000 ? reject("could not stand there within 3 s") : Wait; }
            if (++A.atTicks < 8) return Wait;
            A.phase = 3; A.tWatch = now; A.airTicks = 0;
            A.hp0 = Read<int32_t>(r.local + EO::m_iHealth);
            A.fullWatch = !Arena::Watched(A.map, b);
        }
        if (A.phase == 3) {                               // no damage / fall / slide: 1 s the first time, else 0.25 s
            int hp = Read<int32_t>(r.local + EO::m_iHealth);
            if (hp < A.hp0) return reject("took damage there");
            if (o.z < b.z - 16.f) return reject("fell");
            if (Dist2D(o, Vector3(b.x, b.y, 0.f)) > 24.f) return reject("slid away");
            if (!Grounded(r.local) && ++A.airTicks > 8) return reject("not on the ground");
            if (now - A.tWatch < (A.fullWatch ? 1000u : 250u)) return Wait;
        }
        if (!S.arenaOn) { S.preArenaSpot = S.rs.spot; S.preArenaHave = S.haveSpot; }
        S.arena = b; S.arenaOn = true; S.arenaOk = A.bestScore >= 1.f; S.arenaR = A.R;
        S.rs.spot = { b.x, b.y, b.z, b.yaw };
        S.haveSpot = true;
        Arena::Store(A.map, A.clip, b, A.searched, A.R, A.reach, A.bestScore, Arena::SpawnCount(A.map));
        S.lastReset = r.tick; S.stuckTicks = S.hiddenChecks = 0;
        S.hpPrev = Read<int32_t>(r.local + EO::m_iHealth); S.havePrevO = false;
        static const char* kSrc[8] = { "-", "cache", "candidate", "search", "search (refined)", "-", "-", "-" };
        if (r.ParamI("verbose", 0)) {
            std::string d;
            for (int i = 0; i < Arena::kDirs; ++i) { char t[24]; snprintf(t, sizeof(t), " %.0f:%.0f%c", Arena::DirYaw(i), b.dirs[i], b.lim[i] ? b.lim[i] : '?'); d += t; }
            r.Out("  arena spot clearance per direction (yaw:units, W wall, L low obstacle, E floor edge / step, - horizon %.0f):%s; %d refine round(s)", A.horizon, d.c_str(), A.refines);
            // the floor along the view (every 16 units; z relative to the spot's floor; 'x': none)
            std::string pr;
            for (float t = 0.f; t <= b.clearYaw && pr.size() < 900; t += 16.f) {
                float h = Arena::FloorAt(r.local, b.x + cosf(b.yaw * 0.017453292f) * t, b.y + sinf(b.yaw * 0.017453292f) * t, b.z + 40.f, 120.f);
                char t2[16];
                if (std::isnan(h)) snprintf(t2, sizeof(t2), " x"); else snprintf(t2, sizeof(t2), " %.0f", h - b.z);
                pr += t2;
            }
            r.Out("  arena floor along yaw %.0f (every 16 u):%s", b.yaw, pr.c_str());
        }
        const char* aw = "none";
        float ad = Arena::AnchorDist(A.map, b.x, b.y, &aw);
        r.Out("arena: %s (%.0f %.0f %.0f) clear=%.0f u, yaw %.0f with %.0f u (wanted %.0f, reach %.0f), from the %s, %d spot(s) checked "
              "(%d outside the play area), %.0f u from the nearest %s (%d spawn(s) seen), %s the map's overview%s",
              A.map.empty() ? "?" : A.map.c_str(), b.x, b.y, b.z, b.clear, b.yaw, b.clearYaw, A.R, A.reach, kSrc[A.bestSrc & 7], A.evals,
              A.outside, ad, aw, Arena::SpawnCount(A.map), Arena::InOverview(A.map, b.x, b.y) ? "inside" : "OUTSIDE",
              S.arenaOk ? "" : "; WARNING: less than wanted (arena_ok 0), the leash re-centres more often");
        return Next;
    }

    // No spot yet: where the player stands, facing the view yaw.
    inline void SpotHereIfNone(State& S, const Run& r) {
        if (S.haveSpot) return;
        Vector3 o = GetAbsOrigin(r.local);
        S.rs.spot = { o.x, o.y, o.z, ViewAngles(r.client).y };
        S.haveSpot = true;
    }

    // wallspot thin|thick [min] [max]: from where the player stands (on the spot), the first
    // direction (from the spot's yaw outwards, 2 deg steps) with a flat wall `min`..`max` units
    // away at eye, head-top, chest and pelvis height, of the wanted thickness (thin: 1-14 units,
    // thick: 32-160), open behind it for 96 units, the floor behind at the spot's height, and
    // blocking the bot's width (rays 18 units to each side of the bot's place hit the wall).
    // The spot's yaw is turned to it; "place bot wall" puts the bot 40 units behind its back face.
    // The sweep starts at `start yaw` (default: the spot's), k-th try at start +-2k deg.
    inline Res WallSpot(Run& r, State& S, const Instr& in) {
        const auto& a = in.a;
        size_t n = a.size() - 1;
        if (!r.local || !IsAlive(r.local)) return r.Failf("wallspot: no live local player");
        if (!Trace::Ok()) return r.Failf("wallspot: engine trace unavailable");
        bool thin = a[1] == "thin";
        double lo = 150.0, hi = 900.0;
        if (n >= 2) Num(a[2], lo);
        if (n >= 3) Num(a[3], hi);
        Spot& sp = S.rs.spot;
        Vector3 o = GetAbsOrigin(r.local);
        if (!S.haveSpot) { sp = { o.x, o.y, o.z, ViewAngles(r.client).y }; S.haveSpot = true; }
        // stand on the spot first (a respawn may have moved us)
        if (r.First()) { r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", sp.x, sp.y, sp.z, sp.yaw); return Wait; }
        if (r.StepMs() < 300) return Wait;
        if (!StandAt(r.local, sp).ok) {                  // 3D, grounded, a floor under the feet (SpotCheck.hpp)
            if ((r.tick % 32) == 0) r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", sp.x, sp.y, sp.z, sp.yaw);
            return r.StepMs() > 3000 ? r.Failf("wallspot: not on the spot after 3 s (at %.0f %.0f %.0f, spot %.0f %.0f %.0f, %s)", o.x, o.y, o.z, sp.x, sp.y, sp.z, Grounded(r.local) ? "grounded" : "not grounded") : Wait;
        }
        Vector3 eye = EyePos(r.local);
        double startYaw = sp.yaw;
        if (n >= 4) Num(a[4], startYaw);
        const float kDeg = 0.017453292f;
        const float hs[5] = { 0.f, 8.f, -26.f, -46.f, -56.f };   // eye, head top, chest, pelvis, knees
        uintptr_t hit = 0;
        auto ray = [&](const Vector3& from, const Vector3& to) { return Trace::Ray(r.local, from, to, Trace::kMaskShot, 3, 0.f, hit); };
        int tried = 0;
        for (int k = 0; k < 180; ++k) {
            float yaw = (float)startYaw + (float)((k + 1) / 2 * 2) * ((k & 1) ? 1.f : -1.f);
            Vector3 dir(cosf(yaw * kDeg), sinf(yaw * kDeg), 0.f), right(sinf(yaw * kDeg), -cosf(yaw * kDeg), 0.f);
            float enter[5] = {}, exitd[5] = {};
            bool ok = true;
            if (r.ParamI("verbose", 0)) {
                Vector3 e = eye;
                float en = ray(e, e + dir * (float)hi) * (float)hi;
                float f = ray(e + dir * (en + 200.f), e + dir * (en - 1.f));
                float te = en + 200.f - f * 201.f;
                r.Out("  wallspot yaw %.0f: enter %.0f back face %.0f (thickness %.1f)", yaw, en, f >= 0.999f ? -1.f : te, f >= 0.999f ? -1.f : te - en);
            }
            for (int h = 0; h < 5 && ok; ++h) {
                Vector3 e = eye + Vector3(0.f, 0.f, hs[h]);
                enter[h] = ray(e, e + dir * (float)hi) * (float)hi;
                if (enter[h] < lo || enter[h] >= hi - 1.f || fabsf(enter[h] - enter[0]) > 6.f) { ok = false; break; }
                Vector3 back = e + dir * (enter[h] + 200.f), front = e + dir * (enter[h] - 1.f);
                float f = ray(back, front);
                if (f >= 0.999f) { ok = false; break; }            // no back face within 200 units
                exitd[h] = enter[h] + 200.f - f * 201.f;
                float th = exitd[h] - enter[h];
                if (thin ? (th < 0.5f || th > 14.f) : (th < 32.f || th > 160.f)) { ok = false; break; }
                Vector3 behind = e + dir * (exitd[h] + 2.f);
                if (ray(behind, behind + dir * 96.f) < 0.99f) ok = false;   // open behind
            }
            if (!ok) continue;
            ++tried;
            float ex = 0.f; for (float x : exitd) ex = fmaxf(ex, x);
            float botDist = ex + 40.f;
            // the floor behind: ~64 under the eye
            Vector3 b = eye + dir * botDist, down = b - Vector3(0.f, 0.f, 100.f);
            float fl = ray(b, down) * 100.f;
            if (fl < 56.f || fl > 72.f) continue;
            // the wall covers the bot's width: rays to its sides stop before the wall's back face
            for (float side : { -18.f, 18.f }) for (int h = 0; h < 5 && ok; ++h) {
                Vector3 e = eye + Vector3(0.f, 0.f, hs[h]);
                Vector3 t = e + dir * botDist + right * side;
                float len = (t - e).Length();
                if (ray(e, t) * len > ex + 1.f) ok = false;
            }
            if (!ok) continue;
            sp.yaw = yaw;
            S.haveWall = true; S.wallEnter = enter[0]; S.wallExit = ex; S.wallBot = botDist;
            r.Cmd("setang 0 %.1f 0", yaw);
            r.Out("wallspot %s: yaw %.1f, wall %.1f..%.1f units (thickness %.1f / %.1f / %.1f / %.1f), bot at %.0f; "
                  "fixed: spot %.1f %.1f %.1f %.1f + place bot %.0f",
                  a[1].c_str(), yaw, enter[0], ex, exitd[0] - enter[0], exitd[1] - enter[1], exitd[2] - enter[2], exitd[3] - enter[3],
                  botDist, sp.x, sp.y, sp.z, yaw, botDist);
            return Next;
        }
        return r.Failf("wallspot %s: no wall %.0f-%.0f units away found from (%.0f %.0f %.0f) (%d candidates failed the floor / width checks)",
                       a[1].c_str(), lo, hi, o.x, o.y, o.z, tried);
    }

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
    // "show <metric>": the value for the log, no check ([INFO], not in the pass / fail counts).
    inline Res ShowMetric(Run& r, State& S, const Instr& in) {
        double v = 0.0;
        if (S.cur.idx >= 0) StabFreeze(S.cur);
        if (!Metric(S, r, in.a[1], v)) return r.Failf("metric %s unavailable", in.a[1].c_str());
        if (NoSamples(v)) r.Out("[INFO] %s: %s: unavailable (0 samples) [line %d]", S.cur.name.c_str(), in.a[1].c_str(), in.line);
        else r.Out("[INFO] %s: %s = %g [line %d]", S.cur.name.c_str(), in.a[1].c_str(), v, in.line);
        return Next;
    }

    inline Res Exec(Run& r, State& S, const Instr& in) {
        const auto& a = in.a;
        size_t n = a.size() - 1;
        ULONGLONG now = GetTickCount64();
        double d = 0.0;
        int iv = 0;
        switch (in.v) {
        case VMap:
            if (r.First()) {
                // already there (e.g. the harness loaded it before the run): no reload
                // (the player may still sit in team select, unspawned: joined below, no reload)
                if (GameState::IsInMap() && GameState::MapIs(a[1].c_str())) {
                    r.Out("map %s: already loaded%s", a[1].c_str(), r.local && IsAlive(r.local) ? "" : " (waiting for a live local player)");
                    S.mapAt = now - 8000; S.joinAt = 0;
                    return (r.local && IsAlive(r.local)) ? (S.mapAt = 0, Next) : Wait;
                }
                r.Cmd("%s", MapCmd(a[1]).c_str()); S.mapAt = now; S.joinAt = 0; return Wait;
            }
            // the old map's live pawn is not the new map's: wait for the name too (review L9)
            if (now - S.mapAt < 8000 || !GameState::MapIs(a[1].c_str())) return Wait;
            if (!r.local || !IsAlive(r.local)) {
                // unassigned / spectator (team select after a map load): join T, every 3 s until alive
                uintptr_t ctl = r.ctx ? r.ctx->controller : 0;
                int team = ctl ? Read<uint8_t>(ctl + EO::m_iTeamNum) : 0;
                if (team < 2 && now - S.joinAt > 3000) {
                    S.joinAt = now;
                    r.Cmd("jointeam 2 1");
                    r.Out("map %s: local player in team %d, not spawned: jointeam 2", a[1].c_str(), team);
                }
                return Wait;
            }
            S.mapAt = 0;
            return Next;

        case VSpot: {
            Spot& sp = S.rs.spot;
            if (r.First()) {
                if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
                S.arenaOn = false;                       // a spot replaces the arena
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
                Res gate;                                // kNukeSpot on another map: de_nuke first (SpotCheck.hpp)
                if (SpotMapGate(r, sp, S.mapTried, S.mapAt, gate)) return gate;
                r.Cmd("sv_cheats 1; setpos %.1f %.1f %.1f; setang 0 %.1f 0", sp.x, sp.y, sp.z, sp.yaw);
                return Wait;
            }
            if (S.mapAt) {
                // the map we asked for: CreateMove pauses while it loads; then the script again
                if (now - S.mapAt < 8000 || !GameState::MapIs("de_nuke") || !r.local || !IsAlive(r.local)) return Wait;
                S.mapAt = 0;
                ResetForRestart(S);
                // the checks and result lines so far are the first pass's: the rerun makes its own
                // (the header line "==== test ..." stays)
                r.checks.clear();
                size_t head = r.out.find("\r\n");
                r.out.resize(head == std::string::npos ? 0 : head + 2);
                r.Out("map loaded: the script starts again (checks and output before the map load dropped)");
                r.Goto(0);
                return Wait;
            }
            if (r.StepMs() < 400) return Wait;
            Vector3 o = GetAbsOrigin(r.local);
            Stand stand = StandAt(r.local, sp);          // 3D, grounded, a floor under the feet (SpotCheck.hpp)
            bool at = stand.ok;
            char sb[192];
            if (!at && r.StepMs() < 2000 && (r.tick % 16) == 0)
                r.Cmd("sv_cheats 1; setpos %.1f %.1f %.1f; setang 0 %.1f 0", sp.x, sp.y, sp.z, sp.yaw);
            if (a[1] != "nuke") {
                if (at) { r.Out("spot (%.0f %.0f %.0f) yaw %.0f", o.x, o.y, o.z, sp.yaw); return Next; }
                if (r.StepMs() <= 3000) return Wait;
                r.envFail = true;                        // the spot / map, not the project
                return r.Failf("not on the spot (%.0f %.0f %.0f) after 3 s: %s", sp.x, sp.y, sp.z, stand.Text(sb, sizeof(sb)));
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
                r.Cmd("bot_kick; bot_quota_mode normal; bot_quota 0");
                r.Out("spot: line of sight %.0f / %.0f of %.0f units: bots kicked, checking again", free, freeLow, need);
                return Wait;
            }
            if (r.StepMs() < 2000) return Wait;
            if (!S.mapTried) {
                S.mapTried = true;
                r.Out("spot not usable here (at=%d free=%.0f low=%.0f): loading de_nuke", at, free, freeLow);
                r.Cmd("%s", MapCmd("de_nuke").c_str());
                S.mapAt = now;
                return Wait;
            }
            r.envFail = true;
            return r.Failf("spot (%.0f %.0f %.0f) yaw %.0f not usable: at=%d (%s), clear %.0f / %.0f of %.0f units", sp.x, sp.y, sp.z, sp.yaw, at, stand.Text(sb, sizeof(sb)), free, freeLow, need);
        }

        case VSetup:
            // mp_warmup_start restarts the round ~4 s later (measured: everyone back to spawn, a
            // placed bot moved, a draw counted before it lost) and that restart has a freeze time
            // of its own, mp_freezetime 0 or not (T43: 7-11 s; cases run inside it did not fire).
            // Setup waits, like PushRageSetup: 1.5 s at least, then until the freeze time is over
            // (C_CSGameRules::m_bFreezePeriod 0) and the local player is alive, AND at least
            // setupwait=S seconds (default 5, 0 = only the freeze / pawn wait) since its commands
            // (T44 R1-9). Bounded: kSetupWaitMaxMs, then the run fails saying which one never came.
            if (!r.First()) {
                Tests::RoundState rs = Tests::ReadRound(r.client);
                bool alive = r.local && IsAlive(r.local);
                bool freeOk = rs.ok && !rs.freeze;
                ULONGLONG ms = r.StepMs();
                if (ms >= 1500 && freeOk && alive && ms >= (ULONGLONG)(r.ParamF("setupwait", 5.f) * 1000.f)) {
                    r.Out("setup: warmup restart done (freeze time over, alive) after %.1f s", ms / 1000.0);
                    return Next;
                }
                if (ms > kSetupWaitMaxMs)
                    return r.Failf("setup: %s %llu s after the warmup restart", !rs.ok ? "round state (C_CSGameRules) unreadable" :
                                   rs.freeze ? "still in the freeze time" : "no live local player", (unsigned long long)(kSetupWaitMaxMs / 1000));
                return Wait;
            }
            if (!Console::Ok()) return r.Failf("console commands unavailable (see the [console] line at injection)");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first (offline with bots)");
            if (!Trace::Ok()) return r.Failf("engine trace unavailable");
            // the rage scenarios' server (PushRageSetup): no damage that kills, endless warmup, still bots.
            // Bots already there stay ("bots N" kicks only a wrong count / team). No spawn immunity:
            // mp_respawn_immunitytime -1 (negative = off). 0 is NOT off: a respawned bot that stands
            // still (bot_stop) kept m_bGunGameImmunity for good, so the ragebot skipped it (measured:
            // every other rage_move engagement no target, rage_jump / rage_settings no presses, in
            // every run after a script had set 0; the server keeps the value).
            r.Cmd("sv_cheats 1; engine_no_focus_sleep 0; mp_ignore_round_win_conditions 1; mp_respawn_on_death_t 1; "
                  "mp_respawn_on_death_ct 1; mp_autoteambalance 0; mp_limitteams 0; bot_dont_shoot 1; bot_stop 1; "
                  "sv_infinite_ammo 1; mp_freezetime 0; mp_respawn_immunitytime -1");
            r.Cmd("mp_warmup_pausetimer 1; mp_warmup_start");
            r.Cmd("mp_damage_scale_ct_head 0.05; mp_damage_scale_t_head 0.05; mp_damage_scale_ct_body 0.02; mp_damage_scale_t_body 0.02");
            ShotLog::Reset();
            Diag::Reset();
            ShotLog::g_enabled = true;
            ShotLog::g_noSpread = false;
            S.cur.logStart = 0;
            TestOverlay::OnShotLogReset();               // the panel's case counts start at 0 too
            if (!S.setupDone) {
                S.setupDone = true;
                r.cleanup.push_back("host_timescale 1");
                r.cleanup.push_back("weapon_accuracy_nospread 0");
                r.cleanup.push_back("mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1");
            }
            r.Out("setup: aimpunch %s, hit counter %s; waiting for the warmup restart's freeze time (and %.1f s at least)", AimPunch::Ok() ? "ok" : "OFF",
                  ShotLog::HitCounter(r.local) >= 0 ? "ok" : "OFF (health fallback)", r.ParamF("setupwait", 5.f));
            return Wait;

        case VCmd: {
            r.Cmd("%s", in.tail1.c_str());
            // cvars these scripts change: put back at the end of the run whatever happens
            if (in.tail1.find("sv_subtick_movement_view_angles") != std::string::npos) r.cleanup.push_back("sv_subtick_movement_view_angles 1");
            if (in.tail1.find("net_fakelag") != std::string::npos) r.cleanup.push_back("net_fakelag 0");
            if (in.tail1.find("net_fakeloss") != std::string::npos) r.cleanup.push_back("net_fakeloss 0");
            if (in.tail1.find("mp_teammates_are_enemies") != std::string::npos) r.cleanup.push_back("mp_teammates_are_enemies 0");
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
            if (a[1] == "strafe_yaw_ref") {   // test hook, not a setting: the running step yaw starts from this command's base yaw (0) or the previous command's (1)
                Movement::g_testYawRef = atoi(in.tail2.c_str());
                r.Out("set strafe_yaw_ref = %d (test hook)", Movement::g_testYawRef);
                return Next;
            }
            if (a[1] == "strafe_classic") {   // test hook: 1 = the classic strafe (keys only) even with subtick view angles on
                Movement::g_testClassic = atoi(in.tail2.c_str());
                r.Out("set strafe_classic = %d (test hook)", Movement::g_testClassic);
                return Next;
            }
            if (std::atomic<int>* hook = ChamsTestHook(a[1])) {   // test hook, not a setting (ChamsTestHook)
                *hook = atoi(in.tail2.c_str());
                r.Out("set %s = %d (test hook)", a[1].c_str(), hook->load());
                return Next;
            }
            if (!CfgSet(g_cfg, a[1].c_str(), in.tail2.c_str(), err)) return r.Failf("set: %s", err.c_str());
            CfgGet(g_cfg, a[1].c_str(), v);
            r.Out("set %s = %s", a[1].c_str(), v.c_str());
            return Next;
        }

        case VBots: {
            Int(a[1], iv, 1, 10);
            if (!r.local) return r.Failf("no local player");
            int team = Read<uint8_t>(r.local + EO::m_iTeamNum);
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
                    if (S.rs.botSlot) {
                        r.Cmd("bot_quota_mode normal; bot_quota %d", iv);   // no late extra bot (SetEnemyBots)
                        r.Out("%d enemy bot(s) already there (kept), the first in slot %d", enemies, S.rs.botSlot);
                        return Next;
                    }
                }
                S.rs.bots = {};
            }
            int res = SetEnemyBots(r, iv, S.rs.bots);   // Scenarios.hpp: quota, not bot_add (T64)
            if (res < 0) return r.Failf("bots: not exactly %d enemy bot(s) after 3 tries", iv);
            if (!res) return Wait;
            uintptr_t pawn = 0;
            S.rs.botSlot = EnemySlot(r.local, pawn);
            if (!S.rs.botSlot) return Wait;
            r.Out("%d enemy bot(s), the first in slot %d", iv, S.rs.botSlot);
            return Next;
        }

        case VMate: {
            // a bot on our team (added once if there is none), dist units in front of the spot
            if (!r.local) return r.Failf("no local player");
            int team = Read<uint8_t>(r.local + EO::m_iTeamNum);
            int slot = 0; uintptr_t mp = 0;
            for (int i = 1; i <= 64 && !slot; ++i) {
                uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                if (p && p != r.local && Read<uint8_t>(p + EO::m_iTeamNum) == team && IsAlive(p)) { slot = i; mp = p; }
            }
            RageState& st = S.rs;
            if (r.First()) {
                SpotHereIfNone(S, r);
                double dist = 0.0, side = 0.0;
                Num(a[1], dist); if (n >= 2) Num(a[2], side);
                const float kDeg = 0.017453292f;
                float c = cosf(st.spot.yaw * kDeg), s = sinf(st.spot.yaw * kDeg);
                S.mateTarget = Vector3(st.spot.x + c * (float)dist + s * (float)side, st.spot.y + s * (float)dist - c * (float)side, 0.f);
                S.mateTries = 0; S.matePlace = 0;
                if (!slot) { r.Cmd(team == 2 ? "bot_add_t" : "bot_add_ct"); S.mateAdd = now; }
                return Wait;
            }
            if (!slot) {
                if (now - S.mateAdd > 3000) { r.Cmd(team == 2 ? "bot_add_t" : "bot_add_ct"); S.mateAdd = now; }
                return Wait;
            }
            S.mateSlot = slot;
            if (Dist2D(GetAbsOrigin(mp), S.mateTarget) > 32.f) {
                if (now - S.matePlace > 700) {
                    int mode = st.idxMode < 0 ? 0 : st.idxMode;
                    if (S.mateTries >= 2 && S.mateTries % 2 == 0) mode ^= 1;
                    r.Cmd("setpos_player %d %.1f %.1f %.1f 256", mode == 1 ? slot - 1 : slot, S.mateTarget.x, S.mateTarget.y, st.spot.z + 16.f);
                    S.matePlace = now; ++S.mateTries;
                }
                return Wait;
            }
            r.Out("team mate in slot %d at its place", slot);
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
                SpotHereIfNone(S, r);
                double dist = 0.0, side = 0.0;
                if (a[2] == "wall") {
                    if (!S.haveWall) return r.Failf("place bot wall: no wall found (\"wallspot thin|thick\" first)");
                    dist = S.wallBot;
                } else Num(a[2], dist);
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
            if (Guarded(S) && r.StepMs() > 6000) {               // in the arena: geometry, not the feature
                S.envWhy = slot ? "bot not placed: still " + std::to_string((int)Dist2D(GetAbsOrigin(pawn), st.target)) + " units from its place after 6 s"
                                : std::string("bot not placed: no live enemy bot for 6 s");
                return EnvHandle(r, S);
            }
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
            if (a[1] == "knife") {
                auto knife = [](int d) { return d == 42 || d == 59 || d >= 500; };
                if (knife(GetWeaponDefIndex(GetActiveWeapon(r.client, r.local)))) { g_weaponSelect = 0; return Next; }
                int sel = ForOwnedWeapons(r.client, r.local, [&](uintptr_t, int d) { return knife(d); });
                if (!sel) { if (r.First()) r.Cmd("give weapon_knife"); return Wait; }
                g_weaponSelect = sel;
                return Wait;
            }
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
            if (!g_condBhop && S.cur.idx >= 0) StabFreeze(S.cur);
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
            if (S.retrying && r.i == S.caseStep) {
                // the same case again after an environment problem (EnvHandle)
                S.retrying = false;
                // copies: InitCase clears S.cur before it sets the name (references to it would be empty)
                std::string name = S.cur.name, desc = S.cur.desc;
                InitCase(S, name, desc, S.cur.idx);
                r.Out("---- case %d/%d %s: retry %d (environment)", S.cur.idx + 1, S.prog.cases, S.cur.name.c_str(), S.caseRetries);
                return Next;
            }
            StartCase(r, S, a[1], in.tail2);
            S.caseStep = r.i; S.caseChecks0 = r.checks.size(); S.caseRetries = 0;
            return Next;

        case VArena: return ArenaStep(r, S, in);

        case VTurn:
            g_condTurn = a[1] == "off" ? 0.f : (float)atof(a[1].c_str());
            g_condTurnInit = false;
            RefreshCase(S);
            return Next;

        case VExpect: {
            double v = 0.0, x = 0.0;
            Num(a[3], x);
            if (S.cur.idx >= 0) StabFreeze(S.cur);
            if (!Metric(S, r, a[1], v)) return r.Failf("metric %s unavailable", a[1].c_str());
            if (NoSamples(v)) {
                r.AddCheck(false, "%s: %s: metric unavailable (0 samples: nothing measured) [line %d]", S.cur.name.c_str(), a[1].c_str(), in.line);
                return Next;
            }
            bool ok = Compare(v, a[2], x);
            std::string why = ok ? std::string() : WhyFor(S, a[1]);
            r.AddCheck(ok, "%s: %s = %g (%s %g) [line %d]%s%s", S.cur.name.c_str(), a[1].c_str(), v, a[2].c_str(), x, in.line,
                       why.empty() ? "" : " -- why: ", why.c_str());
            return Next;
        }

        case VExpectBinom: {
            double p = 0.0, alpha = 0.001;
            Rate(a[2], p);                       // "0.62" or "62%" (checked at parse)
            if (n == 3) Num(a[3], alpha);
            Stats x = Compute(S);
            if (x.shots <= 0) {                  // nothing to judge: 0/0 is not a pass
                r.AddCheck(false, "%s: hits %d/%d: no shots fired, the binomial check at p %.2f needs at least one [line %d]",
                           S.cur.name.c_str(), x.hits, x.shots, p, in.line);
                return Next;
            }
            int k = BinomFloor(x.shots, p, alpha);
            r.AddCheck(x.hits >= k, "%s: hits %d/%d (>= %d: binomial floor at p %.2f, alpha %g) [line %d]",
                       S.cur.name.c_str(), x.hits, x.shots, k, p, alpha, in.line);
            return Next;
        }

        case VPrint:
            r.Out("%s", in.tail1.c_str());
            return Next;

        case VWallSpot: return WallSpot(r, S, in);

        case VMark: {
            // the per-tick samples start again (presses and shots stay the case's)
            CaseRun& c = S.cur;
            c.aliveTicks = c.airTicks = c.duckTicks = c.walkingTicks = c.takeoffs = c.landings = 0;
            c.spSum = c.spMax = c.spRatioMax = 0.f;
            c.botSamples = c.botDuckTicks = c.botAirTicks = c.botDmg = c.botDeaths = 0; c.botSpMax = 0.f;
            c.botAngN = 0; c.botPitchMin = c.botYawRelMin = 1e9f; c.botPitchMax = c.botYawRelMax = -1e9f;
            BoneDiff::ResetCase();
            c.errMax = 0.f; c.errSum = 0.0; c.errN = 0;
            for (int& t : c.penTicks) t = 0;
            c.tpMin = 1e9f; c.tpMax = -1.f; c.tpLeaving = 0; c.tpCamMin = -1.f; c.tpOffTicks = 0;
            c.chE0 = Chams::g_enemyDraws.load(); c.chT0 = Chams::g_teamDraws.load(); c.chX0 = Chams::g_xqzDraws.load();
            c.chCC0 = Chams::g_colChanges.load(); c.chR0 = Chams::g_remade.load(); c.chO0 = Chams::g_ovDraws.load(); c.chOX0 = Chams::g_ovXqzDraws.load(); c.chOr0 = Chams::g_origDraws.load(); c.chOC0 = Chams::g_ovColChanges.load(); c.chTM0 = Chams::g_texMissing.load();
            c.chRL0 = Chams::g_remakeLive.load(); c.chPM0 = Chams::g_pairsMade.load();
            c.slowStreak = c.slowSpTicks = 0; c.slowSpMax = 0.f;
            c.dirN = 0; c.dirMax = 0.f; c.dirSum = c.alongSum = 0.0;
            StrafeBaseline(c);
            Ctr::Mark();
            c.marked = true;
            return Next;
        }

        case VAim: {
            if (!r.local) return r.Failf("no local player");
            if (a[1] == "sky")  { r.Cmd("setang -89 %.1f 0", ViewAngles(r.client).y); return Next; }
            if (a[1] == "down") { r.Cmd("setang 89 %.1f 0", ViewAngles(r.client).y); return Next; }
            if (a[1] == "wall") { r.Cmd("setang 0 %.1f 0", S.rs.spot.yaw); return Next; }
            uintptr_t pawn = 0;
            if (!EnemySlot(r.local, pawn)) return r.Failf("aim bot: no enemy bot");
            Vector3 eye = EyePos(r.local), p; int g = 0;
            if (!BotPoint(pawn, eye, a[2] == "head" ? Ragebot::HbHead : Ragebot::HbChest, p, g)) return r.Failf("aim bot: no hitboxes");
            Vector3 d = p - eye;
            float len = d.Length();
            if (!(len > 1.f)) return r.Failf("aim bot: too close");
            r.Cmd("setang %.3f %.3f 0", -asinf(d.z / len) * 57.29578f, atan2f(d.y, d.x) * 57.29578f);
            return Next;
        }

        case VSetFrom: {
            double v = 0.0, off = 0.0;
            if (!Metric(S, r, a[2], v) || NoSamples(v)) return r.Failf("metric %s unavailable", a[2].c_str());
            if (n == 3) Num(a[3], off);
            char val[32];
            snprintf(val, sizeof(val), "%ld", lround(v + off));
            std::string err, got;
            if (!CfgSet(g_cfg, a[1].c_str(), val, err)) return r.Failf("set_from: %s", err.c_str());
            CfgGet(g_cfg, a[1].c_str(), got);
            r.Out("set %s = %s (%s %.2f %+g)", a[1].c_str(), got.c_str(), a[2].c_str(), v, off);
            return Next;
        }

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
                      "cl_lagcompensation_test_target -1; mp_respawn_immunitytime -1");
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
            if (!ServerLog::IsListening()) return Wait;   // Live needs a shot; truth_ok checks that
            {
                char cv[256];
                bool cvOk = ServerLog::LoggingCvars(cv, sizeof(cv));
                r.Out("truth on: listener %s (%ld lines so far, %ld dropped); %s%s", ServerLog::StateName(),
                      ServerLog::g_lines, ServerLog::Drops(), cv, cvOk ? "" : " (server copies not both 1)");
            }
            return Next;

        case VMimic:
            if (a[1] == "off") {
                r.Cmd("bot_mimic 0; bot_mimic_yaw_offset 180");   // 180: the default (the pin)
                S.mimic = false;
                RefreshCase(S);
                return Next;
            }
            // the bot copies our commands (angles + yaw offset, movement, buttons): knives only,
            // so the copied attack does not shoot (resolver/NOTES.txt sec. 3b)
            r.Cmd("bot_knives_only 1; bot_mimic 1; bot_mimic_yaw_offset %s", a[2].c_str());
            if (!S.mimicClean) { S.mimicClean = true; r.cleanup.push_back("bot_mimic 0; bot_mimic_yaw_offset 180; bot_knives_only 0"); }
            S.mimic = true;
            RefreshCase(S);
            return Next;

        case VBoneDiff:
            BoneDiff::g_on = OnOff(a[1]);
            if (BoneDiff::g_on && !BoneDiff::Init()) return r.Failf("bonediff: server reader unavailable: %s", BoneDiff::g_why);
            r.Out("bonediff %s", BoneDiff::g_on ? "on (server reader ready)" : "off");
            return Next;

        case VExpectAgree: {
            Int(a[1], iv, 0, 10000);
            Stats x = Compute(S);
            int dis = x.predN - x.agree;
            r.AddCheck(x.predN > 0 && dis <= iv, "%s: predicted == server on %d/%d shots (disagree %d <= %d) [line %d]",
                       S.cur.name.c_str(), x.agree, x.predN, dis, iv, in.line);
            return Next;
        }

        case VShow: return ShowMetric(r, S, in);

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
        case VSetup:  return (DWORD)kSetupWaitMaxMs + 5000;   // the freeze / pawn wait fails itself at kSetupWaitMaxMs
        case VTruth:  return 5000;      // the probe: 64 ticks + console latency
        case VBots:   Int(in.a[1], iv, 1, 10); return 20000 + 3000 * iv;
        case VPlace:  return 8000;
        case VMate:   return 15000;
        case VWallSpot: return 5000;
        case VArena:  return 60000;     // a search: ~1 spot per tick, up to 2,500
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
        Chams::g_testMissing = 0; Chams::g_testNoFlat = 0; Chams::g_testSlow = 0;   // test hooks: off unless the script sets them
        Movement::g_testYawRef = 0; // test hook: this command's base yaw unless the script sets it
        Movement::g_testClassic = 0;
        std::string err;
        SetCheck check = [](const std::string& field, const std::string& value, std::string& e) {
            Config c = g_cfg;
            if (field == "strafe_yaw_ref" || field == "strafe_classic") {   // test hooks (VSet)
                if (value == "0" || value == "1") return true;
                e = field + " takes 0 or 1"; return false;
            }
            if (ChamsTestHook(field)) {   // test hook (VSet)
                int maxV = field == "chams_test_missing" ? Chams::kTestModes : 1;
                if (value.size() == 1 && value[0] >= '0' && value[0] <= '0' + maxV) return true;
                e = field + " takes 0.." + std::to_string(maxV); return false;
            }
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
            S->lastSeq = Ragebot::g_shotSeq;
            Baseline(S->cur);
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
                const Instr& in = S->prog.code[k];
                // steps that teleport the player: no environment checks now and for 16 ticks after
                if (in.v == VArena || in.v == VPlace || in.v == VSpot || in.v == VMap || in.v == VWallSpot) S->quietUntil = r.tick + 16;
                Sample(r, *S);
                if (!S->envWhy.empty()) {
                    if (in.v == VCase) S->envWhy.clear();      // the last case's lines are all done: too late for it
                    else return EnvHandle(r, *S);
                }
                return Exec(r, *S, in);
            }, TimeoutOf(in) });
        }
        // per runner step (instruction k = step k + 1): the next "case" step after it, or "end"
        S->nextCaseStep.assign(S->prog.code.size() + 2, S->prog.code.size() + 1);
        {
            size_t next = S->prog.code.size() + 1;
            for (size_t k = S->prog.code.size(); k-- > 0;) {
                S->nextCaseStep[k + 1] = next;
                if (S->prog.code[k].v == VCase) next = k + 1;
            }
        }
        r.steps.push_back({ "end", [S](Run& r) -> Res {
            g_cfg.rage_enabled = false;
            CloseCase(r, *S);
            if (r.env || S->envRetries)
                r.Out("environment: %d case(s) ENV, %d retr%s (envretries=%d per case)", r.env, S->envRetries, S->envRetries == 1 ? "y" : "ies",
                      r.ParamI("envretries", 2));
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
