#pragma once
#include <Windows.h>
#include <cstdint>
#include <cmath>
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../interfaces/Schema.hpp"
#include "../math/Vector.hpp"

// Aim punch (recoil) of the local player, read through the game's own function.
//
// CS2 dropped m_aimPunchAngle. The punch now lives in CCSPlayer_AimPunchServices
// (C_CSPlayerPawn::m_pAimPunchServices, schema 0x1598 in build 2000951), schema fields:
//   +0x48 m_predictableBaseTick, +0x4C m_predictableBaseTickInterpAmount,
//   +0x50 m_predictableBaseAngle (QAngle), +0x5C m_predictableBaseAngleVel (QAngle),
//   +0xA0 m_unpredictableBaseTick, +0xA4 m_unpredictableBaseAngle (QAngle)
// The value at a given tick is not a field: the service simulates the decay from the
// base tick/angle/velocity (client+0x84DAF0, with a per-service cache at +0x68 / +0xB0)
// for the predictable and the unpredictable part and adds the two.
//
// What the shot uses (client.dll build 2000951):
//   client+0x80D450 builds the shot info of a weapon (from the input history entry the
//   attack started on) and ends with
//     mov rcx,[pawn+0x1598] ; lea rdx,[tmp] ; mov r9b,1 ; mov r8,shotinfo
//     call client+0x852820            ; GetAimPunch(service, out, tick info, true)
//     lea rdx,[tmp] ; mov rcx,&shotinfo.angles ; call client+0x7FD590   ; angles += punch
//   and FX_FireBullets (client+0xD20EE0) fires along those angles (+ spread). So the
//   bullet direction is eye angles + GetAimPunch() as is: the old weapon_recoil_scale
//   (2.0) is applied inside the service, and the cvar no longer exists in this build
//   (no "weapon_recoil_scale" string in client/server/engine2).
//   Recoil compensation = aim angles - punch.
//
// We call the pawn-level wrapper client+0x8CCEB0, the same service function with the
// current tick info (FX_FireBullets' debug print calls it this way, with r8b = 1):
//     push rbx ; sub rsp,20 ; mov rcx,[rcx+m_pAimPunchServices] ; mov rbx,rdx
//     call client+0x8528F0 ; mov rax,rbx ; add rsp,20 ; pop rbx ; ret
// Checked at load (fails closed: Ok() false, recoil compensation off with one warning):
// the wrapper matches once; its displacement equals the schema's m_pAimPunchServices;
// the service function it calls reads the schema's m_predictableBaseTick /
// m_predictableBaseTickInterpAmount / m_predictableBaseAngle / m_predictableBaseAngleVel
// at the displacements the schema gives.
// Game thread only: the service updates its cache when evaluated.
//
// At(): the punch at a given time, the way the shot itself asks for it. The shot info's tick
// info (8 bytes: int tick, float fraction) comes from the input history entry the attack
// started on (attack1_start_history_index): its player_tick_count + player_tick_fraction
// (client+0x80D450 reads the entry, client+0x852820 = GetAimPunch(service, out, &tickinfo,
// true)). The wrapper above uses the current tick info instead (client+0x852AA0: the tick
// base + fraction 0 in CreateMove), the start of the tick. Measured (T33, rage_settings x5 +
// box_head / rcs_on x5, the punch the predicted shot stored in the weapon, +0x1D9C, read the
// tick after): At(player tick + fraction) matched it to 0.0000 deg on all 550 shots; the
// wrapper was off by 0.04-0.07 deg on average, up to 0.33 deg late in a spray (the punch
// moves fast between the tick's start and the frame the click came in), enough to put
// head-only shots at 800 units onto the body. Resolved by signature and checked like the
// wrapper: it reads the schema's four predictable fields and calls the same decay function
// (client+0x84DAF0) as the wrapper's service function. Missing: At() is unavailable and the
// ragebot falls back to Get().
namespace AimPunch {

    inline constexpr const char* kSigPawnPunch =
        "40 53 48 83 EC 20 48 8B 89 ? ? ? ? 48 8B DA E8 ? ? ? ? 48 8B C3 48 83 C4 20 5B C3";
    // the service function's field reads, as in build 2000951 (displacements checked against the schema)
    //   movss xmm3,[rdi+INTERP] ; lea r9,[rdi+VEL] ; mov r8d,[rdi+TICK] ; lea r10,[rdi+ANGLE]
    using tGetPunch = Vector3*(__fastcall*)(uintptr_t pawn, Vector3* out, bool predicted);
    // GetAimPunch(service, out, tick info, predicted), build 2000951 client+0x852820:
    //   mov r11,rsp ; (saves) ; sub rsp,70 ; mov rbx,rcx ; mov [rsp+38],r9b ; mov [r11-48],r8 ;
    //   lea rax,[rcx+VEL] ; lea r10,[rcx+ANGLE] ; ... movss xmm3,[rbx+INTERP] ; mov rbp,rdx ;
    //   mov r8d,[rbx+TICK] ; lea rdx,[r11-18] ; add rcx,CACHE ; movzx edi,r9b ; call DECAY
    inline constexpr const char* kSigPunchAt =
        "4C 8B DC 49 89 5B 08 49 89 6B 10 49 89 73 18 57 48 83 EC 70 48 8B D9 44 88 4C 24 38 4D 89 43 ? "
        "48 8D 41 ? 4C 8D 51 ? 49 89 43 ? 49 8B F0 4D 89 53 ? F3 0F 10 5B ? 48 8B EA 44 8B 43 ? "
        "49 8D 53 ? 48 83 C1 ? 41 0F B6 F9 E8";
    struct TickInfo { int32_t tick; float frac; };
    using tPunchAt = Vector3*(__fastcall*)(uintptr_t service, Vector3* out, const TickInfo* ti, bool predicted);

    inline tGetPunch g_fn = nullptr;
    inline tPunchAt  g_at = nullptr;
    inline uintptr_t m_pAimPunchServices = 0;
    inline volatile LONG g_faults = 0;

    // A fault (for example a half-built pawn during a map load) turns that function off for
    // kRetryMs, then it is tried again; kGiveUp faults in a row without a good call in
    // between turn it off for the session (logged). g_fn / g_at stay the resolved functions
    // (Ok() = resolved); g_*OffUntil / g_*Dead say whether they may be called now.
    constexpr ULONGLONG kRetryMs = 1000;   // ~64 ticks
    constexpr int       kGiveUp  = 20;
    inline ULONGLONG     g_fnOffUntil = 0, g_atOffUntil = 0;
    inline int           g_fnRow = 0, g_atRow = 0;   // faults in a row
    inline bool          g_fnDead = false, g_atDead = false;
    inline volatile LONG g_fnFaults = 0, g_atFaults = 0, g_retries = 0;

    inline bool Ok() { return g_fn != nullptr; }

    // A fault of one of the two: off for kRetryMs (or for good after kGiveUp in a row).
    inline void Fault(const char* what, ULONGLONG& offUntil, int& row, bool& dead, volatile LONG& count, const char* fallback) {
        InterlockedIncrement(&g_faults);
        LONG n = InterlockedIncrement(&count);
        offUntil = GetTickCount64() + kRetryMs;
        if (++row >= kGiveUp) {
            dead = true;
            Log::Error("[aimpunch] %s faulted %d times in a row: off for this session (%s)", what, row, fallback);
        } else if (n == 1 || (n & 15) == 0) {
            Log::Warn("[aimpunch] %s faulted (%ld so far): %s, retried in %llu ms", what, (long)n, fallback,
                      (unsigned long long)kRetryMs);
        }
    }
    // May it be called now? (resolved, not given up, not inside a fault's wait)
    inline bool Usable(void* fn, ULONGLONG offUntil, bool dead) {
        if (!fn || dead) return false;
        if (offUntil && GetTickCount64() < offUntil) return false;
        return true;
    }

    // The shot's GetAimPunch (At). inner: the wrapper's service function (checked in Resolve);
    // both must call the same decay function, and this one must read the same four fields.
    inline void ResolveAt(uintptr_t inner, int32_t tick, int32_t interp, int32_t ang, int32_t vel, uintptr_t client) {
        g_at = nullptr;
        int n = Pattern::Count("client.dll", kSigPunchAt, 2);
        uintptr_t f = n == 1 ? Pattern::Find("client.dll", kSigPunchAt) : 0;
        if (!f) { Log::Warn("[aimpunch] shot-time GetAimPunch: %d matches: recoil compensation uses the tick start", n); return; }
        uintptr_t decay = f + 0x50 + Read<int32_t>(f + 0x4C);
        uintptr_t innerDecay = Read<uint8_t>(inner + 0x58) == 0xE8 ? inner + 0x5D + Read<int32_t>(inner + 0x59) : 0;
        bool fields = Read<uint8_t>(f + 0x23) == (uint8_t)vel && Read<uint8_t>(f + 0x27) == (uint8_t)ang &&
                      Read<uint8_t>(f + 0x37) == (uint8_t)interp && Read<uint8_t>(f + 0x3E) == (uint8_t)tick;
        if (!fields || !innerDecay || decay != innerDecay) {
            Log::Warn("[aimpunch] shot-time GetAimPunch client+0x%llX: fields %s, decay client+0x%llX vs the wrapper's client+0x%llX: recoil compensation uses the tick start",
                      (unsigned long long)(f - client), fields ? "ok" : "differ", (unsigned long long)(decay - client),
                      (unsigned long long)(innerDecay ? innerDecay - client : 0));
            return;
        }
        g_at = reinterpret_cast<tPunchAt>(f);
        Log::Ok("[aimpunch] shot-time GetAimPunch = client+0x%llX (decay client+0x%llX)",
                (unsigned long long)(f - client), (unsigned long long)(decay - client));
    }

    inline bool Resolve() {
        g_fn = nullptr;
        g_fnOffUntil = g_atOffUntil = 0; g_fnRow = g_atRow = 0; g_fnDead = g_atDead = false;
        int32_t svc = Schema::Offset("C_CSPlayerPawn", "m_pAimPunchServices");
        int32_t tick = Schema::Offset("CCSPlayer_AimPunchServices", "m_predictableBaseTick");
        int32_t interp = Schema::Offset("CCSPlayer_AimPunchServices", "m_predictableBaseTickInterpAmount");
        int32_t ang = Schema::Offset("CCSPlayer_AimPunchServices", "m_predictableBaseAngle");
        int32_t vel = Schema::Offset("CCSPlayer_AimPunchServices", "m_predictableBaseAngleVel");
        if (svc <= 0 || tick <= 0 || interp <= 0 || ang <= 0 || vel <= 0 || tick > 0x7F || interp > 0x7F || ang > 0x7F || vel > 0x7F) {
            Log::Warn("[aimpunch] schema fields missing (svc %d tick %d interp %d angle %d vel %d): recoil compensation off",
                      svc, tick, interp, ang, vel);
            return false;
        }
        int n = Pattern::Count("client.dll", kSigPawnPunch, 2);
        uintptr_t f = n == 1 ? Pattern::Find("client.dll", kSigPawnPunch) : 0;
        if (!f) { Log::Warn("[aimpunch] pawn punch wrapper: %d matches: recoil compensation off", n); return false; }
        if (Read<int32_t>(f + 9) != svc) {
            Log::Warn("[aimpunch] wrapper reads pawn+0x%X, schema says m_pAimPunchServices = 0x%X: recoil compensation off",
                      Read<int32_t>(f + 9), svc);
            return false;
        }
        uintptr_t inner = f + 21 + Read<int32_t>(f + 17);
        bool fieldsOk = false;
        if (Pattern::InCode("client.dll", inner)) {
            // look for the four field accesses in the first 0x80 bytes (modrm disp8 off rdi)
            bool sT = false, sI = false, sA = false, sV = false;
            for (int i = 0; i < 0x80; ++i) {
                uint8_t b0 = Read<uint8_t>(inner + i), b1 = Read<uint8_t>(inner + i + 1),
                        b2 = Read<uint8_t>(inner + i + 2), b3 = Read<uint8_t>(inner + i + 3),
                        b4 = Read<uint8_t>(inner + i + 4);
                if (b0 == 0xF3 && b1 == 0x0F && b2 == 0x10 && b3 == 0x5F && b4 == (uint8_t)interp) sI = true;  // movss xmm3,[rdi+d8]
                if (b0 == 0x4C && b1 == 0x8D && b2 == 0x4F && b3 == (uint8_t)vel) sV = true;                   // lea r9,[rdi+d8]
                if (b0 == 0x44 && b1 == 0x8B && b2 == 0x47 && b3 == (uint8_t)tick) sT = true;                  // mov r8d,[rdi+d8]
                if (b0 == 0x4C && b1 == 0x8D && b2 == 0x57 && b3 == (uint8_t)ang) sA = true;                   // lea r10,[rdi+d8]
            }
            fieldsOk = sT && sI && sA && sV;
        }
        if (!fieldsOk) {
            Log::Warn("[aimpunch] service function client+0x%llX does not read the schema's punch fields: recoil compensation off",
                      (unsigned long long)(inner - (uintptr_t)GetModuleHandleA("client.dll")));
            return false;
        }
        m_pAimPunchServices = (uintptr_t)svc;
        g_fn = reinterpret_cast<tGetPunch>(f);
        uintptr_t client = (uintptr_t)GetModuleHandleA("client.dll");
        Log::Ok("[aimpunch] GetAimPunch = client+0x%llX (services pawn+0x%X)", (unsigned long long)(f - client), svc);
        ResolveAt(inner, tick, interp, ang, vel, client);
        return true;
    }

    inline bool SafeCall(uintptr_t pawn, Vector3& out) {
        __try {
            Vector3 tmp{};
            g_fn(pawn, &tmp, true);
            out = tmp;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    inline bool SafeCallAt(uintptr_t svc, const TickInfo& ti, Vector3& out) {
        __try {
            Vector3 tmp{};
            g_at(svc, &tmp, &ti, true);
            out = tmp;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    inline bool AtOk() {
        return Usable(reinterpret_cast<void*>(g_fn), g_fnOffUntil, g_fnDead) &&
               Usable(reinterpret_cast<void*>(g_at), g_atOffUntil, g_atDead);
    }

    // The punch a bullet of `pawn` (the local player) fired at tick + frac (the attack's input
    // history entry: player_tick_count + player_tick_fraction) adds to its eye angles, in
    // degrees. False (out = 0) when unavailable: use Get().
    inline bool At(uintptr_t pawn, int tick, float frac, Vector3& out) {
        out = {};
        if (!AtOk() || !pawn || !std::isfinite(frac) || frac < 0.f || frac >= 1.f) return false;
        uintptr_t svc = Read<uintptr_t>(pawn + m_pAimPunchServices);
        if (!svc) return false;
        Vector3 p{};
        if (!SafeCallAt(svc, TickInfo{ tick, frac }, p)) {
            Fault("shot-time GetAimPunch", g_atOffUntil, g_atRow, g_atDead, g_atFaults, "using the tick start");
            return false;
        }
        if (g_atRow) { g_atRow = 0; InterlockedIncrement(&g_retries); }
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || fabsf(p.x) > 90.f || fabsf(p.y) > 90.f) return false;
        out = p;
        return true;
    }

    // The punch at the current tick info (the tick base, fraction 0 in CreateMove), in
    // degrees (pitch, yaw, roll). False (out = 0) when unavailable.
    inline bool Get(uintptr_t pawn, Vector3& out) {
        out = {};
        if (!Usable(reinterpret_cast<void*>(g_fn), g_fnOffUntil, g_fnDead) || !pawn || !Read<uintptr_t>(pawn + m_pAimPunchServices)) return false;
        Vector3 p{};
        if (!SafeCall(pawn, p)) {
            Fault("GetAimPunch", g_fnOffUntil, g_fnRow, g_fnDead, g_fnFaults, "recoil compensation off meanwhile");
            return false;
        }
        if (g_fnRow) { g_fnRow = 0; InterlockedIncrement(&g_retries); }
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || fabsf(p.x) > 90.f || fabsf(p.y) > 90.f) return false;
        out = p;
        return true;
    }
}
