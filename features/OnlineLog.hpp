#pragma once
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../interfaces/Schema.hpp"
#include "../engine/TickContext.hpp"
#include "../engine/GameState.hpp"
#include "../engine/Autowall.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Skeleton.hpp"
#include "Aimbot.hpp"
#include "AntiAim.hpp"
#include "Movement.hpp"
#include "Ragebot.hpp"
#include "ShotLog.hpp"
#include "Records.hpp"

// Online log (g_cfg.online_log, default on): facts about every ragebot shot, the camera under
// anti-aim and the bhop, written to %APPDATA%\MollySDK\log.txt through the non-blocking Log
// (O11), so problems on real (remote) HvH servers can be measured instead of guessed. All
// lines start with "[olog]". Game thread only: Tick runs once per tick (from HitFx::Tick, in
// hkCreateMove after the strafer). Cost: a few reads per tick; the capsule math and the
// player name read happen once per shot; nothing runs per trace.
//
// Lines:
//   header   once per map entry (GameState::MapEpoch): map, local / remote server,
//            -insecure, sv_subtick_movement_view_angles, sv_maxunlag (when client.dll
//            registers it), sv_enablebunnyhopping, sv_jump_spam_penalty_time, sv_gravity,
//            tick rate, ping, build. Entering a map first prints the old map's pending summary
//            and hop batch, then starts every counter afresh (also after Online log off -> on).
//   shot#N   one per ragebot press (Ragebot::g_shotSeq): target, weapon, aimed hitbox +
//            group, centre / multipoint, predicted damage, hit chance (the exact share of the
//            128 samples on the aimed group, recomputed at the press: the ragebot's own
//            figure stops counting once the threshold is met; ">= X%" when it can't be
//            recomputed; "(seed)" = the exact-seed decision), the hit group the
//            eye -> point line enters first on the client capsules (Ragebot::FirstCapsule),
//            visible / autowall, the enemy's pose (pitch, yaw relative to us: facing / side /
//            back), speed and flags, our speed, ping, backtrack ("bt 3t": the record shot
//            was 3 ticks behind the live one, features/Records.hpp; "bt 0": the live one), tick.
//   shot#N -> hit <group> <dmg> / miss (<reason>) / no fire / outcome unknown
//            Hit = the server's hit counter (CCSPlayer_BulletServices::m_totalHitsOnServer,
//            ShotLog::HitCounter) went up: the server's verdict, paired with the newest fired
//            pending shot as ShotLog does. Damage = the target's health drop within kDropWait
//            ticks of it (a kill shows only the health that was left). The group is not sent
//            to the client: it is inferred from the damage against the open-air prediction per
//            group at the press (Autowall::OpenDamage; "~head" = closest), "?" when it can't
//            be told (no drop, autowall off, kill with too little health left).
//            Counter unavailable / saturated (255): a health drop of a pending shot's target.
//            Miss = no hit 16 ticks + our ping (in ticks) after the press. Reason, first match
//            (cheap version of ShotLog's, client side only): wall (shot through a wall), target
//            gone, lagcomp/moved (target off its press velocity's line by > 2 u within 2
//            ticks, or teleported), recoil (centre line misses every capsule), then with the
//            centre line on a capsule ShotLog::JudgeAccuracy (T71): resolver only for an
//            accurate shot (no spread, or recoil index <= 2 and the press-accuracy cone on the
//            capsules >= 95 %; the exact seed alone is not enough online: unverified), else
//            recoil (recoil index > 2: a spray bullet), inaccuracy (moving / firing
//            inaccuracy dominates), spread. The judge's detail follows the label
//            ("miss (resolver: cone 97%) confident", "miss (recoil: recoil idx 4.0, cone 41%, seed)");
//            "confident" = OShot::resolverConfident, the only misses resolver memory may learn from.
//   summary  every kSummaryMs with shots: shots, hits, headshot %, misses by reason, and by
//            the enemy's pose at the press (back / side / facing, pitch down / up / level).
//   cam      anti-aim on: the counters AntiAim keeps (restores, mid-command restores, frames
//            drawn with a sent fake) went up, or the camera pitch sat on the anti-aim pitch
//            for kPitchStuckTicks (pulled down?). At most one line per kCamMs.
//   bhop     with bhop on: per kHopBatch hops, how many went out with no / one / more ground
//            ticks, then speed before landing -> after takeoff in three groups (movement.md F1,
//            F5): "clean" hops (the real bhop / strafer result), hops "capped" by the game
//            (sv_enablebunnyhopping 0: a takeoff above 1.1 x the movement max speed is cut to
//            it; out within 1.5 % of that cap and below the in speed), and "rage" hops (a
//            ragebot ground / air stop or slow walk, Ragebot::g_stopNow / g_plan, or a ragebot
//            press, g_shotSeq, on any tick since the previous takeoff), plus the strafer mode.
//
// Release builds (SDK_DEBUG_CONSOLE 0): Log is compiled out, so Tick does nothing at all.
namespace OnlineLog {

    constexpr int   kRing          = 32;
    constexpr int   kFireTicks     = 4;      // a press must fire within this many ticks (ShotLog::kFireTicks)
    constexpr int   kResolveTicks  = 16;     // + ping ticks: no hit by then = miss (ShotLog::kResolveTicks offline)
    constexpr int   kDropWait      = 6;      // ticks a hit waits for the target's health drop
    constexpr int   kDropKeep      = 8;      // ticks a drop without a hit is kept for one
    constexpr int   kLateTicks     = 8;      // a hit may still turn a miss this old
    constexpr int   kPathTicks     = 2;
    constexpr float kPathDev       = 2.f;
    constexpr float kTeleport      = 400.f;
    constexpr ULONGLONG kSummaryMs = 30000;
    constexpr ULONGLONG kCamMs     = 500;
    constexpr int   kPitchStuckTicks = 32;
    constexpr int   kHopBatch      = 10;
    constexpr uint32_t FL_DUCKING  = 1u << 1;

    enum Reason : int { RWall = 0, RGone, RMoved, RRecoil, RSpread, RResolver, RUnknown, RInacc, RCount };
    inline const char* kReasonNames[RCount] = { "wall", "target gone", "lagcomp/moved", "recoil", "spread", "resolver", "unknown", "inaccuracy" };
    enum Pose : int { PFacing = 0, PSide, PBack, PoseCount };
    inline const char* kPoseNames[PoseCount] = { "facing", "side", "back" };
    enum PitchCls : int { PLevel = 0, PDown, PUp, PitchCount };
    inline const char* kPitchNames[PitchCount] = { "level", "down", "up" };

    // ---- counters (tests/Script.hpp olog_* metrics) ----
    inline volatile LONG g_shots = 0, g_hits = 0, g_misses = 0, g_nofire = 0, g_unknown = 0, g_head = 0;
    inline volatile LONG g_headers = 0, g_summaries = 0, g_camLines = 0, g_hopLines = 0;
    inline volatile LONG g_reason[RCount] = {};    // misses by reason (tests: olog_reason.<name>)
    inline volatile LONG g_resolverConfident = 0;  // resolver misses on hard evidence (OShot::resolverConfident)

    struct OShot {
        int       id;
        int       tick;          // press tick
        int       slot;
        uintptr_t pawn;
        int       hitbox;
        bool      wall, seedHc, centreHit;
        float     spread, inacc;
        int       cone;          // % of the spread cone (sent + punch, press spread / inaccuracy) on a capsule, -1 unknown
        float     recoilIdx;     // m_flRecoilIndex at the press, -1 unreadable
        bool      resolverConfident;   // a resolver miss on hard evidence (ShotLog::JudgeAccuracy): resolver memory learns only from these
        float     yawPress;
        Vector3   tOrigin, tVel;
        float     tDev;
        int       pose, pitchCls;
        float     pred[4];       // open-air damage at the point per group: head, chest, stomach, legs (0 unknown)
        bool      fired;
        int       state;         // 0 pending, 1 hit (waiting for the drop), 2 done, 3 missed (may still turn late)
        int       credit;        // tick of the hit credit
        int       resolve;       // tick it resolved as a miss
        int       reason;        // the miss reason counted for it (-1 none): a late hit takes it back
        int       sumWin;        // the summary window the miss was counted in (g_sumWin)
        bool      used;
    };
    inline OShot g_ring[kRing] = {};
    inline int   g_nextId = 1;

    // ---- per-tick state ----
    inline int       g_lastTick = -1;
    inline LONG      g_lastSeq = -1;
    inline int       g_lastHits = -1;
    inline uintptr_t g_lastWeapon = 0;
    inline int       g_lastNextAttack = 0;
    inline int       g_epoch = -1;
    inline uintptr_t m_iPing = 0;
    inline bool      g_pingTried = false;
    inline uintptr_t g_cvUnlag = 0;
    inline bool      g_unlagTried = false;
    // per-slot health of watched targets (slots with a live shot)
    inline int       g_hp[65] = {};
    inline uintptr_t g_hpPawn[65] = {};
    inline int       g_drop[65] = {};
    inline int       g_dropTick[65] = {};
    inline Vector3   g_pos[65] = {};

    // ---- summary ----
    struct Sum { int shots, hits, head, misses, nofire, unknown; int reason[RCount];
                 int pShots[PoseCount], pHits[PoseCount], pHead[PoseCount];
                 int cShots[PitchCount], cHits[PitchCount], cHead[PitchCount]; };
    inline Sum       g_sum = {};
    inline ULONGLONG g_sumMs = 0;
    inline int       g_sumWin = 0;   // bumped whenever g_sum starts over

    // ---- camera ----
    inline LONG      g_camRest = -1, g_camLeak = 0, g_camTol = 0, g_camDrawn = 0, g_camFrames = 0;
    inline ULONGLONG g_camMs = 0;
    inline int       g_pitchStuck = 0;
    inline bool      g_pitchLogged = false;

    // ---- bhop ----
    inline bool  g_hWasGround = true;
    inline float g_hPrevVz = 0.f;
    inline float g_hFallSpeed = 0.f;   // horizontal speed on the last airborne tick
    inline bool  g_hFalling = false;   // an air phase that came down
    inline int   g_hGround = 0;        // ground ticks since landing
    inline int   g_hN = 0, g_hG0 = 0, g_hG1 = 0, g_hG2 = 0;
    inline int   g_hClean = 0;                         // hops not capped and without a ragebot stop / press
    inline float g_hIn = 0.f, g_hOut = 0.f, g_hWorst = 0.f;   // clean hops
    inline int   g_hCap = 0;   inline float g_hCapIn = 0.f, g_hCapOut = 0.f, g_hCapRef = 0.f;   // capped by the game
    inline int   g_hRage = 0;  inline float g_hRageIn = 0.f, g_hRageOut = 0.f, g_hRageWorst = 0.f;
    inline bool  g_hRageTick = false;                  // a ragebot stop / plan on some tick since the last takeoff
    inline LONG  g_hSeq = -1;                          // Ragebot::g_shotSeq at the last takeoff
    inline volatile LONG g_hopsCapped = 0, g_hopsRage = 0;   // totals (tests)
    // CPlayer_MovementServices::m_flMaxspeed (the speed the bhop cap is 1.1 x of)
    inline uintptr_t m_flMaxspeed = 0;
    inline bool      g_maxspeedTried = false;

    // ---- header cvars (client.dll copies of replicated server cvars) ----
    inline uintptr_t g_cvBhop = 0, g_cvSpam = 0, g_cvGrav = 0;
    inline bool      g_cvMoveTried = false;

    // ---- on / off ----
    inline bool      g_wasOff = false;

    inline const char* WeaponName(int def) {
        switch (def) {
            case 1: return "deagle";   case 2: return "elite";    case 3: return "fiveseven"; case 4: return "glock";
            case 7: return "ak47";     case 8: return "aug";      case 9: return "awp";       case 10: return "famas";
            case 11: return "g3sg1";   case 13: return "galil";   case 14: return "m249";     case 16: return "m4a4";
            case 17: return "mac10";   case 19: return "p90";     case 23: return "mp5sd";    case 24: return "ump45";
            case 25: return "xm1014";  case 26: return "bizon";   case 27: return "mag7";     case 28: return "negev";
            case 29: return "sawedoff"; case 30: return "tec9";   case 31: return "taser";    case 32: return "p2000";
            case 33: return "mp7";     case 34: return "mp9";     case 35: return "nova";     case 36: return "p250";
            case 38: return "scar20";  case 39: return "sg556";   case 40: return "ssg08";    case 60: return "m4a1s";
            case 61: return "usp";     case 63: return "cz75";    case 64: return "revolver";
            default: return nullptr;
        }
    }
    inline const char* GroupName(int g) {
        switch (g) {
            case 0: return "generic"; case 1: return "head"; case 2: return "chest"; case 3: return "stomach";
            case 4: return "l-arm"; case 5: return "r-arm"; case 6: return "l-leg"; case 7: return "r-leg"; case 8: return "neck";
            default: return "none";
        }
    }
    inline int AimedGroup(int hb) {
        switch (hb) {
            case Ragebot::HbHead: return 1; case Ragebot::HbNeck: return 8; case Ragebot::HbChest: return 2;
            case Ragebot::HbStomach: case Ragebot::HbPelvis: return 3; case Ragebot::HbArms: return 4;
            case Ragebot::HbLegs: return 6; default: return -1;
        }
    }

    inline int PingMs(uintptr_t controller) {
        if (!g_pingTried) {
            g_pingTried = true;
            int32_t o = Schema::Offset("CCSPlayerController", "m_iPing");
            m_iPing = o > 0 && o < 0x10000 ? (uintptr_t)o : 0;
        }
        if (!m_iPing || !controller) return -1;
        int p = (int)Read<uint32_t>(controller + m_iPing);
        return p >= 0 && p < 5000 ? p : -1;
    }

    inline float Speed2D(uintptr_t pawn) {
        if (!pawn) return 0.f;
        Vector3 v = Read<Vector3>(pawn + Movement::m_vecAbsVelocity);
        float s = sqrtf(v.x * v.x + v.y * v.y);
        return std::isfinite(s) ? s : 0.f;
    }

    inline void HopClear() {
        g_hN = g_hG0 = g_hG1 = g_hG2 = g_hClean = g_hCap = g_hRage = 0;
        g_hIn = g_hOut = g_hWorst = g_hCapIn = g_hCapOut = g_hCapRef = g_hRageIn = g_hRageOut = g_hRageWorst = 0.f;
    }

    // Everything per map / per on-period starts over: the shot ring, the watched targets,
    // the summary window, the hop batch and the camera counters. (Printing what was pending
    // is the caller's choice: Tick does it on a map change, not after Online log off -> on.)
    inline void Reset() {
        for (OShot& s : g_ring) s.used = false;
        g_lastTick = -1; g_lastSeq = Ragebot::g_shotSeq; g_lastHits = -1; g_lastWeapon = 0; g_lastNextAttack = 0;
        memset(g_hp, 0, sizeof(g_hp)); memset(g_hpPawn, 0, sizeof(g_hpPawn)); memset(g_drop, 0, sizeof(g_drop));
        g_hWasGround = true; g_hFalling = false; g_hGround = 0; g_hPrevVz = 0.f; g_hRageTick = false; g_hSeq = -1;
        HopClear();
        g_pitchStuck = 0; g_pitchLogged = false; g_camRest = -1;
        g_sum = {}; g_sumMs = 0; ++g_sumWin;
    }

    // ---- header ----
    inline void Header(const TickContext& ctx) {
        char map[64] = {};
        GameState::Map(map, sizeof(map));
        const char* cl = GetCommandLineA();
        bool insecure = cl && strstr(cl, "-insecure");
        bool local = GetModuleHandleA("server.dll") != nullptr;
        if (!g_unlagTried) { g_unlagTried = true; g_cvUnlag = GameState::detail::FindFloatCvar("sv_maxunlag"); }
        float unlag = GameState::detail::ReadFloatCvar(g_cvUnlag);
        char unlagS[16];
        if (std::isfinite(unlag)) snprintf(unlagS, sizeof(unlagS), "%.3f", unlag); else snprintf(unlagS, sizeof(unlagS), "%s", "n/a");
        if (!g_cvMoveTried) {
            g_cvMoveTried = true;
            g_cvBhop = GameState::detail::FindBoolCvar("sv_enablebunnyhopping");
            g_cvSpam = GameState::detail::FindFloatCvar("sv_jump_spam_penalty_time");
            g_cvGrav = GameState::detail::FindFloatCvar("sv_gravity");
        }
        int bhopCv = GameState::detail::ReadBoolCvar(g_cvBhop);
        float spam = GameState::detail::ReadFloatCvar(g_cvSpam), grav = GameState::detail::ReadFloatCvar(g_cvGrav);
        char bhopS[8], spamS[16], gravS[16];
        if (bhopCv >= 0) snprintf(bhopS, sizeof(bhopS), "%d", bhopCv); else snprintf(bhopS, sizeof(bhopS), "%s", "n/a");
        if (std::isfinite(spam)) snprintf(spamS, sizeof(spamS), "%.6f", spam); else snprintf(spamS, sizeof(spamS), "%s", "n/a");
        if (std::isfinite(grav)) snprintf(gravS, sizeof(gravS), "%.0f", grav); else snprintf(gravS, sizeof(gravS), "%s", "n/a");
        int ping = PingMs(ctx.controller);
        InterlockedIncrement(&g_headers);
        Log::Info("[olog] header: map %s | server %s | -insecure %s | sv_subtick_movement_view_angles %d | sv_maxunlag %s | "
                  "tickrate 64 | sv_airaccelerate %.1f | sv_enablebunnyhopping %s | sv_jump_spam_penalty_time %s | sv_gravity %s | "
                  "mp_teammates_are_enemies %d | ping %d ms | choke n/a | build %s %s",
                  map[0] ? map : "?", local ? "local (server.dll loaded)" : "remote", insecure ? "yes" : "no",
                  Movement::SubtickViewAngles(), unlagS, GameState::AirAccelerate(), bhopS, spamS, gravS,
                  GameState::TeammatesAreEnemies(), ping, __DATE__, __TIME__);
    }

    // ---- shots ----
    inline OShot* NewShot() {
        OShot* best = &g_ring[0];
        for (OShot& s : g_ring) {
            if (!s.used) return &s;
            if (s.tick < best->tick) best = &s;
        }
        return best;   // the oldest (should be long resolved)
    }

    inline void Press(const TickContext& ctx, const Ragebot::ShotInfo& in) {
        OShot& s = *NewShot();
        memset(&s, 0, sizeof(s));
        s.used = true; s.id = g_nextId++; s.tick = in.tick; s.reason = -1; s.slot = in.slot >= 1 && in.slot <= 64 ? in.slot : 0;
        s.pawn = in.pawn; s.hitbox = in.hitbox; s.wall = in.wall; s.seedHc = in.seedHc;
        s.spread = in.spread; s.inacc = in.inacc;
        uintptr_t pawn = in.pawn;
        // enemy pose, speed, flags
        Vector3 ea = pawn ? Read<Vector3>(pawn + EO::m_angEyeAngles) : Vector3{};
        Vector3 to = pawn ? GetAbsOrigin(pawn) : Vector3{};
        float toUs = Aimbot::CalcAngle(to, ctx.pawn ? GetAbsOrigin(ctx.pawn) : to).y;
        float yawRel = fabsf(Aimbot::AngleDiff(ea.y, toUs));
        if (!std::isfinite(yawRel)) yawRel = 0.f;
        s.yawPress = ea.y; s.tOrigin = to;
        s.tVel = pawn ? Read<Vector3>(pawn + Movement::m_vecAbsVelocity) : Vector3{};
        s.pose = yawRel > 135.f ? PBack : (yawRel > 45.f ? PSide : PFacing);
        s.pitchCls = ea.x > 45.f ? PDown : (ea.x < -45.f ? PUp : PLevel);
        uint32_t fl = pawn ? Read<uint32_t>(pawn + Movement::m_fFlags) : 0;
        float tSpeed = sqrtf(s.tVel.x * s.tVel.x + s.tVel.y * s.tVel.y);
        // the line eye -> point and the centre line (sent + punch): first capsule entered
        // (a backtrack shot: the record's capsules, features/Records.hpp)
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        const Records::Shot* bt = Records::ShotAtTick(in.tick);
        if (bt && bt->slot != in.slot) bt = nullptr;
        int btAge = bt ? bt->age : 0;
        int n = 0;
        if (bt && btAge > 0 && bt->n > 0) { n = bt->n; memcpy(caps, bt->caps, sizeof(Skeleton::Capsule) * (size_t)n); }
        else n = pawn ? Skeleton::HitboxPointsAt(pawn, in.tick, caps, Skeleton::kMaxBoxes) : 0;
        int first = -1;
        Vector3 d = in.point - in.eye;
        float len = d.Length();
        if (n > 0 && len > 1.f) {
            int f = Ragebot::FirstCapsule(in.eye, d * (1.f / len), len + 64.f, caps, n);
            first = f >= 0 ? caps[f].group : -1;
            const float kDeg = 0.017453292f;
            Vector3 a = in.ang + in.punch;
            float sp = sinf(a.x * kDeg), cp = cosf(a.x * kDeg), sy = sinf(a.y * kDeg), cy = cosf(a.y * kDeg);
            s.centreHit = Ragebot::FirstCapsule(in.eye, Vector3(cp * cy, cp * sy, -sp), len + 128.f, caps, n) >= 0;
        }
        // the spread cone at the press accuracy along the bullet's centre line (the miss judge,
        // ShotLog::JudgeAccuracy): the same capsules (a backtrack record's through the override)
        // The same simulation on the aimed group (Ragebot::AimGroup, as the ragebot ran it)
        // gives the full hit chance: the ragebot's own pass (in.hc) stops once enough samples
        // hit, so its figure is only "at least the threshold".
        // The ragebot's own full count (ShotInfo::hcFull) when it made one; else recomputed here.
        s.cone = -1;
        int hcFull = (in.hc >= 0 && !in.seedHc && in.hcFull >= 0) ? in.hcFull : -1;
        s.recoilIdx = ShotLog::RecoilIndex(ctx.weapon);
        if (pawn && ctx.weapon && n > 0 && in.spread + in.inacc > 1e-4f) {
            bool ovr = bt && btAge > 0 && bt->n > 0;
            if (ovr) Skeleton::g_capsOverride = { pawn, bt->n, bt->caps };
            int hcSave = Ragebot::g_hc;
            Ragebot::g_hc = -1;
            Ragebot::HitChanceWith(ctx.weapon, pawn, in.eye, in.ang + in.punch, in.spread, in.inacc, 100.f, true, 0);
            s.cone = Ragebot::g_hc;
            if (in.hc >= 0 && !in.seedHc && hcFull < 0) {
                int ag = Ragebot::AimGroup(in.hitbox);
                if (ag == 0) hcFull = s.cone;   // any capsule: the pass above
                else {
                    Ragebot::g_hc = -1;
                    Ragebot::HitChanceWith(ctx.weapon, pawn, in.eye, in.ang + in.punch, in.spread, in.inacc, 100.f, true, ag);
                    hcFull = Ragebot::g_hc;
                }
            }
            Ragebot::g_hc = hcSave;
            if (ovr) Skeleton::g_capsOverride = {};
        } else if (hcFull < 0 && in.hc >= 0 && !in.seedHc && !(in.spread + in.inacc > 1e-4f)) {
            hcFull = 100;   // no spread: every bullet flies the centre line
        }
        int aimed = AimedGroup(in.hitbox);
        // open-air damage per group (hit group from the damage later)
        if (pawn && Autowall::Begin(ctx.pawn, ctx.weapon)) {
            const int groups[4] = { 1, 2, 3, 6 };
            for (int k = 0; k < 4; ++k) s.pred[k] = Autowall::OpenDamage(in.eye, in.point, pawn, groups[k]);
        }
        // name
        char name[32] = "?";
        if (s.slot) {
            uintptr_t ctrl = GetEntityByIndex(ctx.client, s.slot);
            if (ctrl) {
                struct N { char c[32]; };
                N nm = Read<N>(ctrl + EO::m_iszPlayerName);
                nm.c[31] = 0;
                for (char& c : nm.c) if (c && (c < 32 || c == 127)) c = '_';
                if (nm.c[0]) memcpy(name, nm.c, sizeof(name));
            }
        }
        const char* wn = WeaponName(in.def);
        char wbuf[16];
        if (!wn) { snprintf(wbuf, sizeof(wbuf), "def%d", in.def); wn = wbuf; }
        char dmg[16], hc[16], firstS[40];
        if (in.dmg >= 0.f) snprintf(dmg, sizeof(dmg), "%.0f", in.dmg); else snprintf(dmg, sizeof(dmg), "%s", "n/a");
        if (in.hc < 0)          snprintf(hc, sizeof(hc), "%s", "off");
        else if (in.seedHc)     snprintf(hc, sizeof(hc), "%d%%", in.hc);                 // the exact-seed verdict
        else if (hcFull >= 0)   snprintf(hc, sizeof(hc), "%d%%", hcFull);
        else                    snprintf(hc, sizeof(hc), ">= %.0f%%", g_cfg.rage_hitchance);   // the early-out pass met the threshold
        if (first < 0) snprintf(firstS, sizeof(firstS), "%s", "none");
        else {
            auto part = [](int g) { return g == 5 ? 4 : (g == 7 ? 6 : g); };   // left / right limbs: one part
            snprintf(firstS, sizeof(firstS), "%s %s", GroupName(first), part(first) == part(aimed) ? "ok" : "MISMATCH");
        }
        int ping = PingMs(ctx.controller);
        float me = Speed2D(ctx.pawn);
        char btS[16];   // backtrack: ticks behind the live record ("3t"), "0" = the live one
        if (btAge > 0) snprintf(btS, sizeof(btS), "%dt", btAge); else snprintf(btS, sizeof(btS), "%s", "0");
        if (s.slot) {   // watch the target's health from here
            g_hpPawn[s.slot] = pawn; g_hp[s.slot] = pawn ? Read<int32_t>(pawn + EO::m_iHealth) : 0;
            g_drop[s.slot] = 0; g_pos[s.slot] = to;
        }
        InterlockedIncrement(&g_shots);
        ++g_sum.shots; ++g_sum.pShots[s.pose]; ++g_sum.cShots[s.pitchCls];
        Log::Info("[olog] shot#%d -> %s (%d) %s | aim %s (%s) %s | first %s | dmg %s hc %s%s | %s%s | enemy pitch %.0f %s, yaw %.0f %s, %.0f u/s%s%s | me %.0f u/s ping %d | bt %s | tick %d",
                  s.id, name, s.slot, wn,
                  in.hitbox >= 0 && in.hitbox < Ragebot::HbCount ? Ragebot::kHitboxNames[in.hitbox] : "?", GroupName(aimed),
                  in.index >= Ragebot::kSurface ? "multipoint" : "center",
                  firstS, dmg, hc, in.seedHc ? " (seed)" : "",
                  in.wall ? "autowall" : "visible", in.fallback ? " fallback" : "",
                  ea.x, kPitchNames[s.pitchCls], yawRel, kPoseNames[s.pose], tSpeed,
                  (fl & Movement::FL_ONGROUND) ? " ground" : " air", (fl & FL_DUCKING) ? " duck" : "",
                  me, ping, btS, in.tick);
    }

    // The hit group a health drop fits best (open-air prediction), -1 unknown.
    inline int GroupFromDamage(const OShot& s, int dmg, bool killed) {
        const int groups[4] = { 1, 2, 3, 6 };
        if (!(s.pred[0] > 0.f) || dmg <= 0) return -1;
        if (killed) {
            // only the health left: head when it is more than any body part could do
            float body = s.pred[1] > s.pred[2] ? s.pred[1] : s.pred[2];
            return (float)dmg > body * 1.05f + 1.f ? 1 : -1;
        }
        int best = -1; float bd = 1e9f;
        for (int k = 0; k < 4; ++k) {
            if (!(s.pred[k] > 0.f)) continue;
            float e = fabsf(s.pred[k] - (float)dmg);
            if (e < bd) { bd = e; best = groups[k]; }
        }
        return best;
    }

    inline void Hit(OShot& s, int dmg, bool killed, int tick, bool late) {
        s.state = 2;
        int g = GroupFromDamage(s, dmg, killed);
        bool head = g == 1;
        InterlockedIncrement(&g_hits);
        if (head) InterlockedIncrement(&g_head);
        ++g_sum.hits; ++g_sum.pHits[s.pose]; ++g_sum.cHits[s.pitchCls];
        if (head) { ++g_sum.head; ++g_sum.pHead[s.pose]; ++g_sum.cHead[s.pitchCls]; }
        if (late && s.reason >= 0) {
            // take the miss back: totals always, the summary only if it is still the window
            // the miss was counted in (an already printed summary keeps it)
            InterlockedDecrement(&g_misses);
            InterlockedDecrement(&g_reason[s.reason]);
            if (s.resolverConfident) InterlockedDecrement(&g_resolverConfident);
            if (s.sumWin == g_sumWin) { --g_sum.misses; --g_sum.reason[s.reason]; }
            s.reason = -1; s.resolverConfident = false;
        }
        char dmgS[64];
        if (dmg > 0) snprintf(dmgS, sizeof(dmgS), "%d", dmg); else snprintf(dmgS, sizeof(dmgS), "%s", "(damage not seen: outcome hit, group unknown)");
        Log::Info("[olog] shot#%d -> hit %s%s %s%s%s (%d ticks)", s.id, g >= 0 ? "~" : "", g >= 0 ? GroupName(g) : "?", dmgS,
                  killed ? " kill" : "", late ? " (late, was logged as a miss)" : "", tick - s.tick);
    }

    inline void Miss(OShot& s, int tick) {
        s.state = 3; s.resolve = tick;
        uintptr_t now = s.slot ? EntityCache::g_slotPawn[s.slot].load(std::memory_order_relaxed) : 0;
        int r;
        float yawNow = now == s.pawn && now ? Read<Vector3>(now + EO::m_angEyeAngles).y : s.yawPress;
        float dyaw = fabsf(Aimbot::AngleDiff(yawNow, s.yawPress));
        float speed = sqrtf(s.tVel.x * s.tVel.x + s.tVel.y * s.tVel.y);
        char why[40] = "";
        if (s.wall)                                       r = RWall;
        else if (!now || now != s.pawn)                   r = RGone;
        else if (speed > kTeleport || s.tDev > kPathDev)  r = RMoved;
        else if (!s.centreHit)                            r = RRecoil;
        else {
            // centre line on a capsule: resolver only when the shot was accurate (one judge
            // for both logs; online the seed is never server-verified)
            ShotLog::Judge j = ShotLog::JudgeAccuracy(s.spread, s.inacc, s.cone, s.recoilIdx, s.seedHc, false);
            r = j.label == ShotLog::JAccurate ? RResolver : j.label == ShotLog::JRecoil ? RRecoil :
                j.label == ShotLog::JInacc ? RInacc : RSpread;
            s.resolverConfident = r == RResolver && j.confident;
            memcpy(why, j.why, sizeof(why));
        }
        InterlockedIncrement(&g_misses);
        InterlockedIncrement(&g_reason[r]);
        if (s.resolverConfident) InterlockedIncrement(&g_resolverConfident);
        ++g_sum.misses; ++g_sum.reason[r];
        s.reason = r; s.sumWin = g_sumWin;
        Log::Info("[olog] shot#%d -> miss (%s%s%s)%s%s | enemy yaw moved %.0f deg since the press | spread+inacc %.4f recoil idx %.1f", s.id, kReasonNames[r],
                  why[0] ? ": " : "", why, s.resolverConfident ? " confident" : "", s.centreHit ? "" : " centre line off the capsules",
                  std::isfinite(dyaw) ? dyaw : 0.f, s.spread + s.inacc, s.recoilIdx);
    }

    // ---- summary ----
    // force: print what the window has now (map change), however long it ran.
    inline void Summary(ULONGLONG now, bool force = false) {
        if (!g_sumMs) g_sumMs = now;
        if (!force && now - g_sumMs < kSummaryMs) return;
        ULONGLONG span = now - g_sumMs;
        g_sumMs = now;
        const Sum& x = g_sum;
        if (x.shots == 0) return;   // outcomes of older shots stay for the next window
        char buf[900];
        int o = snprintf(buf, sizeof(buf), "[olog] summary %llus: shots %d hits %d (head %d = %.0f%% of hits) misses %d nofire %d unknown %d | misses:",
                         (unsigned long long)((force ? span : kSummaryMs) / 1000), x.shots, x.hits, x.head, x.hits ? 100.0 * x.head / x.hits : 0.0,
                         x.misses, x.nofire, x.unknown);
        for (int i = 0; i < RCount && o > 0 && o < (int)sizeof(buf); ++i)
            if (x.reason[i]) o += snprintf(buf + o, sizeof(buf) - o, " %s %d", kReasonNames[i], x.reason[i]);
        for (int i = 0; i < PoseCount && o > 0 && o < (int)sizeof(buf); ++i)
            o += snprintf(buf + o, sizeof(buf) - o, "%s %s %d/%d hs %d", i ? "," : " | pose shots/hits:", kPoseNames[i], x.pShots[i], x.pHits[i], x.pHead[i]);
        for (int i = 0; i < PitchCount && o > 0 && o < (int)sizeof(buf); ++i)
            o += snprintf(buf + o, sizeof(buf) - o, "%s %s %d/%d hs %d", i ? "," : " | pitch:", kPitchNames[i], x.cShots[i], x.cHits[i], x.cHead[i]);
        InterlockedIncrement(&g_summaries);
        Log::Info("%s", buf);
        g_sum = {};
        ++g_sumWin;
    }

    // ---- camera under anti-aim ----
    inline void Camera(const TickContext& ctx, ULONGLONG now) {
        LONG rest = AntiAim::g_restores, leak = AntiAim::g_camLeaks, tol = AntiAim::g_tolRestores,
             drawn = AntiAim::g_drawnLeaks, frames = AntiAim::g_leakFrames;
        if (g_camRest < 0 || !g_cfg.aa_enabled) {
            g_camRest = rest; g_camLeak = leak; g_camTol = tol; g_camDrawn = drawn; g_camFrames = frames;
            g_pitchStuck = 0; g_pitchLogged = false;
            return;
        }
        // the camera pitch on the anti-aim pitch for a while (pulled down / up, or the player looks there)
        float aaPitch = g_cfg.aa_pitch == AntiAim::PitchDown ? 89.f : (g_cfg.aa_pitch == AntiAim::PitchUp ? -89.f : NAN);
        Vector3 cam = ctx.client ? Read<Vector3>(ctx.client + offsets::client::dwViewAngles) : Vector3{};
        if (AntiAim::g_active && std::isfinite(aaPitch) && fabsf(cam.x - aaPitch) < 1.f) {
            if (++g_pitchStuck >= kPitchStuckTicks && !g_pitchLogged) {
                g_pitchLogged = true;
                InterlockedIncrement(&g_camLines);
                Log::Warn("[olog] cam: camera pitch %.1f has been on the anti-aim pitch (%.0f) for %d ticks (pulled %s, or you look there) | real view %.1f %.1f",
                          cam.x, aaPitch, g_pitchStuck, aaPitch > 0.f ? "down" : "up", AntiAim::g_viewX, AntiAim::g_viewY);
            }
        } else {
            if (g_pitchLogged && g_pitchStuck >= kPitchStuckTicks) Log::Info("[olog] cam: camera pitch off the anti-aim pitch again (%.1f)", cam.x);
            g_pitchStuck = 0; g_pitchLogged = false;
        }
        bool changed = rest != g_camRest || drawn != g_camDrawn || frames != g_camFrames;
        if (!changed || now - g_camMs < kCamMs) return;
        g_camMs = now;
        InterlockedIncrement(&g_camLines);
        Log::Info("[olog] cam: camera put back from sent angles +%ld (mid-command +%ld, mouse-delta +%ld) | frames drawn with a fake +%ld | Present saw a fake +%ld | camera %.1f %.1f, sent %.1f %.1f",
                  (long)(rest - g_camRest), (long)(leak - g_camLeak), (long)(tol - g_camTol), (long)(drawn - g_camDrawn),
                  (long)(frames - g_camFrames), cam.x, cam.y, AntiAim::g_sentPitch, AntiAim::g_sentYaw);
        g_camRest = rest; g_camLeak = leak; g_camTol = tol; g_camDrawn = drawn; g_camFrames = frames;
    }

    // ---- bhop ----
    inline const char* StrafeName() {
        if (!g_cfg.strafe_mode) return "off";
        if (Movement::g_sClassic) return "classic";
        return g_cfg.strafe_mode == Movement::StrafeSubtick ? "subtick" : "directional";
    }
    inline float Pct(float in, float out) { return in > 0.f ? 100.f * (out - in) / in : 0.f; }
    inline void HopFlush() {
        if (!g_hN) return;
        InterlockedIncrement(&g_hopLines);
        char clean[96], cap[112], rage[96];
        if (g_hClean) snprintf(clean, sizeof(clean), "clean %d: in -> out avg %.0f -> %.0f (%+.1f%%), worst %+.1f%%",
                               g_hClean, g_hIn / g_hClean, g_hOut / g_hClean, Pct(g_hIn, g_hOut), g_hWorst);
        else snprintf(clean, sizeof(clean), "%s", "clean 0");
        if (g_hCap) snprintf(cap, sizeof(cap), "capped by the game %d (cap ~%.0f): %.0f -> %.0f (%+.1f%%)",
                             g_hCap, g_hCapRef / g_hCap, g_hCapIn / g_hCap, g_hCapOut / g_hCap, Pct(g_hCapIn, g_hCapOut));
        else snprintf(cap, sizeof(cap), "%s", "capped by the game 0");
        if (g_hRage) snprintf(rage, sizeof(rage), "rage stop / shot %d: %.0f -> %.0f (%+.1f%%), worst %+.1f%%",
                              g_hRage, g_hRageIn / g_hRage, g_hRageOut / g_hRage, Pct(g_hRageIn, g_hRageOut), g_hRageWorst);
        else snprintf(rage, sizeof(rage), "%s", "rage stop / shot 0");
        Log::Info("[olog] bhop %d hops: no ground tick %d, 1 ground tick %d, 2+ %d | %s | %s | %s | strafer %s, sv_subtick_movement_view_angles %d, sv_enablebunnyhopping %d",
                  g_hN, g_hG0, g_hG1, g_hG2, clean, cap, rage, StrafeName(), Movement::SubtickViewAngles(),
                  GameState::detail::ReadBoolCvar(g_cvBhop));
        // since the last bhop line: the mean tick fraction the decisions' commands were predicted
        // at (Movement::LandPhaseShift) and new commands that repeated the last client_tick
        static double s_phaseSum = 0.0;
        static int    s_phaseN = 0;
        static long   s_sameTick = 0;
        // and the landing error against the game's jump record (Movement::LandMeasure)
        static double s_landSum = 0.0;
        static long   s_landN = 0, s_landMiss = 0, s_landNoOff = 0, s_spamLater = 0;
        int  phN = Movement::g_landPhaseN - s_phaseN;
        long sameTick = Movement::g_seqNewSameTick - s_sameTick;
        long landN = Movement::g_landErrN - s_landN, landMiss = Movement::g_landMiss - s_landMiss;
        long landNoOff = Movement::g_landNoOff - s_landNoOff, spamLater = Movement::g_spamGameLater - s_spamLater;
        if (phN > 0 || sameTick > 0) {
            char ph[64] = "";
            if (phN > 0) snprintf(ph, sizeof(ph), "landing phase avg %.2f (%d decisions%s)",
                                  (Movement::g_landPhaseSum - s_phaseSum) / phN, phN, Movement::g_dbgLandPhase ? ", applied" : "");
            if (sameTick > 0) Log::Info("[olog] bhop %s%snew commands on a repeated client_tick %ld", ph, ph[0] ? " | " : "", sameTick);
            else              Log::Info("[olog] bhop %s", ph);
        }
        if (landN > 0 || landMiss > 0 || landNoOff > 0)
            Log::Info("[olog] bhop landing vs the game's record: %ld compared, err avg %+.3f tick | no prediction %ld | no tick offset %ld | spam penalty later by the record %ld",
                      landN, landN > 0 ? (Movement::g_landErrSum - s_landSum) / landN : 0.0, landMiss, landNoOff, spamLater);
        s_landSum = Movement::g_landErrSum; s_landN = Movement::g_landErrN; s_landMiss = Movement::g_landMiss;
        s_landNoOff = Movement::g_landNoOff; s_spamLater = Movement::g_spamGameLater;
        s_phaseSum = Movement::g_landPhaseSum; s_phaseN = Movement::g_landPhaseN; s_sameTick = Movement::g_seqNewSameTick;
        HopClear();
    }
    // The movement max speed the takeoff cap is 1.1 x of, 0 unknown.
    inline float MoveMaxSpeed(const TickContext& ctx) {
        if (!g_maxspeedTried) {
            g_maxspeedTried = true;
            int32_t o = Schema::Offset("CPlayer_MovementServices", "m_flMaxspeed");
            m_flMaxspeed = o > 0 && o < 0x10000 ? (uintptr_t)o : 0;
        }
        float v = 0.f;
        if (m_flMaxspeed && Ragebot::m_pMovementServices) {
            uintptr_t ms = Read<uintptr_t>(ctx.pawn + Ragebot::m_pMovementServices);
            if (ms > 0x10000) v = Read<float>(ms + m_flMaxspeed);
        }
        if (!(v > 50.f && v < 1000.f)) {   // fall back to the weapon's GetMaxSpeed
            float w = 0.f;
            v = (ctx.weapon && Ragebot::MaxSpeed(ctx.weapon, w) && w > 50.f && w < 1000.f) ? w : 0.f;
        }
        return v;
    }
    inline void Hops(const TickContext& ctx) {
        if (!Movement::g_bhopOn || !ctx.alive) {
            HopFlush();
            g_hFalling = false; g_hGround = 0; g_hWasGround = true;
            g_hRageTick = false; g_hSeq = -1;
            return;
        }
        bool ground = Movement::OnGround(ctx.pawn);
        Vector3 v = Read<Vector3>(ctx.pawn + Movement::m_vecAbsVelocity);
        float sp = sqrtf(v.x * v.x + v.y * v.y);
        if (!std::isfinite(sp)) return;
        // this tick's ragebot movement (OnlineLog runs after the ragebot and the strafer)
        if (Ragebot::g_stopNow || Ragebot::g_plan != Ragebot::PlanNone) g_hRageTick = true;
        if (g_hSeq < 0) g_hSeq = Ragebot::g_shotSeq;
        if (!ground && v.z < 0.f) { g_hFalling = true; g_hFallSpeed = sp; g_hGround = 0; }
        if (ground) ++g_hGround;
        // takeoff: rising fast after a fall (a jump at the landing time has no ground tick at all)
        bool takeoff = !ground && v.z > 150.f && (g_hPrevVz <= 0.f || g_hWasGround);
        if (takeoff && g_hFalling) {
            if (g_hGround <= 16) {
                ++g_hN;
                if (g_hGround == 0) ++g_hG0; else if (g_hGround == 1) ++g_hG1; else ++g_hG2;
                float pct = g_hFallSpeed > 1.f ? 100.f * (sp - g_hFallSpeed) / g_hFallSpeed : 0.f;
                bool rage = g_hRageTick || Ragebot::g_shotSeq != g_hSeq;
                // the game's cap (sv_enablebunnyhopping 0 or unknown): out cut to 1.1 x max speed
                float capRef = GameState::detail::ReadBoolCvar(g_cvBhop) == 1 ? 0.f : 1.1f * MoveMaxSpeed(ctx);
                bool capped = !rage && capRef > 0.f && g_hFallSpeed > sp + 1.f && fabsf(sp - capRef) <= 0.015f * capRef;
                if (rage) {
                    ++g_hRage; g_hRageIn += g_hFallSpeed; g_hRageOut += sp;
                    if (pct < g_hRageWorst) g_hRageWorst = pct;
                    InterlockedIncrement(&g_hopsRage);
                } else if (capped) {
                    ++g_hCap; g_hCapIn += g_hFallSpeed; g_hCapOut += sp; g_hCapRef += capRef;
                    InterlockedIncrement(&g_hopsCapped);
                } else {
                    ++g_hClean; g_hIn += g_hFallSpeed; g_hOut += sp;
                    if (pct < g_hWorst) g_hWorst = pct;
                }
                if (g_hN >= kHopBatch) HopFlush();
            }
            g_hFalling = false; g_hGround = 0;
            g_hRageTick = false; g_hSeq = Ragebot::g_shotSeq;
        }
        g_hWasGround = ground; g_hPrevVz = v.z;
    }

    // Once per tick (dedupes the tick's later calls), from HitFx::Tick.
    inline void Tick(const TickContext& ctx) {
        if constexpr (!Log::kEnabled) { (void)ctx; return; }   // release: no log output, so no work
        if (!g_cfg.online_log) { g_lastSeq = Ragebot::g_shotSeq; g_lastTick = -1; g_wasOff = true; return; }
        if (g_wasOff) {
            // back on: what was pending is stale (shots would resolve as false misses, the hit
            // counter's rise while off would be credited to them); start over without printing
            g_wasOff = false;
            Reset();
        }
        int tick = ctx.tick;
        if (tick < 0 || tick == g_lastTick) return;
        // header on every entry into a map: the old map's pending summary / hop batch first
        int ep = GameState::MapEpoch();
        if (ep != g_epoch && GameState::IsInMap() && ctx.controller) {
            if (g_epoch >= 0) { Summary(GetTickCount64(), true); HopFlush(); }
            g_epoch = ep;
            Reset();
            Header(ctx);
        }
        if (!ctx.pawn) return;
        bool firstTick = g_lastTick < 0;
        g_lastTick = tick;
        ULONGLONG now = GetTickCount64();

        // watched targets: health drops and positions
        bool any = false;
        for (OShot& s : g_ring) if (s.used && s.state != 2) { any = true; break; }
        if (any) {
            for (OShot& s : g_ring) {
                if (!s.used || s.state == 2 || !s.slot) continue;
                int i = s.slot;
                if (g_hpPawn[i] != s.pawn) continue;
                uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                // the shot's own pawn (also while dormant / dead: the entity cache drops it then)
                int hp = Read<int32_t>(s.pawn + EO::m_iHealth);
                if (hp < 0) hp = 0;
                if (hp < g_hp[i]) { if (!g_drop[i]) g_dropTick[i] = tick; g_drop[i] += g_hp[i] - hp; g_hp[i] = hp; }
                int dt = tick - s.tick;
                if (pawn == s.pawn && dt > 0 && dt <= kPathTicks) {
                    Vector3 o = GetAbsOrigin(pawn);
                    float dev = (o - (s.tOrigin + s.tVel * ((float)dt / 64.f))).Length();
                    if (dev > s.tDev) s.tDev = dev;
                }
            }
            for (int i = 1; i <= 64; ++i) if (g_drop[i] && tick - g_dropTick[i] > kDropKeep) g_drop[i] = 0;
        }

        // new press
        LONG seq = Ragebot::g_shotSeq;
        if (firstTick) g_lastSeq = seq;
        if (seq != g_lastSeq) { g_lastSeq = seq; Press(ctx, Ragebot::g_shot); }

        // fired: the weapon's next attack tick moved forward
        uintptr_t w = ctx.weapon;
        int na = (w && ShotLog::m_nNextPrimaryAttackTick) ? Read<int32_t>(w + ShotLog::m_nNextPrimaryAttackTick) : 0;
        if (w && w == g_lastWeapon && na > g_lastNextAttack) {
            OShot* best = nullptr;
            for (OShot& s : g_ring)
                if (s.used && s.state == 0 && !s.fired && tick - s.tick <= kFireTicks && (!best || s.tick > best->tick)) best = &s;
            if (best) best->fired = true;
        }
        g_lastWeapon = w; g_lastNextAttack = na;

        // hits: the server's counter (else a drop on a pending fired shot's target)
        int hits = ShotLog::HitCounter(ctx.pawn);
        bool counter = hits >= 0 && hits < ShotLog::kHitsMax;
        int k = (counter && g_lastHits >= 0 && hits > g_lastHits) ? hits - g_lastHits : 0;
        if (hits >= 0) g_lastHits = hits;
        if (!counter) {
            // fallback: a health drop credits the newest pending fired shot at THAT target
            // (not the newest pending shot overall, which may be at another one)
            OShot* best = nullptr;
            for (OShot& s : g_ring)
                if (s.used && s.state == 0 && s.fired && s.slot && g_drop[s.slot] && s.tick < tick && (!best || s.tick > best->tick)) best = &s;
            if (best) { best->state = 1; best->credit = tick; best->resolve = 0; }
        }
        for (int pass = 0; pass < 2 && k > 0; ++pass) {
            while (k > 0) {
                OShot* best = nullptr;
                for (OShot& s : g_ring) {
                    if (!s.used || s.tick >= tick) continue;
                    bool ok = pass == 0 ? (s.state == 0 && s.fired) : (s.state == 3 && tick - s.resolve <= kLateTicks);
                    if (ok && (!best || s.tick > best->tick)) best = &s;
                }
                if (!best) break;
                if (pass == 1) { best->state = 1; best->credit = tick; best->resolve = -1; }   // late: Hit() fixes the counts
                else { best->state = 1; best->credit = tick; best->resolve = 0; }
                --k;
            }
        }

        int pingT = PingMs(ctx.controller);
        int window = kResolveTicks + (pingT > 0 ? pingT * 64 / 1000 : 0);
        if (window > 64) window = 64;
        for (OShot& s : g_ring) {
            if (!s.used) continue;
            if (s.state == 1) {
                // a hit: its damage is the target's drop (waits up to kDropWait ticks)
                bool late = s.resolve < 0;
                int i = s.slot;
                bool killed = i && g_hp[i] <= 0;
                if (i && g_drop[i]) { int d = g_drop[i]; g_drop[i] = 0; Hit(s, d, killed, tick, late); }
                else if (tick - s.credit > kDropWait) {
                    InterlockedIncrement(&g_unknown); ++g_sum.unknown;
                    Hit(s, 0, false, tick, late);
                }
            } else if (s.state == 0) {
                if (!s.fired && tick - s.tick > kFireTicks) {
                    s.state = 2;
                    InterlockedIncrement(&g_nofire); ++g_sum.nofire;
                    Log::Info("[olog] shot#%d -> no fire (the weapon's next attack tick did not move within %d ticks)", s.id, kFireTicks);
                } else if (s.fired && tick - s.tick > window) {
                    Miss(s, tick);
                }
            } else if (s.state == 3 && tick - s.resolve > kLateTicks) {
                s.state = 2;
            }
        }

        Summary(now);
        Camera(ctx, now);
        Hops(ctx);
    }
}
