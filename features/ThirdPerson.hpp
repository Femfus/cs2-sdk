#pragma once
#include "../input/Input.hpp"
#include "../hooks/InFlight.hpp"
#include <Windows.h>
#include <MinHook.h>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <atomic>
#include <algorithm>

#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../debug/Profile.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../offsets/offsets.hpp"
#include "../offsets/patterns.hpp"
#include "../math/Vector.hpp"
#include "../engine/Trace.hpp"
#include "EntityList.hpp"

// ============================================================================
// Third-person camera (CS2 build 2000951 / 1.42.0.1)
//
// How it works (all checked against the build 2000951 client.dll bytes):
//   * CCSGOInput (static object at client+dwCSGOInput) has a per-slot block
//     (stride 0x928, slot 0 at the start of the object):
//        +0x229 bool   m_bInThirdPerson
//        +0x230 QAngle third-person camera offset: pitch, yaw, distance
//        +0x6A8 int    camera transition state (the console commands set it to 0)
//   * The `thirdperson` console command sets +0x229 = 1, fills +0x230..+0x238 and
//     calls the local pawn's vfunc at +0x9D8 with true. `firstperson` does the
//     opposite with false. We copy those steps.
//   * ClientModeShared::OverrideView (called from ClientModeCSNormal::OverrideView,
//     which we hook) checks the bool. If it is set, it reads +0x230..+0x238 and moves
//     CViewSetup's origin back along the camera direction by the distance.
//   * The local pawn's draw check (client+0xB16FE0 on build 2000951) draws the local model
//     only while that same bool is set. So the bool is what makes the model show.
//   * Without sv_cheats, CAM_Think clears the bool every frame. So we set it again in
//     every OverrideView call, right before the game reads it.
//
// The field offsets, the CCSGOInput pointer and the vfunc index are NOT
// hard-coded. They are read at Install time from the `thirdperson` command's
// own code (kSigTpCmd). A game update that moves them is picked up
// automatically. If that code changes shape, Install fails closed.
//
// Camera collision uses engine/Trace.hpp, which copies the trace CAM_Think uses for
// cam_collision, minus the player / NPC contents (kMaskCameraWorld): only map geometry pulls
// the camera in. With the game's own mask a team mate standing behind us (or walking
// into us) stopped the trace at once and the camera snapped to the eye, which looked
// like being put back in first person. If tracing doesn't resolve, the plain distance is used.
// ============================================================================

namespace ThirdPerson {

    // (Showing anti-aim's angles on the local model is not done: the model pose comes from
    // the animation graph, and writing m_angEyeAngles is not enough. The unused hook point
    // for it was removed.)

    // Called on the game thread at the start of every OverrideView call (third person on or
    // off), before the view is set up from the camera angles: anti-aim puts the camera back
    // on the real view there if the game copied sent angles into it (hooks/Hooks.hpp).
    inline void (*g_beforeView)() = nullptr;
    // ... and after the original, with the finished CViewSetup (what this frame draws):
    // anti-aim counts the frames drawn with a sent angle (hooks/Hooks.hpp).
    inline void (*g_afterView)(const void* viewSetup) = nullptr;

    namespace detail {
        // signatures (byte-verified unique in build 2000951 client.dll)
        // `thirdperson` concommand body, from `mov r8,[CCSGOInput*]` to the pawn vcall
        inline constexpr const char* kSigTpCmd =
            "4C 8B 05 ? ? ? ? 41 8B 80 ? ? ? ? 85 C0 74 ? FF C8 48 63 C8 49 8B 80 ? ? ? ? "
            "48 69 D1 ? ? ? ? 48 05 ? ? ? ? 48 03 C2 EB ? 49 8D 80 ? ? ? ? 41 80 B8 ? ? ? ? 00 "
            "F2 0F 10 00 F2 0F 11 44 24 ? 75 ? F3 0F 10 44 24 ? F3 0F 10 4C 24 ? 41 C6 80 ? ? ? ? 01 "
            "F3 41 0F 11 80 ? ? ? ? F3 41 0F 11 88 ? ? ? ? 41 C7 80 ? ? ? ? 00 00 F0 41 "
            "41 C7 80 ? ? ? ? 00 00 00 00 8B 4C 24 ? E8 ? ? ? ? 48 85 C0 74 ? 4C 8B 00 B2 01 "
            "48 8B C8 41 FF 90 ? ? ? ?";
        // operand positions inside kSigTpCmd
        constexpr int kTpInputRel  = 0x00; // mov r8,[rip+X]        -> CCSGOInput* global
        constexpr int kTpViewAng   = 0x33; // lea rax,[r8+X]        -> view angles (0x688)
        constexpr int kTpCmpBool   = 0x3A; // cmp byte [r8+X],0     -> m_bInThirdPerson (0x229)
        constexpr int kTpSetBool   = 0x5A; // mov byte [r8+X],1     -> same field
        constexpr int kTpYaw       = 0x64; // movss [r8+X],xmm0     -> cam yaw   (0x234)
        constexpr int kTpPitch     = 0x6D; // movss [r8+X],xmm1     -> cam pitch (0x230)
        constexpr int kTpDist      = 0x74; // mov dword [r8+X],30.f -> cam dist  (0x238)
        constexpr int kTpState     = 0x7F; // mov dword [r8+X],0    -> cam state (0x6A8)
        constexpr int kTpVfunc     = 0xA0; // call [r8+X]           -> pawn vfunc (0x9D8)

        // sanity check that the OverrideView match is the one that writes CViewSetup origin/angles
        inline constexpr const char* kSigOvBody = "F2 0F 11 87 A0 04 00 00 F3 0F 11 97 A8 04 00 00";

        using tOverrideView = void(__fastcall*)(void* clientMode, void* viewSetup);
        using tSetTpVfunc   = void(__fastcall*)(void* pawn, bool thirdPerson);

        inline bool          g_ready      = false;   // Install succeeded
        inline void*         g_target     = nullptr; // OverrideView address
        inline tOverrideView oOverrideView = nullptr;

        inline uintptr_t g_client = 0, g_textBeg = 0, g_textEnd = 0;
        inline uintptr_t g_input  = 0;               // CCSGOInput* (slot 0)
        inline uint32_t  o_inTP = 0, o_camAng = 0, o_state = 0, o_viewAng = 0, o_vfunc = 0;

        // state shared between Tick (Present thread) and the hook (game thread)
        inline std::atomic<bool> g_want{ false };
        inline std::atomic<bool> g_shutdown{ false };
        inline std::atomic<bool> g_applied{ false }; // written only by the hook thread
        inline bool              g_toggled = true;   // V state; on by default once enabled
        inline float             g_curDist = 0.f;

        // zoom animation (thirdperson_anim): the camera distance eases out from 0 to the set
        // distance when third person turns on, back to 0 before it switches to first person,
        // and to the new value when the slider moves. Game thread (OverrideView) only.
        constexpr float kMinDist = 4.f;              // closest the camera gets (as before)
        // CAM_Think's camera mask without CONTENTS_PLAYER (bit 18) and CONTENTS_NPC (bit 19):
        // players never pull the camera in, walls / props still do.
        constexpr uint64_t kMaskCameraWorld = Trace::kMaskCamera & ~((1ull << 18) | (1ull << 19));
        static_assert(kMaskCameraWorld == 0x3001, "camera mask: players and NPCs off, the rest kept");
        inline std::atomic<float> g_camDist{ 0.f };  // camera distance last written (0 = not in third person); tests
        inline float             g_zoom = 0.f, g_zoomFrom = 0.f, g_zoomTo = 0.f;
        inline double            g_zoomT0 = 0.0;
        inline std::atomic<bool> g_leaving{ false }; // zooming in before first person (bool still set)

        inline double NowSec() {
            static LARGE_INTEGER f{};
            if (!f.QuadPart) QueryPerformanceFrequency(&f);
            LARGE_INTEGER c; QueryPerformanceCounter(&c);
            return (double)c.QuadPart / (double)f.QuadPart;
        }

        // Ease-out cubic from where the camera is now to `target`; retargets on any change.
        inline float ZoomStep(float target) {
            if (!g_cfg.thirdperson_anim) { g_zoom = g_zoomFrom = g_zoomTo = target; return target; }
            double now = NowSec();
            if (fabsf(target - g_zoomTo) > 0.01f) { g_zoomFrom = g_zoom; g_zoomTo = target; g_zoomT0 = now; }
            float speed = (std::clamp)(g_cfg.thirdperson_anim_speed, 0.25f, 4.f);
            float dur = 0.25f / speed;   // 250 ms at speed 1
            float u = (std::clamp)((float)((now - g_zoomT0) / dur), 0.f, 1.f);
            float v = 1.f - u;
            g_zoom = g_zoomFrom + (g_zoomTo - g_zoomFrom) * (1.f - v * v * v);
            return g_zoom;
        }

        inline int32_t Disp(uintptr_t a) { return *reinterpret_cast<int32_t*>(a); }
        inline uintptr_t RelAt(uintptr_t a, int off, int len) { return a + len + Disp(a + off); }

        inline bool InText(uintptr_t p) { return p >= g_textBeg && p < g_textEnd; }
        inline bool InImage(uintptr_t p) {
            if (!g_client) return false;
            auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(g_client + reinterpret_cast<IMAGE_DOS_HEADER*>(g_client)->e_lfanew);
            return p >= g_client && p < g_client + nt->OptionalHeader.SizeOfImage;
        }

        inline bool ResolveText() {
            g_client = GetModuleBase("client.dll");
            if (!g_client) return false;
            auto* nt  = reinterpret_cast<IMAGE_NT_HEADERS*>(g_client + reinterpret_cast<IMAGE_DOS_HEADER*>(g_client)->e_lfanew);
            auto* sec = IMAGE_FIRST_SECTION(nt);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
                if (!memcmp(sec->Name, ".text", 5)) {
                    g_textBeg = g_client + sec->VirtualAddress;
                    g_textEnd = g_textBeg + sec->Misc.VirtualSize;
                    return true;
                }
            }
            return false;
        }

        // ---- game-thread helpers (SEH-guarded, no C++ unwinding inside) ----

        // the pawn vfunc the thirdperson/firstperson commands call (viewmodel/visibility switch)
        inline void CallPawnSwitch(uintptr_t pawn, bool tp) {
            if (!pawn) return;
            __try {
                uintptr_t vt = *reinterpret_cast<uintptr_t*>(pawn);
                if (!InImage(vt)) return;
                uintptr_t fn = *reinterpret_cast<uintptr_t*>(vt + o_vfunc);
                if (!InText(fn)) return;
                reinterpret_cast<tSetTpVfunc>(fn)(reinterpret_cast<void*>(pawn), tp);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log::Error("[tp] exception in pawn vfunc +0x%X", o_vfunc);
            }
        }

        inline void AngleForward(float pitchDeg, float yawDeg, Vector3& f) {
            const float d2r = 3.14159265358979f / 180.f;
            float sp = sinf(pitchDeg * d2r), cp = cosf(pitchDeg * d2r);
            float sy = sinf(yawDeg * d2r),   cy = cosf(yawDeg * d2r);
            f = { cp * cy, cp * sy, -sp };
        }

        inline void TurnOff(uintptr_t pawn) {
            g_leaving = false;
            Write<uint8_t>(g_input + o_inTP, 0);
            Write<int32_t>(g_input + o_state, 0);
            CallPawnSwitch(pawn, false);
            g_applied = false;
            g_camDist.store(0.f, std::memory_order_relaxed);
            Log::Info("[tp] off");
        }

        // runs on the game thread at the start of every OverrideView
        inline void OnOverrideView() {
            uintptr_t pawn  = GetLocalPawn(g_client);
            bool      alive = pawn && IsAlive(pawn);
            bool      want  = g_want.load() && alive && !g_shutdown.load();

            if (!want) {
                if (!g_applied) return;
                // zoom back to the eye first (alive only: dead or unloading switches at once)
                bool zoomIn = g_cfg.thirdperson_anim && alive && !g_shutdown.load() && g_zoom > kMinDist + 0.5f;
                if (!zoomIn) { g_leaving = false; TurnOff(pawn); return; }
                g_leaving = true;
            } else {
                g_leaving = false;
            }

            if (!g_applied) {
                Write<int32_t>(g_input + o_state, 0);
                CallPawnSwitch(pawn, true);
                g_applied = true;
                g_curDist = 0.f;
                g_zoom = g_zoomFrom = g_zoomTo = 0.f;   // zoom out from the eye
                Log::Info("[tp] on");
            }

            // keep the bool set: CAM_Think clears it every frame without sv_cheats
            Write<uint8_t>(g_input + o_inTP, 1);

            Vector3 va = Read<Vector3>(g_input + o_viewAng); // pitch, yaw, roll
            float want_dist = (std::clamp)(g_cfg.thirdperson_dist, 30.f, 400.f);
            float dist = want_dist;

            if (Trace::Ok()) {
                Vector3 eye = GetAbsOrigin(pawn) + Read<Vector3>(pawn + EO::m_vecViewOffset);
                Vector3 fwd; AngleForward(va.x, va.y, fwd);
                Vector3 end = eye - fwd * want_dist;
                float frac = Trace::Fraction(pawn, eye, end, kMaskCameraWorld, 4, 6.f);
                dist = want_dist * frac;
            }
            // snap in when blocked, ease back out when clear
            if (g_curDist <= 0.f || dist < g_curDist) g_curDist = dist;
            else g_curDist += (dist - g_curDist) * 0.2f;
            // zoom animation on top: never further out than the collision allows
            float zoom = ZoomStep(want ? want_dist : 0.f);
            float d = (std::max)((std::min)(g_curDist, zoom), kMinDist);

            Write<float>(g_input + o_camAng + 0, va.x);
            Write<float>(g_input + o_camAng + 4, va.y);
            Write<float>(g_input + o_camAng + 8, d);
            g_camDist.store(d, std::memory_order_relaxed);
        }

        inline void __fastcall hkOverrideView(void* clientMode, void* viewSetup) {
            InFlight::Guard inflight(InFlight::OverrideView);   // R7: unload waits for this hook to return
            if (InFlight::g_unloading.load()) return oOverrideView(clientMode, viewSetup);
            PROFILE_ZONE_PTR(pzView, "thirdperson", "view");
            if (g_beforeView) g_beforeView();
            if (g_ready) { Profile::Scope z(pzView); OnOverrideView(); }
            oOverrideView(clientMode, viewSetup);
            if (g_afterView && viewSetup) g_afterView(viewSetup);
        }
    } // namespace detail

    // Pattern scans + MH_CreateHook (not enabled). Fails closed.
    inline bool Install() {
        using namespace detail;
        g_ready = false;
        if (!ResolveText()) { Log::Error("[tp] client.dll / .text not found"); return false; }

        // 1) thirdperson command: CCSGOInput pointer + field offsets + pawn vfunc
        uintptr_t m = Pattern::Find("client.dll", kSigTpCmd);
        if (!m) { Log::Error("[tp] thirdperson command signature not found: third person disabled"); return false; }

        uintptr_t inputGlobal = RelAt(m + kTpInputRel, 3, 7);
        uint32_t  cmpBool = (uint32_t)Disp(m + kTpCmpBool);
        uint32_t  setBool = (uint32_t)Disp(m + kTpSetBool);
        uint32_t  pitch   = (uint32_t)Disp(m + kTpPitch);
        uint32_t  yaw     = (uint32_t)Disp(m + kTpYaw);
        uint32_t  dist    = (uint32_t)Disp(m + kTpDist);
        o_state   = (uint32_t)Disp(m + kTpState);
        o_viewAng = (uint32_t)Disp(m + kTpViewAng);
        o_vfunc   = (uint32_t)Disp(m + kTpVfunc);
        uintptr_t input = InImage(inputGlobal) ? Read<uintptr_t>(inputGlobal) : 0;

        if (!input || cmpBool != setBool || yaw != pitch + 4 || dist != pitch + 8 ||
            cmpBool > 0x1000 || o_state > 0x2000 || o_viewAng > 0x2000 ||
            o_vfunc == 0 || o_vfunc > 0x2000 || (o_vfunc & 7)) {
            Log::Error("[tp] thirdperson command operands look wrong (input=%p bool=0x%X/0x%X cam=0x%X/0x%X/0x%X "
                       "vf=0x%X): third person disabled", (void*)input, cmpBool, setBool, pitch, yaw, dist, o_vfunc);
            return false;
        }
        g_input = input; o_inTP = cmpBool; o_camAng = pitch;

        // offsets.hpp cross-check (warn only: the live pointer is what the game itself uses)
        if (g_input != g_client + offsets::client::dwCSGOInput)
            Log::Warn("[tp] CCSGOInput %p != client+dwCSGOInput (%p): offsets.hpp may be stale",
                      (void*)g_input, (void*)(g_client + offsets::client::dwCSGOInput));
        if (g_input + o_viewAng != g_client + offsets::client::dwViewAngles)
            Log::Warn("[tp] input+0x%X != client+dwViewAngles: offsets.hpp may be stale", o_viewAng);

        // 2) OverrideView (ClientModeCSNormal vtable[16] on build 2000951)
        uintptr_t ov = Pattern::Find("client.dll", OVERRIDEVIEW_PATTERN);
        if (!ov || !Pattern::FindIn(ov, 0x120, kSigOvBody)) {
            Log::Error("[tp] OverrideView %s: third person disabled", ov ? "body check failed" : "not found");
            return false;
        }

        // 3) collision (optional)
        Trace::Resolve();

        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(ov), reinterpret_cast<void*>(&hkOverrideView),
                                     reinterpret_cast<void**>(&oOverrideView));
        if (st != MH_OK) {
            Log::Error("[tp] MH_CreateHook(OverrideView): %s", MH_StatusToString(st));
            return false;
        }
        g_target = reinterpret_cast<void*>(ov);
        g_ready  = true;
        Log::Ok("[tp] ready: OverrideView=client+0x%llX input=client+0x%llX inTP=+0x%X cam=+0x%X "
                "state=+0x%X viewang=+0x%X pawnvf=+0x%X collision=%s",
                (unsigned long long)(ov - g_client), (unsigned long long)(g_input - g_client),
                o_inTP, o_camAng, o_state, o_viewAng, o_vfunc, Trace::Ok() ? "on" : "off");
        return true;
    }

    // Called once per frame from Present: key toggle + enable state.
    inline void Tick(bool menuOpen) {
        using namespace detail;
        if (!g_ready) return;

        static Input::Edge s_key;
        // not while typing: a 'v' in the console or chat used to flip the camera
        if (s_key.Pressed(g_cfg.thirdperson_key) && !menuOpen && g_cfg.thirdperson_enabled &&
            !Input::GameCursorShown()) {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            if (pid == GetCurrentProcessId()) g_toggled = !g_toggled;
        }

        g_want = g_cfg.thirdperson_enabled && g_toggled && !g_shutdown.load();
        // also re-assert the bool here so a CAM_Think reset between OverrideView and the draw
        // check can't hide the model for a frame
        if ((g_want.load() || g_leaving.load()) && g_applied.load()) Write<uint8_t>(g_input + o_inTP, 1);
    }

    // Call on eject BEFORE MH_DisableHook: lets the hook switch back to first person on
    // the game thread (with the pawn vfunc), and falls back to clearing the bool directly.
    inline void Shutdown() {
        using namespace detail;
        if (!g_ready) return;
        g_shutdown = true;
        g_want = false;
        for (int i = 0; i < 50 && g_applied.load(); ++i) Sleep(5); // ~250 ms for an OverrideView call
        if (g_applied.load()) {
            Write<uint8_t>(g_input + o_inTP, 0);
            Write<int32_t>(g_input + o_state, 0);
            g_applied = false;
            Log::Warn("[tp] shutdown: hook didn't run, cleared m_bInThirdPerson directly");
        }
        g_ready = false;
    }
}
