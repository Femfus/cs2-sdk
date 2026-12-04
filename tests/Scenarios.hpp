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

namespace Tests {

    // ---- helpers ----
    inline Vector3 ViewAngles(uintptr_t client) { return Read<Vector3>(client + offsets::client::dwViewAngles); }
    inline Vector3 EyePos(uintptr_t pawn) { return GetAbsOrigin(pawn) + Read<Vector3>(pawn + EO::m_vecViewOffset); }
    inline float   Dist2D(const Vector3& a, const Vector3& b) { float dx = a.x - b.x, dy = a.y - b.y; return sqrtf(dx * dx + dy * dy); }

    // Free distance from `from` along yaw/pitch 0 (world, bullet mask), up to `max`.
    inline float FreeDist(uintptr_t local, const Vector3& from, float yaw, float max) {
        if (!Trace::Ok()) return -1.f;
        const float kDeg = 0.017453292f;
        Vector3 end = from + Vector3(cosf(yaw * kDeg), sinf(yaw * kDeg), 0.f) * max;
        uintptr_t hit = 0;
        float f = Trace::Ray(local, from, end, Trace::kMaskShot, 3, 0.f, hit);
        return f * max;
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

    // The single enemy bot the scenario uses: slot + pawn, 0 if none alive.
    inline int EnemySlot(uintptr_t local, uintptr_t& pawn) {
        int team = local ? Read<uint8_t>(local + EO::m_iTeamNum) : 0;
        for (int i = 1; i <= 64; ++i) {
            uintptr_t p = EntityCache::g_slotPawn[i].load(std::memory_order_relaxed);
            if (p && p != local && Read<uint8_t>(p + EO::m_iTeamNum) != team && IsAlive(p)) { pawn = p; return i; }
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
        g_cfg.rage_autofire = true;
        g_cfg.rage_autoscope = true;
        g_cfg.rage_team_check = true;
        g_cfg.rage_hitchance = r.ParamF("hc", 0.f);
        g_cfg.rage_rcs = r.ParamI("rcs", 1) != 0;
        g_cfg.rage_autostop = r.ParamI("autostop", 0);          // standing scenarios: no effect, but not the player's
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
        { "ak1500",    "weapon_ak47",   7,  1500.f, 20, 0.10f,  0.f },
        { "deagle800", "weapon_deagle", 1,  800.f,  10, 0.225f, 0.f },
        { "awp1500",   "weapon_awp",    9,  1500.f, 5,  1.46f,  60.f },
        { "ssg1500",   "weapon_ssg08",  40, 1500.f, 5,  1.25f,  60.f },
    };
    // Minimum hit % per case (only checked with rcs=1). nospread=1 isolates recoil: every
    // gun must land >= 90 % then. With spread on, the numbers are regression floors set
    // below what the harness measured (ROADMAP "Testing"), not targets.
    struct RageThreshold { const char* name; float spread; float nospread; };
    // Measured 2026-12-04 (rcs on, spread on): ak300 90, ak800 55, ak1500 55, deagle800 40,
    // awp1500 40, ssg1500 60 %; with nospread 1 every gun 90-100 %. Snipers fire 5 shots,
    // so one miss is 20 %: their floors are loose.
    inline const RageThreshold kRageThresholds[] = {
        { "ak300", 70.f, 90.f }, { "ak800", 35.f, 90.f }, { "ak1500", 30.f, 90.f },
        { "deagle800", 20.f, 90.f }, { "awp1500", 20.f, 80.f }, { "ssg1500", 20.f, 80.f },
    };

    // de_nuke, Outside: a flat line of sight of ~1,775 units at eye and knee height
    // (found with the "probe" scenario). spot=here uses where you stand instead.
    struct Spot { float x, y, z, yaw; };
    inline const Spot kNukeSpot = { 1485.f, -672.f, -416.f, -72.7f };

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
        ULONGLONG  lastAdd = 0;
        ULONGLONG  lastPlace = 0, stillSince = 0;
        Vector3    target{};
        int        logStart = 0;       // ShotLog index at the start of the case
        int64_t    costQpc0 = 0; int costCalls0 = 0; int64_t costMax = 0;
        struct Result { int presses, fired, nofire, hits, misses, head, killed, reasons[ShotLog::RCount];
                        float hcSum; int hcN; float punchSum; int latMin, latMax, latSum;
                        float costAvg, costMax; float camMove; };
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
            r.Cmd("bot_kick; bot_quota 0");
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
            ShotLog::g_enabled = true;
            return Next;
        }, 3000 });

        // 1 spot: stand on it with a clear line of sight to the farthest case
        r.steps.push_back({ "spot", [st](Run& r) -> Res {
            float need = 0.f;
            for (auto* c : st->cases) need = c->dist > need ? c->dist : need;
            if (st->mapAt) {
                // waiting for the map we asked for: CreateMove pauses while it loads
                if (GetTickCount64() - st->mapAt < 8000 || !r.local || !IsAlive(r.local)) return Wait;
                st->mapAt = 0;
                r.Goto(0);                       // set up again on the new map
                return Wait;
            }
            if (r.First()) {
                if (!strcmp(r.Param("spot", "nuke"), "here")) {
                    Vector3 o = GetAbsOrigin(r.local);
                    st->spot = { o.x, o.y, o.z, ViewAngles(r.client).y };
                } else st->spot = kNukeSpot;
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->spot.x, st->spot.y, st->spot.z, st->spot.yaw);
                return Wait;
            }
            if (r.StepMs() < 400) return Wait;
            Vector3 o = GetAbsOrigin(r.local);
            // mp_warmup_start may respawn us after the first setpos: put us back
            if (Dist2D(o, Vector3(st->spot.x, st->spot.y, 0.f)) >= 24.f && r.StepMs() < 2000 && (r.tick % 16) == 0)
                r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", st->spot.x, st->spot.y, st->spot.z, st->spot.yaw);
            Vector3 eye = EyePos(r.local);
            float free = FreeDist(r.local, eye, st->spot.yaw, need + 64.f);
            // feet-level line too (the bot's legs): 40 units above the floor
            Vector3 low = o; low.z += 40.f;
            float freeLow = FreeDist(r.local, low, st->spot.yaw, need + 64.f);
            bool at = Dist2D(o, Vector3(st->spot.x, st->spot.y, 0.f)) < 24.f;
            if (at && free >= need + 32.f && freeLow >= need + 32.f) {
                r.Out("spot (%.0f %.0f %.0f) yaw %.0f: clear for %.0f units", o.x, o.y, o.z, st->spot.yaw, free);
                return Next;
            }
            if (r.StepMs() < 2000) return Wait;  // kicked bots may still stand in the line for a moment
            if (!strcmp(r.Param("spot", "nuke"), "nuke") && !st->mapTried) {
                st->mapTried = true;
                r.Out("spot not usable here (at=%d free=%.0f low=%.0f): loading de_nuke", at, free, freeLow);
                r.Cmd("map de_nuke");
                st->mapAt = GetTickCount64();
                return Wait;
            }
            return r.Failf("spot (%.0f %.0f) yaw %.0f not usable: at=%d, clear %.0f / %.0f of %.0f units",
                           st->spot.x, st->spot.y, st->spot.yaw, at, free, freeLow, need);
        }, 90000 });

        // 2 bots: exactly one enemy bot
        r.steps.push_back({ "bots", [st](Run& r) -> Res {
            int team = Read<uint8_t>(r.local + EO::m_iTeamNum);
            if (r.First()) {
                r.Cmd("bot_kick; bot_quota 0");
                return Wait;
            }
            if (r.StepMs() < 600) return Wait;
            uintptr_t pawn = 0;
            int slot = EnemySlot(r.local, pawn);
            if (!slot) {
                if (GetTickCount64() - st->lastAdd > 2000) {
                    st->lastAdd = GetTickCount64();
                    r.Cmd(team == 2 ? "bot_add_ct" : "bot_add_t");
                }
                return Wait;
            }
            st->botSlot = slot;
            r.Out("enemy bot in slot %d", slot);
            return Next;
        }, 10000 });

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
            g_cfg.rage_enabled = fired + pending < want;
            if (fired < want || pending) return Wait;
            g_cfg.rage_enabled = false;
            int calls = g_rageCalls - st->costCalls0;
            double us = Profile::UsPerTick();
            RageState::Result res{};
            res.costAvg = calls ? (float)((g_rageQpc - st->costQpc0) * us / calls) : 0.f;
            res.costMax = (float)(g_rageMaxQpc * us);
            Vector3 cam = ViewAngles(r.client);
            res.camMove = fmaxf(fabsf(cam.x - st->cam0.x), fabsf(Aimbot::AngleDiff(cam.y, st->cam0.y)));
            res.latMin = 1 << 30;
            for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                const ShotLog::Shot& s = ShotLog::g_shots[i];
                ++res.presses;
                if (s.state == ShotLog::NoFire) { ++res.nofire; continue; }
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
            st->results.push_back(res);
            if (r.ParamI("verbose", 0)) {
                static const char* kState[] = { "pending", "HIT", "miss", "nofire" };
                for (int i = st->logStart; i < ShotLog::g_count; ++i) {
                    const ShotLog::Shot& s = ShotLog::g_shots[i];
                    r.Out("  shot %3d tick %d %-6s dmg %3d%s lat %d reason %-13s dist %5.0f punch (%5.2f %5.2f) centre eff/aim %d/%d spread+inacc %.4f hc %d",
                          i - st->logStart, s.in.tick, kState[s.state], s.dmg, s.head ? " head" : "     ", s.latency,
                          s.state == ShotLog::Miss ? ShotLog::kReasonNames[s.reason] : "-", s.dist, s.in.punch.x, s.in.punch.y,
                          s.centreEff, s.centreAim, s.spread + s.inacc, s.hc);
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
        r.steps.push_back({ "report", [st, nospread](Run& r) -> Res {
            r.Out("%-10s %5s %5s %6s %6s %6s | %5s %5s %6s %6s %6s %5s | %5s %6s %8s %9s", "case", "shots", "hits", "hit%",
                  "head%", "nofire", "occl", "moved", "recoil", "spread", "resolv", "unkn", "hc%", "punch", "lat t", "cost us");
            for (size_t k = 0; k < st->results.size(); ++k) {
                const auto& x = st->results[k];
                const RageCase& c = *st->cases[k];
                float hit = x.fired ? 100.f * x.hits / x.fired : 0.f;
                float head = x.hits > x.killed ? 100.f * x.head / (x.hits - x.killed) : 0.f;
                char hc[16]; if (x.hcN) snprintf(hc, sizeof(hc), "%.0f", x.hcSum / x.hcN); else snprintf(hc, sizeof(hc), "off");
                char lat[24]; snprintf(lat, sizeof(lat), "%d-%d", x.latMin, x.latMax);
                char cost[24]; snprintf(cost, sizeof(cost), "%.0f/%.0f", x.costAvg, x.costMax);
                r.Out("%-10s %5d %5d %5.0f%% %5.0f%% %6d | %5d %5d %6d %6d %6d %5d | %5s %6.2f %8s %9s", c.name, x.fired, x.hits,
                      hit, head, x.nofire, x.reasons[ShotLog::ROcclusion], x.reasons[ShotLog::RMoved],
                      x.reasons[ShotLog::RRecoil], x.reasons[ShotLog::RSpread], x.reasons[ShotLog::RResolver],
                      x.reasons[ShotLog::RUnknown], hc, x.fired ? x.punchSum / x.fired : 0.f, lat, cost);
            }
            r.Out("(hit signal: server hit counter %d, health fallback %d; head%% = health drop >= %d with the test damage scales, "
                  "killing hits left out; "
                  "lat t = ticks from press to hit; cost = ragebot us per CreateMove call avg/max)",
                  ShotLog::g_hitsBySignal[0], ShotLog::g_hitsBySignal[1], ShotLog::kHeadDrop);
            for (size_t k = 0; k < st->results.size(); ++k) {
                const auto& x = st->results[k];
                const RageCase& c = *st->cases[k];
                int want = st->shots > 0 ? st->shots : c.shots;
                float hit = x.fired ? 100.f * x.hits / x.fired : 0.f;
                r.AddCheck(x.fired >= want, "%s: %d/%d shots fired and resolved", c.name, x.fired, want);
                r.AddCheck(x.nofire * 4 <= x.presses, "%s: presses that did not fire %d/%d (<= 25%%)", c.name, x.nofire, x.presses);
                if (x.hits) r.AddCheck(x.latMax <= 8, "%s: hit pairing latency %d-%d ticks (<= 8)", c.name, x.latMin, x.latMax);
                r.AddCheck(x.camMove < 0.05f, "%s: camera moved %.3f deg while firing (silent aim: < 0.05)", c.name, x.camMove);
                if (r.ParamI("rcs", 1)) {
                    float need = 0.f;
                    for (auto& t : kRageThresholds) if (!strcmp(t.name, c.name)) need = nospread ? t.nospread : t.spread;
                    r.AddCheck(hit >= need, "%s: hit rate %.0f%% (>= %.0f%%, rcs on, nospread %d)", c.name, hit, need, nospread);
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
        Vector3 o0{};
        int     ticks = 0, aaTicks = 0;
        float   minDiff = 999.f, maxDiff = 0.f;
        struct Res { float dist, dirErr, minDiff, maxDiff, camMove; int aaTicks, ticks; };
        std::vector<Res> res;
    };

    inline void BuildAntiAim(Run& r) {
        auto st = std::make_shared<AaState>();
        r.steps.push_back({ "setup", [st](Run& r) -> Res {
            if (!Console::Ok()) return r.Failf("console commands unavailable");
            if (!r.local || !IsAlive(r.local)) return r.Failf("no live local player: join a map first");
            if (!Trace::Ok()) return r.Failf("engine trace unavailable");
            TestConfig(r);
            r.Cmd("sv_cheats 1; engine_no_focus_sleep 0");
            Vector3 o = GetAbsOrigin(r.local), eye = EyePos(r.local), low = o; low.z += 40.f;
            float view = ViewAngles(r.client).y;
            for (int k = 0; k < 8; ++k) {
                float yaw = Aimbot::AngleDiff(view + k * 45.f, 0.f);
                if (FreeDist(r.local, eye, yaw, 400.f) >= 399.f && FreeDist(r.local, low, yaw, 400.f) >= 399.f) {
                    st->start = o; st->yaw = yaw;
                    r.Out("start (%.0f %.0f %.0f), walking along yaw %.0f, weapon def %d", o.x, o.y, o.z, yaw, r.ctx ? r.ctx->weaponDef : -1);
                    return Next;
                }
            }
            return r.Failf("no direction with 400 units clear here: stand somewhere open");
        }, 1000 });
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
                Hold(UserCmd::IN_FORWARD, true, 1.f, 0.f);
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
                              fmaxf(fabsf(v.x), fabsf(Aimbot::AngleDiff(v.y, st->yaw))), st->aaTicks, st->ticks };
            st->res.push_back(res);
            r.Out("%-10s walked %6.1f units, direction off by %5.1f deg, sent yaw - view %5.1f..%5.1f deg (%d/%d ticks with anti-aim), camera moved %.2f deg",
                  c.name, res.dist, res.dirErr, res.minDiff, res.maxDiff, res.aaTicks, res.ticks, res.camMove);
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
            for (int k = 0; k < 16; ++k) {
                float yaw = Aimbot::AngleDiff(v.y + k * 22.5f, 0.f);
                r.Out("  yaw %7.1f: clear %6.0f (eye) %6.0f (40u above feet)", yaw,
                      FreeDist(r.local, eye, yaw, 4000.f), FreeDist(r.local, low, yaw, 4000.f));
            }
            return Next;
        }, 1000 });
    }

    // ---- scenario "cmd": send one console line (cmd="..." with '+' for spaces) ----
    inline void BuildCmd(Run& r) {
        r.steps.push_back({ "cmd", [](Run& r) -> Res {
            std::string c = r.Param("c", "");
            for (char& ch : c) if (ch == '+') ch = ' ';
            if (c.empty()) return r.Failf("usage: cmd c=sv_cheats+1");
            r.AddCheck(r.Cmd("%s", c.c_str()), "sent \"%s\"", c.c_str());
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
        float   vmax = 0.f, thr = 0.f, pre = 0.f;
        std::vector<float> sp;
        int     air = 0;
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
            TestConfig(r);
            r.Cmd("sv_cheats 1; engine_no_focus_sleep 0; host_timescale 1");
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
            return r.Failf("no facing with 300 units clear to the left here: stand somewhere open");
        }, 1000 });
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
            if (r.First()) { Hold(UserCmd::IN_MOVELEFT, true, 0.f, 1.f); return Wait; }
            float sp = Speed2D(Velocity(r.local));
            // full speed: within 1 % of the max (or 95 % after 0.9 s)
            bool full = sp >= 0.99f * st->vmax || (r.StepMs() > 900 && sp >= 0.95f * st->vmax);
            if (r.StepMs() < 450 || !full || !Grounded(r.local)) {
                if (r.StepMs() > 1500) return r.Failf("did not reach full speed: %.1f of %.0f u/s (grounded %d)", sp, st->vmax, Grounded(r.local));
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
    //   anti-aim Backward: the keys go through the rotated path).
    // rage_moving: the player stands, the bot walks (bot_stop 0): the ragebot fires N shots;
    //   hit rate, miss reasons (lagcomp/moved), the bot's speed at the press.
    struct MoveCase { RageCase rc; int stop; bool aa; bool botMoves; };
    static_assert(std::is_standard_layout_v<MoveCase>, "MoveCase: its RageCase is reached through st->cases");
    inline const MoveCase kMoveCases[] = {
        { { "off",         "weapon_ak47",   7, 800.f, 6,  0.1f,   50.f }, 0, false, false },
        { { "quick",       "weapon_ak47",   7, 800.f, 10, 0.1f,   50.f }, 1, false, false },
        { { "full",        "weapon_ak47",   7, 800.f, 10, 0.1f,   50.f }, 2, false, false },
        { { "deagle",      "weapon_deagle", 1, 800.f, 8,  0.225f, 50.f }, 1, false, false },
        { { "quick_aa",    "weapon_ak47",   7, 800.f, 8,  0.1f,   50.f }, 1, true,  false },
        { { "walk_ak",     "weapon_ak47",   7, 800.f, 20, 0.1f,   50.f }, 1, false, true  },
        { { "walk_deagle", "weapon_deagle", 1, 800.f, 10, 0.225f, 50.f }, 1, false, true  },
    };
    // Floors for the moving bot (rage_moving), hit % of fired shots, set under what was
    // measured 2026-12-04 over 5 runs (hc 50, rcs on, spread on): walk_ak 50-75 %,
    // walk_deagle 40-60 % (10 shots: one miss is 10 %).
    struct MovingFloor { const char* name; float hit; };
    inline const MovingFloor kMovingFloors[] = { { "walk_ak", 30.f }, { "walk_deagle", 20.f } };

    inline const MoveCase& CaseOf(const RageState& st) { return *reinterpret_cast<const MoveCase*>(st.cases[st.ci]); }

    struct MovePress { int ci, tick, found; float speed, after, thr; bool air, stopping, pressed; };
    struct MoveState {
        int eng = 0, phase = 0, key = 0;
        ULONGLONG phaseMs = 0;
        int engTick = 0, foundTick = -1;
        bool needAfter = false;
        float vmax = 0.f;
        LONG stopTicks0 = 0;
        int aborted = 0;                             // engagements dropped (bot gone)
        std::vector<MovePress> presses;
        // moving bot
        Vector3 botPrev{}; bool haveBot = false; float botSpeed = 0.f; int lostTicks = 0, replaced = 0, standTicks = 0;
        std::vector<std::pair<int, float>> botSpeedAt;   // (press tick, bot speed u/s)
        int lastSeq = 0;
        struct CaseRes { int engagements, presses, held, fired, hits, nofire, misses, reasons[ShotLog::RCount], air, overThr, overThrPre,
                         medFound, maxFound; float maxSpeedRatio, botSpeedAvg, distAvg; int botMovingShots; LONG stopTicks; };
        std::vector<CaseRes> res;
    };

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
        const char* list = r.Param("cases", moving ? "walk_ak,walk_deagle" : "off,quick,full,deagle,quick_aa");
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
                if (!ms->key) {
                    ms->key = ms->eng % 2 == 0 ? (int)UserCmd::IN_MOVELEFT : (int)UserCmd::IN_MOVERIGHT;
                    Hold((uint64_t)ms->key, true, 0.f, ms->key == (int)UserCmd::IN_MOVELEFT ? 1.f : -1.f);
                    ms->phaseMs = now;
                    return Wait;
                }
                bool full = sp >= 0.9f * ms->vmax && Grounded(r.local);
                if ((now - ms->phaseMs < 400 || !full) && now - ms->phaseMs < 2000) return Wait;
                g_cfg.rage_enabled = true;               // from the next tick's ragebot on
                ms->phase = 1; ms->engTick = r.tick; ms->foundTick = -1;
                return Wait;
            }
            if (ms->phase == 1) {
                if (Ragebot::g_target && ms->foundTick < 0) ms->foundTick = r.tick;
                bool press = Ragebot::g_pressNow;
                if (press || r.tick - ms->engTick > (mc.stop ? 64 : 40)) {   // off: shorter (less running into walls)
                    MovePress p{ (int)st->ci, r.tick, press && ms->foundTick >= 0 ? r.tick - ms->foundTick : -1, sp, -1.f,
                                 Ragebot::kAccurate * ms->vmax, !Grounded(r.local), Ragebot::g_stopNow, press };
                    ms->presses.push_back(p);
                    ms->needAfter = press;
                    // a press stays on: the game's later CreateMove calls of this tick rebuild the
                    // command, and the ragebot's off path would release attack and end the stop
                    // on it (nofire). Off from the next tick (phase 2).
                    if (!press) g_cfg.rage_enabled = false;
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
                        r.Out("  press tick %d: found->press %d t, speed judged %.1f, shot %.1f, thr %.1f%s%s, %s %s",
                              p.tick, p.found, p.speed, p.after, p.thr, p.air ? " AIR" : "", p.stopping ? " stopping" : "", res, why);
                    else r.Out("  held: no press within %d ticks, speed %.1f", mc.stop ? 64 : 40, p.speed);
                }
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
                const char* fl = mc.rc.def == 1 ? "deagle800" : "ak800";
                float floor = 0.f;
                for (auto& t : kRageThresholds) if (!strcmp(t.name, fl)) floor = t.spread;
                r.AddCheck(x.air == 0, "%s: no press in the air (%d)", mc.rc.name, x.air);
                r.AddCheck(x.nofire * 4 <= (x.presses > 0 ? x.presses : 1), "%s: presses that did not fire %d/%d (<= 25%%)", mc.rc.name, x.nofire, x.presses);
                if (mc.botMoves) {
                    float need = 0.f;
                    for (auto& f : kMovingFloors) if (!strcmp(f.name, mc.rc.name)) need = f.hit;
                    r.AddCheck(x.fired >= want, "%s: %d/%d shots fired and resolved", mc.rc.name, x.fired, want);
                    r.AddCheck(x.botMovingShots * 2 >= x.fired, "%s: the bot was moving (> 10 u/s) at %d/%d shots (>= half)", mc.rc.name, x.botMovingShots, x.fired);
                    r.AddCheck(hit >= need, "%s: hit rate %.0f%% at the walking bot (>= %.0f%%)", mc.rc.name, hit, need);
                    continue;
                }
                if (mc.stop == 0) {
                    r.AddCheck(x.overThr == 0 && x.overThrPre == 0, "%s: no press while running (%d presses in %d engagements, %d/%d at or over 0.34 x max: hc %.0f holds the moving gun)",
                               mc.rc.name, x.presses, x.engagements, x.overThr, x.overThrPre, g_cfg.rage_hitchance);
                    continue;
                }
                r.AddCheck(x.presses * 4 >= x.engagements * 3, "%s: %d presses in %d engagements (>= 75%%: the stop lets it fire)", mc.rc.name, x.presses, x.engagements);
                r.AddCheck(x.overThr == 0, "%s: every shot under the accuracy line (%d at or over 0.34 x max speed, highest %.2f x max; judged over it: %d)",
                           mc.rc.name, x.overThr, x.maxSpeedRatio, x.overThrPre);
                r.AddCheck(x.medFound >= 0 && x.medFound <= 8, "%s: target found -> press median %d ticks (<= 8), max %d", mc.rc.name, x.medFound, x.maxFound);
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

    inline const char* ScenarioList() { return "rage, rage_quick, rage_move, rage_moving, stop_phys, smoke, bhop, antiaim, probe, cmd"; }

    inline bool BuildScenario(Run& r) {
        if (r.scenario == "rage")       { BuildRage(r, false); return true; }
        if (r.scenario == "rage_quick") { BuildRage(r, true);  return true; }
        if (r.scenario == "rage_move")  { BuildMove(r, false); return true; }
        if (r.scenario == "rage_moving"){ BuildMove(r, true);  return true; }
        if (r.scenario == "stop_phys")  { BuildStopPhys(r); return true; }
        if (r.scenario == "smoke")      { BuildSmoke(r); return true; }
        if (r.scenario == "bhop")       { BuildBhop(r); return true; }
        if (r.scenario == "antiaim")    { BuildAntiAim(r); return true; }
        if (r.scenario == "probe")      { BuildProbe(r); return true; }
        if (r.scenario == "cmd")        { BuildCmd(r); return true; }
        return false;
    }
}
