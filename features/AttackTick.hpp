#pragma once
#include <Windows.h>
#include <cstdint>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../engine/UserCmd.hpp"
#include "../engine/TickContext.hpp"
#include "EntityList.hpp"
#include "AntiAim.hpp"
#include "Ragebot.hpp"          // weapon fields (next attack tick, clip, reload, tick base), FindField, IsGunDef

// Does the command's attack / attack2 / use act on THIS tick (a shot, a knife hit, a grenade
// throw, a plant / defuse / use)? Anti-aim steps aside only on such ticks (the real view angles go
// out, so the shot lands where the player aims), and the auto-strafer yields on them (its subtick
// yaw steps stay out of a shot tick). hkCreateMove asks once per call, after the ragebot and the
// tests' keys, before anti-aim.
//
// Before (bug report "holding M1 or M2 disables anti-aim and the strafer"): AntiAim::Run and
// Movement::Strafe both checked UserCmd::Cmd::Presses(IN_ATTACK | IN_ATTACK2), true for as long as
// the button is HELD (the end-of-tick button value). So anti-aim was off and the strafer skipped
// every tick M1 or M2 was down: an AWP bolt cycling, an empty clip, a pistol that only fires per
// click, M2 held for the scope / a silencer / burst toggle.
//
// Now, per weapon:
//   guns:     attack acts when a shot can go out: ammo, not reloading, the next primary attack tick
//             reached (within kReadyMargin ticks: the tick base read here may be a tick behind the
//             command), and not a semi-automatic gun held over from a shot (m_iShotsFired > 0, attack
//             held on the last sent command, no new press step: the game needs a new click); a
//             burst still running (m_iBurstShotsRemaining > 0) acts like a held full-auto.
//             attack2 never acts (scope, zoom, silencer, burst toggle), but the R8's alt fire.
//   R8:       attack or attack2 with ammo and a next attack tick (primary or secondary) reached.
//   knives:   attack: the next primary attack tick reached; attack2 (stab): the next secondary one.
//   grenades: anti-aim is off anyway while one is out (AntiAim::LocalCanAA); for the strafer the
//             throw acts: the tick the held attack / attack2 is let go and kThrowTicks after it
//             (the throw leaves a few ticks after the release), not while the pin is held.
//   C4:       attack held (planting), as before.
//   anything else / no weapon / unreadable: attack and attack2 act while pressed, as before.
//   use:      while pressed (defuse, plant site use, doors: the real view picks the target).
// Unknown schema fields count as "ready" (acts), the safe side.
namespace AttackTick {

    enum Why : int { None = 0, Shot, Knife, AltFire, Throw, Plant, Use, Other, WhyCount };
    // anti-aim's debug line for each (AntiAim::SetWhy)
    inline const char* kWhyNames[WhyCount] = { "active", "inactive: shot this tick", "inactive: knife hit this tick",
        "inactive: alt fire this tick", "inactive: grenade throw", "inactive: planting", "inactive: use pressed",
        "inactive: attack pressed (other item)" };

    constexpr int kReadyMargin = 1;   // ticks before the next attack tick that already count as ready
    constexpr int kThrowTicks  = 8;   // grenade: ticks after the release that count as the throw
    constexpr int kC4Def = 49;

    // optional fields (0 = not in the schema: that check is skipped)
    inline uintptr_t m_nNextSecondaryAttackTick = 0;   // C_BasePlayerWeapon, GameTick_t
    inline uintptr_t m_iShotsFired             = 0;   // C_CSPlayerPawn, int32
    inline uintptr_t m_iBurstShotsRemaining    = 0;   // C_CSWeaponBaseGun, int32
    inline bool      g_resolved = false;

    inline void Resolve() {
        if (g_resolved) return;
        g_resolved = true;
        static const char* wpn[]  = { "C_BasePlayerWeapon" };
        static const char* pawn[] = { "C_CSPlayerPawn", "C_CSPlayerPawnBase" };
        static const char* gun[]  = { "C_CSWeaponBaseGun", "C_CSWeaponBase" };
        m_nNextSecondaryAttackTick = Ragebot::FindField(wpn, 1, "m_nNextSecondaryAttackTick");
        m_iShotsFired              = Ragebot::FindField(pawn, 2, "m_iShotsFired");
        m_iBurstShotsRemaining     = Ragebot::FindField(gun, 2, "m_iBurstShotsRemaining");
    }

    inline bool IsKnifeDef(int d) { return d == 42 || d == 59 || d >= 500; }
    // full-auto guns (holding attack fires again); the rest of IsGunDef fire once per click
    inline bool FullAutoDef(int d) {
        switch (d) {
            case 7: case 8: case 10: case 13: case 14: case 16: case 17: case 19: case 23: case 24:
            case 25: case 26: case 28: case 33: case 34: case 39: case 60: case 63:
                return true;
            default:
                return false;
        }
    }

    // Next attack tick (field) - tick base <= kReadyMargin. Unreadable: ready.
    inline bool ReadyBy(uintptr_t ctrl, uintptr_t weapon, uintptr_t field) {
        if (!field || !Ragebot::m_nTickBase || !ctrl || !weapon) return true;
        int next = Read<int32_t>(weapon + field);
        int base = (int)Read<uint32_t>(ctrl + Ragebot::m_nTickBase);
        return next - base <= kReadyMargin;
    }
    inline bool Loaded(uintptr_t weapon) {
        if (Ragebot::m_iClip1 && Read<int32_t>(weapon + Ragebot::m_iClip1) <= 0) return false;
        if (Ragebot::m_bInReload && Read<bool>(weapon + Ragebot::m_bInReload)) return false;
        return true;
    }

    // grenade release tracking (per weapon)
    inline uintptr_t g_grenWeapon = 0;
    inline int       g_grenHeldTick = -1000000;

    // The reason the command's buttons act this tick, None when they don't.
    inline int Acts(const TickContext& ctx) {
        const UserCmd::Cmd& cmd = ctx.cmd;
        if (!cmd.Ok()) return None;
        Resolve();
        if (cmd.Presses(UserCmd::IN_USE)) return Use;
        bool a1 = cmd.Presses(UserCmd::IN_ATTACK), a2 = cmd.Presses(UserCmd::IN_ATTACK2);
        int def = ctx.weaponDef;
        uintptr_t w = ctx.weapon;

        if (IsGrenadeDef(def)) {
            if (w != g_grenWeapon) { g_grenWeapon = w; g_grenHeldTick = -1000000; }
            if (a1 || a2) { if (ctx.tick >= 0) g_grenHeldTick = ctx.tick; return None; }   // pin held
            int d = ctx.tick - g_grenHeldTick;
            return (ctx.tick >= 0 && d >= 1 && d <= kThrowTicks) ? Throw : None;
        }
        if (!a1 && !a2) return None;
        if (!w || def < 0) return Other;
        if (IsKnifeDef(def)) {
            if (a1 && ReadyBy(ctx.controller, w, Ragebot::m_nNextPrimaryAttackTick)) return Knife;
            if (a2 && ReadyBy(ctx.controller, w, m_nNextSecondaryAttackTick ? m_nNextSecondaryAttackTick
                                                                            : Ragebot::m_nNextPrimaryAttackTick)) return Knife;
            return None;
        }
        if (def == Ragebot::kRevolverDef) {
            if (!Loaded(w)) return None;
            bool ready = ReadyBy(ctx.controller, w, Ragebot::m_nNextPrimaryAttackTick) ||
                         (m_nNextSecondaryAttackTick && ReadyBy(ctx.controller, w, m_nNextSecondaryAttackTick));
            return ready ? (a2 && !a1 ? AltFire : Shot) : None;
        }
        if (Ragebot::IsGunDef(def) || def == 31 /* zeus */) {
            if (!a1) return None;                       // attack2 alone: scope / zoom / silencer / burst toggle
            if (!Loaded(w)) return None;
            if (!ReadyBy(ctx.controller, w, Ragebot::m_nNextPrimaryAttackTick)) return None;
            bool burst = m_iBurstShotsRemaining && Read<int32_t>(w + m_iBurstShotsRemaining) > 0;
            if (!FullAutoDef(def) && !burst && m_iShotsFired && ctx.pawn) {
                // semi-automatic, attack held over from the last command with a shot already fired:
                // the game waits for a new click
                bool heldBefore = (cmd.ChangedMask() ^ cmd.Buttons()) & UserCmd::IN_ATTACK;
                if (heldBefore && !cmd.HasStep(UserCmd::IN_ATTACK, true) &&
                    Read<int32_t>(ctx.pawn + m_iShotsFired) > 0) return None;
            }
            return Shot;
        }
        if (def == kC4Def) return a1 ? Plant : None;
        return Other;                                   // healthshot, unknown items: as before
    }

    // ---- counters (tests: tests/ScriptCounters.hpp aa_* metrics) ----
    // Per finished tick with anti-aim enabled: whether it went out with anti-aim applied, and why
    // it stepped aside for the buttons. A fire (the active weapon's next primary attack tick moved
    // forward) is checked against the anti-aim state of the ticks around it: g_fireFake counts the
    // fires whose window (the tick the fire was seen and the 2 before) had anti-aim on throughout,
    // a shot that most likely went out at the fake angles.
    inline volatile LONG g_aaTicks = 0, g_aaActiveTicks = 0, g_aaYieldTicks = 0;
    inline volatile LONG g_fires = 0, g_fireFake = 0;
    inline int  g_lastWhy = None;
    inline int  g_tick = -1;
    inline bool g_tickAA = false, g_tickEnabled = false;
    inline int  g_tickWhy = None;
    inline bool g_hist[4] = {};          // anti-aim applied on the last finished ticks ([0] newest)
    inline int  g_fireTick = -1;          // a fire seen on this tick, judged when the tick finishes
    inline uintptr_t g_naWeapon = 0;
    inline int  g_naLast = 0;

    // hkCreateMove, after AntiAim::Run, every call. `why` = Acts() of this call.
    inline void Note(const TickContext& ctx, int why) {
        g_lastWhy = why;
        if (ctx.tick < 0) return;
        if (ctx.tick != g_tick) {
            // the previous tick is finished: its last call's state is what went out
            if (g_tick >= 0 && g_tickEnabled) {
                InterlockedIncrement(&g_aaTicks);
                if (g_tickAA) InterlockedIncrement(&g_aaActiveTicks);
                else if (g_tickWhy != None) InterlockedIncrement(&g_aaYieldTicks);
            }
            g_hist[3] = g_hist[2]; g_hist[2] = g_hist[1]; g_hist[1] = g_hist[0];
            g_hist[0] = g_tick >= 0 && g_tickEnabled && g_tickAA;
            if (g_fireTick >= 0 && g_fireTick == g_tick) {
                // window: the fire's tick (hist[0]) and the 2 before it
                if (g_hist[0] && g_hist[1] && g_hist[2]) InterlockedIncrement(&g_fireFake);
                g_fireTick = -1;
            }
            g_tick = ctx.tick;
            // fired since the last tick?
            uintptr_t w = ctx.weapon;
            int na = (w && Ragebot::m_nNextPrimaryAttackTick) ? Read<int32_t>(w + Ragebot::m_nNextPrimaryAttackTick) : 0;
            if (w && w == g_naWeapon && na > g_naLast && g_cfg.aa_enabled) {
                InterlockedIncrement(&g_fires);
                g_fireTick = ctx.tick;
            }
            g_naWeapon = w; g_naLast = na;
        }
        g_tickEnabled = g_cfg.aa_enabled && ctx.alive;
        g_tickAA  = AntiAim::g_active;
        g_tickWhy = why;
    }
}
