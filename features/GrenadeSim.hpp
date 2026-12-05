#pragma once
#include <cmath>
#include "../math/Vector.hpp"

// Grenade flight model: the throw and the tick-by-tick flight of CBaseCSGrenadeProjectile
// (CS:GO's CBaseCSGrenade::ThrowGrenade / PhysicsToss / ResolveFlyCollisionCustom, which
// CS2 still follows). No game memory here: the caller hands in a hull trace, so the model
// can be compiled and checked on its own (features/World.hpp traces the world with
// engine/Trace.hpp's RayNormal).
//
// Throw (server, at release):
//   pitch' = pitch - (90 - |pitch|) * 10 / 90         (aims a little higher, never straight down)
//   speed  = clamp(750 * 0.9, 15, 750) * (0.3 + 0.7 * strength)   strength 1 = attack, 0 = attack2, 0.5 both
//   src    = eye + (0, 0, 12 * strength - 12); hull (+-2) trace 22 units along the throw, back 6
//   vel    = forward(pitch', yaw) * speed + player velocity * 1.25
// Flight, every 1/64 s tick:
//   gravity sv_gravity (800) x 0.4 = 320 u/s^2, applied as a half-step (move.z = average of
//   the old and new vz); a +-2 unit hull trace for the move (world only: players are ignored);
//   on a hit the velocity is reflected (clip with overbounce 2) and scaled by the elasticity
//   0.45; below 30 u/s it stops (on a floor, normal z > 0.7, it rests; on a wall it drops);
//   a floor bounce spends the rest of the tick moving with the new velocity.
// Detonation (checked on the 0.2 s think ticks, like the game):
//   HE / flash: fuse 1.5 s (the first think after it); molotov / incendiary: the first floor
//   hit, or 2 s in the air; smoke / decoy: at rest.
namespace GrenadeSim {

    enum Type { HE, Flash, Smoke, Molotov, Decoy, TypeCount };
    inline const char* const kTypeNames[TypeCount] = { "HE", "Flash", "Smoke", "Molotov", "Decoy" };

    // item definition index -> Type (-1: not a grenade)
    inline int TypeOfDef(int def) {
        switch (def) {
            case 43: return Flash;   case 44: return HE;    case 45: return Smoke;
            case 46: return Molotov; case 47: return Decoy; case 48: return Molotov;   // incendiary flies like a molotov
            default: return -1;
        }
    }

    constexpr float kTick        = 1.f / 64.f;
    constexpr float kGravity     = 800.f * 0.4f;   // sv_gravity x the grenade's gravity scale
    constexpr float kElasticity  = 0.45f;
    constexpr float kStopSpeed   = 30.f;           // slower after a bounce: stops
    constexpr float kThrowSpeed  = 750.f;          // weapon throw velocity (every grenade)
    constexpr float kThrowScale  = 0.9f;
    constexpr float kInherit     = 1.25f;          // share of the player's velocity the grenade takes
    constexpr float kFuse        = 1.5f;           // HE / flash
    constexpr float kMollyAir    = 2.f;            // molotov / incendiary: detonates in the air after this
    constexpr float kThink       = 0.2f;           // the projectile's think period
    constexpr float kHull        = 2.f;            // half size of the projectile's box
    constexpr int   kMaxTicks    = 640;            // 10 s: a path that has not ended by then stops there
    constexpr int   kMaxBounces  = 32;

    struct Path {
        int     type = -1;
        int     n = 0;                       // points: pts[0] = src, then one per tick
        Vector3 pts[kMaxTicks + 1];
        int     nb = 0;                      // bounce points
        Vector3 bounce[kMaxBounces];
        Vector3 src{}, vel0{}, end{};
        int     ticks = 0;                   // flight time in ticks to `end`
        bool    detonated = false;           // false: still flying / rolling at kMaxTicks, or stuck
    };

    // Source angles (degrees, pitch down positive) -> unit vector
    inline Vector3 Forward(float pitch, float yaw) {
        const float k = 0.017453292f;
        float sp = sinf(pitch * k), cp = cosf(pitch * k), sy = sinf(yaw * k), cy = cosf(yaw * k);
        return Vector3(cp * cy, cp * sy, -sp);
    }

    // PhysicsClipVelocity: reflect off the plane (overbounce 2 = a mirror), tiny components to 0
    inline Vector3 ClipVelocity(const Vector3& in, const Vector3& n, float overbounce) {
        float back = in.Dot(n) * overbounce;
        Vector3 o = in - n * back;
        if (o.x > -0.1f && o.x < 0.1f) o.x = 0.f;
        if (o.y > -0.1f && o.y < 0.1f) o.y = 0.f;
        if (o.z > -0.1f && o.z < 0.1f) o.z = 0.f;
        return o;
    }

    // trace(a, b, fraction, normal) -> false when tracing is unavailable (the caller stops).
    // fraction 1 = clear; a hit with a zero normal = started inside a solid.
    template<class TraceFn>
    inline bool Throw(const Vector3& eye, const Vector3& view, const Vector3& playerVel, float strength,
                      TraceFn trace, Vector3& src, Vector3& vel) {
        strength = strength < 0.f ? 0.f : strength > 1.f ? 1.f : strength;
        float pitch = view.x;
        if (pitch > 180.f) pitch -= 360.f;
        else if (pitch < -180.f) pitch += 360.f;
        pitch -= (90.f - fabsf(pitch)) * 10.f / 90.f;
        Vector3 fwd = Forward(pitch, view.y);
        float speed = kThrowSpeed * kThrowScale;
        speed = speed < 15.f ? 15.f : speed > 750.f ? 750.f : speed;
        speed *= 0.3f + 0.7f * strength;
        Vector3 s = eye + Vector3(0.f, 0.f, strength * 12.f - 12.f);
        Vector3 dest = s + fwd * 22.f;
        float f = 1.f; Vector3 n;
        if (!trace(s, dest, f, n)) return false;
        src = s + (dest - s) * f - fwd * 6.f;
        vel = fwd * speed + playerVel * kInherit;
        return true;
    }

    template<class TraceFn>
    inline bool Simulate(int type, Vector3 pos, Vector3 vel, TraceFn trace, Path& p) {
        p.type = type; p.n = 0; p.nb = 0; p.src = pos; p.vel0 = vel; p.detonated = false; p.ticks = 0;
        p.pts[p.n++] = pos;
        const int think = (int)(kThink / kTick);   // 12 ticks
        bool rest = false;
        int stuck = 0, t = 0;
        for (; t < kMaxTicks; ++t) {
            const bool thinkTick = (t % think) == 0;
            const float time = t * kTick;
            if (rest) {   // on the ground and still: no gravity, no movement
                if (type == Smoke || type == Decoy) { if (thinkTick) { p.detonated = true; break; } }
                else if ((type == HE || type == Flash) && time > kFuse && thinkTick) { p.detonated = true; break; }
                else if (type == Molotov && time > kMollyAir) { p.detonated = true; break; }
                continue;
            }
            Vector3 move(vel.x * kTick, vel.y * kTick, 0.f);
            float vz = vel.z - kGravity * kTick;
            move.z = (vel.z + vz) * 0.5f * kTick;
            vel.z = vz;

            float f = 1.f; Vector3 n;
            if (!trace(pos, pos + move, f, n)) return false;
            Vector3 end = pos + move * f;
            const bool hit = f < 1.f;

            bool det = false;
            if (type == HE || type == Flash) det = time > kFuse && thinkTick;
            else if (type == Molotov)        det = (hit && n.z > 0.7f) || time > kMollyAir;
            else                             det = vel.Length() < 0.1f && thinkTick;
            if (det) {
                pos = end;
                if (p.n <= kMaxTicks) p.pts[p.n++] = pos;
                p.detonated = true;
                break;
            }

            if (hit && n.IsZero()) {   // no usable normal (inside a solid): keep going, give up after 3
                if (++stuck > 2) { pos = end; break; }
            } else if (hit) {
                stuck = 0;
                if (p.nb < kMaxBounces) p.bounce[p.nb++] = end;
                Vector3 nv = ClipVelocity(vel, n, 2.f) * kElasticity;
                const bool slow = nv.Dot(nv) < kStopSpeed * kStopSpeed;
                if (n.z > 0.7f) {
                    if (slow) { vel = Vector3(); rest = true; }
                    else {
                        vel = nv;
                        Vector3 m2 = nv * ((1.f - f) * kTick);
                        float f2 = 1.f; Vector3 n2;
                        if (!trace(end, end + m2, f2, n2)) return false;
                        end = end + m2 * f2;
                    }
                } else {
                    vel = slow ? Vector3() : nv;
                }
            }
            pos = end;
            if (p.n <= kMaxTicks) p.pts[p.n++] = pos;
        }
        p.end = pos;
        p.ticks = t;
        return true;
    }

    // Distance from q to the path's polyline (alignment-free: no tick matching needed).
    inline float DistToPath(const Path& p, const Vector3& q) {
        if (p.n <= 0) return 1e9f;
        float best = (q - p.pts[0]).Length();
        for (int i = 1; i < p.n; ++i) {
            Vector3 a = p.pts[i - 1], d = p.pts[i] - a;
            float L = d.Dot(d), t = L > 1e-6f ? (q - a).Dot(d) / L : 0.f;
            t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
            float dist = (q - (a + d * t)).Length();
            if (dist < best) best = dist;
        }
        return best;
    }
}
