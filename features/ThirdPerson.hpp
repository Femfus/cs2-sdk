#pragma once
#include <Windows.h>
#include <MinHook.h>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <atomic>
#include <algorithm>
#include <vector>

#include "../Config.hpp"
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../offsets/offsets.hpp"
#include "../offsets/patterns.hpp"
#include "../math/Vector.hpp"
#include "EntityList.hpp"

// ============================================================================
// Third-person camera (CS2 build 14201)
//
// How it works (all checked against the 14201 client.dll bytes):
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
//   * The local pawn's draw check (client+0xB16FE0 on 14201) draws the local model
//     only while that same bool is set. So the bool is what makes the model show.
//   * Without sv_cheats, CAM_Think clears the bool every frame. So we set it again in
//     every OverrideView call, right before the game reads it.
//
// The field offsets, the CCSGOInput pointer and the vfunc index are NOT
// hard-coded. They are read at Install time from the `thirdperson` command's
// own code (kSigTpCmd). A game update that moves them is picked up
// automatically. If that code changes shape, Install fails closed.
//
// Camera collision copies the trace that CAM_Think uses for cam_collision
// (InitRay / InitTraceResult / InitFilter / TraceShape). All of these are read from
// that call site (kSigCamTrace), so it is the game's own working recipe.
// If any piece doesn't resolve, collision is turned off and the plain distance is used.
// ============================================================================

namespace ThirdPerson {

    // ---- anti-aim hook point ----------------------------------------------------
    // Called on the game thread from the OverrideView hook while third person is
    // active. If you set it and it returns true, `out` (pitch, yaw, roll) is the
    // angle the local model should show. Example (later):
    //   ThirdPerson::g_modelAnglesProvider = [](Vector3& a) {
    //       if (!g_cfg.aa_enabled) return false; a = AntiAim::g_sentAngles; return true; };
    // ApplyModelAngles() below is where it gets used. It is a stub for now.
    inline bool (*g_modelAnglesProvider)(Vector3& out) = nullptr;

    namespace detail {
        // signatures (byte-verified unique in 14201 client.dll)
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

        // CAM_Think collision trace block (client+0xB5CD0B on 14201)
        inline constexpr const char* kSigCamTrace =
            "E8 ? ? ? ? 48 8B 1D ? ? ? ? 33 C0 48 89 44 24 68 48 89 44 24 70 48 89 44 24 78 "
            "89 45 90 0F B6 45 99 24 C9 48 C7 45 80 FF FF FF FF 0C 49 48 C7 45 88 FF FF FF FF "
            "88 45 99 48 8D 05 ? ? ? ? 48 89 44 24 60 C7 45 94 FF FF 00 0F C6 45 98 03 C6 45 A0 00 "
            "41 B9 04 00 00 00 C6 44 24 20 0F 41 B8 01 30 0C 00 48 8D 4C 24 60 48 8B D6 "
            "E8 ? ? ? ? 48 8D 45 00 48 8B CB 48 89 44 24 28 4C 8D 4C 24 40 48 8D 44 24 60 "
            "4C 8D 44 24 30 48 89 44 24 20 48 8D 55 C8 E8 ? ? ? ? F3 0F 10 85 ? ? ? ?";
        constexpr int kTrInitRay    = 0x00; // call InitRay(ray, float mins_maxs[6])
        constexpr int kTrMgr        = 0x05; // mov rbx,[rip+X]  -> CGameTraceManager* global
        constexpr int kTrFilterVt   = 0x3B; // lea rax,[rip+X]  -> CTraceFilter vtable
        constexpr int kTrInitFilter = 0x6F; // call InitFilter(filter, pawn, mask, 4, 0xF)
        constexpr int kTrTrace      = 0x98; // call TraceShape(mgr, ray, start, end, filter, trace)
        constexpr int kTrFraction   = 0xA1; // movss xmm0,[rbp+X] -> trace.fraction (0xAC)
        // `lea rcx,[rbp+0]; call InitTraceResult` sits just before the block
        inline constexpr const char* kSigInitTrace = "48 8D 4D 00 E8 ? ? ? ? 48 8B 8F";

        // sanity check that the OverrideView match is the one that writes CViewSetup origin/angles
        inline constexpr const char* kSigOvBody = "F2 0F 11 87 A0 04 00 00 F3 0F 11 97 A8 04 00 00";

        using tOverrideView = void(__fastcall*)(void* clientMode, void* viewSetup);
        using tSetTpVfunc   = void(__fastcall*)(void* pawn, bool thirdPerson);
        using tInitRay      = void(__fastcall*)(void* ray, const float* minsMaxs);
        using tInitTrace    = void*(__fastcall*)(void* trace);
        using tInitFilter   = void(__fastcall*)(void* filter, void* skip, uint64_t mask, uint8_t layer, uint8_t flags);
        using tTraceShape   = bool(__fastcall*)(void* mgr, void* ray, const Vector3* start,
                                                const Vector3* end, void* filter, void* trace);

        inline bool          g_ready      = false;   // Install succeeded
        inline void*         g_target     = nullptr; // OverrideView address
        inline tOverrideView oOverrideView = nullptr;

        inline uintptr_t g_client = 0, g_textBeg = 0, g_textEnd = 0;
        inline uintptr_t g_input  = 0;               // CCSGOInput* (slot 0)
        inline uint32_t  o_inTP = 0, o_camAng = 0, o_state = 0, o_viewAng = 0, o_vfunc = 0;

        // collision
        inline bool        g_traceOk   = false;
        inline uintptr_t   g_mgrGlobal = 0, g_filterVt = 0;
        inline uint32_t    o_fraction  = 0;
        inline tInitRay    fInitRay    = nullptr;
        inline tInitTrace  fInitTrace  = nullptr;
        inline tInitFilter fInitFilter = nullptr;
        inline tTraceShape fTraceShape = nullptr;

        // state shared between Tick (Present thread) and the hook (game thread)
        inline std::atomic<bool> g_want{ false };
        inline std::atomic<bool> g_shutdown{ false };
        inline std::atomic<bool> g_applied{ false }; // written only by the hook thread
        inline bool              g_toggled = true;   // V state; on by default once enabled
        inline float             g_curDist = 0.f;

        inline int32_t Disp(uintptr_t a) { return *reinterpret_cast<int32_t*>(a); }
        inline uintptr_t RelAt(uintptr_t a, int off, int len) { return a + len + Disp(a + off); }

        inline bool InText(uintptr_t p) { return p >= g_textBeg && p < g_textEnd; }
        inline bool InImage(uintptr_t p) {
            if (!g_client) return false;
            auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(g_client + reinterpret_cast<IMAGE_DOS_HEADER*>(g_client)->e_lfanew);
            return p >= g_client && p < g_client + nt->OptionalHeader.SizeOfImage;
        }

        // masked scan of [start, start+len)
        inline uintptr_t FindIn(uintptr_t start, size_t len, const char* sig) {
            std::vector<int> b = Pattern::Parse(sig);
            if (b.empty() || b.size() > len) return 0;
            auto* p = reinterpret_cast<const uint8_t*>(start);
            for (size_t i = 0; i + b.size() <= len; ++i) {
                bool ok = true;
                for (size_t j = 0; j < b.size(); ++j)
                    if (b[j] != -1 && p[i + j] != (uint8_t)b[j]) { ok = false; break; }
                if (ok) return start + i;
            }
            return 0;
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

        inline void ResolveCollision() {
            g_traceOk = false;
            uintptr_t m = Pattern::Find("client.dll", kSigCamTrace);
            if (!m) { Log::Warn("[tp] CAM_Think trace block not found: collision off (fixed distance)"); return; }
            uintptr_t it = FindIn(m - 0x100, 0x100, kSigInitTrace);
            if (!it) { Log::Warn("[tp] InitTraceResult call not found: collision off"); return; }

            fInitRay    = reinterpret_cast<tInitRay>(RelAt(m + kTrInitRay, 1, 5));
            g_mgrGlobal = RelAt(m + kTrMgr, 3, 7);
            g_filterVt  = RelAt(m + kTrFilterVt, 3, 7);
            fInitFilter = reinterpret_cast<tInitFilter>(RelAt(m + kTrInitFilter, 1, 5));
            fTraceShape = reinterpret_cast<tTraceShape>(RelAt(m + kTrTrace, 1, 5));
            o_fraction  = (uint32_t)Disp(m + kTrFraction);
            fInitTrace  = reinterpret_cast<tInitTrace>(RelAt(it + 4, 1, 5));

            bool ok = InText((uintptr_t)fInitRay) && InText((uintptr_t)fInitFilter) &&
                      InText((uintptr_t)fTraceShape) && InText((uintptr_t)fInitTrace) &&
                      InImage(g_mgrGlobal) && InImage(g_filterVt) &&
                      o_fraction >= 0x40 && o_fraction < 0x180;

            // cross-check against the older standalone patterns (match on 14201)
            if (ok) {
                uintptr_t ts = Pattern::Find("client.dll", TRACESHAPE_PATTERN);
                if (ts && ts != (uintptr_t)fTraceShape) {
                    Log::Warn("[tp] TRACESHAPE_PATTERN (%p) != CAM_Think's TraceShape (%p)", (void*)ts, (void*)fTraceShape);
                    ok = false;
                }
                uintptr_t gm = Pattern::Find("client.dll", GAMETRACEMANAGER_PATTERN);
                if (gm && RelAt(gm, 3, 7) != g_mgrGlobal) {
                    Log::Warn("[tp] GAMETRACEMANAGER_PATTERN global differs from CAM_Think's");
                    ok = false;
                }
            }
            if (!ok) { Log::Warn("[tp] collision pieces failed validation: collision off"); return; }
            g_traceOk = true;
            Log::Ok("[tp] collision: TraceShape=client+0x%llX mgr=client+0x%llX fraction@+0x%X",
                    (unsigned long long)((uintptr_t)fTraceShape - g_client),
                    (unsigned long long)(g_mgrGlobal - g_client), o_fraction);
        }

        // ---- game-thread helpers (SEH-guarded, no C++ unwinding inside) ----

        // returns trace fraction in [0,1]; 1 = nothing hit (or tracing unavailable)
        inline float TraceFraction(uintptr_t pawn, const Vector3* start, const Vector3* end) {
            if (!g_traceOk) return 1.f;
            __try {
                void* mgr = *reinterpret_cast<void**>(g_mgrGlobal);
                if (!mgr) return 1.f;
                alignas(16) uint8_t ray[0x60]    = {};
                alignas(16) uint8_t filter[0x80] = {};
                alignas(16) uint8_t trace[0x200] = {};
                const float h = 6.f;
                const float hull[6] = { -h, -h, -h, h, h, h };

                fInitRay(ray, hull);
                fInitTrace(trace);
                // same field init CAM_Think does before InitFilter (inlined ctor)
                *reinterpret_cast<uintptr_t*>(filter + 0x00) = g_filterVt;
                *reinterpret_cast<int64_t*>(filter + 0x20)   = -1;
                *reinterpret_cast<int64_t*>(filter + 0x28)   = -1;
                *reinterpret_cast<uint32_t*>(filter + 0x30)  = 0;
                *reinterpret_cast<uint32_t*>(filter + 0x34)  = 0x0F00FFFF;
                filter[0x38] = 3;
                filter[0x39] = 0x49;
                filter[0x40] = 0;
                fInitFilter(filter, reinterpret_cast<void*>(pawn), 0xC3001, 4, 0x0F);

                fTraceShape(mgr, ray, start, end, filter, trace);
                float f = *reinterpret_cast<float*>(trace + o_fraction);
                if (!(f >= 0.f && f <= 1.f)) return 1.f;
                return f;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                g_traceOk = false;
                Log::Error("[tp] exception in camera trace: collision disabled");
                return 1.f;
            }
        }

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

        // ---- anti-aim integration stub ----
        // TODO(anti-aim): show `ang` on the local model. Not done yet because nothing
        // here is verified: the local model pose comes from the animation graph, and
        // writing m_angEyeAngles from here is not enough. Do it once AntiAim::g_sentAngles exists.
        inline void ApplyModelAngles(uintptr_t /*pawn*/, const Vector3& /*ang*/) {}

        inline void TurnOff(uintptr_t pawn) {
            Write<uint8_t>(g_input + o_inTP, 0);
            Write<int32_t>(g_input + o_state, 0);
            CallPawnSwitch(pawn, false);
            g_applied = false;
            Log::Info("[tp] off");
        }

        // runs on the game thread at the start of every OverrideView
        inline void OnOverrideView() {
            uintptr_t pawn  = Read<uintptr_t>(g_client + offsets::client::dwLocalPlayerPawn);
            bool      alive = pawn && IsAlive(pawn);
            bool      want  = g_want.load() && alive && !g_shutdown.load();

            if (!want) {
                if (g_applied) TurnOff(pawn);
                return;
            }

            if (!g_applied) {
                Write<int32_t>(g_input + o_state, 0);
                CallPawnSwitch(pawn, true);
                g_applied = true;
                g_curDist = 0.f;
                Log::Info("[tp] on");
            }

            // keep the bool set: CAM_Think clears it every frame without sv_cheats
            Write<uint8_t>(g_input + o_inTP, 1);

            Vector3 va = Read<Vector3>(g_input + o_viewAng); // pitch, yaw, roll
            float want_dist = (std::clamp)(g_cfg.thirdperson_dist, 30.f, 400.f);
            float dist = want_dist;

            if (g_traceOk) {
                Vector3 eye = GetAbsOrigin(pawn) + Read<Vector3>(pawn + EO::m_vecViewOffset);
                Vector3 fwd; AngleForward(va.x, va.y, fwd);
                Vector3 end = eye - fwd * want_dist;
                float frac = TraceFraction(pawn, &eye, &end);
                dist = want_dist * frac;
            }
            // snap in when blocked, ease back out when clear
            if (g_curDist <= 0.f || dist < g_curDist) g_curDist = dist;
            else g_curDist += (dist - g_curDist) * 0.2f;
            float d = (std::max)(g_curDist, 4.f);

            Write<float>(g_input + o_camAng + 0, va.x);
            Write<float>(g_input + o_camAng + 4, va.y);
            Write<float>(g_input + o_camAng + 8, d);

            if (g_modelAnglesProvider) {
                Vector3 a;
                if (g_modelAnglesProvider(a)) ApplyModelAngles(pawn, a);
            }
        }

        inline void __fastcall hkOverrideView(void* clientMode, void* viewSetup) {
            if (g_ready) OnOverrideView();
            oOverrideView(clientMode, viewSetup);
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

        // 2) OverrideView (ClientModeCSNormal vtable[16] on 14201)
        uintptr_t ov = Pattern::Find("client.dll", OVERRIDEVIEW_PATTERN);
        if (!ov || !FindIn(ov, 0x120, kSigOvBody)) {
            Log::Error("[tp] OverrideView %s: third person disabled", ov ? "body check failed" : "not found");
            return false;
        }

        // 3) collision (optional)
        ResolveCollision();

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
                o_inTP, o_camAng, o_state, o_viewAng, o_vfunc, g_traceOk ? "on" : "off");
        return true;
    }

    // Called once per frame from Present: key toggle + enable state.
    inline void Tick(bool menuOpen) {
        using namespace detail;
        if (!g_ready) return;

        static bool s_prevDown = false;
        bool down = (GetAsyncKeyState(g_cfg.thirdperson_key) & 0x8000) != 0;
        if (down && !s_prevDown && !menuOpen && g_cfg.thirdperson_enabled) {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            if (pid == GetCurrentProcessId()) g_toggled = !g_toggled;
        }
        s_prevDown = down;

        g_want = g_cfg.thirdperson_enabled && g_toggled && !g_shutdown.load();
        // also re-assert the bool here so a CAM_Think reset between OverrideView and the draw
        // check can't hide the model for a frame
        if (g_want.load() && g_applied.load()) Write<uint8_t>(g_input + o_inTP, 1);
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
