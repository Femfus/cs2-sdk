#pragma once
#include <Windows.h>
#include <cstdint>
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../offsets/patterns.hpp"
#include "../math/Vector.hpp"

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

        inline int32_t Disp(uintptr_t a) { return Read<int32_t>(a); }
        inline uintptr_t RelAt(uintptr_t a, int off, int len) { return a + len + Disp(a + off); }

        // SEH-guarded, POD only. Returns fraction in [0,1]; 1 when nothing was hit.
        // *hitEnt gets the entity the trace stopped on (0 if none or unknown offset).
        // CGameTrace start / end / normal (3 floats each) sit right before the fraction
        // (public SDK layout: start 0x78, end 0x84, normal 0x90, fraction 0xAC; the fraction
        // offset itself is read from the game's code). Used by RayNormal only.
        constexpr uint32_t kGeomBack = 0x34;   // fraction - start
        // `geom` (optional): those 9 floats copied out (start, end, normal)
        inline float RawFraction(uintptr_t skip, const Vector3* start, const Vector3* end,
                                 uint64_t mask, uint8_t layer, float half, uintptr_t* hitEnt,
                                 float* geom = nullptr) {
            *hitEnt = 0;
            __try {
                void* mgr = *reinterpret_cast<void**>(g_mgrGlobal);
                if (!mgr) return 1.f;
                alignas(16) uint8_t ray[0x60]    = {};
                alignas(16) uint8_t filter[0x80] = {};
                alignas(16) uint8_t trace[0x200] = {};
                // mins == maxs makes InitRay build a line ray (type 0), else a hull
                const float hull[6] = { -half, -half, -half, half, half, half };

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
                fInitFilter(filter, reinterpret_cast<void*>(skip), mask, layer, 0x0F);

                fTraceShape(mgr, ray, start, end, filter, trace);
                InterlockedIncrement(&g_calls);
                float f = *reinterpret_cast<float*>(trace + o_fraction);
                if (o_hitEntity) *hitEnt = *reinterpret_cast<uintptr_t*>(trace + o_hitEntity);
                if (geom && o_fraction >= kGeomBack)
                    for (int i = 0; i < 9; ++i) geom[i] = reinterpret_cast<float*>(trace + o_fraction - kGeomBack)[i];
                if (!(f >= 0.f && f <= 1.f)) return 1.f;
                return f;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                g_ok = false;
                return -1.f;
            }
        }
    }

    inline bool Ok() { return detail::g_ok; }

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
    inline bool HasHitEntity() { return detail::g_ok && detail::o_hitEntity != 0; }

    // Like Fraction, and `hit` = the entity the trace stopped on: the pawn for a player,
    // the world entity for map geometry, 0 when nothing was hit (or HasHitEntity() is false).
    // A fault also returns 1 (clear) and turns Ok() off: a visibility caller must check
    // Ok() after the call (Visibility::PointVisible does, and reports hidden).
    inline float Ray(uintptr_t skip, const Vector3& start, const Vector3& end,
                     uint64_t mask, uint8_t layer, float half, uintptr_t& hit) {
        hit = 0;
        if (!detail::g_ok) return 1.f;
        float f = detail::RawFraction(skip, &start, &end, mask, layer, half, &hit);
        if (f < 0.f) {
            Log::Error("[trace] exception inside TraceShape: tracing disabled");
            hit = 0;
            return 1.f;
        }
        return f;
    }

    // Fraction of the way from start to end before something matching `mask` is hit
    // (1 = clear). `skip` is ignored by the filter (normally the local pawn).
    // half = 0 traces a line, otherwise a cube of that half-size.
    // Returns 1 when tracing is unavailable; an exception turns tracing off for good.
    inline float Fraction(uintptr_t skip, const Vector3& start, const Vector3& end,
                          uint64_t mask, uint8_t layer, float half = 0.f) {
        uintptr_t ent;
        return Ray(skip, start, end, mask, layer, half, ent);
    }

    // ---- surface normal (grenade bounces, features/World.hpp) ----
    // The normal is read from the trace result (kGeomBack above). It is checked on every hit:
    // a hit past the start must have a unit normal. The first that doesn't turns normals off
    // for good (NormalOk() false, one log line) and RayNormal returns false from then on, so a
    // caller that needs them stops (fail closed). Not failures (hit.normal is zero then): a
    // start inside a solid (fraction 0, no normal), and a normal facing along the ray (a
    // surface the move is leaving).
    namespace detail {
        inline volatile bool g_normalOk = true;
        inline bool          g_normalLogged = false;
    }
    inline bool NormalOk() { return detail::g_ok && detail::g_normalOk && detail::o_fraction >= detail::kGeomBack; }

    struct Hit { float fraction = 1.f; Vector3 normal{}; uintptr_t ent = 0; };

    // Like Ray, with the surface normal. False (hit untouched) when tracing or normals are off.
    inline bool RayNormal(uintptr_t skip, const Vector3& start, const Vector3& end,
                          uint64_t mask, uint8_t layer, float half, Hit& hit) {
        if (!NormalOk()) return false;
        float g[9] = {};
        uintptr_t ent = 0;
        float f = detail::RawFraction(skip, &start, &end, mask, layer, half, &ent, g);
        if (f < 0.f) { Log::Error("[trace] exception inside TraceShape: tracing disabled"); return false; }
        hit.fraction = f; hit.ent = ent; hit.normal = Vector3(g[6], g[7], g[8]);
        if (f >= 1.f) { hit.normal = {}; return true; }
        float len = hit.normal.Length();
        if (f <= 0.f && !(len > 0.01f)) { hit.normal = {}; return true; }   // started in a solid
        bool ok = len > 0.98f && len < 1.02f;   // a hit along the way always has a unit normal
        if (ok) {
            // touching a surface the move leaves: not a bounce off it (no normal for this hit)
            Vector3 dir = end - start;
            if (hit.normal.Dot(dir) > 0.01f * dir.Length()) { hit.normal = {}; return true; }
        }
        if (!ok) {
            detail::g_normalOk = false;
            Log::Warn("[trace] surface normal at fraction-0x%X looks wrong (%.3f %.3f %.3f, start read %.1f %.1f %.1f): normals off",
                      detail::kGeomBack - 24, g[6], g[7], g[8], g[0], g[1], g[2]);
            return false;
        }
        if (!detail::g_normalLogged) {
            detail::g_normalLogged = true;
            Log::Ok("[trace] surface normal verified (%.2f %.2f %.2f; start read back %s)", hit.normal.x, hit.normal.y,
                    hit.normal.z, (Vector3(g[0], g[1], g[2]) - start).Length() < 0.5f ? "matches" : "differs");
        }
        return true;
    }

    inline long Calls() { return detail::g_calls; }
}
