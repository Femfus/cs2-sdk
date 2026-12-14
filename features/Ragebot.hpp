#pragma once
#include <Windows.h>
#include <cmath>
#include <cstring>
#include <imgui.h>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../debug/Profile.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "../interfaces/Schema.hpp"
#include "../input/Input.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Skeleton.hpp"
#include "AntiAim.hpp"          // SaveFake, g_stop, m_MoveType
#include "Movement.hpp"         // OnGround, m_vecAbsVelocity (auto-stop)
#include "Aimbot.hpp"           // CalcAngle, FOVDist, Clamp
#include "../engine/UserCmd.hpp"
#include "../engine/TickContext.hpp"
#include "AimPunch.hpp"         // recoil compensation
#include "../engine/Trace.hpp"
#include "../engine/Visibility.hpp"
#include "../engine/Autowall.hpp"
#include "../engine/Seed.hpp"         // exact spread seed (rage_seedhc)
#include "Records.hpp"                 // backtrack records (rage_backtrack)

// Ragebot core (ROADMAP Phase 3, Rage tab): hitscan + multipoint, target selection,
// autofire and auto-scope. Runs in hkCreateMove after the original, before anti-aim, and
// replaces the legit aimbot while enabled (Aimbot::Allowed returns false then).
//
// Once per client_tick (CreateMove also runs once per frame on the same command):
//   1. Candidates: alive, non-dormant enemies (team check), not spawn-protected
//      (m_bGunGameImmunity), inside the max FOV. Ordered by the selection mode; players
//      the visibility check (R5) last saw fully hidden go to the back of the list.
//   2. Scan: one pass goes over the points of every candidate in two phases. Phase 0:
//      the capsule centres of the selected hitboxes, candidate by candidate, in hitbox
//      priority order (head, neck, chest, stomach, pelvis, arms, legs). Phase 1 (multipoint
//      only): the surface points (radius x scale, pulled in by the spread cone: BuildPoints;
//      to the sides as seen from the eye, plus
//      the top of the head), again candidate by candidate. Each point is one bullet-mask
//      trace eye -> point, visible when it stops on the target pawn (trace + hit entity).
//      The first visible point wins. See "cost" below for the budget and the shortcuts.
//   3. Shoot: when the weapon can fire this tick (next primary attack tick <= tick base,
//      clip > 0, not reloading) and the hit chance is met, the command presses IN_ATTACK
//      (UserCmd::Cmd::Press: button value, changed mask, a press step at when = 0; on the
//      weapon's ready tick at its m_flNextPrimaryAttackTickRatio instead, PressWhen) and is
//      aimed through the silent path (base + input history angles, movement fix,
//      SaveFake; the CRC once at the end of hkCreateMove). The tick after a press
//      releases (with a release step), so semi-automatic weapons fire again. Turned off
//      on the press tick itself (a later CreateMove call of that command), the press and
//      its aim stay and the release comes on the next tick (ReleaseAndReset).
//      Snipers press IN_ATTACK2 first when unscoped. The R8 revolver is skipped (RageGunDef).
//      Rage key Mouse 1 (with autofire): the player's own held attack is taken out of every
//      command of a tick with a target that the ragebot doesn't press (StripUserAttack), so
//      the gates below decide the shot; with no target the click fires as usual.
//      A press is decided on the tick's first CreateMove call; a later call of the same
//      command that adds a jump takes it back (CancelPress) and ends a ground stop.
//      An unreadable tick (client_tick -1) lets go of everything (ReleaseAndReset).
//   Recoil compensation (rage_rcs): the bullet leaves along eye angles + the aim punch
//      (features/AimPunch.hpp, read through the game's own function), so the command is
//      aimed at the point's angle minus the punch, and the hit chance is simulated along
//      the direction the bullet will really take (sent angles + punch) either way.
//
// Cost (ROADMAP Phase 5: 100 us per tick for all of our own work; a trace is ~10 us):
//   - At most kTraceBudget traces per tick for the pass (kReadyBudget on a tick the weapon
//     can fire when the last scan had one candidate). When the budget runs out, the
//     next tick carries on from the same place (phase, candidate, point), so a long pass
//     is spread over a few ticks instead of costing ~280 us on one. A point is only used
//     on the tick it was traced (or from a recent visibility result, below), never carried
//     over from an earlier tick, so a found point is never stale. The candidate order is
//     rebuilt every tick; if it changed, the resumed pass may skip or repeat a few points
//     until it wraps around, which only delays a find by a tick or two.
//   - Centres of every candidate come before any surface point: a centre is the surest
//     hit, and a player with no visible centre rarely shows a usable edge either.
//     Candidates: the player shot last (if seen visible) first, then those the visibility
//     check saw visible, unknown, hidden; by the selection mode within each.
//   - Capsules are read once per (pawn, tick) (Skeleton::HitboxPointsAt) for every user
//     of them in the decision (points, hit chance, seed, BetterPoint, the autowall skips).
//   - The visibility check (engine/Visibility.hpp) already traces one centre per body part
//     (the thickest capsule: head_0, spine_1, pelvis, leg_upper, arm_upper), in the order
//     head, chest, stomach, legs, arms, stopping at the first visible one. Those exact
//     centres are not traced again when its result is fresh: a part it saw visible on a
//     command at most kVisAcceptTicks ticks back counts as visible (the check runs after
//     the ragebot in a CreateMove call, so that is the previous tick's), and parts it saw
//     hidden at most kVisSkipTicks back are skipped (the player's other capsules are still
//     traced). Trade-off: the player may have moved since (~4 units a tick at full run
//     speed): a just-uncovered centre waits up to kVisSkipTicks, a just-covered one can
//     draw one shot into the cover. Other capsules and the surface points are always
//     traced on the spot.
//   - The point that was used last (sticky) is re-traced once when the pass has not found
//     anything this tick (budget out mid-pass), so a target that stays in view is shot
//     every tick for 1 trace while the pass keeps looking for better points.
//   Typical: enemy in the open, 0-1 trace; one hidden enemy plus one partly visible,
//   2-7 (budget + sticky); worst case kTraceBudget + 1 = 7 traces (~70 us) per tick,
//   kReadyBudget + 1 = 11 on a ready tick with one candidate; backtrack adds up to
//   kBtTraces, and BetterPoint (a press tick whose hit chance failed) up to kFbTraces while
//   the tick is under budget + kFbTraces. All of them count in g_traces.
//   Hit chance adds no traces: up to kHcSamples tests against the capsules near the aim
//   line, only on ticks the weapon can fire; beyond kHc2dMin units in 2D (the capsules
//   projected once onto the aim plane), closer the exact 3D ray-capsule test.
//   g_decQpc / g_decN / g_decMaxQpc: the time of each tick's decision (tests read them);
//   the profile line shows "rage decide" and its parts per decision.
//
//   4. Auto-stop (rage_autostop, "auto-stop" below): when a shot is held back by the hit
//      chance only because running makes the gun inaccurate, the command stops the player
//      (counter-strafe, then no input) until the weapon is accurate, then fires. A shot
//      whose hit chance already passes while on the ground above the accuracy line is
//      held too: stop first, press once under the line. With the hit chance off (0 %)
//      the same holds: auto-stop alone keeps the shot until speed2D < 0.34 x max speed
//      (target found, on the ground, no jump; the early stop before the weapon is ready
//      works the same way).
//
//   5. Autowall + minimum damage (rage_autowall, rage_mindmg; engine/Autowall.hpp). Off:
//      visible points only, no damage check (exactly as before). On (and Autowall::Ok()):
//      every point must predict at least min(rage_mindmg, target health) damage. A visible
//      point uses the open-air formula (range falloff + hitgroup / armor scaling, no engine
//      call). A hidden point gets one autowall call (the game's own bullet chain), which
//      counts as kAwCost traces against kTraceBudget, at most kAwPerTick per tick. Visible
//      wins: the first wallbang point of the pass is kept, the pass goes on looking for a
//      visible one within the budget, and only when none turns up this tick is the wallbang
//      point used (the cursor stays, so later ticks keep looking for visible points; the
//      sticky point is re-checked first, with one more autowall call if it is hidden).
//      Worst case per tick: kTraceBudget trace units (e.g. 2 traces + 2 autowall calls)
//      + the sticky point (1 trace + 1 autowall call).
//      No call (and no budget) for a hidden point that can't make it anyway (WallSkip):
//      even open air at the best hitgroup it can land on is under the damage wanted (limbs:
//      their own factor, so legs / arms are skipped when the minimum damage is over what
//      a limb can take), or the hit chance can't reach rage_hitchance there even standing
//      still (HcPossible). Not done: ordering the hidden points by damage (the hitbox
//      priority is already head, neck, chest, stomach, pelvis, arms, legs).
//
//   6. Shot-tick accuracy, jump shots, slow walk (PredictAcc, PlanMove; details there). The
//      hit chance uses the inaccuracy the server will see on the shot tick (after this
//      command's move: speed, vz, in-air penalty floor), not GetInaccuracy's last-tick value.
//      A tick that presses jump or lands never fires, nor one that lands within kLandTicks
//      ticks (LandingSoon). In the air the auto-stop counter-
//      strafes before the apex window when a shot there can pass (scoped SSG 08). Slow walk
//      (rage_slowwalk) keeps the player under 0.30 x max speed while a target is in sight.
//      A point failing the hit chance falls back to the best other hitbox (BetterPoint).
//      Prediction unavailable (schema / vdata checks): GetInaccuracy as before, one line.
//
//   7. Exact seed hit chance (rage_seedhc, SeedHitChance below; engine/Seed.hpp). With the
//      hit chance on, the press tick's own bullet is computed (seed of the sent angles and
//      the tick, the spread draws, the shot-tick inaccuracy) instead of 128 samples: it
//      hits -> press, it misses -> hold. rage_seedwait N > 0: when no tick within the next N
//      hits either (same angles), the 128-sample hit chance decides instead. Spread getters
//      unavailable: the samples as before.
//
//   8. Teleport guard (TpTrack / TpHold): no press at a target for kTpHoldTicks ticks after
//      its origin jumped more than kTpJump units in one tick, or after it (re)appeared
//      (spawn, respawn, back from dormant): lag compensation has no record across the jump
//      and the client may still be interpolating it. Counted in g_tpHeld. Separate from
//      the local player's own teleport wait (SelfTpTrack, g_selfTpWaits), checked first.
//
// Hook points: VisibleDamageOk / WallDamageOk (minimum damage, autowall) and
// HitChanceOk (spread simulation against the target's hitbox capsules, below).
namespace Ragebot {

    // ---- options (menu order) ----
    enum Select : int { SelFov = 0, SelDistance, SelHealth, SelCycle, SelCount };
    inline const char* kSelectNames = "FOV\0Distance\0Health\0Cycle\0";

    enum Hitbox : int { HbHead = 0, HbNeck, HbChest, HbStomach, HbPelvis, HbArms, HbLegs, HbCount };
    inline const char* kHitboxNames[HbCount] = { "Head", "Neck", "Chest", "Stomach", "Pelvis", "Arms", "Legs" };
    constexpr int kAllHitboxes = (1 << HbCount) - 1;

    enum Stop : int { StopOff = 0, StopQuick, StopFull, StopCount };
    inline const char* kStopNames = "Off\0Quick\0Full\0";

    // activation key choices: 0 = always while enabled
    inline const int   kKeyCodes[] = { 0, VK_XBUTTON1, VK_XBUTTON2, VK_SHIFT, VK_MENU, VK_LBUTTON };
    inline const char* kKeyNames   = "Always\0Mouse 4\0Mouse 5\0Shift\0Alt\0Mouse 1\0";
    constexpr int kKeyCount = sizeof(kKeyCodes) / sizeof(kKeyCodes[0]);
    inline int KeyIndex(int vk) { for (int i = 0; i < kKeyCount; ++i) if (kKeyCodes[i] == vk) return i; return 0; }

    // Profile zone of one tick's decision: "rage scan" / "rage hc" / "rage better" print
    // their time per decision against it (Profile::Zone::per), not per call.
    inline Profile::Zone* DecideZone() {
        PROFILE_ZONE_PTR(z, "rage decide", "game");
        return z;
    }
    inline bool IsKeyCode(int vk) { for (int i = 0; i < kKeyCount; ++i) if (kKeyCodes[i] == vk) return true; return false; }

    constexpr int       kTraceBudget = 6;     // scan traces per tick (+1 for the sticky point)
    constexpr int       kReadyBudget = 10;    // ... on a tick the weapon can fire with one candidate
    constexpr int       kMaxPoints   = 64;
    constexpr int       kVisAcceptTicks = 1;  // reuse a "visible" visibility result up to this many ticks old
    constexpr int       kVisSkipTicks   = 6;  // skip centres a visibility result this recent saw hidden (~94 ms)
    constexpr int       kSurface     = 10;    // Point::index of the first surface point (centres: 0..9)

    // ---- schema fields (resolved by Resolve(); 0 = not found, that check is skipped) ----
    inline uintptr_t m_nNextPrimaryAttackTick = 0;   // C_BasePlayerWeapon, GameTick_t (int32)
    // optional: where inside the ready tick the weapon is ready (0..1). Missing: presses at 0.
    inline uintptr_t m_flNextPrimaryAttackTickRatio = 0;   // C_BasePlayerWeapon, float
    inline uintptr_t m_iClip1                 = 0;   // C_BasePlayerWeapon, int32
    inline uintptr_t m_bInReload              = 0;   // C_CSWeaponBase, bool
    inline uintptr_t m_nTickBase              = 0;   // CBasePlayerController, uint32
    inline uintptr_t m_bIsScoped              = 0;   // C_CSPlayerPawn, bool
    inline uintptr_t m_bGunGameImmunity       = 0;   // C_CSPlayerPawn, bool (spawn protection)
    inline uintptr_t m_weaponMode             = 0;   // C_CSWeaponBase, int32 (0 primary, 1 secondary)
    inline uintptr_t m_flRecoilIndex          = 0;   // C_CSWeaponBase, float
    inline uintptr_t m_flMaxSpeed             = 0;   // CCSWeaponBaseVData, CFiringModeFloat (2 floats, by m_weaponMode)
    // shot-tick accuracy (optional: m_fAccuracyPenalty missing = the penalty is taken as
    // inaccuracy - move - air; m_bIsWalking missing = never walking, the steeper curve)
    inline uintptr_t m_fAccuracyPenalty       = 0;   // C_CSWeaponBase, float
    inline uintptr_t m_bIsWalking             = 0;   // C_CSPlayerPawn, bool
    // air / ground acceleration scale (missing: 1 on the ground, kAirFriction in the air)
    inline uintptr_t m_pMovementServices      = 0;   // C_BasePlayerPawn, pointer
    inline uintptr_t m_flSurfaceFriction      = 0;   // CPlayer_MovementServices_Humanoid, float
    // CCSWeaponBaseVData (required for the prediction: any missing = prediction off)
    inline uintptr_t vd_spread = 0, vd_stand = 0, vd_jump = 0, vd_land = 0, vd_move = 0;   // CFiringModeFloat
    inline uintptr_t vd_jumpInit = 0, vd_jumpApex = 0;                                       // float
    inline bool      g_predFail = false;   // shot-tick prediction can't work in this build: old behaviour

    // Hit chance: the weapon's own spread getters, as virtual calls. Found at load from
    // the client's fire code, which reads them right before FX_FireBullets (client+0x80366B
    // in build 2000951; the function at +0x80D1E0 / +0x80BEB0 in the C_CSWeaponBase vtable
    // and every gun's vtable checked offline):
    //   mov rax,[rsi] ; mov rcx,rsi ; call [rax+S]          ; S: GetSpread()      -> xmm7
    //   mov rax,[rsi] ; xor r8d,r8d ; xor edx,edx ; mov rcx,rsi
    //   movaps xmm7,xmm0 ; call [rax+I]                     ; I: GetInaccuracy(0, 0) -> xmm6
    // FX_FireBullets (client+0xD20EE0) clamps the inaccuracy to 1 and hands both to the
    // spread function (client+0xD216F0), see SpreadOffset below.
    // GetSpread is just vdata->m_flSpread[m_weaponMode]; the first time a weapon vtable is
    // seen its body is checked to read m_weaponMode (`movsxd rdx,[rcx+m_weaponMode]`),
    // which confirms the index. 0 = not found: hit chance is off (every shot allowed).
    inline constexpr const char* kSigSpreadCalls =
        "48 8B 06 48 8B CE FF 90 ? ? ? ? 48 8B 06 45 33 C0 33 D2 48 8B CE 0F 28 F8 FF 90 ? ? ? ?";
    inline uint32_t  o_getSpread     = 0;     // vtable byte offsets (0xBD0 / 0xCF8 in build 2000951)
    inline uint32_t  o_getInaccuracy = 0;
    inline bool      g_stopFail      = false; // auto-stop can't work in this build: off (fail closed)

    inline uintptr_t FindField(const char* const* classes, int n, const char* field) {
        for (int i = 0; i < n; ++i) {
            int32_t off = Schema::Offset(classes[i], field);
            if (off > 0 && off < 0x10000) {
                Log::Info("[ragebot] %s::%s = 0x%X", classes[i], field, off);
                return (uintptr_t)off;
            }
        }
        Log::Warn("[ragebot] %s not found in the schema: that check is skipped", field);
        return 0;
    }

    // ---- server movement cvars (L14) ----
    // The movement prediction (PredictSpeed, PredictMove2D, Landing / LandingSoon, the air
    // stop) uses the server's sv_accelerate, sv_friction, sv_stopspeed, sv_gravity and
    // sv_maxspeed (replicated, so the client holds the server's values), found once at load
    // the way GameState finds sv_airaccelerate (GameState::detail::FindFloatCvar) and read
    // once per decision (MoveVarsTick). Not found / out of range: the CS2 defaults below (the
    // values the model was measured with). The air ones come from GameState
    // (AirAccelerate / AirMaxWishspeed, 12 / 30 as fallback).
    struct MoveVars { float accel, friction, stopspeed, gravity, maxspeed, airAccel, airWish; };
    constexpr MoveVars kMoveDefaults{ 5.5f, 5.2f, 80.f, 800.f, 320.f, 12.f, 30.f };
    inline MoveVars    g_mv = kMoveDefaults;
    constexpr int      kMoveCvars = 5;
    inline const char* kMoveCvarNames[kMoveCvars] = { "sv_accelerate", "sv_friction", "sv_stopspeed", "sv_gravity", "sv_maxspeed" };
    inline uintptr_t   g_cvMove[kMoveCvars] = {};
    inline void ResolveMoveCvars() {
        int found = 0;
        for (int i = 0; i < kMoveCvars; ++i) {
            g_cvMove[i] = GameState::detail::FindFloatCvar(kMoveCvarNames[i]);
            if (g_cvMove[i]) ++found;
            else Log::Warn("[ragebot] %s not found: the movement prediction uses the default", kMoveCvarNames[i]);
        }
        Log::Info("[ragebot] movement cvars: %d of %d found", found, kMoveCvars);
    }
    inline void MoveVarsTick() {
        auto rd = [](int i, float def, float lo, float hi) {
            float v = GameState::detail::ReadFloatCvar(g_cvMove[i]);   // NaN when unknown
            return (v >= lo && v <= hi) ? v : def;
        };
        MoveVars m;
        m.accel     = rd(0, kMoveDefaults.accel,     0.01f, 1000.f);
        m.friction  = rd(1, kMoveDefaults.friction,  0.f,   100.f);
        m.stopspeed = rd(2, kMoveDefaults.stopspeed, 0.f,   1000.f);
        m.gravity   = rd(3, kMoveDefaults.gravity,   0.f,   10000.f);
        m.maxspeed  = rd(4, kMoveDefaults.maxspeed,  1.f,   10000.f);
        m.airAccel  = GameState::AirAccelerate();
        m.airWish   = GameState::AirMaxWishspeed();
        if (m.accel != g_mv.accel || m.friction != g_mv.friction || m.stopspeed != g_mv.stopspeed ||
            m.gravity != g_mv.gravity || m.maxspeed != g_mv.maxspeed)
            Log::Info("[ragebot] movement cvars: accelerate %.2f friction %.2f stopspeed %.1f gravity %.1f maxspeed %.1f",
                      m.accel, m.friction, m.stopspeed, m.gravity, m.maxspeed);
        g_mv = m;
    }
    // The ground wish speed for a weapon of max speed vmax (CS2 caps it at 260, and at sv_maxspeed).
    inline float WishCap(float vmax) {
        float w = vmax < 260.f ? vmax : 260.f;
        return w < g_mv.maxspeed ? w : g_mv.maxspeed;
    }

    // Call after Schema::Init (hooks/Hooks.hpp, next to SchemaTable::Apply).
    inline void Resolve() {
        static const char* wpn[]  = { "C_BasePlayerWeapon" };
        static const char* cswb[] = { "C_CSWeaponBase", "C_CSWeaponBaseGun" };
        static const char* ctrl[] = { "CBasePlayerController" };
        static const char* pawn[] = { "C_CSPlayerPawn", "C_CSPlayerPawnBase" };
        m_nNextPrimaryAttackTick = FindField(wpn, 1, "m_nNextPrimaryAttackTick");
        m_flNextPrimaryAttackTickRatio = FindField(wpn, 1, "m_flNextPrimaryAttackTickRatio");
        // R8 revolver: it fires only after the hammer is pulled back with attack held (the
        // "postpone fire" fields). The ragebot's one-tick press / release can't do that, so it
        // skips the revolver (RageGunDef). Logged so a later auto-revolver knows what exists.
        {
            int32_t t = Schema::Offset("C_CSWeaponBase", "m_nPostponeFireReadyTicks");
            int32_t f = Schema::Offset("C_CSWeaponBase", "m_flPostponeFireReadyFrac");
            Log::Info("[ragebot] revolver skipped (no auto-revolver); schema postpone fire: ticks 0x%X frac 0x%X",
                      t > 0 ? t : 0, f > 0 ? f : 0);
        }
        m_iClip1                 = FindField(wpn, 1, "m_iClip1");
        m_bInReload              = FindField(cswb, 2, "m_bInReload");
        m_nTickBase              = FindField(ctrl, 1, "m_nTickBase");
        m_bIsScoped              = FindField(pawn, 2, "m_bIsScoped");
        m_bGunGameImmunity       = FindField(pawn, 2, "m_bGunGameImmunity");
        m_weaponMode             = FindField(cswb, 2, "m_weaponMode");
        m_flRecoilIndex          = FindField(cswb, 2, "m_flRecoilIndex");

        o_getSpread = o_getInaccuracy = 0;
        int n = Pattern::Count("client.dll", kSigSpreadCalls, 2);
        uintptr_t site = n == 1 ? Pattern::Find("client.dll", kSigSpreadCalls) : 0;
        uint32_t s = site ? Read<uint32_t>(site + 8)  : 0;
        uint32_t i = site ? Read<uint32_t>(site + 28) : 0;
        auto plausible = [](uint32_t o) { return o >= 0x400 && o < 0x2000 && !(o & 7); };
        if (!site)
            Log::Warn("[ragebot] spread getter calls: %d matches: hit chance off", n);
        else if (!plausible(s) || !plausible(i) || s == i)
            Log::Warn("[ragebot] spread getter offsets 0x%X / 0x%X implausible: hit chance off", s, i);
        else if (!m_weaponMode)
            Log::Warn("[ragebot] m_weaponMode missing (GetSpread can't be checked): hit chance off");
        else {
            o_getSpread = s; o_getInaccuracy = i;
            Log::Ok("[ragebot] GetSpread vtable+0x%X GetInaccuracy vtable+0x%X", s, i);
        }

        // Auto-stop needs GetInaccuracy (its movement term) and the weapon's max speed
        // (GetMaxSpeed = vdata->m_flMaxSpeed[m_weaponMode]). GetMaxSpeed's vtable slot is
        // read from GetInaccuracy's own call to it and checked against these fields on the
        // first weapon (MaxSpeedFn). Anything missing: auto-stop off, one line.
        int32_t ms = Schema::Offset("CCSWeaponBaseVData", "m_flMaxSpeed");
        m_flMaxSpeed = (ms > 0 && ms < 0x10000) ? (uintptr_t)ms : 0;
        const char* why = !o_getInaccuracy ? "GetInaccuracy not found"
                        : !m_flMaxSpeed    ? "CCSWeaponBaseVData::m_flMaxSpeed not in the schema" : nullptr;
        g_stopFail = why != nullptr;
        if (why) Log::Warn("[ragebot] auto-stop off: %s", why);
        else     Log::Ok("[ragebot] auto-stop: CCSWeaponBaseVData::m_flMaxSpeed = 0x%X (GetMaxSpeed checked on the first weapon)",
                         (unsigned)m_flMaxSpeed);

        // Shot-tick accuracy (PredictAcc): the vdata accuracy numbers, the penalty and the
        // walking flag. The weapon -> vdata pointer comes from GetSpread's own body and is
        // checked per weapon against GetSpread / GetMaxSpeed (AccVData). Missing: the hit
        // chance uses GetInaccuracy as it is (the old behaviour), one line.
        m_fAccuracyPenalty = FindField(cswb, 2, "m_fAccuracyPenalty");
        m_bIsWalking       = FindField(pawn, 2, "m_bIsWalking");
        static const char* bpawn[] = { "C_BasePlayerPawn" };
        static const char* msvc[]  = { "CPlayer_MovementServices_Humanoid", "CCSPlayer_MovementServices" };
        m_pMovementServices = FindField(bpawn, 1, "m_pMovementServices");
        m_flSurfaceFriction = FindField(msvc, 2, "m_flSurfaceFriction");
        static const char* bent[] = { "C_BaseEntity" };
        AntiAim::m_flWaterLevel = FindField(bent, 1, "m_flWaterLevel");   // anti-aim: off in water
        auto vdf = [](const char* f) -> uintptr_t {
            int32_t o = Schema::Offset("CCSWeaponBaseVData", f);
            return (o > 0 && o < 0x10000) ? (uintptr_t)o : 0;
        };
        vd_spread   = vdf("m_flSpread");
        vd_stand    = vdf("m_flInaccuracyStand");
        vd_jump     = vdf("m_flInaccuracyJump");
        vd_land     = vdf("m_flInaccuracyLand");
        vd_move     = vdf("m_flInaccuracyMove");
        vd_jumpInit = vdf("m_flInaccuracyJumpInitial");
        vd_jumpApex = vdf("m_flInaccuracyJumpApex");
        const char* pwhy = g_stopFail ? "GetInaccuracy / max speed unavailable"
                         : (!vd_spread || !vd_stand || !vd_jump || !vd_land || !vd_move || !vd_jumpInit || !vd_jumpApex)
                           ? "a CCSWeaponBaseVData accuracy field is missing from the schema" : nullptr;
        g_predFail = pwhy != nullptr;
        if (pwhy) Log::Warn("[ragebot] shot-tick accuracy off (hit chance uses GetInaccuracy as is): %s", pwhy);
        else      Log::Ok("[ragebot] shot-tick accuracy: vdata Stand 0x%X Jump 0x%X Land 0x%X Move 0x%X JumpInitial 0x%X JumpApex 0x%X",
                          (unsigned)vd_stand, (unsigned)vd_jump, (unsigned)vd_land, (unsigned)vd_move,
                          (unsigned)vd_jumpInit, (unsigned)vd_jumpApex);

        Autowall::Resolve();   // fails closed: the ragebot stays visible-only
        ResolveMoveCvars();    // missing: the defaults
    }

    // ---- debug (read by Debug::Tick / the debug draw) ----
    inline int           g_target  = 0;    // slot aimed at on the last scan, 0 = none
    inline int           g_hitbox  = -1;   // Hitbox of the chosen point
    inline int           g_point   = -1;   // point index inside that hitbox (0-9 centre of the n-th capsule, 10+ surface point)
    inline int           g_traces  = 0;    // traces on the last scan (sticky re-trace included)
    inline int           g_maxTraces = 0;  // most traces in one tick since the last report
    inline int           g_reused  = 0;    // centres on the last scan taken from the visibility check instead of a trace
    inline int           g_hc      = -1;   // last hit chance computed, % (-1 = none / off)
    inline volatile LONG g_hcHeld  = 0;    // shots held back by the hit chance
    inline volatile LONG g_shots   = 0;    // attack presses issued
    inline volatile LONG g_scopes  = 0;    // attack2 presses issued (auto-scope)
    inline volatile LONG g_scans   = 0;    // scans run (ticks with a decision)
    inline Vector3       g_aimPoint{};     // world point of the last aim (debug draw)
    inline ULONGLONG     g_aimWhen = 0;
    inline Vector3       g_punch{};        // aim punch read on the last scan that found a point (degrees)
    inline float         g_hcSpread = 0.f; // weapon spread / inaccuracy from the last hit chance
    inline float         g_hcInacc  = 0.f;

    // The last attack press, for the shot log / tests (features/ShotLog.hpp). Written on
    // the game thread when the press is decided; g_shotSeq goes up by one per press.
    struct ShotInfo {
        int       tick;      // command client_tick of the press
        int       def;       // weapon definition index
        int       slot;      // target entity slot
        uintptr_t pawn;      // target pawn
        int       hitbox;    // Ragebot::Hitbox of the point
        int       index;     // point index (see g_point)
        Vector3   eye;       // eye position
        Vector3   point;     // aimed world point
        Vector3   ang;       // angles sent in the command (after recoil compensation)
        Vector3   punch;     // aim punch read on that tick (0 if unavailable)
        bool      rcs;       // recoil compensation was applied
        int       hc;        // hit chance % (-1 off / unavailable)
        float     spread, inacc;
        bool      wall;      // the point was hidden: shot through a wall (autowall)
        float     dmg;       // predicted damage (-1 = not computed: autowall off)
        int       walls;     // penetration records before the target (wall shots)
        // shot-tick accuracy (Acc below; pred false = GetInaccuracy as is)
        bool      pred;      // inacc is the predicted shot-tick inaccuracy
        bool      air;       // airborne after the press tick (a jump shot)
        float     vz, pvz;   // vertical speed at CreateMove / predicted after the tick
        float     pmove, pair;   // predicted move / air terms
        float     pspeed;    // predicted horizontal speed after the tick
        bool      fallback;  // the first point failed the hit chance: another hitbox's point (BetterPoint)
        int32_t   seed;      // spread seed of the press (engine/Seed.hpp), set with seedHc
        bool      seedHc;    // the exact seed decided this press (rage_seedhc)
        // weapon state at the press (why a press may not fire; -1 / -1000 = unreadable)
        int       ready;     // next primary attack tick - tick base (<= 0: ready)
        float     ratio;     // m_flNextPrimaryAttackTickRatio (-1 unreadable)
        float     when;      // the press step's time in the tick (0, or the ratio on the ready tick)
        int       clip;      // m_iClip1
        int       reload;    // m_bInReload (0 / 1, -1 unreadable)
        int       found;     // tick the target was first found in this engagement (-1 unknown)
        // logging only (never decides): the hit chance of every sample (no early out; -1 off /
        // unavailable). hc above stops counting once the answer is known (often 100 at a pass).
        int       hcFull;
        int       atkTick;   // the attack's input history player_tick_count (-1 unread); the seed uses `tick` (L6)
    };
    inline ShotInfo      g_shot{};
    inline volatile LONG g_shotSeq = 0;

    // ---- shot-tick accuracy (PredictAcc, below) ----
    // GetInaccuracy at CreateMove describes the state the previous tick left (velocity,
    // ground, penalty); the server fires after this command's movement. Acc is this tick's
    // prediction for the shot; HitChanceOk uses `pred` while `ok` (reset every tick).
    struct Acc {
        bool      ok;              // predicted for this tick and `weapon`
        uintptr_t weapon;
        float     now, move, air;  // GetInaccuracy and its move / air terms at CreateMove
        float     base;            // now - move - air: accuracy penalty + turning
        float     pen;             // penalty added on the shot tick (in-air floor)
        float     pmove, pair;     // predicted move / air terms
        float     pred;            // predicted inaccuracy (min 1)
        float     vz, pvz;         // vertical speed now / after this tick
        float     speed, pspeed;   // horizontal speed now / after this tick
        float     vmax;            // GetMaxSpeed (accuracy line 0.34 x vmax)
        float     modelErr;        // |model - game| of the move + air terms now (checks the vdata numbers)
        bool      airNext;         // airborne after this tick
        bool      window;          // airborne after this tick with no air term (the apex window)
    };
    inline Acc           g_acc{};
    inline volatile LONG g_tickHeld  = 0;   // shots held because this tick presses jump or lands
    inline volatile LONG g_airHeld   = 0;   // air shots held (hit chance off, outside the window)
    inline volatile LONG g_fallbacks = 0;   // shots on another hitbox after the first point failed the hit chance
    inline volatile LONG g_airStopTicks = 0, g_slowTicks = 0;

    // ---- autowall / minimum damage ----
    constexpr int kAwCost    = 2;     // an autowall call counts as this many traces against kTraceBudget
    constexpr int kAwPerTick = 2;     // autowall calls per tick in the pass (the sticky point may add one)
    inline bool  g_awTick  = false;   // this tick: autowall on and working, weapon read (min damage applies)
    inline int   g_awCalls = 0;       // autowall calls on the last scan
    inline float g_dmg     = -1.f;    // predicted damage of the last chosen point (-1 = autowall off)
    inline bool  g_wall    = false;   // the last chosen point was behind a wall

    // ---- weapons ----
    inline bool IsGunDef(int d) {
        switch (d) {
            case 1: case 2: case 3: case 4: case 7: case 8: case 9: case 10: case 11: case 13:
            case 14: case 16: case 17: case 19: case 23: case 24: case 25: case 26: case 27:
            case 28: case 29: case 30: case 32: case 33: case 34: case 35: case 36: case 38:
            case 39: case 40: case 60: case 61: case 63: case 64:
                return true;
            default:
                return false;   // knives, grenades, C4, zeus, healthshot, nothing
        }
    }
    // The guns the ragebot uses: every gun but the R8 revolver (def 64), which only fires
    // after attack was held through its hammer pull (m_nPostponeFireReadyTicks); a one-tick
    // press of it never fires (every press was a "nofire"). IsGunDef stays "is a gun" for the
    // other features (penetration crosshair, the tests' weapon swap).
    constexpr int kRevolverDef = 64;
    inline bool RageGunDef(int d) { return d != kRevolverDef && IsGunDef(d); }
    inline bool IsSniperDef(int d) { return d == 9 || d == 40 || d == 11 || d == 38; }  // AWP SSG G3SG1 SCAR-20

    // Ticks until the weapon is ready (next primary attack tick - tick base; <= 0 ready),
    // -1000 when unreadable.
    inline int ReadyIn(uintptr_t ctrl, uintptr_t weapon) {
        if (!weapon || !ctrl || !m_nNextPrimaryAttackTick || !m_nTickBase) return -1000;
        return Read<int32_t>(weapon + m_nNextPrimaryAttackTick) - (int)Read<uint32_t>(ctrl + m_nTickBase);
    }
    // When inside this tick to press: on the weapon's ready tick, its ready ratio (a press
    // earlier in that tick is before the weapon is ready), else 0. Field missing / odd: 0.
    inline float PressWhen(uintptr_t ctrl, uintptr_t weapon, float* ratioOut = nullptr) {
        if (ratioOut) *ratioOut = -1.f;
        if (!m_flNextPrimaryAttackTickRatio || !weapon) return 0.f;
        float r = Read<float>(weapon + m_flNextPrimaryAttackTickRatio);
        if (!std::isfinite(r) || r < 0.f || r >= 1.f) return 0.f;
        if (ratioOut) *ratioOut = r;
        if (ReadyIn(ctrl, weapon) != 0 || !(r > 0.f)) return 0.f;
        float w = r + 0.005f;   // just after the ready time, not on it
        return w < 0.995f ? w : 0.995f;
    }

    // Can the weapon fire on this tick? Unknown fields count as "yes".
    // ctrl: the local player controller (its tick base).
    inline bool CanFire(uintptr_t ctrl, uintptr_t weapon) {
        if (!weapon) return false;
        if (m_iClip1 && Read<int32_t>(weapon + m_iClip1) <= 0) return false;
        if (m_bInReload && Read<bool>(weapon + m_bInReload)) return false;
        if (m_nNextPrimaryAttackTick && m_nTickBase) {
            if (ctrl) {
                int next = Read<int32_t>(weapon + m_nNextPrimaryAttackTick);
                int base = (int)Read<uint32_t>(ctrl + m_nTickBase);
                if (next > base) return false;
            }
        }
        return true;
    }

    // ---- points ----
    inline int HitboxOf(const Skeleton::Capsule& c) {
        if (!_strnicmp(c.name, "pelvis", 6)) return HbPelvis;
        switch (c.group) {
            case 1: return HbHead;  case 8: return HbNeck;
            case 2: return HbChest; case 3: return HbStomach;
            case 4: case 5: return HbArms;
            case 6: case 7: return HbLegs;
            default: return -1;
        }
    }

    inline Vector3 Cross(const Vector3& a, const Vector3& b) {
        return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
    }

    // visPart: the Visibility::Part whose traced point this is (-1 for any other point).
    // group: the capsule's hitgroup (1 head, 2 chest, 3 stomach, 4-5 arms, 6-7 legs, 8 neck).
    struct Point { Vector3 pos; int8_t hitbox; int8_t index; int8_t visPart; int8_t group; };

    inline bool CentreOk(const Vector3& c) { return !c.IsZero() && std::isfinite(c.x) && std::isfinite(c.z); }

    inline int     g_tick       = -1;      // the tick being decided (also keys the capsule cache)
    // This tick's spread cone (spread + inaccuracy, tangent) for spread-aware multipoint,
    // read once before the scan; 0 = unknown (the plain scale).
    inline float   g_scanCone   = 0.f;
    constexpr float kReachK     = 0.5f;    // multipoint: the cone's width at the target x this comes off the reach
    constexpr float kReachMin   = 0.3f;    // ... but at least this x the radius stays (a partly covered capsule's edge)

    // Points of the selected hitboxes in priority order (hitbox order, then capsule order).
    // surface = false: the capsule centres (index 0..9 per hitbox); true: the surface
    // points (index kSurface..). Limbs only get centres.
    // Surface reach: r x scale, but no farther out than r - dist x cone x kReachK, so a
    // point keeps part of the spread cone on the capsule (a wide cone pulls the points in,
    // down to kReachMin x r: the edge of a capsule that is partly behind cover is the only
    // part that can be shot at all). Under 0.5 units: centre only for that capsule.
    // tick: the capsule cache key (Skeleton::HitboxPointsAt; -1 = read now).
    inline int BuildPoints(uintptr_t pawn, const Vector3& eye, bool surface, Point* out, int cap, int tick = -1) {
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPointsAt(pawn, tick, caps, Skeleton::kMaxBoxes);
        // the capsule Visibility::PartPoints traces per part (same rule: thickest, first on ties)
        int visCap[Visibility::PartCount];
        float best[Visibility::PartCount] = {};
        for (int p = 0; p < Visibility::PartCount; ++p) visCap[p] = -1;
        for (int i = 0; i < n; ++i) {
            int part = Visibility::PartOfGroup(caps[i].group);
            if (part < 0 || (visCap[part] >= 0 && caps[i].radius <= best[part])) continue;
            if (!CentreOk((caps[i].a + caps[i].b) * 0.5f)) continue;
            visCap[part] = i; best[part] = caps[i].radius;
        }
        int np = 0;
        int mask = g_cfg.rage_hitboxes;
        for (int hb = 0; hb < HbCount && np < cap; ++hb) {
            if (!(mask & (1 << hb))) continue;
            if (surface && (hb == HbArms || hb == HbLegs)) continue;
            int ci = 0, si = kSurface;
            for (int i = 0; i < n && np < cap; ++i) {
                const Skeleton::Capsule& c = caps[i];
                if (HitboxOf(c) != hb) continue;
                Vector3 centre = (c.a + c.b) * 0.5f;
                if (!CentreOk(centre)) continue;
                if (!surface) {
                    int part = Visibility::PartOfGroup(c.group);
                    int8_t vp = (part >= 0 && visCap[part] == i) ? (int8_t)part : (int8_t)-1;
                    out[np++] = { centre, (int8_t)hb, (int8_t)ci++, vp, (int8_t)c.group };
                    continue;
                }
                float scale = (hb == HbHead ? g_cfg.rage_head_scale : g_cfg.rage_body_scale) / 100.f;
                float r = c.radius * scale;
                if (g_scanCone > 0.f) {
                    float keep = c.radius - (centre - eye).Length() * g_scanCone * kReachK;
                    if (keep < c.radius * kReachMin) keep = c.radius * kReachMin;
                    if (keep < r) r = keep;
                }
                if (!(r > 0.5f) || !std::isfinite(r)) continue;
                // sideways as seen from the eye: across the line of sight and the capsule axis
                Vector3 view = (centre - eye).Normalized();
                Vector3 axis = (c.b - c.a).Normalized();
                Vector3 side = Cross(view, axis.IsZero() ? Vector3(0.f, 0.f, 1.f) : axis).Normalized();
                if (side.IsZero()) side = Cross(view, Vector3(0.f, 0.f, 1.f)).Normalized();
                if (hb == HbHead && np < cap) {
                    // top of the head: the capsule end that is higher, pushed up by r
                    Vector3 top = c.a.z > c.b.z ? c.a : c.b;
                    out[np++] = { top + Vector3(0.f, 0.f, r), (int8_t)hb, (int8_t)si++, -1, (int8_t)c.group };
                }
                if (!side.IsZero()) {
                    if (np < cap) out[np++] = { centre + side * r, (int8_t)hb, (int8_t)si++, -1, (int8_t)c.group };
                    if (np < cap) out[np++] = { centre - side * r, (int8_t)hb, (int8_t)si++, -1, (int8_t)c.group };
                }
            }
        }
        return np;
    }

    // ---- hit chance ----
    // CS2's spread (client+0xD216F0, called by FX_FireBullets; same shape as CS:GO's
    // GetSpreadOffset), per bullet, with inaccuracy = min(GetInaccuracy(), 1) and
    // spread = GetSpread():
    //   r1 = rand(0,1), a1 = rand(0,2pi), r2 = rand(0,1), a2 = rand(0,2pi)
    //   revolver secondary fire: r = 1 - r^2;  Negev with recoil index < 3: r squared
    //   (3 - recoil index) times, then r = 1 - r  (both for r1 and r2)
    //   x = cos(a1) * r1 * inaccuracy + cos(a2) * r2 * spread,  y = the same with sin
    // and the bullet (client+0x888000) goes along forward + x * axis1 + y * axis2 (two
    // unit vectors across the aim; which one is right or up doesn't matter here since the
    // angles are uniform). The random numbers come from a per-shot seed; instead of
    // predicting it, HitChanceOk takes kHcSamples fixed, evenly spread (Halton) values of
    // (r1, a1, r2, a2) and counts the directions that hit one of the target's hitbox
    // capsules (analytic ray-capsule test, no engine traces; walls and other players in
    // the way are not considered: the scan point was visible). Hit chance = hits / samples.
    // `angles` must be the direction the bullet really leaves along: the sent angles plus
    // the aim punch (the caller adds it). Not modelled: shotgun pellet patterns, the
    // weapon_accuracy_* debug cvars.
    // Checked in game (tests/run.py rage, 2026-12-04): the percentage of a shot's real
    // direction is within ~10 points of what lands for the AK, Deagle and snipers
    // standing; other states (moving / crouched) not yet.
    constexpr int kHcSamples = 128;
    struct HcSample { float r1, c1, s1, r2, c2, s2; };
    inline HcSample g_hcTable[kHcSamples];
    inline bool     g_hcTableReady = false;

    inline float Halton(int i, int base) {
        float f = 1.f, r = 0.f;
        for (; i > 0; i /= base) { f /= (float)base; r += f * (float)(i % base); }
        return r;
    }
    inline void BuildHcTable() {
        const float kTwoPi = 6.2831853f;
        for (int i = 0; i < kHcSamples; ++i) {
            HcSample& s = g_hcTable[i];
            float a1 = Halton(i + 1, 3) * kTwoPi, a2 = Halton(i + 1, 7) * kTwoPi;
            s.r1 = Halton(i + 1, 2); s.c1 = cosf(a1); s.s1 = sinf(a1);
            s.r2 = Halton(i + 1, 5); s.c2 = cosf(a2); s.s2 = sinf(a2);
        }
        g_hcTableReady = true;
    }

    using tGetSpread     = float(__fastcall*)(void* weapon);
    using tGetInaccuracy = float(__fastcall*)(void* weapon, void* out1, void* out2);

    // The two getters of this weapon, after checking its vtable (once per vtable).
    inline uintptr_t g_hcVtable = 0;       // last vtable that passed the check
    inline uintptr_t g_hcBadVtable = 0;    // last one that failed (logged once)
    inline bool HcGetters(uintptr_t weapon, uintptr_t& fSpread, uintptr_t& fInacc) {
        if (!o_getSpread || !o_getInaccuracy) return false;
        uintptr_t vt = Read<uintptr_t>(weapon);
        if (!vt) return false;
        fSpread = Read<uintptr_t>(vt + o_getSpread);
        fInacc  = Read<uintptr_t>(vt + o_getInaccuracy);
        if (vt == g_hcVtable) return true;
        if (vt == g_hcBadVtable) return false;
        // GetSpread starts with movsxd rdx,[rcx+m_weaponMode] (48 63 91 disp32)
        bool ok = Pattern::InCode("client.dll", fSpread) && Pattern::InCode("client.dll", fInacc) &&
                  fSpread != fInacc &&
                  Read<uint8_t>(fSpread) == 0x48 && Read<uint8_t>(fSpread + 1) == 0x63 &&
                  Read<uint8_t>(fSpread + 2) == 0x91 && Read<uint32_t>(fSpread + 3) == (uint32_t)m_weaponMode;
        if (!ok) {
            g_hcBadVtable = vt;
            Log::Warn("[ragebot] weapon vtable client+0x%llX: GetSpread check failed, hit chance off for it",
                      (unsigned long long)(vt - Offsets::ClientBase()));
            return false;
        }
        g_hcVtable = vt;
        return true;
    }

    // GetInaccuracy(this, float* outMove, float* outAir): when given, the movement and air
    // terms of the sum are written there (client+0x80C025: movss [rdx], move term).
    inline bool CallGettersSeh(uintptr_t fSpread, uintptr_t fInacc, uintptr_t weapon, float& spread, float& inacc,
                               float* move = nullptr, float* air = nullptr) {
        __try {
            spread = reinterpret_cast<tGetSpread>(fSpread)(reinterpret_cast<void*>(weapon));
            inacc  = reinterpret_cast<tGetInaccuracy>(fInacc)(reinterpret_cast<void*>(weapon), move, air);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    // One read of the weapon's spread getters per decision: every user of them in a tick's
    // decision (FloorBegin, PredictAcc, HitChanceOk, SeedHitChance, StopWanted, AirStopWanted,
    // BetterPoint) gets the same values from one call pair. The snapshot only lives while the
    // decision runs (SnapBegin / SnapEnd); callers outside it (ShotLog) read the game directly.
    // ok: spread in 0..1 and inacc >= 0, finite; parts: also the move / air terms finite, >= 0.
    struct Getters { bool ok, parts; uintptr_t weapon; float spread, inacc, move, air; };
    inline Getters g_get{};
    inline bool    g_getLive = false, g_getHave = false;
    inline void SnapBegin() { g_getLive = true; g_getHave = false; }
    inline void SnapEnd()   { g_getLive = false; g_getHave = false; }
    inline bool ReadGetters(uintptr_t weapon, Getters& g) {
        if (g_getLive && g_getHave && g_get.weapon == weapon) { g = g_get; return g.ok; }
        g = {};
        g.weapon = weapon;
        uintptr_t fS = 0, fI = 0;
        if (weapon && HcGetters(weapon, fS, fI) && CallGettersSeh(fS, fI, weapon, g.spread, g.inacc, &g.move, &g.air)) {
            g.ok = std::isfinite(g.spread) && std::isfinite(g.inacc) && g.spread >= 0.f && g.spread <= 1.f && g.inacc >= 0.f;
            g.parts = g.ok && std::isfinite(g.move) && std::isfinite(g.air) && g.move >= 0.f && g.air >= 0.f;
        }
        if (g_getLive) { g_get = g; g_getHave = true; }
        return g.ok;
    }

    // Shortest distance^2 between the segment p0..p1 and the segment q0..q1 (Ericson,
    // Real-Time Collision Detection 5.1.9).
    inline float SegSegDist2(const Vector3& p0, const Vector3& p1, const Vector3& q0, const Vector3& q1) {
        Vector3 d1 = p1 - p0, d2 = q1 - q0, r = p0 - q0;
        float a = d1.Dot(d1), e = d2.Dot(d2), f = d2.Dot(r);
        float s = 0.f, t = 0.f;
        auto clamp01 = [](float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); };
        if (a <= 1e-6f && e <= 1e-6f) return r.Dot(r);
        if (a <= 1e-6f) { t = clamp01(f / e); }
        else {
            float c = d1.Dot(r);
            if (e <= 1e-6f) { s = clamp01(-c / a); }
            else {
                float b = d1.Dot(d2), den = a * e - b * b;
                s = den > 1e-6f ? clamp01((b * f - c * e) / den) : 0.f;
                t = (b * s + f) / e;
                if (t < 0.f)      { t = 0.f; s = clamp01(-c / a); }
                else if (t > 1.f) { t = 1.f; s = clamp01((b - c) / a); }
            }
        }
        Vector3 d = (p0 + d1 * s) - (q0 + d2 * t);
        return d.Dot(d);
    }

    // Where the ray o + d * t (d unit length) enters the capsule a..b of radius r: t >= 0, or
    // -1 when it misses (or starts inside). Cylinder part, then the end sphere on that side
    // (Quilez's capsule intersection); a ray along the axis tests both spheres.
    inline float CapsuleEnter(const Vector3& o, const Vector3& d, const Vector3& a, const Vector3& b, float r) {
        Vector3 ba = b - a, oa = o - a;
        float baba = ba.Dot(ba), bard = ba.Dot(d), baoa = ba.Dot(oa), rdoa = d.Dot(oa), oaoa = oa.Dot(oa);
        auto sphere = [&](const Vector3& c) {
            Vector3 oc = o - c;
            float bb = oc.Dot(d), cc = oc.Dot(oc) - r * r, h = bb * bb - cc;
            if (h < 0.f || cc < 0.f) return -1.f;   // misses, or the origin is inside
            float t = -bb - sqrtf(h);
            return t >= 0.f ? t : -1.f;
        };
        float k2 = baba - bard * bard;
        if (baba < 1e-6f || fabsf(k2) < 1e-6f) {
            float ta = sphere(a), tb = sphere(b);
            if (ta < 0.f) return tb;
            if (tb < 0.f) return ta;
            return ta < tb ? ta : tb;
        }
        float k1 = baba * rdoa - baoa * bard;
        float k0 = baba * oaoa - baoa * baoa - r * r * baba;
        float h = k1 * k1 - k2 * k0;
        if (h < 0.f) return -1.f;
        float t = (-k1 - sqrtf(h)) / k2;
        float y = baoa + t * bard;
        if (y > 0.f && y < baba) return t >= 0.f ? t : -1.f;
        return sphere(y <= 0.f ? a : b);
    }

    // The capsule (index into caps) the ray o + d * t (d unit) enters first within maxT, -1
    // none. tOut: its entry distance. Bullets stop on the first hitbox they meet, so this is
    // the hit group a shot along the ray registers (with the client's capsules).
    inline int FirstCapsule(const Vector3& o, const Vector3& d, float maxT, const Skeleton::Capsule* caps, int n,
                            float* tOut = nullptr) {
        int best = -1; float bt = maxT;
        for (int i = 0; i < n; ++i) {
            if (!(caps[i].radius > 0.f)) continue;
            float t = CapsuleEnter(o, d, caps[i].a, caps[i].b, caps[i].radius);
            if (t >= 0.f && t <= bt) { bt = t; best = i; }
        }
        if (tOut) *tOut = bt;
        return best;
    }

    // ---- the aimed hit group (T53) ----
    // A bullet stops on the first hitbox it meets. A target looking backward and down tucks
    // its head behind its back / neck: the line to the head centre (or a spread ray around it)
    // meets the back first, and a "head" shot hits the body. So a head point counts only when
    // the line to it meets the head first (GroupOk), and its hit chance / exact seed count only
    // the rays that do (HitChanceWith / SeedHits, aimGroup). Body points: any group is a hit;
    // their damage is the group the line meets first.
    // The neck (group 8, T64) is aimed the same way: its capsule is small and sits between the
    // head and the chest, so on a backward / pitch-down target the line to a neck point enters
    // the back first (the user's HvH log: 26/26 neck shots "first chest MISMATCH", 0 head
    // shots). Such a point is no neck shot and is dropped (LineGroupOk): the chest's own points
    // (when that hitbox is on) come next in the scan and are better centred chest shots. The
    // neck capsule is nearly enclosed: from the front at pitch 0 the line to its centre meets
    // the head first (rage_aa_neck.txt ctl: 10/10), so a neck point whose line meets the head
    // first is kept, as a head shot (head damage, more than the neck's). For the hit chance /
    // seed of a kept neck point a ray counts when the first capsule it meets is the neck, the
    // head, or of a hitbox that is on (rage_hitboxes): neck damage is body damage, exactly the
    // chest's (measured, rage_neck_dmg.txt: SSG 85 / 85, armored 72-73 / 72-73, AK 34-35 / 34-35,
    // armored 27 / 27; Autowall::Scale group 8), so a spread ray into an enabled chest is worth
    // what the neck is (FirstOk). The server's trace even registers a neck hit as hit group 2
    // (chest); the gain of a clean neck line is the aim point, a centred one, not the damage.
    // Chest / stomach / pelvis / arms / legs stay "any group": a neighbouring body part does
    // the same or more damage (legs x0.75 behind a chest x1 only gains), and their damage is
    // already the group met first (VisibleDamageOk).
    inline bool g_dbgAnyGroup = false;          // tests (dbg.rage_anygroup 1): the old rule, any capsule counts
    inline int  g_hcGroup     = 0;              // the decided point's group to meet first (1 head, 8 neck, 0 any)
    inline volatile LONG g_groupRejects = 0;    // head / neck points dropped: their line meets another group first
    inline int AimGroup(int hitbox) { return hitbox == HbHead ? 1 : (hitbox == HbNeck ? 8 : 0); }
    // Does the centre line of a point aimed with aimGroup (GroupOk / WallDamageOk) meeting
    // `first` first keep the point? Head: the head only. Neck: the neck or the head.
    inline bool LineGroupOk(int aimGroup, int first) {
        return aimGroup <= 0 || first == aimGroup || (aimGroup == 8 && first == 1);
    }
    // Is a spread ray whose first capsule has group `first` a hit for a point aimed with
    // aimGroup (HitChanceWith / SeedHits)? Head: the head only. Neck: the neck, the head, or a
    // group whose hitbox is on in rage_hitboxes.
    inline bool FirstOk(int aimGroup, int first) {
        if (LineGroupOk(aimGroup, first)) return true;
        if (aimGroup != 8 || first <= 0) return false;
        int m = g_cfg.rage_hitboxes, hb;
        switch (first) {
            case 1: hb = 1 << HbHead; break;
            case 2: hb = 1 << HbChest; break;
            case 3: hb = (1 << HbStomach) | (1 << HbPelvis); break;
            case 4: case 5: hb = 1 << HbArms; break;
            case 6: case 7: hb = 1 << HbLegs; break;
            default: hb = 0; break;
        }
        return (m & hb) != 0;
    }

    // Spread shaping of one random radius (revolver / Negev, see above).
    inline float ShapeR(float r, int def, int mode, float recoil) {
        if (def == 64 && mode == 1) return 1.f - r * r;
        if (def == 28 && recoil < 3.f) {
            int j = 3;
            do { --j; r *= r; } while ((float)j > recoil);
            return 1.f - r;
        }
        return r;
    }

    inline bool g_hcFailLogged = false;

    // 2D hit test (far targets): every capsule is projected once onto the aim plane, in the
    // sample's own coordinates (the bullet goes along fwd + x right + y up, so a world point
    // P is hit by the sample (x, y) = (P.right, P.up) / P.fwd). A capsule becomes a 2D segment
    // with a radius of r / depth at each end; a sample hits when its (x, y) is within the
    // radius (interpolated along the segment) of it. Exact enough beyond kHc2dMin units
    // (the capsule's depth range is small against its distance); the 3D ray-capsule test is
    // kept for anything closer. Equivalence: g_hcVerify (tests) runs both on every call
    // and keeps the largest difference in g_hcEqMax (points of hit chance).
    constexpr float kHc2dMin = 200.f;
    struct Cap2 { float ax, ay, bx, by, ra, rb; };
    inline bool          g_hcVerify = false;      // tests: compare the 2D test with the 3D one on every call
    inline float         g_hcEqMax  = 0.f;        // largest |2D - 3D| hit chance seen (points), since reset
    inline volatile LONG g_hcEqN    = 0;          // comparisons made
    inline volatile LONG g_hc2d = 0, g_hc3d = 0;  // calls that used the 2D / the 3D test

    inline bool Hit2D(const Cap2& c, float x, float y) {
        float dx = c.bx - c.ax, dy = c.by - c.ay;
        float l2 = dx * dx + dy * dy;
        float t = l2 > 1e-12f ? ((x - c.ax) * dx + (y - c.ay) * dy) / l2 : 0.f;
        t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
        float px = c.ax + dx * t - x, py = c.ay + dy * t - y;
        float r = c.ra + (c.rb - c.ra) * t;
        return px * px + py * py <= r * r;
    }

    // The simulation of HitChanceOk for a given spread and inaccuracy (0..1): true when at
    // least `want` % of the samples hit the target's capsules; sets g_hc.
    // aimGroup > 0 (the head 1, the neck 8): a sample counts only when the first capsule it meets
    // is of that group (FirstOk: for the neck also an enabled hitbox's): a bullet stops on the first hitbox, so one that meets the back before the
    // head is not a head hit (T53: backward / pitch-down targets hide the head behind the
    // back). 0: any capsule (a body point: any hit is one). g_dbgAnyGroup: always any.
    inline bool HitChanceWith(uintptr_t weapon, uintptr_t target, const Vector3& eye, const Vector3& angles,
                              float spread, float inacc, float want, bool full, int aimGroup) {
        PROFILE_ZONE_PER("rage hc", "game", DecideZone());
        if (!g_hcTableReady) BuildHcTable();
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPointsAt(target, g_tick, caps, Skeleton::kMaxBoxes);
        if (n <= 0) { g_hc = -1; return true; }   // nothing to test against: the scan point was enough

        // aim basis
        const float kDeg = 0.017453292f;
        float sp = sinf(angles.x * kDeg), cp = cosf(angles.x * kDeg);
        float sy = sinf(angles.y * kDeg), cy = cosf(angles.y * kDeg);
        Vector3 fwd(cp * cy, cp * sy, -sp);
        Vector3 right(-sy, cy, 0.f);
        Vector3 up = Cross(right, fwd);

        // capsules the cone can reach at all: angle to the centre <= cone + angular size
        float cone = inacc + spread;   // tangent of the widest deviation
        int keep[Skeleton::kMaxBoxes]; int nk = 0;
        float range = 0.f;
        for (int i = 0; i < n; ++i) {
            Vector3 mid = (caps[i].a + caps[i].b) * 0.5f;
            if (!CentreOk(mid) || !(caps[i].radius > 0.f)) continue;
            Vector3 to = mid - eye;
            float dist = to.Length();
            if (dist < 1.f) { keep[nk++] = i; continue; }
            float along = to.Dot(fwd);
            if (along <= 0.f) continue;
            float half = (caps[i].b - caps[i].a).Length() * 0.5f + caps[i].radius;
            float o2 = dist * dist - along * along;
            float off = o2 > 0.f ? sqrtf(o2) : 0.f;   // distance from the aim line
            if (off <= (cone * along + half) * 1.05f + 1.f) keep[nk++] = i;
            if (dist + half > range) range = dist + half;
        }
        range += 64.f;

        int mode = m_weaponMode ? Read<int32_t>(weapon + m_weaponMode) : 0;
        float recoil = m_flRecoilIndex ? Read<float>(weapon + m_flRecoilIndex) : 99.f;
        int def = GetWeaponDefIndex(weapon);
        int need = (int)ceilf(want * kHcSamples / 100.f);

        // 2D when every kept capsule end is at least kHc2dMin in front
        Cap2 c2[Skeleton::kMaxBoxes];
        bool flat = nk > 0;
        for (int j = 0; j < nk && flat; ++j) {
            const Skeleton::Capsule& c = caps[keep[j]];
            Vector3 pa = c.a - eye, pb = c.b - eye;
            float za = pa.Dot(fwd), zb = pb.Dot(fwd);
            if (!(za >= kHc2dMin) || !(zb >= kHc2dMin)) { flat = false; break; }
            c2[j] = { pa.Dot(right) / za, pa.Dot(up) / za, pb.Dot(right) / zb, pb.Dot(up) / zb, c.radius / za, c.radius / zb };
        }
        auto hit3d = [&](float x, float y) {
            Vector3 dir = (fwd + right * x + up * y).Normalized();
            Vector3 end = eye + dir * range;
            for (int j = 0; j < nk; ++j) {
                const Skeleton::Capsule& c = caps[keep[j]];
                if (SegSegDist2(eye, end, c.a, c.b) <= c.radius * c.radius) return true;
            }
            return false;
        };
        auto hit2d = [&](float x, float y) {
            for (int j = 0; j < nk; ++j) if (Hit2D(c2[j], x, y)) return true;
            return false;
        };
        // the kept capsules in their own array, for the first-capsule test (3D, exact)
        Skeleton::Capsule kc[Skeleton::kMaxBoxes];
        bool group = aimGroup > 0 && !g_dbgAnyGroup;
        if (group) for (int j = 0; j < nk; ++j) kc[j] = caps[keep[j]];
        auto firstIs = [&](float x, float y) {
            Vector3 dir = (fwd + right * x + up * y).Normalized();
            int f = FirstCapsule(eye, dir, range, kc, nk);
            return f >= 0 && FirstOk(aimGroup, kc[f].group);
        };
        InterlockedIncrement(flat ? &g_hc2d : &g_hc3d);
        bool verify = g_hcVerify && flat;
        int hits = 0, tested = 0, hits3 = 0, hits2 = 0;   // hits2: any capsule, the 2D / 3D check's count
        for (int k = 0; k < kHcSamples; ++k) {
            ++tested;
            const HcSample& s = g_hcTable[k];
            float r1 = ShapeR(s.r1, def, mode, recoil) * inacc;
            float r2 = ShapeR(s.r2, def, mode, recoil) * spread;
            float x = s.c1 * r1 + s.c2 * r2, y = s.s1 * r1 + s.s2 * r2;
            bool any = flat ? hit2d(x, y) : hit3d(x, y);
            if (any) ++hits2;
            if (any && (!group || firstIs(x, y))) ++hits;
            if (verify) { if (hit3d(x, y)) ++hits3; continue; }   // every sample, both ways (any capsule)
            if (full) continue;
            if (hits >= need) break;                          // enough already
            if (hits + (kHcSamples - 1 - k) < need) break;    // can't get there any more
        }
        if (verify) {
            float d = fabsf((float)(hits2 - hits3)) * 100.f / (float)kHcSamples;
            if (d > g_hcEqMax) g_hcEqMax = d;
            InterlockedIncrement(&g_hcEqN);
        }
        // debug: hits among the samples tested (the loop stops once the answer is known)
        g_hc = hits * 100 / tested;
        return hits >= need;
    }

    // True when at least rage_hitchance % of the simulated bullets fired at `angles` from
    // `eye` hit the target's hitbox capsules. True (fail open, logged once) when the
    // getters are unavailable; 0 % in the config = off. full = test every sample (no early
    // out) so g_hc is the exact percentage: the shot log uses that.
    // aimGroup: as HitChanceWith (0 = any capsule: the shot log's "does it hit" number).
    inline bool HitChanceOk(uintptr_t weapon, uintptr_t target, const Vector3& eye, const Vector3& angles, bool full = false,
                            int aimGroup = 0) {
        float want = full ? 100.f : g_cfg.rage_hitchance;
        if (!(want > 0.f)) { g_hc = -1; return true; }
        Getters gs{};
        if (!ReadGetters(weapon, gs)) {
            if (!g_hcFailLogged) {
                g_hcFailLogged = true;
                Log::Warn("[ragebot] hit chance: weapon spread unavailable, shots are not held back");
            }
            g_hc = -1;
            return true;
        }
        float spread = gs.spread, inacc = gs.inacc;
        if (inacc > 1.f) inacc = 1.f;   // FX_FireBullets: min(inaccuracy, 1)
        if (g_acc.ok && g_acc.weapon == weapon) inacc = g_acc.pred;   // the shot tick's, not the last tick's
        g_hcSpread = spread; g_hcInacc = inacc;
        return HitChanceWith(weapon, target, eye, angles, spread, inacc, want, full, aimGroup);
    }

    // ---- exact seed (engine/Seed.hpp) ----
    // Does the bullet of a press on `tick` with sent angles `sent` (the seed's input), which
    // leaves along sent + punch, hit one of the target's hitbox capsules? Spread and
    // inaccuracy as the shot will have them (0 / 0 = no spread). seedOut: the seed.
    // aimGroup > 0: only when the first capsule it meets is of that group (FirstOk, HitChanceWith).
    inline bool SeedHits(uintptr_t weapon, uintptr_t target, const Vector3& eye, const Vector3& sent, const Vector3& punch,
                         int tick, float spread, float inacc, int32_t* seedOut = nullptr, int aimGroup = 0) {
        int32_t seed = Seed::Compute(sent.x, sent.y, tick);
        if (seedOut) *seedOut = seed;
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = target ? Skeleton::HitboxPointsAt(target, g_tick, caps, Skeleton::kMaxBoxes) : 0;
        if (n <= 0) return false;
        int mode = weapon && m_weaponMode ? Read<int32_t>(weapon + m_weaponMode) : 0;
        float recoil = weapon && m_flRecoilIndex ? Read<float>(weapon + m_flRecoilIndex) : 99.f;
        int def = weapon ? GetWeaponDefIndex(weapon) : -1;
        Vector3 dir = Seed::Direction(sent + punch, Seed::Draw(seed), inacc, spread, def, mode, recoil);
        if (aimGroup > 0 && !g_dbgAnyGroup) {
            int f = FirstCapsule(eye, dir.Normalized(), 8192.f, caps, n);
            return f >= 0 && FirstOk(aimGroup, caps[f].group);
        }
        Vector3 end = eye + dir * 8192.f;
        for (int i = 0; i < n; ++i)
            if (caps[i].radius > 0.f && SegSegDist2(eye, end, caps[i].a, caps[i].b) <= caps[i].radius * caps[i].radius)
                return true;
        return false;
    }

    inline volatile LONG g_seedHits = 0, g_seedHeld = 0, g_seedFallback = 0;   // rage_seedhc decisions
    inline int32_t       g_seedLast = 0;

    // rage_seedhc: 1 = this tick's bullet hits (press), 0 = it misses (hold), -1 = no seed
    // decision (getters unavailable, or rage_seedwait found no hitting tick ahead): the
    // caller uses the 128-sample hit chance. Sets g_hc to 100 / 0 and g_hcSpread / g_hcInacc.
    inline int SeedHitChance(uintptr_t weapon, uintptr_t target, const Vector3& eye, const Vector3& sent,
                             const Vector3& punch, int tick) {
        if (tick < 0) return -1;
        Getters gs{};
        if (!ReadGetters(weapon, gs)) return -1;
        float spread = gs.spread, inacc = gs.inacc;
        if (inacc > 1.f) inacc = 1.f;
        if (g_acc.ok && g_acc.weapon == weapon) inacc = g_acc.pred;
        g_hcSpread = spread; g_hcInacc = inacc;
        if (SeedHits(weapon, target, eye, sent, punch, tick, spread, inacc, &g_seedLast, g_hcGroup)) {
            g_hc = 100;
            InterlockedIncrement(&g_seedHits);
            return 1;
        }
        g_hc = 0;
        int wait = g_cfg.rage_seedwait;
        if (wait > 0) {
            bool ahead = false;
            for (int k = 1; k <= wait && !ahead; ++k) ahead = SeedHits(weapon, target, eye, sent, punch, tick + k, spread, inacc, nullptr, g_hcGroup);
            if (!ahead) { InterlockedIncrement(&g_seedFallback); return -1; }
        }
        InterlockedIncrement(&g_seedHeld);
        return 0;
    }

    // ---- teleport guard ----
    constexpr float kTpJump      = 64.f;   // units in one tick: a teleport, not movement
    constexpr int   kTpHoldTicks = 3;      // no press this many ticks after the jump tick
    inline int           g_tpTick[65] = {};    // tick of the last jump / (re)appearance per slot (0 = none)
    inline uintptr_t     g_tpPawn[65] = {};
    inline Vector3       g_tpPos[65]  = {};
    inline int           g_tpLast = -1;
    inline volatile LONG g_tpHeld = 0;         // presses held by the guard
    inline volatile LONG g_tpJumps = 0;        // jumps / appearances seen

    // Once per tick, before anything else (also while the ragebot is off, so turning it on
    // does not count every player as "appeared").
    inline void TpTrack(int tick) {
        if (tick < 0 || tick == g_tpLast) return;
        bool first = g_tpLast < 0;
        g_tpLast = tick;
        for (int i = 1; i <= 64; ++i) {
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn || !IsAlive(pawn) || IsDormant(pawn)) { g_tpPawn[i] = 0; continue; }   // out of dormancy = appeared
            Vector3 o = GetAbsOrigin(pawn);
            bool jump = g_tpPawn[i] != pawn ? !first : (o - g_tpPos[i]).Length() > kTpJump;
            if (jump) { g_tpTick[i] = tick; InterlockedIncrement(&g_tpJumps); }
            g_tpPawn[i] = pawn; g_tpPos[i] = o;
        }
    }
    inline bool TpHold(int slot, int tick) {
        if (slot < 1 || slot > 64 || !g_tpTick[slot]) return false;
        int d = tick - g_tpTick[slot];
        return d >= 0 && d <= kTpHoldTicks;
    }

    // ---- auto-stop ----
    // (static analysis of build 2000951, notes with the T4 brief; all ground movement)
    // Accuracy: GetInaccuracy = min(1, m_fAccuracyPenalty + move + air + turning), with
    //   move = InaccuracyMove[mode] * f, f = RemapValClamped(speed2D, 0.34 V, 0.95 V, 0, 1)
    //   (f^0.25 when not walking: steep right above the line), V = GetMaxSpeed() =
    //   vdata->m_flMaxSpeed[m_weaponMode]. The move term is instant (no smoothing): the gun
    //   is accurate as soon as speed2D <= 0.34 V, and inaccuracy - move is what it will be
    //   once stopped. So the stop only starts when that would pass the hit chance.
    // Physics (sv_accelerate 5.5, sv_friction 5.2, sv_stopspeed 80, 64 tick; the server's
    //   values when the cvars are found, MoveVars): full input
    //   against the velocity (counter-strafe) gets every weapon under 0.34 V in 5 ticks,
    //   friction alone takes 10-13; to a standstill 8-10 (counter, then no input once the
    //   next counter tick would overshoot past zero by more than friction alone leaves).
    //   sv_quantize_movement_input 1 rounds the input to -1/0/+1: 8 directions.
    // Writing it (UserCmd::Cmd::SetMoveKeys): the keys are held from when = 0, the
    //   player's own WASD is ignored while the stop lasts and comes back through SyncKeys
    //   on the next tick nobody forces. Direction relative to the command's real view yaw;
    //   the aim / anti-aim movement fix runs afterwards on top.
    // Rules: on the ground only (not in the air, on a ladder, in noclip); a jump pressed on
    //   this command wins (bhop); decided once per tick and applied on every call of it;
    //   latched kStopLatch ticks so a target flickering out of view doesn't drop it; Quick
    //   ends the latch with our shot; starts up to kStopEarly ticks before the weapon can
    //   fire again.
    constexpr int   kStopLatch   = 8;
    constexpr int   kStopEarly   = 5;
    constexpr float kQuickMargin = 1.5f;     // Quick stops this far under 0.34 V
    constexpr float kFullGoal    = 1.f;      // Full: counter-strafe down to this speed
    constexpr float kAccurate    = 0.34f;    // GetInaccuracy's RemapValClamped start
    constexpr float kPredMargin  = 1.f;      // predicted speed this close under the line counts as above
    enum StopState : int { StopIdle = 0, StopCounter, StopHold };
    inline const char* kStopStateNames[] = { "idle", "counter", "hold" };

    inline uint32_t  o_getMaxSpeed = 0;      // vtable byte offset (0xBA0 in build 2000951), from GetInaccuracy's body
    inline uintptr_t g_msVtable = 0, g_msBadVtable = 0;
    inline bool      g_msBadLogged = false;

    // ---- state + debug ----
    inline bool          g_stopCan   = false;  // this tick: on the ground, no ladder / noclip, no jump press
    inline bool          g_stopNow   = false;  // this tick's commands stop the player
    inline int           g_stopLeft  = 0;      // latch: ticks left after this one
    inline int           g_stopState = StopIdle;
    inline float         g_stopWx = 0.f, g_stopWy = 0.f;   // counter direction (world, unit)
    inline float         g_speed2D   = 0.f;    // local horizontal speed on the last decided tick
    inline float         g_stopThr   = 0.f;    // 0.34 * the weapon's max speed (accuracy line)
    inline float         g_stopVmax  = 0.f;
    inline int           g_stopRun   = 0;      // ticks of the stop going on
    inline volatile LONG g_stopTicks = 0;      // ticks the stop was applied

    // GetMaxSpeed of this weapon's vtable, checked once per vtable: GetInaccuracy starts with
    //   mov rax,[rdi] ; ... ; call [rax+X] ; movss xmm7,[rdi+m_fAccuracyPenalty]
    // (FF 90 X, F3 0F 10 BF), X = GetMaxSpeed, whose body must read
    //   movsxd rdx,[rcx+m_weaponMode] ... movss xmm0,[rax+rdx*4+m_flMaxSpeed]
    // (48 63 91 / F3 0F 10 84 90 with the schema offsets). Anything else: no auto-stop for
    // that weapon (logged once).
    inline bool MaxSpeedFn(uintptr_t weapon, uintptr_t& fn) {
        if (g_stopFail || !m_weaponMode || !m_flMaxSpeed) return false;
        uintptr_t fSpread = 0, fInacc = 0;
        if (!HcGetters(weapon, fSpread, fInacc)) return false;
        uintptr_t vt = Read<uintptr_t>(weapon);
        if (vt == g_msVtable) { fn = Read<uintptr_t>(vt + o_getMaxSpeed); return fn != 0; }
        if (vt == g_msBadVtable) return false;
        uint32_t off = 0;
        if (Pattern::InCode("client.dll", fInacc + 0x108)) {
            for (int i = 0; i < 0x100; ++i) {
                if (Read<uint8_t>(fInacc + i) == 0xFF && Read<uint8_t>(fInacc + i + 1) == 0x90 &&
                    Read<uint32_t>(fInacc + i + 6) == 0xBF100FF3u) { off = Read<uint32_t>(fInacc + i + 2); break; }
            }
        }
        bool ok = off >= 0x400 && off < 0x2000 && !(off & 7) && (!o_getMaxSpeed || off == o_getMaxSpeed);
        uintptr_t f = ok ? Read<uintptr_t>(vt + off) : 0;
        ok = ok && Pattern::InCode("client.dll", f) && Pattern::InCode("client.dll", f + 0x48);
        bool readsMode = false, readsSpeed = false;
        for (int i = 0; ok && i < 0x40; ++i) {
            if (Read<uint8_t>(f + i) == 0x48 && Read<uint8_t>(f + i + 1) == 0x63 && Read<uint8_t>(f + i + 2) == 0x91 &&
                Read<uint32_t>(f + i + 3) == (uint32_t)m_weaponMode) readsMode = true;
            if (Read<uint32_t>(f + i) == 0x84100FF3u && Read<uint8_t>(f + i + 4) == 0x90 &&
                Read<uint32_t>(f + i + 5) == (uint32_t)m_flMaxSpeed) readsSpeed = true;
        }
        if (!ok || !readsMode || !readsSpeed) {
            g_msBadVtable = vt;
            if (!g_msBadLogged) {
                g_msBadLogged = true;
                Log::Warn("[ragebot] auto-stop: weapon vtable client+0x%llX: GetMaxSpeed check failed (slot 0x%X), auto-stop off for it",
                          (unsigned long long)(vt - Offsets::ClientBase()), off);
            }
            return false;
        }
        if (!o_getMaxSpeed)
            Log::Ok("[ragebot] auto-stop: GetMaxSpeed vtable+0x%X (reads m_flMaxSpeed[m_weaponMode])", off);
        o_getMaxSpeed = off;
        g_msVtable = vt;
        fn = f;
        return true;
    }

    using tGetMaxSpeed = float(__fastcall*)(void* weapon);
    inline bool CallMaxSpeedSeh(uintptr_t fn, uintptr_t weapon, float& out) {
        __try { out = reinterpret_cast<tGetMaxSpeed>(fn)(reinterpret_cast<void*>(weapon)); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    inline bool MaxSpeed(uintptr_t weapon, float& out) {
        uintptr_t fn = 0;
        float v = 0.f;
        if (!weapon || !MaxSpeedFn(weapon, fn) || !CallMaxSpeedSeh(fn, weapon, v)) return false;
        if (!std::isfinite(v) || v < 1.f || v > 1000.f) return false;
        out = v;
        return true;
    }

    // Can the weapon fire within kStopEarly ticks (clip, not reloading, next attack tick)?
    inline bool FireSoon(uintptr_t ctrl, uintptr_t weapon) {
        if (!weapon) return false;
        if (m_iClip1 && Read<int32_t>(weapon + m_iClip1) <= 0) return false;
        if (m_bInReload && Read<bool>(weapon + m_bInReload)) return false;
        if (!m_nNextPrimaryAttackTick || !m_nTickBase || !ctrl) return true;
        int next = Read<int32_t>(weapon + m_nNextPrimaryAttackTick);
        int base = (int)Read<uint32_t>(ctrl + m_nTickBase);
        return next - base <= kStopEarly;
    }

    // Horizontal speed along the current direction after one tick (negative = turned
    // around): friction (control speed = max(speed, sv_stopspeed)), then, with counter,
    // full input against the velocity (the game's WalkMove: Friction, Accelerate, clamp).
    inline float PredictSpeed(float sp, float vmax, bool counter) {
        const float dt = 1.f / 64.f, accel = g_mv.accel, friction = g_mv.friction, stopspeed = g_mv.stopspeed;
        float wish = WishCap(vmax);
        float drop = (sp > stopspeed ? sp : stopspeed) * friction * dt;
        float ns = sp - drop, left = 0.f;
        if (ns < 0.f) { left = -ns; ns = 0.f; }
        if (counter) {
            float add  = wish + ns;   // wish speed minus the (negative) speed along the wish direction
            float rate = accel * (wish > 250.f ? wish : 250.f) * (vmax < 250.f ? vmax / 250.f : 1.f) - left / dt;
            if (rate > 0.f) ns -= (rate * dt < add ? rate * dt : add);
        }
        if (ns > wish) ns = wish; else if (ns < -wish) ns = -wish;
        return ns;
    }

    // Does this command press jump (bhop or the player)? Value + changed, or a press step.
    inline bool JumpPressed(const UserCmd::Cmd& cmd) {
        uint64_t b = cmd.Buttons();
        return ((b & UserCmd::IN_JUMP) && (cmd.ChangedMask() & UserCmd::IN_JUMP)) || cmd.HasStep(UserCmd::IN_JUMP, true);
    }

    // Start of a tick's decision (rage_autostop on): speed, and whether a stop may run.
    inline void StopPre(TickContext& ctx) {
        Vector3 v = Read<Vector3>(ctx.pawn + Movement::m_vecAbsVelocity);
        float sp = sqrtf(v.x * v.x + v.y * v.y);
        g_speed2D = std::isfinite(sp) ? sp : 0.f;
        uint8_t mt = Read<uint8_t>(ctx.pawn + AntiAim::m_MoveType);
        bool moveOk = mt != AntiAim::MOVETYPE_NOCLIP && mt != AntiAim::MOVETYPE_OBSERVER && mt != AntiAim::MOVETYPE_LADDER;
        // a jump this command presses (bhop or the player); a later call of the command that
        // adds one ends the stop there (OnCreateMove, M3)
        g_stopCan = Movement::OnGround(ctx.pawn) && moveOk && !JumpPressed(ctx.cmd);
    }

    // Is the shot held back by the hit chance only because of running? True when the
    // weapon's movement inaccuracy is > 0 and the hit chance passes without it (and fails
    // with it). hcFailed: HitChanceOk already said no on this tick. orNow: also true when it
    // passes while running (the shot is held until under the line anyway: StopAbove), and,
    // with the hit chance off (0 %), whenever the speed is at or above the line.
    inline bool StopWanted(uintptr_t weapon, uintptr_t target, const Vector3& eye, const Vector3& bullet, bool hcFailed,
                           bool orNow = false) {
        if (!g_stopCan || g_stopFail) return false;
        float want = g_cfg.rage_hitchance;
        float vmax = 0.f;
        if (!MaxSpeed(weapon, vmax)) return false;
        g_stopVmax = vmax; g_stopThr = kAccurate * vmax;
        // the speed the shot would see: predicted after this tick's move when available
        bool pred = g_acc.ok && g_acc.weapon == weapon;
        float sp = pred ? g_acc.pspeed : g_speed2D;
        // hit chance off: every shot passes, so only the early stop (orNow) above the line
        if (!(want > 0.f)) return orNow && sp >= g_stopThr;
        if (sp <= g_stopThr) return false;
        Getters gs{};
        if (!ReadGetters(weapon, gs) || !std::isfinite(gs.move)) return false;
        float spread = gs.spread, inacc = gs.inacc, move = gs.move;
        if (pred) { inacc = g_acc.pred; move = g_acc.pmove; }   // the shot tick's terms
        if (!(move > 0.f)) return false;
        float still = inacc - move;
        if (still < 0.f) still = 0.f;
        if (inacc > 1.f) inacc = 1.f;
        if (still > 1.f) still = 1.f;
        // the debug / shot-log values stay those of the real check
        int hcSave = g_hc; float spSave = g_hcSpread, inSave = g_hcInacc;
        bool nowOk = !hcFailed && HitChanceWith(weapon, target, eye, bullet, spread, inacc, want, false, g_hcGroup);
        bool stillOk = !nowOk && HitChanceWith(weapon, target, eye, bullet, spread, still, want, false, g_hcGroup);
        g_hc = hcSave; g_hcSpread = spSave; g_hcInacc = inSave;
        return stillOk || (orNow && nowOk);
    }

    // Is the player on the ground above the weapon's accuracy line (0.34 x max speed)?
    // With auto-stop on, such a shot is held even when the hit chance passes or is off
    // (0 %): stop first, press once under the line. Unknown max speed: no. With the shot-tick
    // prediction the speed is the one after this tick's move (1 u/s margin for the model).
    inline bool StopAbove(uintptr_t weapon) {
        if (!g_stopCan || g_stopFail) return false;
        float vmax = 0.f;
        if (!MaxSpeed(weapon, vmax)) return false;
        g_stopVmax = vmax; g_stopThr = kAccurate * vmax;
        if (g_acc.ok && g_acc.weapon == weapon) return g_acc.pspeed >= g_stopThr - kPredMargin;
        return g_speed2D >= g_stopThr;
    }

    inline void StopEnd() {
        if (g_stopNow || g_stopRun)
            Log::Info("[ragebot] auto-stop end after %d ticks: speed %.1f thr %.1f", g_stopRun, g_speed2D, g_stopThr);
        g_stopNow = false; g_stopLeft = 0; g_stopState = StopIdle; g_stopRun = 0;
    }

    // Once per tick, after the shot decision. eligible: rage key, gun, trace (the scan ran).
    inline void StopDecide(TickContext& ctx, bool eligible, bool wanted, bool shot) {
        int mode = g_cfg.rage_autostop;
        if (mode <= StopOff || mode >= StopCount || g_stopFail || !eligible || !g_stopCan) { StopEnd(); return; }
        if (wanted) g_stopLeft = kStopLatch;
        if (g_stopLeft <= 0) { StopEnd(); return; }
        if (shot && mode == StopQuick) g_stopLeft = 0;   // this tick still stops; the player's keys from the next
        else --g_stopLeft;

        // max speed unknown (another weapon since the latch started): don't brake with the old one's
        float vmax = 0.f;
        if (!MaxSpeed(ctx.weapon, vmax)) { StopEnd(); return; }
        g_stopVmax = vmax; g_stopThr = kAccurate * vmax;
        float goal = mode == StopQuick ? g_stopThr - kQuickMargin : kFullGoal;
        float sp = g_speed2D;
        bool counter = false;
        if (g_stopVmax > 0.f && sp > goal && sp > 0.1f) {
            // full input against the velocity, unless no input leaves less speed (overshoot)
            float pc = PredictSpeed(sp, g_stopVmax, true), pz = PredictSpeed(sp, g_stopVmax, false);
            counter = fabsf(pc) < fabsf(pz);
        }
        if (counter) {
            Vector3 v = Read<Vector3>(ctx.pawn + Movement::m_vecAbsVelocity);
            float l = sqrtf(v.x * v.x + v.y * v.y);
            if (l > 0.1f && std::isfinite(l)) { g_stopWx = -v.x / l; g_stopWy = -v.y / l; }
            else counter = false;
        }
        if (!g_stopNow)
            Log::Info("[ragebot] auto-stop (%s) start: speed %.1f thr %.1f max %.0f",
                      mode == StopQuick ? "quick" : "full", sp, g_stopThr, g_stopVmax);
        g_stopNow = true;
        g_stopState = counter ? StopCounter : StopHold;
        ++g_stopRun;
        InterlockedIncrement(&g_stopTicks);
    }

    // Every call of a stopping tick, before the aim: the keys against the velocity (or
    // none), relative to the command's view yaw (the real one: nothing has turned it yet).
    // The movement keys (one of 8 directions) closest to the world direction (wx, wy) for
    // the view yaw, and their forward / left values.
    inline uint64_t KeysToward(float wx, float wy, float yaw, float& fwd, float& left) {
        uint64_t keys = 0;
        fwd = left = 0.f;
        float r = yaw * 0.017453292f, c = cosf(r), s = sinf(r);
        float wf =  wx * c + wy * s;    // along forward (cos, sin)
        float wl = -wx * s + wy * c;    // along left (-sin, cos)
        const float k = 0.38268343f;    // sin 22.5 deg: 8 directions
        if (wf > k)       { keys |= UserCmd::IN_FORWARD;   fwd  =  1.f; }
        else if (wf < -k) { keys |= UserCmd::IN_BACK;      fwd  = -1.f; }
        if (wl > k)       { keys |= UserCmd::IN_MOVELEFT;  left =  1.f; }
        else if (wl < -k) { keys |= UserCmd::IN_MOVERIGHT; left = -1.f; }
        return keys;
    }

    inline void StopApply(TickContext& ctx) {
        uint64_t keys = 0;
        float fwd = 0.f, left = 0.f;
        if (g_stopState == StopCounter) {
            Vector3 a;
            float yaw = ctx.cmd.ViewAngles(a) ? a.y : ctx.view.y;
            keys = KeysToward(g_stopWx, g_stopWy, yaw, fwd, left);
        }
        ctx.cmd.SetMoveKeys(keys, fwd, left);
    }

    // ---- the stop's keys on a press tick: are there step objects for them? ----
    // A command changes the keys the server holds only through key steps, one step object
    // per key pressed or released at when = 0 (UserCmd::Raw::RemapKeys), and no new objects
    // can be made: the command has the ones the game gave its slot (measured in the tests,
    // no mouse input: 1 to 3). Changes beyond them are dropped, releases first, so the tick
    // can run with no keys (friction only) instead of the counter-strafe its shot's speed was
    // predicted with. Anti-aim makes this common: it sends every stopping tick's counter key
    // rotated by 180 deg, and a press tick (no anti-aim on a shot) the plain one, so the press
    // tick needs a release and a press. With one object the shot left at 80.7 u/s (87.8 less
    // friction) against a predicted 62.2: over the line (rage_move quick_aa, 0.34 x 215 = 73.1).
    // Objects for the key changes on the press tick (after the stop's SetMoveKeys, the press
    // and the aim's ViewStrip + FixMovement, all on this command): every object but the live
    // steps of other buttons, and one for the attack step when the aim frees a mouse step
    // for it (it goes onto a spare or a button-less step; with neither it goes without one,
    // the shot still fires).
    inline volatile LONG g_keysHeld = 0;   // presses held: the stop's keys don't fit the command and the speed left is over the line
    inline volatile LONG g_keysShort = 0;  // presses whose stop keys didn't fit (held or not)

    // The movement keys the command will hold on this tick when the stop's keys go out:
    // `want` (already in the sent frame) from the keys the previous command left held,
    // as far as the step objects go. False: the command can't be read.
    inline bool KeysSentSeh(UserCmd::Cmd& cmd, uint64_t want, uint64_t& sent) {
        using namespace UserCmd;
        sent = want;
        if (!cmd.cmd) return false;
        __try {
            uintptr_t c = cmd.C();
            CBaseUserCmdPB* base = Raw::Base(c);
            if (!base) return false;
            auto& f = base->subtick_moves;
            int n = f.current_size;
            if (n < 0 || n > kMaxSteps || (n > 0 && !f.rep)) return false;
            int alloc = f.rep ? f.rep->allocated_size : 0;
            if (alloc > f.total_size) alloc = f.total_size;
            if (alloc > kMaxSteps) alloc = kMaxSteps;
            if (alloc < n) alloc = n;
            int objects = 0, other = 0, mouse = 0;
            for (int i = 0; i < alloc; ++i) {
                CSubtickMoveStep* st = f.rep->elements[i];
                if (!st) continue;
                ++objects;
                if (i >= n || Raw::IsKeyStep(st)) continue;
                if (st->has_bits & CSUBTICKMOVESTEP_BITS_BUTTON) ++other;
                else if (st->has_bits & (CSUBTICKMOVESTEP_BITS_PITCH_DELTA | CSUBTICKMOVESTEP_BITS_YAW_DELTA)) ++mouse;
            }
            int room = objects - other - (mouse > 0 ? 1 : 0);
            if (!g_dbgNoAlloc) room += StepAlloc::Headroom(f);   // objects the allocator can still make
            uint64_t prev = Raw::PrevSentKeys(c);
            uint64_t k = prev;
            for (int pass = 0; pass < 2; ++pass)          // releases first, then presses
                for (uint64_t key : { IN_FORWARD, IN_BACK, IN_MOVELEFT, IN_MOVERIGHT }) {
                    bool change = pass == 0 ? ((k & key) && !(want & key)) : (!(k & key) && (want & key));
                    if (!change) continue;
                    if (room <= 0) break;
                    k ^= key; --room;
                }
            sent = k;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) { sent = want; return false; }
    }

    // A press on a tick the ground stop runs: the speed after the tick with the keys the
    // command can really send (StopDecide / PlanMove's choice, mapped to the aim yaw by the
    // aim's FixMovement). pspeed: in, the plan's prediction; out, the one for the keys sent.
    // False: the keys sent aren't the plan's and the speed left is unknown (keys that push
    // some other way): don't press on this tick.
    // sp: the speed before this tick's move.
    inline bool StopKeysFit(TickContext& ctx, float aimYaw, float sp, float vmax, float& pspeed) {
        float goal = g_cfg.rage_autostop == StopQuick ? kAccurate * vmax - kQuickMargin : kFullGoal;
        uint64_t keys = 0;
        Vector3 a;
        float yaw = ctx.cmd.ViewAngles(a) ? a.y : ctx.view.y;
        if (sp > goal && sp > 0.1f && fabsf(PredictSpeed(sp, vmax, true)) < fabsf(PredictSpeed(sp, vmax, false))) {
            Vector3 v = Read<Vector3>(ctx.pawn + Movement::m_vecAbsVelocity);
            float l = sqrtf(v.x * v.x + v.y * v.y);
            float f = 0.f, s = 0.f;
            if (l > 0.1f && std::isfinite(l)) keys = KeysToward(-v.x / l, -v.y / l, yaw, f, s);
        }
        float d = (aimYaw - yaw) * 0.017453292f;
        uint64_t want = UserCmd::Raw::MapState(UserCmd::Raw::Rot{ cosf(d), sinf(d) }, keys);
        uint64_t sent = want;
        if (!KeysSentSeh(ctx.cmd, want, sent) || sent == want) return true;
        InterlockedIncrement(&g_keysShort);
        float before = pspeed;
        if (sent == 0) pspeed = fabsf(PredictSpeed(sp, vmax, false));   // no keys: friction only
        Log::Info("[ragebot] press tick: the stop's keys 0x%llX don't fit the command's step objects (sent 0x%llX from 0x%llX): speed after %.1f, not %.1f",
                  (unsigned long long)want, (unsigned long long)sent, (unsigned long long)ctx.cmd.PrevSentKeys(), sent == 0 ? pspeed : -1.f, before);
        return sent == 0;
    }

    // ---- shot-tick accuracy, jump shots, slow walk ----
    // (static analysis of build 2000951, notes with the T11 brief)
    // GetInaccuracy = min(1, P + MOVE + AIR + turning):
    //   P    m_fAccuracyPenalty. In the air its target is Stand[mode] + Jump[mode] (x
    //        weapon_air_spread_scale 1), raised to it at once: a floor. Landing adds
    //        Land[mode] x the fall speed. Decays are ignored here (conservative).
    //   MOVE InaccuracyMove[mode] x F, F = RemapValClamped(speed2D, 0.34 V, 0.95 V, 0, 1),
    //        F^0.25 unless m_bIsWalking. Applies in the air too.
    //   AIR  without a ground entity: r = (sqrt|vz| - sJ/4) (A - B) / (0.75 sJ) + B,
    //        AIR = r < 0 ? 0 : min(2A, r); A = JumpInitial, B = JumpApex (0 but the Deagle),
    //        sJ = sqrt(sv_jump_impulse 301.993): AIR = 0 for |vz| <= 18.87 (the apex window,
    //        3 ticks a jump at sv_gravity 800).
    // The values GetInaccuracy gives at CreateMove are the previous tick's; the server fires
    // after this command's movement. So the shot is judged with
    //   base (= inacc - move - air) + the air penalty floor if airborne after this tick
    //   + MOVE at the predicted speed after this tick + AIR at vz - 12.5 (gravity, 64 tick).
    // A tick that presses jump or lands never fires (takeoff: vz ~296 -> AIR ~A; landing:
    // + Land x fall speed). sv_gravity, sv_airaccelerate and sv_air_max_wishspeed are read from
    // the game (MoveVars; 800 / 12 / 30 as fallback); fixed: sv_jump_impulse 301.993 (the
    // accuracy formula's), weapon_air_spread_scale 1.
    // Movement this tick (the speed the prediction uses), in priority order:
    //   ground auto-stop (latched, StopDecide) > air stop > slow walk > the player's own keys.
    //   Air stop (auto-stop on): counter-strafe in the air in the ticks before the apex window
    //     so speed2D <= 0.34 V - 2 there (12 x V / 64 x the surface friction per tick: ~43
    //     u/s after a plain jump, ~11 while bunny hopping, see kAirFriction), then no keys +
    //     walk (IN_SPEED, button bits only: SetWalk).
    //     Only when the shot at the window could pass: the penalty floor of the mode then
    //     (scoped for a sniper with auto-scope), the weapon ready by then. In practice only
    //     the scoped SSG 08 qualifies. It never touches jump (bhop keeps priority).
    //   Slow walk (rage_slowwalk, while a target was seen in the last kStopLatch ticks and
    //     the player holds movement keys, on the ground): the player's keys only on ticks
    //     that stay <= 0.30 V after the move (else no keys, or counter when above), walk held.
    constexpr float kDt            = 1.f / 64.f;
    inline float GravTick() { return g_mv.gravity * kDt; }   // 12.5 u/s per tick at sv_gravity 800
    constexpr float kJumpImpulse   = 301.993f;
    // m_flSurfaceFriction (it scales AirAccelerate), read from the movement services each
    // tick; this is the fallback in the air. Measured in the air: 1.0 after a plain jump
    // (counter keys took ~41 u/s a tick off at 230 max speed), 0.25 while bunny hopping
    // (~10.3 u/s), the prediction within 0.2 u/s both ways once read.
    constexpr float kAirFriction   = 0.25f;
    // After a teleport of our own (setpos, respawn: the origin moves by more than kSelfTpDist
    // sideways in one tick) the shot waits until a tick's speed comes out as the tick
    // before predicted it (within kPredTrust), at most kSelfTpHold ticks. Measured after
    // a test's setpos: the player stayed at 0 u/s with keys held for 1 to ~20 ticks
    // (predicted 19.8), then moved as predicted. Other misses (running into a wall) don't
    // hold: the model overestimates the speed there.
    constexpr float kPredTrust     = 6.f;
    constexpr float kSelfTpDist    = 32.f;
    constexpr int   kSelfTpHold    = 128;
    constexpr float kAirGoalMargin = 2.f;              // air stop goal: 0.34 V - this
    constexpr float kSlowFrac      = 0.30f;            // slow walk: speed cap, x V
    constexpr int   kAirLatch      = 4;
    constexpr int   kWalkGuard     = 25;               // walking flag: speed < 0.52 V + 25

    // ground / air / keys of this tick, read once at the decision (MotionPre)
    struct Motion {
        bool     ok, ground, jump, moveOk, ducked, walkKey;
        Vector3  vel;
        float    speed, yaw;
        float    fric;         // surface friction (scales the air acceleration)
        uint64_t keys;         // the player's movement keys in this command
        int      landing;      // -1 not tested yet, 0 no, 1 lands inside this tick
        int      landing2;     // -1 not tested yet, 0 no, 1 lands within the next kLandTicks ticks
    };
    inline Motion g_mo{};

    enum Plan : int { PlanNone = 0, PlanAirStop, PlanSlow };
    inline const char* kPlanNames[] = { "-", "air-stop", "slow" };
    inline int      g_plan     = PlanNone;   // this tick's forced movement besides the ground auto-stop
    inline bool     g_planCounter = false;   // keys against (g_planWx, g_planWy) instead of g_planKeys
    inline float    g_planWx = 0.f, g_planWy = 0.f;
    inline uint64_t g_planKeys = 0;          // relative to the view (slow walk: the player's own)
    inline int      g_airLeft  = 0;          // air stop latch
    inline int      g_slowLeft = 0;          // slow walk latch (target seen)
    inline bool     g_walkNow = false, g_walkPrev = false, g_walkRelease = false;   // IN_SPEED held by us
    inline float    g_predSpeed = 0.f;       // the speed PlanMove predicted for after g_predTick
    inline int      g_predTick  = -1;
    inline Vector3  g_lastOrigin{};          // SelfTpTrack: the origin at g_originTick
    inline int      g_originTick = -1;
    inline int      g_selfTpTick = -1;       // our last teleport seen; -1 = settled
    inline bool     g_selfDead = false;      // dead / no pawn seen since the last alive tick (a respawn follows)
    inline volatile LONG g_selfTpWaits = 0;  // presses held by it (kept apart from g_tpHeld)

    // Every tick (the ragebot on or not): a teleport of the LOCAL player starts the settle
    // wait (kSelfTpDist), and so does the first alive tick after a dead one (respawn; not
    // the first tick after inject while alive). Target teleports are the separate guard
    // TpTrack / TpHold.
    inline void SelfTpTrack(TickContext& ctx) {
        if (ctx.tick < 0 || ctx.tick == g_originTick) return;
        if (!ctx.pawn || !ctx.alive) { g_originTick = -1; g_selfDead = true; return; }
        Vector3 o = GetAbsOrigin(ctx.pawn);
        if (g_selfDead) { g_selfTpTick = ctx.tick; g_selfDead = false; }
        else if (g_originTick == ctx.tick - 1) {
            float dx = o.x - g_lastOrigin.x, dy = o.y - g_lastOrigin.y;   // horizontal: a long fall is no teleport
            if (dx * dx + dy * dy > kSelfTpDist * kSelfTpDist) g_selfTpTick = ctx.tick;
        }
        if (g_selfTpTick >= 0 && (ctx.tick - g_selfTpTick > kSelfTpHold || ctx.tick < g_selfTpTick)) g_selfTpTick = -1;
        g_lastOrigin = o; g_originTick = ctx.tick;
    }

    // Walk (IN_SPEED) held or let go through the button bits only (value, and changed when
    // it differs from what the last command left), never with a subtick step: IN_SPEED is
    // not one of the step buttons the server takes, and measured, a command carrying an
    // IN_SPEED step lost every step it had (the counter keys let go on that tick kept
    // braking for the whole tick, the press at when = 0 of a key had no effect).
    inline void SetWalk(UserCmd::Cmd& cmd, bool held) {
        uint64_t b = cmd.Buttons(), c = cmd.ChangedMask();
        bool was = ((b ^ c) & UserCmd::IN_SPEED) != 0;
        cmd.RemoveSteps(UserCmd::IN_SPEED);
        cmd.SetButtonBits(UserCmd::IN_SPEED, held, was != held);
    }

    inline void MotionPre(TickContext& ctx) {
        Motion& m = g_mo;
        m = {};
        m.landing = -1;
        m.landing2 = -1;
        m.vel = Read<Vector3>(ctx.pawn + Movement::m_vecAbsVelocity);
        if (!std::isfinite(m.vel.x) || !std::isfinite(m.vel.y) || !std::isfinite(m.vel.z)) m.vel = {};
        m.speed  = sqrtf(m.vel.x * m.vel.x + m.vel.y * m.vel.y);
        m.ground = Movement::OnGround(ctx.pawn);
        uint8_t mt = Read<uint8_t>(ctx.pawn + AntiAim::m_MoveType);
        m.moveOk = mt != AntiAim::MOVETYPE_NOCLIP && mt != AntiAim::MOVETYPE_OBSERVER && mt != AntiAim::MOVETYPE_LADDER;
        uint64_t b = ctx.cmd.Buttons();
        m.jump = JumpPressed(ctx.cmd);
        m.keys    = b & UserCmd::kMoveKeys;
        m.walkKey = (b & UserCmd::IN_SPEED) != 0;
        m.ducked  = (Read<uint32_t>(ctx.pawn + Movement::m_fFlags) & (1u << 1)) != 0;   // FL_DUCKING
        Vector3 a;
        m.yaw = ctx.cmd.ViewAngles(a) ? a.y : ctx.view.y;
        m.fric = m.ground ? 1.f : kAirFriction;
        if (m_pMovementServices && m_flSurfaceFriction) {
            uintptr_t ms = Read<uintptr_t>(ctx.pawn + m_pMovementServices);
            float f = ms ? Read<float>(ms + m_flSurfaceFriction) : -1.f;
            if (std::isfinite(f) && f > 0.01f && f <= 1.f) m.fric = f;
        }
        m.ok = true;
    }

    // Lands inside this tick (one hull trace, only asked when airborne and falling).
    inline bool Landing(uintptr_t pawn) {
        if (g_mo.landing < 0)
            g_mo.landing = (!g_mo.ground && g_mo.vel.z - GravTick() * 0.5f < 0.f && Movement::PredictLandFrac(pawn) >= 0.f) ? 1 : 0;
        return g_mo.landing == 1;
    }

    // Lands within the next kLandTicks ticks (one hull trace of that much fall, only asked
    // when airborne and falling): the press is held then. One tick (Landing) let presses
    // through whose shot tick still landed (the client's pawn is a tick behind the shot);
    // landing adds Land x the fall speed to the inaccuracy.
    constexpr int kLandTicks = 2;
    inline volatile LONG g_landHeld = 0;   // presses held by LandingSoon that Landing alone let through
    inline bool LandingSoon(uintptr_t pawn) {
        if (g_mo.landing2 < 0) {
            g_mo.landing2 = 0;
            if (!g_mo.ground && Trace::Ok()) {
                const float T = kLandTicks * kDt, half = 15.9f;
                float dz = g_mo.vel.z * T - 0.5f * g_mv.gravity * T * T;   // fall over kLandTicks ticks
                if (dz < 0.f) {
                    Vector3 o = GetAbsOrigin(pawn);
                    Vector3 a{ o.x, o.y, o.z + half + 0.1f };
                    Vector3 b{ a.x + g_mo.vel.x * T, a.y + g_mo.vel.y * T, a.z + dz };
                    float f = Trace::Fraction(pawn, a, b, Movement::kMaskMove, 4, half);
                    g_mo.landing2 = f < 1.f ? 1 : 0;
                }
            }
        }
        return g_mo.landing2 == 1;
    }

    // World direction of relative keys for the view yaw (false: no keys / they cancel).
    inline bool WishDir(uint64_t keys, float yaw, float& wx, float& wy) {
        float f = ((keys & UserCmd::IN_FORWARD)  ? 1.f : 0.f) - ((keys & UserCmd::IN_BACK)      ? 1.f : 0.f);
        float l = ((keys & UserCmd::IN_MOVELEFT) ? 1.f : 0.f) - ((keys & UserCmd::IN_MOVERIGHT) ? 1.f : 0.f);
        if (f == 0.f && l == 0.f) return false;
        float r = yaw * 0.017453292f, c = cosf(r), s = sinf(r);
        wx = f * c - l * s; wy = f * s + l * c;
        float n = sqrtf(wx * wx + wy * wy);
        wx /= n; wy /= n;
        return true;
    }

    // Horizontal speed after one tick with the wish direction (wx, wy) (wish = false: no
    // input). Ground: the game's WalkMove (friction, accelerate, clamp). Friction skips a
    // player standing still (under 0.1 u/s: measured 0 -> 19.8 with keys at 230, the full
    // acceleration). Air: AirAccelerate (no friction, the added speed capped by
    // sv_air_max_wishspeed, the acceleration scaled by the surface friction fric).
    // walk: IN_SPEED held. The ground acceleration is then 5.5 x 250 x 0.52 u/s^2 at any
    // speed (measured with the AK: 11.17 u/s a tick instead of 18.5, also counter-strafing
    // at 176 u/s; the V/250 factor does not apply), and under 0.52 V + 25 the max speed
    // is x0.52 too (CheckParameters).
    inline float PredictMove2D(float vx, float vy, bool ground, bool wish, float wx, float wy, float vmax, float fric,
                               bool walk = false) {
        float wishspeed = WishCap(vmax);
        float rateK = g_mv.accel * (wishspeed > 250.f ? wishspeed : 250.f) * (vmax < 250.f ? vmax / 250.f : 1.f);
        if (walk) {
            rateK = g_mv.accel * (wishspeed > 250.f ? wishspeed : 250.f) * 0.52f;
            if (sqrtf(vx * vx + vy * vy) < 0.52f * wishspeed + (float)kWalkGuard) wishspeed *= 0.52f;
        }
        if (ground) {
            float sp = sqrtf(vx * vx + vy * vy);
            float drop = sp < 0.1f ? 0.f : (sp > g_mv.stopspeed ? sp : g_mv.stopspeed) * g_mv.friction * kDt;
            float ns = sp - drop, left = 0.f;
            if (ns < 0.f) { left = -ns; ns = 0.f; }
            if (sp > 0.001f) { vx *= ns / sp; vy *= ns / sp; } else { vx = vy = 0.f; }
            if (wish) {
                float add = wishspeed - (vx * wx + vy * wy);
                float rate = rateK - left / kDt;
                if (add > 0.f && rate > 0.f) {
                    float s = rate * kDt < add ? rate * kDt : add;
                    vx += wx * s; vy += wy * s;
                }
            }
            float n = sqrtf(vx * vx + vy * vy);
            return n > wishspeed ? wishspeed : n;
        }
        if (wish) {
            float add = (wishspeed < g_mv.airWish ? wishspeed : g_mv.airWish) - (vx * wx + vy * wy);
            if (add > 0.f) {
                float s = g_mv.airAccel * wishspeed * fric * kDt;
                if (s > add) s = add;
                vx += wx * s; vy += wy * s;
            }
        }
        return sqrtf(vx * vx + vy * vy);
    }

    // Speed after this tick with relative keys (the 8-direction wish the server quantizes to).
    inline float PredictKeys(uint64_t keys, bool ground, float vmax, bool walk = false) {
        float wx = 0.f, wy = 0.f;
        bool wish = WishDir(keys, g_mo.yaw, wx, wy);
        return PredictMove2D(g_mo.vel.x, g_mo.vel.y, ground, wish, wx, wy, vmax, ground ? 1.f : g_mo.fric,
                             walk && !g_mo.ducked);
    }

    // Counter keys against the velocity, if they leave less speed than no keys (else 0).
    inline uint64_t CounterKeys(bool ground, float vmax, float& wxOut, float& wyOut, float& speedOut, bool walk = false) {
        float sp = g_mo.speed;
        float none = PredictKeys(0, ground, vmax, walk);
        speedOut = none;
        if (sp < 0.1f) return 0;
        wxOut = -g_mo.vel.x / sp; wyOut = -g_mo.vel.y / sp;
        float f, l;
        uint64_t keys = KeysToward(wxOut, wyOut, g_mo.yaw, f, l);
        if (!keys) return 0;
        float with = PredictKeys(keys, ground, vmax, walk);
        if (!(with < none)) return 0;
        speedOut = with;
        return keys;
    }

    // ---- vdata ----
    inline uint32_t  o_vdata = 0;                  // weapon -> CCSWeaponBaseVData* (from GetSpread's body)
    inline uintptr_t g_accVt = 0, g_accBadVt = 0;
    inline bool      g_accBadLogged = false, g_accValLogged = false;

    // The weapon's vdata, after checking: GetSpread (already checked to start with
    // movsxd rdx,[rcx+m_weaponMode]) goes on with mov rax,[rcx+VDATA] (48 8B 81 disp32), and
    // vdata->m_flSpread[mode] / m_flMaxSpeed[mode] equal what GetSpread / GetMaxSpeed return.
    inline uintptr_t AccVData(uintptr_t weapon, int mode, float spread, float vmax) {
        if (g_predFail || mode < 0 || mode > 1) return 0;
        uintptr_t fS = 0, fI = 0;
        if (!HcGetters(weapon, fS, fI)) return 0;
        uintptr_t vt = Read<uintptr_t>(weapon);
        if (vt != g_accVt) {
            if (vt == g_accBadVt) return 0;
            uint32_t off = (Read<uint8_t>(fS + 7) == 0x48 && Read<uint8_t>(fS + 8) == 0x8B && Read<uint8_t>(fS + 9) == 0x81)
                           ? Read<uint32_t>(fS + 10) : 0;
            if (off < 0x100 || off >= 0x10000 || (off & 7) || (o_vdata && off != o_vdata)) {
                g_accBadVt = vt;
                if (!g_accBadLogged) {
                    g_accBadLogged = true;
                    Log::Warn("[ragebot] shot-tick accuracy: weapon vtable client+0x%llX: vdata pointer not found in GetSpread (0x%X): off for it",
                              (unsigned long long)(vt - Offsets::ClientBase()), off);
                }
                return 0;
            }
            if (!o_vdata) Log::Ok("[ragebot] shot-tick accuracy: weapon vdata @ +0x%X (GetSpread)", off);
            o_vdata = off; g_accVt = vt;
        }
        uintptr_t vd = Read<uintptr_t>(weapon + o_vdata);
        if (!vd) return 0;
        float s = Read<float>(vd + vd_spread + 4 * mode), v = Read<float>(vd + m_flMaxSpeed + 4 * mode);
        if (s != spread || v != vmax) {
            if (!g_accValLogged) {
                g_accValLogged = true;
                Log::Warn("[ragebot] shot-tick accuracy: vdata spread/speed %.5f/%.1f != getters %.5f/%.1f (def %d mode %d): off for it",
                          s, v, spread, vmax, GetWeaponDefIndex(weapon), mode);
            }
            return 0;
        }
        return vd;
    }

    struct AccNums { float stand, jump, land, move, jumpInit, jumpApex; };
    inline bool ReadAccNums(uintptr_t vd, int mode, AccNums& n) {
        n.stand    = Read<float>(vd + vd_stand + 4 * mode);
        n.jump     = Read<float>(vd + vd_jump  + 4 * mode);
        n.land     = Read<float>(vd + vd_land  + 4 * mode);
        n.move     = Read<float>(vd + vd_move  + 4 * mode);
        n.jumpInit = Read<float>(vd + vd_jumpInit);
        n.jumpApex = Read<float>(vd + vd_jumpApex);
        for (float f : { n.stand, n.jump, n.land, n.move, n.jumpInit, n.jumpApex })
            if (!std::isfinite(f) || f < 0.f || f > 2.f) return false;
        return true;
    }

    inline float AirTerm(float vz, float A, float B) {
        const float sJ = sqrtf(kJumpImpulse);
        float r = (sqrtf(fabsf(vz)) - 0.25f * sJ) * (A - B) / (0.75f * sJ) + B;
        if (r < 0.f) return 0.f;
        return r < 2.f * A ? r : 2.f * A;
    }
    inline float MoveTerm(float speed, float vmax, float M, bool walking) {
        float lo = kAccurate * vmax, hi = 0.95f * vmax;
        if (!(speed > lo) || !(hi > lo)) return 0.f;
        float f = (speed - lo) / (hi - lo);
        if (f > 1.f) f = 1.f;
        if (!walking) f = powf(f, 0.25f);
        return M * f;
    }

    // This tick's shot-tick prediction into g_acc (ok = false: HitChanceOk falls back to
    // GetInaccuracy). Call after the movement plan (g_plan / g_stopLeft) is known.
    // pspeed: the predicted horizontal speed after this tick's move.
    inline void PredictAcc(TickContext& ctx, uintptr_t weapon, float pspeed, bool walkHeld) {
        Acc& a = g_acc;
        a = {};
        if (g_predFail || !g_mo.ok || !weapon || !m_weaponMode) return;
        Getters gs{};
        float vmax = 0.f;
        if (!ReadGetters(weapon, gs) || !gs.parts || gs.inacc >= 0.999f)
            return;   // clamped at 1 (or broken): the parts can't be taken apart
        float spread = gs.spread, now = gs.inacc, move = gs.move, air = gs.air;
        if (!MaxSpeed(weapon, vmax)) return;
        int mode = Read<int32_t>(weapon + m_weaponMode);
        uintptr_t vd = AccVData(weapon, mode, spread, vmax);
        AccNums n{};
        if (!vd || !ReadAccNums(vd, mode, n)) return;
        float P = m_fAccuracyPenalty ? Read<float>(weapon + m_fAccuracyPenalty) : -1.f;
        a.weapon = weapon; a.now = now; a.move = move; a.air = air; a.vmax = vmax;
        a.base = now - move - air;
        if (a.base < 0.f) a.base = 0.f;
        if (!(P >= 0.f && P <= a.base + 0.001f)) P = a.base;   // unreadable: the whole base counts as penalty
        a.vz = g_mo.vel.z; a.speed = g_mo.speed; a.pspeed = pspeed;

        // the model against the game's own terms now (debug: wrong vdata numbers show here)
        bool walkingNow = m_bIsWalking && Read<bool>(ctx.pawn + m_bIsWalking);
        float mNow = MoveTerm(g_mo.speed, vmax, n.move, walkingNow);
        float aNow = g_mo.ground ? 0.f : AirTerm(g_mo.vel.z, n.jumpInit, n.jumpApex);
        a.modelErr = fabsf(mNow - move) + fabsf(aNow - air);

        // after this tick: in the air?
        bool landing = !g_mo.ground && Landing(ctx.pawn);
        if (g_mo.ground) {
            a.airNext = g_mo.jump;
            a.pvz = g_mo.jump ? kJumpImpulse - GravTick() * 0.5f : 0.f;
        } else {
            a.airNext = !landing;
            a.pvz = landing ? 0.f : g_mo.vel.z - GravTick();
        }
        float pen = 0.f;
        if (a.airNext) {
            float floor = n.stand + n.jump;   // x weapon_air_spread_scale (1)
            if (floor > P) pen = floor - P;
            a.pair = AirTerm(a.pvz, n.jumpInit, n.jumpApex);
        } else if (landing) {
            pen = n.land * fabsf(g_mo.vel.z - GravTick() * 0.5f);   // + Land x the fall speed
        }
        a.pen = pen;
        bool walking = (walkHeld || g_mo.walkKey) && !g_mo.ducked && pspeed < 0.52f * vmax + (float)kWalkGuard;
        a.pmove = MoveTerm(pspeed, vmax, n.move, walking);
        a.pred = a.base + a.pen + a.pmove + a.pair;
        if (a.pred > 1.f) a.pred = 1.f;
        a.window = a.airNext && a.pair <= 0.f;
        a.ok = true;
    }

    // This tick's movement plan (before the shot decision). found: a target point this tick.
    // Returns the predicted horizontal speed after this tick's move.
    //   stopRun: the ground auto-stop runs this tick (latched): the speed is its own.
    inline float PlanMove(TickContext& ctx, bool found, bool airWanted, bool stopRun, float vmax) {
        g_plan = PlanNone; g_planCounter = false; g_planKeys = 0;
        g_walkNow = false;
        if (!g_mo.ok || !(vmax > 0.f)) return g_mo.speed;
        if (stopRun) {
            // as StopDecide: counter while it leaves less speed than no input, else no input
            float goal = g_cfg.rage_autostop == StopQuick ? kAccurate * vmax - kQuickMargin : kFullGoal;
            float pz = fabsf(PredictSpeed(g_mo.speed, vmax, false));
            if (g_mo.speed > goal && g_mo.speed > 0.1f) {
                float pc = fabsf(PredictSpeed(g_mo.speed, vmax, true));
                return pc < pz ? pc : pz;
            }
            return pz;
        }
        bool stopOn = g_cfg.rage_autostop != StopOff && !g_stopFail;
        // air stop
        if (airWanted) g_airLeft = kAirLatch;
        if (!g_mo.ground && g_mo.moveOk && stopOn && g_airLeft > 0) {
            if (!airWanted) --g_airLeft;
            g_plan = PlanAirStop;
            float goal = kAccurate * vmax - kAirGoalMargin, sp = 0.f;
            if (g_mo.speed > goal) {
                g_planKeys = CounterKeys(false, vmax, g_planWx, g_planWy, sp);
                g_planCounter = g_planKeys != 0;
            } else sp = PredictKeys(0, false, vmax);
            g_walkNow = !g_planCounter;   // walk on the braking ticks would halve the air braking
            InterlockedIncrement(&g_airStopTicks);
            return sp;
        }
        if (g_mo.ground) g_airLeft = 0;
        // slow walk
        if (found) g_slowLeft = kStopLatch;
        if (g_cfg.rage_slowwalk && g_slowLeft > 0 && g_mo.ground && !g_mo.jump && g_mo.moveOk && g_mo.keys) {
            if (!found) --g_slowLeft;
            g_plan = PlanSlow;
            g_walkNow = true;
            float cap = kSlowFrac * vmax, sp = 0.f;
            if (g_mo.speed > cap) {
                g_planKeys = CounterKeys(true, vmax, g_planWx, g_planWy, sp, true);
                g_planCounter = g_planKeys != 0;
            } else {
                float with = PredictKeys(g_mo.keys, true, vmax, true);
                if (with <= cap) { g_planKeys = g_mo.keys; sp = with; }
                else sp = PredictKeys(0, true, vmax, true);
            }
            InterlockedIncrement(&g_slowTicks);
            return sp;
        }
        if (!found && g_slowLeft > 0) --g_slowLeft;
        // the player's own keys
        return PredictKeys(g_mo.keys, g_mo.ground, vmax, g_mo.walkKey);
    }

    // Should the air stop run (a jump shot is coming)? In the air, not landing, the weapon
    // ready by the apex window, the window close enough that the braking ends in time, and
    // the shot at the window passing the hit chance with the penalty at its in-air floor
    // (the scoped mode for a sniper with auto-scope).
    inline bool AirStopWanted(TickContext& ctx, uintptr_t weapon, uintptr_t target, const Vector3& eye,
                              const Vector3& bullet, float vmax) {
        if (g_predFail || g_mo.ground || !g_mo.moveOk || !(vmax > 0.f) || !m_weaponMode) return false;
        float pvz = g_mo.vel.z - GravTick();
        const float kWin = 18.87f;
        if (pvz < -kWin - 2.f * GravTick()) return false;          // well past the apex: falling
        if (Landing(ctx.pawn)) return false;
        int k0 = pvz > kWin ? (int)ceilf((pvz - kWin) / GravTick()) : 0;   // ticks until the window
        float goal = kAccurate * vmax - kAirGoalMargin;
        int need = g_mo.speed > goal ? (int)ceilf((g_mo.speed - goal) / (g_mv.airAccel * WishCap(vmax) * g_mo.fric * kDt)) : 0;
        if (k0 > need + 1) return false;                           // not yet
        // ready by the window
        if (m_iClip1 && Read<int32_t>(weapon + m_iClip1) <= 0) return false;
        if (m_bInReload && Read<bool>(weapon + m_bInReload)) return false;
        if (m_nNextPrimaryAttackTick && m_nTickBase && ctx.controller) {
            int next = Read<int32_t>(weapon + m_nNextPrimaryAttackTick);
            int base = (int)Read<uint32_t>(ctx.controller + m_nTickBase);
            if (next - base > k0 + 1) return false;
        }
        // the shot at the window
        int mode = Read<int32_t>(weapon + m_weaponMode);
        int def = GetWeaponDefIndex(weapon);
        int modeApex = (IsSniperDef(def) && g_cfg.rage_autoscope) ? 1 : mode;
        Getters gs{};
        if (!ReadGetters(weapon, gs)) return false;
        uintptr_t vd = AccVData(weapon, mode, gs.spread, vmax);
        AccNums n{};
        if (!vd || !ReadAccNums(vd, modeApex, n)) return false;
        float want = g_cfg.rage_hitchance;
        if (!(want > 0.f)) return true;   // no hit chance: brake for the window anyway
        float apexSpread = Read<float>(vd + vd_spread + 4 * modeApex);
        if (!std::isfinite(apexSpread) || apexSpread < 0.f || apexSpread > 1.f) return false;
        float inacc = n.stand + n.jump;   // turning / leftover penalty left out: optimistic on purpose
        if (inacc > 1.f) inacc = 1.f;     // FX_FireBullets: min(inaccuracy, 1)
        int hcSave = g_hc; float spSave = g_hcSpread, inSave = g_hcInacc;
        bool ok = HitChanceWith(weapon, target, eye, bullet, apexSpread, inacc, want, false, g_hcGroup);
        g_hc = hcSave; g_hcSpread = spSave; g_hcInacc = inSave;
        return ok;
    }

    // Every call of a tick with a plan (and no ground auto-stop): the plan's keys.
    inline void PlanApply(TickContext& ctx) {
        if (g_plan == PlanNone) return;
        float fwd = 0.f, left = 0.f;
        uint64_t keys = 0;
        if (g_planCounter) {
            Vector3 a;
            float yaw = ctx.cmd.ViewAngles(a) ? a.y : ctx.view.y;
            keys = KeysToward(g_planWx, g_planWy, yaw, fwd, left);
        } else if (g_planKeys) {
            keys = g_planKeys;
            fwd  = ((keys & UserCmd::IN_FORWARD)  ? 1.f : 0.f) - ((keys & UserCmd::IN_BACK)      ? 1.f : 0.f);
            left = ((keys & UserCmd::IN_MOVELEFT) ? 1.f : 0.f) - ((keys & UserCmd::IN_MOVERIGHT) ? 1.f : 0.f);
        }
        ctx.cmd.SetMoveKeys(keys, fwd, left);
    }

    inline void PlanEnd() {
        g_plan = PlanNone; g_planCounter = false; g_planKeys = 0;
        g_airLeft = g_slowLeft = 0;
        g_walkNow = false;
    }

    // ---- candidates ----
    // vis: 0 seen visible (recent visibility result), 1 unknown, 2 seen hidden
    struct Cand { int slot; uintptr_t pawn; float score; int vis; };
    inline int g_lastShotSlot = 0;   // cycle mode: the next slot after this one comes first
    inline int g_lastShotMode = -1;  // rage_target g_lastShotSlot was shot under (a change forgets it)

    // Why players were left out / not shot (debug, the 1 Hz status line; cumulative): dead,
    // dormant, team, spawn immunity, outside rage_fov, candidates, and scans that ended with
    // no point (all hidden and no wallbang: autowall under the damage wanted, or skipped).
    enum Reject { RjDead, RjDormant, RjTeam, RjImmune, RjFov, RjCand, RjNoPoint, RjCount };
    inline const char* kRejectNames[RjCount] = { "dead", "dormant", "team", "immune", "fov", "cand", "nopoint" };
    inline std::atomic<long> g_rejects[RjCount] = {};
    inline void CountReject(int r) { g_rejects[r].fetch_add(1, std::memory_order_relaxed); }

    // rage_fov at its maximum (180, the menu's / ConfigIO's top) means every direction:
    // FOVDist (sqrt(dpitch^2 + dyaw^2)) goes up to ~254 deg, so a target right behind with any
    // height difference was over 180 and left out.
    inline bool InFov(float fov) { return g_cfg.rage_fov >= 180.f || fov <= g_cfg.rage_fov; }

    inline int Candidates(uintptr_t local, const Vector3& eye, const Vector3& view, Cand* out) {
        int localTeam = Read<uint8_t>(local + EO::m_iTeamNum);
        int n = 0;
        for (int i = 1; i <= 64; ++i) {
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn || pawn == local) continue;
            if (!IsAlive(pawn)) { CountReject(RjDead); continue; }
            if (IsDormant(pawn)) { CountReject(RjDormant); continue; }   // dormant: stale pose
            // team check: off by itself on a deathmatch / FFA server (mp_teammates_are_enemies 1)
            if (g_cfg.rage_team_check && !GameState::IsEnemyTeam(Read<uint8_t>(pawn + EO::m_iTeamNum), localTeam)) { CountReject(RjTeam); continue; }
            if (m_bGunGameImmunity && Read<bool>(pawn + m_bGunGameImmunity)) { CountReject(RjImmune); continue; }
            Vector3 head;
            if (!Skeleton::BonePos(pawn, Skeleton::Head, head)) {
                head = GetAbsOrigin(pawn);
                if (head.IsZero()) continue;
                head.z += 60.f;
            }
            float fov = Aimbot::FOVDist(view, Aimbot::CalcAngle(eye, head));
            if (!InFov(fov)) { CountReject(RjFov); continue; }
            CountReject(RjCand);
            Cand& c = out[n++];
            c.slot = i; c.pawn = pawn;
            Visibility::State vs = Visibility::Get(i, pawn);
            c.vis = vs == Visibility::State::Visible ? 0 : vs == Visibility::State::Hidden ? 2 : 1;
            switch (g_cfg.rage_target) {
                case SelDistance: c.score = (head - eye).Length(); break;
                case SelHealth:   c.score = (float)Read<int32_t>(pawn + EO::m_iHealth); break;
                case SelCycle:    c.score = (float)((i - g_lastShotSlot - 1 + 128) % 64); break;  // next slot after the last one shot
                default:          c.score = fov; break;
            }
        }
        // seen visible, unknown, hidden; then by score; on an equal score the player shot
        // last first (FOV / distance / health: keeps the aim on one target between two equal
        // ones, e.g. the same health). Only a tie: the scan takes the first candidate with a
        // point, so moving the last target ahead of a better score made the selection break
        // the target mode (tests: rage_settings tgt_dist chose the farther bot on every tick
        // after tgt_fov shot it).
        // (insertion sort, n <= 64)
        if (g_lastShotMode != g_cfg.rage_target) { g_lastShotMode = g_cfg.rage_target; g_lastShotSlot = 0; }
        int last = g_cfg.rage_target != SelCycle ? g_lastShotSlot : 0;
        for (int i = 1; i < n; ++i) {
            Cand k = out[i]; int j = i - 1;
            auto before = [last](const Cand& a, const Cand& b) {
                if (a.vis != b.vis) return a.vis < b.vis;
                if (a.score != b.score) return a.score < b.score;
                return a.slot == last && b.slot != last;
            };
            while (j >= 0 && before(k, out[j])) { out[j + 1] = out[j]; --j; }
            out[j + 1] = k;
        }
        return n;
    }

    // ---- the scan ----
    // wall: the point is hidden and autowall said it is shootable; dmg: predicted damage
    // (-1 = not computed, autowall off); walls: penetration records before the target.
    struct Result { bool found; int slot; uintptr_t pawn; Vector3 point; int hitbox; int index;
                    bool wall; float dmg; int walls; };

    // Where the next tick's pass carries on (phase 0 centres / 1 surface points, candidate
    // index in the order of that tick, point index), and the point used last (sticky).
    struct Cursor { int phase, cand, point; };
    struct Sticky { int slot; uintptr_t pawn; int hitbox; int index; };
    inline Cursor g_cur{};
    inline Sticky g_sticky{};

    // Is the point visible? A centre the visibility check traced moments ago reuses that
    // result (see "cost" at the top): 1 = visible, 0 = hidden, -1 = trace it.
    inline int VisReuse(const Point& p, int visAccept, int visSkip) {
        if (p.visPart < 0) return -1;
        uint8_t bit = Visibility::Bit(p.visPart);
        if (visAccept > 0 && visAccept == bit) return 1;
        // parts are traced in enum order up to the first visible one: the ones before it
        // (or all, when none was visible) were traced and hidden
        if (visSkip == 0 || (visSkip > 0 && bit < visSkip)) return 0;
        return -1;
    }

    inline bool TracePoint(uintptr_t local, const Vector3& eye, const Point& p, uintptr_t pawn, int& traces) {
        ++traces;
        return Visibility::PointVisible(local, eye, p.pos, pawn);
    }

    // A point the line reaches (visible, or a wall shot's target record): does the line meet
    // the right hit group first? The visibility trace only says it stops on the target pawn,
    // anywhere on it. hitGroup: the group a bullet along it registers (the client capsules of
    // this tick, as the hit chance; the point's own when the line meets none). A head / neck
    // point whose line meets another group first is no head / neck shot (a neck point that
    // meets the head first is kept, see LineGroupOk): false (counted in g_groupRejects); the scan
    // goes on with the next point.
    inline bool GroupOk(uintptr_t pawn, const Vector3& eye, const Point& p, int& hitGroup) {
        hitGroup = p.group;
        if (g_dbgAnyGroup) return true;
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPointsAt(pawn, g_tick, caps, Skeleton::kMaxBoxes);
        Vector3 d = p.pos - eye;
        float len = d.Length();
        if (n <= 0 || !(len > 1.f)) return true;
        int f = FirstCapsule(eye, d * (1.f / len), len + 1.f, caps, n);
        if (f >= 0) hitGroup = caps[f].group;
        if (!LineGroupOk(AimGroup(p.hitbox), hitGroup)) {
            InterlockedIncrement(&g_groupRejects);
            return false;
        }
        return true;
    }

    // Damage a shot must predict: the minimum damage, or what the target has left (so a
    // low target can be finished).
    inline float NeedDamage(uintptr_t pawn) {
        float need = (float)g_cfg.rage_mindmg;
        int hp = Read<int32_t>(pawn + EO::m_iHealth);
        if (hp > 0 && (float)hp < need) need = (float)hp;
        return need;
    }

    // A visible point: enough damage? Always yes without autowall (visible-only, as before).
    // hitGroup: the group the line meets first (GroupOk), -1 = the point's own.
    inline bool VisibleDamageOk(uintptr_t pawn, const Vector3& eye, const Point& p, float& dmg, int hitGroup = -1) {
        dmg = -1.f;
        if (!g_awTick) return true;
        dmg = Autowall::OpenDamage(eye, p.pos, pawn, hitGroup > 0 ? hitGroup : p.group);
        return dmg >= NeedDamage(pawn);
    }

    // ---- before an autowall call ----
    // The best accuracy this tick can still reach (standing still: GetInaccuracy minus its
    // move and air terms), read once before the scan (FloorBegin). A hidden point whose
    // hit chance can't reach rage_hitchance even then gets no autowall call.
    struct Floor { bool ok; float spread, inacc, margin; int def, mode; float recoil; };
    inline Floor         g_floor{};
    inline volatile LONG g_awSkipDmg = 0;   // autowall calls skipped: even open air is under the damage wanted
    inline volatile LONG g_awSkipHc  = 0;   // ... the hit chance can't pass at that point

    // Sets g_floor and g_scanCone (spread-aware multipoint) and the autowall's pellet cone.
    // Unscoped sniper with auto-scope: unknown (the scope changes the spread), no floor.
    inline void FloorBegin(uintptr_t local, uintptr_t weapon, int def) {
        g_floor = {}; g_scanCone = 0.f;
        Getters gs{};
        if (!weapon || !ReadGetters(weapon, gs) || !gs.parts) return;
        float spread = gs.spread, inacc = gs.inacc, move = gs.move, air = gs.air;
        if (IsSniperDef(def) && g_cfg.rage_autoscope && m_bIsScoped && !Read<bool>(local + m_bIsScoped)) return;
        float still = inacc - move - air;
        if (still < 0.f) still = 0.f;
        if (still > 1.f) still = 1.f;
        g_floor.spread = spread; g_floor.inacc = still;
        g_floor.def = def;
        g_floor.mode = m_weaponMode ? Read<int32_t>(weapon + m_weaponMode) : 0;
        g_floor.recoil = m_flRecoilIndex ? Read<float>(weapon + m_flRecoilIndex) : 99.f;
        // without recoil compensation the bullet leaves off the aim line by the punch
        Vector3 punch{};
        if (!g_cfg.rage_rcs && AimPunch::Get(local, punch))
            g_floor.margin = tanf(sqrtf(punch.x * punch.x + punch.y * punch.y) * 0.017453292f);
        g_floor.ok = true;
        g_scanCone = spread + still;
        if (g_awTick) Autowall::SetCone(spread + still);
    }

    // Can rage_hitchance % of the samples hit the target at all, aimed at `point`, at the
    // floor accuracy? A sample hits nothing when its offset (tangent) is wider than every
    // capsule end's angle off the aim line + its angular radius: count the samples inside.
    inline bool HcPossible(uintptr_t pawn, const Vector3& eye, const Vector3& point) {
        float want = g_cfg.rage_hitchance;
        if (!g_floor.ok || !(want > 0.f)) return true;
        if (!g_hcTableReady) BuildHcTable();
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPointsAt(pawn, g_tick, caps, Skeleton::kMaxBoxes);
        Vector3 fwd = (point - eye).Normalized();
        if (n <= 0 || fwd.IsZero()) return true;
        float widest = 0.f;
        for (int i = 0; i < n; ++i) {
            for (const Vector3* e : { &caps[i].a, &caps[i].b }) {
                Vector3 to = *e - eye;
                float z = to.Dot(fwd);
                if (z < 16.f) return true;                      // right in front / behind: no bound
                float o2 = to.Dot(to) - z * z;
                float off = (o2 > 0.f ? sqrtf(o2) : 0.f) / z + caps[i].radius / z;
                if (off > widest) widest = off;
            }
        }
        widest = widest * 1.05f + g_floor.margin + 1e-4f;
        int need = (int)ceilf(want * kHcSamples / 100.f), in = 0;
        for (int k = 0; k < kHcSamples; ++k) {
            const HcSample& s = g_hcTable[k];
            float r1 = ShapeR(s.r1, g_floor.def, g_floor.mode, g_floor.recoil) * g_floor.inacc;
            float r2 = ShapeR(s.r2, g_floor.def, g_floor.mode, g_floor.recoil) * g_floor.spread;
            float x = s.c1 * r1 + s.c2 * r2, y = s.s1 * r1 + s.s2 * r2;
            if (x * x + y * y <= widest * widest && ++in >= need) return true;
        }
        return false;
    }

    // Would an autowall call at this hidden point be wasted? (no call, no budget then)
    // Even open air at the best hitgroup the point can land on is under the damage wanted
    // (limbs: their own factor; Autowall::MaxDamage), or the hit chance can't pass there.
    inline bool WallSkip(uintptr_t pawn, const Vector3& eye, const Point& p) {
        if (Autowall::MaxDamage(eye, p.pos, pawn, p.group) < NeedDamage(pawn)) { InterlockedIncrement(&g_awSkipDmg); return true; }
        if (!HcPossible(pawn, eye, p.pos)) { InterlockedIncrement(&g_awSkipHc); return true; }
        return false;
    }

    // ---- wall points clear of other hitgroups ----
    // A wall point the bullet meets near a capsule of another damage class lands there now and
    // then: the server's bones are not exactly the client's (measured, T43 aw_acc: the chest
    // point of the AWP / SSG, spine_1's centre, sits 0.2-0.3 units above the stomach capsule
    // spine_0 (r 6.0, its axis 6.3 below); 1 shot of 6 each was registered as stomach, x1.25 the
    // predicted chest damage: AWP pred 19.15 got 24, SSG 13.21 got 16). The hitbox -> hitgroup
    // mapping and Autowall's hitgroup (the client trace's) were right for the client's bones.
    // So the point an autowall call is made for (and aimed at) is pushed kSepMargin units clear
    // of every capsule whose hitgroup scales damage differently, staying kSepInside inside its own
    // capsule. Visible points are left as they are (their visibility is reused from
    // Visibility's own centre traces, and the open damage already uses the capsule's group).
    constexpr float kSepMargin = 1.5f, kSepInside = 1.f;
    inline int DamageClass(int group) {
        switch (group) { case 1: return 1; case 3: return 3; case 6: case 7: return 6; default: return 2; }
    }
    inline Vector3 ClosestOnSeg(const Vector3& a, const Vector3& b, const Vector3& p) {
        Vector3 ab = b - a;
        float l2 = ab.x * ab.x + ab.y * ab.y + ab.z * ab.z;
        if (!(l2 > 1e-6f)) return a;
        float t = ((p.x - a.x) * ab.x + (p.y - a.y) * ab.y + (p.z - a.z) * ab.z) / l2;
        t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
        return a + ab * t;
    }
    inline Point WallPoint(uintptr_t pawn, const Point& p) {
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPointsAt(pawn, g_tick, caps, Skeleton::kMaxBoxes);
        int own = -1; float ownD = 1e9f;
        for (int i = 0; i < n; ++i) {
            if (caps[i].group != p.group) continue;
            float d = (p.pos - ClosestOnSeg(caps[i].a, caps[i].b, p.pos)).Length() - caps[i].radius;
            if (d < ownD) { ownD = d; own = i; }
        }
        if (own < 0 || ownD > 0.5f) return p;   // not on one of its group's capsules: as it is
        Point q = p;
        int cls = DamageClass(p.group);
        for (int it = 0; it < 2; ++it) {
            for (int i = 0; i < n; ++i) {
                if (DamageClass(caps[i].group) == cls) continue;
                Vector3 c = ClosestOnSeg(caps[i].a, caps[i].b, q.pos), d = q.pos - c;
                float dl = d.Length(), gap = dl - caps[i].radius;
                if (gap < kSepMargin && dl > 1e-3f) q.pos = q.pos + d * ((kSepMargin - gap) / dl);
            }
            const Skeleton::Capsule& o = caps[own];   // back inside its own capsule
            Vector3 c = ClosestOnSeg(o.a, o.b, q.pos), d = q.pos - c;
            float dl = d.Length(), lim = o.radius - kSepInside;
            if (lim < 0.f) lim = 0.f;
            if (dl > lim && dl > 1e-3f) q.pos = c + d * (lim / dl);
        }
        if (!CentreOk(q.pos)) return p;
        q.visPart = -1;
        return q;
    }

    // A hidden point: one autowall call (the caller counts kAwCost traces). Enough damage?
    inline bool WallDamageOk(uintptr_t pawn, const Vector3& eye, const Point& p, float& dmg, int& walls) {
        int hg = 0;
        ++g_awCalls;
        dmg = Autowall::Damage(eye, p.pos, pawn, hg, walls);
        if (!Autowall::Ok()) g_awTick = false;   // faulted and switched itself off: visible-only from here
        // a head point whose bullet registers another group (the engine's hitgroup): no head shot.
        // A neck point: the engine's trace reports a neck hit as hit group 2 (chest), so it can't
        // tell neck from chest (rage_neck_dmg.txt): the client capsules decide (GroupOk).
        int aim = AimGroup(p.hitbox);
        if (dmg > 0.f && aim == 8 && !g_dbgAnyGroup) {
            int fg = 0;
            if (!GroupOk(pawn, eye, p, fg)) return false;
        } else if (dmg > 0.f && hg != 0 && !LineGroupOk(aim, hg) && !g_dbgAnyGroup) {
            InterlockedIncrement(&g_groupRejects);
            return false;
        }
        return dmg > 0.f && dmg >= NeedDamage(pawn);
    }

    // budget: trace units for the pass (kTraceBudget, or kReadyBudget, see OnCreateMove).
    inline Result Scan(uintptr_t local, const Vector3& eye, const Vector3& view, int& traces, int& reused,
                       int budget = kTraceBudget, int* candOut = nullptr) {
        PROFILE_ZONE_PER("rage scan", "game", DecideZone());
        Result r{};
        g_awCalls = 0;
        Cand cands[64];
        int nc = Candidates(local, eye, view, cands);
        if (candOut) *candOut = nc;
        if (!nc) { g_cur = {}; g_sticky = {}; return r; }
        Point pts[kMaxPoints];
        int phases = g_cfg.rage_multipoint ? 2 : 1;
        Cursor c = g_cur;
        if (c.phase >= phases || c.cand >= nc || c.point < 0) c = {};

        // The pass, from the cursor, until a visible point, the budget, or the end of the
        // pass. With autowall, the first hidden point that is shootable through a wall is
        // kept (wallBest) and the pass goes on for a visible one (no more autowall calls).
        // A head / neck point whose line meets another group first is dropped before its
        // trace / autowall call (GroupOk is analytic, on the cached capsules: M5).
        // An autowall call that doesn't fit (kAwPerTick calls made, or not kAwCost units left)
        // doesn't end the pass: the visible points after it are still traced within the
        // budget, and the cursor goes back to the first such wall point (awSkip) for the next
        // tick (L10).
        Result wallBest{};
        bool budgetOut = false;
        Cursor awSkip{ -1, 0, 0 };
        for (;;) {
            const Cand& cd = cands[c.cand];
            int np = BuildPoints(cd.pawn, eye, c.phase == 1, pts, kMaxPoints, g_tick);
            int visAccept = Visibility::MaskTicks(cd.slot, cd.pawn, g_tick, kVisAcceptTicks);
            int visSkip   = Visibility::MaskTicks(cd.slot, cd.pawn, g_tick, kVisSkipTicks);
            for (int k = c.point; k < np; ++k) {
                const Point& p = pts[k];
                int hg = p.group;
                if (!GroupOk(cd.pawn, eye, p, hg)) continue;   // the line meets another group first: no head / neck shot
                int vis = VisReuse(p, visAccept, visSkip);
                if (vis >= 0) ++reused;
                else if (traces >= budget) { c.point = k; budgetOut = true; break; }
                else {
                    vis = TracePoint(local, eye, p, cd.pawn, traces) ? 1 : 0;
                    if (!Trace::Ok()) { g_cur = {}; return r; }
                }
                if (vis) {
                    float dmg = -1.f;
                    if (!VisibleDamageOk(cd.pawn, eye, p, dmg, hg)) continue;
                    r = { true, cd.slot, cd.pawn, p.pos, p.hitbox, p.index, false, dmg, 0 };
                    g_sticky = { cd.slot, cd.pawn, p.hitbox, p.index };
                    g_cur = {};   // next tick starts from the top again: better points come first
                    return r;
                }
                if (!g_awTick || wallBest.found) continue;
                Point wp = WallPoint(cd.pawn, p);
                if (WallSkip(cd.pawn, eye, wp)) continue;
                if (g_awCalls >= kAwPerTick || traces + kAwCost > budget) {
                    if (awSkip.phase < 0) awSkip = { c.phase, c.cand, k };   // this point again next tick
                    continue;                                             // visible points may still follow
                }
                traces += kAwCost;
                float dmg = 0.f; int walls = 0;
                if (WallDamageOk(cd.pawn, eye, wp, dmg, walls))
                    wallBest = { true, cd.slot, cd.pawn, wp.pos, p.hitbox, p.index, true, dmg, walls };
            }
            if (budgetOut) break;
            c.point = 0;
            if (++c.cand >= nc) {
                c.cand = 0;
                if (++c.phase >= phases) { c = {}; break; }   // pass done, nothing visible
            }
        }
        // a wallbang this tick doesn't reset the cursor: the next ticks go on looking for a
        // visible point (and start over once the pass is done). A wall point that got no
        // autowall call comes first in the order, so the cursor goes back to it (L10).
        if (awSkip.phase >= 0) { c = awSkip; budgetOut = true; }
        g_cur = c;

        // Nothing visible this tick (budget out mid-pass, or the rest of the pass hidden):
        // re-check the point used last, if its player is still a candidate (it was the best
        // point then), unless it is this tick's wallbang point anyway.
        if (g_sticky.pawn) {
            Sticky s = g_sticky;
            g_sticky = {};
            bool same = wallBest.found && s.slot == wallBest.slot && s.pawn == wallBest.pawn &&
                        s.hitbox == wallBest.hitbox && s.index == wallBest.index;
            for (int ci = 0; ci < nc && !same; ++ci) {
                if (cands[ci].slot != s.slot || cands[ci].pawn != s.pawn) continue;
                int np = BuildPoints(s.pawn, eye, s.index >= kSurface, pts, kMaxPoints, g_tick);
                for (int k = 0; k < np; ++k) {
                    if (pts[k].hitbox != s.hitbox || pts[k].index != s.index) continue;
                    float dmg = -1.f; int walls = 0, hg = pts[k].group;
                    if (!GroupOk(s.pawn, eye, pts[k], hg)) break;   // the aimed group is not first any more
                    bool vis = TracePoint(local, eye, pts[k], s.pawn, traces);
                    if (!Trace::Ok()) return r;
                    if (vis && VisibleDamageOk(s.pawn, eye, pts[k], dmg, hg)) {
                        r = { true, s.slot, s.pawn, pts[k].pos, pts[k].hitbox, pts[k].index, false, dmg, 0 };
                        g_sticky = s;
                        return r;
                    }
                    Point wp = vis ? pts[k] : WallPoint(s.pawn, pts[k]);
                    if (!vis && g_awTick && !WallSkip(s.pawn, eye, wp)) {
                        traces += kAwCost;
                        if (WallDamageOk(s.pawn, eye, wp, dmg, walls)) {
                            r = { true, s.slot, s.pawn, wp.pos, pts[k].hitbox, pts[k].index, true, dmg, walls };
                            g_sticky = s;
                            return r;
                        }
                    }
                    break;
                }
                break;
            }
        }
        if (wallBest.found) {
            r = wallBest;
            g_sticky = { r.slot, r.pawn, r.hitbox, r.index };
        }
        if (!r.found && !budgetOut) CountReject(RjNoPoint);
        return r;
    }

    // ---- backtrack (features/Records.hpp) ----
    // After the live scan, when it found no visible point (nothing, or only a wallbang) or a
    // visible one below the head: older records of the targets get a look. Per target (the
    // live one first, then by FOV; kBtCands) its oldest usable record and its steadiest
    // (Records::Pick); their capsule centres in hitbox priority order, at most kBtPerRec
    // traces per record and kBtTraces in all. A record point counts when the trace reaches it,
    // or stops on the pawn where the record's body is too (RecordPointVisible: a stop on the
    // live body elsewhere gets a second trace past it), and GroupOk / VisibleDamageOk pass: the
    // server puts the pawn back there for the shot. It wins when the live result had nothing visible, or
    // its hitbox comes before the live one's. The chosen record's capsules then stand in for
    // the pawn's for the rest of the decision (hit chance, seed, BetterPoint, through
    // Skeleton::g_capsOverride) and the press's history entry gets its timing
    // (Records::ApplyShot). Tests: Records::g_dbgForce (dbg.bt_force): any record point wins;
    // Records::g_dbgPeek (dbg.bt_peek): the live result is dropped (only records are shot).
    // Autowall on a record only while the engine's hitbox override shows it (tick poses,
    // Records::Override true): otherwise the engine's bullet would meet the pawn where it is
    // now. Tick poses also bring priority records (the target fired / pitched up, Records::Pick):
    // looked at first, even with the live head visible, and winning a tie with the live point.
    constexpr int kBtTraces = 6, kBtPerRec = 2, kBtCands = 2;
    inline volatile LONG g_btChosen = 0;   // decisions that went to an older record

    // Is a record point visible as the server will see it, with the target put back at the
    // record? Visibility::PointVisible counts a stop on the target pawn as visible, but for a
    // record the pawn the trace meets is the LIVE one: the ray may stop on the live body in
    // front of a wall that hides the record point (the target stepped toward us). So:
    //   the ray reaches the point                         -> visible
    //   it stops on the target at H, inside / on a record capsule (the live and record
    //   poses overlap there: the bullet meets the record body at H too)  -> visible
    //   it stops on the target elsewhere                  -> one more trace H -> point with the
    //     target skipped (so the live body is out of the way): visible when that is clear
    //   anything else (world, another player)             -> hidden
    // traces: +1 per trace. g_btLiveStops / g_btLiveBlocked count the second case's outcome.
    constexpr float kBtOverlap = 1.f;      // units outside a record capsule that still count as on it
    inline volatile LONG g_btLiveStops = 0, g_btLiveBlocked = 0;
    inline bool RecordPointVisible(uintptr_t local, const Vector3& eye, const Vector3& p, uintptr_t pawn,
                                   const Records::Record& rec, int& traces) {
        if (!Trace::Ok()) return false;
        uintptr_t hit = 0; bool traced = false;
        ++traces;
        float frac = Trace::Ray(local, eye, p, Trace::kMaskShot, 3, 0.f, hit, traced);
        if (!traced) return false;
        if (frac >= 0.999f) return true;
        if (!Trace::HasHitEntity() || !hit || hit != pawn) return false;
        Vector3 h = eye + (p - eye) * frac;
        for (int i = 0; i < rec.n; ++i) {
            const Skeleton::Capsule& c = rec.caps[i];
            if (!(c.radius > 0.f)) continue;
            Vector3 d = h - ClosestOnSeg(c.a, c.b, h);
            if (d.Dot(d) <= (c.radius + kBtOverlap) * (c.radius + kBtOverlap)) return true;
        }
        InterlockedIncrement(&g_btLiveStops);
        Vector3 dir = (p - eye).Normalized();
        Vector3 from = h + dir * 0.5f;
        if ((p - from).Dot(dir) <= 0.f) return true;   // the stop is at the point itself
        uintptr_t hit2 = 0; bool traced2 = false;
        ++traces;
        float f2 = Trace::Ray(pawn, from, p, Trace::kMaskShot, 3, 0.f, hit2, traced2);
        bool clear = traced2 && f2 >= 0.999f;
        if (!clear) InterlockedIncrement(&g_btLiveBlocked);
        return clear;
    }
    inline Result BacktrackPick(uintptr_t local, const Vector3& eye, const Vector3& view, const Result& liveIn, int& traces) {
        // tests (dbg.bt_peek): the live pose counts as hidden, as if the target just stepped behind cover
        const Result live = Records::g_dbgPeek ? Result{} : liveIn;
        if (!g_cfg.rage_backtrack || Records::g_liveTick != g_tick) return live;
        bool force = Records::g_dbgForce;   // tests: a record whenever one has a point (oldest first)
        if (!force && live.found && !live.wall && live.hitbox == HbHead && !Records::HasPriority(live.slot)) return live;
        if (!live.found || live.wall) InterlockedIncrement(&Records::g_noLive);
        PROFILE_ZONE_PER("rage backtrack", "game", DecideZone());
        struct Tg { int slot; float fov; };
        Tg ts[64]; int nt = 0;
        for (int i = 1; i <= 64; ++i) {
            const Records::Record* r0 = Records::Count(i) >= 2 ? Records::At(i, 0) : nullptr;
            if (!r0 || r0->tick != g_tick || EntityCache::g_slotPawn[i].load(std::memory_order_relaxed) != r0->pawn) continue;
            if (m_bGunGameImmunity && Read<bool>(r0->pawn + m_bGunGameImmunity)) continue;
            float fov = Aimbot::FOVDist(view, Aimbot::CalcAngle(eye, r0->head));
            if (!InFov(fov)) continue;
            if (live.found && i == live.slot) fov = -1.f;
            Tg k{ i, fov }; int j = nt++ - 1;
            while (j >= 0 && ts[j].fov > k.fov) { ts[j + 1] = ts[j]; --j; }
            ts[j + 1] = k;
        }
        Result best = force ? Result{} : live;
        const Records::Record* bestRec = nullptr;
        int used = 0;
        Point pts[kMaxPoints];
        for (int ti = 0; ti < nt && ti < kBtCands && used < kBtTraces; ++ti) {
            const Records::Record* recs[Records::kPick];
            int nr = Records::Pick(ts[ti].slot, recs);
            for (int k = 0; k < nr && used < kBtTraces; ++k) {
                const Records::Record* rec = recs[k];
                bool engineSees = Records::Override(rec);   // engine traces hit the record (tick poses)
                bool prio = rec->tp && rec->Priority() > 0;
                InterlockedIncrement(&Records::g_evals);
                int np = BuildPoints(rec->pawn, eye, false, pts, kMaxPoints, g_tick);
                for (int j = 0, per = 0; j < np && per < kBtPerRec && used < kBtTraces; ++j) {
                    const Point& p = pts[j];
                    // nothing better left here (a priority record also takes a tie with a live point)
                    if (best.found && !best.wall && (p.hitbox > best.hitbox || (p.hitbox == best.hitbox && (!prio || bestRec)))) break;
                    float dmg = -1.f; int hg = p.group;
                    if (!GroupOk(rec->pawn, eye, p, hg)) continue;   // analytic: before the trace
                    ++per;
                    int t0 = traces;
                    // (RecordPointVisible also with the engine override: a stop on the pawn
                    // counts only on the record's capsules, right whether or not the trace
                    // reads the override)
                    bool vis = RecordPointVisible(local, eye, p.pos, rec->pawn, *rec, traces);
                    used += traces - t0;
                    if (!vis) {
                        if (!Trace::Ok()) { Records::Override(nullptr); return live; }
                        // a wallbang on the record: only with the engine seeing it, and only
                        // where the live result has no visible point
                        if (engineSees && g_awTick && (!best.found || best.wall) && used + kAwCost <= kBtTraces &&
                            g_awCalls < kAwPerTick && !WallSkip(rec->pawn, eye, p)) {
                            int walls = 0;
                            used += kAwCost; traces += kAwCost;
                            InterlockedIncrement(&Records::g_btAw);
                            if (WallDamageOk(rec->pawn, eye, p, dmg, walls) && (!best.found || p.hitbox < best.hitbox)) {
                                InterlockedIncrement(&Records::g_btAwHits);
                                best = { true, ts[ti].slot, rec->pawn, p.pos, p.hitbox, p.index, true, dmg, walls };
                                bestRec = rec;
                                break;
                            }
                        }
                        continue;
                    }
                    if (!VisibleDamageOk(rec->pawn, eye, p, dmg, hg)) continue;
                    best = { true, ts[ti].slot, rec->pawn, p.pos, p.hitbox, p.index, false, dmg, 0 };
                    bestRec = rec;
                    break;
                }
            }
        }
        Records::Override(nullptr);
        InterlockedAdd(&Records::g_btTraces, used);
        if (!bestRec) return live;
        Records::Select(g_tick, best.slot, *bestRec);
        InterlockedIncrement(&g_btChosen);
        return best;
    }

    // ---- per tick state ----
    inline bool    g_pressNow   = false;   // this tick presses attack
    inline float   g_pressWhen  = 0.f;     // ... with its step at this time in the tick (PressWhen)
    inline int     g_engageTick = -1;      // tick a point on g_engageSlot was first found (found -> press, diagnostics)
    inline int     g_engageSlot = 0;
    inline int     g_lastCands  = 0;       // candidates of the last scan (the ready budget: one candidate)
    inline bool    g_pressAtRatio = true;  // tests: false = always at 0 (the old press)
    inline bool    g_pressPrev  = false;   // the last tick did
    inline bool    g_scopeNow   = false;   // this tick presses attack2
    inline bool    g_scopePrev  = false;
    inline int     g_scopeWait  = 0;       // ticks before auto-scope may press again
    inline bool    g_aimNow     = false;   // this tick's command is aimed
    inline Vector3 g_aimAng{};
    // M3: the press was taken back on a later call of its command (a jump appeared there).
    // The button state the game itself had put in the command before our press, to restore.
    inline bool    g_pressCancelled = false;
    inline uint64_t g_preValue = 0, g_preChanged = 0;   // IN_ATTACK bits before our press (decision call)
    inline bool    g_preStep = false;                   // ... and whether the game had a press step of it
    inline volatile LONG g_jumpCancels = 0;             // presses taken back: a jump appeared on a later call
    inline volatile LONG g_stopJumpEnds = 0;            // ground stops ended on a call that added a jump
    // M2: rage key Mouse 1. The player's own held attack (the key itself) is taken out of the
    // command while the ragebot has a target and isn't pressing, so the shot gates (hit chance,
    // seed, teleport / jump / landing holds, auto-stop) decide the shot, not the held button.
    // No target: the player's click goes through (manual fire). Autofire off: untouched.
    inline bool    g_userStrip = false;                 // this tick strips the player's attack
    inline bool    g_dbgMouse1 = false;                 // tests (dbg.rage_mouse1 1): the rage key counts as Mouse 1, held
    inline volatile LONG g_userStrips = 0;              // ticks the player's attack was stripped
    // L1: the full (no early out) hit chance of the last press, for the logs (-1 none)
    inline int     g_hcFull = -1;
    // L6: the seed's tick (client_tick) vs the attack's input history player tick, per press
    inline volatile LONG g_seedTickSame = 0, g_seedTickDiff = 0, g_seedTickUnread = 0;
    inline int     g_seedTickDelta = 0;                 // atkTick - tick of the last press that had both

    inline bool Mouse1Key() { return g_cfg.rage_key == VK_LBUTTON || g_dbgMouse1; }
    inline bool KeyActive() {
        return g_cfg.rage_key == 0 || g_dbgMouse1 || Input::Down(g_cfg.rage_key);
    }

    // Take the player's own IN_ATTACK out of the command (M2): their press steps go, the value
    // bit goes, and the changed bit says what really changed against the last sent command (a
    // release with a step when that one held it, see UserCmd::Cmd::SetHeld). ourPrev: the last
    // command carried our press: an explicit release (as the plain path does), not trusting the
    // game's idea of what was sent.
    inline void StripUserAttack(UserCmd::Cmd& cmd, bool ourPrev) {
        if (!cmd.cmd) return;
        cmd.RemoveSteps(UserCmd::IN_ATTACK);
        if (ourPrev) cmd.Release(UserCmd::IN_ATTACK);
        else         cmd.SetHeld(UserCmd::IN_ATTACK, false);
    }

    inline void Reset() {
        g_tick = -1; g_pressNow = g_pressPrev = g_scopeNow = g_scopePrev = false;
        g_pressWhen = 0.f; g_engageTick = -1; g_engageSlot = 0;
        g_aimNow = false; g_target = 0; g_scopeWait = 0;
        g_cur = {}; g_sticky = {}; g_awTick = false;
        g_lastShotSlot = 0;   // a new engagement: no "last target" from an old one
        g_acc.ok = false; g_mo.ok = false;
        g_walkPrev = g_walkRelease = false;
        g_predTick = -1;
        PlanEnd();
        StopEnd();
        g_pressCancelled = false; g_userStrip = false;
    }

    // The first point failed the hit chance: the centres of the other selected hitboxes on
    // the same target, simulated (at most kFbEval) and traced best first (at most
    // kFbTraces). True with r / ang / bullet switched to the visible one with the highest
    // hit chance >= rage_hitchance (g_hc = its exact %). Visible points only.
    // Its traces count into the tick's (traces, g_traces): at most kFbTraces, and only while
    // the tick has used fewer than budget + kFbTraces (M6), so the worst case per tick stays
    // the scan's + kFbTraces. GroupOk runs before each trace.
    constexpr int kFbEval = 6, kFbTraces = 3;
    inline volatile LONG g_fbTraces = 0, g_fbNoBudget = 0;
    inline bool BetterPoint(uintptr_t local, uintptr_t weapon, const Vector3& eye, const Vector3& punch, bool rcs,
                            Result& r, Vector3& ang, Vector3& bullet, int& traces, int budget) {
        PROFILE_ZONE_PER("rage better", "game", DecideZone());
        float want = g_cfg.rage_hitchance;
        if (!(want > 0.f) || r.wall) return false;
        // moving or outside the apex window every point fails alike: the stop / the window decides
        if (g_acc.ok && g_acc.weapon == weapon && (g_acc.pmove > 0.f || g_acc.pair > 0.01f)) return false;
        Getters gs{};
        if (!ReadGetters(weapon, gs)) return false;
        float spread = gs.spread, inacc = gs.inacc;
        if (inacc > 1.f) inacc = 1.f;
        if (g_acc.ok && g_acc.weapon == weapon) inacc = g_acc.pred;
        Point pts[kMaxPoints];
        int np = BuildPoints(r.pawn, eye, false, pts, kMaxPoints, g_tick);
        struct Cnd { int k; int hc; Vector3 ang; };
        Cnd c[kFbEval]; int nc = 0;
        int hcSave = g_hc;
        for (int k = 0; k < np && nc < kFbEval; ++k) {
            if (pts[k].hitbox == r.hitbox) continue;
            Vector3 a = Aimbot::CalcAngle(eye, pts[k].pos);
            if (rcs) { a.x -= punch.x; a.y -= punch.y; }
            if (!Aimbot::Clamp(a)) continue;
            if (HitChanceWith(weapon, r.pawn, eye, a + punch, spread, inacc, want, true, AimGroup(pts[k].hitbox)))
                c[nc++] = { k, g_hc, a };
        }
        // best first (n <= kFbEval)
        for (int i = 1; i < nc; ++i) { Cnd x = c[i]; int j = i - 1; while (j >= 0 && c[j].hc < x.hc) { c[j + 1] = c[j]; --j; } c[j + 1] = x; }
        int allow = budget + kFbTraces - traces;
        if (allow > kFbTraces) allow = kFbTraces;
        if (nc > 0 && allow <= 0) InterlockedIncrement(&g_fbNoBudget);
        int used = 0;
        // a backtrack record chosen for this target: its points as RecordPointVisible sees them
        const Records::Sel& sel = Records::g_sel;
        bool onRec = sel.active && sel.tick == g_tick && sel.rec.pawn == r.pawn;
        for (int i = 0; i < nc && used < allow; ++i) {
            const Point& p = pts[c[i].k];
            float dmg = -1.f;
            int hg = p.group;
            if (!GroupOk(r.pawn, eye, p, hg)) continue;
            int t0 = traces;
            bool vis = onRec ? RecordPointVisible(local, eye, p.pos, r.pawn, sel.rec, traces)
                             : TracePoint(local, eye, p, r.pawn, traces);
            used += traces - t0;
            InterlockedAdd(&g_fbTraces, traces - t0);
            if (!vis) continue;
            if (!VisibleDamageOk(r.pawn, eye, p, dmg, hg)) continue;
            r.point = p.pos; r.hitbox = p.hitbox; r.index = p.index; r.dmg = dmg; r.wall = false; r.walls = 0;
            g_hcGroup = AimGroup(r.hitbox);
            ang = c[i].ang; bullet = ang + punch;
            g_hc = c[i].hc;
            return true;
        }
        g_hc = hcSave;
        return false;
    }

    // IN_ATTACK pressed with its step at `when` (PressWhen): the step goes in first (sorted by
    // time), then Press adds the value / changed bits and the shot's history entry and finds
    // that step (deduplicated). when = 0: just Press.
    inline void PressAttack(UserCmd::Cmd& cmd, float when) {
        if (when > 0.f) cmd.AddStep(UserCmd::IN_ATTACK, true, when, UserCmd::StepDedupe | UserCmd::StepOntoFree | UserCmd::StepRetime);
        cmd.Press(UserCmd::IN_ATTACK);
    }

    // What an off ragebot still has to let go, on every call of one tick.
    struct OffRel { int tick; bool attack, attack2; };
    inline OffRel        g_offRel{ -1, false, false };
    inline int           g_keptTick = -1;
    inline volatile LONG g_keptPresses = 0;   // presses kept on their command though the ragebot went off on that tick

    // The command aimed at g_aimAng through the silent path (base + input history angles,
    // mouse deltas stripped, movement rotated back). True if it was written.
    inline bool AimCmd(TickContext& ctx) {
        Vector3 real;
        if (!ctx.cmd.SetViewAngles(g_aimAng.x, g_aimAng.y, UserCmd::ViewHistory | UserCmd::ViewStrip, &real)) return false;
        ctx.cmd.FixMovement(real.y, g_aimAng.y);
        AntiAim::SaveFake(ctx.view.x, ctx.view.y, g_aimAng.x, g_aimAng.y);
        g_aimNow = true;
        return true;
    }

    // Off, dead or no pawn: let go of what we hold, then Reset.
    // A press made on this very tick (an earlier CreateMove call of this command) is kept
    // and let go on the next tick, like the on path does (g_pressPrev). Releasing it here
    // took the press back: press and release on the one command, the shot never fired
    // (tests: turned off right after the last press, ~half of those presses were "nofire").
    // The release then goes onto every call of the next tick (g_offRel). Returns true when
    // the command was aimed (a kept press keeps its aim too).
    inline bool ReleaseAndReset(TickContext& ctx) {
        UserCmd::Cmd& cmd = ctx.cmd;
        int tick = ctx.tick;
        bool keepPress = g_pressNow && tick >= 0 && g_tick == tick;
        bool keepScope = g_scopeNow && tick >= 0 && g_tick == tick;
        if (keepPress || keepScope) {
            bool aimed = false;
            if (cmd.cmd) {
                if (keepPress) { PressAttack(cmd, g_pressWhen); Records::ApplyShot(cmd, tick); }
                if (keepScope) cmd.Press(UserCmd::IN_ATTACK2);
                if (keepPress && g_target && ctx.pawn && ctx.alive) aimed = AimCmd(ctx);
            }
            if (g_keptTick != tick) { g_keptTick = tick; InterlockedIncrement(&g_keptPresses); }
            return aimed;   // no Reset yet: the next tick lets go
        }
        // a press of ours must still be let go, or the server keeps "holding" attack
        if ((g_pressNow || g_scopeNow) && tick >= 0) g_offRel = { tick, g_pressNow, g_scopeNow };
        if (g_offRel.tick != tick) g_offRel = { -1, false, false };
        if (g_offRel.tick >= 0 && cmd.cmd) {
            if (g_offRel.attack)  cmd.Release(UserCmd::IN_ATTACK);
            if (g_offRel.attack2) cmd.Release(UserCmd::IN_ATTACK2);
        } else if ((g_pressNow || g_scopeNow) && cmd.cmd) {   // tick unreadable: as before
            if (g_pressNow) cmd.Release(UserCmd::IN_ATTACK);
            if (g_scopeNow) cmd.Release(UserCmd::IN_ATTACK2);
        }
        // walk (IN_SPEED) of ours too, unless the player holds it
        if (g_walkNow && cmd.cmd && !(cmd.Buttons() & UserCmd::IN_SPEED)) SetWalk(cmd, false);
        Reset();
        return false;
    }

    // ---- decision cost (tests and the profile line) ----
    // QPC time of each tick's decision (the new-tick branch), summed since the tests' reset.
    inline int64_t       g_decQpc = 0, g_decMaxQpc = 0;
    inline volatile LONG g_decN = 0;

    // The punch the bullet of a press in this command gets: at the attack's input history time
    // (UserCmd AttackTime -> AimPunch::At, what the shot itself evaluates), else at the tick's
    // start (AimPunch::Get: measured up to 0.33 deg off in AK sprays, T33).
    inline bool ShotPunch(UserCmd::Cmd& cmd, uintptr_t local, Vector3& punch) {
        int t = 0; float f = 0.f;
        if (AimPunch::AtOk() && cmd.AttackTime(t, f) && AimPunch::At(local, t, f, punch)) return true;
        return AimPunch::Get(local, punch);
    }

    // M3: take this tick's press back (a later call of its command added a jump). Our steps go
    // and the attack bits go back to what the game had put there on the decision call (the
    // player's own click stays, unless strip: the Mouse 1 rage key with a target, M2). The
    // press stays counted in g_shotSeq (the logs saw it; it shows as a no-fire there), and
    // g_shots / g_jumpCancels say what happened.
    inline void CancelPress(UserCmd::Cmd& cmd, bool strip) {
        g_pressNow = false; g_pressCancelled = true;
        InterlockedDecrement(&g_shots);
        if (InterlockedIncrement(&g_jumpCancels) <= 5)
            Log::Info("[ragebot] press taken back on tick %d: a later call of the command added a jump", g_tick);
        if (!cmd.cmd) return;
        cmd.RemoveSteps(UserCmd::IN_ATTACK);
        bool v = g_preValue != 0, c = g_preChanged != 0;
        cmd.SetButtonBits(UserCmd::IN_ATTACK, v, c);
        if (c) cmd.AddStep(UserCmd::IN_ATTACK, v, 0.f, UserCmd::StepDedupe | UserCmd::StepOntoFree);   // the game's own change
        else if (g_preStep) cmd.AddStep(UserCmd::IN_ATTACK, true, 0.f, UserCmd::StepDedupe | UserCmd::StepOntoFree);
        g_userStrip = strip;
    }

    // Called from hkCreateMove after the original, before anti-aim. Returns true if the
    // command was aimed (silently): the caller then skips the key sync like for silent aim.
    inline bool OnCreateMove(TickContext& ctx) {
        UserCmd::Cmd& cmd = ctx.cmd;
        Records::CheckEpoch();   // a new map: records and the shot ring start empty
        SelfTpTrack(ctx);   // the local player teleported: wait for the movement to settle
        TpTrack(ctx.tick);  // a target teleported / appeared: per-target hold
        if (!g_cfg.rage_enabled || !ctx.active || AntiAim::g_stop || !cmd.Ok()) return ReleaseAndReset(ctx);
        uintptr_t local = ctx.pawn;
        if (!local || !ctx.alive) return ReleaseAndReset(ctx);
        // tick unreadable: no decision can be keyed to it, and replaying the last one would
        // press on every such command without any gate (L13): let go instead
        if (ctx.tick < 0) return ReleaseAndReset(ctx);

        int tick = ctx.tick;
        bool userAttack = false;
        if (tick != g_tick) {
            // ---- new tick: decide ----
            Profile::Scope zDecide(DecideZone());
            int64_t q0 = Profile::Now();
            g_tick = tick;
            Records::Tick(ctx, g_cfg.rage_backtrack || g_cfg.rage_tickpose, g_cfg.rage_team_check);   // records of this tick (backtrack / tick poses)
            g_pressPrev = g_pressNow; g_scopePrev = g_scopeNow;
            // turned off with a press held and back on within its release tick: let go here
            if (g_offRel.tick == tick) { g_pressPrev |= g_offRel.attack; g_scopePrev |= g_offRel.attack2; }
            g_offRel = { -1, false, false };
            g_pressNow = g_scopeNow = g_aimNow = false;
            g_pressCancelled = false; g_userStrip = false;
            g_pressWhen = 0.f;
            if (g_scopeWait > 0) --g_scopeWait;
            g_target = 0;
            g_acc.ok = false;
            g_walkPrev = g_walkNow; g_walkNow = false;
            bool userWalk = (cmd.Buttons() & UserCmd::IN_SPEED) != 0;   // the player's own (before our edits)
            g_preValue = cmd.Buttons() & UserCmd::IN_ATTACK;              // the game's attack state (before our edits)
            g_preChanged = cmd.ChangedMask() & UserCmd::IN_ATTACK;
            g_preStep = cmd.HasStep(UserCmd::IN_ATTACK, true);
            SnapBegin();      // one spread getter read for the whole decision
            MoveVarsTick();   // the server's movement cvars

            uintptr_t weapon = ctx.weapon;
            int def = ctx.weaponDef;
            bool stopOn = g_cfg.rage_autostop != StopOff && !g_stopFail;
            bool eligible = false, stopWanted = false, shot = false;
            if (KeyActive() && RageGunDef(def) && Trace::Ok()) {
                eligible = true;
                if (stopOn) StopPre(ctx);
                MotionPre(ctx);
                const Vector3& eye  = ctx.eye;
                const Vector3& view = ctx.view;
                int traces = 0, reused = 0;
                // autowall + minimum damage this tick (off, broken or weapon unreadable: visible-only)
                g_awTick = g_cfg.rage_autowall && Autowall::Ok() && Autowall::Begin(local, weapon);
                FloorBegin(local, weapon, def);
                // a tick the weapon can fire with one candidate gets a bigger budget: the shot
                // is now or never for this tick, and there's nobody else to spend it on
                bool readyNow = g_cfg.rage_autofire && CanFire(ctx.controller, weapon);
                int budget = (readyNow && g_lastCands == 1) ? kReadyBudget : kTraceBudget;
                int nCands = 0;
                Result r = Scan(local, eye, view, traces, reused, budget, &nCands);
                r = BacktrackPick(local, eye, view, r, traces);   // an older record of a target instead (backtrack)
                if (r.found) Records::SelectLive(g_tick, r.slot);  // tick poses: the live target's own tick record (its timing)
                g_lastCands = nCands;
                InterlockedIncrement(&g_scans);
                g_traces = traces; g_reused = reused;
                if (traces > g_maxTraces) g_maxTraces = traces;
                bool found = false, rcs = false;
                Vector3 ang{}, punch{};
                g_hcGroup = AimGroup(r.hitbox);   // the hit chance of a head / neck point counts its group-first samples only
                if (r.found) {
                    ang = Aimbot::CalcAngle(eye, r.point);
                    // recoil: the bullet goes along the sent angles + the punch at the shot's time
                    bool havePunch = ShotPunch(cmd, local, punch);
                    punch.z = 0.f;
                    g_punch = punch;
                    rcs = g_cfg.rage_rcs && havePunch;
                    if (rcs) { ang.x -= punch.x; ang.y -= punch.y; }
                    found = Aimbot::Clamp(ang);
                }
                // this tick's movement (ground stop / air stop / slow walk / the player's keys),
                // then the shot tick's accuracy from the speed it leaves
                float vmax = 0.f;
                bool haveV = !g_stopFail && MaxSpeed(weapon, vmax);
                bool stopRun = stopOn && g_stopCan && g_stopLeft > 0;
                bool airWanted = found && stopOn && haveV && !stopRun &&
                                 AirStopWanted(ctx, weapon, r.pawn, eye, ang + punch, vmax);
                // after a teleport: settled once last tick's predicted speed came true (kPredTrust)
                if (g_selfTpTick >= 0 && g_selfTpTick < tick && g_predTick == tick - 1 && g_mo.ok &&
                    fabsf(g_predSpeed - g_mo.speed) <= kPredTrust)
                    g_selfTpTick = -1;
                bool selfSettled = g_selfTpTick < 0;
                float pspeed = PlanMove(ctx, found, airWanted, stopRun, haveV ? vmax : 0.f);
                g_predSpeed = pspeed; g_predTick = haveV && g_mo.ok ? tick : -1;
                if (found) PredictAcc(ctx, weapon, pspeed, g_walkNow);
                if (!found) g_engageTick = -1;
                else if (g_engageTick < 0 || g_engageSlot != r.slot) { g_engageTick = tick; g_engageSlot = r.slot; }
                if (found) {
                    g_target = r.slot; g_hitbox = r.hitbox; g_point = r.index;
                    g_dmg = r.dmg; g_wall = r.wall;
                    g_aimPoint = r.point; g_aimWhen = GetTickCount64();
                    g_aimAng = ang;
                    bool scoped = !m_bIsScoped || Read<bool>(local + m_bIsScoped);
                    bool canFire = CanFire(ctx.controller, weapon);
                    // auto-scope only once the weapon can fire: a bolt sniper is unscoped for its
                    // whole cooldown and the game scopes it back in at the ready tick, so a press
                    // before that does nothing and would keep the early stop below from running
                    if (g_cfg.rage_autoscope && IsSniperDef(def) && !scoped && canFire) {
                        if (!g_scopeWait && !g_scopePrev) {
                            g_scopeNow = true; g_scopeWait = 24;
                            InterlockedIncrement(&g_scopes);
                        }
                    } else if (g_cfg.rage_autofire && !g_pressPrev && canFire) {
                        Vector3 bullet = ang + punch;   // where the bullet really goes (before spread)
                        if (g_mo.jump || (!g_mo.ground && (Landing(local) || LandingSoon(local)))) {
                            // takeoff (vz ~296 on the shot tick) or landing (+ Land x fall speed): never
                            if (!g_mo.jump && !Landing(local)) InterlockedIncrement(&g_landHeld);
                            InterlockedIncrement(&g_tickHeld);
                        } else if (!selfSettled) {
                            // we just teleported, the movement not yet as predicted: wait
                            InterlockedIncrement(&g_selfTpWaits);
                        } else if (TpHold(r.slot, tick)) {
                            // the target just teleported / appeared: no lag-comp record across it
                            InterlockedIncrement(&g_tpHeld);
                        } else {
                            // exact seed of this tick's bullet (rage_seedhc), else the samples
                            int seedRes = (g_cfg.rage_seedhc && g_cfg.rage_hitchance > 0.f && !r.wall)
                                        ? SeedHitChance(weapon, r.pawn, eye, ang, punch, tick) : -1;
                            bool hcOk = seedRes >= 0 ? seedRes == 1 : HitChanceOk(weapon, r.pawn, eye, bullet, false, g_hcGroup);
                            bool fallback = false;
                            if (!hcOk && seedRes < 0 && BetterPoint(local, weapon, eye, punch, rcs, r, ang, bullet, traces, budget)) {
                                // another selected hitbox passes: aim there instead of holding
                                hcOk = fallback = true;
                                g_hitbox = r.hitbox; g_point = r.index; g_dmg = r.dmg; g_wall = false;
                                g_aimPoint = r.point; g_aimAng = ang;
                                InterlockedIncrement(&g_fallbacks);
                            }
                            // in the air with the hit chance off, or while the air stop brakes for
                            // the apex window: wait for the window (air term 0) under the line, even
                            // when the hit chance would pass a tick early
                            bool planAir = g_plan == PlanAirStop && g_acc.airNext;
                            bool airHold = hcOk && stopOn && !g_mo.ground && g_acc.ok &&
                                           (!(g_cfg.rage_hitchance > 0.f) || planAir) &&
                                           (!g_acc.window || g_acc.pmove > 0.f);
                            // the ground stop's keys on this press tick: when the command can't
                            // carry them (StopKeysFit), the speed left is the one of the keys it
                            // can send; over the line (or unknown) the press waits a tick
                            bool keysOver = false;
                            if (hcOk && stopRun && haveV && !airHold) {
                                float ps = pspeed;
                                if (!StopKeysFit(ctx, g_aimAng.y, g_mo.ok ? g_mo.speed : g_speed2D, vmax, ps) || ps >= kAccurate * vmax - kPredMargin) keysOver = true;
                                else if (ps != pspeed) {
                                    pspeed = g_predSpeed = ps;
                                    if (g_acc.ok) g_acc.pspeed = ps;
                                }
                            }
                            if (airHold) {
                                InterlockedIncrement(&g_airHeld);
                            } else if (hcOk && stopOn && StopAbove(weapon)) {
                                // the hit chance passes (or is off), but above the accuracy line:
                                // stop first, press on a later tick once under it
                                stopWanted = true;
                            } else if (keysOver) {
                                InterlockedIncrement(&g_keysHeld);
                                stopWanted = true;
                            } else if (hcOk) {
                                g_pressNow = true;
                                float ratio = -1.f;
                                g_pressWhen = PressWhen(ctx.controller, weapon, &ratio);
                                if (!g_pressAtRatio) g_pressWhen = 0.f;
                                shot = true;
                                g_lastShotSlot = r.slot;
                                InterlockedIncrement(&g_shots);
                                // logging only: the full-sample hit chance (BetterPoint's is full already)
                                g_hcFull = g_hc;
                                if (!fallback) {
                                    int hcSave = g_hc; float spSave = g_hcSpread, inSave = g_hcInacc;
                                    g_hc = -1;
                                    HitChanceOk(weapon, r.pawn, eye, bullet, true, g_hcGroup);
                                    g_hcFull = g_hc;
                                    g_hc = hcSave; g_hcSpread = spSave; g_hcInacc = inSave;
                                }
                                // L6: the seed is computed with client_tick; the shot's own time is the
                                // attack entry's player tick. Counted per press to settle which is right.
                                int atkTick = -1; float atkFrac = 0.f;
                                if (cmd.AttackTime(atkTick, atkFrac)) {
                                    g_seedTickDelta = atkTick - tick;
                                    if (atkTick == tick) InterlockedIncrement(&g_seedTickSame);
                                    else if (InterlockedIncrement(&g_seedTickDiff) <= 5)
                                        Log::Info("[ragebot] seed tick: client_tick %d, attack player_tick %d (%+d)%s", tick, atkTick,
                                                  atkTick - tick, seedRes >= 0 ? ", this press was decided by the seed" : "");
                                } else { atkTick = -1; InterlockedIncrement(&g_seedTickUnread); }
                                bool pred = g_acc.ok && g_acc.weapon == weapon;
                                g_shot = { tick, def, r.slot, r.pawn, r.hitbox, r.index, eye, r.point, ang, punch,
                                           rcs, g_hc, g_hcSpread, g_hcInacc, r.wall, r.dmg, r.walls,
                                           pred, pred && g_acc.airNext, g_mo.vel.z, pred ? g_acc.pvz : 0.f,
                                           pred ? g_acc.pmove : 0.f, pred ? g_acc.pair : 0.f, pspeed, fallback,
                                           seedRes >= 0 ? g_seedLast : 0, seedRes >= 0,
                                           ReadyIn(ctx.controller, weapon), ratio, g_pressWhen,
                                           m_iClip1 ? Read<int32_t>(weapon + m_iClip1) : -1,
                                           m_bInReload ? (int)Read<bool>(weapon + m_bInReload) : -1,
                                           g_engageTick, g_hcFull, atkTick };
                                InterlockedIncrement(&g_shotSeq);
                                Records::NoteShot(g_shotSeq, tick, r.slot);
                            } else {
                                InterlockedIncrement(&g_hcHeld);
                                // hook point: held back by the hit chance; stop if running is why
                                if (stopOn) stopWanted = StopWanted(weapon, r.pawn, eye, bullet, true);
                            }
                        }
                    } else if (stopOn && g_cfg.rage_autofire && FireSoon(ctx.controller, weapon)) {
                        // can't fire yet but will within kStopEarly ticks: stop in time for it
                        stopWanted = StopWanted(weapon, r.pawn, eye, ang + punch, false, true);
                    }
                }
                g_traces = traces;   // BetterPoint's included (M6)
                if (traces > g_maxTraces) g_maxTraces = traces;
                // M2: Mouse 1 is the rage key and there is a target: the player's held attack is
                // not the trigger, the ragebot is (its own press this tick, or none)
                g_userStrip = found && g_cfg.rage_autofire && Mouse1Key() && !g_pressNow;
                if (g_userStrip && (g_preValue || g_preStep)) InterlockedIncrement(&g_userStrips);
            } else {
                PlanEnd();
            }
            if (stopOn || g_stopNow) StopDecide(ctx, eligible, stopWanted, shot);
            if (g_stopNow) g_walkNow = false;   // walk would slow the counter-strafe
            g_walkRelease = g_walkPrev && !g_walkNow && !userWalk;
            Records::EndDecide();   // the record's capsules no longer stand in for the pawn's
            SnapEnd();
            int64_t dq = Profile::Now() - q0;
            g_decQpc += dq; InterlockedIncrement(&g_decN);
            if (dq > g_decMaxQpc) g_decMaxQpc = dq;
        }

        // ---- every call on this command: apply the decision ----
        // M3: the decision saw no jump on this command, but a later call of it can carry one
        // (the player's space in a later frame, or bhop: Movement runs before us on every
        // call). Attack + jump in one command fires at takeoff inaccuracy, and the ground
        // stop's keys were planned for a tick on the ground: the press is taken back and the
        // stop ends there.
        if ((g_pressNow || g_stopNow) && JumpPressed(cmd)) {
            if (g_stopNow) { StopEnd(); InterlockedIncrement(&g_stopJumpEnds); }
            if (g_pressNow) CancelPress(cmd, g_target != 0 && g_cfg.rage_autofire && Mouse1Key());
        }
        // auto-stop first: the movement keys, before the aim's movement fix rotates them
        if (g_stopNow) StopApply(ctx);
        else PlanApply(ctx);   // air stop / slow walk
        if (g_walkNow)          SetWalk(cmd, true);
        else if (g_walkRelease) SetWalk(cmd, false);
        // (press / release: value, changed and a step at when = 0, deduplicated, onto a
        // button-less step when no spare object is left: UserCmd::Cmd::Button)
        if (g_scopeNow)                   cmd.Press(UserCmd::IN_ATTACK2);
        else if (g_scopePrev)             cmd.Release(UserCmd::IN_ATTACK2);
        if (g_pressNow) {                 PressAttack(cmd, g_pressWhen); Records::ApplyShot(cmd, tick); }
        else if (g_userStrip) {
            // Mouse 1 rage key with a target: the player's attack out (this also lets go of last
            // tick's press of ours, a release against the sent state)
            StripUserAttack(cmd, g_pressPrev);
        } else if (g_pressPrev) {
            // let go, unless the player holds attack themselves
            if (!Input::Down(VK_LBUTTON)) cmd.Release(UserCmd::IN_ATTACK);
        }
        // aim every shot: ours, or the player's own click while a target is found
        userAttack = cmd.Presses(UserCmd::IN_ATTACK);
        bool aim = g_target != 0 && (g_pressNow || userAttack);
        if (aim) AimCmd(ctx);
        return aim && g_aimNow;
    }

    // Debug draw: the last aim point, for half a second (debug builds, render thread).
    template<typename W2SFn>
    inline void DrawDebug(W2SFn&& project, ImDrawList* dl) {
#if SDK_DEBUG_CONSOLE
        if (!g_cfg.rage_enabled || !g_aimWhen || GetTickCount64() - g_aimWhen > 500) return;
        Vector2 s;
        if (!project(g_aimPoint, s)) return;
        dl->AddCircleFilled({ s.x, s.y }, 3.5f, IM_COL32(255, 60, 200, 255));
        dl->AddCircle({ s.x, s.y }, 6.f, IM_COL32(0, 0, 0, 200), 16, 1.5f);
#else
        (void)project; (void)dl;
#endif
    }
}
