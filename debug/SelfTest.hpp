#pragma once
#include "../input/Input.hpp"
#include <Windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include "Log.hpp"
#include "../Config.hpp"
#include "../features/EntityList.hpp"
#include "../features/Skeleton.hpp"
#include "../features/EntityCache.hpp"
#include "../features/Glow.hpp"
#include "../features/AntiAim.hpp"
#include "../hooks/CreateMove.hpp"
#include "../engine/Trace.hpp"
#include "../engine/Visibility.hpp"
#include "../offsets/Runtime.hpp"
#include "../offsets/SchemaTable.hpp"

// Phase 0 self-test (ROADMAP.md, "Phase 0: Verify in game").
//
// Prints one line per Phase 0 item, so a single in-game run answers all of them:
//   PASS   works
//   FAIL   broken (the line says which layer)
//   WAIT   can't be judged yet (e.g. no other players alive, or the feature is off)
//   CHECK  needs your eyes (the line says what to look at)
//
// Runs once automatically 10 s after you're in a match with other players alive, and
// again whenever you press HOME. Render thread only (it reads the entity cache).
namespace SelfTest {

    enum Res { PASS, FAIL, WAIT, CHECK };

    inline void Line(Res r, const char* fmt, ...) {
#if SDK_DEBUG_CONSOLE
        static const char* tag[] = { "[PASS] ", "[FAIL] ", "[WAIT] ", "[CHECK]" };
        static const char* col[] = { "\x1b[32m", "\x1b[31m", "\x1b[33m", "\x1b[36m" };
        char buf[512];
        va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
        auto w = (r == FAIL) ? Log::Error : (r == PASS ? Log::Ok : (r == WAIT ? Log::Warn : Log::Info));
        w("%s%s\x1b[0m %s", col[r], tag[r], buf);
#else
        (void)r; (void)fmt;
#endif
    }

    // A pose is plausible if the bones sit where a standing or crouching player's would.
    struct BoneCheck { bool ok; const char* why; float headDz, pelvisDz, headXY, headNeck; };

    inline BoneCheck CheckBones(const CachedPlayer& p) {
        BoneCheck r{ false, "", 0, 0, 0, 0 };
        Skeleton::Pose pose;
        if (!Skeleton::ReadBones(p.pawn, pose))                           { r.why = "no bone array (modelState+0x80 null)"; return r; }
        if (!pose.ok[Skeleton::Head] || !pose.ok[Skeleton::Neck] ||
            !pose.ok[Skeleton::Spine3] || !pose.ok[Skeleton::Pelvis])     { r.why = "bone read failed"; return r; }
        const Vector3& head = pose.pos[Skeleton::Head];
        const Vector3& neck = pose.pos[Skeleton::Neck];
        const Vector3& chest = pose.pos[Skeleton::Spine3];
        const Vector3& pelvis = pose.pos[Skeleton::Pelvis];
        const Vector3& o = p.origin;
        r.headDz   = head.z - o.z;
        r.pelvisDz = pelvis.z - o.z;
        r.headXY   = sqrtf((head.x - o.x) * (head.x - o.x) + (head.y - o.y) * (head.y - o.y));
        float dx = head.x - neck.x, dy = head.y - neck.y, dz = head.z - neck.z;
        r.headNeck = sqrtf(dx * dx + dy * dy + dz * dz);
        if (r.headDz < 30.f || r.headDz > 80.f)       { r.why = "head not 30..80 units above the feet"; return r; }
        if (r.pelvisDz < 15.f || r.pelvisDz > 50.f)   { r.why = "pelvis not 15..50 units above the feet"; return r; }
        if (r.headXY > 30.f)                          { r.why = "head more than 30 units sideways from the origin"; return r; }
        if (r.headNeck < 2.f || r.headNeck > 16.f)    { r.why = "head-neck distance not 2..16 units"; return r; }
        if (!(chest.z > pelvis.z && chest.z < head.z)) { r.why = "chest not between pelvis and head"; return r; }
        r.ok = true; r.why = "ok";
        return r;
    }

    inline bool Printable(const char* s) {
        if (!s[0]) return false;
        for (const char* c = s; *c; ++c) if ((unsigned char)*c < 0x20) return false;
        return true;
    }

    inline void Run() {
        Log::Info("==== Phase 0 self-test (HOME to run again) ====");

        // 1. startup resolution
        {
            bool off = Offsets::g_scanned == Offsets::kEntryCount;
            bool sch = SchemaTable::g_resolved == SchemaTable::kCount;
            Line(off ? PASS : FAIL, "offsets %d/%d found by signature%s", Offsets::g_scanned, Offsets::kEntryCount,
                 off ? (Offsets::g_changed ? " (some CHANGED vs defaults: fine)" : "") : ": see the [offsets] lines at injection");
            Line(sch ? PASS : FAIL, "schema %d/%d field offsets resolved%s", SchemaTable::g_resolved, SchemaTable::kCount,
                 sch ? "" : ": see the [schema] lines at injection");
            Line(Trace::Ok() ? PASS : FAIL, "engine trace %s (calls so far: %ld)",
                 Trace::Ok() ? "resolved" : "NOT resolved: camera collision and visibility are off", Trace::Calls());
        }

        // 2. local player and entity iteration
        uintptr_t local = EntityCache::g_localPawn;
        int alive = 0;
        for (const CachedPlayer& p : EntityCache::Alive()) { (void)p; ++alive; }
        int team = EntityCache::g_localTeam;
        if (!local)
            Line(WAIT, "no local pawn: join a match (offline with bots is fine), then press HOME");
        else if (team != 2 && team != 3)
            Line(WAIT, "local pawn %p is on team %d: not in a match yet (main menu / loading / team select). Press HOME once you've spawned",
                 (void*)local, team);
        else
            Line(PASS, "local pawn %p via the local controller (team %s)", (void*)local, team == 2 ? "T" : "CT");

        if (!local || (team != 2 && team != 3)) { Log::Info("==== end self-test ===="); return; }
        if (alive == 0)
            Line(WAIT, "entity iteration: %d other players with pawns, none alive and in view yet. Add bots / wait for the round, then press HOME",
                 EntityCache::g_count);
        else
            Line(PASS, "entity iteration: %d other players, %d alive and not dormant", EntityCache::g_count, alive);

        // 3. names
        {
            int named = 0, total = 0; const char* bad = nullptr; const char* sample = nullptr;
            for (int i = 0; i < EntityCache::g_count; ++i) {
                const CachedPlayer& p = EntityCache::g_players[i];
                ++total;
                if (Printable(p.name)) { ++named; if (!sample) sample = p.name; }
                else if (!bad) bad = p.name;
            }
            if (!total)              Line(WAIT, "player names: no other players yet");
            else if (named == total) Line(PASS, "player names: %d/%d readable (e.g. \"%s\")", named, total, sample);
            else                     Line(FAIL, "player names: only %d/%d readable: m_iszPlayerName offset or the controller is wrong", named, total);
        }

        // 4. bones (array offset + indices)
        if (alive) {
            int ok = 0; const CachedPlayer* firstBad = nullptr; BoneCheck badRes{};
            for (const CachedPlayer& p : EntityCache::Alive()) {
                BoneCheck b = CheckBones(p);
                if (b.ok) ++ok;
                else if (!firstBad) { firstBad = &p; badRes = b; }
            }
            if (ok == alive)
                Line(PASS, "bones: %d/%d players have a plausible skeleton (head/neck/chest/pelvis)", ok, alive);
            else {
                Line(ok ? CHECK : FAIL, "bones: %d/%d plausible. First bad: \"%s\": %s (head dz=%.0f pelvis dz=%.0f head xy=%.0f head-neck=%.1f)",
                     ok, alive, firstBad->name, badRes.why, badRes.headDz, badRes.pelvisDz, badRes.headXY, badRes.headNeck);
                if (ok) Log::Info("        a few failures are normal for players mid-animation (planting, ladders, dying)");
            }
        }

        // 4b. bone indices by name (R2)
        if (!Skeleton::g_ok)
            Line(FAIL, "skeleton: CModel offsets not verified at injection: bones use the built-in indices (see the [skeleton] lines)");
        else if (!Skeleton::g_models)
            Line(WAIT, "skeleton: no player model read yet");
        else if (Skeleton::g_missing)
            Line(FAIL, "skeleton: models=%ld, %ld named bones missing (see the [skeleton] lines)", Skeleton::g_models, Skeleton::g_missing);
        else
            Line(PASS, "skeleton: models=%ld all named bones found", Skeleton::g_models);

        // 5. glow persistence
        if (!g_cfg.glow_enabled)
            Line(WAIT, "glow: turn Glow on (Visuals), wait a few seconds, press HOME");
        else if (Glow::g_kept + Glow::g_reset < 30)
            Line(WAIT, "glow: only %ld samples so far, wait a few seconds with enemies alive", Glow::g_kept + Glow::g_reset);
        else {
            double keptPct = 100.0 * Glow::g_kept / (double)(Glow::g_kept + Glow::g_reset);
            if (keptPct > 95.0)
                Line(CHECK, "glow: our values stay put between frames (%.0f%% of %ld). Now look: do enemies actually glow?",
                     keptPct, Glow::g_kept + Glow::g_reset);
            else
                Line(FAIL, "glow: the game resets our values (%.0f%% kept of %ld): apply glow elsewhere (ROADMAP R4)",
                     keptPct, Glow::g_kept + Glow::g_reset);
        }

        // 6. CreateMove + visibility
        {
            static long s_lastTicks = -1;
            long t = (long)CreateMove::g_ticks;
            if (!CreateMove::g_installed)  Line(FAIL, "CreateMove not hooked: bhop, visibility and anti-aim are off");
            else if (t <= 0)               Line(FAIL, "CreateMove hooked but never called (ticks=0)");
            else if (s_lastTicks >= 0 && t == s_lastTicks) Line(FAIL, "CreateMove stopped ticking since the last self-test");
            else                           Line(PASS, "CreateMove ticking (%ld ticks)", t);
            s_lastTicks = t;

            if (!Visibility::Wanted())
                Line(WAIT, "visibility: turn on ESP \"Visible check\" or aimbot \"Visible only\", then press HOME");
            else if (!Trace::Ok())
                Line(FAIL, "visibility: no engine trace");
            else {
                ULONGLONG last = Visibility::g_lastRun.load();
                ULONGLONG age  = last ? GetTickCount64() - last : ~0ULL;
                int checked = Visibility::g_checked.load(), vis = Visibility::g_visible.load();
                int needed = 0;   // players a feature reads visibility for (enemies, + team if the aimbot wants it)
                for (const CachedPlayer& p : EntityCache::Alive()) needed += Visibility::Needed(p.enemy) ? 1 : 0;
                if (!last || age > Visibility::kMaxAgeMs) Line(FAIL, "visibility: not updated in the last %llums", (unsigned long long)Visibility::kMaxAgeMs);
                else if (checked < needed) Line(FAIL, "visibility: %d of %d players have a fresh result", checked, needed);
                else Line(CHECK, "visibility: %d checked, %d visible now (%llums old). Walk behind a wall: 'visible' should drop",
                          checked, vis, (unsigned long long)age);
            }
        }

        // 7. anti-aim
        if (!g_cfg.aa_enabled)
            Line(WAIT, "anti-aim: off (test it on an -insecure server only)");
        else
            Line(CHECK, "anti-aim: %s, sending pitch %.1f yaw %.1f. Look in third person / a demo: does your model show it, and does movement still follow the camera?",
                 AntiAim::g_active ? "active" : "NOT active right now", AntiAim::g_sentPitch, AntiAim::g_sentYaw);

        Log::Info("==== end self-test ====");
    }

    // Call once per frame from Debug::Tick.
    inline void Tick() {
#if SDK_DEBUG_CONSOLE
        static bool autoRan = false;
        static Input::Edge home;
        static ULONGLONG readySince = 0;
        if (home.Pressed(VK_HOME)) Run();

        // "In a match" = we are on T or CT. In the main menu the background scene has a
        // local pawn on team 0 and non-player entities in the controller slots, so neither
        // the local pawn nor the player count alone are enough. Leaving the match re-arms
        // the automatic run for the next one.
        int team = EntityCache::g_localTeam;
        bool ready = EntityCache::g_localPawn && (team == 2 || team == 3) && EntityCache::g_count > 0;
        if (!ready) { readySince = 0; if (!EntityCache::g_localPawn) autoRan = false; return; }
        if (!readySince) readySince = GetTickCount64();
        if (!autoRan && GetTickCount64() - readySince > 10000) { autoRan = true; Run(); }
#endif
    }
}
