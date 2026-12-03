#pragma once
#include <Windows.h>
#include <cmath>
#include <cstddef>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../offsets/offsets.hpp"
#include "../interfaces/CUserCMD.hpp"
#include "EntityList.hpp"

// Base anti-aim. Runs on the game thread AFTER the original CreateMove has built the
// command, rewrites the angles that get sent, fixes movement so WASD still follows the
// camera, then refreshes the move CRC.
//
// Only for -insecure / HvH servers. Valve servers clamp and validate sent angles.
//
// Movement fix note: forward/left are rotated as analog values. That is exact on
// servers with sv_quantize_movement_input 0 (the HvH norm). With quantization on,
// strafing directions will be approximate until the air-strafer's button logic is ported.
namespace AntiAim {

    // ---- button bits (InputBitMask_t) ----
    constexpr uint64_t IN_ATTACK  = 1ull << 0;
    constexpr uint64_t IN_JUMP    = 1ull << 1;
    constexpr uint64_t IN_USE     = 1ull << 5;
    constexpr uint64_t IN_ATTACK2 = 1ull << 11;

    // ---- schema ----
    inline uintptr_t m_MoveType = 0x525;          // C_BaseEntity, MoveType_t (uint8), schema-resolved
    constexpr uint8_t   MOVETYPE_NOCLIP = 7, MOVETYPE_OBSERVER = 8, MOVETYPE_LADDER = 9;

    // ---- CUserCmd (verified, see hooks/CreateMove.hpp) ----
    constexpr size_t kCmdBase        = 0x10 + offsetof(CSGOUserCmdPB, base);
    constexpr size_t kCmdButtonValue = 0x60;

    enum Pitch : int { PitchNone = 0, PitchDown, PitchUp, PitchZero, PitchCount };
    enum Yaw   : int { YawNone = 0, YawBackward, YawJitter, YawSpin, YawCount };
    inline const char* kPitchNames = "Off\0Down\0Up\0Zero\0";
    inline const char* kYawNames   = "Off\0Backward\0Jitter\0Spin\0";

    inline bool  g_active      = false;   // AA applied on the last tick
    inline float g_sentYaw     = 0.f;     // for debug / third-person model angles later
    inline float g_sentPitch   = 0.f;

    inline float Normalize(float a) {
        if (!std::isfinite(a)) return 0.f;
        a = fmodf(a + 180.f, 360.f);
        if (a < 0.f) a += 360.f;
        return a - 180.f;
    }

    inline bool LocalCanAA(uintptr_t client_base, uintptr_t pawn) {
        if (!pawn || !IsAlive(pawn)) return false;
        uint8_t mt = Read<uint8_t>(pawn + m_MoveType);
        if (mt == MOVETYPE_NOCLIP || mt == MOVETYPE_OBSERVER || mt == MOVETYPE_LADDER) return false;
        // never while a grenade is out: the throw would go in the fake direction
        if (IsGrenadeDef(GetWeaponDefIndex(GetActiveWeapon(client_base, pawn)))) return false;
        return true;
    }

    // Removes the mouse-look deltas from subtick steps (they would leak the real angles).
    // Button steps (WASD, jump, attack) are kept so the step list stays valid.
    inline void StripViewDeltas(CBaseUserCmdPB* base) {
        int n = base->subtick_moves.current_size;
        auto* rep = base->subtick_moves.rep;
        if (!rep || n <= 0 || n > 64) return;
        for (int i = 0; i < n; ++i) {
            CSubtickMoveStep* s = rep->elements[i];
            if (!s) continue;
            s->has_bits &= ~(CSUBTICKMOVESTEP_BITS_PITCH_DELTA | CSUBTICKMOVESTEP_BITS_YAW_DELTA);
            s->pitch_delta = 0.f;
            s->yaw_delta   = 0.f;
        }
    }

    // Rotates forward/left so the player still moves relative to the real view yaw.
    inline void FixMovement(CBaseUserCmdPB* base, float realYaw, float sentYaw) {
        float delta = (sentYaw - realYaw) * (3.14159265f / 180.f);
        float f = base->forwardmove, l = base->leftmove;
        float c = cosf(delta), s = sinf(delta);
        // in the sent frame, the wish direction must point the same way in world space
        float nf =  f * c + l * s;
        float nl = -f * s + l * c;
        base->forwardmove = (nf > 1.f) ? 1.f : (nf < -1.f ? -1.f : nf);
        base->leftmove    = (nl > 1.f) ? 1.f : (nl < -1.f ? -1.f : nl);
        base->has_bits |= CBASEUSERCMDPB_BITS_FORWARDMOVE | CBASEUSERCMDPB_BITS_LEFTMOVE;
    }

    // Refresh the move CRC: CCSGOInput vtable[6](input, cmd), which re-serialises the
    // base command (verified: it reads cmd+0x40 -> base -> viewangles).
    inline void RefreshCrc(void* input, void* cmd) {
        __try {
            void** vt = *reinterpret_cast<void***>(input);
            using fn_t = void(__fastcall*)(void*, void*);
            reinterpret_cast<fn_t>(vt[6])(input, cmd);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    inline bool ApplySeh(void* input, void* cmd, float pitchOut, float yawOut) {
        __try {
            auto* base = *reinterpret_cast<CBaseUserCmdPB**>(reinterpret_cast<uintptr_t>(cmd) + kCmdBase);
            if (!base || !base->viewangles) return false;

            float realYaw = base->viewangles->y;
            float yaw     = Normalize(realYaw + yawOut);

            if (std::isfinite(pitchOut)) base->viewangles->x = pitchOut; // NaN = keep real pitch
            base->viewangles->y = yaw;
            base->viewangles->has_bits |= 0x3;                 // x, y present
            base->has_bits |= CBASEUSERCMDPB_BITS_VIEWANGLES;

            StripViewDeltas(base);
            FixMovement(base, realYaw, yaw);

            g_sentPitch = base->viewangles->x;
            g_sentYaw   = yaw;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
        RefreshCrc(input, cmd);
        return true;
    }

    // Called from hkCreateMove after the original.
    inline void Run(void* input, void* cmd) {
        g_active = false;
        if (!g_cfg.aa_enabled || !input || !cmd) return;
        if (g_cfg.aa_pitch == PitchNone && g_cfg.aa_yaw == YawNone) return;

        uintptr_t client_base = GetModuleBase("client.dll");
        uintptr_t pawn = GetLocalPawn(client_base);
        if (!LocalCanAA(client_base, pawn)) return;

        // never while shooting or using: those must go where you actually look
        uint64_t buttons = Read<uint64_t>(reinterpret_cast<uintptr_t>(cmd) + kCmdButtonValue);
        if (buttons & (IN_ATTACK | IN_ATTACK2 | IN_USE)) return;

        // ---- pitch ----
        float pitch = NAN;
        switch (g_cfg.aa_pitch) {
            case PitchDown: pitch =  89.f; break;
            case PitchUp:   pitch = -89.f; break;
            case PitchZero: pitch =   0.f; break;
            default: break;
        }

        // ---- yaw (offset from the real view yaw) ----
        static bool  s_flip = false;
        static float s_spin = 0.f;
        float yawOff = 0.f;
        switch (g_cfg.aa_yaw) {
            case YawBackward:
                yawOff = 180.f + g_cfg.aa_yaw_offset;
                break;
            case YawJitter:
                s_flip = !s_flip;
                yawOff = 180.f + g_cfg.aa_yaw_offset + (s_flip ? g_cfg.aa_jitter : -g_cfg.aa_jitter) * 0.5f;
                break;
            case YawSpin:
                s_spin = Normalize(s_spin + g_cfg.aa_spin_speed);
                yawOff = s_spin;
                break;
            default:
                yawOff = 0.f;
                break;
        }

        g_active = ApplySeh(input, cmd, pitch, yawOff);
    }
}
