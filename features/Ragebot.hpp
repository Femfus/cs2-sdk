#pragma once
#include <Windows.h>
#include <cmath>
#include <cstring>
#include <imgui.h>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "../interfaces/Schema.hpp"
#include "../input/Input.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Skeleton.hpp"
#include "AntiAim.hpp"          // button bits, RefreshCrc, SaveFake, PressesSeh, CmdTickSeh
#include "Aimbot.hpp"           // CalcAngle, FOVDist, Clamp, WriteCmdSeh, FixMoveSeh
#include "AimPunch.hpp"         // recoil compensation
#include "../engine/Trace.hpp"
#include "../engine/Visibility.hpp"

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
//      only): the surface points (radius x scale, to the sides as seen from the eye, plus
//      the top of the head), again candidate by candidate. Each point is one bullet-mask
//      trace eye -> point, visible when it stops on the target pawn (trace + hit entity).
//      The first visible point wins. See "cost" below for the budget and the shortcuts.
//   3. Shoot: when the weapon can fire this tick (next primary attack tick <= tick base,
//      clip > 0, not reloading) and the hit chance is met, the command presses IN_ATTACK
//      (button value, changed mask, a press step at when = 0) and is aimed through the
//      silent path (base + input history angles, movement fix, SaveFake, CRC). The tick
//      after a press releases (with a release step), so semi-automatic weapons fire again.
//      Snipers press IN_ATTACK2 first when unscoped.
//   Recoil compensation (rage_rcs): the bullet leaves along eye angles + the aim punch
//      (features/AimPunch.hpp, read through the game's own function), so the command is
//      aimed at the point's angle minus the punch, and the hit chance is simulated along
//      the direction the bullet will really take (sent angles + punch) either way.
//
// Cost (ROADMAP Phase 5: 100 us per tick for all of our own work; a trace is ~10 us):
//   - At most kTraceBudget traces per tick for the pass. When the budget runs out, the
//     next tick carries on from the same place (phase, candidate, point), so a long pass
//     is spread over a few ticks instead of costing ~280 us on one. A point is only used
//     on the tick it was traced (or from a recent visibility result, below), never carried
//     over from an earlier tick, so a found point is never stale. The candidate order is
//     rebuilt every tick; if it changed, the resumed pass may skip or repeat a few points
//     until it wraps around, which only delays a find by a tick or two.
//   - Centres of every candidate come before any surface point: a centre is the surest
//     hit, and a player with no visible centre rarely shows a usable edge either.
//   - The visibility check (engine/Visibility.hpp) already traces one centre per body part
//     (the thickest capsule: head_0, spine_1, pelvis, leg_upper, arm_upper), in the order
//     head, chest, stomach, legs, arms, stopping at the first visible one. Those exact
//     centres are not traced again when its result is fresh: a part it saw visible at most
//     kVisAcceptMs ago counts as visible (one or two ticks: the clock moves in ~16 ms
//     steps), and parts it saw hidden at most kVisSkipMs ago are skipped (the player's
//     other capsules are still traced). Trade-off: the player may have
//     moved since (~8 units in 32 ms at full run speed): a just-uncovered centre waits up
//     to kVisSkipMs, a just-covered one can draw one shot into the cover. Other capsules
//     and the surface points are always traced on the spot.
//   - The point that was used last (sticky) is re-traced once when the pass has not found
//     anything this tick (budget out mid-pass), so a target that stays in view is shot
//     every tick for 1 trace while the pass keeps looking for better points.
//   Typical: enemy in the open, 0-1 trace; one hidden enemy plus one partly visible,
//   2-7 (budget + sticky); worst case kTraceBudget + 1 = 7 traces (~70 us) per tick.
//   Hit chance adds no traces: up to kHcSamples ray-capsule tests against the capsules
//   near the aim line, only on ticks the weapon can fire (estimated 5-30 us).
//
// Hook points: PointDamageOk (autowall / minimum damage, not written yet) and
// HitChanceOk (spread simulation against the target's hitbox capsules, below).
namespace Ragebot {

    // ---- options (menu order) ----
    enum Select : int { SelFov = 0, SelDistance, SelHealth, SelCycle, SelCount };
    inline const char* kSelectNames = "FOV\0Distance\0Health\0Cycle\0";

    enum Hitbox : int { HbHead = 0, HbNeck, HbChest, HbStomach, HbPelvis, HbArms, HbLegs, HbCount };
    inline const char* kHitboxNames[HbCount] = { "Head", "Neck", "Chest", "Stomach", "Pelvis", "Arms", "Legs" };
    constexpr int kAllHitboxes = (1 << HbCount) - 1;

    // activation key choices: 0 = always while enabled
    inline const int   kKeyCodes[] = { 0, VK_XBUTTON1, VK_XBUTTON2, VK_SHIFT, VK_MENU, VK_LBUTTON };
    inline const char* kKeyNames   = "Always\0Mouse 4\0Mouse 5\0Shift\0Alt\0Mouse 1\0";
    constexpr int kKeyCount = sizeof(kKeyCodes) / sizeof(kKeyCodes[0]);
    inline int KeyIndex(int vk) { for (int i = 0; i < kKeyCount; ++i) if (kKeyCodes[i] == vk) return i; return 0; }
    inline bool IsKeyCode(int vk) { for (int i = 0; i < kKeyCount; ++i) if (kKeyCodes[i] == vk) return true; return false; }

    constexpr int       kTraceBudget = 6;     // scan traces per tick (+1 for the sticky point)
    constexpr int       kMaxPoints   = 64;
    constexpr ULONGLONG kVisAcceptMs = 20;    // reuse a "visible" visibility result up to this old
    constexpr ULONGLONG kVisSkipMs   = 100;   // skip centres a visibility result this recent saw hidden
    constexpr int       kSurface     = 10;    // Point::index of the first surface point (centres: 0..9)

    // ---- schema fields (resolved by Resolve(); 0 = not found, that check is skipped) ----
    inline uintptr_t m_nNextPrimaryAttackTick = 0;   // C_BasePlayerWeapon, GameTick_t (int32)
    inline uintptr_t m_iClip1                 = 0;   // C_BasePlayerWeapon, int32
    inline uintptr_t m_bInReload              = 0;   // C_CSWeaponBase, bool
    inline uintptr_t m_nTickBase              = 0;   // CBasePlayerController, uint32
    inline uintptr_t m_bIsScoped              = 0;   // C_CSPlayerPawn, bool
    inline uintptr_t m_bGunGameImmunity       = 0;   // C_CSPlayerPawn, bool (spawn protection)
    inline uintptr_t m_weaponMode             = 0;   // C_CSWeaponBase, int32 (0 primary, 1 secondary)
    inline uintptr_t m_flRecoilIndex          = 0;   // C_CSWeaponBase, float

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

    // Call after Schema::Init (hooks/Hooks.hpp, next to SchemaTable::Apply).
    inline void Resolve() {
        static const char* wpn[]  = { "C_BasePlayerWeapon" };
        static const char* cswb[] = { "C_CSWeaponBase", "C_CSWeaponBaseGun" };
        static const char* ctrl[] = { "CBasePlayerController" };
        static const char* pawn[] = { "C_CSPlayerPawn", "C_CSPlayerPawnBase" };
        m_nNextPrimaryAttackTick = FindField(wpn, 1, "m_nNextPrimaryAttackTick");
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
    };
    inline ShotInfo      g_shot{};
    inline volatile LONG g_shotSeq = 0;

    inline bool PointDamageOk(uintptr_t /*pawn*/, const Vector3& /*point*/, int /*hitbox*/) {
        return true;   // autowall / minimum damage go here
    }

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
    inline bool IsSniperDef(int d) { return d == 9 || d == 40 || d == 11 || d == 38; }  // AWP SSG G3SG1 SCAR-20

    // Can the weapon fire on this tick? Unknown fields count as "yes".
    inline bool CanFire(uintptr_t client_base, uintptr_t weapon) {
        if (!weapon) return false;
        if (m_iClip1 && Read<int32_t>(weapon + m_iClip1) <= 0) return false;
        if (m_bInReload && Read<bool>(weapon + m_bInReload)) return false;
        if (m_nNextPrimaryAttackTick && m_nTickBase) {
            uintptr_t ctrl = GetLocalController(client_base);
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
    struct Point { Vector3 pos; int8_t hitbox; int8_t index; int8_t visPart; };

    inline bool CentreOk(const Vector3& c) { return !c.IsZero() && std::isfinite(c.x) && std::isfinite(c.z); }

    // Points of the selected hitboxes in priority order (hitbox order, then capsule order).
    // surface = false: the capsule centres (index 0..9 per hitbox); true: the surface
    // points (index kSurface..). Limbs only get centres.
    inline int BuildPoints(uintptr_t pawn, const Vector3& eye, bool surface, Point* out, int cap) {
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPoints(pawn, caps, Skeleton::kMaxBoxes);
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
                    out[np++] = { centre, (int8_t)hb, (int8_t)ci++, vp };
                    continue;
                }
                float scale = (hb == HbHead ? g_cfg.rage_head_scale : g_cfg.rage_body_scale) / 100.f;
                float r = c.radius * scale;
                if (!(r > 0.5f) || !std::isfinite(r)) continue;
                // sideways as seen from the eye: across the line of sight and the capsule axis
                Vector3 view = (centre - eye).Normalized();
                Vector3 axis = (c.b - c.a).Normalized();
                Vector3 side = Cross(view, axis.IsZero() ? Vector3(0.f, 0.f, 1.f) : axis).Normalized();
                if (side.IsZero()) side = Cross(view, Vector3(0.f, 0.f, 1.f)).Normalized();
                if (hb == HbHead && np < cap) {
                    // top of the head: the capsule end that is higher, pushed up by r
                    Vector3 top = c.a.z > c.b.z ? c.a : c.b;
                    out[np++] = { top + Vector3(0.f, 0.f, r), (int8_t)hb, (int8_t)si++, -1 };
                }
                if (!side.IsZero()) {
                    if (np < cap) out[np++] = { centre + side * r, (int8_t)hb, (int8_t)si++, -1 };
                    if (np < cap) out[np++] = { centre - side * r, (int8_t)hb, (int8_t)si++, -1 };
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

    inline bool CallGettersSeh(uintptr_t fSpread, uintptr_t fInacc, uintptr_t weapon, float& spread, float& inacc) {
        __try {
            spread = reinterpret_cast<tGetSpread>(fSpread)(reinterpret_cast<void*>(weapon));
            inacc  = reinterpret_cast<tGetInaccuracy>(fInacc)(reinterpret_cast<void*>(weapon), nullptr, nullptr);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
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

    // True when at least rage_hitchance % of the simulated bullets fired at `angles` from
    // `eye` hit the target's hitbox capsules. True (fail open, logged once) when the
    // getters are unavailable; 0 % in the config = off. full = test every sample (no early
    // out) so g_hc is the exact percentage: the shot log uses that.
    inline bool HitChanceOk(uintptr_t weapon, uintptr_t target, const Vector3& eye, const Vector3& angles, bool full = false) {
        float want = full ? 100.f : g_cfg.rage_hitchance;
        if (!(want > 0.f)) { g_hc = -1; return true; }
        uintptr_t fSpread = 0, fInacc = 0;
        float spread = 0.f, inacc = 0.f;
        if (!HcGetters(weapon, fSpread, fInacc) || !CallGettersSeh(fSpread, fInacc, weapon, spread, inacc) ||
            !std::isfinite(spread) || !std::isfinite(inacc) || spread < 0.f || inacc < 0.f || spread > 1.f) {
            if (!g_hcFailLogged) {
                g_hcFailLogged = true;
                Log::Warn("[ragebot] hit chance: weapon spread unavailable, shots are not held back");
            }
            g_hc = -1;
            return true;
        }
        if (inacc > 1.f) inacc = 1.f;   // FX_FireBullets: min(inaccuracy, 1)
        g_hcSpread = spread; g_hcInacc = inacc;
        if (!g_hcTableReady) BuildHcTable();

        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPoints(target, caps, Skeleton::kMaxBoxes);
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
        int hits = 0, tested = 0;
        for (int k = 0; k < kHcSamples; ++k) {
            ++tested;
            const HcSample& s = g_hcTable[k];
            float r1 = ShapeR(s.r1, def, mode, recoil) * inacc;
            float r2 = ShapeR(s.r2, def, mode, recoil) * spread;
            float x = s.c1 * r1 + s.c2 * r2, y = s.s1 * r1 + s.s2 * r2;
            Vector3 dir = (fwd + right * x + up * y).Normalized();
            Vector3 end = eye + dir * range;
            for (int j = 0; j < nk; ++j) {
                const Skeleton::Capsule& c = caps[keep[j]];
                if (SegSegDist2(eye, end, c.a, c.b) <= c.radius * c.radius) { ++hits; break; }
            }
            if (full) continue;
            if (hits >= need) break;                          // enough already
            if (hits + (kHcSamples - 1 - k) < need) break;    // can't get there any more
        }
        // debug: hits among the samples tested (the loop stops once the answer is known)
        g_hc = hits * 100 / tested;
        return hits >= need;
    }

    // ---- candidates ----
    struct Cand { int slot; uintptr_t pawn; float score; bool hidden; };
    inline int g_lastShotSlot = 0;   // cycle mode: the next slot after this one comes first

    inline int Candidates(uintptr_t local, const Vector3& eye, const Vector3& view, Cand* out) {
        int localTeam = Read<uint8_t>(local + EO::m_iTeamNum);
        int n = 0;
        for (int i = 1; i <= 64; ++i) {
            uintptr_t pawn = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!pawn || pawn == local || !IsAlive(pawn)) continue;
            if (g_cfg.rage_team_check && Read<uint8_t>(pawn + EO::m_iTeamNum) == localTeam) continue;
            if (m_bGunGameImmunity && Read<bool>(pawn + m_bGunGameImmunity)) continue;
            Vector3 head;
            if (!Skeleton::BonePos(pawn, Skeleton::Head, head)) {
                head = GetAbsOrigin(pawn);
                if (head.IsZero()) continue;
                head.z += 60.f;
            }
            float fov = Aimbot::FOVDist(view, Aimbot::CalcAngle(eye, head));
            if (!(fov <= g_cfg.rage_fov)) continue;
            Cand& c = out[n++];
            c.slot = i; c.pawn = pawn;
            c.hidden = Visibility::Get(i, pawn) == Visibility::State::Hidden;
            switch (g_cfg.rage_target) {
                case SelDistance: c.score = (head - eye).Length(); break;
                case SelHealth:   c.score = (float)Read<int32_t>(pawn + EO::m_iHealth); break;
                case SelCycle:    c.score = (float)((i - g_lastShotSlot - 1 + 128) % 64); break;  // next slot after the last one shot
                default:          c.score = fov; break;
            }
        }
        // hidden ones last, then by score (insertion sort, n <= 64)
        for (int i = 1; i < n; ++i) {
            Cand k = out[i]; int j = i - 1;
            auto before = [](const Cand& a, const Cand& b) {
                if (a.hidden != b.hidden) return !a.hidden;
                return a.score < b.score;
            };
            while (j >= 0 && before(k, out[j])) { out[j + 1] = out[j]; --j; }
            out[j + 1] = k;
        }
        return n;
    }

    // ---- the scan ----
    struct Result { bool found; int slot; uintptr_t pawn; Vector3 point; int hitbox; int index; };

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

    inline Result Scan(uintptr_t local, const Vector3& eye, const Vector3& view, int& traces, int& reused) {
        Result r{};
        Cand cands[64];
        int nc = Candidates(local, eye, view, cands);
        if (!nc) { g_cur = {}; g_sticky = {}; return r; }
        Point pts[kMaxPoints];
        int phases = g_cfg.rage_multipoint ? 2 : 1;
        Cursor c = g_cur;
        if (c.phase >= phases || c.cand >= nc || c.point < 0) c = {};

        // the pass, from the cursor, until a visible point, the budget, or the end of the pass
        bool budgetOut = false;
        for (;;) {
            const Cand& cd = cands[c.cand];
            int np = BuildPoints(cd.pawn, eye, c.phase == 1, pts, kMaxPoints);
            int visAccept = Visibility::MaskAged(cd.slot, cd.pawn, kVisAcceptMs);
            int visSkip   = Visibility::MaskAged(cd.slot, cd.pawn, kVisSkipMs);
            for (int k = c.point; k < np; ++k) {
                const Point& p = pts[k];
                int vis = VisReuse(p, visAccept, visSkip);
                if (vis >= 0) ++reused;
                else if (traces >= kTraceBudget) { c.point = k; budgetOut = true; break; }
                else {
                    vis = TracePoint(local, eye, p, cd.pawn, traces) ? 1 : 0;
                    if (!Trace::Ok()) { g_cur = {}; return r; }
                }
                if (!vis || !PointDamageOk(cd.pawn, p.pos, p.hitbox)) continue;
                r = { true, cd.slot, cd.pawn, p.pos, p.hitbox, p.index };
                g_sticky = { cd.slot, cd.pawn, p.hitbox, p.index };
                g_cur = {};   // next tick starts from the top again: better points come first
                return r;
            }
            if (budgetOut) break;
            c.point = 0;
            if (++c.cand >= nc) {
                c.cand = 0;
                if (++c.phase >= phases) { c = {}; break; }   // pass done, nothing visible
            }
        }
        g_cur = c;

        // Nothing found this tick (budget out mid-pass, or the rest of the pass hidden):
        // re-trace the point used last, if its player is still a candidate.
        if (g_sticky.pawn) {
            Sticky s = g_sticky;
            g_sticky = {};
            for (int ci = 0; ci < nc; ++ci) {
                if (cands[ci].slot != s.slot || cands[ci].pawn != s.pawn) continue;
                int np = BuildPoints(s.pawn, eye, s.index >= kSurface, pts, kMaxPoints);
                for (int k = 0; k < np; ++k) {
                    if (pts[k].hitbox != s.hitbox || pts[k].index != s.index) continue;
                    bool vis = TracePoint(local, eye, pts[k], s.pawn, traces);
                    if (!Trace::Ok()) return r;
                    if (vis && PointDamageOk(s.pawn, pts[k].pos, pts[k].hitbox)) {
                        r = { true, s.slot, s.pawn, pts[k].pos, pts[k].hitbox, pts[k].index };
                        g_sticky = s;
                    }
                    break;
                }
                break;
            }
        }
        return r;
    }

    // ---- buttons ----
    // A button step (press or release) at `when`, in time order, from a spare step object.
    // False if there is none: the button bits alone then act one tick later.
    inline bool AddStep(CBaseUserCmdPB* base, uint64_t button, bool pressed, float when) {
        auto& f = base->subtick_moves;
        auto* rep = f.rep;
        int n = f.current_size;
        if (!rep || n < 0 || n > 64) return false;
        for (int i = 0; i < n; ++i) {
            CSubtickMoveStep* st = rep->elements[i];
            if (st && st->button == button && st->pressed == pressed) return true;   // already there (game or an earlier call)
        }
        if (n >= rep->allocated_size || n >= f.total_size) {
            // No spare object. Measured: the first call of a tick has one, but the game's
            // later calls on the same command take it back for their own mouse step, and
            // the press was lost (the last call is what gets sent). Then the button goes
            // onto a step that has no button yet (a mouse step), at that step's time; its
            // view deltas stay (the aimed path strips them anyway).
            for (int i = 0; i < n; ++i) {
                CSubtickMoveStep* m = rep->elements[i];
                if (!m || m->button) continue;
                m->has_bits |= CSUBTICKMOVESTEP_BITS_BUTTON | CSUBTICKMOVESTEP_BITS_PRESSED | CSUBTICKMOVESTEP_BITS_WHEN;
                m->button  = button;
                m->pressed = pressed;
                return true;
            }
            return false;
        }
        CSubtickMoveStep* st = rep->elements[n];
        if (!st) return false;
        st->has_bits = CSUBTICKMOVESTEP_BITS_BUTTON | CSUBTICKMOVESTEP_BITS_PRESSED | CSUBTICKMOVESTEP_BITS_WHEN;
        st->button  = button;
        st->pressed = pressed;
        st->when    = when;
        st->analog_forward_delta = st->analog_left_delta = 0.f;
        st->pitch_delta = st->yaw_delta = 0.f;
        int pos = n;
        while (pos > 0 && rep->elements[pos - 1] && rep->elements[pos - 1]->when > when) {
            rep->elements[pos] = rep->elements[pos - 1];
            --pos;
        }
        rep->elements[pos] = st;
        f.current_size = n + 1;
        return true;
    }

    // press: value + changed bit and a press step at 0. release: value bit off, changed bit
    // on (the last command held it) and a release step at 0. Returns true if it wrote.
    inline bool ButtonSeh(void* cmd, uint64_t button, bool press, volatile bool& touched) {
        __try {
            uintptr_t c = reinterpret_cast<uintptr_t>(cmd);
            auto* base = *reinterpret_cast<CBaseUserCmdPB**>(c + AntiAim::kCmdBase);
            if (!base) return false;
            auto* value   = reinterpret_cast<uint64_t*>(c + AntiAim::kCmdButtonValue);
            auto* changed = reinterpret_cast<uint64_t*>(c + AntiAim::kCmdButtonChanged);
            touched = true;
            if (press) *value |= button; else *value &= ~button;
            *changed |= button;
            AddStep(base, button, press, 0.f);
            if (press && button == AntiAim::IN_ATTACK) {
                // the shot's history entry: the game sets this when the player clicks
                auto* pb = reinterpret_cast<CSGOUserCmdPB*>(c + 0x10);
                if (pb->attack1_start_history_index < 0 && pb->input_history.current_size > 0) {
                    pb->attack1_start_history_index = 0;
                    pb->has_bits |= CSGOUSERCMDPB_BITS_ATTACK1_START_HISTORY_INDEX;
                }
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return touched;
        }
    }

    // ---- per tick state ----
    inline int     g_tick       = -1;
    inline bool    g_pressNow   = false;   // this tick presses attack
    inline bool    g_pressPrev  = false;   // the last tick did
    inline bool    g_scopeNow   = false;   // this tick presses attack2
    inline bool    g_scopePrev  = false;
    inline int     g_scopeWait  = 0;       // ticks before auto-scope may press again
    inline bool    g_aimNow     = false;   // this tick's command is aimed
    inline Vector3 g_aimAng{};

    inline bool KeyActive() {
        return g_cfg.rage_key == 0 || Input::Down(g_cfg.rage_key);
    }

    inline void Reset() {
        g_tick = -1; g_pressNow = g_pressPrev = g_scopeNow = g_scopePrev = false;
        g_aimNow = false; g_target = 0; g_scopeWait = 0;
        g_cur = {}; g_sticky = {};
    }

    // Called from hkCreateMove after the original, before anti-aim. Returns true if the
    // command was aimed (silently): the caller then skips the key sync like for silent aim.
    inline bool OnCreateMove(void* input, void* cmd, bool active) {
        if (!g_cfg.rage_enabled || !active || AntiAim::g_stop || !input || !cmd) {
            // a press of ours must still be let go, or the server keeps "holding" attack
            if ((g_pressNow || g_scopeNow) && cmd) {
                volatile bool t = false;
                if (g_pressNow) ButtonSeh(cmd, AntiAim::IN_ATTACK, false, t);
                if (g_scopeNow) ButtonSeh(cmd, AntiAim::IN_ATTACK2, false, t);
                if (t && input) AntiAim::RefreshCrc(input, cmd);
            }
            Reset();
            return false;
        }
        uintptr_t client_base = Offsets::ClientBase();
        uintptr_t local = GetLocalPawn(client_base);
        if (!local || !IsAlive(local)) { Reset(); return false; }

        int tick = AntiAim::CmdTickSeh(cmd);
        bool userAttack = false;
        if (tick != g_tick) {
            // ---- new tick: decide ----
            g_tick = tick;
            g_pressPrev = g_pressNow; g_scopePrev = g_scopeNow;
            g_pressNow = g_scopeNow = g_aimNow = false;
            if (g_scopeWait > 0) --g_scopeWait;
            g_target = 0;

            uintptr_t weapon = GetActiveWeapon(client_base, local);
            int def = GetWeaponDefIndex(weapon);
            if (KeyActive() && IsGunDef(def) && Trace::Ok()) {
                Vector3 eye  = GetAbsOrigin(local) + Read<Vector3>(local + EO::m_vecViewOffset);
                Vector3 view = Read<Vector3>(client_base + offsets::client::dwViewAngles);
                int traces = 0, reused = 0;
                Result r = Scan(local, eye, view, traces, reused);
                InterlockedIncrement(&g_scans);
                g_traces = traces; g_reused = reused;
                if (traces > g_maxTraces) g_maxTraces = traces;
                if (r.found) {
                    Vector3 ang = Aimbot::CalcAngle(eye, r.point);
                    // recoil: the bullet goes along the sent angles + the punch
                    Vector3 punch{};
                    bool havePunch = AimPunch::Get(local, punch);
                    punch.z = 0.f;
                    g_punch = punch;
                    bool rcs = g_cfg.rage_rcs && havePunch;
                    if (rcs) { ang.x -= punch.x; ang.y -= punch.y; }
                    if (Aimbot::Clamp(ang)) {
                        g_target = r.slot; g_hitbox = r.hitbox; g_point = r.index;
                        g_aimPoint = r.point; g_aimWhen = GetTickCount64();
                        g_aimAng = ang;
                        bool scoped = !m_bIsScoped || Read<bool>(local + m_bIsScoped);
                        if (g_cfg.rage_autoscope && IsSniperDef(def) && !scoped) {
                            if (!g_scopeWait && !g_scopePrev) {
                                g_scopeNow = true; g_scopeWait = 24;
                                InterlockedIncrement(&g_scopes);
                            }
                        } else if (g_cfg.rage_autofire && !g_pressPrev && CanFire(client_base, weapon)) {
                            Vector3 bullet = ang + punch;   // where the bullet really goes (before spread)
                            if (HitChanceOk(weapon, r.pawn, eye, bullet)) {
                                g_pressNow = true;
                                g_lastShotSlot = r.slot;
                                InterlockedIncrement(&g_shots);
                                g_shot = { tick, def, r.slot, r.pawn, r.hitbox, r.index, eye, r.point, ang, punch,
                                           rcs, g_hc, g_hcSpread, g_hcInacc };
                                InterlockedIncrement(&g_shotSeq);
                            } else {
                                InterlockedIncrement(&g_hcHeld);
                            }
                        }
                    }
                }
            }
        }

        // ---- every call on this command: apply the decision ----
        volatile bool touched = false;
        if (g_scopeNow)                   ButtonSeh(cmd, AntiAim::IN_ATTACK2, true,  touched);
        else if (g_scopePrev)             ButtonSeh(cmd, AntiAim::IN_ATTACK2, false, touched);
        if (g_pressNow)                   ButtonSeh(cmd, AntiAim::IN_ATTACK,  true,  touched);
        else if (g_pressPrev) {
            // let go, unless the player holds attack themselves
            if (!Input::Down(VK_LBUTTON)) ButtonSeh(cmd, AntiAim::IN_ATTACK, false, touched);
        }
        // aim every shot: ours, or the player's own click while a target is found
        userAttack = AntiAim::PressesSeh(cmd, AntiAim::IN_ATTACK);
        bool aim = g_target != 0 && (g_pressNow || userAttack);
        if (aim) {
            Vector3 view = Read<Vector3>(client_base + offsets::client::dwViewAngles);
            float realYaw = 0.f;
            if (Aimbot::WriteCmdSeh(cmd, g_aimAng, realYaw, touched)) {
                Aimbot::FixMoveSeh(cmd, realYaw, g_aimAng.y);
                AntiAim::SaveFake(view.x, view.y, g_aimAng.x, g_aimAng.y);
                g_aimNow = true;
            }
        }
        if (touched) AntiAim::RefreshCrc(input, cmd);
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
