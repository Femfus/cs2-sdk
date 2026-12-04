#pragma once
// Included by tests/Tests.hpp (SDK_TESTS only). The scenarios; tests/README.md lists
// them with their parameters and thresholds.
#include <cmath>
#include <cstring>
#include <type_traits>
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
    };

    inline void PlaceBot(Run& r, RageState& st, int slot) {
        int idx = st.idxMode == 1 ? slot - 1 : slot;
        // z: the spot's height, then dropped to the ground within 256 units
        r.Cmd("setpos_player %d %.1f %.1f %.1f 256", idx, st.target.x, st.target.y, st.spot.z + 16.f);
        st.lastPlace = GetTickCount64();
        ++st.placeTries;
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

        // 3 weapon for the current case: remove another gun in its slot (give does not
        //   replace one), give it, select it through the user command (g_weaponSelect)
        r.steps.push_back({ "weapon", [st](Run& r) -> Res {
            const RageCase& c = *st->cases[st->ci];
            if (r.First()) OverlayCase(r, *st);           // the overlay's case panel
            g_cfg.rage_enabled = false;
            int def = GetWeaponDefIndex(GetActiveWeapon(r.client, r.local));
            if (def == c.def) { g_weaponSelect = 0; return Next; }
            // owned already: select it through the command (works unfocused, unlike "use")
            int sel = OwnedWeaponIndex(r.client, r.local, c.def);
            if (sel != g_weaponSelect) r.Out("select %s: entity %d (holding def %d)", c.item, sel, def);
            g_weaponSelect = sel;
            auto pistol = [](int d) { return d == 1 || d == 2 || d == 3 || d == 4 || d == 30 || d == 32 || d == 36 || d == 61 || d == 63 || d == 64; };
            bool wantPistol = pistol(c.def);
            if (r.First()) { st->gave = 0; return Wait; }
            if (st->gave == 0 && !sel) {
                // the slot holds another gun: "give" does not replace it, and "drop" (like
                // "slot1") does nothing while CS2 is unfocused, so remove it on the server
                // (ent_fire <classname> kill: every gun of that class, the ground's too)
                std::string kill;
                ForOwnedWeapons(r.client, r.local, [&](uintptr_t w, int d) {
                    if (d == c.def || !Ragebot::IsGunDef(d) || pistol(d) != wantPistol) return;
                    const char* cls = WeaponClass(w);
                    if (cls) kill += std::string("ent_fire ") + cls + " kill; ";
                });
                if (!kill.empty()) r.Cmd("%s", kill.c_str());
                st->gave = 1;
                return Wait;
            }
            if (st->gave == 1 && r.StepMs() > 250) { r.Cmd("give %s", c.item); st->gave = 2; }
            return Wait;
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

    inline const char* ScenarioList() { return "rage, rage_quick, smoke, bhop, antiaim, probe, cmd"; }

    inline bool BuildScenario(Run& r) {
        if (r.scenario == "rage")       { BuildRage(r, false); return true; }
        if (r.scenario == "rage_quick") { BuildRage(r, true);  return true; }
        if (r.scenario == "smoke")      { BuildSmoke(r); return true; }
        if (r.scenario == "bhop")       { BuildBhop(r); return true; }
        if (r.scenario == "antiaim")    { BuildAntiAim(r); return true; }
        if (r.scenario == "probe")      { BuildProbe(r); return true; }
        if (r.scenario == "cmd")        { BuildCmd(r); return true; }
        return false;
    }
}
