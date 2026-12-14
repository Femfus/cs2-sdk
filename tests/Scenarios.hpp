#pragma once
// Included by tests/Tests.hpp (SDK_TESTS only). The scenarios; tests/README.md lists
// them with their parameters and thresholds.
#include <cmath>
#include <cstring>
#include <type_traits>
#include <algorithm>
#include "../features/Ragebot.hpp"
#include "../features/AimPunch.hpp"
#include "../features/AntiAim.hpp"
#include "../features/Movement.hpp"
#include "../engine/Trace.hpp"
#include "../offsets/offsets.hpp"
#include "ScenariosRobust.hpp"   // T42: sanity, perf, legit, life_probe, cfg_roundtrip's migrate steps
#include "SpotCheck.hpp"         // Spot, kNukeSpot, the "on the spot" check (map, height, ground, floor)

namespace Tests {

    // ---- helpers ----
    inline Vector3 ViewAngles(uintptr_t client) { return Read<Vector3>(client + offsets::client::dwViewAngles); }
    inline Vector3 EyePos(uintptr_t pawn) { return GetAbsOrigin(pawn) + Read<Vector3>(pawn + EO::m_vecViewOffset); }
    inline float   Dist2D(const Vector3& a, const Vector3& b) { float dx = a.x - b.x, dy = a.y - b.y; return sqrtf(dx * dx + dy * dy); }

    // Free distance from `from` along yaw/pitch 0 (world, bullet mask), up to `max`.
    // -1 when the trace did not run (never "clear": Trace::Ray gives 1 then).
    inline float FreeDist(uintptr_t local, const Vector3& from, float yaw, float max) {
        if (!Trace::Ok()) return -1.f;
        const float kDeg = 0.017453292f;
        Vector3 end = from + Vector3(cosf(yaw * kDeg), sinf(yaw * kDeg), 0.f) * max;
        uintptr_t hit = 0; bool traced = false;
        float f = Trace::Ray(local, from, end, Trace::kMaskShot, 3, 0.f, hit, traced);
        return traced ? f * max : -1.f;
    }

    // Calls fn(weapon, def) for each weapon we carry; returns the entity index of the first
    // one fn returns true for (0 if none). CPlayer_WeaponServices::m_hMyWeapons (schema
    // 0x48): a networked CUtlVector of handles, size at +0, data at +8 (read in game).
    template <class F>
    inline int ForOwnedWeapons(uintptr_t client, uintptr_t local, F&& fn) {
        uintptr_t ws = Read<uintptr_t>(local + WO::m_pWeaponServices);
        if (!ws) return 0;
        int n = Read<int>(ws + 0x48);
        uintptr_t data = Read<uintptr_t>(ws + 0x48 + 8);
        if (n <= 0 || n > 64 || !data) return 0;
        for (int i = 0; i < n; ++i) {
            uint32_t h = Read<uint32_t>(data + i * 4);
            uintptr_t w = GetEntityFromHandle(client, h);
            if (!w) continue;
            if constexpr (std::is_same_v<decltype(fn(w, 0)), bool>) { if (fn(w, GetWeaponDefIndex(w))) return (int)(h & 0x7FFF); }
            else fn(w, GetWeaponDefIndex(w));
        }
        return 0;
    }

    inline int OwnedWeaponIndex(uintptr_t client, uintptr_t local, int def) {
        return ForOwnedWeapons(client, local, [def](uintptr_t, int d) { return d == def; });
    }

    // A weapon's class name ("weapon_ak47"): CEntityIdentity (entity+0x10) ->
    // m_designerName (+0x20). nullptr unless it reads as "weapon_...".
    inline const char* WeaponClass(uintptr_t w) {
        uintptr_t id = Read<uintptr_t>(w + 0x10);
        const char* name = id ? Read<const char*>(id + 0x20) : nullptr;
        if (!name || IsBadReadPtr(name, 32) || strncmp(name, "weapon_", 7) != 0) return nullptr;
        for (int i = 7; i < 32; ++i) {
            char ch = name[i];
            if (!ch) return name;
            if (!(ch == '_' || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))) return nullptr;
        }
        return nullptr;
    }

    // Exactly n live enemy bots and no team mate bots, one call per tick of a step (T64).
    // bot_add_* is not used: after a competitive map load (game_mode 1, the pin) the server's
    // bot_quota_mode was "competitive" and one bot_add_ct gave 2 enemy bots; switched to normal
    // in the same session, the next bot_add_ct still gave an enemy + a team mate (2026-12-08).
    // So: quota mode normal, kick, then the quota itself with the bots joining the enemy team;
    // a wrong count after 5 s is kicked and set again (3 tries). bot_join_team goes back to any.
    // st: zero it before the first call. Returns 1 done, 0 wait, -1 failed (3 tries).
    struct BotSet { ULONGLONG kickAt = 0, quotaAt = 0; int tries = 0; };
    inline int SetEnemyBots(Run& r, int n, BotSet& st) {
        if (!r.local) return 0;
        ULONGLONG now = GetTickCount64();
        int team = Read<uint8_t>(r.local + EO::m_iTeamNum);
        if (!st.kickAt) {
            if (++st.tries > 3) return -1;
            r.Cmd("bot_quota_mode normal; bot_kick; bot_quota 0");
            st.kickAt = now; st.quotaAt = 0;
            return 0;
        }
        if (now - st.kickAt < 800) return 0;
        if (!st.quotaAt) {
            r.Cmd("bot_quota_mode normal; bot_join_team %s; bot_quota %d", team == 2 ? "ct" : "t", n);
            st.quotaAt = now;
            return 0;
        }
        int enemies = 0, mates = 0;
        for (int i = 1; i <= 64; ++i) {
            uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (!p || p == r.local || !IsAlive(p)) continue;
            if (Read<uint8_t>(p + EO::m_iTeamNum) != team) ++enemies; else ++mates;
        }
        if (enemies == n && !mates && now - st.quotaAt >= 600) { r.Cmd("bot_join_team any"); return 1; }
        if (now - st.quotaAt > 5000) {
            r.Out("bots: %d enemy / %d team mate bot(s) 5 s after bot_quota %d: kicking again", enemies, mates, n);
            st.kickAt = 0;
        }
        return 0;
    }

    // The single enemy bot the scenario uses: slot + pawn, 0 if none alive.
    inline int EnemySlot(uintptr_t local, uintptr_t& pawn) {
        int team = local ? Read<uint8_t>(local + EO::m_iTeamNum) : 0;
        for (int i = 1; i <= 64; ++i) {
            uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            // an enemy: another team, or anyone on a deathmatch / FFA server (mp_teammates_are_enemies 1)
            if (p && p != local && GameState::IsEnemyTeam(Read<uint8_t>(p + EO::m_iTeamNum), team) && IsAlive(p)) { pawn = p; return i; }
        }
        pawn = 0;
        return 0;
    }

    // The SDK config every scenario starts from: only the ragebot (off until a step turns
    // it on), nothing else that edits the command (aimbot, anti-aim, bhop).
    inline void TestConfig(const Run& r) {
        g_cfg.aimbot_enabled = false;
        g_cfg.aa_enabled = false;
        g_cfg.bhop_enabled = false;
        g_cfg.rage_enabled = false;
        g_cfg.rage_key = 0;
        g_cfg.rage_target = 0;
        g_cfg.rage_fov = 180.f;
        g_cfg.rage_hitboxes = r.ParamI("hitboxes", 0x01);      // head only: hit = the aimed hitbox family
        g_cfg.rage_multipoint = r.ParamI("multipoint", 0) != 0;
        g_cfg.rage_head_scale = 70.f;                           // the defaults: not the player's
        g_cfg.rage_body_scale = 60.f;
        g_cfg.rage_autofire = true;
        g_cfg.rage_autoscope = true;
        g_cfg.rage_team_check = true;
        g_cfg.rage_hitchance = r.ParamF("hc", 0.f);
        g_cfg.rage_rcs = r.ParamI("rcs", 1) != 0;
        g_cfg.rage_autostop = r.ParamI("autostop", 0);          // standing scenarios: no effect, but not the player's
        ApplyCfgOverrides(r);                                   // cfg.<field>= / pin.<field>= from the request (Tests.hpp)
    }

    // ---- scenario "rage" ----
    // One enemy bot (bot_stop, bot_dont_shoot) is put at a set distance in front of the
    // player, the ragebot shoots it N times per case, ShotLog resolves every shot.
    // hc: the case's default hit chance (hc=X overrides all). 0 for the AK / Deagle (raw
    // full-auto / tap fire: what recoil compensation is measured on); 60 (the menu's
    // default) for snipers, because with 0 the ragebot fires the moment the scope is up,
    // before scoped accuracy has recovered: 0/5 AWP hits at 1,500 units measured.
    struct RageCase { const char* name; const char* item; int def; float dist; int shots; float interval; float hc; };
    inline const RageCase kRageCases[] = {
        { "ak300",     "weapon_ak47",   7,  300.f,  20, 0.10f,  0.f },
        { "ak800",     "weapon_ak47",   7,  800.f,  20, 0.10f,  0.f },
        { "ak1500",    "weapon_ak47",   7,  1500.f, 30, 0.10f,  0.f },
        { "deagle800", "weapon_deagle", 1,  800.f,  20, 0.225f, 0.f },
        { "awp1500",   "weapon_awp",    9,  1500.f, 6,  1.46f,  60.f },
        { "ssg1500",   "weapon_ssg08",  40, 1500.f, 5,  1.25f,  60.f },
    };
    // Minimum hit % per case (only checked with rcs=1). nospread=1 isolates recoil: every
    // gun must land >= 90 % then. With spread on, a hit is chance (spread), so the floors
    // are binomial: P(a false fail) per case < 0.1 % at the measured rate (< 0.75 % at its
    // 95 % lower bound), ~0.13 % for the whole run. They only catch "hits stopped"; the
    // miss-reason check below catches broken recoil compensation / aim / resolver.
    struct RageThreshold { const char* name; float spread; float nospread; };
    // Measured 2026-12-04 over 8-11 default runs (rcs on, spread on, hits / shots):
    // ak300 149/160 = 93 %, ak800 99/160 = 62 %, ak1500 71/160 = 44 %, deagle800 36/110 =
    // 33 %, awp1500 28/40 = 70 %; nospread 1: every gun 98-100 %. Floors in shots:
    // ak300 13/20, ak800 5/20, ak1500 4/30, deagle800 1/20, awp1500 1/6. P(fail) at the
    // measured rate: 0.003 / 0.016 / 0.005 / 0.036 / 0.073 %. The old floors (14/20, 7/20,
    // 6/20 with 20 shots, 2/10 with 10 Deagle shots) failed a run ~18 % of the time.
    // rcs 0 measured: AK 2.5-10 %, Deagle 10 %, every miss "recoil".
    inline const RageThreshold kRageThresholds[] = {
        { "ak300", 65.f, 90.f }, { "ak800", 25.f, 90.f }, { "ak1500", 13.f, 90.f },
        { "deagle800", 5.f, 90.f }, { "awp1500", 15.f, 66.f }, { "ssg1500", 20.f, 80.f },
    };
    // Misses that are not spread, per case (rcs=1): recoil / resolver / unknown must be 0
    // (measured 0 in every rcs-on run; rcs 0 makes ~all misses "recoil"); occlusion + moved
    // (a bot still settling after a respawn) <= 2 (measured at most 2 per case).
    inline constexpr int kRageSetupMisses = 2;

    // Spot, kNukeSpot: tests/SpotCheck.hpp

    struct RageState {
        std::vector<const RageCase*> cases;
        int        shots = 0;          // 0 = per-case default
        Spot       spot{};
        bool       mapTried = false;
        ULONGLONG  mapAt = 0;
        size_t     ci = 0;             // case index
        int        botSlot = 0;
        int        idxMode = -1;       // setpos_player index: 0 = entity slot, 1 = slot - 1
        int        placeTries = 0;
        int        gave = 0;
        BotSet     bots;
        ULONGLONG  lastPlace = 0, stillSince = 0;
        Vector3    target{};
        int        logStart = 0;       // ShotLog index at the start of the case
        int64_t    costQpc0 = 0; int costCalls0 = 0; int64_t costMax = 0;
        // per decision (Ragebot::g_dec*), autowall calls, kept presses at the case start
        int64_t    decQpc0 = 0; long dec0 = 0, aw0 = 0, kept0 = 0, hcEqN0 = 0;
        struct Result { int presses, fired, nofire, hits, misses, head, killed, reasons[ShotLog::RCount];
                        float hcSum; int hcN; float punchSum; int latMin, latMax, latSum;
                        float costAvg, costMax; float camMove;
                        float decAvg, decMax; long decN, awCalls, kept; float hcEq; long hcEqN;
                        int f2pMin, f2pMax, f2pN; double f2pSum;      // found -> press ticks (ShotInfo::found)
                        Diag::Counts why; };                          // no-fire / miss reasons (tests/Diag.hpp)
        Vector3    cam0{};             // camera at the start of the case (silent aim: must not move)
        std::vector<Result> results;
        void (*onCase)(const Run&, const RageState&) = nullptr;   // overlay case text (default OverlayCase)
    };

    inline void PlaceBot(Run& r, RageState& st, int slot) {
        int idx = st.idxMode == 1 ? slot - 1 : slot;
        // z: the spot's height, then dropped to the ground within 256 units
        r.Cmd("setpos_player %d %.1f %.1f %.1f 256", idx, st.target.x, st.target.y, st.spot.z + 16.f);
        st.lastPlace = GetTickCount64();
        ++st.placeTries;
    }

    // The weapon `item` (def) out: selected through the user command if owned (works
    // unfocused, unlike "use"), else another gun of its slot is removed and it is given.
    // `gave`: the caller's state (0 on the step's first call). Next once it is out.
    inline Res SelectWeapon(Run& r, const char* item, int wdef, int& gave) {
        int def = GetWeaponDefIndex(GetActiveWeapon(r.client, r.local));
        if (def == wdef) { g_weaponSelect = 0; return Next; }
        int sel = OwnedWeaponIndex(r.client, r.local, wdef);
        if (sel != g_weaponSelect) r.Out("select %s: entity %d (holding def %d)", item, sel, def);
        g_weaponSelect = sel;
        auto pistol = [](int d) { return d == 1 || d == 2 || d == 3 || d == 4 || d == 30 || d == 32 || d == 36 || d == 61 || d == 63 || d == 64; };
        bool wantPistol = pistol(wdef);
        if (r.First()) { gave = 0; return Wait; }
        if (gave == 0 && !sel) {
            // the slot holds another gun: "give" does not replace it, and "drop" (like
            // "slot1") does nothing while CS2 is unfocused, so remove it on the server
            // (ent_fire <classname> kill: every gun of that class, the ground's too)
            std::string kill;
            ForOwnedWeapons(r.client, r.local, [&](uintptr_t w, int d) {
                if (d == wdef || !Ragebot::IsGunDef(d) || pistol(d) != wantPistol) return;
                const char* cls = WeaponClass(w);
                if (cls) kill += std::string("ent_fire ") + cls + " kill; ";
            });
            if (!kill.empty()) r.Cmd("%s", kill.c_str());
            gave = 1;
            return Wait;
        }
        if (gave == 1 && r.StepMs() > 250) { r.Cmd("give %s", item); gave = 2; }
        return Wait;
    }

    // The case for the in-game overlay (tests/Overlay.hpp): name, weapon @ distance, params.
    inline void OverlayCase(const Run& r, const RageState& st) {
        const RageCase& c = *st.cases[st.ci];
        int want = st.shots > 0 ? st.shots : c.shots;
        float hc = r.Param("hc", nullptr) ? r.ParamF("hc", 0.f) : c.hc;
        char desc[64], params[80];
        snprintf(desc, sizeof(desc), "%s @ %.0f u", c.item + 7, c.dist);
        snprintf(params, sizeof(params), "rcs %d  \xC2\xB7  nospread %d  \xC2\xB7  hc %.0f",
                 r.ParamI("rcs", 1) ? 1 : 0, r.ParamI("nospread", 0), hc);
        TestOverlay::SetCase((int)st.ci, (int)st.cases.size(), c.name, desc, params, want, ShotLog::g_count);
    }

    // Steps 0-4 of the bot scenarios (rage, rage_move, rage_moving): setup, spot, one enemy
    // bot, the case's weapon, the player on the spot and the bot `dist` in front, still.
    // Step 5 is the scenario's own (r.steps[5]); its "next" step goes back with Goto(3).
    inline void PushRageSetup(Run& r, std::shared_ptr<RageState> st, float timescale, int nospread) {
        // 0 setup
        r.steps.push_back({ "setup", [st, timescale, nospread](Run& r) -> Res {
            if (!r.First()) {
                // mp_warmup_start begins with a freeze time of its own, mp_freezetime 0 or not
                // (T43: ~11 s here; every ak300 press in it did not fire: "freeze 165 (100 %)").
                // Wait until it is over and we are alive, 1.5 s at least (the restart takes a moment).
                Tests::RoundState rs = Tests::ReadRound(r.client);
                if (r.StepMs() < 1500 || (rs.ok && rs.freeze) || !r.local || !IsAlive(r.local)) return Wait;
                r.Out("setup: warmup freeze time over after %.1f s", r.StepMs() / 1000.f);
                return Next;
            }
            if (st->cases.empty()) return r.Failf("no known case in cases=%s", r.Param("cases", ""));
            if (!Console::Ok()) return r.Failf("console commands unavailable (see the [console] line at injection)");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first (offline with bots)");
            if (!Trace::Ok()) return r.Failf("engine trace unavailable");
            TestConfig(r);
            r.Out("cases=%s shots=%s rcs=%d nospread=%d hc=%s timescale=%.2f aimpunch=%s hitcounter=%s",
                  r.Param("cases", "default"), st->shots ? std::to_string(st->shots).c_str() : "per-case", g_cfg.rage_rcs ? 1 : 0, nospread,
                  r.Param("hc", "per-case"), timescale, AimPunch::Ok() ? "ok" : "OFF",
                  ShotLog::HitCounter(r.local) >= 0 ? "ok" : "OFF (health fallback)");
            // bots out first: the spot's line-of-sight check must not stop on one
            r.Cmd("bot_kick; bot_quota_mode normal; bot_quota 0");
            r.Cmd("sv_cheats 1; engine_no_focus_sleep 0; mp_ignore_round_win_conditions 1; mp_respawn_on_death_t 1; "
                  "mp_respawn_on_death_ct 1; mp_autoteambalance 0; mp_limitteams 0; bot_dont_shoot 1; bot_stop 1; "
                  "sv_infinite_ammo 1; mp_freezetime 0");
            // an endless warmup: after a round or the match ends (timer 0:00) hits do no
            // damage and count nothing; warmup respawns and never ends with the timer paused
            r.Cmd("mp_warmup_pausetimer 1; mp_warmup_start");
            // head x0.05 / body x0.02: hits rarely kill (an AK headshot takes ~7 of 100), and
            // the health drop tells head (>= 5) from body (<= 3) (ShotLog)
            r.Cmd("mp_damage_scale_ct_head 0.05; mp_damage_scale_t_head 0.05; mp_damage_scale_ct_body 0.02; mp_damage_scale_t_body 0.02");
            r.Cmd("weapon_accuracy_nospread %d; host_timescale %.2f", nospread, timescale);
            ShotLog::Reset();
            Diag::Reset();
            ShotLog::g_enabled = true;
            return Wait;
        }, 40000 });

        // 1 spot: stand on it with a clear line of sight to the farthest case
        r.steps.push_back({ "spot", [st](Run& r) -> Res {
            float need = 0.f;
            for (auto* c : st->cases) need = c->dist > need ? c->dist : need;
            if (st->mapAt) {
                // waiting for the map we asked for: CreateMove pauses while it loads
                if (GetTickCount64() - st->mapAt < 8000 || !GameState::MapIs("de_nuke") || !r.local || !IsAlive(r.local)) return Wait;
                st->mapAt = 0;
                r.Goto(0);                       // set up again on the new map
                return Wait;
            }
            if (r.First()) {
                if (!strcmp(r.Param("spot", "nuke"), "here")) {
                    Vector3 o = GetAbsOrigin(r.local);
                    st->spot = { o.x, o.y, o.z, ViewAngles(r.client).y };
                } else st->spot = kNukeSpot;
                Res gate;                        // kNukeSpot on another map: de_nuke first (SpotCheck.hpp)
                if (SpotMapGate(r, st->spot, st->mapTried, st->mapAt, gate)) return gate;
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->spot.x, st->spot.y, st->spot.z, st->spot.yaw);
                return Wait;
            }
            if (r.StepMs() < 400) return Wait;
            Vector3 o = GetAbsOrigin(r.local);
            Stand stand = StandAt(r.local, st->spot);   // 3D, grounded, a floor under the feet
            // mp_warmup_start may respawn us after the first setpos: put us back
            if (!stand.ok && r.StepMs() < 2000 && (r.tick % 16) == 0)
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->spot.x, st->spot.y, st->spot.z, st->spot.yaw);
            Vector3 eye = EyePos(r.local);
            float free = FreeDist(r.local, eye, st->spot.yaw, need + 64.f);
            // feet-level line too (the bot's legs): 40 units above the floor
            Vector3 low = o; low.z += 40.f;
            float freeLow = FreeDist(r.local, low, st->spot.yaw, need + 64.f);
            bool at = stand.ok;
            if (at && free >= need + 32.f && freeLow >= need + 32.f) {
                r.Out("spot (%.0f %.0f %.0f) yaw %.0f: clear for %.0f units", o.x, o.y, o.z, st->spot.yaw, free);
                return Next;
            }
            if (r.StepMs() < 2000) return Wait;  // kicked bots may still stand in the line for a moment
            if (!strcmp(r.Param("spot", "nuke"), "nuke") && !st->mapTried) {
                st->mapTried = true;
                r.Out("spot not usable here (at=%d free=%.0f low=%.0f): loading de_nuke", at, free, freeLow);
                r.Cmd("%s", MapCmd("de_nuke").c_str());   // T52: the pinned game type / mode
                st->mapAt = GetTickCount64();
                return Wait;
            }
            char sb[192];
            r.envFail = true;                    // the spot / map, not the project
            return r.Failf("spot (%.0f %.0f %.0f) yaw %.0f not usable: at=%d (%s), clear %.0f / %.0f of %.0f units",
                           st->spot.x, st->spot.y, st->spot.z, st->spot.yaw, at, stand.Text(sb, sizeof(sb)), free, freeLow, need);
        }, 90000 });

        // 2 bots: exactly one enemy bot (SetEnemyBots)
        r.steps.push_back({ "bots", [st](Run& r) -> Res {
            if (r.First()) st->bots = {};
            int res = SetEnemyBots(r, 1, st->bots);
            if (res < 0) return r.Failf("bots: not exactly 1 enemy bot after 3 tries");
            if (!res) return Wait;
            uintptr_t pawn = 0;
            int slot = EnemySlot(r.local, pawn);
            if (!slot) return Wait;
            st->botSlot = slot;
            r.Out("enemy bot in slot %d", slot);
            return Next;
        }, 20000 });

        // 3 weapon for the current case (SelectWeapon)
        r.steps.push_back({ "weapon", [st](Run& r) -> Res {
            const RageCase& c = *st->cases[st->ci];
            if (r.First()) { if (st->onCase) st->onCase(r, *st); else OverlayCase(r, *st); }   // the overlay's case panel
            g_cfg.rage_enabled = false;
            return SelectWeapon(r, c.item, c.def, st->gave);
        }, 4000 });

        // 4 place: the player on the spot, the bot `dist` in front, both still
        r.steps.push_back({ "place", [st](Run& r) -> Res {
            const RageCase& c = *st->cases[st->ci];
            const float kDeg = 0.017453292f;
            if (r.First()) {
                g_cfg.rage_enabled = false;
                Vector3 eye0 = Vector3(st->spot.x, st->spot.y, 0.f);
                st->target = eye0 + Vector3(cosf(st->spot.yaw * kDeg), sinf(st->spot.yaw * kDeg), 0.f) * c.dist;
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->spot.x, st->spot.y, st->spot.z, st->spot.yaw);
                st->placeTries = 0; st->stillSince = 0;
                if (st->idxMode < 0) st->idxMode = 0;
                PlaceBot(r, *st, st->botSlot);
                return Wait;
            }
            uintptr_t pawn = 0;
            int slot = EnemySlot(r.local, pawn);
            if (!slot) { st->stillSince = 0; return Wait; }      // dead: respawns (mp_respawn_on_death)
            st->botSlot = slot;
            Vector3 o = GetAbsOrigin(pawn);
            if (Dist2D(o, st->target) > 32.f) {
                st->stillSince = 0;
                if (GetTickCount64() - st->lastPlace > 700) {
                    // setpos_player takes an index we could not confirm offline: try the
                    // entity slot, then slot - 1, and keep whichever moves the bot
                    if (st->placeTries >= 2 && st->placeTries % 2 == 0) st->idxMode ^= 1;
                    PlaceBot(r, *st, slot);
                }
                return Wait;
            }
            if (!st->stillSince) st->stillSince = GetTickCount64();
            // >= 600 ms still: the bot settled and the last case's recoil decayed
            if (GetTickCount64() - st->stillSince < 600) return Wait;
            return Next;
        }, 8000 });
    }

    inline void BuildRage(Run& r, bool quick) {
        auto st = std::make_shared<RageState>();
        const char* list = r.Param("cases", quick ? "ak800" : "ak300,ak800,ak1500,deagle800,awp1500");
        for (const char* p = list; *p; ) {
            const char* e = strchr(p, ',');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            for (const RageCase& c : kRageCases)
                if (strlen(c.name) == n && !strncmp(c.name, p, n)) st->cases.push_back(&c);
            p += n; if (*p == ',') ++p;
        }
        st->shots = r.ParamI("shots", quick ? 15 : 0);
        float timescale = r.ParamF("timescale", 1.f);
        int nospread = r.ParamI("nospread", 0);

        r.cleanup = { "host_timescale 1", "weapon_accuracy_nospread 0",
                      "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1" };

        PushRageSetup(r, st, timescale, nospread);

        // 5 fire N shots at it
        r.steps.push_back({ "fire", [st](Run& r) -> Res {
            const RageCase& c = *st->cases[st->ci];
            int want = st->shots > 0 ? st->shots : c.shots;
            if (r.First()) {
                st->stillSince = GetTickCount64() - 1000;   // "place" waited for it already
                ShotLog::g_tag = (int)st->ci;
                st->logStart = ShotLog::g_count;
                st->costQpc0 = g_rageQpc; st->costCalls0 = g_rageCalls; g_rageMaxQpc = 0;
                st->decQpc0 = Ragebot::g_decQpc; st->dec0 = Ragebot::g_decN; Ragebot::g_decMaxQpc = 0;
                st->aw0 = Autowall::Calls(); st->kept0 = Ragebot::g_keptPresses;
                st->hcEqN0 = Ragebot::g_hcEqN; Ragebot::g_hcEqMax = 0.f;
                st->cam0 = ViewAngles(r.client);
                g_cfg.rage_hitchance = r.Param("hc", nullptr) ? r.ParamF("hc", 0.f) : c.hc;
                g_cfg.rage_enabled = true;
            }
            int fired = 0, pending = 0;
            for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                const ShotLog::Shot& s = ShotLog::g_shots[i];
                if (s.state == ShotLog::Pending) ++pending;
                else if (s.state != ShotLog::NoFire) ++fired;
            }
            // the bot died / respawned elsewhere: stop, put it back, go on
            uintptr_t pawn = 0;
            int slot = EnemySlot(r.local, pawn);
            bool there = slot && Dist2D(GetAbsOrigin(pawn), st->target) < 32.f;
            if (!there && fired + pending < want) {
                g_cfg.rage_enabled = false;
                st->stillSince = 0;
                if (slot && GetTickCount64() - st->lastPlace > 700) PlaceBot(r, *st, slot);
                return Wait;
            }
            // back on the spot after a respawn: let it settle first (its bones still glide
            // over from the spawn for a few frames; shots then were "occlusion" misses)
            if (!there) st->stillSince = 0;
            else if (!st->stillSince) st->stillSince = GetTickCount64();
            if (there && GetTickCount64() - st->stillSince < 500 && fired + pending < want) {
                g_cfg.rage_enabled = false;
                return Wait;
            }
            // Off once enough presses are out, but never on a press tick: this step runs after
            // the tick's first CreateMove call, the game's later calls build the same command,
            // and the ragebot turned off there lets go of attack (it used to do that on the
            // press's own command: "nofire"). offpress=1 turns it off on every press tick on
            // purpose (and back on the next): the ragebot must keep those presses itself.
            bool offPress = r.ParamI("offpress", 0) != 0;
            g_cfg.rage_enabled = fired + pending < want || (Ragebot::g_pressNow && !offPress);
            if (offPress && Ragebot::g_pressNow) g_cfg.rage_enabled = false;
            if (fired < want || pending) return Wait;
            g_cfg.rage_enabled = false;
            int calls = g_rageCalls - st->costCalls0;
            double us = Profile::UsPerTick();
            RageState::Result res{};
            res.costAvg = calls ? (float)((g_rageQpc - st->costQpc0) * us / calls) : 0.f;
            res.costMax = (float)(g_rageMaxQpc * us);
            res.decN   = Ragebot::g_decN - st->dec0;
            res.decAvg = res.decN ? (float)((Ragebot::g_decQpc - st->decQpc0) * us / res.decN) : 0.f;
            res.decMax = (float)(Ragebot::g_decMaxQpc * us);
            res.awCalls = Autowall::Calls() - st->aw0;
            res.kept = Ragebot::g_keptPresses - st->kept0;
            res.hcEq = Ragebot::g_hcEqMax; res.hcEqN = Ragebot::g_hcEqN - st->hcEqN0;
            res.f2pMin = 1 << 30;
            Vector3 cam = ViewAngles(r.client);
            res.camMove = fmaxf(fabsf(cam.x - st->cam0.x), fabsf(Aimbot::AngleDiff(cam.y, st->cam0.y)));
            res.latMin = 1 << 30;
            for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                const ShotLog::Shot& s = ShotLog::g_shots[i];
                ++res.presses;
                if (s.in.found >= 0 && s.in.tick >= s.in.found) {
                    int d = s.in.tick - s.in.found;
                    res.f2pMin = d < res.f2pMin ? d : res.f2pMin; res.f2pMax = d > res.f2pMax ? d : res.f2pMax;
                    res.f2pSum += d; ++res.f2pN;
                }
                if (s.state == ShotLog::NoFire) {
                    ++res.nofire;
                    // why it did not fire (tests/Diag.hpp): the first 12 of a case, then the counts only
                    if (res.nofire <= 12 || r.ParamI("verbose", 0))
                        r.Out("  nofire: tick %d %s: %s", s.in.tick, Diag::kNoFireNames[Diag::NoFireOf(i)],
                              i < Diag::g_seen ? Diag::NoFireDetail(Diag::g_rec[i]).c_str() : "(no diagnostics)");
                    else if (res.nofire == 13) r.Out("  nofire: ... (the rest counted in the why line; verbose=1 prints all)");
                    continue;
                }
                ++res.fired;
                if (s.hc >= 0) { res.hcSum += (float)s.hc; ++res.hcN; }
                res.punchSum += s.punchLen;
                if (s.state == ShotLog::Hit) {
                    ++res.hits;
                    if (s.killed) ++res.killed;
                    else if (s.head) ++res.head;
                    res.latMin = s.latency < res.latMin ? s.latency : res.latMin;
                    res.latMax = s.latency > res.latMax ? s.latency : res.latMax;
                    res.latSum += s.latency;
                } else { ++res.misses; ++res.reasons[s.reason]; }
            }
            if (!res.hits) res.latMin = 0;
            if (!res.f2pN) res.f2pMin = 0;
            res.why = Diag::Count(st->logStart, ShotLog::g_count);
            st->results.push_back(res);
            if (r.ParamI("verbose", 0)) {
                static const char* kState[] = { "pending", "HIT", "miss", "nofire" };
                for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                    const ShotLog::Shot& s = ShotLog::g_shots[i];
                    r.Out("  shot %3d tick %d %-6s dmg %3d%s lat %d reason %-13s dist %5.0f punch (%5.2f %5.2f) centre eff/aim %d/%d spread+inacc %.4f hc %d ready %d ratio %.3f when %.3f found %d",
                          i - st->logStart, s.in.tick, kState[s.state], s.dmg, s.head ? " head" : "     ", s.latency,
                          s.state == ShotLog::Miss ? ShotLog::kReasonNames[s.reason] : "-", s.dist, s.in.punch.x, s.in.punch.y,
                          s.centreEff, s.centreAim, s.spread + s.inacc, s.hc, s.in.ready, s.in.ratio, s.in.when,
                          s.in.found >= 0 ? s.in.tick - s.in.found : -1);
                }
            }
            r.Out("%s: %d/%d hits", c.name, res.hits, res.fired);
            return Next;
        }, 0 });   // timeout set per case below

        // 6 next case
        r.steps.push_back({ "next", [st](Run& r) -> Res {
            if (++st->ci < st->cases.size()) {
                const RageCase& c = *st->cases[st->ci];
                int want = st->shots > 0 ? st->shots : c.shots;
                r.steps[5].timeoutMs = (DWORD)(want * c.interval * 2000.f) + 15000;
                r.Goto(3);
                return Wait;
            }
            return Next;
        }, 0 });

        // 7 report
        r.steps.push_back({ "report", [st, nospread, quick](Run& r) -> Res {
            r.Out("%-10s %5s %5s %6s %6s %6s | %5s %5s %6s %6s %6s %5s | %5s %6s %8s %9s | %9s %5s %7s %4s", "case", "shots", "hits", "hit%",
                  "head%", "nofire", "occl", "moved", "recoil", "spread", "resolv", "unkn", "hc%", "punch", "lat t", "cost us",
                  "dec us", "aw", "f>p", "kept");
            for (size_t k = 0; k < st->results.size(); ++k) {
                const auto& x = st->results[k];
                const RageCase& c = *st->cases[k];
                float hit = x.fired ? 100.f * x.hits / x.fired : 0.f;
                float head = x.hits > x.killed ? 100.f * x.head / (x.hits - x.killed) : 0.f;
                char hc[16]; if (x.hcN) snprintf(hc, sizeof(hc), "%.0f", x.hcSum / x.hcN); else snprintf(hc, sizeof(hc), "off");
                char lat[24]; snprintf(lat, sizeof(lat), "%d-%d", x.latMin, x.latMax);
                char cost[24]; snprintf(cost, sizeof(cost), "%.0f/%.0f", x.costAvg, x.costMax);
                char dec[24]; snprintf(dec, sizeof(dec), "%.0f/%.0f", x.decAvg, x.decMax);
                char f2p[24]; snprintf(f2p, sizeof(f2p), "%.1f/%d", x.f2pN ? x.f2pSum / x.f2pN : 0.0, x.f2pMax);
                r.Out("%-10s %5d %5d %5.0f%% %5.0f%% %6d | %5d %5d %6d %6d %6d %5d | %5s %6.2f %8s %9s | %9s %5ld %7s %4ld", c.name, x.fired, x.hits,
                      hit, head, x.nofire, x.reasons[ShotLog::ROcclusion], x.reasons[ShotLog::RMoved],
                      x.reasons[ShotLog::RRecoil], x.reasons[ShotLog::RSpread], x.reasons[ShotLog::RResolver],
                      x.reasons[ShotLog::RUnknown], hc, x.fired ? x.punchSum / x.fired : 0.f, lat, cost, dec, x.awCalls, f2p, x.kept);
            }
            r.Out("(hit signal: server hit counter %d, health fallback %d; head%% = health drop >= %d with the test damage scales, "
                  "killing hits left out; "
                  "lat t = ticks from press to hit; cost = ragebot us per CreateMove call avg/max; dec us = per decision "
                  "(one a tick) avg/max; aw = autowall calls; f>p = ticks from the target found to the press avg/max; "
                  "kept = presses the ragebot kept on a tick it was turned off)",
                  ShotLog::g_hitsBySignal[0], ShotLog::g_hitsBySignal[1], ShotLog::kHeadDrop);
            // why (tests/Diag.hpp): the presses that did not fire and the misses, by cause
            for (size_t k = 0; k < st->results.size(); ++k) {
                const auto& x = st->results[k];
                if (x.why.nofire || x.why.nf[Diag::NfServerReject])
                    r.Out("[why] %s: %s", st->cases[k]->name, Diag::NoFireWhy(x.why).c_str());
                if (Diag::MissDiagnosed(x.why)) r.Out("[why] %s: %s", st->cases[k]->name, Diag::MissWhy(x.why).c_str());
            }
            // nofire ceiling 3 % (measured 0 after the press-tick release fix; before: 1 a case = 5-14 %); nofire_max=X
            float nofireMax = r.ParamF("nofire_max", 3.f);
            float decCap = r.ParamF("dec_cap", 75.f);    // us per decision, average over the case (measured 24-32)
            for (size_t k = 0; k < st->results.size(); ++k) {
                const auto& x = st->results[k];
                const RageCase& c = *st->cases[k];
                int want = st->shots > 0 ? st->shots : c.shots;
                float hit = x.fired ? 100.f * x.hits / x.fired : 0.f;
                r.AddCheck(x.fired >= want, "%s: %d/%d shots fired and resolved", c.name, x.fired, want);
                {
                    bool ok = x.nofire * 100.f <= nofireMax * x.presses;
                    r.AddCheck(ok, "%s: presses that did not fire %d/%d (<= %.0f%%)%s%s", c.name, x.nofire, x.presses, nofireMax,
                               ok || !x.nofire ? "" : " -- why: ", ok || !x.nofire ? "" : Diag::NoFireTop3(x.why).c_str());
                }
                if (!Ragebot::g_hcVerify)   // the 2D-vs-3D check runs both tests: not the real cost
                    r.AddCheck(x.decAvg <= decCap, "%s: ragebot cost per decision %.0f us avg (<= %.0f), worst %.0f, %ld decisions",
                               c.name, x.decAvg, decCap, x.decMax, x.decN);
                if (r.ParamI("offpress", 0)) r.AddCheck(x.kept >= 1, "%s: offpress: presses kept by the ragebot %ld (>= 1)", c.name, x.kept);
                if (Ragebot::g_hcVerify && x.hcEqN)
                    r.AddCheck(x.hcEq <= 2.f, "%s: hit chance 2D vs 3D: largest difference %.1f points over %ld calls (<= 2)",
                               c.name, x.hcEq, x.hcEqN);
                if (x.hits) r.AddCheck(x.latMax <= 8, "%s: hit pairing latency %d-%d ticks (<= 8)", c.name, x.latMin, x.latMax);
                r.AddCheck(x.camMove < 0.05f, "%s: camera moved %.3f deg while firing (silent aim: < 0.05)", c.name, x.camMove);
                if (r.ParamI("rcs", 1)) {
                    float need = 0.f;
                    for (auto& t : kRageThresholds) if (!strcmp(t.name, c.name)) need = nospread ? t.nospread : t.spread;
                    r.AddCheck(hit >= need, "%s: hit rate %.0f%% (>= %.0f%%, rcs on, nospread %d)", c.name, hit, need, nospread);
                    int bad = x.reasons[ShotLog::RRecoil] + x.reasons[ShotLog::RResolver] + x.reasons[ShotLog::RUnknown];
                    int setup = x.reasons[ShotLog::ROcclusion] + x.reasons[ShotLog::RMoved];
                    r.AddCheck(bad == 0 && setup <= kRageSetupMisses,
                               "%s: misses not from spread: recoil %d, resolver %d, unknown %d (0); occlusion %d + moved %d (<= %d)",
                               c.name, x.reasons[ShotLog::RRecoil], x.reasons[ShotLog::RResolver], x.reasons[ShotLog::RUnknown],
                               x.reasons[ShotLog::ROcclusion], x.reasons[ShotLog::RMoved], kRageSetupMisses);
                }
            }
            return Next;
        }, 0 });

        if (!st->cases.empty()) {
            const RageCase& c = *st->cases[0];
            int want = st->shots > 0 ? st->shots : c.shots;
            r.steps[5].timeoutMs = (DWORD)(want * c.interval * 2000.f) + 15000;
        }
    }

    // ---- scenario "smoke": the harness' own plumbing, a few seconds ----
    inline void BuildSmoke(Run& r) {
        auto want = std::make_shared<Vector3>();
        auto orig = std::make_shared<Vector3>();
        r.steps.push_back({ "console", [want, orig](Run& r) -> Res {
            if (!r.local) return r.Failf("no local player");
            if (r.First()) {
                if (!Console::Ok()) { r.AddCheck(false, "console: ExecuteClientCmd not resolved"); return Next; }
                TestConfig(r);
                *orig = ViewAngles(r.client);
                *want = Vector3(10.f, Aimbot::AngleDiff(orig->y + 30.f, 0.f), 0.f);
                r.Cmd("setang %.2f %.2f 0", want->x, want->y);
                return Wait;
            }
            Vector3 v = ViewAngles(r.client);
            bool ok = fabsf(v.x - want->x) < 0.5f && fabsf(Aimbot::AngleDiff(v.y, want->y)) < 0.5f;
            if (!ok && r.StepMs() < 1500) return Wait;
            r.AddCheck(ok, "console: \"setang\" moved the view to (%.1f %.1f), wanted (%.1f %.1f), %llu ms",
                       v.x, v.y, want->x, want->y, (unsigned long long)r.StepMs());
            r.Cmd("setang %.2f %.2f 0", orig->x, orig->y);
            return Next;
        }, 3000 });
        r.steps.push_back({ "aimpunch", [](Run& r) -> Res {
            Vector3 p{};
            bool ok = AimPunch::Get(r.local, p);
            r.AddCheck(ok, "aimpunch: %s, punch now (%.3f %.3f)", AimPunch::Ok() ? "resolved" : "NOT resolved", p.x, p.y);
            int h = ShotLog::HitCounter(r.local);
            r.AddCheck(h >= 0, "hit counter (m_totalHitsOnServer): %d", h);
            r.AddCheck(Trace::Ok(), "engine trace: %s", Trace::Ok() ? "ok" : "off");
            // the R8 revolver can't fire with a one-tick press (hammer pull): not a ragebot gun
            r.AddCheck(!Ragebot::RageGunDef(Ragebot::kRevolverDef) && Ragebot::RageGunDef(1) && Ragebot::IsGunDef(Ragebot::kRevolverDef),
                       "ragebot guns: revolver (64) skipped, Deagle (1) used, revolver still a gun for the other features");
            return Next;
        }, 1000 });
    }

    // ---- movement helpers (bhop / antiaim scenarios) ----
    inline uint32_t Flags(uintptr_t pawn)    { return Read<uint32_t>(pawn + Movement::m_fFlags); }
    inline bool     Grounded(uintptr_t pawn) { return (Flags(pawn) & Movement::FL_ONGROUND) != 0; }
    inline Vector3  Velocity(uintptr_t pawn) { return Read<Vector3>(pawn + Movement::m_vecAbsVelocity); }
    inline float    Speed2D(const Vector3& v) { return sqrtf(v.x * v.x + v.y * v.y); }

    // ---- scenario "bhop": hold jump through the command, count jumps and grounded ticks ----
    // The run holds IN_JUMP the way the game writes a held key (Tests::Hold). Phase 1, bhop
    // off: holding jump jumps once (a jump needs a fresh press). Phase 2, bhop on (key
    // "held" through Movement::g_testHold): every landing jumps again. Per tick (one step
    // call per tick): a takeoff is the vertical speed jumping up by > 150 u/s from one tick
    // to the next and ending above 100 u/s (a landing only stops the fall at 0); grounded ticks are the ticks with FL_ONGROUND between two takeoffs.
    // Standing in place (forward=1: W held too). Parameters: secs=N (default 4).
    struct BhopState {
        ULONGLONG t0 = 0;
        float     lastVz = 0.f;
        bool      have = false;
        int       takeoffs = 0, grounded = 0, offTakeoffs = 0, jumps0 = 0;
        std::vector<int> runs;   // grounded ticks before each takeoff after the first
    };

    // A command's jump steps and button state, for the bhop trace.
    inline void JumpSteps(uintptr_t c, char* out, size_t sz) {
        out[0] = 0;
        if (!c) return;
        __try {
            CBaseUserCmdPB* base = UserCmd::Raw::Base(c);
            if (!base) return;
            auto& f = base->subtick_moves;
            int n = f.current_size, alloc = f.rep ? f.rep->allocated_size : 0;
            if (n < 0 || n > UserCmd::kMaxSteps || (n > 0 && !f.rep)) return;
            int w = snprintf(out, sz, "value %d changed %d, %d live / %d objects:", (int)((*UserCmd::Raw::Value(c) >> 1) & 1),
                             (int)((*UserCmd::Raw::Changed(c) >> 1) & 1), n, alloc);
            for (int i = 0; i < n && w > 0 && (size_t)w < sz; ++i) {
                const CSubtickMoveStep* st = f.rep->elements[i];
                if (!st) continue;
                if (st->button == UserCmd::IN_JUMP) w += snprintf(out + w, sz - w, " %s@%.2f", st->pressed ? "P" : "R", st->when);
                else w += snprintf(out + w, sz - w, " [b%llx@%.2f]", (unsigned long long)st->button, st->when);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    inline void BuildBhop(Run& r) {
        auto st = std::make_shared<BhopState>();
        float secs = r.ParamF("secs", 4.f);
        bool  fwd  = r.ParamI("forward", 0) != 0;
        r.cleanup = { "sv_autobunnyhopping 0" };
        r.steps.push_back({ "setup", [](Run& r) -> Res {
            if (!Console::Ok()) return r.Failf("console commands unavailable");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
            TestConfig(r);
            r.Cmd("sv_cheats 1; engine_no_focus_sleep 0; sv_autobunnyhopping 0");
            // the bhop / strafer spot (de_nuke, the user's pick, T43; tests/ScenariosMoveVis.hpp
            // kMoveSpotNuke): spot=x,y,z moves it, spot=here (any other map: here) stays put
            const char* sp = r.Param("spot", GameState::MapIs("de_nuke") ? "1210,-1968,-352" : "here");
            float x, y, z;
            if (strcmp(sp, "here") && sscanf_s(sp, "%f,%f,%f", &x, &y, &z) == 3) {
                r.Cmd("setpos %.1f %.1f %.1f", x, y, z);
                r.Out("move spot: setpos %.0f %.0f %.0f (spot=here keeps the player where it stands)", x, y, z);
            }
            return Next;
        }, 1000 });
        auto settle = [](Run& r) -> Res {
            Hold(0);
            if (!Grounded(r.local) || Speed2D(Velocity(r.local)) > 5.f || fabsf(Velocity(r.local).z) > 1.f) return Wait;
            return r.StepMs() > 400 ? Next : Wait;
        };
        auto track = [st](Run& r) {
            Vector3 v = Velocity(r.local);
            if (st->have && v.z - st->lastVz > 150.f && v.z > 100.f) {
                if (st->takeoffs > 0) st->runs.push_back(st->grounded);
                ++st->takeoffs;
                st->grounded = 0;
            } else if (Grounded(r.local)) {
                ++st->grounded;
            }
            st->lastVz = v.z; st->have = true;
        };
        r.steps.push_back({ "settle", settle, 5000 });
        r.steps.push_back({ "hold, bhop off", [st, track, fwd](Run& r) -> Res {
            if (r.First()) {
                g_cfg.bhop_enabled = false;
                Hold(UserCmd::IN_JUMP | (fwd ? UserCmd::IN_FORWARD : 0), fwd, fwd ? 1.f : 0.f);
                st->t0 = GetTickCount64(); st->have = false; st->takeoffs = 0; st->grounded = 0; st->runs.clear();
            }
            track(r);
            if (GetTickCount64() - st->t0 < 1500) return Wait;
            Hold(0);
            st->offTakeoffs = st->takeoffs;
            r.Out("bhop off, jump held 1.5 s: %d takeoff(s)", st->takeoffs);
            return Next;
        }, 3000 });
        r.steps.push_back({ "settle", settle, 5000 });
        r.steps.push_back({ "hold, bhop on", [st, track, secs, fwd](Run& r) -> Res {
            if (r.First()) {
                g_cfg.bhop_enabled = true;
                Movement::g_testHold = true;
                st->jumps0 = Movement::g_jumps;
                Hold(UserCmd::IN_JUMP | (fwd ? UserCmd::IN_FORWARD : 0), fwd, fwd ? 1.f : 0.f);
                st->t0 = GetTickCount64(); st->have = false; st->takeoffs = 0; st->grounded = 0; st->runs.clear();
            }
            track(r);
            if (r.ParamI("trace", 0)) {
                // per tick near the ground: the last tick's final command (jump steps, button state)
                static uintptr_t s_prev = 0;
                Vector3 v = Velocity(r.local);
                float land = Movement::PredictLandFrac(r.local, Movement::kLandHorizon);
                char js[160]; JumpSteps(s_prev, js, sizeof(js));
                if (Grounded(r.local) || land >= 0.f || Movement::g_press)
                    r.Out("  tr t%d grounded %d vz %.1f land %.2f mode %d when %.2f | last cmd: %s", r.tick, Grounded(r.local) ? 1 : 0, v.z,
                          land, Movement::g_mode, Movement::g_when, js);
                s_prev = r.ctx ? r.ctx->cmd.C() : 0;
            }
            if (GetTickCount64() - st->t0 < (ULONGLONG)(secs * 1000.f)) return Wait;
            Hold(0);
            Movement::g_testHold = false;
            g_cfg.bhop_enabled = false;
            int hist[4] = {};
            for (int g : st->runs) ++hist[g < 3 ? g : 3];
            int n = (int)st->runs.size();
            int le1 = hist[0] + hist[1];
            r.Out("bhop on, jump held %.1f s: %d takeoffs, grounded ticks per landing: 0:%d 1:%d 2:%d 3+:%d (jumps issued %d)",
                  secs, st->takeoffs, hist[0], hist[1], hist[2], hist[3], Movement::g_jumps - st->jumps0);
            r.AddCheck(st->offTakeoffs <= 1, "bhop off: holding jump jumped %d time(s) (<= 1: a jump needs a fresh press)", st->offTakeoffs);
            int want = (int)(secs * 1.2f);   // ~0.65 s per standing jump
            r.AddCheck(st->takeoffs >= want, "bhop on: %d takeoffs in %.1f s (>= %d)", st->takeoffs, secs, want);
            // Standing jumps land too slowly for the jump at the landing itself (Movement, "modern
            // jump"): measured 2026-12-04 (before the O3 rework), 3 of 5 landings left the
            // ground after 1 sampled grounded tick and 2 after 2, every run the same. 3+ means a
            // landing that did not jump again at once (the bhop missed it).
            r.AddCheck(n > 0 && hist[3] == 0 && le1 * 2 >= n,
                       "bhop on: grounded ticks per landing 0:%d 1:%d 2:%d 3+:%d (none 3+, at least half <= 1)",
                       hist[0], hist[1], hist[2], hist[3]);
            return Next;
        }, (DWORD)(secs * 1000.f) + 3000 });
        r.steps.push_back({ "settle", settle, 5000 });
    }

    // ---- scenario "antiaim": walk forward with anti-aim on and off ----
    // Stands somewhere with room ahead (the view yaw, else the first of 8 directions with
    // 400 units clear), then per case: back to the start, W held through the command for
    // 0.7 s, distance and direction of the walk. With anti-aim the command is sent with a
    // fake yaw and the movement keys / analog values rotated (UserCmd FixMovement): the
    // walk must match anti-aim off, the sent yaw must differ from the view, and the camera
    // must stay on the real angles (AntiAim::RestoreView / FixStaleCmd).
    // Measured before (ROADMAP, Anti-aim notes): 157-169 units for every mode.
    struct AaCase { const char* name; int yaw; float jitter, spin; };
    inline const AaCase kAaCases[] = {
        { "off",       AntiAim::YawNone,     0.f,   0.f },
        { "backward",  AntiAim::YawBackward, 0.f,   0.f },
        { "jitter180", AntiAim::YawJitter,   180.f, 0.f },
        { "spin45",    AntiAim::YawSpin,     0.f,   45.f },
    };
    struct AaState {
        Vector3 start{}; float yaw = 0.f;
        size_t  ci = 0;
        ULONGLONG t0 = 0, still = 0;
        OpenStart open;                             // the known start first (SpotCheck.hpp, review M7)
        Vector3 o0{};
        int     ticks = 0, aaTicks = 0;
        float   minDiff = 999.f, maxDiff = 0.f;
        long    leak0 = 0;                          // AntiAim::g_drawnLeaks at the walk's start (frames drawn with a sent angle)
        struct Res { float dist, dirErr, minDiff, maxDiff, camMove; int aaTicks, ticks; long leakFrames; };
        std::vector<Res> res;
    };

    inline void BuildAntiAim(Run& r) {
        auto st = std::make_shared<AaState>();
        r.steps.push_back({ "setup", [st](Run& r) -> Res {
            if (!Console::Ok()) return r.Failf("console commands unavailable");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
            if (!Trace::Ok()) return r.Failf("engine trace unavailable");
            TestConfig(r);
            if (r.First()) r.Cmd("sv_cheats 1; engine_no_focus_sleep 0");
            Res start = GoOpenStart(r, st->open);   // de_nuke: the rage spot; else here, on the floor
            if (start != Next) return start;
            Vector3 o = GetAbsOrigin(r.local), eye = EyePos(r.local), low = o; low.z += 40.f;
            float view = ViewAngles(r.client).y;
            // the whole hull's path (32 units wide: rays at the sides too), not only its centre line:
            // from (1443 -752) along -118 the centre lines were clear but the player slid along
            // something at its side, 12.4 deg off with anti-aim off as with every mode
            auto clear = [&](float yaw) {
                const float kDeg = 0.017453292f;
                Vector3 side(-sinf(yaw * kDeg) * 16.f, cosf(yaw * kDeg) * 16.f, 0.f);
                for (float sd : { 0.f, -1.f, 1.f })
                    if (FreeDist(r.local, eye + side * sd, yaw, 400.f) < 399.f || FreeDist(r.local, low + side * sd, yaw, 400.f) < 399.f)
                        return false;
                return true;
            };
            for (int k = 0; k < 8; ++k) {
                float yaw = Aimbot::AngleDiff(view + k * 45.f, 0.f);
                if (clear(yaw)) {
                    st->start = o; st->yaw = yaw;
                    r.Out("start (%.0f %.0f %.0f), walking along yaw %.0f, weapon def %d", o.x, o.y, o.z, yaw, r.ctx ? r.ctx->weaponDef : -1);
                    return Next;
                }
            }
            r.envFail = true;                    // the place, not the project
            return r.Failf("no direction with 400 units clear at (%.0f %.0f %.0f): stand somewhere open", o.x, o.y, o.z);
        }, 6000 });
        // 1 place: back to the start, facing the walk direction, standing still
        r.steps.push_back({ "place", [st](Run& r) -> Res {
            if (r.First()) {
                g_cfg.aa_enabled = false;
                Hold(0);
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->start.x, st->start.y, st->start.z + 4.f, st->yaw);
                st->still = 0;
                return Wait;
            }
            Vector3 o = GetAbsOrigin(r.local);
            Vector3 v = ViewAngles(r.client);
            bool ok = Dist2D(o, st->start) < 4.f && Speed2D(Velocity(r.local)) < 1.f && Grounded(r.local) &&
                      fabsf(Aimbot::AngleDiff(v.y, st->yaw)) < 0.5f;
            if (!ok && r.StepMs() > 4000)
                return r.Failf("not back at the start: %.1f units off, speed %.1f, grounded %d, yaw %.1f (want %.1f)",
                               Dist2D(o, st->start), Speed2D(Velocity(r.local)), Grounded(r.local), v.y, st->yaw);
            if (!ok && (r.tick % 64) == 0)
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->start.x, st->start.y, st->start.z + 4.f, st->yaw);
            if (!ok) { st->still = 0; return Wait; }
            if (!st->still) st->still = GetTickCount64();
            return GetTickCount64() - st->still >= 300 ? Next : Wait;
        }, 5000 });
        // 2 walk 0.7 s with this case's anti-aim
        r.steps.push_back({ "walk", [st](Run& r) -> Res {
            const AaCase& c = kAaCases[st->ci];
            if (r.First()) {
                g_cfg.aa_enabled = c.yaw != AntiAim::YawNone;
                g_cfg.aa_pitch = AntiAim::PitchDown;
                g_cfg.aa_yaw = c.yaw;
                g_cfg.aa_yaw_offset = 0.f;
                g_cfg.aa_jitter = c.jitter;
                g_cfg.aa_spin_speed = c.spin;
                st->o0 = GetAbsOrigin(r.local);
                st->t0 = GetTickCount64();
                st->ticks = st->aaTicks = 0; st->minDiff = 999.f; st->maxDiff = 0.f;
                st->leak0 = AntiAim::g_drawnLeaks;
                Hold(UserCmd::IN_FORWARD, true, 1.f, 0.f);
                KsReset();
                return Wait;
            }
            ++st->ticks;
            if (AntiAim::g_active) {
                ++st->aaTicks;
                float d = fabsf(Aimbot::AngleDiff(AntiAim::g_sentYaw, ViewAngles(r.client).y));
                st->minDiff = fminf(st->minDiff, d); st->maxDiff = fmaxf(st->maxDiff, d);
            }
            if (GetTickCount64() - st->t0 < 700) return Wait;
            Hold(0);
            Vector3 o = GetAbsOrigin(r.local);
            Vector3 d = o - st->o0;
            float dist = Speed2D(d);
            float dir = atan2f(d.y, d.x) * 57.29578f;
            Vector3 v = ViewAngles(r.client);
            AaState::Res res{ dist, fabsf(Aimbot::AngleDiff(dir, st->yaw)), st->aaTicks ? st->minDiff : 0.f, st->maxDiff,
                              fmaxf(fabsf(v.x), fabsf(Aimbot::AngleDiff(v.y, st->yaw))), st->aaTicks, st->ticks,
                              (long)(AntiAim::g_drawnLeaks - st->leak0) };
            st->res.push_back(res);
            r.Out("%-10s walked %6.1f units, direction off by %5.1f deg, sent yaw - view %5.1f..%5.1f deg (%d/%d ticks with anti-aim), camera moved %.2f deg",
                  c.name, res.dist, res.dirErr, res.minDiff, res.maxDiff, res.aaTicks, res.ticks, res.camMove);
            if (res.dist < 20.f) {
                char ks[256]; KsLine(ks, sizeof(ks));
                RoundState rs = ReadRound(r.client);   // the freeze time moves nobody (T37)
                r.Out("%-10s did not walk: %s; freeze time %s", c.name, ks, !rs.ok ? "unknown" : rs.freeze ? "ON" : "off");
            }
            return Next;
        }, 3000 });
        // 3 stop: anti-aim off once the keys are let go (SyncKeys puts the real keys back)
        r.steps.push_back({ "stop", [st](Run& r) -> Res {
            if (r.StepMs() < 200) return Wait;
            g_cfg.aa_enabled = false;
            if (++st->ci < sizeof(kAaCases) / sizeof(kAaCases[0])) { r.Goto(1); return Wait; }
            return Next;
        }, 1000 });
        // 4 checks
        r.steps.push_back({ "report", [st](Run& r) -> Res {
            if (st->res.size() != sizeof(kAaCases) / sizeof(kAaCases[0])) return r.Failf("missing results");
            float base = st->res[0].dist;
            // the speed depends on the weapon out (a scoped AWP walks ~37 units): only "it walked"
            r.AddCheck(base >= 20.f && base <= 220.f, "off: walked %.1f units in 0.7 s (20-220)", base);
            for (size_t k = 0; k < st->res.size(); ++k) {
                const auto& x = st->res[k];
                const AaCase& c = kAaCases[k];
                r.AddCheck(x.dirErr <= 10.f, "%s: walk direction off by %.1f deg (<= 10)", c.name, x.dirErr);
                r.AddCheck(x.camMove < 0.5f, "%s: camera stayed on the real angles (moved %.2f deg, < 0.5)", c.name, x.camMove);
                r.AddCheck(x.leakFrames == 0, "%s: no frame drawn with a sent angle (%ld)", c.name, x.leakFrames);
                if (!k) continue;
                r.AddCheck(fabsf(x.dist - base) <= 15.f, "%s: walked %.1f units vs %.1f with anti-aim off (within 15)", c.name, x.dist, base);
                r.AddCheck(x.aaTicks * 10 >= x.ticks * 9, "%s: anti-aim active %d/%d ticks (>= 90%%)", c.name, x.aaTicks, x.ticks);
                float want = c.yaw == AntiAim::YawSpin ? 30.f : 90.f;   // spin passes near 0 now and then
                r.AddCheck(x.maxDiff >= want, "%s: sent yaw differs from the view by up to %.1f deg (>= %.0f)", c.name, x.maxDiff, want);
            }
            return Next;
        }, 0 });
    }

    // ---- scenario "probe": where am I, how far can I see (to pick spots) ----
    inline void BuildProbe(Run& r) {
        r.steps.push_back({ "probe", [](Run& r) -> Res {
            if (!r.local) return r.Failf("no local player");
            Vector3 o = GetAbsOrigin(r.local), eye = EyePos(r.local), v = ViewAngles(r.client);
            r.Out("origin (%.1f %.1f %.1f) eye z %.1f view (%.1f %.1f)", o.x, o.y, o.z, eye.z, v.x, v.y);
            Vector3 low = o; low.z += 40.f;
            int traced = 0;                      // rays that came back with a distance (0..4000)
            for (int k = 0; k < 16; ++k) {
                float yaw = Aimbot::AngleDiff(v.y + k * 22.5f, 0.f);
                float de = FreeDist(r.local, eye, yaw, 4000.f), dl = FreeDist(r.local, low, yaw, 4000.f);
                for (float d : { de, dl }) if (std::isfinite(d) && d >= 0.f && d <= 4000.5f) ++traced;
                r.Out("  yaw %7.1f: clear %6.0f (eye) %6.0f (40u above feet)", yaw, de, dl);
            }
            // what the probe needs to be useful: a real position and a working trace
            r.AddCheck(std::isfinite(o.x) && std::isfinite(o.y) && std::isfinite(o.z) && (o.x != 0.f || o.y != 0.f || o.z != 0.f),
                       "local origin read (%.1f %.1f %.1f, finite, not 0)", o.x, o.y, o.z);
            r.AddCheck(traced == 32, "trace ran in %d/32 directions (0..4000 units)", traced);
            return Next;
        }, 1000 });
    }

    // ---- scenario "cmd": send one console line (c=... with '+' for spaces) ----
    // With no c= (a full-suite run) it sends a harmless "echo" line: the check is then that
    // the console path works (ExecuteClientCmd resolved, the line went out and was counted).
    inline void BuildCmd(Run& r) {
        r.steps.push_back({ "cmd", [](Run& r) -> Res {
            std::string c = r.Param("c", "echo MollySDK+test+cmd:+console+path+ok");
            for (char& ch : c) if (ch == '+') ch = ' ';
            if (c.empty()) return r.Failf("usage: cmd c=sv_cheats+1 (c= is empty)");
            LONG before = Console::g_count;
            bool sent = r.Cmd("%s", c.c_str());
            r.AddCheck(sent && Console::g_count - before >= 1, "sent \"%s\" (console commands sent %ld -> %ld)",
                       c.c_str(), before, (LONG)Console::g_count);
            return Next;
        }, 1000 });
    }

    // ---- scenario "stop_phys": the auto-stop's physics, no bot (~4 s) ----
    // Stands where it is (a facing with 300 units clear to the left), takes the weapon
    // (weapon=ak47 default), then per case: still, A held 0.45 s (full speed), then
    //   off:   A let go (friction only),
    //   quick / full: A still held and the ragebot's auto-stop path forced (Tests::ApplyMove,
    //          g_forceStop: Ragebot::StopPre / StopDecide / StopApply as if a target held the
    //          shot back; the ragebot itself is off, no bot needed).
    // The horizontal speed is sampled once per tick; sp[0] is the speed on the tick the stop
    // starts, sp[k] after k stopped commands. (The step runs on the first CreateMove call of
    // a tick and the later calls rebuild the same command, so the command of that tick is
    // already stopped: measured, the drop shows on the next tick's first call.)
    // Checks: the first stopped command already takes >= 30 u/s off (friction alone ~17: a
    // write one tick late shows as a friction-only first tick), Quick under 0.34 x max speed
    // within 6 ticks, Full under 5 u/s within 11, and off (friction) slower than Quick.
    struct StopPhysState {
        Vector3 start{}; float yaw = 0.f;
        int     gave = 0;
        size_t  ci = 0;
        ULONGLONG still = 0;
        OpenStart open;                       // the known start first (SpotCheck.hpp, review M7)
        float   vmax = 0.f, thr = 0.f, pre = 0.f;
        std::vector<float> sp;
        int     air = 0;
        LONG    dropped0 = 0, made0 = 0;      // UserCmd::g_stepsDropped / StepAlloc::g_made at setup
        struct Res { int mode; float pre; std::vector<float> sp; int toThr, toFive, air; std::string states; };
        std::vector<Res> res;
    };
    inline const char* kStopModeNames[] = { "off", "quick", "full" };
    struct WeaponName { const char* key; const char* item; int def; };
    inline const WeaponName kTestWeapons[] = {
        { "ak47", "weapon_ak47", 7 }, { "deagle", "weapon_deagle", 1 }, { "m4a1", "weapon_m4a1", 16 },
        { "awp", "weapon_awp", 9 }, { "ssg08", "weapon_ssg08", 40 }, { "glock", "weapon_glock", 4 },
    };
    // first tick k with sp[k] < v (-1: never)
    inline int FirstBelow(const std::vector<float>& sp, float v) {
        for (size_t k = 0; k < sp.size(); ++k) if (sp[k] < v) return (int)k;
        return -1;
    }

    inline void BuildStopPhys(Run& r) {
        auto st = std::make_shared<StopPhysState>();
        const WeaponName* wn = &kTestWeapons[0];
        for (auto& w : kTestWeapons) if (!strcmp(w.key, r.Param("weapon", "ak47"))) wn = &w;
        r.steps.push_back({ "setup", [st](Run& r) -> Res {
            if (!Console::Ok()) return r.Failf("console commands unavailable");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
            if (!Trace::Ok()) return r.Failf("engine trace unavailable");
            if (Ragebot::g_stopFail) return r.Failf("auto-stop is off in this build (see the [ragebot] auto-stop line at injection)");
            Res start = GoOpenStart(r, st->open);   // de_nuke: the rage spot; else here, on the floor
            if (start != Next) return start;
            TestConfig(r);
            r.Cmd("sv_cheats 1; engine_no_focus_sleep 0; host_timescale 1");
            st->dropped0 = UserCmd::g_stepsDropped; st->made0 = StepAlloc::g_made;
            Vector3 o = GetAbsOrigin(r.local), eye = EyePos(r.local), low = o; low.z += 40.f;
            float view = ViewAngles(r.client).y;
            for (int k = 0; k < 8; ++k) {
                float yaw = Aimbot::AngleDiff(view + k * 45.f, 0.f);
                float left = Aimbot::AngleDiff(yaw + 90.f, 0.f);
                if (FreeDist(r.local, eye, left, 300.f) >= 299.f && FreeDist(r.local, low, left, 300.f) >= 299.f) {
                    st->start = o; st->yaw = yaw;
                    r.Out("start (%.0f %.0f %.0f), facing yaw %.0f, strafing left (yaw %.0f)", o.x, o.y, o.z, yaw, left);
                    return Next;
                }
            }
            r.envFail = true;                    // the place, not the project
            return r.Failf("no facing with 300 units clear to the left at (%.0f %.0f %.0f): stand somewhere open", o.x, o.y, o.z);
        }, 6000 });
        r.steps.push_back({ "weapon", [st, wn](Run& r) -> Res { return SelectWeapon(r, wn->item, wn->def, st->gave); }, 4000 });
        // 2 place: back to the start, still
        r.steps.push_back({ "place", [st](Run& r) -> Res {
            if (r.First()) {
                Hold(0); g_forceStop = 0;
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->start.x, st->start.y, st->start.z + 4.f, st->yaw);
                st->still = 0;
                return Wait;
            }
            Vector3 o = GetAbsOrigin(r.local);
            bool ok = Dist2D(o, st->start) < 4.f && Speed2D(Velocity(r.local)) < 1.f && Grounded(r.local);
            if (!ok && (r.tick % 64) == 0)
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->start.x, st->start.y, st->start.z + 4.f, st->yaw);
            if (!ok) { st->still = 0; return Wait; }
            if (!st->still) st->still = GetTickCount64();
            if (GetTickCount64() - st->still < 300) return Wait;
            float v = 0.f;
            if (!r.ctx || !Ragebot::MaxSpeed(r.ctx->weapon, v)) return r.Failf("GetMaxSpeed of the weapon unavailable (def %d)", r.ctx ? r.ctx->weaponDef : -1);
            st->vmax = v; st->thr = Ragebot::kAccurate * v;
            return Next;
        }, 5000 });
        // 3 accelerate: A held to full speed, then the case's stop
        r.steps.push_back({ "accelerate", [st](Run& r) -> Res {
            if (r.First()) { Hold(UserCmd::IN_MOVELEFT, true, 0.f, 1.f); KsReset(); return Wait; }
            float sp = Speed2D(Velocity(r.local));
            // full speed: within 1 % of the max (or 95 % after 0.9 s)
            bool full = sp >= 0.99f * st->vmax || (r.StepMs() > 900 && sp >= 0.95f * st->vmax);
            if (r.StepMs() < 450 || !full || !Grounded(r.local)) {
                if (r.StepMs() > 1500) {
                    char ks[256]; KsLine(ks, sizeof(ks));
                    RoundState rs = ReadRound(r.client);   // the freeze time moves nobody (T37)
                    return r.Failf("did not reach full speed: %.1f of %.0f u/s (grounded %d; %s; freeze time %s)", sp, st->vmax, Grounded(r.local), ks,
                                   !rs.ok ? "unknown" : rs.freeze ? "ON" : "off");
                }
                return Wait;
            }
            st->pre = sp; st->sp.clear(); st->sp.push_back(sp); st->air = 0;
            int mode = (int)st->ci;
            if (mode == 0) Hold(0);                  // off: let go, friction only
            else { ForceStopReset(); g_forceStop = mode; }   // the key stays held: the stop overrides it
            return Next;
        }, 3000 });
        // 4 sample 16 ticks
        r.steps.push_back({ "stop", [st](Run& r) -> Res {
            st->sp.push_back(Speed2D(Velocity(r.local)));
            if (!Grounded(r.local)) ++st->air;
            if (st->sp.size() < 17) return Wait;
            StopPhysState::Res x{ (int)st->ci, st->pre, st->sp, FirstBelow(st->sp, st->thr), FirstBelow(st->sp, 5.f), st->air, "" };
            for (int i = 0; i < g_fsN; ++i) x.states += g_fsStates[i] == Ragebot::StopCounter ? 'C' : g_fsStates[i] == Ragebot::StopHold ? 'H' : '-';
            Hold(0); g_forceStop = 0;
            std::string line;
            char b[16];
            for (float v : x.sp) { snprintf(b, sizeof(b), " %.0f", v); line += b; }
            r.Out("%-5s speed after k commands (max %.0f, thr %.1f), k=0..16:%s | under thr at k=%d, under 5 at k=%d, states %s",
                  kStopModeNames[x.mode], st->vmax, st->thr, line.c_str(), x.toThr, x.toFive, x.states.empty() ? "-" : x.states.c_str());
            st->res.push_back(x);
            if (++st->ci < 3) { r.Goto(2); return Wait; }
            return Next;
        }, 2000 });
        r.steps.push_back({ "report", [st](Run& r) -> Res {
            if (st->res.size() != 3) return r.Failf("missing results");
            const auto& off = st->res[0]; const auto& q = st->res[1]; const auto& f = st->res[2];
            r.AddCheck(off.pre >= 0.95f * st->vmax && q.pre >= 0.95f * st->vmax && f.pre >= 0.95f * st->vmax,
                       "full speed before the stop: off %.0f / quick %.0f / full %.0f (>= 95%% of %.0f)", off.pre, q.pre, f.pre, st->vmax);
            for (const auto* x : { &q, &f }) {
                float d = x->sp[0] - x->sp[1];
                r.AddCheck(d >= 30.f, "%s: first stopped tick took %.1f u/s off (%.0f -> %.0f, >= 30: friction alone ~%.0f)",
                           kStopModeNames[x->mode], d, x->sp[0], x->sp[1], x->sp[0] * 5.2f / 64.f);
            }
            r.AddCheck(q.toThr >= 0 && q.toThr <= 6, "quick: under %.1f u/s (0.34 x %.0f) after %d ticks (<= 6)", st->thr, st->vmax, q.toThr);
            r.AddCheck(f.toFive >= 0 && f.toFive <= 11, "full: under 5 u/s after %d ticks (<= 11)", f.toFive);
            r.AddCheck(f.sp.back() < 5.f, "full: still %.1f u/s at the end (< 5: no overshoot back up)", f.sp.back());
            float doff = off.sp[0] - off.sp[1];
            r.AddCheck(doff < 25.f, "off: first tick after letting go took %.1f u/s off (< 25: friction only)", doff);
            r.AddCheck(off.toThr < 0 || off.toThr > q.toThr, "off (friction) under thr after %d ticks, slower than quick (%d)", off.toThr, q.toThr);
            r.AddCheck(!q.air && !f.air, "on the ground all the time (air ticks quick %d, full %d)", q.air, f.air);
            // every key change had a step object (the first stop tick needs a release and a press)
            r.AddCheck(UserCmd::g_stepsDropped == st->dropped0, "no key change lost for want of a step object (%ld dropped; step objects made %ld)",
                       (long)(UserCmd::g_stepsDropped - st->dropped0), (long)(StepAlloc::g_made - st->made0));
            return Next;
        }, 0 });
    }

    // ---- scenarios "rage_move" / "rage_moving": shooting while moving / at moving bots ----
    // Same setup as "rage" (de_nuke spot, one bot 800 units in front, test damage scales).
    // rage_move: per engagement the player strafes (A, then D, alternating) 0.4 s to full
    //   speed with the ragebot off, then the ragebot goes on (hc 50) with the key still held;
    //   the engagement ends at its press or after 64 ticks. Per press: ticks from the target
    //   being found to the press, speed at the press (the speed the ragebot judged), on the
    //   ground. Cases: off (auto-stop off), quick, full, deagle (quick), quick_aa (quick with
    //   anti-aim Backward: the keys go through the rotated path); with hit chance 0: hc0_off,
    //   hc0_quick, hc0_full, ssg_hc0 (the early stop after the SSG's bolt, MoveCase::bolt).
    // rage_moving: the player stands, the bot walks (bot_stop 0): the ragebot fires N shots;
    //   hit rate, miss reasons (lagcomp/moved), the bot's speed at the press.
    // bolt: after the engagement's first press the ragebot stays on through the weapon's
    //   cooldown; the key is let go, then the other one held again from 30 ticks before the
    //   weapon is ready, so the player runs when the early stop (kStopEarly) may start; the
    //   engagement ends at the second press.
    struct MoveCase { RageCase rc; int stop; bool aa; bool botMoves; bool bolt; };
    static_assert(std::is_standard_layout_v<MoveCase>, "MoveCase: its RageCase is reached through st->cases");
    inline const MoveCase kMoveCases[] = {
        { { "off",         "weapon_ak47",   7, 800.f, 6,  0.1f,   50.f }, 0, false, false, false },
        { { "quick",       "weapon_ak47",   7, 800.f, 10, 0.1f,   50.f }, 1, false, false, false },
        { { "full",        "weapon_ak47",   7, 800.f, 10, 0.1f,   50.f }, 2, false, false, false },
        { { "deagle",      "weapon_deagle", 1, 800.f, 8,  0.225f, 50.f }, 1, false, false, false },
        { { "quick_aa",    "weapon_ak47",   7, 800.f, 8,  0.1f,   50.f }, 1, true,  false, false },
        // hit chance 0: auto-stop alone holds the shot until under the line (off: fires running)
        { { "hc0_off",     "weapon_ak47",   7, 800.f, 6,  0.1f,   0.f  }, 0, false, false, false },
        { { "hc0_quick",   "weapon_ak47",   7, 800.f, 10, 0.1f,   0.f  }, 1, false, false, false },
        { { "hc0_full",    "weapon_ak47",   7, 800.f, 10, 0.1f,   0.f  }, 2, false, false, false },
        { { "ssg_hc0",     "weapon_ssg08",  40, 800.f, 4, 1.25f,  0.f  }, 1, false, false, true  },
        { { "walk_ak",     "weapon_ak47",   7, 800.f, 20, 0.1f,   50.f }, 1, false, true,  false },
        { { "walk_deagle", "weapon_deagle", 1, 800.f, 10, 0.225f, 50.f }, 1, false, true,  false },
    };
    // Floors for the moving bot (rage_moving), hit % of fired shots, set under what was
    // measured 2026-12-04 over 5 runs (hc 50, rcs on, spread on): walk_ak 50-75 %,
    // walk_deagle 40-60 % (10 shots: one miss is 10 %).
    struct MovingFloor { const char* name; float hit; };
    inline const MovingFloor kMovingFloors[] = { { "walk_ak", 30.f }, { "walk_deagle", 20.f } };
    // hc 0 with auto-stop (hc0_quick / hc0_full): target found -> press at most this many
    // ticks (measured 4 every time: the stop from full speed to under the line), and the hit
    // floor: measured 2026-12-04 134/140 = 96 % (AK at 800, Quick and Full alike; 95 % lower
    // bound 91 %). 60 % = 6/10: P(a false fail) 0.003 % per case at 96 %, 0.11 % at 91 %.
    // Firing while running (hc0_off) hits 0-17 %.
    inline constexpr int kMoveHc0FoundMax = 8;
    inline constexpr int kMoveHc0FloorPct = 60;

    inline const MoveCase& CaseOf(const RageState& st) { return *reinterpret_cast<const MoveCase*>(st.cases[st.ci]); }

    struct MovePress { int ci, tick, found; float speed, after, thr; bool air, stopping, pressed;
                       float pspeed; };   // pspeed: the speed after the tick the ragebot predicted (Ragebot::g_shot), -1 none
    struct MoveState {
        int eng = 0, phase = 0, key = 0;
        ULONGLONG phaseMs = 0;
        int engTick = 0, foundTick = -1;
        LONG seq0 = 0; float spEnable = 0.f; bool airEnable = false;   // at the tick the ragebot went on
        bool needAfter = false;
        float vmax = 0.f;
        LONG stopTicks0 = 0;
        int aborted = 0;                             // engagements dropped (bot gone)
        std::vector<MovePress> presses;
        // moving bot
        Vector3 botPrev{}; bool haveBot = false; float botSpeed = 0.f; int lostTicks = 0, replaced = 0, standTicks = 0;
        std::vector<std::pair<int, float>> botSpeedAt;   // (press tick, bot speed u/s)
        int lastSeq = 0;
        // bolt cases: per engagement, the second press after the cooldown (ticks: -1 = none)
        struct Bolt { int ci, first, keyBack, stopStart, ready, press; float stopSpeed; };
        Bolt bolt{};
        std::vector<Bolt> bolts;
        struct CaseRes { int engagements, presses, held, fired, hits, nofire, misses, reasons[ShotLog::RCount], air, overThr, overThrPre,
                         overThrPred, medFound, maxFound; float predErrMax, maxSpeedRatio, botSpeedAvg, distAvg; int botMovingShots; LONG stopTicks; float hc;
                         Diag::Counts why; };   // no-fire / miss reasons (tests/Diag.hpp)
        std::vector<CaseRes> res;
    };

    // Ticks until the active weapon may fire (next attack tick - tick base; <= 0 = ready, 1000 = unknown).
    inline int ReadyIn(const Run& r) {
        if (!r.ctx || !r.ctx->weapon || !r.ctx->controller || !Ragebot::m_nNextPrimaryAttackTick || !Ragebot::m_nTickBase) return 1000;
        return Read<int32_t>(r.ctx->weapon + Ragebot::m_nNextPrimaryAttackTick) - (int)Read<uint32_t>(r.ctx->controller + Ragebot::m_nTickBase);
    }

    inline void OverlayMoveCase(const Run& r, const RageState& st) {
        const MoveCase& mc = CaseOf(st);
        int want = st.shots > 0 ? st.shots : mc.rc.shots;
        float hc = r.Param("hc", nullptr) ? r.ParamF("hc", 50.f) : mc.rc.hc;
        char desc[64], params[80];
        snprintf(desc, sizeof(desc), "%s @ %.0f u, %s", mc.rc.item + 7, mc.rc.dist, mc.botMoves ? "bot walking" : "strafing");
        snprintf(params, sizeof(params), "auto-stop %s  \xC2\xB7  hc %.0f%s", kStopModeNames[mc.stop], hc, mc.aa ? "  \xC2\xB7  anti-aim" : "");
        TestOverlay::SetCase((int)st.ci, (int)st.cases.size(), mc.rc.name, desc, params, want, ShotLog::g_count);
    }

    inline void BuildMove(Run& r, bool moving) {
        auto st = std::make_shared<RageState>();
        auto ms = std::make_shared<MoveState>();
        st->onCase = OverlayMoveCase;
        const char* list = r.Param("cases", moving ? "walk_ak,walk_deagle" : "off,quick,full,deagle,quick_aa,hc0_off,hc0_quick,hc0_full,ssg_hc0");
        for (const char* p = list; *p; ) {
            const char* e = strchr(p, ',');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            for (const MoveCase& c : kMoveCases)
                if (strlen(c.rc.name) == n && !strncmp(c.rc.name, p, n)) st->cases.push_back(&c.rc);
            p += n; if (*p == ',') ++p;
        }
        st->shots = r.ParamI("shots", 0);
        r.cleanup = { "host_timescale 1", "weapon_accuracy_nospread 0", "bot_stop 1; bot_ignore_players 0",
                      "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1" };
        PushRageSetup(r, st, 1.f, 0);

        // 5 engage (strafe cases) / fire at the walking bot
        r.steps.push_back({ "engage", [st, ms](Run& r) -> Res {
            const MoveCase& mc = CaseOf(*st);
            int want = st->shots > 0 ? st->shots : mc.rc.shots;
            ULONGLONG now = GetTickCount64();
            if (r.First()) {
                ShotLog::g_tag = (int)st->ci;
                st->logStart = ShotLog::g_count;
                ms->eng = 0; ms->phase = 0; ms->phaseMs = now; ms->aborted = 0; ms->needAfter = false;
                ms->stopTicks0 = Ragebot::g_stopTicks;
                ms->haveBot = false; ms->botSpeedAt.clear(); ms->lastSeq = ShotLog::g_count; ms->replaced = 0; ms->standTicks = 0;
                st->costQpc0 = g_rageQpc; st->costCalls0 = g_rageCalls; g_rageMaxQpc = 0;
                g_cfg.rage_hitchance = r.Param("hc", nullptr) ? r.ParamF("hc", 50.f) : mc.rc.hc;
                g_cfg.rage_autostop = mc.stop;
                g_cfg.aa_enabled = mc.aa;
                g_cfg.aa_pitch = AntiAim::PitchDown; g_cfg.aa_yaw = AntiAim::YawBackward;
                g_cfg.aa_yaw_offset = 0.f; g_cfg.aa_jitter = 0.f; g_cfg.aa_spin_speed = 0.f;
                g_cfg.rage_enabled = false;
                g_cfg.rage_autoscope = r.ParamI("autoscope", 1) != 0;
                // two sniper hits per engagement: the bot must not die. ent_fire player sethealth
                // does nothing (measured: the bot stays at 100), so head damage x0.02 (as the
                // body) for the bolt cases, x0.05 (the setup's) for the others
                r.Cmd(mc.bolt ? "mp_damage_scale_ct_head 0.02; mp_damage_scale_t_head 0.02"
                              : "mp_damage_scale_ct_head 0.05; mp_damage_scale_t_head 0.05");
                float v = 0.f;
                if (!r.ctx || !Ragebot::MaxSpeed(r.ctx->weapon, v)) return r.Failf("GetMaxSpeed of the weapon unavailable");
                ms->vmax = v;
                // bot_stop 0 alone: the bot sees us and stands aiming (measured: 0/30 shots at a
                // moving bot). Ignoring players it walks its route; it is put back in front when
                // it walks out of sight or too far.
                if (mc.botMoves) { r.Cmd("bot_ignore_players 1; bot_stop 0"); ms->lostTicks = 0; }
                else {
                    Vector3 low = GetAbsOrigin(r.local); low.z += 40.f;
                    r.Out("room to strafe: left %.0f, right %.0f units", FreeDist(r.local, low, st->spot.yaw + 90.f, 600.f),
                          FreeDist(r.local, low, st->spot.yaw - 90.f, 600.f));
                }
                r.Out("%s: %s, hc %.0f, auto-stop %s%s, max speed %.0f (thr %.1f)", mc.rc.name, mc.rc.item, g_cfg.rage_hitchance,
                      kStopModeNames[mc.stop], mc.aa ? ", anti-aim Backward" : "", v, Ragebot::kAccurate * v);
                return Wait;
            }
            uintptr_t pawn = 0;
            int slot = EnemySlot(r.local, pawn);

            if (mc.botMoves) {
                // the bot's speed from its origin per tick; the press's value
                if (slot) {
                    Vector3 o = GetAbsOrigin(pawn);
                    if (ms->haveBot) ms->botSpeed = Dist2D(o, ms->botPrev) * 64.f;
                    if (ms->botSpeed > 400.f) ms->botSpeed = -1.f;   // a teleport (put back), not walking
                    ms->botPrev = o; ms->haveBot = true;
                } else ms->haveBot = false;
                if (Ragebot::g_pressNow) ms->botSpeedAt.push_back({ r.tick, slot ? ms->botSpeed : -1.f });
                int fired = 0, pending = 0;
                for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                    const ShotLog::Shot& s = ShotLog::g_shots[i];
                    if (s.state == ShotLog::Pending) ++pending; else if (s.state != ShotLog::NoFire) ++fired;
                }
                ms->lostTicks = Ragebot::g_target ? 0 : ms->lostTicks + 1;
                bool walking = slot && ms->botSpeed > 20.f;
                ms->standTicks = walking ? 0 : ms->standTicks + 1;
                if (slot && ms->standTicks > 192 && now - st->lastPlace > 1500) { PlaceBot(r, *st, slot); ++ms->replaced; ms->standTicks = 0; }
                bool tooFar = slot && Dist2D(GetAbsOrigin(pawn), GetAbsOrigin(r.local)) > 1400.f;
                if (slot && (ms->lostTicks > 40 || tooFar) && now - st->lastPlace > 1500) { PlaceBot(r, *st, slot); ++ms->replaced; ms->lostTicks = 0; }
                // shoot only while it walks: the case measures moving targets (it stops now and then)
                // (never off on a press tick: the later CreateMove calls of the tick would release it)
                g_cfg.rage_enabled = (fired + pending < want && walking) || Ragebot::g_pressNow;
                if (fired < want || pending) return Wait;
                g_cfg.rage_enabled = false;
                r.Out("%s: the bot was put back in front %d times", mc.rc.name, ms->replaced);
                r.Cmd("bot_stop 1; bot_ignore_players 0");
                return Next;
            }

            // strafe engagements
            bool there = slot && Dist2D(GetAbsOrigin(pawn), st->target) < 48.f;
            if (!there && ms->phase != 2) {
                // the bot died or was pushed: drop this engagement, put it back
                if (ms->phase == 1) ++ms->aborted;
                g_cfg.rage_enabled = false; Hold(0);
                ms->phase = 0; ms->phaseMs = now; ms->key = 0;
                if (slot && now - st->lastPlace > 700) PlaceBot(r, *st, slot);
                if (ms->aborted > want) return r.Failf("the bot keeps leaving its spot (%d engagements dropped)", ms->aborted);
                return Wait;
            }
            float sp = Speed2D(Velocity(r.local));
            if (ms->phase == 0) {
                bool leftRun = ms->eng % 2 == 0 || mc.bolt;
                if (!ms->key) {
                    // Every engagement from a set start, so the ragebot goes on with the bot in
                    // view: at the de_nuke spot the bot's head goes behind cover ~65 units to the
                    // left (measured: a fresh trace eye -> head centre hidden from eye x 1549.6,
                    // 67 units from the spot), which a left run from the spot reaches right at
                    // the 0.4 s it runs before the ragebot goes on (215-230 u/s), leaving 0-3
                    // ticks for a stop that needs 3-5: the press was held whenever it was a tick
                    // late (quick / deagle / quick_aa: held on every left run in some full runs,
                    // ssg_hc0: 0 presses). Left runs start kMoveStartR to the right of the spot
                    // (the ragebot goes on ~30 units left of it), right runs kMoveStartL to the
                    // left (on near the spot, as the alternating runs did). The bolt case runs
                    // left only; its run back toward the right after the first press ends short
                    // of the wall 81 units right of the spot. Then the weapon ready (deploy /
                    // cooldown) for the bolt case.
                    constexpr float kMoveStartR = 36.f, kMoveStartL = 70.f;
                    const float kDeg = 0.017453292f;
                    float side = (st->spot.yaw + (leftRun ? -90.f : 90.f)) * kDeg;   // yaw - 90: right
                    float d = leftRun ? kMoveStartR : kMoveStartL;
                    Vector3 start(st->spot.x + cosf(side) * d, st->spot.y + sinf(side) * d, st->spot.z);
                    Vector3 o = GetAbsOrigin(r.local);
                    if (now - ms->phaseMs < 300) return Wait;
                    if (Dist2D(o, Vector3(start.x, start.y, 0.f)) > 8.f) {
                        r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", start.x, start.y, start.z, st->spot.yaw);
                        ms->phaseMs = now;
                        return Wait;
                    }
                    if (mc.bolt && ReadyIn(r) > 0) return Wait;
                }
                if (!ms->key) {
                    ms->key = leftRun ? (int)UserCmd::IN_MOVELEFT : (int)UserCmd::IN_MOVERIGHT;
                    Hold((uint64_t)ms->key, true, 0.f, ms->key == (int)UserCmd::IN_MOVELEFT ? 1.f : -1.f);
                    ms->phaseMs = now;
                    return Wait;
                }
                bool full = sp >= 0.9f * ms->vmax && Grounded(r.local);
                if ((now - ms->phaseMs < 400 || !full) && now - ms->phaseMs < 2000) return Wait;
                // on from this tick's later CreateMove calls: the ragebot makes the tick's decision
                // there (measured: an hc 0 shot with auto-stop off is pressed on this tick, after this
                // step ran), so a press is also told by the shot counter (phase 1)
                g_cfg.rage_enabled = true;
                ms->phase = 1; ms->engTick = r.tick; ms->foundTick = -1;
                ms->seq0 = Ragebot::g_shotSeq; ms->spEnable = sp; ms->airEnable = !Grounded(r.local);
                return Wait;
            }
            if (ms->phase == 1) {
                if (Ragebot::g_target && ms->foundTick < 0) ms->foundTick = r.tick;
                if (r.ParamI("trace", 0))
                    r.Out("  tr eng %d t%d rem %d speed %.1f target %d scoped %d stopNow %d pressNow %d scopeNow %d", ms->eng, r.tick - ms->engTick,
                          ReadyIn(r), sp, Ragebot::g_target, Ragebot::m_bIsScoped ? (int)Read<bool>(r.local + Ragebot::m_bIsScoped) : -1,
                          Ragebot::g_stopNow ? 1 : 0, Ragebot::g_pressNow ? 1 : 0, Ragebot::g_scopeNow ? 1 : 0);
                bool press = Ragebot::g_pressNow;
                // pressed on the enabling tick (after the step): found and pressed there, judged at the
                // speed read on it, and this tick's read is the speed the shot left with
                bool late = !press && Ragebot::g_shotSeq != ms->seq0 && ShotLog::g_count > st->logStart;
                if (late) {
                    MovePress p{ (int)st->ci, ShotLog::g_shots[ShotLog::g_count - 1].in.tick, 0, ms->spEnable, sp,
                                 Ragebot::kAccurate * ms->vmax, ms->airEnable, false, true,
                                 ShotLog::g_shots[ShotLog::g_count - 1].in.pspeed };
                    ms->presses.push_back(p);
                    ms->needAfter = false;
                    ms->phase = 2; ms->phaseMs = now;
                    if (mc.bolt) { ms->phase = 3; ms->bolt = { (int)st->ci, p.tick, -1, -1, -1, -1, 0.f }; Hold(0); }
                    return Wait;
                }
                if (press || r.tick - ms->engTick > (mc.stop ? 64 : 40)) {   // off: shorter (less running into walls)
                    MovePress p{ (int)st->ci, r.tick, press && ms->foundTick >= 0 ? r.tick - ms->foundTick : -1, sp, -1.f,
                                 Ragebot::kAccurate * ms->vmax, !Grounded(r.local), Ragebot::g_stopNow, press,
                                 press ? Ragebot::g_shot.pspeed : -1.f };
                    ms->presses.push_back(p);
                    ms->needAfter = press;
                    // a press stays on: the game's later CreateMove calls of this tick rebuild the
                    // command, and the ragebot's off path would release attack and end the stop
                    // on it (nofire). Off from the next tick (phase 2).
                    if (!press) g_cfg.rage_enabled = false;
                    ms->phase = 2; ms->phaseMs = now;
                    if (press && mc.bolt) {
                        // the ragebot stays on through the cooldown; keys let go from the next command
                        ms->phase = 3;
                        ms->bolt = { (int)st->ci, r.tick, -1, -1, -1, -1, 0.f };
                        Hold(0);
                    }
                }
                return Wait;
            }
            if (ms->phase == 3) {
                // bolt: the weapon's cooldown after the first press, then the second press
                if (ms->needAfter) { ms->presses.back().after = sp; ms->needAfter = false; }
                MoveState::Bolt& b = ms->bolt;
                int rem = ReadyIn(r);
                if (b.keyBack < 0 && rem <= 30 && r.tick - b.first > 2) {
                    // run again (the other way: back toward the spot) so the player is at full speed
                    // when the early stop may start (kStopEarly ticks before the weapon is ready)
                    ms->key = ms->key == (int)UserCmd::IN_MOVELEFT ? (int)UserCmd::IN_MOVERIGHT : (int)UserCmd::IN_MOVELEFT;
                    Hold((uint64_t)ms->key, true, 0.f, ms->key == (int)UserCmd::IN_MOVELEFT ? 1.f : -1.f);
                    b.keyBack = r.tick;
                }
                if (r.ParamI("trace", 0))
                    r.Out("  tr +%d rem %d speed %.1f target %d scoped %d stopNow %d pressNow %d scopeNow %d en %d", r.tick - b.first, rem, sp,
                          Ragebot::g_target, Ragebot::m_bIsScoped ? (int)Read<bool>(r.local + Ragebot::m_bIsScoped) : -1, Ragebot::g_stopNow ? 1 : 0,
                          Ragebot::g_pressNow ? 1 : 0, Ragebot::g_scopeNow ? 1 : 0, g_cfg.rage_enabled ? 1 : 0);
                if (b.keyBack >= 0 && b.stopStart < 0 && Ragebot::g_stopNow) { b.stopStart = r.tick; b.stopSpeed = sp; }
                if (b.ready < 0 && rem <= 0 && r.tick - b.first > 2) b.ready = r.tick;
                bool press = Ragebot::g_pressNow;
                if (press || r.tick - b.first > 200) {
                    MovePress p{ (int)st->ci, r.tick, -1, sp, -1.f, Ragebot::kAccurate * ms->vmax, !Grounded(r.local), Ragebot::g_stopNow, press,
                                 press ? Ragebot::g_shot.pspeed : -1.f };
                    ms->presses.push_back(p);
                    ms->needAfter = press;
                    if (press) b.press = r.tick; else g_cfg.rage_enabled = false;
                    ms->bolts.push_back(b);
                    ms->phase = 2; ms->phaseMs = now;
                }
                return Wait;
            }
            // phase 2: the shot resolves, keys let go
            g_cfg.rage_enabled = false;
            if (ms->needAfter) { ms->presses.back().after = sp; ms->needAfter = false; }
            Hold(0);
            int pending = 0;
            for (int i = st->logStart; i < ShotLog::g_count; ++i) if (ShotLog::g_shots[i].state == ShotLog::Pending) ++pending;
            if (pending || now - ms->phaseMs < 150) return Wait;
            ms->key = 0; ms->phase = 0; ms->phaseMs = now;
            if (++ms->eng < want) return Wait;
            g_cfg.aa_enabled = false;
            return Next;
        }, 0 });

        // 6 results of the case, then the next one
        r.steps.push_back({ "next", [st, ms](Run& r) -> Res {
            const MoveCase& mc = CaseOf(*st);
            MoveState::CaseRes x{};
            x.engagements = mc.botMoves ? 0 : ms->eng;
            x.stopTicks = Ragebot::g_stopTicks - ms->stopTicks0;
            x.hc = g_cfg.rage_hitchance;
            std::vector<int> found;
            for (const MovePress& p : ms->presses) {
                if (p.ci != (int)st->ci) continue;
                if (!p.pressed) { ++x.held; continue; }
                ++x.presses;
                if (p.air) ++x.air;
                // the shot's speed: after the press command's own move (the next tick's read; the
                // server fires after the movement of that command). The speed the ragebot judged
                // (before it) is counted apart.
                if (p.after >= p.thr) ++x.overThr;
                if (p.speed >= p.thr) ++x.overThrPre;
                // the shot-tick prediction (the speed after the press tick, what the ragebot judges
                // since the jump-shot work): over the line, and how far it was from the real one
                if (p.pspeed >= p.thr) ++x.overThrPred;
                if (p.pspeed >= 0.f && p.after >= 0.f) x.predErrMax = fmaxf(x.predErrMax, fabsf(p.pspeed - p.after));
                if (p.found >= 0) found.push_back(p.found);
                float ratio = ms->vmax > 0.f ? p.after / ms->vmax : 0.f;
                if (ratio > x.maxSpeedRatio) x.maxSpeedRatio = ratio;
            }
            std::sort(found.begin(), found.end());
            x.medFound = found.empty() ? -1 : found[found.size() / 2];
            x.maxFound = found.empty() ? -1 : found.back();
            float distSum = 0.f, botSum = 0.f; int botN = 0;
            for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                const ShotLog::Shot& s = ShotLog::g_shots[i];
                if (mc.botMoves) ++x.presses;
                if (s.state == ShotLog::NoFire) { ++x.nofire; continue; }
                ++x.fired; distSum += s.dist;
                if (s.state == ShotLog::Hit) ++x.hits; else { ++x.misses; ++x.reasons[s.reason]; }
                for (auto& b : ms->botSpeedAt) if (b.first == s.in.tick && b.second >= 0.f) {
                    botSum += b.second; ++botN; if (b.second > 10.f) ++x.botMovingShots;
                }
            }
            x.distAvg = x.fired ? distSum / x.fired : 0.f;
            x.botSpeedAvg = botN ? botSum / botN : 0.f;
            x.why = Diag::Count(st->logStart, ShotLog::g_count);
            if (x.why.nofire) r.Out("[why] %s: %s", mc.rc.name, Diag::NoFireWhy(x.why).c_str());
            if (Diag::MissDiagnosed(x.why)) r.Out("[why] %s: %s", mc.rc.name, Diag::MissWhy(x.why).c_str());
            ms->res.push_back(x);
            if (r.ParamI("verbose", 1)) {
                static const char* kState[] = { "pending", "HIT", "miss", "nofire" };
                for (const MovePress& p : ms->presses) {
                    if (p.ci != (int)st->ci) continue;
                    const char* res = "-"; const char* why = "";
                    for (int i = st->logStart; i < ShotLog::g_count; ++i)
                        if (ShotLog::g_shots[i].in.tick == p.tick) {
                            res = kState[ShotLog::g_shots[i].state];
                            if (ShotLog::g_shots[i].state == ShotLog::Miss) why = ShotLog::kReasonNames[ShotLog::g_shots[i].reason];
                        }
                    if (p.pressed)
                        r.Out("  press tick %d: found->press %d t, speed read %.1f, predicted %.1f, shot %.1f, thr %.1f%s%s, %s %s",
                              p.tick, p.found, p.speed, p.pspeed, p.after, p.thr, p.air ? " AIR" : "", p.stopping ? " stopping" : "", res, why);
                    else r.Out("  held: no press in time (%d ticks; bolt cases: 200 for the second press), speed %.1f", mc.stop ? 64 : 40, p.speed);
                }
                if (r.ParamI("trace", 0))
                    for (int i = st->logStart; i < ShotLog::g_count; ++i)
                        r.Out("  tr shot tick %d: %s (fired tick %d)", ShotLog::g_shots[i].in.tick, kState[ShotLog::g_shots[i].state], ShotLog::g_shots[i].fireTick);
                for (const MoveState::Bolt& b : ms->bolts)
                    if (b.ci == (int)st->ci)
                        r.Out("  bolt: first press tick %d, run again %+d, stop start %+d at %.1f u/s, ready %+d, second press %+d (ticks from the first)",
                              b.first, b.keyBack - b.first, b.stopStart - b.first, b.stopSpeed, b.ready - b.first, b.press - b.first);
                if (mc.botMoves)
                    for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                        const ShotLog::Shot& s = ShotLog::g_shots[i];
                        float bs = -1.f;
                        for (auto& b : ms->botSpeedAt) if (b.first == s.in.tick) bs = b.second;
                        r.Out("  shot tick %d: %-6s %-13s dist %5.0f bot speed %5.1f hc %d", s.in.tick, kState[s.state],
                              s.state == ShotLog::Miss ? ShotLog::kReasonNames[s.reason] : "-", s.dist, bs, s.hc);
                    }
            }
            r.Out("%s: %d presses, %d/%d hits, held %d, stop ticks %ld", mc.rc.name, x.presses, x.hits, x.fired, x.held, (long)x.stopTicks);
            g_cfg.rage_enabled = false; g_cfg.aa_enabled = false; Hold(0);
            if (++st->ci < st->cases.size()) {
                const MoveCase& n = CaseOf(*st);
                int want = st->shots > 0 ? st->shots : n.rc.shots;
                r.steps[5].timeoutMs = n.botMoves ? (DWORD)(want * n.rc.interval * 4000.f) + 30000 : (DWORD)want * 4000 + 15000;
                r.Goto(3);
                return Wait;
            }
            return Next;
        }, 0 });

        // 7 report
        r.steps.push_back({ "report", [st, ms](Run& r) -> Res {
            r.Out("%-12s %5s %5s %5s %5s %6s %5s | %5s %5s %6s %6s %5s | %5s %5s %7s %5s %5s %6s %7s", "case", "eng", "press", "held", "hits", "hit%",
                  "nofir", "occl", "moved", "recoil", "spread", "unkn", "f>p", "max", "spd/max", ">thr", "air", "botspd", "stop t");
            for (size_t k = 0; k < ms->res.size(); ++k) {
                const auto& x = ms->res[k];
                const MoveCase& mc = *reinterpret_cast<const MoveCase*>(st->cases[k]);
                float hit = x.fired ? 100.f * x.hits / x.fired : 0.f;
                r.Out("%-12s %5d %5d %5d %5d %5.0f%% %5d | %5d %5d %6d %6d %5d | %5d %5d %7.2f %2d/%-2d %5d %6.0f %7ld", mc.rc.name, x.engagements,
                      x.presses, x.held, x.hits, hit, x.nofire, x.reasons[ShotLog::ROcclusion], x.reasons[ShotLog::RMoved],
                      x.reasons[ShotLog::RRecoil], x.reasons[ShotLog::RSpread], x.reasons[ShotLog::RUnknown], x.medFound, x.maxFound,
                      x.maxSpeedRatio, x.overThr, x.overThrPre, x.air, x.botSpeedAvg, (long)x.stopTicks);
            }
            r.Out("(eng = strafe engagements, held = no press within 64 ticks, f>p = ticks from target found to the press (median), "
                  "spd/max = highest shot speed / max speed, >thr = shots / judged speeds at or over 0.34 x max, botspd = the bot's average speed at the shots, u/s)");
            for (size_t k = 0; k < ms->res.size(); ++k) {
                const auto& x = ms->res[k];
                const MoveCase& mc = *reinterpret_cast<const MoveCase*>(st->cases[k]);
                int want = st->shots > 0 ? st->shots : mc.rc.shots;
                float hit = x.fired ? 100.f * x.hits / x.fired : 0.f;
                // the standing floors before they became binomial (kept: rage_move's own
                // hc 50 shots, not the rage scenario's hc 0 spray)
                const char* fl = mc.rc.def == 1 ? "deagle800" : "ak800";
                float floor = mc.rc.def == 1 ? 20.f : 35.f;
                r.AddCheck(x.air == 0, "%s: no press in the air (%d)", mc.rc.name, x.air);
                {
                    bool ok = x.nofire * 4 <= (x.presses > 0 ? x.presses : 1);
                    std::string why = ok || !x.nofire ? std::string() : " -- why: " + Diag::NoFireTop3(x.why);
                    r.AddCheck(ok, "%s: presses that did not fire %d/%d (<= 25%%)%s", mc.rc.name, x.nofire, x.presses, why.c_str());
                }
                if (mc.botMoves) {
                    float need = 0.f;
                    for (auto& f : kMovingFloors) if (!strcmp(f.name, mc.rc.name)) need = f.hit;
                    r.AddCheck(x.fired >= want, "%s: %d/%d shots fired and resolved", mc.rc.name, x.fired, want);
                    r.AddCheck(x.botMovingShots * 2 >= x.fired, "%s: the bot was moving (> 10 u/s) at %d/%d shots (>= half)", mc.rc.name, x.botMovingShots, x.fired);
                    r.AddCheck(hit >= need, "%s: hit rate %.0f%% at the walking bot (>= %.0f%%)", mc.rc.name, hit, need);
                    continue;
                }
                bool hc0 = !(x.hc > 0.f);
                if (mc.stop == 0 && !hc0) {
                    r.AddCheck(x.overThr == 0 && x.overThrPre == 0, "%s: no press while running (%d presses in %d engagements, %d/%d at or over 0.34 x max: hc %.0f holds the moving gun)",
                               mc.rc.name, x.presses, x.engagements, x.overThr, x.overThrPre, x.hc);
                    continue;
                }
                if (mc.stop == 0) {
                    // hit chance 0, auto-stop off: nothing holds the shot, it fires running
                    r.AddCheck(x.presses * 4 >= x.engagements * 3, "%s: %d presses in %d engagements (>= 75%%: hc 0 without auto-stop fires running)",
                               mc.rc.name, x.presses, x.engagements);
                    r.AddCheck(x.presses > 0 && x.overThrPre == x.presses, "%s: every press judged at or over 0.34 x max speed (%d/%d: not held, not stopped)",
                               mc.rc.name, x.overThrPre, x.presses);
                    r.AddCheck(x.stopTicks == 0, "%s: no auto-stop tick (%ld)", mc.rc.name, (long)x.stopTicks);
                    continue;
                }
                r.AddCheck(x.presses * 4 >= x.engagements * 3, "%s: %d presses in %d engagements (>= 75%%: the stop lets it fire)", mc.rc.name, x.presses, x.engagements);
                r.AddCheck(x.overThr == 0, "%s: every shot under the accuracy line (%d at or over 0.34 x max speed, highest %.2f x max; judged over it: %d)",
                           mc.rc.name, x.overThr, x.maxSpeedRatio, x.overThrPre);
                if (hc0) {
                    // nothing but auto-stop holds an hc 0 shot: the speed it judged must be under the line too.
                    // Since the shot-tick prediction it judges the speed after the press tick's own move
                    // (Ragebot::ShotInfo::pspeed), so a press may come one tick earlier than the speed read
                    // at CreateMove (counted apart: "read over").
                    r.AddCheck(x.overThrPred == 0, "%s: hc 0: every press judged (predicted speed after the tick) under the accuracy line (%d at or over 0.34 x max; read over it at CreateMove: %d)",
                               mc.rc.name, x.overThrPred, x.overThrPre);
                    r.AddCheck(x.predErrMax <= 6.f, "%s: hc 0: predicted speed after the press tick within 6 u/s of the real one (worst %.1f)", mc.rc.name, x.predErrMax);
                    r.AddCheck(x.maxFound >= 0 && x.maxFound <= kMoveHc0FoundMax, "%s: hc 0: target found -> press %d ticks at most (<= %d), median %d",
                               mc.rc.name, x.maxFound, kMoveHc0FoundMax, x.medFound);
                } else
                    r.AddCheck(x.medFound >= 0 && x.medFound <= 8, "%s: target found -> press median %d ticks (<= 8), max %d", mc.rc.name, x.medFound, x.maxFound);
                if (mc.bolt) {
                    // the early stop: it starts before the weapon is ready (up to kStopEarly ticks), so
                    // the second press comes as soon as the weapon is. Judged over the engagements
                    // whose stop started while running (one that lost the bot or met a wall is not)
                    int n = 0, valid = 0, early = 0, prompt = 0; int lo = 999, hi = -999, plo = 999, phi = -999;
                    for (const MoveState::Bolt& b : ms->bolts) {
                        if (b.ci != (int)k) continue;
                        ++n;
                        if (b.stopStart < 0 || b.stopSpeed < Ragebot::kAccurate * ms->vmax || b.ready < 0 || b.press < 0) continue;
                        ++valid;
                        int d = b.ready - b.stopStart, pd = b.press - b.ready;
                        lo = d < lo ? d : lo; hi = d > hi ? d : hi; plo = pd < plo ? pd : plo; phi = pd > phi ? pd : phi;
                        if (d >= 1 && d <= Ragebot::kStopEarly + 1) ++early;
                        if (pd <= 3) ++prompt;   // a stop started at the ready tick presses 5 later
                    }
                    r.AddCheck(valid * 2 >= x.engagements && valid > 0, "%s: %d/%d engagements ran into the cooldown's stop (>= half; %d reached the cooldown)",
                               mc.rc.name, valid, x.engagements, n);
                    r.AddCheck(valid > 0 && early == valid, "%s: early stop: started 1-%d ticks before the weapon was ready in %d/%d (ready - start %d..%d)",
                               mc.rc.name, Ragebot::kStopEarly + 1, early, valid, lo, hi);
                    r.AddCheck(valid > 0 && prompt == valid, "%s: second press <= 3 ticks after the weapon is ready in %d/%d (%d..%d; a stop from the ready tick: 5)",
                               mc.rc.name, prompt, valid, plo, phi);
                    continue;   // no hit floor: 6-8 shots are too few for a useful one (measured 4/6 - 6/6)
                }
                if (hc0) {
                    const int need = mc.rc.def == 1 ? 0 : (x.fired * kMoveHc0FloorPct + 99) / 100;
                    r.AddCheck(x.hits >= need, "%s: hc 0: %d/%d hits (>= %d, binomial floor %d%%)", mc.rc.name, x.hits, x.fired, need, kMoveHc0FloorPct);
                    continue;
                }
                r.AddCheck(hit >= floor, "%s: hit rate %.0f%% (>= %.0f%%, the standing %s floor)", mc.rc.name, hit, floor, fl);
            }
            return Next;
        }, 0 });

        if (!st->cases.empty()) {
            const MoveCase& c = *reinterpret_cast<const MoveCase*>(st->cases[0]);
            int want = st->shots > 0 ? st->shots : c.rc.shots;
            r.steps[5].timeoutMs = c.botMoves ? (DWORD)(want * c.rc.interval * 4000.f) + 30000 : (DWORD)want * 4000 + 15000;
        }
    }

    // ---- "visible" as the ragebot judges it (T69) ----
    // A selected hitbox centre (multipoint aside) that the eye sees AND whose centre line meets
    // the aimed group first (Ragebot::GroupOk's head / neck rule, B5 / T64; the client capsules
    // of this tick). A bot whose head line meets the neck / back first (facing away, or the
    // ~10 ticks of hit reaction after each hit, when the head dips) has a visible head the
    // ragebot does not shoot: with head-only hitboxes it is no candidate, and the target rules
    // (rage_pick "best visible", rage_settings tgt_*) must not expect it chosen. Not a copy of
    // GroupOk (which counts g_groupRejects): FirstCapsule + LineGroupOk directly.
    inline bool RuleShootable(uintptr_t local, uintptr_t pawn, const Vector3& eye, int tick) {
        Ragebot::Point pts[Ragebot::kMaxPoints];
        int n = Ragebot::BuildPoints(pawn, eye, false, pts, Ragebot::kMaxPoints, tick);
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int nc = Skeleton::HitboxPointsAt(pawn, tick, caps, Skeleton::kMaxBoxes);
        for (int i = 0; i < n; ++i) {
            if (!Visibility::PointVisible(local, eye, pts[i].pos, pawn)) continue;
            if (Ragebot::g_dbgAnyGroup) return true;
            Vector3 d = pts[i].pos - eye;
            float len = d.Length();
            int hg = pts[i].group;
            if (nc > 0 && len > 1.f) {
                int f = Ragebot::FirstCapsule(eye, d * (1.f / len), len + 1.f, caps, nc);
                if (f >= 0) hg = caps[f].group;
            }
            if (Ragebot::LineGroupOk(Ragebot::AimGroup(pts[i].hitbox), hg)) return true;
        }
        return false;
    }

    // ---- scenario "rage_settings": every ragebot setting does what it says ----
    // Setup as "rage" (de_nuke spot, one bot `dist` in front, test damage scales). Each case
    // sets the config from code (TestConfig, then the case's rage_* fields) and runs the
    // ragebot for a time window or a number of shots; tests/README.md lists the checks.
    // Auto-stop (rage_autostop 0/1/2) is covered by rage_move, not here.
    enum SetKind : int { KHc, KHitbox, KRcs, KFov, KAutofire, KCover, KScope, KTarget };
    struct SetCase { RageCase rc; int kind; float a, b; int ms; int nospread; };
    static_assert(std::is_standard_layout_v<SetCase>, "SetCase: its RageCase is reached through st->cases");
    // rc.shots: shots that end the window early (0 = the window only); ms: the window.
    inline const SetCase kSetCases[] = {
        { { "hc0",        "weapon_ak47",  7,  800.f, 0,  0.1f, 0.f  }, KHc,       0.f,  0.f, 1500, 0 },
        { { "hc30",       "weapon_ak47",  7,  800.f, 0,  0.1f, 30.f }, KHc,       30.f, 0.f, 1500, 0 },
        { { "hc60",       "weapon_ak47",  7,  800.f, 0,  0.1f, 60.f }, KHc,       60.f, 0.f, 1500, 0 },
        { { "hc90",       "weapon_ak47",  7,  800.f, 0,  0.1f, 90.f }, KHc,       90.f, 0.f, 1500, 0 },
        { { "box_head",   "weapon_ak47",  7,  800.f, 8,  0.1f, 0.f  }, KHitbox,   0x01, 0.f, 3000, 1 },
        { { "box_body",   "weapon_ak47",  7,  800.f, 8,  0.1f, 0.f  }, KHitbox,   0x1C, 0.f, 3000, 1 },
        { { "rcs_on",     "weapon_ak47",  7,  800.f, 10, 0.1f, 0.f  }, KRcs,      1.f,  0.f, 3000, 1 },
        { { "rcs_off",    "weapon_ak47",  7,  800.f, 10, 0.1f, 0.f  }, KRcs,      0.f,  0.f, 3000, 1 },
        { { "fov10",      "weapon_ak47",  7,  800.f, 0,  0.1f, 0.f  }, KFov,      10.f, 0.f, 800,  0 },
        { { "fov60",      "weapon_ak47",  7,  800.f, 0,  0.1f, 0.f  }, KFov,      60.f, 0.f, 800,  0 },
        { { "nofire",     "weapon_ak47",  7,  800.f, 0,  0.1f, 0.f  }, KAutofire, 0.f,  0.f, 800,  0 },
        { { "mp_off",     "weapon_ak47",  7,  800.f, 0,  0.1f, 0.f  }, KCover,    0.f,  90.f, 800, 0 },
        { { "mp_on_s20",  "weapon_ak47",  7,  800.f, 0,  0.1f, 0.f  }, KCover,    1.f,  20.f, 800, 0 },
        { { "mp_on_s90",  "weapon_ak47",  7,  800.f, 0,  0.1f, 0.f  }, KCover,    1.f,  90.f, 800, 0 },
        { { "scope_off",  "weapon_ssg08", 40, 1500.f, 0, 1.25f, 60.f }, KScope,   0.f,  0.f, 1500, 0 },
        { { "scope_on",   "weapon_ssg08", 40, 1500.f, 2, 1.25f, 60.f }, KScope,   1.f,  0.f, 4000, 0 },
        { { "tgt_fov",    "weapon_ak47",  7,  900.f, 6,  0.1f, 0.f  }, KTarget,   0.f,  1.f, 1500, 0 },
        { { "tgt_dist",   "weapon_ak47",  7,  900.f, 0,  0.1f, 0.f  }, KTarget,   1.f,  0.f, 600,  0 },
        { { "tgt_health", "weapon_ak47",  7,  900.f, 0,  0.1f, 0.f  }, KTarget,   2.f,  0.f, 600,  0 },
        { { "tgt_cycle",  "weapon_ak47",  7,  900.f, 6,  0.1f, 0.f  }, KTarget,   3.f,  1.f, 1500, 0 },
    };
    inline const SetCase& SetOf(const RageState& st, size_t k) { return *reinterpret_cast<const SetCase*>(st.cases[k]); }

    struct SetRes {
        int ticks, found, surface, boxOut, mismatch, presses, fired, hits, headHits, bodyHits, killed, misses, recoil;
        int hcBelow, hcMin, scopes, scopedTicks, alt, trans, hpLine, hpSide; bool skipped; char note[96];
    };
    struct SetState {
        std::vector<SetRes> res;
        SetRes cur{};
        int phase = 0; ULONGLONG phaseMs = 0, winMs = 0; bool done = false;
        LONG shots0 = 0, scopes0 = 0;
        // cover (multipoint): the player's lateral offset from the spot, found once
        int coverTried = 0, coverCands = 0; bool coverOk = false; float coverS = 0.f, coverF = 0.f;
        // target cases: the bot on the line (lowest enemy slot, step "place") and the side bot
        int sideSlot = 0; Vector3 sidePos{}; ULONGLONG sideAdd = 0, sidePlace = 0, sideStill = 0;
        bool freshTried = false;            // this case already sent the bot to a new life (bot_kill)
    };

    inline const char* kSetBoxNames(int mask) { return mask == 1 ? "head" : mask == 0x1C ? "chest+stomach+pelvis" : "?"; }

    // Visibility of the head points of `pawn` from `eye`: 1 = a capsule centre visible,
    // 2 = a surface point at head scale 20 visible, 4 = one at scale 90 (multipoint's points,
    // Ragebot::BuildPoints, head only). Changes g_cfg's head scale / hitboxes (the run's copy).
    inline int HeadPointsSeen(uintptr_t local, uintptr_t pawn, const Vector3& eye) {
        Ragebot::Point pts[Ragebot::kMaxPoints];
        int out = 0;
        g_cfg.rage_hitboxes = 0x01;
        int n = Ragebot::BuildPoints(pawn, eye, false, pts, Ragebot::kMaxPoints);
        for (int i = 0; i < n; ++i) if (Visibility::PointVisible(local, eye, pts[i].pos, pawn)) { out |= 1; break; }
        if (out) return out;
        const float scales[2] = { 20.f, 90.f };
        for (int s = 0; s < 2; ++s) {
            g_cfg.rage_head_scale = scales[s];
            n = Ragebot::BuildPoints(pawn, eye, true, pts, Ragebot::kMaxPoints);
            for (int i = 0; i < n; ++i) if (Visibility::PointVisible(local, eye, pts[i].pos, pawn)) { out |= 2 << s; break; }
        }
        return out;
    }

    // Is `e` a standing eye position on the floor of the spot, reachable from `from`?
    inline bool EyeSpotOk(uintptr_t local, const Vector3& from, const Vector3& e) {
        uintptr_t hit = 0;
        if (Trace::Ray(local, from, e, Trace::kMaskShot, 3, 0.f, hit) < 0.999f) return false;
        Vector3 kf = from, ke = e; kf.z -= 24.f; ke.z -= 24.f;
        if (Trace::Ray(local, kf, ke, Trace::kMaskShot, 3, 0.f, hit) < 0.999f) return false;
        Vector3 down = e; down.z -= 100.f;
        float f = Trace::Ray(local, e, down, Trace::kMaskShot, 3, 0.f, hit) * 100.f;
        return f > 60.f && f < 68.f;   // the floor ~64 units under the eye (standing)
    }

    inline void OverlaySetCase(const Run& r, const RageState& st) {
        const SetCase& c = SetOf(st, st.ci);
        char desc[64], params[80];
        snprintf(desc, sizeof(desc), "%s @ %.0f u", c.rc.item + 7, c.rc.dist);
        snprintf(params, sizeof(params), "kind %d  \xC2\xB7  %.0f / %.0f  \xC2\xB7  nospread %d", c.kind, c.a, c.b, c.nospread);
        TestOverlay::SetCase((int)st.ci, (int)st.cases.size(), c.rc.name, desc, params, c.rc.shots, ShotLog::g_count);
    }

    inline void BuildSettings(Run& r) {
        auto st = std::make_shared<RageState>();
        auto ss = std::make_shared<SetState>();
        st->onCase = OverlaySetCase;
        const char* list = r.Param("cases", "all");
        bool all = !strcmp(list, "all");
        for (const SetCase& c : kSetCases) {
            if (all) { st->cases.push_back(&c.rc); continue; }
            for (const char* p = list; *p; ) {
                const char* e = strchr(p, ',');
                size_t n = e ? (size_t)(e - p) : strlen(p);
                if (strlen(c.rc.name) == n && !strncmp(c.rc.name, p, n)) st->cases.push_back(&c.rc);
                p += n; if (*p == ',') ++p;
            }
        }
        r.cleanup = { "host_timescale 1", "weapon_accuracy_nospread 0",
                      "mp_damage_scale_ct_head 1; mp_damage_scale_t_head 1; mp_damage_scale_ct_body 1; mp_damage_scale_t_body 1" };
        PushRageSetup(r, st, 1.f, 0);

        // 5 the case
        r.steps.push_back({ "case", [st, ss](Run& r) -> Res {
            const SetCase& c = SetOf(*st, st->ci);
            const float kDeg = 0.017453292f;
            Vector3 fwd(cosf(st->spot.yaw * kDeg), sinf(st->spot.yaw * kDeg), 0.f), perp(-fwd.y, fwd.x, 0.f);
            SetRes& x = ss->cur;
            if (r.First()) {
                x = SetRes{}; x.hcMin = 101;
                ss->phase = 0; ss->phaseMs = GetTickCount64();
                g_cfg.rage_enabled = false;
                r.Cmd("weapon_accuracy_nospread %d", c.nospread);
                // the bot must last the case (head hits take ~7 with the test damage scales; a
                // bot that dies mid-window respawns out of sight). ent_fire player sethealth does
                // nothing (measured: the bot stays at 100): head damage x0.02 instead (~3 an AK
                // head hit), except for the hitbox cases: ShotLog tells a head hit by a health
                // drop >= kHeadDrop (5), which needs the setup's x0.05. The cleanup puts 1 back.
                r.Cmd(c.kind == KHitbox ? "mp_damage_scale_ct_head 0.05; mp_damage_scale_t_head 0.05"
                                        : "mp_damage_scale_ct_head 0.02; mp_damage_scale_t_head 0.02");
                // Health only comes back with a new life, and it runs out over the cases (box_head:
                // 8 head hits x ~7 = 56; measured a kill mid-case, the bot respawned out of sight:
                // target on 25-38 of 192 ticks, 5-7 presses of 8). A bot under kFreshHp goes into the
                // case with a new life: bot_kill, then the "place" step again (it waits for the
                // respawn). Not for the target cases: the health mode follows tgt_fov's damage.
                constexpr int kFreshHp = 60;
                uintptr_t bp = 0;
                int hp = (c.kind != KTarget && EnemySlot(r.local, bp)) ? Read<int32_t>(bp + EO::m_iHealth) : 100;
                if (hp < kFreshHp && !ss->freshTried) {
                    ss->freshTried = true;
                    for (size_t k = 0; k < r.steps.size(); ++k) {
                        if (strcmp(r.steps[k].name, "place") != 0) continue;
                        r.Out("%s: the bot has %d health (< %d): a new life first (bot_kill, placed again)", c.rc.name, hp, kFreshHp);
                        r.Cmd("bot_kill");
                        r.Goto(k);
                        return Wait;
                    }
                }
                ss->freshTried = false;
                if (c.kind == KHitbox && bp) {
                    // armor / helmet change a hit's health drop (ShotLog tells head from body by it)
                    int helmet = -1;
                    if (Autowall::detail::m_pItemServices && Autowall::detail::m_bHasHelmet) {
                        uintptr_t is = Read<uintptr_t>(bp + Autowall::detail::m_pItemServices);
                        if (is) helmet = Read<bool>(is + Autowall::detail::m_bHasHelmet) ? 1 : 0;
                    }
                    r.Out("%s: bot health %d armor %d helmet %d", c.rc.name, hp, Read<int32_t>(bp + EO::m_ArmorValue), helmet);
                }
            }
            uintptr_t pawn = 0;
            int lineSlot = EnemySlot(r.local, pawn);
            // ---- phase 0: preparation per kind ----
            if (ss->phase == 0) {
                if (c.kind == KCover) {
                    // search where the player can stand (sideways s, forward f from the spot)
                    // so that the bot's head centre is hidden, the scale-90 surface points are
                    // visible and the scale-20 ones are not, the same 0.5 units either side
                    // (a little sway); one forward row per tick
                    static const float kRows[] = { 0.f, -100.f, 100.f, -200.f, 200.f, 300.f, 400.f, 500.f, -300.f };
                    const int nRows = (int)(sizeof(kRows) / sizeof(kRows[0]));
                    if (!ss->coverOk && ss->coverTried < nRows) {
                        if (!pawn) return Wait;
                        float f = kRows[ss->coverTried++];
                        Vector3 eye0 = EyePos(r.local);
                        for (int k = 1; k <= 600 && !ss->coverOk; ++k) {
                            for (int sg = -1; sg <= 1 && !ss->coverOk; sg += 2) {
                                float sd = 0.5f * (float)(k * sg);
                                Vector3 e = eye0 + fwd * f + perp * sd;
                                if (HeadPointsSeen(r.local, pawn, e) != 4) continue;
                                ++ss->coverCands;
                                if (HeadPointsSeen(r.local, pawn, e + perp * 0.5f) != 4 || HeadPointsSeen(r.local, pawn, e - perp * 0.5f) != 4) continue;
                                if (!EyeSpotOk(r.local, eye0, e)) continue;
                                ss->coverOk = true; ss->coverS = sd; ss->coverF = f;
                            }
                        }
                        if (!ss->coverOk && ss->coverTried < nRows) return Wait;
                        r.Out("cover search: %s (forward %.0f, sideways %.1f units; %d candidate positions)", ss->coverOk ? "found" : "none",
                              ss->coverF, ss->coverS, ss->coverCands);
                    }
                    if (!ss->coverOk) {
                        x.skipped = true;
                        snprintf(x.note, sizeof(x.note), "no spot with the head half behind cover found");
                        ss->phase = 3; return Wait;
                    }
                    Vector3 o = Vector3(st->spot.x, st->spot.y, st->spot.z) + fwd * ss->coverF + perp * ss->coverS;
                    r.Cmd("setpos %.2f %.2f %.1f; setang 0 %.1f 0", o.x, o.y, o.z, st->spot.yaw);
                    ss->phase = 1; ss->phaseMs = GetTickCount64();
                    return Wait;
                }
                if (c.kind == KFov) r.Cmd("setang 0 %.1f 0", st->spot.yaw + 30.f);   // the bot 30 deg off the crosshair
                if (c.kind == KTarget) { ss->phase = 2; ss->phaseMs = GetTickCount64(); return Wait; }
                ss->phase = 1; ss->phaseMs = GetTickCount64();
                return Wait;
            }
            // ---- phase 2: target cases: a second bot to the side, 400 units out ----
            if (ss->phase == 2) {
                int team = Read<uint8_t>(r.local + EO::m_iTeamNum);
                int side = 0; uintptr_t sp = 0;
                for (int i = 1; i <= 64; ++i) {
                    uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                    if (p && p != r.local && i != lineSlot && Read<uint8_t>(p + EO::m_iTeamNum) != team && IsAlive(p)) { side = i; sp = p; break; }
                }
                if (!side) {
                    // the quota, not bot_add (SetEnemyBots: bot_add gave an extra bot, T64)
                    if (GetTickCount64() - ss->sideAdd > 2000) { ss->sideAdd = GetTickCount64(); r.Cmd("bot_quota_mode normal; bot_join_team %s; bot_quota 2", team == 2 ? "ct" : "t"); }
                    return Wait;
                }
                if (ss->sideSlot != side || ss->sidePos.IsZero()) {
                    ss->sideSlot = side;
                    // 400 units out, 48 to the side (the side with room), off the line to the other bot
                    Vector3 eye0 = EyePos(r.local);
                    float sgn = 1.f;
                    for (int k = 0; k < 2; ++k) {
                        float sg = k ? -1.f : 1.f;
                        Vector3 p = eye0 + fwd * 400.f + perp * (48.f * sg);
                        Vector3 pk = p; pk.z -= 24.f; Vector3 ek = eye0; ek.z -= 24.f; uintptr_t hit = 0;
                        if (Trace::Ray(r.local, eye0, p + perp * (24.f * sg), Trace::kMaskShot, 3, 0.f, hit) >= 0.999f &&
                            Trace::Ray(r.local, ek, pk + perp * (24.f * sg), Trace::kMaskShot, 3, 0.f, hit) >= 0.999f) { sgn = sg; break; }
                    }
                    ss->sidePos = Vector3(st->spot.x, st->spot.y, 0.f) + fwd * 400.f + perp * (48.f * sgn);
                    ss->sidePlace = 0;
                }
                Vector3 o = GetAbsOrigin(sp);
                if (Dist2D(o, ss->sidePos) > 24.f) {
                    ss->sideStill = 0;
                    if (GetTickCount64() - ss->sidePlace > 700) {
                        int idx = st->idxMode == 1 ? side - 1 : side;
                        r.Cmd("setpos_player %d %.1f %.1f %.1f 256", idx, ss->sidePos.x, ss->sidePos.y, st->spot.z + 16.f);
                        ss->sidePlace = GetTickCount64();
                    }
                    return Wait;
                }
                if (!ss->sideStill) ss->sideStill = GetTickCount64();
                if (GetTickCount64() - ss->sideStill < 500) return Wait;
                ss->phase = 1; ss->phaseMs = GetTickCount64();
                return Wait;
            }
            // ---- phase 1: settle, then the window ----
            if (ss->phase == 1) {
                if (GetTickCount64() - ss->phaseMs < (c.kind == KCover ? 400u : 100u)) return Wait;
                TestConfig(r);
                g_cfg.rage_hitchance = c.rc.hc;
                switch (c.kind) {
                    case KHitbox:   g_cfg.rage_hitboxes = (int)c.a; break;
                    case KRcs:      g_cfg.rage_rcs = c.a != 0.f; break;
                    case KFov:      g_cfg.rage_fov = c.a; break;
                    case KAutofire: g_cfg.rage_autofire = false; break;
                    case KCover:    g_cfg.rage_multipoint = c.a != 0.f; g_cfg.rage_head_scale = c.b; break;
                    case KScope:    g_cfg.rage_autoscope = c.a != 0.f; break;
                    case KTarget:   g_cfg.rage_target = (int)c.a; g_cfg.rage_autofire = c.b != 0.f; break;
                    default: break;
                }
                ShotLog::g_tag = (int)st->ci;
                st->logStart = ShotLog::g_count;
                ss->shots0 = Ragebot::g_shots; ss->scopes0 = Ragebot::g_scopes;
                ss->winMs = GetTickCount64(); ss->done = false;
                g_cfg.rage_enabled = true;
                ss->phase = 4;
                return Wait;
            }
            if (ss->phase == 4) {
                // this tick's decision (the ragebot ran before the step)
                if (!ss->done) {
                ++x.ticks;
                if (r.ParamI("trace", 0) && r.ctx && r.ctx->weapon) {
                    // per tick: the scope / fire state (diagnostic: the SSG's first press after scoping)
                    uintptr_t w = r.ctx->weapon;
                    int next = Ragebot::m_nNextPrimaryAttackTick ? Read<int32_t>(w + Ragebot::m_nNextPrimaryAttackTick) : 0;
                    int base = Ragebot::m_nTickBase && r.ctx->controller ? (int)Read<uint32_t>(r.ctx->controller + Ragebot::m_nTickBase) : 0;
                    r.Out("  tr t%3d tick %d target %d scoped %d mode %d scopeNow %d pressNow %d canFire %d next-base %d shots %ld",
                          x.ticks, r.tick, Ragebot::g_target, Ragebot::m_bIsScoped ? (int)Read<bool>(r.local + Ragebot::m_bIsScoped) : -1,
                          Ragebot::m_weaponMode ? Read<int32_t>(w + Ragebot::m_weaponMode) : -1, Ragebot::g_scopeNow ? 1 : 0,
                          Ragebot::g_pressNow ? 1 : 0, Ragebot::CanFire(r.ctx->controller, w) ? 1 : 0, next - base, Ragebot::g_shots);
                }
                if (r.ParamI("verbose", 0) && (x.ticks % 8) == 1) {
                    uintptr_t bp = 0; int bs = EnemySlot(r.local, bp);
                    Vector3 bo = bp ? GetAbsOrigin(bp) : Vector3{};
                    r.Out("  t%3d target %d hb %d pt %d | bot %d hp %d at %.0f from the spot place | shots %ld scans %ld en %d", x.ticks, Ragebot::g_target,
                          Ragebot::g_hitbox, Ragebot::g_point, bs, bp ? Read<int32_t>(bp + EO::m_iHealth) : -1, Dist2D(bo, st->target),
                          Ragebot::g_shots, Ragebot::g_scans, g_cfg.rage_enabled ? 1 : 0);
                }
                if (Ragebot::g_target) {
                    ++x.found;
                    if (Ragebot::g_point >= Ragebot::kSurface) ++x.surface;
                    if (!(g_cfg.rage_hitboxes & (1 << Ragebot::g_hitbox))) ++x.boxOut;
                    if (c.kind == KTarget && r.ctx) {
                        // the rule's choice among the live enemies (ties: either)
                        int team = Read<uint8_t>(r.local + EO::m_iTeamNum);
                        float best = 1e9f, chosen = 1e9f;
                        for (int i = 1; i <= 64; ++i) {
                            uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                            if (!p || p == r.local || Read<uint8_t>(p + EO::m_iTeamNum) == team || !IsAlive(p)) continue;
                            // (T69) only a bot the ragebot can shoot now: a head the group rule drops is no candidate
                            if (!RuleShootable(r.local, p, r.ctx->eye, r.ctx->tick)) continue;
                            Vector3 head;
                            if (!Skeleton::BonePos(p, Skeleton::Head, head)) continue;
                            float sc;
                            switch ((int)c.a) {
                                case 1:  sc = (head - r.ctx->eye).Length(); break;
                                case 2:  sc = (float)Read<int32_t>(p + EO::m_iHealth); break;
                                default: sc = Aimbot::FOVDist(r.ctx->view, Aimbot::CalcAngle(r.ctx->eye, head)); break;
                            }
                            if (sc < best) best = sc;
                            if (i == Ragebot::g_target) chosen = sc;
                        }
                        if ((int)c.a != 3 && chosen > best + 1e-3f) ++x.mismatch;
                    }
                }
                if (r.ctx && Ragebot::m_bIsScoped && Read<bool>(r.local + Ragebot::m_bIsScoped)) ++x.scopedTicks;
                }
                int fired = 0, pending = 0;
                for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                    const ShotLog::Shot& s = ShotLog::g_shots[i];
                    if (s.state == ShotLog::Pending) ++pending; else if (s.state != ShotLog::NoFire) ++fired;
                }
                (void)fired;
                if (!ss->done) ss->done = GetTickCount64() - ss->winMs >= (ULONGLONG)c.ms ||
                                          (c.rc.shots > 0 && (int)(Ragebot::g_shots - ss->shots0) >= c.rc.shots);
                if (!ss->done) return Wait;
                // not off on a press tick: the game's later CreateMove calls of the tick rebuild the
                // command and the ragebot's off path would release attack on it (measured: the SSG's
                // window-ending second press never fired). Off from the next tick.
                g_cfg.rage_enabled = Ragebot::g_pressNow;
                if (pending && GetTickCount64() - ss->winMs < (ULONGLONG)c.ms + 1000) return Wait;   // let them resolve
                x.presses = (int)(Ragebot::g_shots - ss->shots0);
                x.scopes = (int)(Ragebot::g_scopes - ss->scopes0);
                static const char* kState[] = { "pending", "HIT", "miss", "nofire" };
                if (r.ParamI("trace", 0)) {
                    for (int i = st->logStart; i < ShotLog::g_count; ++i)
                        r.Out("  tr shot tick %d: %s", ShotLog::g_shots[i].in.tick, kState[ShotLog::g_shots[i].state]);
                }
                int lastSlot = 0;
                for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                    const ShotLog::Shot& s = ShotLog::g_shots[i];
                    // hitbox cases: each shot's hitbox, health drop and latency (a body count
                    // tells an aim point outside the head from two hits read off one drop)
                    if (c.kind == KHitbox)
                        r.Out("  shot %2d tick %d %-6s hitbox %d point %d dmg %2d%s lat %d when %.3f",
                              i - st->logStart, s.in.tick, kState[s.state], s.in.hitbox, s.in.index, s.dmg,
                              s.dmg >= 3 ? " head" : "     ", s.latency, s.in.when);
                    if (s.in.hc >= 0 && s.in.hc < x.hcMin) x.hcMin = s.in.hc;
                    if (c.rc.hc > 0.f && s.in.hc < (int)c.rc.hc) ++x.hcBelow;
                    if (lastSlot) { ++x.trans; if (s.in.slot != lastSlot) ++x.alt; }
                    lastSlot = s.in.slot;
                    if (s.state == ShotLog::NoFire || s.state == ShotLog::Pending) continue;
                    ++x.fired;
                    if (s.state == ShotLog::Hit) {
                        ++x.hits;
                        // hitbox cases: head by a drop >= kBoxHeadDrop, not ShotLog's kHeadDrop (5).
                        // A bot with a helmet takes ~5.4 a head hit here (measured 5/6 alternating,
                        // mp_free_armor 2), unarmored 7, body 0-1: 5 sat at the edge and an armored
                        // bot read as "head 4 body 4" (2026-12-05 regression, 2 runs; not the aim:
                        // every point in the head, 8/8 hits with nospread).
                        constexpr int kBoxHeadDrop = 3;
                        bool head = c.kind == KHitbox ? s.dmg >= kBoxHeadDrop : s.head;
                        if (s.killed) ++x.killed; else if (head) ++x.headHits; else ++x.bodyHits;
                    } else { ++x.misses; if (s.reason == ShotLog::RRecoil) ++x.recoil; }
                }
                if (c.kind == KTarget) {
                    int team = Read<uint8_t>(r.local + EO::m_iTeamNum);
                    for (int i = 1; i <= 64; ++i) {
                        uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
                        if (!p || p == r.local || Read<uint8_t>(p + EO::m_iTeamNum) == team || !IsAlive(p)) continue;
                        if (i == lineSlot) x.hpLine = Read<int32_t>(p + EO::m_iHealth);
                        else x.hpSide = Read<int32_t>(p + EO::m_iHealth);
                    }
                }
                ss->phase = 3;
            }
            if (ss->phase == 3) {
                g_cfg.rage_enabled = false;
                r.Cmd("weapon_accuracy_nospread 0");
                if (c.kind == KFov || c.kind == KCover) r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->spot.x, st->spot.y, st->spot.z, st->spot.yaw);
                if (x.hcMin > 100) x.hcMin = -1;
                ss->res.push_back(x);
                r.Out("%-10s ticks %3d found %3d surface %3d presses %2d fired %2d hits %2d (head %d body %d) misses %d (recoil %d) hc min %d scopes %d scoped %d%s%s",
                      c.rc.name, x.ticks, x.found, x.surface, x.presses, x.fired, x.hits, x.headHits, x.bodyHits, x.misses, x.recoil,
                      x.hcMin, x.scopes, x.scopedTicks, x.skipped ? " SKIPPED: " : "", x.skipped ? x.note : "");
                return Next;
            }
            return Wait;
        }, 30000 });

        // 6 next case
        r.steps.push_back({ "next", [st](Run& r) -> Res {
            if (++st->ci < st->cases.size()) { r.Goto(3); return Wait; }
            return Next;
        }, 0 });

        // 7 report
        r.steps.push_back({ "report", [st, ss](Run& r) -> Res {
            auto find = [&](const char* n) -> const SetRes* {
                for (size_t k = 0; k < ss->res.size(); ++k) if (!strcmp(SetOf(*st, k).rc.name, n)) return &ss->res[k];
                return nullptr;
            };
            for (size_t k = 0; k < ss->res.size(); ++k) {
                const SetRes& x = ss->res[k];
                const SetCase& c = SetOf(*st, k);
                const char* n = c.rc.name;
                if (x.skipped) { r.Out("%s: not checked (%s)", n, x.note); continue; }
                r.AddCheck(x.boxOut == 0, "%s: every aim point in the selected hitboxes (%d outside)", n, x.boxOut);
                switch (c.kind) {
                case KHc:
                    if (c.a > 0.f)
                        r.AddCheck(x.hcBelow == 0, "%s: every press has the ragebot's hit chance >= %.0f (%d under, lowest %d)", n, c.a, x.hcBelow, x.hcMin);
                    break;
                case KHitbox: {
                    bool head = (int)c.a == 1;
                    r.AddCheck(x.presses >= c.rc.shots && x.fired * 4 >= x.presses * 3, "%s: %d presses (>= %d), %d fired (>= 75%%)", n, x.presses, c.rc.shots, x.fired);
                    r.AddCheck(x.hits + 2 >= x.fired, "%s: %d/%d hits with nospread (>= all but two)", n, x.hits, x.fired);
                    r.AddCheck(head ? x.bodyHits == 0 : x.headHits == 0, "%s: every hit in the %s (head %d, body %d, killing %d)",
                               n, kSetBoxNames((int)c.a), x.headHits, x.bodyHits, x.killed);
                    break; }
                case KRcs:
                    r.AddCheck(x.presses >= c.rc.shots && x.fired * 4 >= x.presses * 3, "%s: %d presses (>= %d), %d fired (>= 75%%)", n, x.presses, c.rc.shots, x.fired);
                    if (c.a != 0.f) r.AddCheck(x.hits >= 7, "%s: %d/%d hits with nospread (>= 7)", n, x.hits, x.fired);
                    else {
                        r.AddCheck(x.hits <= 5, "%s: %d/%d hits with nospread (<= 5: the spray climbs off the head)", n, x.hits, x.fired);
                        r.AddCheck(x.recoil * 2 >= x.misses, "%s: misses from recoil %d/%d (>= half)", n, x.recoil, x.misses);
                    }
                    break;
                case KFov:
                    if (c.a < 30.f) r.AddCheck(x.found == 0 && x.presses == 0, "%s: bot 30 deg off the crosshair: target on %d/%d ticks, %d presses (0)", n, x.found, x.ticks, x.presses);
                    else r.AddCheck(x.found * 2 >= x.ticks, "%s: bot 30 deg off the crosshair: target on %d/%d ticks (>= half)", n, x.found, x.ticks);
                    break;
                case KAutofire:
                    r.AddCheck(x.found * 2 >= x.ticks && x.presses == 0, "%s: target on %d/%d ticks (>= half), %d presses (0)", n, x.found, x.ticks, x.presses);
                    break;
                case KCover:
                    if (c.a == 0.f || c.b < 50.f)
                        r.AddCheck(x.found == 0 && x.presses == 0, "%s: head centre behind cover, %s: target on %d/%d ticks, %d presses (0)",
                                   n, c.a == 0.f ? "multipoint off" : "head scale 20 (points still hidden)", x.found, x.ticks, x.presses);
                    else r.AddCheck(x.found * 2 >= x.ticks && x.surface == x.found && x.presses > 0,
                                    "%s: head scale 90 finds the visible edge: target on %d/%d ticks (>= half), all surface points (%d), %d presses (> 0)",
                                    n, x.found, x.ticks, x.surface, x.presses);
                    break;
                case KScope:
                    if (c.a == 0.f) r.AddCheck(x.scopes == 0 && x.scopedTicks == 0, "%s: no scope press (%d), never scoped (%d ticks)", n, x.scopes, x.scopedTicks);
                    else r.AddCheck(x.scopes >= 1 && x.scopedTicks > 0 && x.fired >= 1, "%s: scoped (%d presses, %d ticks) then fired (%d of %d presses)", n, x.scopes, x.scopedTicks, x.fired, x.presses);
                    break;
                case KTarget:
                    r.AddCheck(x.found * 2 >= x.ticks, "%s: a target on %d/%d ticks (>= half)", n, x.found, x.ticks);
                    if ((int)c.a == 2) r.AddCheck(x.hpLine != x.hpSide, "%s: the two bots' health differs (%d / %d: the rule is tested)", n, x.hpLine, x.hpSide);
                    if ((int)c.a == 3) r.AddCheck(x.trans >= 4 && x.alt == x.trans, "%s: consecutive shots alternate between the bots (%d/%d)", n, x.alt, x.trans);
                    else r.AddCheck(x.mismatch == 0, "%s: the chosen target follows the rule on every tick (%d not)", n, x.mismatch);
                    break;
                }
            }
            // hit chance: higher = fewer presses, all of them more accurate
            const SetRes *h0 = find("hc0"), *h30 = find("hc30"), *h60 = find("hc60"), *h90 = find("hc90");
            if (h0 && h30 && h60 && h90) {
                // (T69) no ">= 1" for hc 90 any more: head-only, the hit chance counts only the rays
                // that meet the head first (B5 / T53 head rule), and from this spot (800 u, AK standing,
                // the bot's back to us) that stays under 90 (hc 60's presses come at 63-70): 0 presses
                // is the rule working. Presses at hc 90 need a body case (any group counts).
                r.AddCheck(h90->presses + 3 <= h0->presses,
                           "hit chance: hc 90 presses less in 1.5 s than hc 0 (0/30/60/90: %d %d %d %d; 90 <= 0's - 3)",
                           h0->presses, h30->presses, h60->presses, h90->presses);
                r.AddCheck(h90->hits * 2 >= h90->fired, "hit chance: hc 90 hits %d/%d (>= half)", h90->hits, h90->fired);
                float r0 = h0->fired ? 100.f * h0->hits / h0->fired : 0.f, r90 = h90->fired ? 100.f * h90->hits / h90->fired : 0.f;
                r.Out("hit chance: hit rate 0/30/60/90 = %.0f %.0f %.0f %.0f %% (lowest press hc %d %d %d %d)", r0,
                      h30->fired ? 100.f * h30->hits / h30->fired : 0.f, h60->fired ? 100.f * h60->hits / h60->fired : 0.f, r90,
                      h0->hcMin, h30->hcMin, h60->hcMin, h90->hcMin);
            }
            const SetRes *on = find("rcs_on"), *off = find("rcs_off");
            if (on && off) r.AddCheck(on->hits >= off->hits + 3, "rcs: on %d hits vs off %d (on >= off + 3)", on->hits, off->hits);
            return Next;
        }, 0 });
        r.steps[5].timeoutMs = 30000;
    }


    // ---- scenario "cfg_roundtrip": config save / load with out-of-range values (< 1 s) ----
    // Fix check (config/ConfigIO.hpp Save writes a sanitized copy, Deserialize sanitizes):
    // the run's config gets values outside every menu range, is saved to a throwaway profile
    // (never "autoload"), loaded back, and must equal the same config with each value put at
    // the bound written out here (not computed by Sanitize). A hand-written file with the same
    // values (bypassing Save) must load to the same. The profile is deleted at the end; the
    // autoload profile's bytes are compared before / after.
    inline std::string CfgDiff(const Config& a, const Config& b) {
        std::string ta = ConfigIO::Serialize(a), tb = ConfigIO::Serialize(b), out;
        size_t pa = 0, pb = 0;
        while (pa < ta.size() && pb < tb.size()) {
            size_t ea = ta.find('\n', pa), eb = tb.find('\n', pb);
            std::string la = ta.substr(pa, ea - pa), lb = tb.substr(pb, eb - pb);
            if (la != lb && out.size() < 600) out += " [" + la + " vs" + lb + "]";
            if (ea == std::string::npos || eb == std::string::npos) break;
            pa = ea + 1; pb = eb + 1;
        }
        return out;
    }
    inline void BuildCfgRoundtrip(Run& r) {
        r.steps.push_back({ "roundtrip", [](Run& r) -> Res {
            const char* kName = "zz_test_roundtrip";
            auto readAll = [](const std::string& path, bool& ok) {
                std::string t; ok = false;
                FILE* f = nullptr;
                if (fopen_s(&f, path.c_str(), "rb") || !f) return t;
                char buf[4096]; size_t n;
                while ((n = fread(buf, 1, sizeof(buf), f)) > 0) t.append(buf, n);
                fclose(f); ok = true; return t;
            };
            bool autoOk0 = false, autoOk1 = false;
            std::string auto0 = readAll(ConfigIO::PathFor("autoload"), autoOk0);
            Config base = g_cfg;
            Config bad = base, want = base;
            // out of range                                   // the menu's bound
            bad.esp_box_style = 9;                             want.esp_box_style = 1;
            bad.esp_box_corner = 2.f;                          want.esp_box_corner = 0.5f;
            bad.esp_col_enemy[0] = 2.f; bad.esp_col_enemy[1] = -1.f; bad.esp_col_enemy[2] = 0.5f; bad.esp_col_enemy[3] = 9.f;
            want.esp_col_enemy[0] = 1.f; want.esp_col_enemy[1] = 0.f; want.esp_col_enemy[2] = 0.5f; want.esp_col_enemy[3] = 1.f;
            bad.glow_range = 5000;                             want.glow_range = 1000;
            bad.aimbot_fov = -3.f;                             want.aimbot_fov = 1.f;
            bad.aimbot_smooth = 0.f;                           want.aimbot_smooth = 1.f;
            bad.aimbot_key = 999;                              want.aimbot_key = Config{}.aimbot_key;
            bad.strafe_mode = 7;                               want.strafe_mode = 2;
            bad.strafe_steps = 1;                              want.strafe_steps = 2;
            bad.velgraph_seconds = 99.f;                       want.velgraph_seconds = 4.f;
            bad.thirdperson_dist = 10.f;                       want.thirdperson_dist = 50.f;
            bad.hitfx_duration = std::nanf("");                want.hitfx_duration = 0.3f;
            bad.hitfx_size = 7.f;                              want.hitfx_size = 2.f;
            bad.aa_pitch = -1;                                 want.aa_pitch = 0;
            bad.aa_yaw = 10;                                   want.aa_yaw = 3;
            bad.aa_yaw_offset = 400.f;                         want.aa_yaw_offset = 180.f;
            bad.aa_jitter = -5.f;                              want.aa_jitter = 0.f;
            bad.aa_spin_speed = 100.f;                         want.aa_spin_speed = 60.f;
            bad.rage_key = 0x1234;                             want.rage_key = Config{}.rage_key;
            bad.rage_target = 9;                               want.rage_target = 3;
            bad.rage_fov = 0.f;                                want.rage_fov = 1.f;
            bad.rage_hitboxes = 0xFFF;                         want.rage_hitboxes = 0x7F;
            bad.rage_head_scale = 150.f;                       want.rage_head_scale = 100.f;
            bad.rage_body_scale = -20.f;                       want.rage_body_scale = 0.f;
            bad.rage_hitchance = -10.f;                        want.rage_hitchance = 0.f;
            bad.rage_autostop = 5;                             want.rage_autostop = 2;
            bad.rage_mindmg = 500;                             want.rage_mindmg = 120;
            bad.rage_seedwait = 9;                             want.rage_seedwait = 2;
            bad.clantag_anim = 99;                             want.clantag_anim = 4;
            bad.clantag_speed = 0.f;                           want.clantag_speed = 0.5f;
            // in range: must come back as it was
            bad.rage_fov = 0.f; bad.aimbot_fov = -3.f;
            bad.glow_range = 5000;
            bad.rage_rcs = !base.rage_rcs;                     want.rage_rcs = bad.rage_rcs;
            bad.thirdperson_anim_speed = 1.75f;                want.thirdperson_anim_speed = 1.75f;
            bool baseSane = true;
            { Config t = base; ConfigIO::Sanitize(t); baseSane = CfgDiff(t, base).empty(); }
            r.AddCheck(baseSane, "the run's start config is inside the ranges (else the expected values are off)");

            // 1) Save (writes a sanitized copy) -> Load
            std::string err;
            g_cfg = bad;
            bool saved = ConfigIO::Save(kName, err);
            r.AddCheck(saved, "save \"%s\": %s", kName, saved ? "ok" : err.c_str());
            g_cfg = base;
            bool loaded = saved && ConfigIO::Load(kName, err);
            r.AddCheck(loaded, "load \"%s\": %s", kName, loaded ? "ok" : err.c_str());
            std::string d1 = loaded ? CfgDiff(g_cfg, want) : "not loaded";
            r.AddCheck(d1.empty(), "save -> load: every out-of-range value came back at its bound%s%s", d1.empty() ? "" : ", differs:", d1.c_str());

            // 2) a file written by hand with the out-of-range values (Save bypassed) -> Load
            std::string text = ConfigIO::Serialize(bad);
            // the NaN goes out as whatever Num writes; put a plain out-of-range number there instead
            size_t k = text.find("\"hitfx_duration\": ");
            if (k != std::string::npos) { size_t e = text.find(',', k); text.replace(k, e - k, "\"hitfx_duration\": -7.5"); }
            bool wrote = false;
            { FILE* f = nullptr; std::string path = ConfigIO::PathFor(kName);
              if (!fopen_s(&f, path.c_str(), "wb") && f) { wrote = fwrite(text.data(), 1, text.size(), f) == text.size(); fclose(f); } }
            r.AddCheck(wrote, "hand-written profile with out-of-range values written");
            g_cfg = base;
            bool loaded2 = wrote && ConfigIO::Load(kName, err);
            std::string d2 = loaded2 ? CfgDiff(g_cfg, want) : "not loaded: " + err;
            r.AddCheck(loaded2 && d2.empty(), "hand-written -> load: every value at its bound%s%s", d2.empty() ? "" : ", differs:", d2.c_str());
            // the saved file holds no out-of-range value either (it holds what Load gives back)
            g_cfg = bad;
            if (ConfigIO::Save(kName, err)) {
                bool ok = false; std::string t = readAll(ConfigIO::PathFor(kName), ok);
                Config parsed; std::string e2;
                bool p = ok && ConfigIO::Deserialize(t, parsed, e2);
                // Deserialize sanitizes again; compare the raw text with the expected one instead
                std::string wantText = ConfigIO::Serialize(want);
                r.AddCheck(p && t == wantText, "the saved file is the sanitized config (%zu bytes, want %zu)", t.size(), wantText.size());
            } else r.AddCheck(false, "second save failed: %s", err.c_str());
            g_cfg = base;

            // 3) clean up: delete the profile, autoload untouched
            bool removed = ConfigIO::Remove(kName, err);
            r.AddCheck(removed && GetFileAttributesA(ConfigIO::PathFor(kName).c_str()) == INVALID_FILE_ATTRIBUTES,
                       "throwaway profile deleted");
            std::string auto1 = readAll(ConfigIO::PathFor("autoload"), autoOk1);
            r.AddCheck(autoOk0 == autoOk1 && auto0 == auto1, "autoload profile unchanged (%s, %zu bytes)", autoOk0 ? "present" : "absent", auto0.size());
            return Next;
        }, 3000 });
        r.steps.push_back({ "migrate", Robust::CfgMigrate, 3000 });              // T42: old / newer / broken profiles
        r.steps.push_back({ "menu_roundtrip", Robust::CfgMenuRoundtrip, 3000 }); // T42: every field changed, saved, loaded back
    }


    // ---- scenario "steps": a command gets as many step objects as its key changes need ----
    // On 8 ticks the step puts six button steps into the live command (press + release of
    // forward, back and left at when 0.1 .. 0.6, through UserCmd::Raw::AddStep as the features
    // do) with the game's own spare objects hidden (dbg.no_spares for that call: only objects
    // the SDK made, engine/StepAlloc.hpp, count), then takes them out again (RemoveSteps; the
    // button state is never touched, so nothing of it is sent). Checks per tick: all six were
    // added, the live list then passes the server's step check (GateOk: <= 32, time order),
    // and the list is intact before and after (every object up to allocated_size non-null and
    // there once; none of the objects it held went missing).
    struct StepListInfo { int n = 0, alloc = 0; bool ok = false; CSubtickMoveStep* el[UserCmd::kMaxSteps] = {}; };
    inline bool ReadStepList(uintptr_t c, StepListInfo& o) {
        o = StepListInfo{};
        __try {
            CBaseUserCmdPB* base = UserCmd::Raw::Base(c);
            if (!base) return false;
            auto& f = base->subtick_moves;
            o.n = f.current_size;
            o.alloc = f.rep ? f.rep->allocated_size : 0;
            if (o.n < 0 || o.alloc < o.n || o.alloc > UserCmd::kMaxSteps || (o.alloc && !f.rep)) return false;
            o.ok = true;
            for (int i = 0; i < o.alloc; ++i) {
                o.el[i] = f.rep->elements[i];
                if (!o.el[i]) o.ok = false;
                for (int j = 0; j < i; ++j) if (o.el[j] == o.el[i]) o.ok = false;
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    struct StepsTry { int added = 0, live = 0, gate = 0; bool gateOk = false, fault = false; };
    inline StepsTry StepsAddRemove(uintptr_t c) {
        using namespace UserCmd;
        constexpr uint64_t keys[3] = { IN_FORWARD, IN_BACK, IN_MOVELEFT };
        StepsTry t;
        bool hid = g_dbgNoSpares;
        g_dbgNoSpares = true;
        __try {
            CBaseUserCmdPB* base = Raw::Base(c);
            if (base) {
                for (int i = 0; i < 6; ++i)
                    if (Raw::AddStep(base, keys[i / 2], (i & 1) == 0, 0.1f * (i + 1), StepPlain)) ++t.added;
                t.live = base->subtick_moves.current_size;
                t.gateOk = Raw::GateOk(base, t.gate);
                for (uint64_t k : keys) Raw::RemoveSteps(base, k);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { t.fault = true; }
        g_dbgNoSpares = hid;
        return t;
    }
    // The vtable of a step object of the game's (not one the SDK made) in the command, if any.
    inline bool GameStepVtable(uintptr_t c, void*& vt) {
        __try {
            CBaseUserCmdPB* base = UserCmd::Raw::Base(c);
            if (!base) return false;
            auto& f = base->subtick_moves;
            int alloc = f.rep ? f.rep->allocated_size : 0;
            for (int i = 0; i < alloc && i < UserCmd::kMaxSteps; ++i) {
                CSubtickMoveStep* s = f.rep->elements[i];
                if (s && !StepAlloc::Ours(s)) { vt = *reinterpret_cast<void**>(s); return true; }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        return false;
    }
    inline void BuildSteps(Run& r) {
        struct St { int done = 0, ok = 0, last = -1; LONG made0 = 0; std::string fails; };
        auto st = std::make_shared<St>();
        r.steps.push_back({ "steps", [st](Run& r) -> Res {
            if (r.First()) {
                if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
                TestConfig(r);
                Hold(0);
                st->made0 = StepAlloc::g_made;
                return Wait;
            }
            if (!r.ctx || !r.ctx->cmd.Ok() || r.tick == st->last) return Wait;
            uintptr_t c = r.ctx->cmd.C();
            if (r.ctx->cmd.HasStep(UserCmd::IN_FORWARD, true) || r.ctx->cmd.HasStep(UserCmd::IN_BACK, true) ||
                r.ctx->cmd.HasStep(UserCmd::IN_MOVELEFT, true)) return Wait;   // a key of the player's: another tick
            st->last = r.tick;
            StepListInfo before, after;
            if (!ReadStepList(c, before)) return Wait;
            r.ctx->cmd.Touch();
            StepsTry t = StepsAddRemove(c);
            bool read = ReadStepList(c, after);
            bool kept = read;
            for (int i = 0; i < before.alloc && kept; ++i) {
                bool in = false;
                for (int j = 0; j < after.alloc && !in; ++j) in = after.el[j] == before.el[i];
                kept = in;
            }
            bool pass = !t.fault && t.added == 6 && t.live == before.n + 6 && t.gateOk && before.ok && read && after.ok &&
                        kept && after.n == before.n && after.alloc >= before.alloc;
            char b[256];
            snprintf(b, sizeof(b), "tick %d: live %d, objects %d -> %d; added %d of 6 (live %d), gate %s (%d), list intact %d/%d, objects kept %d%s",
                     r.tick, before.n, before.alloc, after.alloc, t.added, t.live, t.gateOk ? "ok" : "FAIL", t.gate,
                     before.ok, after.ok, kept, t.fault ? ", FAULT" : "");
            r.Out("%s", b);
            if (pass) ++st->ok; else { st->fails += "\n  "; st->fails += b; }
            if (++st->done < 8) return Wait;
            r.AddCheck(StepAlloc::Ok() && !UserCmd::g_dbgNoAlloc, "step allocator on (%s; objects made so far %ld, this run %ld)",
                       StepAlloc::Ok() ? "resolved" : (StepAlloc::g_tried ? "failed closed" : "not resolved"),
                       (long)StepAlloc::g_made, (long)(StepAlloc::g_made - st->made0));
            r.AddCheck(st->ok == st->done, "%d of %d commands took six key steps with the game's spares hidden, list intact%s",
                       st->ok, st->done, st->fails.c_str());
            return Next;
        }, 4000 });
        // fresh: a CS2 that has had no keyboard / mouse input sends commands with no step object
        // at all, so the first one must be made with its class checked by RTTI (no game object
        // to compare). Forced here: the learned vtable forgotten, the command's own objects not
        // used for the check (StepAlloc::g_dbgNoRef) nor as spares (dbg.no_spares, without the
        // dbg mouse step a key could fall back onto). W held 64 ticks must walk, every key step
        // on a new object, and the RTTI vtable must be the one of the game's own step objects.
        struct Fr { void* vt0 = nullptr; LONG made0 = 0, drop0 = 0, rtti0 = 0, nc0 = 0; int t0 = -1; Vector3 o0; bool game = false; void* gameVt = nullptr; OpenStart open; };
        auto fr = std::make_shared<Fr>();
        // place: the walk must not start against a wall (review M7, T61: as the third run in a row
        // it walked 0 units). The known start (SpotCheck.hpp), then a facing with 200 units clear.
        r.steps.push_back({ "place", [fr](Run& r) -> Res {
            Res start = GoOpenStart(r, fr->open);
            if (start != Next) return start;
            Vector3 o = GetAbsOrigin(r.local), eye = EyePos(r.local), low = o; low.z += 40.f;
            float view = ViewAngles(r.client).y;
            for (int k = 0; k < 8; ++k) {
                float yaw = Aimbot::AngleDiff(view + k * 45.f, 0.f);
                if (FreeDist(r.local, eye, yaw, 200.f) < 199.f || FreeDist(r.local, low, yaw, 200.f) < 199.f) continue;
                if (k) r.Cmd("setang 0 %.1f 0", yaw);
                r.Out("fresh: walking from (%.0f %.0f %.0f) along yaw %.0f", o.x, o.y, o.z, yaw);
                return Next;
            }
            r.envFail = true;
            return r.Failf("fresh: no direction with 200 units clear at (%.0f %.0f %.0f): stand somewhere open", o.x, o.y, o.z);
        }, 6000 });
        r.steps.push_back({ "fresh", [fr](Run& r) -> Res {
            if (r.First()) {
                fr->vt0 = StepAlloc::g_vtable;
                StepAlloc::g_vtable = nullptr;                 // learned again (RTTI) on the next new object
                StepAlloc::g_dbgNoRef = true;
                UserCmd::g_dbgNoSpares = true; g_dbgSkipMouseStep = true;
                StepAlloc::ClearOurs();                        // no object of the step above counts as a spare
                fr->made0 = StepAlloc::g_made; fr->drop0 = UserCmd::g_stepsDropped;
                fr->rtti0 = StepAlloc::g_byRtti; fr->nc0 = StepAlloc::g_noClass;
                fr->o0 = GetAbsOrigin(r.local);
                Hold(UserCmd::IN_FORWARD, true, 1.f, 0.f);
                return Wait;
            }
            if (!r.ctx || !r.ctx->cmd.Ok()) return Wait;
            if (fr->t0 < 0) fr->t0 = r.tick;
            if (!fr->game) fr->game = GameStepVtable(r.ctx->cmd.C(), fr->gameVt);   // the ground truth, if the command has one
            if (r.tick - fr->t0 < 64) return Wait;
            Hold(0);
            StepAlloc::g_dbgNoRef = false;
            UserCmd::g_dbgNoSpares = false; g_dbgSkipMouseStep = false;
            float dist = Speed2D(GetAbsOrigin(r.local) - fr->o0);
            long made = (long)(StepAlloc::g_made - fr->made0), drop = (long)(UserCmd::g_stepsDropped - fr->drop0);
            long byRtti = (long)(StepAlloc::g_byRtti - fr->rtti0), noClass = (long)(StepAlloc::g_noClass - fr->nc0);
            r.Out("fresh: walked %.1f units in 64 ticks; objects made %ld, key steps dropped %ld (%ld for want of a class), vtable by RTTI %ld time(s): %p (RTTI %p, before %p, a game object's %p)",
                  dist, made, drop, noClass, byRtti, StepAlloc::g_vtable, StepAlloc::g_rttiVt, fr->vt0, fr->gameVt);
            r.AddCheck(StepAlloc::Ok() && StepAlloc::g_rttiVt && byRtti >= 1 && StepAlloc::g_vtable == StepAlloc::g_rttiVt,
                       "fresh: CSubtickMoveStep vtable found by RTTI (%p) and the first object checked against it (%ld time(s); allocator %s)",
                       StepAlloc::g_rttiVt, byRtti, StepAlloc::Ok() ? "on" : "OFF");
            if (fr->game || fr->vt0)
                r.AddCheck(StepAlloc::g_rttiVt && StepAlloc::g_rttiVt == (fr->game ? fr->gameVt : fr->vt0),
                           "fresh: the RTTI vtable %p is the game's step objects' %p", StepAlloc::g_rttiVt, fr->game ? fr->gameVt : fr->vt0);
            else r.Env("fresh: no game step object seen to compare the RTTI vtable with (CS2 never had input: expected then)");
            r.AddCheck(made > 0 && drop == 0, "fresh: every held key step got a new object (made %ld, dropped %ld)", made, drop);
            RoundState rs = ReadRound(r.client);              // the freeze time moves nobody (T37)
            if (dist <= 50.f && rs.ok && rs.freeze) r.Env("fresh: freeze time on, walked %.1f units: no walk check", dist);
            else r.AddCheck(dist > 50.f, "fresh: W held 64 ticks with no step object of the game's walked %.1f units (> 50)", dist);
            return Next;
        }, 4000 });
    }


    // ---- scenario "diag": the no-fire diagnostics label known causes right (tests/Diag.hpp) ----
    // The probe presses attack itself for one tick (Diag::ProbeArm: Press on the tick, Release
    // on the next tick it gets, the way a click is written), aimed at the floor, no bot. Every
    // case probes kDiagVotes (3) times and checks the MAJORITY label (T44 R1-14: one probe was
    // one coin flip); a case whose arming step gave up (a failed check of its own) skips its
    // result. Cases (each one a check; freeze=0 skips the freeze case, gate=0 the gate one):
    //   control     AK out and ready: the probe fires (else the other labels mean nothing);
    //   deploy      the Deagle selected (from the AK), the probe on the tick after it became the
    //               active weapon (the switch-tick shortcut labels it);
    //   deploy_tick the same switch, the probe deploy_wait (16) ticks after it: past the switch
    //               window, so only the m_nDeployTick path can say deploy (T44 R1-4: the first
    //               case passed by construction); the check also wants Diag::DeployByTick;
    //   reload      sv_infinite_ammo 2, the clip fired empty (taps), the probe at clip 0;
    //   freeze      mp_warmup_end + mp_freezetime 4 + mp_restartgame 1, the probe in the freeze time;
    //   bitonly     dbg.no_spares + dbg.no_alloc on and the dbg mouse step off
    //               (g_dbgSkipMouseStep): the command has no step object for the press, so it
    //               goes out with the attack bit and no pressed step. Measured (T50): the game
    //               FIRES such a press (the T44 premise "bit only = attack_gate" was wrong, the
    //               old gate case failed fired 3/3), so this case wants fired, with the sent
    //               command read and no attack step in it (else the case tested nothing);
    //   gate        the probe's press left out of the command (Diag::g_probeDrop: recorded as
    //               a press, never written: after_rage 0, sent 0), the way a press that a
    //               feature drops before the command goes out looks: attack_gate. No server
    //               refusal of a press that did go out is known to force (when / history index
    //               outside their range are unverified), so this is the label's only tested path.
    //   gate=0 skips both.
    constexpr int kDiagVotes = 3;
    inline void BuildDiag(Run& r) {
        struct Vote { std::string label; bool ok; };
        struct St { int gave = 0; int phase = 0; int taps = 0; int lastTap = -100; bool sawFreeze = false; int switchTick = -1;
                    bool armed = false; std::vector<Vote> votes; };
        auto st = std::make_shared<St>();
        r.cleanup = { "sv_infinite_ammo 1; mp_freezetime 0", "mp_warmup_pausetimer 1; mp_warmup_start" };
        auto arm = [st] { st->armed = true; Diag::ProbeArm(); };
        // A step that waits for the probe armed by step `armAt`, records its label and goes back
        // to `armAt` until kDiagVotes probes are in, then checks the majority label.
        auto result = [st](const char* name, const char* want, size_t armAt, std::function<bool(bool, int, const Diag::Rec&)> ok) -> Step {
            return { name, [st, name, want, armAt, ok](Run& r) -> Res {
                if (!st->armed) { st->votes.clear(); return Next; }   // skipped, or the arming step failed (its own check)
                bool fired = false; int why = 0; std::string detail;
                if (!Diag::ProbeResult(r.tick, fired, why, detail)) return Wait;
                st->armed = false;
                const Diag::Rec* rec = Diag::ProbeLast();
                const char* got = fired ? "fired" : Diag::kNoFireNames[why];
                bool good = rec && ok(fired, why, *rec);
                st->votes.push_back({ got, good });
                r.Out("  %s probe %d/%d: %s%s (%s)", name, (int)st->votes.size(), kDiagVotes, got, good ? "" : " (not as wanted)", detail.c_str());
                if ((int)st->votes.size() < kDiagVotes) { r.Goto(armAt); return Wait; }
                std::string best, all; int bestN = 0; bool bestOk = false;
                for (auto& v : st->votes) {
                    int n = 0; bool allOk = true;
                    for (auto& w : st->votes) if (w.label == v.label) { ++n; allOk = allOk && w.ok; }
                    if (n > bestN) { best = v.label; bestN = n; bestOk = allOk; }
                    if (!all.empty()) all += ", ";
                    all += v.label;
                }
                st->votes.clear();
                bool majority = bestN * 2 > kDiagVotes;
                r.AddCheck(majority && bestOk, "%s: majority label of %d probes is %s (%d/%d; %s) (want %s)", name, kDiagVotes,
                           majority ? best.c_str() : "none", bestN, kDiagVotes, all.c_str(), want);
                return Next;
            }, 3000 };
        };
        // 0 setup
        r.steps.push_back({ "setup", [st](Run& r) -> Res {
            if (r.First()) {
                if (!Console::Ok()) return r.Failf("console commands unavailable (see the [console] line at injection)");
                if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first (offline)");
                TestConfig(r);
                r.Cmd("sv_cheats 1; bot_kick; bot_quota_mode normal; bot_quota 0; mp_freezetime 0; sv_infinite_ammo 1; mp_respawn_on_death_t 1; mp_respawn_on_death_ct 1");
                r.Cmd("mp_warmup_pausetimer 1; mp_warmup_start");
                Diag::Reset();
                return Wait;
            }
            // the warmup restart respawns us, and starts with a freeze time of its own (~7-10 s measured
            // with mp_freezetime 0, T43: a probe 6-7 s in read freeze 1 and did not fire): wait it out
            if (r.StepMs() <= (DWORD)(r.ParamF("setupwait", 5.f) * 1000.f)) return Wait;
            Tests::RoundState rs = Tests::ReadRound(r.client);
            return (rs.ok && rs.freeze) || !r.local || !IsAlive(r.local) ? Wait : Next;
        }, 40000 });
        // 1 the AK out, ready, aimed at the floor
        r.steps.push_back({ "ak", [st](Run& r) -> Res {
            if (r.First()) st->gave = 0;
            Res x = SelectWeapon(r, "weapon_ak47", 7, st->gave);
            if (x != Next) return x;
            r.Cmd("setang 89 0 0");
            return Next;
        }, 8000 });
        size_t controlArm = r.steps.size();
        r.steps.push_back({ "ak settle", [arm](Run& r) -> Res {
            int rd = ReadyIn(r);
            if (r.StepMs() < 1500 || (rd > 0 && rd < 1000)) return Wait;
            arm();
            return Next;
        }, 6000 });
        r.steps.push_back(result("control", "fired", controlArm, [](bool fired, int, const Diag::Rec&) { return fired; }));
        // deploy: from the AK to the Deagle, the probe on the tick after the Deagle became the active weapon
        auto away = [st](const char* name) -> Step {
            return { name, [st](Run& r) -> Res {
                if (r.First()) st->gave = 0;
                return SelectWeapon(r, "weapon_ak47", 7, st->gave);
            }, 8000 };
        };
        size_t deployArm = r.steps.size();
        r.steps.push_back(away("deploy: AK first"));
        r.steps.push_back({ "deploy", [st, arm](Run& r) -> Res {
            if (r.First()) st->gave = 0;
            Res x = SelectWeapon(r, "weapon_deagle", 1, st->gave);
            if (x != Next) return x;
            arm();
            return Next;
        }, 8000 });
        r.steps.push_back(result("deploy", "deploy", deployArm, [](bool fired, int why, const Diag::Rec&) { return !fired && why == Diag::NfDeploy; }));
        // deploy_tick: the same switch, the probe deploy_wait ticks after it (m_nDeployTick path only)
        size_t deployTickArm = r.steps.size();
        r.steps.push_back(away("deploy_tick: AK first"));
        r.steps.push_back({ "deploy_tick", [st, arm](Run& r) -> Res {
            if (r.First()) { st->gave = 0; st->switchTick = -1; }
            if (st->switchTick < 0) {
                Res x = SelectWeapon(r, "weapon_deagle", 1, st->gave);
                if (x != Next) return x;
                st->switchTick = r.tick;
                return Wait;
            }
            int waitT = r.ParamI("deploy_wait", 16);
            if (r.tick - st->switchTick < waitT) return Wait;
            int rd = ReadyIn(r);
            if (!(rd > 0 && rd < 1000)) {
                r.AddCheck(false, "deploy_tick: the Deagle was ready %d ticks after the switch (ready in %d): no deploy left to probe (lower deploy_wait)", waitT, rd);
                return Next;
            }
            arm();
            return Next;
        }, 8000 });
        r.steps.push_back(result("deploy_tick", "deploy through m_nDeployTick", deployTickArm, [](bool fired, int why, const Diag::Rec& rec) {
            return !fired && why == Diag::NfDeploy && Diag::DeployByTick(rec);
        }));
        // reload: the clip tapped empty (infinite reserve), the probe at clip 0
        size_t reloadArm = r.steps.size();
        r.steps.push_back({ "empty clip", [st, arm](Run& r) -> Res {
            if (r.First()) { r.Cmd("sv_infinite_ammo 2"); st->taps = 0; st->lastTap = -100; st->phase = -1; return Wait; }
            if (r.StepMs() < 1500) return Wait;                      // deploy over
            uintptr_t w = r.ctx ? r.ctx->weapon : 0;
            int clip = (w && Ragebot::m_iClip1) ? Read<int32_t>(w + Ragebot::m_iClip1) : -1;
            if (clip < 0) return r.Failf("m_iClip1 unreadable: the reload case can't run");
            int d = r.tick - st->lastTap;
            if (clip == 0 || st->phase >= 0) {
                // empty: let go, wait out the test keys' release window (16 ticks), then the probe
                if (st->phase < 0) { Hold(0); st->phase = r.tick; r.Out("  clip empty after %d taps", st->taps); }
                if (r.tick - st->phase < 20) return Wait;
                if (clip != 0) { r.AddCheck(false, "reload: the clip was refilled within 20 ticks (reload too fast to probe)"); return Next; }
                arm();
                return Next;
            }
            // a tap every 20 ticks (the Deagle is semi-auto and cycles in ~15: hold 2 ticks, let go)
            if (d >= 20) { Hold(UserCmd::IN_ATTACK); st->lastTap = r.tick; ++st->taps; }
            else if (d == 2) Hold(0);
            return Wait;
        }, 15000 });
        r.steps.push_back(result("reload", "reload", reloadArm, [](bool fired, int why, const Diag::Rec&) { return !fired && why == Diag::NfReload; }));
        // freeze: a real round with a freeze time, the probe inside it
        size_t freezeArm = r.steps.size();
        r.steps.push_back({ "freeze", [st, arm](Run& r) -> Res {
            if (!r.ParamI("freeze", 1)) { r.Out("  freeze case skipped (freeze=0)"); return Next; }
            if (r.First()) { r.Cmd("sv_infinite_ammo 1; mp_warmup_end; mp_freezetime 4; mp_restartgame 1"); st->sawFreeze = false; return Wait; }
            Tests::RoundState rs = Tests::ReadRound(r.client);
            if (!rs.ok) { if (r.StepMs() > 8000) return r.Failf("round state (C_CSGameRules) unreadable: the freeze case can't run"); return Wait; }
            if (rs.freeze && r.local && IsAlive(r.local)) {
                if (!st->sawFreeze) { st->sawFreeze = true; st->phase = r.tick; }
                if (r.tick - st->phase >= 16) { arm(); return Next; }   // a quarter second in: the spawn settled
                return Wait;
            }
            if (r.StepMs() > 9000) { r.AddCheck(false, "freeze: no freeze time seen within 9 s of mp_restartgame (m_bFreezePeriod never set)"); return Next; }
            return Wait;
        }, 12000 });
        r.steps.push_back(result("freeze", "freeze", freezeArm, [](bool fired, int why, const Diag::Rec&) { return !fired && why == Diag::NfFreeze; }));
        r.steps.push_back({ "back to warmup", [](Run& r) -> Res {
            if (!r.ParamI("freeze", 1)) return Next;
            if (r.First()) { r.Cmd("mp_freezetime 0; mp_warmup_pausetimer 1; mp_warmup_start"); return Wait; }
            Tests::RoundState rs = Tests::ReadRound(r.client);   // the warmup restart's own freeze time (setup)
            return r.StepMs() > 5000 && r.local && IsAlive(r.local) && !(rs.ok && rs.freeze) ? Next : Wait;
        }, 40000 });
        // bitonly: the step pool hidden, the allocator off and no dbg mouse step to borrow: the
        // press goes out as the bit alone, and the game fires it
        size_t bitArm = r.steps.size();
        r.steps.push_back({ "bitonly", [arm](Run& r) -> Res {
            if (!r.ParamI("gate", 1)) { r.Out("  bitonly case skipped (gate=0)"); return Next; }
            if (r.First()) {
                UserCmd::g_dbgNoSpares = true; UserCmd::g_dbgNoAlloc = true; g_dbgSkipMouseStep = true;
                r.Cmd("setang 89 0 0");
                return Wait;
            }
            if (r.StepMs() < 1500 || ReadyIn(r) > 0) return Wait;
            arm();
            return Next;
        }, 6000 });
        r.steps.push_back(result("bitonly", "fired, sent with the bit and no attack step", bitArm, [](bool fired, int, const Diag::Rec& rec) {
            return fired && rec.fin.ok && rec.fin.atkBit && !rec.fin.atkStep;
        }));
        r.steps.push_back({ "bitonly off", [](Run& r) -> Res {
            UserCmd::g_dbgNoSpares = false; UserCmd::g_dbgNoAlloc = false; g_dbgSkipMouseStep = false;
            (void)r;
            return Next;
        }, 0 });
        // attack_gate: the press dropped before the command went out
        size_t gateArm = r.steps.size();
        r.steps.push_back({ "gate", [arm](Run& r) -> Res {
            if (!r.ParamI("gate", 1)) { r.Out("  gate case skipped (gate=0)"); return Next; }
            if (r.First()) { Diag::g_probeDrop = true; return Wait; }
            if (r.StepMs() < 300 || ReadyIn(r) > 0) return Wait;
            Diag::g_probeDrop = true;      // (Diag::Stop / Reset clear it)
            arm();
            return Next;
        }, 6000 });
        r.steps.push_back(result("gate", "attack_gate", gateArm, [](bool fired, int why, const Diag::Rec& rec) {
            return !fired && why == Diag::NfGate && rec.afterRage == 0;
        }));
        r.steps.push_back({ "gate off", [](Run& r) -> Res {
            Diag::g_probeDrop = false;
            (void)r;
            return Next;
        }, 0 });
    }

}   // namespace Tests
#include "ScenariosRage2.hpp"   // T40: rage_pick, rage_geo, rage_lat, rage_safe, aa_server
#include "ScenariosMoveVis.hpp"   // T41: bhop_long, strafe_theory, move_env, esp_align, vis_cost
#include "ScenariosEnv.hpp"   // T52: env (the pinned environment read back)
namespace Tests {

    inline const char* ScenarioList() { return "rage, rage_quick, rage_move, rage_moving, rage_settings, stop_phys, steps, diag, smoke, bhop, antiaim, probe, cmd, cfg_roundtrip, sanity, perf, legit, life_probe, rage_pick, rage_geo, rage_lat, rage_safe, aa_server, bhop_long, strafe_theory, move_env, esp_align, vis_cost, env"; }

    inline bool BuildScenario(Run& r) {
        if (r.scenario == "rage")       { BuildRage(r, false); return true; }
        if (r.scenario == "rage_quick") { BuildRage(r, true);  return true; }
        if (r.scenario == "rage_move")  { BuildMove(r, false); return true; }
        if (r.scenario == "rage_moving"){ BuildMove(r, true);  return true; }
        if (r.scenario == "rage_settings"){ BuildSettings(r); return true; }
        if (r.scenario == "stop_phys")  { BuildStopPhys(r); return true; }
        if (r.scenario == "steps")      { BuildSteps(r); return true; }
        if (r.scenario == "diag")       { BuildDiag(r); return true; }
        if (r.scenario == "smoke")      { BuildSmoke(r); return true; }
        if (r.scenario == "bhop")       { BuildBhop(r); return true; }
        if (r.scenario == "antiaim")    { BuildAntiAim(r); return true; }
        if (r.scenario == "probe")      { BuildProbe(r); return true; }
        if (r.scenario == "cmd")        { BuildCmd(r); return true; }
        if (r.scenario == "cfg_roundtrip") { BuildCfgRoundtrip(r); return true; }
        if (r.scenario == "sanity")     { Robust::BuildSanity(r); return true; }      // T42 (tests/ScenariosRobust.hpp)
        if (r.scenario == "perf")       { Robust::BuildPerf(r); return true; }
        if (r.scenario == "legit")      { Robust::BuildLegit(r); return true; }
        if (r.scenario == "life_probe") { Robust::BuildLifeProbe(r); return true; }
        if (r.scenario == "rage_pick")  { BuildRagePick(r); return true; }   // T40 (tests/ScenariosRage2.hpp)
        if (r.scenario == "rage_geo")   { BuildRageGeo(r); return true; }
        if (r.scenario == "rage_lat")   { BuildRageLat(r); return true; }
        if (r.scenario == "rage_safe")  { BuildRageSafe(r); return true; }
        if (r.scenario == "aa_server")  { BuildAaServer(r); return true; }
        if (r.scenario == "bhop_long")     { MoveVis::BuildBhopLong(r); return true; }
        if (r.scenario == "strafe_theory") { MoveVis::BuildStrafeTheory(r); return true; }
        if (r.scenario == "move_env")      { MoveVis::BuildMoveEnv(r); return true; }
        if (r.scenario == "esp_align")     { MoveVis::BuildEspAlign(r); return true; }
        if (r.scenario == "vis_cost")      { MoveVis::BuildVisCost(r); return true; }
        if (r.scenario == "env")           { Env::BuildEnv(r); return true; }   // T52 (tests/ScenariosEnv.hpp)
        return false;
    }
}
