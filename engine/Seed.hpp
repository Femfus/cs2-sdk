#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include "../math/Vector.hpp"

// The spread seed of a shot, computed locally (no game code, no game state: standalone,
// unit-checked offline in the T18 scratchpad).
//
// Build 2000951 (static, resolver/NOTES.txt sec. 2a + jumpshot/NOTES.txt sec. 4):
//   primary attack -> client 0x8039A0 fills the attack record {tick, frac, shootpos,
//   angles}; seed = client 0xD20E30(&angles, tick):
//     q(a) = floorf(2 * AngleNormalize(a)) * 0.5           (0xD1A040: 0.5 deg buckets)
//     CSHA1 over 12 bytes { float q(pitch), float q(yaw), int tick }
//     seed = the dword at CSHA1 +0x64 = the first digest dword, read little-endian
//   spread (0xD216F0): tier0 RandomSeed(seed), then RandomFloat draws r1 [0,1),
//   a1 [0,2pi), r2 [0,1), a2 [0,2pi) (features/Ragebot.hpp "hit chance").
// Measured in game (sv_usercmd_custom_random_seed 0, the default): the stream is seeded
// with seed + 1 (Draw). SSG 08 at 1500, rage_seedhc on: 12/12 predicted hits hit with + 1,
// 0/10 with the plain seed; with sv_usercmd_custom_random_seed 1 (the server's own seed)
// 3/12. The seed itself (Compute, ShotLog's "seed=" comparison) stays the digest dword.
// tier0's RandomSeed / RandomFloat use ONE shared stream (the game's own spread and
// everything else draws from it): calling them would change the game's numbers. So the
// stream (CUniformRandomStream, Park-Miller with a 32-entry shuffle table) is
// reimplemented here and never touches tier0.
// OPEN (tester): which tick (attack tick vs tick base), angles with or without the aim
// punch, digest word / byte order. features/ShotLog.hpp compares every shot with the
// server's "seed=" (weapon_accuracy_logging) and, on a mismatch, tries the variants
// (Variant below) and logs the one that matches.
namespace Seed {

    // ---- SHA1 (FIPS 180-1) ----
    struct Sha1 {
        uint32_t h[5];
        static uint32_t Rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
        void Block(const uint8_t* p) {
            uint32_t w[80];
            for (int i = 0; i < 16; ++i)
                w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
            for (int i = 16; i < 80; ++i) w[i] = Rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
            for (int i = 0; i < 80; ++i) {
                uint32_t f, k;
                if (i < 20)      { f = (b & c) | (~b & d);           k = 0x5A827999; }
                else if (i < 40) { f = b ^ c ^ d;                    k = 0x6ED9EBA1; }
                else if (i < 60) { f = (b & c) | (b & d) | (c & d);  k = 0x8F1BBCDC; }
                else             { f = b ^ c ^ d;                    k = 0xCA62C1D6; }
                uint32_t t = Rol(a, 5) + f + e + k + w[i];
                e = d; d = c; c = Rol(b, 30); b = a; a = t;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
        }
        // digest of `n` bytes (n <= 55: one block), 20 bytes big-endian per word
        void Digest(const void* data, size_t n, uint8_t out[20]) {
            h[0] = 0x67452301; h[1] = 0xEFCDAB89; h[2] = 0x98BADCFE; h[3] = 0x10325476; h[4] = 0xC3D2E1F0;
            uint8_t blk[64] = {};
            size_t len = n > 55 ? 55 : n;
            memcpy(blk, data, len);
            blk[len] = 0x80;
            uint64_t bits = (uint64_t)len * 8;
            for (int i = 0; i < 8; ++i) blk[63 - i] = (uint8_t)(bits >> (8 * i));
            Block(blk);
            for (int i = 0; i < 5; ++i) {
                out[i * 4] = (uint8_t)(h[i] >> 24); out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
                out[i * 4 + 2] = (uint8_t)(h[i] >> 8); out[i * 4 + 3] = (uint8_t)h[i];
            }
        }
    };

    // Valve's AngleNormalize: (-180, 180]
    inline float AngleNormalize(float a) {
        a = fmodf(a, 360.f);
        if (a > 180.f) a -= 360.f;
        if (a < -180.f) a += 360.f;
        return a;
    }
    inline float Bucket(float a) { return floorf(2.f * AngleNormalize(a)) * 0.5f; }

    // Which digest dword and byte order make the seed (word 0 little-endian = the game's,
    // see the top; the others only for the mismatch search in ShotLog).
    struct Variant { int word = 0; bool bigEndian = false; };

    inline void Digest(float pitch, float yaw, int tick, uint8_t out[20]) {
        uint8_t in[12];
        float qp = Bucket(pitch), qy = Bucket(yaw);
        memcpy(in, &qp, 4); memcpy(in + 4, &qy, 4); memcpy(in + 8, &tick, 4);
        Sha1 s;
        s.Digest(in, sizeof(in), out);
    }
    inline int32_t FromDigest(const uint8_t d[20], Variant v) {
        const uint8_t* p = d + 4 * (v.word >= 0 && v.word < 5 ? v.word : 0);
        uint32_t x = v.bigEndian ? ((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3])
                                 : ((uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]);
        return (int32_t)x;
    }
    // The seed of a shot sent with view angles (pitch, yaw) on attack tick `tick`.
    inline int32_t Compute(float pitch, float yaw, int tick, Variant v = {}) {
        uint8_t d[20];
        Digest(pitch, yaw, tick, d);
        return FromDigest(d, v);
    }

    // ---- CUniformRandomStream (tier0 RandomSeed / RandomFloat), local copy ----
    struct Rng {
        static constexpr int kIA = 16807, kIM = 2147483647, kIQ = 127773, kIR = 2836, kNTab = 32;
        static constexpr int kNDiv = 1 + (kIM - 1) / kNTab;
        int idum = 0, iy = 0, iv[kNTab] = {};

        // INT_MIN stays as it is (s < 0); the game's -idum on it wraps to INT_MIN (< 1 -> 1):
        // the negation goes through unsigned here so it is the same without signed overflow.
        void SetSeed(int s) { idum = s < 0 ? s : -s; iy = 0; }
        static int Neg(int v) { return (int)(0u - (uint32_t)v); }
        int Next() {
            int j, k;
            if (idum <= 0 || !iy) {
                if (Neg(idum) < 1) idum = 1; else idum = Neg(idum);
                for (j = kNTab + 7; j >= 0; --j) {
                    k = idum / kIQ;
                    idum = kIA * (idum - k * kIQ) - kIR * k;
                    if (idum < 0) idum += kIM;
                    if (j < kNTab) iv[j] = idum;
                }
                iy = iv[0];
            }
            k = idum / kIQ;
            idum = kIA * (idum - k * kIQ) - kIR * k;
            if (idum < 0) idum += kIM;
            j = iy / kNDiv;
            if (j >= kNTab || j < 0) j = (j % kNTab) & 0x7fffffff;
            iy = iv[j];
            iv[j] = idum;
            return iy;
        }
        float Float(float lo, float hi) {
            const double kAM = 1.0 / kIM;
            const float kRNMX = 1.f - 1.2e-7f;
            float fl = (float)(kAM * Next());
            if (fl > kRNMX) fl = kRNMX;
            return fl * (hi - lo) + lo;
        }
    };

    struct Draws { float r1, a1, r2, a2; };
    inline Draws Draw(int32_t seed) {
        Rng r;
        // the game seeds the spread stream with seed + 1 (measured, see the top); wraps at INT32_MAX
        r.SetSeed((int32_t)((uint32_t)seed + 1u));
        Draws d;
        d.r1 = r.Float(0.f, 1.f);
        d.a1 = r.Float(0.f, 6.2831853f);
        d.r2 = r.Float(0.f, 1.f);
        d.a2 = r.Float(0.f, 6.2831853f);
        return d;
    }

    // Spread shaping of one random radius (revolver secondary fire, Negev with recoil
    // index < 3): the same rule as Ragebot::ShapeR.
    inline float Shape(float r, int def, int mode, float recoil) {
        if (def == 64 && mode == 1) return 1.f - r * r;
        if (def == 28 && recoil < 3.f) {
            int j = 3;
            do { --j; r *= r; } while ((float)j > recoil);
            return 1.f - r;
        }
        return r;
    }

    // The bullet's unit direction for angles `ang` (sent + punch), the shot's inaccuracy
    // (min 1) and spread: forward + x * right + y * up with Source's AngleVectors basis
    // (roll 0): right = (sin y, -cos y, 0), up = (sin p cos y, sin p sin y, cos p).
    inline Vector3 Direction(const Vector3& ang, const Draws& d, float inacc, float spread, int def, int mode, float recoil) {
        const float kDeg = 0.017453292f;
        float sp = sinf(ang.x * kDeg), cp = cosf(ang.x * kDeg), sy = sinf(ang.y * kDeg), cy = cosf(ang.y * kDeg);
        Vector3 fwd(cp * cy, cp * sy, -sp), right(sy, -cy, 0.f), up(sp * cy, sp * sy, cp);
        float r1 = Shape(d.r1, def, mode, recoil) * inacc, r2 = Shape(d.r2, def, mode, recoil) * spread;
        float x = cosf(d.a1) * r1 + cosf(d.a2) * r2, y = sinf(d.a1) * r1 + sinf(d.a2) * r2;
        return (fwd + right * x + up * y).Normalized();
    }
}
