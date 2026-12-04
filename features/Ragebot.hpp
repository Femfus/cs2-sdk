#pragma once
#include <Windows.h>
#include <cmath>
#include <cstring>
#include <imgui.h>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "../interfaces/Schema.hpp"
#include "../input/Input.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Skeleton.hpp"
#include "AntiAim.hpp"          // button bits, RefreshCrc, SaveFake, PressesSeh, CmdTickSeh
#include "Aimbot.hpp"           // CalcAngle, FOVDist, Clamp, WriteCmdSeh, FixMoveSeh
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
//   2. Scan: per candidate, per selected hitbox in priority order (head, neck, chest,
//      stomach, pelvis, arms, legs), the capsule centre and, with multipoint, points on
//      the capsule surface (radius x scale) to the sides as seen from the eye, plus the top
//      of the head. Each point is one bullet-mask trace eye -> point, visible when it stops
//      on the target pawn (trace + hit entity). The first visible point wins. Traces are
//      capped at kTraceBudget per tick; the scan resumes next tick.
//   3. Shoot: when the weapon can fire this tick (next primary attack tick <= tick base,
//      clip > 0, not reloading) the command presses IN_ATTACK (button value, changed mask,
//      a press step at when = 0) and is aimed through the silent path (base + input
//      history angles, movement fix, SaveFake, CRC). The tick after a press releases
//      (with a release step), so semi-automatic weapons fire again. Snipers press
//      IN_ATTACK2 first when unscoped.
//
// Hook points for the next items (autowall / minimum damage / hit chance): PointDamageOk
// and HitChanceOk below, both "ok" for now.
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

    constexpr int kTraceBudget = 28;    // traces per tick
    constexpr int kMaxPoints   = 64;

    // ---- schema fields (resolved by Resolve(); 0 = not found, that check is skipped) ----
    inline uintptr_t m_nNextPrimaryAttackTick = 0;   // C_BasePlayerWeapon, GameTick_t (int32)
    inline uintptr_t m_iClip1                 = 0;   // C_BasePlayerWeapon, int32
    inline uintptr_t m_bInReload              = 0;   // C_CSWeaponBase, bool
    inline uintptr_t m_nTickBase              = 0;   // CBasePlayerController, uint32
    inline uintptr_t m_bIsScoped              = 0;   // C_CSPlayerPawn, bool
    inline uintptr_t m_bGunGameImmunity       = 0;   // C_CSPlayerPawn, bool (spawn protection)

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
    }

    // ---- debug (read by Debug::Tick / the debug draw) ----
    inline int           g_target  = 0;    // slot aimed at on the last scan, 0 = none
    inline int           g_hitbox  = -1;   // Hitbox of the chosen point
    inline int           g_point   = -1;   // point index inside that hitbox (0 = centre)
    inline int           g_traces  = 0;    // traces on the last scan
    inline int           g_maxTraces = 0;  // most traces in one tick since the last report
    inline volatile LONG g_shots   = 0;    // attack presses issued
    inline volatile LONG g_scopes  = 0;    // attack2 presses issued (auto-scope)
    inline volatile LONG g_scans   = 0;    // scans run (ticks with a decision)
    inline Vector3       g_aimPoint{};     // world point of the last aim (debug draw)
    inline ULONGLONG     g_aimWhen = 0;

    inline bool PointDamageOk(uintptr_t /*pawn*/, const Vector3& /*point*/, int /*hitbox*/) {
        return true;   // autowall / minimum damage go here
    }
    inline bool HitChanceOk(uintptr_t /*localPawn*/, uintptr_t /*weapon*/, const Vector3& /*angles*/) {
        return true;   // hit chance (spread simulation) goes here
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

    struct Point { Vector3 pos; int8_t hitbox; int8_t index; };

    // Points of the selected hitboxes in priority order (hitbox order, then per capsule:
    // centre first, then the surface points). Limbs only get their centres.
    inline int BuildPoints(uintptr_t pawn, const Vector3& eye, Point* out, int cap) {
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = Skeleton::HitboxPoints(pawn, caps, Skeleton::kMaxBoxes);
        int np = 0;
        int mask = g_cfg.rage_hitboxes;
        for (int hb = 0; hb < HbCount && np < cap; ++hb) {
            if (!(mask & (1 << hb))) continue;
            int idx = 0;
            for (int i = 0; i < n && np < cap; ++i) {
                const Skeleton::Capsule& c = caps[i];
                if (HitboxOf(c) != hb) continue;
                Vector3 centre = (c.a + c.b) * 0.5f;
                if (centre.IsZero() || !std::isfinite(centre.x) || !std::isfinite(centre.z)) continue;
                out[np++] = { centre, (int8_t)hb, (int8_t)idx++ };
                if (!g_cfg.rage_multipoint || hb == HbArms || hb == HbLegs) continue;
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
                    out[np++] = { top + Vector3(0.f, 0.f, r), (int8_t)hb, (int8_t)idx++ };
                }
                if (!side.IsZero()) {
                    if (np < cap) out[np++] = { centre + side * r, (int8_t)hb, (int8_t)idx++ };
                    if (np < cap) out[np++] = { centre - side * r, (int8_t)hb, (int8_t)idx++ };
                }
            }
        }
        return np;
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

    inline Result Scan(uintptr_t local, const Vector3& eye, const Vector3& view, int& traces) {
        Result r{};
        Cand cands[64];
        int nc = Candidates(local, eye, view, cands);
        Point pts[kMaxPoints];
        for (int ci = 0; ci < nc && traces < kTraceBudget; ++ci) {
            const Cand& c = cands[ci];
            int np = BuildPoints(c.pawn, eye, pts, kMaxPoints);
            for (int k = 0; k < np && traces < kTraceBudget; ++k) {
                ++traces;
                if (!Visibility::PointVisible(local, eye, pts[k].pos, c.pawn)) {
                    if (!Trace::Ok()) return r;
                    continue;
                }
                if (!PointDamageOk(c.pawn, pts[k].pos, pts[k].hitbox)) continue;
                r = { true, c.slot, c.pawn, pts[k].pos, pts[k].hitbox, pts[k].index };
                return r;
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
                int traces = 0;
                Result r = Scan(local, eye, view, traces);
                InterlockedIncrement(&g_scans);
                g_traces = traces;
                if (traces > g_maxTraces) g_maxTraces = traces;
                if (r.found) {
                    Vector3 ang = Aimbot::CalcAngle(eye, r.point);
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
                        } else if (g_cfg.rage_autofire && !g_pressPrev &&
                                   CanFire(client_base, weapon) && HitChanceOk(local, weapon, ang)) {
                            g_pressNow = true;
                            {   // TEMPLOG
                                uintptr_t ctrl = GetLocalController(client_base);
                                Log::Info("TEMPLOG shot tick=%d base=%u next=%d clip=%d slot=%d hb=%d pt=%d at (%.0f %.0f %.0f)",
                                    tick, Read<uint32_t>(ctrl + m_nTickBase), Read<int32_t>(weapon + m_nNextPrimaryAttackTick),
                                    Read<int32_t>(weapon + m_iClip1), r.slot, r.hitbox, r.index, r.point.x, r.point.y, r.point.z);
                            }
                            g_lastShotSlot = r.slot;
                            InterlockedIncrement(&g_shots);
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
