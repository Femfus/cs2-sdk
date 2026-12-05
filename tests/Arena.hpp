#pragma once
// Included by tests/Script.hpp (SDK_TESTS only). The open arena for movement cases: the
// "arena" verb puts the player on a flat, open, wall-free floor (tests/README.md "Open arena").
// This file is the geometry part: the per-map candidates, the check of one spot with the
// engine's own traces (engine/Trace.hpp), and the session cache. The verb, the leash (re-centre)
// and the environment classification are in tests/Script.hpp.
//
// A spot is never trusted blindly: every candidate (and the cached spot) is traced again when
// a run asks for it, and after the teleport the player must stand there without damage or a
// fall for 1 s (the first time per spot and session) before a case runs on it.
#include <vector>
#include <string>
#include <cmath>
#include "../engine/Trace.hpp"

namespace Tests { namespace Arena {

    constexpr int   kDirs   = 16;      // directions checked around a spot (22.5 deg apart)
    constexpr float kFlat   = 12.f;    // floor within +-12 at 24 units: normal z > ~0.9 (slope < 26 deg)
    constexpr float kStep   = 16.f;    // floor change between two probes along a direction (step height 18)
    constexpr float kRise   = 48.f;    // floor within +-48 of the spot's anywhere in the cleared area
    constexpr float kHead   = 150.f;   // free space above the player's head (72 units tall)

    // Geometry only: the bullet mask without hitboxes / players / NPCs / debris, and the camera
    // mask (layer 4) plus 0x10, which a TraceShape caller of the game uses (0xC3011, see
    // engine/Trace.hpp "Hit entity"): taken to be player clip, so an invisible clip wall around
    // a roof counts as a wall. Both are traced and the nearer hit wins (arena_clip=0: bullets only).
    constexpr uint64_t kMaskWorld = Trace::kMaskShot & ~(uint64_t)(0x2 | 0x40000 | 0x80000 | 0x100000);
    constexpr uint64_t kMaskClip  = 0xC3011ull & ~(uint64_t)(0x40000 | 0x80000);
    inline bool g_useClip = true;

    // Fraction of the way from a to b before geometry (1 = clear). half > 0: a box of that half size.
    inline float Frac(uintptr_t skip, const Vector3& a, const Vector3& b, float half) {
        uintptr_t hit = 0;
        float f = Trace::Ray(skip, a, b, kMaskWorld, 3, half, hit);
        if (g_useClip) f = fminf(f, Trace::Ray(skip, a, b, kMaskClip, 4, half, hit));
        return f;
    }
    // Floor height under (x, y), tracing down from z for `depth` units; NAN when there is none.
    inline float FloorAt(uintptr_t skip, float x, float y, float z, float depth) {
        float f = Frac(skip, Vector3(x, y, z), Vector3(x, y, z - depth), 0.f);
        return f < 1.f ? z - f * depth : NAN;
    }

    struct Spot {
        float x = 0.f, y = 0.f, z = 0.f;   // z = the floor
        float yaw = 0.f;                    // the most open direction (bots are placed along it)
        float clear = 0.f;                  // the smallest clearance of the kDirs directions
        float clearYaw = 0.f;               // the clearance along yaw
        float dirs[kDirs] = {};             // clearance per direction (i * 22.5 deg)
    };
    inline float DirYaw(int i) { return (float)i * (360.f / kDirs); }

    // Clearance of a spot towards `yaw` (deg): the smaller of the two directions around it.
    inline float ClearAt(const Spot& s, float yaw) {
        float y = fmodf(yaw, 360.f); if (y < 0.f) y += 360.f;
        int i = (int)(y / (360.f / kDirs)) % kDirs, j = (i + 1) % kDirs;
        return fminf(s.dirs[i], s.dirs[j]);
    }

    struct Eval { bool ok = false; const char* why = ""; Spot s; };

    // Checks the spot under (x, y): the floor found tracing down a 32-unit box from zTop for `drop`
    // units, flat (4 rays at 24 units within kFlat), kHead free above the head, then per direction
    // the distance to the first wall (16-unit-wide boxes at foot height 20..48, above step height,
    // and head height 44..72) and to the first floor gap / step (line probes every 96 units, 192
    // past 900), up to `horizon`. beat >= 0: give up as soon as the walls alone show the smallest
    // clearance can't exceed it (the search's current best).
    inline Eval Evaluate(uintptr_t skip, float x, float y, float zTop, float drop, float horizon, float beat = -1.f) {
        Eval e;
        Spot& s = e.s;
        const float kDeg = 0.017453292f;
        float f = Frac(skip, Vector3(x, y, zTop), Vector3(x, y, zTop - drop), 16.f);
        if (f <= 0.0005f) { e.why = "start in solid"; return e; }
        if (f >= 1.f)     { e.why = "no floor"; return e; }
        float box = zTop - f * drop - 16.f;
        float fl = FloorAt(skip, x, y, box + 20.f, 60.f);
        if (std::isnan(fl)) { e.why = "no floor under the centre"; return e; }
        static const float kOff[4][2] = { { 24.f, 0.f }, { -24.f, 0.f }, { 0.f, 24.f }, { 0.f, -24.f } };
        for (auto& o : kOff) {
            float h = FloorAt(skip, x + o[0], y + o[1], fl + 20.f, 60.f);
            if (std::isnan(h) || fabsf(h - fl) > kFlat) { e.why = "floor not flat"; return e; }
        }
        // the box from 40..72 (its top at fl + 56) up to the head + kHead
        float up = Frac(skip, Vector3(x, y, fl + 40.f), Vector3(x, y, fl + 40.f + (72.f + kHead - 56.f)), 16.f);
        if (up < 0.99f) { e.why = "ceiling"; return e; }
        float wall[kDirs];
        float wallMin = horizon;
        for (int i = 0; i < kDirs; ++i) {
            Vector3 d(cosf(DirYaw(i) * kDeg), sinf(DirYaw(i) * kDeg), 0.f);
            wall[i] = horizon;
            for (float hz : { fl + 34.f, fl + 58.f }) {
                Vector3 from(x, y, hz);
                wall[i] = fminf(wall[i], Frac(skip, from, from + d * horizon, 14.f) * horizon);
            }
            wallMin = fminf(wallMin, wall[i]);
            if (beat >= 0.f && wallMin - 16.f <= beat) { e.why = "smaller than the best so far"; return e; }
        }
        for (int i = 0; i < kDirs; ++i) {
            Vector3 d(cosf(DirYaw(i) * kDeg), sinf(DirYaw(i) * kDeg), 0.f);
            float edge = wall[i], prev = fl;
            for (float t = 48.f; t < wall[i]; t += t < 900.f ? 96.f : 192.f) {
                float h = FloorAt(skip, x + d.x * t, y + d.y * t, prev + 24.f, 72.f);
                if (std::isnan(h) || fabsf(h - prev) > kStep || fabsf(h - fl) > kRise) { edge = t - 64.f; break; }
                prev = h;
            }
            s.dirs[i] = fmaxf(0.f, fminf(wall[i], edge) - 16.f);   // the player's half width
        }
        s.x = x; s.y = y; s.z = fl;
        int best = 0;
        s.clear = s.dirs[0];
        for (int i = 1; i < kDirs; ++i) {
            s.clear = fminf(s.clear, s.dirs[i]);
            if (s.dirs[i] > s.dirs[best]) best = i;
        }
        s.yaw = DirYaw(best) > 180.f ? DirYaw(best) - 360.f : DirYaw(best);
        s.clearYaw = s.dirs[best];
        e.ok = true;
        return e;
    }

    // Per-map candidates: big open floors, checked first (src "candidate"); without one that
    // passes, the verb searches rings around the player, the script's spot and these.
    struct Cand { const char* map; float x, y, z; };
    inline const Cand kCands[] = {
        // de_nuke Outside: the rage spot (tests/Scenarios.hpp kNukeSpot: ~1,775 units of flat line of
        // sight along yaw -72.7, measured with "probe") and 400 / 800 units along that line
        { "de_nuke", 1485.f, -672.f, -416.f }, { "de_nuke", 1604.f, -1054.f, -416.f }, { "de_nuke", 1723.f, -1436.f, -416.f },
        // de_dust2 (CT spawn, T spawn, mid) and de_mirage (T spawn, CT spawn): rough positions from
        // memory, NOT measured; the trace check decides, and a passing run prints the spot to pin here
        { "de_dust2", 290.f, 2200.f, -120.f }, { "de_dust2", -650.f, -770.f, 180.f }, { "de_dust2", -450.f, 850.f, -10.f },
        { "de_mirage", 1300.f, 0.f, -165.f }, { "de_mirage", -1700.f, -1950.f, -260.f },
    };

    // The session cache: the last spot that passed per map, and spots that failed after the
    // teleport (damage, fall, could not stand there), which are never chosen again.
    struct Cached { std::string map; Spot s; bool watched = false; };
    inline std::vector<Cached> g_cache;
    struct Bad { std::string map; float x, y; };
    inline std::vector<Bad> g_bad;

    inline const Cached* Find(const std::string& map) {
        for (auto& c : g_cache) if (c.map == map) return &c;
        return nullptr;
    }
    inline void Store(const std::string& map, const Spot& s) {
        for (auto& c : g_cache) if (c.map == map) { c.s = s; c.watched = true; return; }
        g_cache.push_back({ map, s, true });
    }
    // watched already (the 1 s check after the teleport passed this session)
    inline bool Watched(const std::string& map, const Spot& s) {
        const Cached* c = Find(map);
        return c && c->watched && fabsf(c->s.x - s.x) < 32.f && fabsf(c->s.y - s.y) < 32.f;
    }
    inline void MarkBad(const std::string& map, float x, float y) {
        g_bad.push_back({ map, x, y });
        for (size_t i = 0; i < g_cache.size(); ++i)
            if (g_cache[i].map == map && fabsf(g_cache[i].s.x - x) < 64.f && fabsf(g_cache[i].s.y - y) < 64.f) { g_cache.erase(g_cache.begin() + i); break; }
    }
    inline bool IsBad(const std::string& map, float x, float y) {
        for (auto& b : g_bad) if (b.map == map && fabsf(b.x - x) < 64.f && fabsf(b.y - y) < 64.f) return true;
        return false;
    }
}}
