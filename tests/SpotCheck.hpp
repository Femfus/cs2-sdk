#pragma once
// Included by tests/Scenarios.hpp (SDK_TESTS only). The one check that a setpos put the player
// on a usable spot, shared by the script verb "spot" (tests/Script.hpp), PushRageSetup's spot
// step, the antiaim scenario's fallback and the movement lanes (tests/Scenarios.hpp,
// tests/ScenariosMoveVis.hpp).
//
// Why (review H1-H3, M1): kNukeSpot's numbers mean something on de_nuke only. On another map
// a setpos there can leave the player in the void: a 2D "at the spot" check passed while it
// fell, and every line-of-sight trace hit nothing (fraction 1 = "clear"). So:
//  - a kNukeSpot spot needs de_nuke loaded (SpotMapGate: loads it once, then fails as ENV);
//  - "on the spot" is 3D and needs ground: within 24 units in 2D, kSpotZTol in height,
//    grounded, and world geometry within kFloorMax under the feet (StandAt);
//  - FreeDist (tests/Scenarios.hpp) gives -1 when a trace did not run, never "clear".

namespace Tests {

    inline bool    Grounded(uintptr_t pawn);                                          // tests/Scenarios.hpp
    inline Vector3 Velocity(uintptr_t pawn);
    inline float   Speed2D(const Vector3& v);
    inline float FreeDist(uintptr_t local, const Vector3& from, float yaw, float max);   // tests/Scenarios.hpp

    // de_nuke, Outside: a flat line of sight of ~1,775 units at eye and knee height
    // (found with the "probe" scenario). spot=here uses where you stand instead.
    struct Spot { float x, y, z, yaw; };
    inline const Spot kNukeSpot = { 1485.f, -672.f, -416.f, -72.7f };

    inline constexpr float kSpotXYTol = 24.f;   // 2D distance that counts as "on the spot"
    inline constexpr float kSpotZTol  = 40.f;   // height off the spot's z (falling 0.4 s is ~64 units)
    inline constexpr float kFloorMax  = 64.f;   // world geometry this close under the feet = a floor

    // A spot at kNukeSpot's coordinates (the "spot nuke" form, or its numbers typed out as
    // aa_sweep.txt does): a de_nuke spot.
    inline bool IsNukeSpot(const Spot& s) {
        return fabsf(s.x - kNukeSpot.x) < 2.f && fabsf(s.y - kNukeSpot.y) < 2.f && fabsf(s.z - kNukeSpot.z) < 2.f;
    }
    inline bool SpotMapOk(const Spot& s) { return !IsNukeSpot(s) || GameState::MapIs("de_nuke"); }

    // Before the setpos: a de_nuke spot on another map loads de_nuke (once; `mapAt` set, the
    // caller's map wait takes over) or, tried already, fails the run as ENV. True: return `out`.
    inline bool SpotMapGate(Run& r, const Spot& s, bool& tried, ULONGLONG& mapAt, Res& out) {
        if (SpotMapOk(s)) return false;
        char m[64]; GameState::Map(m, sizeof(m));
        if (tried) {
            r.envFail = true;
            out = r.Failf("spot (%.0f %.0f %.0f) is a de_nuke spot but the map is \"%s\" (loading de_nuke did not take): "
                          "no setpos (it would put the player outside the map)", s.x, s.y, s.z, m);
            return true;
        }
        tried = true;
        r.Out("spot (%.0f %.0f %.0f) is a de_nuke spot, the map is \"%s\": loading de_nuke first", s.x, s.y, s.z, m[0] ? m : "-");
        r.Cmd("%s", MapCmd("de_nuke").c_str());   // T52: the pinned game type / mode
        mapAt = GetTickCount64();
        out = Wait;
        return true;
    }

    // Distance from the feet down to world geometry (traced from 8 units above them), -1 when
    // nothing is within `max` or the trace did not run.
    inline float FloorBelow(uintptr_t local, const Vector3& feet, float max = kFloorMax) {
        if (!Trace::Ok()) return -1.f;
        Vector3 from = feet; from.z += 8.f;
        Vector3 to = feet; to.z -= max;
        uintptr_t hit = 0; bool traced = false;
        float f = Trace::Ray(local, from, to, Trace::kMaskShot, 3, 0.f, hit, traced);
        if (!traced || f >= 1.f) return -1.f;
        return f * (max + 8.f) - 8.f;
    }

    // Standing in the world: grounded with a floor under the feet (not falling through the void).
    inline bool OnWorldFloor(uintptr_t local) {
        return local && Grounded(local) && FloorBelow(local, GetAbsOrigin(local)) >= 0.f;
    }

    struct Stand {
        float d2 = 0.f, dz = 0.f, floor = -1.f;
        bool  grounded = false, ok = false;
        // "2D 3 off, height +1, grounded 1, floor 0" (for a failure line)
        const char* Text(char* buf, size_t n) const {
            if (floor >= 0.f) snprintf(buf, n, "2D %.0f units off, height %+.0f, grounded %d, floor %.0f below", d2, dz, grounded ? 1 : 0, floor);
            else snprintf(buf, n, "2D %.0f units off, height %+.0f, grounded %d, NO floor within %.0f units (outside the map?)", d2, dz, grounded ? 1 : 0, kFloorMax);
            return buf;
        }
    };
    // The player on (x, y, z) in 3D, on the ground, with world geometry under it.
    inline Stand StandAt(uintptr_t local, float x, float y, float z) {
        Stand s;
        if (!local) return s;
        Vector3 o = GetAbsOrigin(local);
        float dx = o.x - x, dy = o.y - y;
        s.d2 = sqrtf(dx * dx + dy * dy);
        s.dz = o.z - z;
        s.grounded = Grounded(local);
        s.floor = FloorBelow(local, o);
        s.ok = s.d2 < kSpotXYTol && fabsf(s.dz) < kSpotZTol && s.grounded && s.floor >= 0.f;
        return s;
    }
    inline Stand StandAt(uintptr_t local, const Spot& sp) { return StandAt(local, sp.x, sp.y, sp.z); }

    // A known start for scenarios that used to walk from "where the last test left us" (review
    // M7: steps' fresh, antiaim, stop_phys failed after a run that ended against a wall).
    // de_nuke: kNukeSpot, facing its yaw (open ~1,775 units along it). Another map, or spot=here:
    // where the player stands. Either way it must stand on the map's floor, else ENV.
    // Next once there; Wait while the setpos lands (at most 3 s); Fail (ENV) when not standing.
    struct OpenStart { int state = 0; ULONGLONG at = 0; };
    inline Res GoOpenStart(Run& r, OpenStart& s) {
        const Spot& sp = kNukeSpot;
        ULONGLONG now = GetTickCount64();
        if (s.state == 0) {
            s.state = 2;
            if (strcmp(r.Param("spot", "nuke"), "here") && GameState::MapIs("de_nuke")) {
                r.Cmd("sv_cheats 1; setpos %.1f %.1f %.1f; setang 0 %.1f 0", sp.x, sp.y, sp.z, sp.yaw);
                r.Out("start: the de_nuke rage spot (%.0f %.0f %.0f) yaw %.0f (spot=here: where the player stands)", sp.x, sp.y, sp.z, sp.yaw);
                s.state = 1; s.at = now;
                return Wait;
            }
        }
        if (s.state == 1) {
            Stand st = StandAt(r.local, sp);
            bool still = st.ok && Speed2D(Velocity(r.local)) < 1.f;
            ULONGLONG el = now - s.at;
            if (el < 300 || (!still && el < 3000)) {
                if (!st.ok && el > 1000 && (r.tick % 32) == 0)
                    r.Cmd("setpos %.1f %.1f %.1f; setang 0 %.1f 0", sp.x, sp.y, sp.z, sp.yaw);
                return Wait;
            }
            if (!st.ok) {
                char b[192];
                r.envFail = true;
                return r.Failf("not on the start spot (%.0f %.0f %.0f) after 3 s: %s", sp.x, sp.y, sp.z, st.Text(b, sizeof(b)));
            }
            s.state = 2;
        }
        if (!OnWorldFloor(r.local)) {
            Vector3 o = GetAbsOrigin(r.local);
            r.envFail = true;
            return r.Failf("not standing on the map's floor at (%.0f %.0f %.0f) (in the air, or outside the map): stand somewhere open", o.x, o.y, o.z);
        }
        return Next;
    }
}
