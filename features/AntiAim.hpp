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

    // ---- keeping the camera on the real angles ----
    // At each tick boundary the game copies the finished command's view angles back into
    // the camera (dwViewAngles). Measured with a probe: about once per tick the camera held
    // exactly the fake yaw we sent. The next call then started from the fake angles and
    // added the offset again, so the sent yaw flipped every tick (movement cancelled out,
    // the player stood still) and the screen looked straight down with pitch Down.
    // Whoever sends fake angles (anti-aim, silent aim) records them here; before the next
    // original CreateMove the camera is put back on the real angles if it took the fake ones.
    inline bool  g_fakeSent = false, g_savedThisCall = false;
    inline float g_realX = 0.f, g_realY = 0.f, g_fakeX = 0.f, g_fakeY = 0.f;
    inline volatile LONG g_restores = 0;   // debug: times the camera had to be put back

    inline void SaveFake(float realX, float realY, float fakeX, float fakeY) {
        if (!g_savedThisCall) { g_realX = realX; g_realY = realY; g_savedThisCall = true; }
        g_fakeX = fakeX; g_fakeY = fakeY;    // the last writer's angles are what gets sent
        g_fakeSent = true;
    }

    // Start of hkCreateMove, before the original.
    inline void RestoreView(uintptr_t client_base) {
        g_savedThisCall = false;
        if (!g_fakeSent || !client_base) return;
        g_fakeSent = false;
        uintptr_t va = client_base + offsets::client::dwViewAngles;
        Vector3 v = Read<Vector3>(va);
        auto diff = [](float a, float b) { float d = fmodf(a - b + 540.f, 360.f) - 180.f; return fabsf(d); };
        if (diff(v.x, g_fakeX) < 0.01f && diff(v.y, g_fakeY) < 0.01f) {
            v.x = g_realX; v.y = g_realY;
            Write<Vector3>(va, v);
            InterlockedIncrement(&g_restores);
        }
    }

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

    // ---- movement keys ----
    constexpr uint64_t IN_FORWARD   = 1ull << 3;
    constexpr uint64_t IN_BACK      = 1ull << 4;
    constexpr uint64_t IN_MOVELEFT  = 1ull << 9;
    constexpr uint64_t IN_MOVERIGHT = 1ull << 10;
    constexpr uint64_t kMoveKeys    = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;
    constexpr size_t   kCmdButtonChanged = 0x68;

    struct Rot { float c, s; };
    inline void Rotate(const Rot& r, float f, float l, float& nf, float& nl) {
        // in the sent frame, the wish direction must point the same way in world space
        nf =  f * r.c + l * r.s;
        nl = -f * r.s + l * r.c;
    }

    // One movement key -> the key pointing the same way in the sent frame (nearest axis).
    inline uint64_t MapKey(const Rot& r, uint64_t key) {
        float f = key == IN_FORWARD ? 1.f : key == IN_BACK ? -1.f : 0.f;
        float l = key == IN_MOVELEFT ? 1.f : key == IN_MOVERIGHT ? -1.f : 0.f;
        float nf, nl; Rotate(r, f, l, nf, nl);
        if (fabsf(nf) >= fabsf(nl)) return nf >= 0.f ? IN_FORWARD : IN_BACK;
        return nl >= 0.f ? IN_MOVELEFT : IN_MOVERIGHT;
    }

    inline uint64_t MapKeys(const Rot& r, uint64_t mask) {
        uint64_t out = mask & ~kMoveKeys;
        for (uint64_t k : { IN_FORWARD, IN_BACK, IN_MOVELEFT, IN_MOVERIGHT })
            if (mask & k) out |= MapKey(r, k);
        return out;
    }

    // Makes the sent command move the player relative to the real view yaw.
    //
    // CS2 also sends the movement keys (button state + per-key subtick steps) and the steps'
    // analog deltas; they are rotated the same way so the command never says "W" while the
    // analog value says "back". (The player standing still with yaw Backward was a
    // different bug: fake angles leaking into the camera, see RestoreView.)
    inline void FixMovement(void* cmd, CBaseUserCmdPB* base, float realYaw, float sentYaw) {
        float delta = (sentYaw - realYaw) * (3.14159265f / 180.f);
        Rot r{ cosf(delta), sinf(delta) };

        float nf, nl; Rotate(r, base->forwardmove, base->leftmove, nf, nl);
        base->forwardmove = (nf > 1.f) ? 1.f : (nf < -1.f ? -1.f : nf);
        base->leftmove    = (nl > 1.f) ? 1.f : (nl < -1.f ? -1.f : nl);
        base->has_bits |= CBASEUSERCMDPB_BITS_FORWARDMOVE | CBASEUSERCMDPB_BITS_LEFTMOVE;

        // button state on the command and in its protobuf copy
        uintptr_t c = reinterpret_cast<uintptr_t>(cmd);
        auto* value   = reinterpret_cast<uint64_t*>(c + kCmdButtonValue);
        auto* changed = reinterpret_cast<uint64_t*>(c + kCmdButtonChanged);
        *value   = MapKeys(r, *value);
        *changed = MapKeys(r, *changed);
        if (CInButtonStatePB* pb = base->buttons_pb) {
            pb->buttonstate1 = MapKeys(r, pb->buttonstate1);
            pb->buttonstate2 = MapKeys(r, pb->buttonstate2);
        }

        // subtick steps: key presses/releases and analog deltas
        int n = base->subtick_moves.current_size;
        auto* rep = base->subtick_moves.rep;
        if (!rep || n <= 0 || n > 64) return;
        for (int i = 0; i < n; ++i) {
            CSubtickMoveStep* st = rep->elements[i];
            if (!st) continue;
            if (st->button & kMoveKeys) st->button = MapKeys(r, st->button);
            if (st->has_bits & (CSUBTICKMOVESTEP_BITS_ANALOG_FORWARD_DELTA | CSUBTICKMOVESTEP_BITS_ANALOG_LEFT_DELTA)) {
                float df, dl; Rotate(r, st->analog_forward_delta, st->analog_left_delta, df, dl);
                st->analog_forward_delta = df;
                st->analog_left_delta    = dl;
                st->has_bits |= CSUBTICKMOVESTEP_BITS_ANALOG_FORWARD_DELTA | CSUBTICKMOVESTEP_BITS_ANALOG_LEFT_DELTA;
            }
        }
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

            float realYaw   = base->viewangles->y;
            float realPitch = base->viewangles->x;
            float yaw       = Normalize(realYaw + yawOut);

            if (std::isfinite(pitchOut)) base->viewangles->x = pitchOut; // NaN = keep real pitch
            base->viewangles->y = yaw;
            base->viewangles->has_bits |= 0x3;                 // x, y present
            base->has_bits |= CBASEUSERCMDPB_BITS_VIEWANGLES;

            StripViewDeltas(base);
            FixMovement(cmd, base, realYaw, yaw);

            g_sentPitch = base->viewangles->x;
            g_sentYaw   = yaw;
            SaveFake(realPitch, realYaw, g_sentPitch, g_sentYaw);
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

        uintptr_t client_base = Offsets::ClientBase();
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
