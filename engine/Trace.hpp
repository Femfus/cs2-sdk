#pragma once
#include <Windows.h>
#include <cstdint>
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../offsets/patterns.hpp"
#include "../math/Vector.hpp"
#include "GameState.hpp"
#include <atomic>
#include <cmath>
#include <cstring>

// Engine ray trace (CGameTraceManager::TraceShape), shared by the third-person camera
// collision and the visibility check.
//
// Every piece is read from the call site CAM_Think uses for cam_collision, so it is the
// game's own working recipe: InitRay, InitTraceResult, InitFilter, the trace manager
// global, the CTraceFilter vtable and the offset of the fraction in the result. Two
// older standalone patterns (TRACESHAPE / GAMETRACEMANAGER) are used as a cross-check.
// If anything doesn't resolve or validate, Ok() stays false and callers fall back.
//
// MUST be called on the game thread (CreateMove, OverrideView): the physics query
// structures are not safe to use from the render thread.
//
// When it may trace (Ok()): resolved, in a map right now (GameState::InWorldNow: the
// published state is InMap and the signon state still "full") and not paused by a fault.
// While a map loads the physics world is torn down and rebuilt, the local pawn's origin
// reads NaN, and OverrideView (third-person camera collision) keeps running: a trace
// there faulted inside TraceShape (log of 2026-12-05, dm_hvh_cross_nixware at signon 3),
// and the fault used to switch tracing off for the rest of the injection (ragebot and
// visibility dead on every later map). Now:
//   - no trace unless in a map, no trace with a start / end that is not a finite map
//     position (|x| < kMaxCoord), none without a trace manager;
//   - a fault pauses tracing (GameState::MapPause): back on at the next map or after 10 s
//     in the same map, at most 3 faults per map (then the next map). One line per pause /
//     resume, one line per change of State() (ready / paused / not in a map).
namespace Trace {

    // masks the game itself passes to its trace filter (client.dll build 2000951)
    constexpr uint64_t kMaskCamera = 0xC3001;   // CAM_Think camera collision, layer 4
    constexpr uint64_t kMaskShot   = 0x1C300B;  // bullet trace (client+0x88820B), layer 3

    namespace detail {
        // CAM_Think collision trace block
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
        constexpr int kTrInitFilter = 0x6F; // call InitFilter(filter, skip, mask, layer, flags)
        constexpr int kTrTrace      = 0x98; // call TraceShape(mgr, ray, start, end, filter, trace)
        constexpr int kTrFraction   = 0xA1; // movss xmm0,[rbp+X] -> trace.fraction (0xAC)
        // `lea rcx,[rbp+0]; call InitTraceResult` sits just before the block
        inline constexpr const char* kSigInitTrace = "48 8D 4D 00 E8 ? ? ? ? 48 8B 8F";

        // Hit entity. Another TraceShape caller (client+0x82211B in build 2000951, mask
        // 0xC3011) checks the result right after the call:
        //   call TraceShape
        //   movss xmm0,[rbp+F]          ; trace.fraction
        //   ucomiss xmm0,[1.0] ; jp ; je skip   ; nothing hit -> skip
        //   mov rcx,[rbp+E]             ; trace.hit_entity
        //   test rcx,rcx ; je skip
        //   mov rax,[rcx] ; call [rax+0x4F0]   ; virtual call on the entity
        // F and E are offsets from the same rbp, so hit_entity = fraction - (F - E).
        // In that build F = 0x7C, E = -0x28, fraction = 0xAC -> hit_entity = 0x08.
        // Two more callers (client+0x99C8B0, +0x9C6C1D) read [trace+8]->[+0x10]->[+0x10],
        // i.e. entity->m_pEntity->handle, which is what an entity pointer there looks like.
        inline constexpr const char* kSigHitEnt =
            "E8 ? ? ? ? F3 0F 10 45 ? 0F 2E 05 ? ? ? ? 7A 02 74 ? 48 8B 4D ? 41 8B F4 48 85 C9 74 ? 48 8B 01 FF 90";
        constexpr int kHeFraction = 9;    // disp8 of the fraction read
        constexpr int kHeEntity   = 24;   // disp8 of the hit entity read

        using tInitRay    = void(__fastcall*)(void* ray, const float* minsMaxs);
        using tInitTrace  = void*(__fastcall*)(void* trace);
        using tInitFilter = void(__fastcall*)(void* filter, void* skip, uint64_t mask, uint8_t layer, uint8_t flags);
        using tTraceShape = bool(__fastcall*)(void* mgr, void* ray, const Vector3* start,
                                              const Vector3* end, void* filter, void* trace);

        inline volatile bool g_ok      = false;
        inline bool        g_tried     = false;
        inline uintptr_t   g_mgrGlobal = 0, g_filterVt = 0;
        inline uint32_t    o_fraction  = 0;
        inline uint32_t    o_hitEntity = 0;   // 0 = not found (callers fall back)
        inline tInitRay    fInitRay    = nullptr;
        inline tInitTrace  fInitTrace  = nullptr;
        inline tInitFilter fInitFilter = nullptr;
        inline tTraceShape fTraceShape = nullptr;
        inline volatile LONG g_calls   = 0;   // debug

        // The bullet's own filter tweaks (FireBullet, client+0x888224 / +0x88823F on build
        // 2000951, read by Autowall::Resolve): right after InitFilter it does
        //   or byte [filter+39h], 2            ; a query flag
        //   or qword [filter+10h], 4000000000h ; +0x10 = the "interacts exclude" contents
        // so a bullet ignores contents bit 38. The line traces with kMaskShot (visibility,
        // ragebot points) did not, and stopped on world geometry a bullet passes: online on
        // dm_nixware_mirage_d every one of 41393 visibility traces ended on the world (index
        // 0) 35-650 units out, none on a target (log of 2026-12-05 14:38). Now a kMaskShot
        // trace gets them too (g_shotPlain: a debug trace without them, for the comparison).
        inline uint32_t g_shotByteOff = 0, g_shotQOff = 0;
        inline uint8_t  g_shotByte = 0;
        inline uint64_t g_shotQ = 0;
        inline bool     g_shotPlain = false;   // game thread: this trace without the tweaks

        inline int32_t Disp(uintptr_t a) { return Read<int32_t>(a); }
        inline uintptr_t RelAt(uintptr_t a, int off, int len) { return a + len + Disp(a + off); }

        // SEH-guarded, POD only. Returns fraction in [0,1]; 1 when nothing was hit.
        // *hitEnt gets the entity the trace stopped on (0 if none or unknown offset).
        // The trace result's start position and hit normal, relative to the fraction: start
        // 0x78, normal 0x90, fraction 0xAC in the result layout other CS2 code uses (the
        // euphoria source's trace result struct); only the fraction offset is read from the game.
        // Checked on every use (Hull): the start read back must equal the start passed in.
        constexpr uint32_t kStartBeforeFraction  = 0x34;
        constexpr uint32_t kNormalBeforeFraction = 0x1C;

        // hull6: mins xyz + maxs xyz of the box (nullptr: a cube of `half`). out7 (optional): the
        // result's start position (3 floats), hit normal (3) and 1 when read (out7[6]).
        inline float RawFraction(uintptr_t skip, const Vector3* start, const Vector3* end,
                                 uint64_t mask, uint8_t layer, float half, uintptr_t* hitEnt,
                                 const float* hull6 = nullptr, float* out7 = nullptr) {
            *hitEnt = 0;
            if (out7) out7[6] = 0.f;
            __try {
                void* mgr = *reinterpret_cast<void**>(g_mgrGlobal);
                if (!mgr) return -2.f;   // no physics world (loading): not traced
                alignas(16) uint8_t ray[0x60]    = {};
                alignas(16) uint8_t filter[0x80] = {};
                alignas(16) uint8_t trace[0x200] = {};
                // mins == maxs makes InitRay build a line ray (type 0), else a hull
                const float cube[6] = { -half, -half, -half, half, half, half };

                fInitRay(ray, hull6 ? hull6 : cube);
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
                fInitFilter(filter, reinterpret_cast<void*>(skip), mask, layer, 0x0F);
                if (mask == kMaskShot && g_shotQ && !g_shotPlain) {
                    filter[g_shotByteOff] |= g_shotByte;
                    *reinterpret_cast<uint64_t*>(filter + g_shotQOff) |= g_shotQ;
                }

                fTraceShape(mgr, ray, start, end, filter, trace);
                InterlockedIncrement(&g_calls);
                float f = *reinterpret_cast<float*>(trace + o_fraction);
                if (o_hitEntity) *hitEnt = *reinterpret_cast<uintptr_t*>(trace + o_hitEntity);
                if (out7 && o_fraction >= kStartBeforeFraction) {
                    memcpy(out7, trace + o_fraction - kStartBeforeFraction, 12);
                    memcpy(out7 + 3, trace + o_fraction - kNormalBeforeFraction, 12);
                    out7[6] = 1.f;
                }
                if (!(f >= 0.f && f <= 1.f)) return 1.f;
                return f;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return -1.f;
            }
        }

        // ---- pause after a fault, gate on the game state ----
        constexpr float kMaxCoord = 65536.f;   // maps are within +-16384
        inline GameState::MapPause g_pause{ "trace", 10000, 3 };
        inline std::atomic<long>   g_refused{ 0 };
        inline std::atomic<int>    g_gateLogged{ -1 };   // last State() logged

        inline bool Finite(const Vector3& v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) &&
                   fabsf(v.x) < kMaxCoord && fabsf(v.y) < kMaxCoord && fabsf(v.z) < kMaxCoord;
        }

        inline void Pause(const Vector3& start, const Vector3& end) {
            int n = g_pause.Fault();
            char st[96]; GameState::Summary(st, sizeof(st));
            Log::Error("[trace] exception inside TraceShape (%s, signon %d, start %.0f %.0f %.0f end %.0f %.0f %.0f): "
                       "tracing paused until %s (fault %d on this map)",
                       st, GameState::SignonNow(), start.x, start.y, start.z, end.x, end.y, end.z, g_pause.Until(), n);
        }
    }

    // Why tracing is (not) available now.
    enum Gate : int { GateReady = 0, GateUnresolved, GatePaused, GateNotInMap };
    inline const char* GateName(int g) {
        switch (g) { case GateReady: return "ready"; case GateUnresolved: return "not resolved";
                     case GatePaused: return "paused after a fault"; case GateNotInMap: return "not in a map"; default: return "?"; }
    }
    inline int State() {
        using namespace detail;
        int g;
        if (!g_ok) g = GateUnresolved;
        else {
            if (g_pause.Paused()) g = GatePaused;
            else if (!GameState::InWorldNow()) g = GateNotInMap;
            else g = GateReady;
        }
        // one line per change (resolution failures already logged at load)
        int was = g_gateLogged.exchange(g, std::memory_order_relaxed);
        if (was != g && was != -1 && g != GateUnresolved) {
            if (g == GateReady) Log::Info("[trace] ready (was: %s)", GateName(was));
            else                Log::Warn("[trace] off: %s (visibility, ragebot, autowall wait; camera collision off)", GateName(g));
        }
        return g;
    }

    // Tracing may run now (see the top). Callers check this before tracing.
    inline bool Ok() { return State() == GateReady; }
    // Resolved at load and not paused: the menu's "trace unavailable" notes.
    inline bool Available() { return detail::g_ok && !detail::g_pause.paused.load(std::memory_order_relaxed); }
    inline long Faults()  { return detail::g_pause.faults.load(); }
    inline long Resumes() { return detail::g_pause.resumes.load(); }
    inline long Refused() { return detail::g_refused.load(); }

    // Resolves everything once. Safe to call more than once.
    inline bool Resolve() {
        using namespace detail;
        if (g_tried) return g_ok;
        g_tried = true;
        g_ok = false;

        uintptr_t m = Pattern::Find("client.dll", kSigCamTrace);
        if (!m) { Log::Warn("[trace] CAM_Think trace block not found: tracing off"); return false; }
        uintptr_t it = Pattern::FindIn(m - 0x100, 0x100, kSigInitTrace);
        if (!it) { Log::Warn("[trace] InitTraceResult call not found: tracing off"); return false; }

        fInitRay    = reinterpret_cast<tInitRay>(RelAt(m + kTrInitRay, 1, 5));
        g_mgrGlobal = RelAt(m + kTrMgr, 3, 7);
        g_filterVt  = RelAt(m + kTrFilterVt, 3, 7);
        fInitFilter = reinterpret_cast<tInitFilter>(RelAt(m + kTrInitFilter, 1, 5));
        fTraceShape = reinterpret_cast<tTraceShape>(RelAt(m + kTrTrace, 1, 5));
        o_fraction  = (uint32_t)Disp(m + kTrFraction);
        fInitTrace  = reinterpret_cast<tInitTrace>(RelAt(it + 4, 1, 5));

        Pattern::Range img = Pattern::Image("client.dll");
        auto inCode  = [](uintptr_t p) { return Pattern::InCode("client.dll", p); };
        auto inImage = [&](uintptr_t p) { return p >= img.begin && p < img.end; };
        bool ok = inCode((uintptr_t)fInitRay) && inCode((uintptr_t)fInitFilter) &&
                  inCode((uintptr_t)fTraceShape) && inCode((uintptr_t)fInitTrace) &&
                  inImage(g_mgrGlobal) && inImage(g_filterVt) &&
                  o_fraction >= 0x40 && o_fraction < 0x180;

        // cross-check against the older standalone patterns
        if (ok) {
            uintptr_t ts = Pattern::Find("client.dll", TRACESHAPE_PATTERN);
            if (ts && ts != (uintptr_t)fTraceShape) {
                Log::Warn("[trace] TRACESHAPE_PATTERN (%p) != CAM_Think's TraceShape (%p)", (void*)ts, (void*)fTraceShape);
                ok = false;
            }
            uintptr_t gm = Pattern::Find("client.dll", GAMETRACEMANAGER_PATTERN);
            if (gm && RelAt(gm, 3, 7) != g_mgrGlobal) {
                Log::Warn("[trace] GAMETRACEMANAGER_PATTERN global differs from CAM_Think's");
                ok = false;
            }
        }
        if (!ok) { Log::Warn("[trace] pieces failed validation: tracing off"); return false; }
        g_ok = true;

        // Hit entity offset (optional: without it visibility uses the old distance rule).
        o_hitEntity = 0;
        if (uintptr_t h = Pattern::Find("client.dll", kSigHitEnt)) {
            int fd = Read<int8_t>(h + kHeFraction), ed = Read<int8_t>(h + kHeEntity);
            int off = (int)o_fraction - (fd - ed);
            if (RelAt(h, 1, 5) != (uintptr_t)fTraceShape)
                Log::Warn("[trace] hit-entity site calls another function: hit entity off");
            else if (off < 0 || off >= (int)o_fraction || (off & 7))
                Log::Warn("[trace] hit entity offset 0x%X implausible: hit entity off", off);
            else
                o_hitEntity = (uint32_t)off;
        } else {
            Log::Warn("[trace] hit-entity site not found: visibility uses the distance rule");
        }
        Log::Ok("[trace] TraceShape=client+0x%llX mgr=client+0x%llX fraction@+0x%X hit_entity@+0x%X",
                (unsigned long long)((uintptr_t)fTraceShape - img.begin),
                (unsigned long long)(g_mgrGlobal - img.begin), o_fraction, o_hitEntity);
        return true;
    }

    // True when the trace result's hit entity offset was found (Ray fills `hit`).
    // From Autowall::Resolve (the offsets are validated there: byte < 0x50, qword <= 0x48, aligned).
    inline void SetShotFilter(uint32_t byteOff, uint8_t byteVal, uint32_t qOff, uint64_t qVal) {
        if (byteOff >= 0x50 || qOff > 0x48 || (qOff & 7)) return;
        detail::g_shotByteOff = byteOff; detail::g_shotByte = byteVal;
        detail::g_shotQOff = qOff; detail::g_shotQ = qVal;
        Log::Ok("[trace] bullet filter tweaks for kMaskShot traces: +0x%X |= 0x%02X, +0x%X |= 0x%llX",
                byteOff, byteVal, qOff, (unsigned long long)qVal);
    }
    inline bool HasShotFilter() { return detail::g_shotQ != 0; }
    inline bool HasHitEntity() { return detail::g_ok && detail::o_hitEntity != 0; }   // (resolution only)

    // Like Fraction, and `hit` = the entity the trace stopped on: the pawn for a player,
    // the world entity for map geometry, 0 when nothing was hit (or HasHitEntity() is false).
    // `traced` says whether a trace ran: false when tracing is not available (Ok()), the
    // start / end is not a finite map position, there is no physics world, or it faulted
    // (tracing pauses then, Ok() turns false). The result is 1 (clear) then: a visibility
    // caller must use `traced` (Visibility::PointVisible does, and reports hidden).
    inline float Ray(uintptr_t skip, const Vector3& start, const Vector3& end,
                     uint64_t mask, uint8_t layer, float half, uintptr_t& hit, bool& traced) {
        hit = 0; traced = false;
        if (!Ok()) return 1.f;
        if (!detail::Finite(start) || !detail::Finite(end) || !std::isfinite(half)) {
            detail::g_refused.fetch_add(1, std::memory_order_relaxed);
            return 1.f;
        }
        float f = detail::RawFraction(skip, &start, &end, mask, layer, half, &hit);
        if (f == -2.f) { detail::g_refused.fetch_add(1, std::memory_order_relaxed); hit = 0; return 1.f; }
        if (f < 0.f) {
            detail::Pause(start, end);
            hit = 0;
            return 1.f;
        }
        traced = true;
        return f;
    }
    inline float Ray(uintptr_t skip, const Vector3& start, const Vector3& end,
                     uint64_t mask, uint8_t layer, float half, uintptr_t& hit) {
        bool traced;
        return Ray(skip, start, end, mask, layer, half, hit, traced);
    }

    // A box trace (mins / maxs around the start and the end, e.g. a player's collision hull) that
    // also gives the normal of the surface it stopped on. `normalOk`: the normal was read and the
    // result layout checked out on this call (the result's start position equals `start`, the
    // normal is a unit vector); false also when nothing was hit. Returns 1 (clear) when tracing is
    // unavailable, like Fraction.
    inline float Hull(uintptr_t skip, const Vector3& start, const Vector3& end, const Vector3& mins,
                      const Vector3& maxs, uint64_t mask, uint8_t layer, Vector3& normal, bool& normalOk) {
        normal = {}; normalOk = false;
        if (!Ok()) return 1.f;
        if (!detail::Finite(start) || !detail::Finite(end) || !detail::Finite(mins) || !detail::Finite(maxs)) {
            detail::g_refused.fetch_add(1, std::memory_order_relaxed);
            return 1.f;
        }
        const float hull[6] = { mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z };
        float out[7] = {};
        uintptr_t hit = 0;
        float f = detail::RawFraction(skip, &start, &end, mask, layer, 0.f, &hit, hull, out);
        if (f == -2.f) { detail::g_refused.fetch_add(1, std::memory_order_relaxed); return 1.f; }
        if (f < 0.f) { detail::Pause(start, end); return 1.f; }
        if (f < 1.f && out[6] == 1.f) {
            Vector3 s{ out[0], out[1], out[2] }, n{ out[3], out[4], out[5] };
            float len = n.x * n.x + n.y * n.y + n.z * n.z;
            bool same = std::fabs(s.x - start.x) < 0.01f && std::fabs(s.y - start.y) < 0.01f && std::fabs(s.z - start.z) < 0.01f;
            if (same && len > 0.98f && len < 1.02f) { normal = n; normalOk = true; }
        }
        return f;
    }

    // Fraction of the way from start to end before something matching `mask` is hit
    // (1 = clear). `skip` is ignored by the filter (normally the local pawn).
    // half = 0 traces a line, otherwise a cube of that half-size.
    // Returns 1 when tracing is unavailable or the trace did not run (see Ray).
    inline float Fraction(uintptr_t skip, const Vector3& start, const Vector3& end,
                          uint64_t mask, uint8_t layer, float half = 0.f) {
        uintptr_t ent;
        return Ray(skip, start, end, mask, layer, half, ent);
    }

    inline long Calls() { return detail::g_calls; }
}
