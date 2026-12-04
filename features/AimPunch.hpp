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
namespace AimPunch {

    inline constexpr const char* kSigPawnPunch =
        "40 53 48 83 EC 20 48 8B 89 ? ? ? ? 48 8B DA E8 ? ? ? ? 48 8B C3 48 83 C4 20 5B C3";
    // the service function's field reads, as in build 2000951 (displacements checked against the schema)
    //   movss xmm3,[rdi+INTERP] ; lea r9,[rdi+VEL] ; mov r8d,[rdi+TICK] ; lea r10,[rdi+ANGLE]
    using tGetPunch = Vector3*(__fastcall*)(uintptr_t pawn, Vector3* out, bool predicted);

    inline tGetPunch g_fn = nullptr;
    inline uintptr_t m_pAimPunchServices = 0;
    inline volatile LONG g_faults = 0;

    inline bool Ok() { return g_fn != nullptr; }

    inline bool Resolve() {
        g_fn = nullptr;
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
        Log::Ok("[aimpunch] GetAimPunch = client+0x%llX (services pawn+0x%X)",
                (unsigned long long)(f - (uintptr_t)GetModuleHandleA("client.dll")), svc);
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

    // The punch the next bullet of `pawn` (the local player) adds to its eye angles,
    // in degrees (pitch, yaw, roll). False (out = 0) when unavailable.
    inline bool Get(uintptr_t pawn, Vector3& out) {
        out = {};
        if (!g_fn || !pawn || !Read<uintptr_t>(pawn + m_pAimPunchServices)) return false;
        Vector3 p{};
        if (!SafeCall(pawn, p)) {
            if (InterlockedIncrement(&g_faults) == 1) Log::Error("[aimpunch] GetAimPunch faulted: recoil compensation off");
            g_fn = nullptr;
            return false;
        }
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || fabsf(p.x) > 90.f || fabsf(p.y) > 90.f) return false;
        out = p;
        return true;
    }
}
