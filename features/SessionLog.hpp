#pragma once
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../interfaces/Schema.hpp"
#include "../engine/TickContext.hpp"
#include "../engine/GameState.hpp"
#include "../engine/Autowall.hpp"
#include "../config/ConfigIO.hpp"
#include "../input/Input.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"
#include "Aimbot.hpp"
#include "AntiAim.hpp"
#include "Movement.hpp"
#include "Ragebot.hpp"
#include "OnlineLog.hpp"

// Session log (g_cfg.session_log, default on): one file per injection,
// %APPDATA%\MollySDK\sessions\<yyyy-mm-dd_hh-mm-ss>.txt, never overwritten, the newest 50 kept
// (debug/Log.hpp: the writer thread creates and fills it, no file I/O on the game thread). It
// gets every [olog] line of the online log (features/OnlineLog.hpp) and these, which also go to
// log.txt:
//   [cfg]    at the start, at every map entry and whenever a logged setting changes (checked
//            once per second by a hash of the line): ragebot, anti-aim, movement, profile.
//   [round]  per round (C_CSGameRules m_nRoundEndCount / m_nRoundStartCount changed), at a map
//            change, and every 2 minutes without a round change (deathmatch, rules unreadable),
//            each only with something to report: shots / hits / headshots / misses by reason
//            (the online log's, so with it on), kills, deaths, damage dealt / taken, and per
//            enemy (slot + name) shots / hits / headshots.
//   [hurt]   our health dropped: damage, killed, the attacker (a guess: the enemy whose view
//            points closest at us, within kAimTol degrees; the client gets no attacker), the hit
//            group inferred from the damage (open-air damage of the attacker's weapon per group,
//            as the online log does for our hits), our pose (sent angles, yaw vs the attacker,
//            speed, duck, ground) a ping ago, and the anti-aim mode.
//   [mark]   the marker key (g_cfg.session_mark_key, default F9) was pressed.
// Local file only: nothing is sent anywhere; no account / Steam ID data is read.
// Game thread only: Tick runs once per tick from HitFx::Tick (hkCreateMove).
namespace SessionLog {

    constexpr ULONGLONG kCfgCheckMs = 1000;
    constexpr ULONGLONG kPeriodMs   = 120000;   // [round] without a round change
    constexpr float     kAimTol     = 12.f;     // degrees: an enemy aiming at us this close is the attacker
    constexpr int       kPoseRing   = 64;

    inline const int   kMarkKeyCodes[] = { 0, VK_F9, VK_F10, VK_F11, VK_F12 };
    inline const char* kMarkKeyNames   = "Off\0F9\0F10\0F11\0F12\0";
    constexpr int kMarkKeyCount = sizeof(kMarkKeyCodes) / sizeof(kMarkKeyCodes[0]);
    inline int MarkKeyIndex(int vk) { for (int i = 0; i < kMarkKeyCount; ++i) if (kMarkKeyCodes[i] == vk) return i; return 0; }

    // ---- counters (tests/Script.hpp slog_* metrics) ----
    inline volatile LONG g_cfgLines = 0, g_rounds = 0, g_hurts = 0, g_marks = 0;

    // ---- state ----
    inline uint64_t  g_cfgHash = 0;
    inline ULONGLONG g_cfgMs = 0;
    inline int       g_epoch = -1;
    inline int       g_markVk = -1;
    inline Input::Edge g_markEdge;

    // round
    inline bool      g_haveCounts = false;
    inline int       g_startCnt = -1, g_endCnt = -1;
    inline ULONGLONG g_roundMs = 0;            // start of the current [round] window
    inline int       g_deaths = 0, g_hurtN = 0, g_killsCtl = 0;
    inline float     g_dmgTaken = 0.f, g_dmgDealt = 0.f;
    inline bool      g_ctlKillsOk = false, g_ctlDmgOk = false;
    inline int       g_lastKills = -1;
    inline float     g_lastDealt = -1.f;

    // our health / life
    inline uintptr_t g_hpPawn = 0;
    inline int       g_hp = 0;
    inline bool      g_prevAlive = false;

    struct PoseRec { int tick; float pitch, yaw, speed; bool duck, ground, aa; };
    inline PoseRec g_pose[kPoseRing] = {};

    // ---- helpers ----
    inline const char* Nth(const char* list, int n) {   // "a\0b\0c\0" -> the n-th
        const char* p = list;
        for (int i = 0; i < n && *p; ++i) p += strlen(p) + 1;
        return *p ? p : "?";
    }
    inline const char* OnOff(bool b) { return b ? "on" : "off"; }

    inline void ReadName(uintptr_t client, int slot, char (&out)[32]) {
        strcpy_s(out, "?");
        uintptr_t ctrl = slot > 0 ? GetEntityByIndex(client, slot) : 0;
        if (!ctrl) return;
        struct N { char c[32]; };
        N nm = Read<N>(ctrl + EO::m_iszPlayerName);
        nm.c[31] = 0;
        for (char& c : nm.c) if (c && (c < 32 || c == 127)) c = '_';
        if (nm.c[0]) memcpy(out, nm.c, sizeof(out));
    }

    // ---- [cfg] ----
    inline std::string CfgLine() {
        const Config& c = g_cfg;
        char prof[ConfigIO::kMaxName + 1];
        ConfigIO::LoadedName(prof, sizeof(prof));
        std::string hb;
        for (int i = 0; i < Ragebot::HbCount; ++i)
            if (c.rage_hitboxes & (1 << i)) { if (!hb.empty()) hb += ','; hb += Ragebot::kHitboxNames[i]; }
        if (hb.empty()) hb = "none";
        char buf[900];
        snprintf(buf, sizeof(buf),
                 "[cfg] profile %s%s | rage %s key %s target %s fov %.0f hitboxes %s multipoint %s head %.0f%% body %.0f%% "
                 "mindmg %d hitchance %.0f%% seedhc %s wait %d autowall %s autostop %s autoscope %s autofire %s rcs %s slowwalk %s team %s "
                 "| aa %s pitch %s yaw %s offset %.0f jitter %.0f spin %.0f "
                 "| move bhop %s strafe %s steps %d follow %s | olog %s",
                 prof[0] ? prof : "(none)", ConfigIO::g_testRunActive ? " (test run)" : "",
                 OnOff(c.rage_enabled), Nth(Ragebot::kKeyNames, Ragebot::KeyIndex(c.rage_key)),
                 Nth(Ragebot::kSelectNames, c.rage_target), c.rage_fov, hb.c_str(), OnOff(c.rage_multipoint),
                 c.rage_head_scale, c.rage_body_scale, c.rage_mindmg, c.rage_hitchance, OnOff(c.rage_seedhc), c.rage_seedwait,
                 OnOff(c.rage_autowall), Nth(Ragebot::kStopNames, c.rage_autostop), OnOff(c.rage_autoscope),
                 OnOff(c.rage_autofire), OnOff(c.rage_rcs), OnOff(c.rage_slowwalk), OnOff(c.rage_team_check),
                 OnOff(c.aa_enabled), Nth(AntiAim::kPitchNames, c.aa_pitch), Nth(AntiAim::kYawNames, c.aa_yaw),
                 c.aa_yaw_offset, c.aa_jitter, c.aa_spin_speed,
                 OnOff(c.bhop_enabled), Nth(Movement::kStrafeNames, c.strafe_mode), c.strafe_steps,
                 c.strafe_follow ? "view" : "view+wasd", OnOff(c.online_log));
        return buf;
    }
    inline uint64_t Hash(const std::string& s) {
        uint64_t h = 1469598103934665603ull;
        for (unsigned char ch : s) { h ^= ch; h *= 1099511628211ull; }
        return h;
    }
    inline void CheckCfg(ULONGLONG now) {
        if (g_cfgMs && now - g_cfgMs < kCfgCheckMs) return;
        g_cfgMs = now;
        std::string line = CfgLine();
        uint64_t h = Hash(line);
        if (h == g_cfgHash) return;
        g_cfgHash = h;
        InterlockedIncrement(&g_cfgLines);
        Log::Session("%s", line.c_str());
    }

    // ---- game rules: round counters ----
    struct Rules { bool ok = false; int startCnt = 0, endCnt = 0, played = 0; bool warmup = false; };
    inline Rules ReadRules(uintptr_t client) {
        static int s_idx = -1;
        static ULONGLONG s_scanMs = 0;
        static int32_t oRules = -2, oStart = 0, oEnd = 0, oPlayed = 0, oWarm = 0;
        Rules r;
        if (!client) return r;
        if (oRules == -2) {
            oRules  = Schema::Offset("C_CSGameRulesProxy", "m_pGameRules");
            oStart  = Schema::Offset("C_CSGameRules", "m_nRoundStartCount");
            oEnd    = Schema::Offset("C_CSGameRules", "m_nRoundEndCount");
            oPlayed = Schema::Offset("C_CSGameRules", "m_totalRoundsPlayed");
            oWarm   = Schema::Offset("C_CSGameRules", "m_bWarmupPeriod");
        }
        if (oRules <= 0 || (oStart <= 0 && oEnd <= 0)) return r;
        auto isRules = [client](int i) {
            uintptr_t id = GetIdentity(client, i);
            uintptr_t n = id ? Read<uintptr_t>(id + 0x20) : 0;   // CEntityIdentity designer name
            if (!n || !Read<uintptr_t>(id)) return false;
            char buf[16] = {};
            for (int k = 0; k < 15; ++k) { buf[k] = Read<char>(n + k); if (!buf[k]) break; }
            return strcmp(buf, "cs_gamerules") == 0;
        };
        if (s_idx < 0 || !isRules(s_idx)) {
            s_idx = -1;
            ULONGLONG now = GetTickCount64();
            if (now - s_scanMs < 2000) return r;               // the scan walks 4096 entities: at most every 2 s
            s_scanMs = now;
            for (int i = 1; i < 4096 && s_idx < 0; ++i) if (isRules(i)) s_idx = i;
            if (s_idx < 0) return r;
        }
        uintptr_t rules = Read<uintptr_t>(GetEntityByIndex(client, s_idx) + oRules);
        if (!rules) return r;
        r.ok = true;
        r.startCnt = oStart > 0 ? Read<uint8_t>(rules + oStart) : -1;
        r.endCnt   = oEnd > 0 ? Read<uint8_t>(rules + oEnd) : -1;
        r.played   = oPlayed > 0 ? Read<int32_t>(rules + oPlayed) : -1;
        r.warmup   = oWarm > 0 && Read<bool>(rules + oWarm);
        return r;
    }

    // ---- our controller's round stats (CCSPlayerController_ActionTrackingServices) ----
    inline void ReadCtlStats(uintptr_t controller, int& kills, float& dealt) {
        static int32_t oSvc = -2, oKills = 0, oDealt = 0;
        kills = -1; dealt = -1.f;
        if (oSvc == -2) {
            oSvc   = Schema::Offset("CCSPlayerController", "m_pActionTrackingServices");
            oKills = Schema::Offset("CCSPlayerController_ActionTrackingServices", "m_iNumRoundKills");
            oDealt = Schema::Offset("CCSPlayerController_ActionTrackingServices", "m_flTotalRoundDamageDealt");
        }
        if (oSvc <= 0 || !controller) return;
        uintptr_t svc = Read<uintptr_t>(controller + oSvc);
        if (!svc) return;
        if (oKills > 0) { int k = Read<int32_t>(svc + oKills); if (k >= 0 && k <= 128) kills = k; }
        if (oDealt > 0) { float d = Read<float>(svc + oDealt); if (std::isfinite(d) && d >= 0.f && d < 100000.f) dealt = d; }
    }

    inline void ResetRound(ULONGLONG now) {
        OnlineLog::g_round = {};
        g_roundMs = now;
        g_deaths = g_hurtN = g_killsCtl = 0;
        g_dmgTaken = g_dmgDealt = 0.f;
    }

    // One [round] line for the window since the last one (nothing to report: no line).
    inline void Flush(const char* why, const Rules& rs, ULONGLONG now) {
        const OnlineLog::RoundAcc& a = OnlineLog::g_round;
        int kills = g_ctlKillsOk ? g_killsCtl : a.kills;
        bool any = a.shots || a.hits || a.nofire || g_deaths || g_hurtN || kills || g_dmgDealt > 0.f;
        if (!any) { ResetRound(now); return; }
        char buf[1800];
        unsigned long long secs = g_roundMs ? (now - g_roundMs) / 1000 : 0;
        int o = snprintf(buf, sizeof(buf), "[round] %s | rounds played %d%s | %llum%02llus | shots %d hits %d head %d misses %d",
                         why, rs.ok ? rs.played : -1, rs.ok && rs.warmup ? " (warmup)" : "", secs / 60, secs % 60,
                         a.shots, a.hits, a.head, a.misses);
        auto add = [&](const char* fmt, auto... args) {
            if (o > 0 && o < (int)sizeof(buf)) o += snprintf(buf + o, sizeof(buf) - o, fmt, args...);
        };
        bool first = true;
        for (int i = 0; i < OnlineLog::RCount; ++i)
            if (a.reason[i]) { add("%s%s %d", first ? " (" : ", ", OnlineLog::kReasonNames[i], a.reason[i]); first = false; }
        if (!first) add(")");
        add(" nofire %d unknown %d | kills %d%s deaths %d | dmg dealt %s taken %.0f | hurt %d",
            a.nofire, a.unknown, kills, g_ctlKillsOk ? "" : " (by ragebot shots)", g_deaths,
            g_ctlDmgOk ? std::to_string((int)(g_dmgDealt + 0.5f)).c_str() : "n/a", g_dmgTaken, g_hurtN);
        first = true;
        for (int s = 1; s <= 64; ++s) {
            if (!a.sShots[s] && !a.sHits[s]) continue;
            add("%s%d %s %d/%d/%d", first ? " | enemies (slot name shots/hits/hs):" : ",", s, a.name[s][0] ? a.name[s] : "?",
                a.sShots[s], a.sHits[s], a.sHead[s]);
            first = false;
        }
        InterlockedIncrement(&g_rounds);
        Log::Session("%s", buf);
        ResetRound(now);
    }

    inline void Round(const TickContext& ctx, ULONGLONG now) {
        Rules rs = ReadRules(ctx.client);
        // our round stats: deltas, so a reset at the round start (or a missed one) never subtracts
        int kills; float dealt;
        ReadCtlStats(ctx.controller, kills, dealt);
        g_ctlKillsOk = kills >= 0; g_ctlDmgOk = dealt >= 0.f;
        if (kills >= 0) { if (g_lastKills >= 0 && kills > g_lastKills) g_killsCtl += kills - g_lastKills; g_lastKills = kills; }
        if (dealt >= 0.f) { if (g_lastDealt >= 0.f && dealt > g_lastDealt) g_dmgDealt += dealt - g_lastDealt; g_lastDealt = dealt; }
        if (rs.ok) {
            bool ended = g_haveCounts && rs.endCnt != g_endCnt;
            bool started = g_haveCounts && rs.startCnt != g_startCnt;
            g_startCnt = rs.startCnt; g_endCnt = rs.endCnt; g_haveCounts = true;
            if (ended)        Flush("end", rs, now);
            else if (started) Flush("start (end not seen)", rs, now);   // no-op when the end already wrote it
            if (ended || started) return;
        }
        if (now - g_roundMs >= kPeriodMs) Flush(rs.ok ? "periodic 2 min (no round change)" : "periodic 2 min (round state unreadable)", rs, now);
    }

    // ---- [hurt] ----
    inline void PoseRecord(const TickContext& ctx) {
        PoseRec& p = g_pose[(unsigned)ctx.tick % kPoseRing];
        p.tick = ctx.tick;
        p.aa = AntiAim::g_active;
        p.pitch = p.aa ? AntiAim::g_sentPitch : ctx.view.x;
        p.yaw   = p.aa ? AntiAim::g_sentYaw : ctx.view.y;
        p.speed = OnlineLog::Speed2D(ctx.pawn);
        uint32_t fl = Read<uint32_t>(ctx.pawn + Movement::m_fFlags);
        p.duck = (fl & OnlineLog::FL_DUCKING) != 0;
        p.ground = (fl & Movement::FL_ONGROUND) != 0;
    }

    inline void Hurt(const TickContext& ctx, int dmg, int hpLeft) {
        bool killed = hpLeft <= 0;
        ++g_hurtN; g_dmgTaken += (float)dmg;
        // the attacker: the enemy whose view points closest at us
        Vector3 me = GetAbsOrigin(ctx.pawn);
        Vector3 meHead = ctx.eye, meBody = me + Vector3(0.f, 0.f, 40.f);
        int team = Read<uint8_t>(ctx.pawn + EO::m_iTeamNum);
        bool ffa = GameState::TeammatesAreEnemies() == 1;
        int best = 0; float bestErr = 1e9f; uintptr_t bestPawn = 0; Vector3 bestEye{};
        for (int s = 1; s <= 64; ++s) {
            uintptr_t p = EntityCache::g_slotPawn[s].load(std::memory_order_relaxed);
            if (!p || p == ctx.pawn) continue;
            if (!ffa && Read<uint8_t>(p + EO::m_iTeamNum) == team) continue;
            Vector3 eye = GetAbsOrigin(p) + Read<Vector3>(p + EO::m_vecViewOffset);
            Vector3 ea = Read<Vector3>(p + EO::m_angEyeAngles);
            float err = 1e9f;
            for (const Vector3& t : { meHead, meBody }) {
                Vector3 want = Aimbot::CalcAngle(eye, t);
                float dp = Aimbot::AngleDiff(ea.x, want.x), dy = Aimbot::AngleDiff(ea.y, want.y);
                float e = sqrtf(dp * dp + dy * dy);
                if (std::isfinite(e) && e < err) err = e;
            }
            if (err < bestErr) { bestErr = err; best = s; bestPawn = p; bestEye = eye; }
        }
        char who[160];
        char group[48] = "n/a (no attacker)";
        float yawVs = NAN;
        int ping = OnlineLog::PingMs(ctx.controller);
        int pingT = ping > 0 ? (ping * 64 + 999) / 1000 : 0;
        const PoseRec* pr = &g_pose[(unsigned)ctx.tick % kPoseRing];
        int back = pingT < kPoseRing - 1 ? pingT : kPoseRing - 1;
        const PoseRec& old = g_pose[(unsigned)(ctx.tick - back) % kPoseRing];
        if (old.tick == ctx.tick - back) pr = &old; else back = 0;
        if (best && bestErr <= kAimTol) {
            char name[32]; ReadName(ctx.client, best, name);
            uintptr_t w = GetActiveWeapon(ctx.client, bestPawn);
            int def = GetWeaponDefIndex(w);
            const char* wn = OnlineLog::WeaponName(def);
            char wbuf[16];
            if (!wn) { snprintf(wbuf, sizeof(wbuf), "def%d", def); wn = wbuf; }
            float dist = (bestEye - meHead).Length();
            snprintf(who, sizeof(who), "%s (%d) %s | aim error %.1f deg | %.0f u", name, best, wn, bestErr, dist);
            // hit group from the damage: open-air damage of their weapon per group at our head
            float pred[4] = {};
            const int groups[4] = { 1, 2, 3, 6 };
            if (Autowall::Begin(bestPawn, w)) {
                for (int k = 0; k < 4; ++k) pred[k] = Autowall::OpenDamage(bestEye, meHead, ctx.pawn, groups[k]);
            }
            Autowall::Begin(ctx.pawn, ctx.weapon);   // back to ours for the features after this
            int g = -1;
            if (pred[0] > 0.f) {
                if (killed) {
                    float body = pred[1] > pred[2] ? pred[1] : pred[2];
                    if ((float)dmg > body * 1.05f + 1.f) g = 1;
                } else {
                    float bd = 1e9f;
                    for (int k = 0; k < 4; ++k) {
                        if (!(pred[k] > 0.f)) continue;
                        float e = fabsf(pred[k] - (float)dmg);
                        if (e < bd) { bd = e; g = groups[k]; }
                    }
                }
            }
            if (g >= 0) snprintf(group, sizeof(group), "~%s (from the damage)", OnlineLog::GroupName(g));
            else        snprintf(group, sizeof(group), "%s", "? (damage does not tell)");
            float toAtt = Aimbot::CalcAngle(me, GetAbsOrigin(bestPawn)).y;
            yawVs = fabsf(Aimbot::AngleDiff(pr->yaw, toAtt));
        } else {
            snprintf(who, sizeof(who), "? (no enemy aiming at us%s: world / fall / grenade / out of view)", best ? ", closest off" : "");
        }
        char yawS[48];
        if (std::isfinite(yawVs)) snprintf(yawS, sizeof(yawS), "%.0f %s", yawVs, yawVs > 135.f ? "back to them" : (yawVs > 45.f ? "side" : "facing them"));
        else snprintf(yawS, sizeof(yawS), "%s", "n/a");
        char aa[96];
        if (g_cfg.aa_enabled)
            snprintf(aa, sizeof(aa), "aa %s pitch %s yaw %s offset %.0f jitter %.0f spin %.0f", pr->aa ? "active" : "on (not applied)",
                     Nth(AntiAim::kPitchNames, g_cfg.aa_pitch), Nth(AntiAim::kYawNames, g_cfg.aa_yaw),
                     g_cfg.aa_yaw_offset, g_cfg.aa_jitter, g_cfg.aa_spin_speed);
        else snprintf(aa, sizeof(aa), "%s", "aa off");
        InterlockedIncrement(&g_hurts);
        Log::Session("[hurt] %s-%d hp (%d left) | by %s | hitgroup %s | me %s pitch %.0f yaw %.0f, yaw vs attacker %s, %.0f u/s%s%s (%d ticks ago, ping %d) | %s | tick %d",
                     killed ? "killed: " : "", dmg, hpLeft > 0 ? hpLeft : 0, who, group, pr->aa ? "sent" : "view",
                     pr->pitch, pr->yaw, yawS, pr->speed, pr->ground ? " ground" : " air", pr->duck ? " duck" : "",
                     back, ping, aa, ctx.tick);
    }

    inline void Health(const TickContext& ctx) {
        if (ctx.alive) PoseRecord(ctx);
        if (g_prevAlive && !ctx.alive) ++g_deaths;
        g_prevAlive = ctx.alive;
        int hp = Read<int32_t>(ctx.pawn + EO::m_iHealth);
        if (hp < 0) hp = 0;
        if (ctx.pawn != g_hpPawn) { g_hpPawn = ctx.pawn; g_hp = hp; return; }
        if (hp < g_hp && g_hp > 0) Hurt(ctx, g_hp - hp, hp);
        g_hp = hp;
    }

    // ---- [mark] ----
    inline void Marker(const TickContext& ctx) {
        int vk = g_cfg.session_mark_key;
        if (vk != g_markVk) {                    // a new key: presses from before don't count
            g_markVk = vk;
            g_markEdge = Input::Edge{};
            g_markEdge.seen = vk > 0 ? Input::Presses(vk) : 0;
        }
        if (vk <= 0 || !g_markEdge.Pressed(vk)) return;
        char map[64] = {};
        GameState::Map(map, sizeof(map));
        int hp = ctx.pawn ? Read<int32_t>(ctx.pawn + EO::m_iHealth) : 0;
        InterlockedIncrement(&g_marks);
        Log::Session("[mark] %d user marked this moment | key %s | map %s | hp %d %s", ctx.tick,
                     Nth(kMarkKeyNames, MarkKeyIndex(vk)), map[0] ? map : "?", hp, ctx.alive ? "alive" : "dead");
    }

    // Once per tick (before OnlineLog::Tick), from HitFx::Tick.
    inline void Tick(const TickContext& ctx) {
        Log::g_sessionOn = g_cfg.session_log;
        if (!g_cfg.session_log) { g_cfgHash = 0; g_cfgMs = 0; g_hpPawn = 0; g_prevAlive = false; return; }
        if (ctx.tick < 0) return;
        static int s_lastTick = -1;
        if (ctx.tick == s_lastTick) return;
        s_lastTick = ctx.tick;
        ULONGLONG now = GetTickCount64();
        if (!g_roundMs) g_roundMs = now;
        int ep = GameState::MapEpoch();
        if (ep != g_epoch && GameState::IsInMap()) {
            if (g_epoch >= 0) Flush("map change", Rules{}, now);
            else ResetRound(now);
            g_epoch = ep;
            g_haveCounts = false; g_lastKills = -1; g_lastDealt = -1.f;
            g_hpPawn = 0; g_prevAlive = false;
            g_cfgHash = 0; g_cfgMs = 0;          // a [cfg] line at every map entry
        }
        CheckCfg(now);
        Marker(ctx);
        if (!ctx.pawn) return;
        Health(ctx);
        Round(ctx, now);
    }

    // ---- tests (tests/Script.hpp slog_* metrics): what the session file holds right now ----
    struct FileStats { bool exists = false; int cfg = 0, rounds = 0, hurts = 0, hurtsBy = 0, marks = 0, shotLines = 0; std::string lastCfg; };
    // shotLines: "[olog] shot#N -> <target> ... | aim ..." press lines with idLo <= N < idHi
    // (the outcome lines "shot#N -> hit / miss / no fire" are not counted).
    inline FileStats ReadFileStats(int idLo, int idHi) {
        FileStats f;
        if (!Log::g_sessionPath[0]) return f;
        FILE* fp = _fsopen(Log::g_sessionPath, "r", _SH_DENYNO);
        if (!fp) return f;
        f.exists = true;
        char line[2048];
        while (fgets(line, sizeof(line), fp)) {
            const char* m;
            if ((m = strstr(line, "[cfg] "))) {
                ++f.cfg;
                f.lastCfg = m;
                while (!f.lastCfg.empty() && (f.lastCfg.back() == '\n' || f.lastCfg.back() == '\r')) f.lastCfg.pop_back();
            }
            else if (strstr(line, "[round] ")) ++f.rounds;
            else if ((m = strstr(line, "[hurt] "))) { ++f.hurts; if (!strstr(m, "| by ? ")) ++f.hurtsBy; }
            else if (strstr(line, "[mark] ")) ++f.marks;
            else if ((m = strstr(line, "[olog] shot#"))) {
                int id = atoi(m + 12);
                bool press = strstr(m, " | aim ") != nullptr;   // outcome lines have no aim part
                if (press && id >= idLo && id < idHi) ++f.shotLines;
            }
        }
        fclose(fp);
        return f;
    }
}
