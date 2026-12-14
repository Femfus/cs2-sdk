#pragma once
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <MinHook.h>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../debug/Log.hpp"
#include "../hooks/InFlight.hpp"
#include "../interfaces/Schema.hpp"
#include "../engine/GameState.hpp"
#include "EntityList.hpp"
#include "Chams.hpp"   // Chams::detail::FindVtable (RTTI vtable lookup)

// World visuals: night mode, world tint, fullbright, fixed exposure (features/World.hpp).
//
// Two mechanisms, both restored to the game's own values when switched off and on eject:
//
// 1) Exposure, no hook: every "post_processing_volume" entity (C_PostProcessingVolume, the
//    map's tonemapper settings) gets m_bExposureControl = true and m_flMinExposure =
//    m_flMaxExposure = target, i.e. a fixed exposure with no eye adaptation. target = the
//    volume's own exposure (geometric mean of its min / max when it controls exposure, else
//    1) x the factor from the settings (night darker, fullbright brighter, the EV slider).
//    Field offsets by schema name; a missing field turns this part off (one log line).
//    Written on the render thread (Present), each frame while on: a network update that
//    changes a field is taken as the new original for that field.
//
// 2) Scene light colour, one hook: scenesystem's per-light visibility step (called for every
//    light of every view each frame: (scene, light, view info)) reads the light's linear
//    colour at light+0xE4 (r, g, b; checked against the body at install: "lea rsi,[rdi+0xE0]"
//    then movss [rsi+4] / [rsi+8] / [rsi+0xC], skipped when all three are 0). The hook scales
//    that colour before the original runs (night darker, tint multiplies, fullbright brighter)
//    and remembers the original per light (fixed table, no allocation). The light object must
//    have the CSceneLightObject or CSceneBarnLightObject vtable (RTTI, scenesystem.dll).
//    Switched off: the hook writes each light's original back the next time it sees it.
//
// Every float we write carries a marker in its lowest 8 mantissa bits (kMark: at most ~1e-5
// relative, invisible): a value that still carries it after an eject + reinject was not put
// back (world_pp_marked / world_lights_leftover, tests/scripts/world_eject.txt), and a marked
// value is never taken as an original (no compounding scale if the table lost a light).
//
// Eject: BeginShutdown (before the hooks pass through) lets the hook and Present put back
// what they see (<= 300 ms); FinishShutdown (hooks disabled, none running) puts back the
// lights that were out of view, each only if its vtable is still a light's and its colour is
// still exactly what we wrote (else it was freed / changed: left alone).
//
// Threads: Frame / volume writes on the render thread (Present); the hook on the game's render
// job threads (several at once): the light table is under an SRW lock; settings reach the hook
// through atomics written by Frame.
namespace World {

    namespace detail {
        // per-light visibility step (scenesystem.dll); both byte-verified unique on the installed build
        constexpr const char* kSigLight =
            "48 89 54 24 10 55 57 41 56 48 83 EC 50 48 8B 05 ? ? ? ? 4D 8B F0 48 8B FA 48 8B E9";
        // in its body: lea rsi,[rdi+X] (X = colour - 4), then the three colour reads
        constexpr const char* kSigLightBody =
            "48 8D B7 ? ? ? ? F3 0F 10 46 04 0F 29 74 24 ? 0F 57 F6 0F 2E C6 7A ? 75 ? "
            "F3 0F 10 46 08 0F 2E C6 7A ? 75 ? F3 0F 10 46 0C";
        constexpr const char* kPPName = "post_processing_volume";

        constexpr uint32_t kMark       = 0xA5;     // low mantissa byte of every float we write
        constexpr int      kMaxVols    = 16;
        constexpr int      kLightSlots = 4096;     // power of two
        constexpr float    kNightLight = 0.6f;     // lights x (1 - kNightLight * strength)
        constexpr float    kNightExpo  = 0.8f;     // exposure x (1 - kNightExpo * strength)
        constexpr float    kFullLight  = 2.f;      // fullbright: lights x2
        constexpr float    kFullExpo   = 2.f;      // fullbright: exposure x2, fixed

        using tLight = void(__fastcall*)(void* scene, void* light, void* viewInfo);
        inline tLight   oLight   = nullptr;
        inline void*    g_target = nullptr;
        inline uint32_t o_color  = 0;              // light + this = float r, g, b
        inline uintptr_t g_vtLight = 0, g_vtBarn = 0;

        // post-processing volume fields (C_PostProcessingVolume)
        inline int32_t o_min = -1, o_max = -1, o_ctrl = -1;

        inline float Mark(float v) {
            if (v == 0.f || !std::isfinite(v)) return v;
            uint32_t b; memcpy(&b, &v, 4); b = (b & ~0xFFu) | kMark; memcpy(&v, &b, 4); return v;
        }
        inline bool Marked(float v) {
            uint32_t b; memcpy(&b, &v, 4);
            return v != 0.f && (b & 0xFFu) == kMark;
        }
        inline bool Same(float a, float b) { return memcmp(&a, &b, 4) == 0; }
        inline uint32_t Bits(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
        inline float    Flt(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }

        // ---- settings for the hook (written by Frame) ----
        inline std::atomic<bool>     g_lightOn{ false };
        inline std::atomic<uint32_t> g_scale[3] = {};   // float bits
        inline std::atomic<bool>     g_restoring{ false };

        // ---- light table (open addressing on the pointer; cleared on a map change) ----
        enum : uint8_t { LsFree = 0, LsApplied, LsRestored };
        struct LightRec { uintptr_t light; float orig[3]; float wr[3]; uint8_t state; };
        inline LightRec g_lights[kLightSlots] = {};
        inline SRWLOCK  g_lightLock = SRWLOCK_INIT;
        inline int      g_lightUsed = 0;

        inline LightRec* Find(uintptr_t l, bool insert) {
            uint32_t h = (uint32_t)((l >> 4) * 2654435761u) & (kLightSlots - 1);
            for (int i = 0; i < kLightSlots; ++i) {
                LightRec& r = g_lights[(h + i) & (kLightSlots - 1)];
                if (r.light == l) return &r;
                if (!r.light) {
                    if (!insert || g_lightUsed >= kLightSlots * 3 / 4) return nullptr;
                    r.light = l; r.state = LsFree; ++g_lightUsed;
                    return &r;
                }
            }
            return nullptr;
        }
        inline bool IsLightVt(uintptr_t vt) { return vt && (vt == g_vtLight || vt == g_vtBarn); }

        // ---- post-processing volumes (render thread only) ----
        struct Vol { uint32_t handle; bool applied, origCtrl; float orig[2], wr[2]; };
        inline Vol       g_vols[kMaxVols] = {};
        inline int       g_volN = 0;
        inline ULONGLONG g_lastScan = 0;
        inline int       g_scanEpoch = -1, g_lightEpoch = -1;
        inline ULONGLONG g_outOfMapSince = 0;
        inline float     g_lastTarget = 0.f;
    }

    // ---- state and counters (tests/ScriptWorld.hpp) ----
    inline bool g_lightReady = false;     // hook verified and created
    inline bool g_ppReady    = false;     // volume fields resolved
    inline std::atomic<long> g_lightCalls{ 0 }, g_lightWrites{ 0 }, g_lightRestores{ 0 };
    inline std::atomic<long> g_lightApplied{ 0 };   // lights holding our colour now
    inline std::atomic<long> g_vtOther{ 0 };        // lights with an unexpected vtable (left alone)
    inline std::atomic<long> g_leftover{ 0 };       // marked lights not in the table (not ours to touch)
    inline std::atomic<long> g_tableFull{ 0 };
    inline std::atomic<long> g_faults{ 0 };         // a write that did not go through
    inline std::atomic<long> g_hookNs{ 0 }, g_hookNsN{ 0 };   // hook cost while it changes something
    inline std::atomic<uint32_t> g_lastOrigR{ 0 }, g_lastWrR{ 0 };   // last light written (float bits)
    inline long g_ppWrites = 0, g_ppRestores = 0, g_ppRestoreFail = 0, g_ppLeftover = 0;
    inline double g_frameUsSum = 0.0, g_frameUsMax = 0.0; inline long g_frameN = 0;   // World::Frame cost
    inline long g_ejectHook = 0, g_ejectDirect = 0, g_ejectSkipped = 0;

    // ---- settings -> per-mechanism factors ----
    inline bool LightWanted() {
        return g_lightReady && !detail::g_restoring.load() && (g_cfg.world_night || g_cfg.world_fullbright || g_cfg.world_tint);
    }
    inline bool ExposureWanted() {
        return g_ppReady && !detail::g_restoring.load() && (g_cfg.world_night || g_cfg.world_fullbright || g_cfg.world_exposure);
    }
    inline void LightScale(float out[3]) {
        float s = 1.f;
        if (g_cfg.world_fullbright) s = detail::kFullLight;
        else if (g_cfg.world_night) s = 1.f - detail::kNightLight * g_cfg.world_night_strength;
        for (int i = 0; i < 3; ++i) out[i] = s * (g_cfg.world_tint ? g_cfg.world_tint_col[i] : 1.f);
    }
    inline float ExposureFactor() {
        float f = g_cfg.world_exposure ? exp2f(g_cfg.world_exposure_ev) : 1.f;
        if (g_cfg.world_fullbright) f *= detail::kFullExpo;
        else if (g_cfg.world_night) f *= 1.f - detail::kNightExpo * g_cfg.world_night_strength;
        return f;
    }

    namespace detail {
        // ---- the hook ----
        inline void OnLight(uintptr_t l) {
            bool want = g_lightOn.load(std::memory_order_relaxed) && !g_restoring.load(std::memory_order_relaxed);
            if (!want && g_lightApplied.load(std::memory_order_relaxed) == 0) return;   // nothing of ours anywhere
            if (!IsLightVt(Read<uintptr_t>(l))) { g_vtOther.fetch_add(1, std::memory_order_relaxed); return; }
            LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
            float sc[3];
            for (int i = 0; i < 3; ++i) sc[i] = Flt(g_scale[i].load(std::memory_order_relaxed));
            AcquireSRWLockExclusive(&g_lightLock);
            LightRec* r = Find(l, want);
            float cur[3];
            for (int i = 0; i < 3; ++i) cur[i] = Read<float>(l + o_color + 4 * i);
            bool applied = r && r->state == LsApplied;
            if (want && r) {
                float orig[3]; bool marked = true;
                for (int i = 0; i < 3; ++i) {
                    orig[i] = applied && Same(cur[i], r->wr[i]) ? r->orig[i] : cur[i];
                    if (!Marked(orig[i])) marked = false;
                }
                if (marked) {   // ours from before (lost table / earlier injection): no compounding
                    g_leftover.fetch_add(1, std::memory_order_relaxed);
                } else {
                    float wr[3];
                    for (int i = 0; i < 3; ++i) wr[i] = Mark(orig[i] * sc[i]);
                    bool ok = true;
                    for (int i = 0; i < 3; ++i) if (!Same(cur[i], wr[i])) ok &= Write<float>(l + o_color + 4 * i, wr[i]);
                    if (!ok) g_faults.fetch_add(1, std::memory_order_relaxed);
                    for (int i = 0; i < 3; ++i) { r->orig[i] = orig[i]; r->wr[i] = wr[i]; }
                    if (!applied) { r->state = LsApplied; g_lightApplied.fetch_add(1, std::memory_order_relaxed); }
                    g_lightWrites.fetch_add(1, std::memory_order_relaxed);
                    g_lastOrigR.store(Bits(orig[0]), std::memory_order_relaxed);
                    g_lastWrR.store(Bits(wr[0]), std::memory_order_relaxed);
                }
            } else if (want) {
                g_tableFull.fetch_add(1, std::memory_order_relaxed);
            } else if (applied) {
                // off (or ejecting): put the original back unless the game changed it meanwhile
                bool mine = Same(cur[0], r->wr[0]) && Same(cur[1], r->wr[1]) && Same(cur[2], r->wr[2]);
                if (mine) {
                    bool ok = true;
                    for (int i = 0; i < 3; ++i) ok &= Write<float>(l + o_color + 4 * i, r->orig[i]);
                    if (!ok) g_faults.fetch_add(1, std::memory_order_relaxed);
                }
                r->state = LsRestored;
                g_lightApplied.fetch_sub(1, std::memory_order_relaxed);
                g_lightRestores.fetch_add(1, std::memory_order_relaxed);
                if (g_restoring.load(std::memory_order_relaxed)) ++g_ejectHook;
            }
            ReleaseSRWLockExclusive(&g_lightLock);
            static const LONGLONG s_freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart; }();
            LARGE_INTEGER t1; QueryPerformanceCounter(&t1);
            g_hookNs.fetch_add((long)((t1.QuadPart - t0.QuadPart) * 1000000000LL / s_freq), std::memory_order_relaxed);
            g_hookNsN.fetch_add(1, std::memory_order_relaxed);
        }

        inline void __fastcall hkLight(void* scene, void* light, void* viewInfo) {
            InFlight::Guard inflight(InFlight::SceneLight);   // R7: unload waits for this hook to return
            if (!InFlight::g_unloading.load() && light) {
                g_lightCalls.fetch_add(1, std::memory_order_relaxed);
                OnLight((uintptr_t)light);
            }
            oLight(scene, light, viewInfo);
        }

        // Forget every light (map change: the old ones are gone). Applied ones are not written.
        inline void ClearLights() {
            AcquireSRWLockExclusive(&g_lightLock);
            memset(g_lights, 0, sizeof(g_lights));
            g_lightUsed = 0;
            g_lightApplied.store(0);
            ReleaseSRWLockExclusive(&g_lightLock);
        }

        // ---- volumes ----
        inline bool IsPPVolume(uintptr_t id) {
            uintptr_t n = Read<uintptr_t>(id + 0x20);   // CEntityIdentity::m_designerName
            if (!n) return false;
            for (int k = 0; ; ++k) {
                char c = Read<char>(n + k);
                if (c != kPPName[k]) return false;
                if (!c) return true;
            }
        }
        inline uintptr_t VolEntity(uintptr_t client, uint32_t handle) {
            uintptr_t e = GetEntityFromHandle(client, handle);
            return e && IsPPVolume(GetIdentity(client, (int)(handle & 0x7FFF))) ? e : 0;
        }
        // fn(entity, handle) for every post_processing_volume in the first 4096 entity slots
        template<class Fn> inline void ForEachVolume(uintptr_t client, Fn&& fn) {
            uintptr_t list = Read<uintptr_t>(client + offsets::client::dwEntityList);
            if (!list) return;
            for (int c = 0; c < 8; ++c) {
                uintptr_t chunk = Read<uintptr_t>(list + 0x10 + 8 * c);
                if (!chunk) continue;
                for (int j = 0; j < 512; ++j) {
                    uintptr_t id = chunk + (uintptr_t)j * 0x70;
                    uintptr_t e = Read<uintptr_t>(id);
                    if (!e || !IsPPVolume(id)) continue;
                    fn(e, Read<uint32_t>(id + 0x10));
                }
            }
        }
        inline void ScanVolumes(uintptr_t client) {
            ForEachVolume(client, [&](uintptr_t, uint32_t h) {
                for (int i = 0; i < g_volN; ++i) if (g_vols[i].handle == h) return;
                if (g_volN < kMaxVols) g_vols[g_volN++] = Vol{ h, false, false, { 0.f, 0.f }, { 0.f, 0.f } };
            });
        }
        // Put a volume back (only the fields still holding what we wrote). True = read back equal.
        inline bool RestoreVol(uintptr_t e, Vol& v) {
            bool ok = true;
            for (int k = 0; k < 2; ++k) {
                uintptr_t a = e + (k ? o_max : o_min);
                if (Same(Read<float>(a), v.wr[k])) { Write<float>(a, v.orig[k]); ok &= Same(Read<float>(a), v.orig[k]); }
            }
            if (Read<bool>(e + o_ctrl) && !v.origCtrl) { Write<bool>(e + o_ctrl, false); ok &= !Read<bool>(e + o_ctrl); }
            v.applied = false;
            ++g_ppRestores;
            if (!ok) ++g_ppRestoreFail;
            return ok;
        }
        inline void ApplyVol(uintptr_t e, Vol& v, float factor) {
            float cur[2] = { Read<float>(e + o_min), Read<float>(e + o_max) };
            bool ctrl = Read<bool>(e + o_ctrl);
            if (!v.applied) {
                if (Marked(cur[0]) && Marked(cur[1])) { ++g_ppLeftover; return; }   // not an original
                v.orig[0] = cur[0]; v.orig[1] = cur[1]; v.origCtrl = ctrl;
            } else {
                // a network update replaced a field: that is the new original
                for (int k = 0; k < 2; ++k) if (!Same(cur[k], v.wr[k])) v.orig[k] = cur[k];
                if (!ctrl) v.origCtrl = false;
            }
            float mid = 1.f;
            if (v.origCtrl && v.orig[0] > 0.f && v.orig[1] > 0.f) mid = sqrtf(v.orig[0] * v.orig[1]);
            mid = (std::min)((std::max)(mid, 0.05f), 20.f);
            float t = Mark((std::min)((std::max)(mid * factor, 0.01f), 50.f));
            g_lastTarget = t;
            bool ok = true;
            if (!Same(cur[0], t)) ok &= Write<float>(e + o_min, t);
            if (!Same(cur[1], t)) ok &= Write<float>(e + o_max, t);
            if (!ctrl) ok &= Write<bool>(e + o_ctrl, true);
            if (!ok) { g_faults.fetch_add(1); return; }
            v.wr[0] = v.wr[1] = t;
            v.applied = true;
            ++g_ppWrites;
        }
    }

    // ---- load: resolve and check, create the hook (enabled with the others). Fails closed. ----
    inline bool Install() {
        using namespace detail;
        // exposure: schema fields (no hook)
        o_min  = Schema::Offset("C_PostProcessingVolume", "m_flMinExposure");
        o_max  = Schema::Offset("C_PostProcessingVolume", "m_flMaxExposure");
        o_ctrl = Schema::Offset("C_PostProcessingVolume", "m_bExposureControl");
        g_ppReady = o_min > 0 && o_max > 0 && o_ctrl > 0 && o_min < 0x4000 && o_max < 0x4000 && o_ctrl < 0x4000;
        if (!g_ppReady)
            Log::Warn("[world] C_PostProcessingVolume exposure fields not found (min=%d max=%d ctrl=%d): exposure / night exposure off", o_min, o_max, o_ctrl);

        // light colour: signature unique, body reads the colour, light vtables by RTTI
        Pattern::Range sc = Pattern::Image("scenesystem.dll");
        uintptr_t fn = sc.begin ? Pattern::Find("scenesystem.dll", kSigLight) : 0;
        int cnt = fn ? Pattern::Count("scenesystem.dll", kSigLight, 2) : 0;
        uintptr_t body = fn ? Pattern::FindIn(fn, 0x100, kSigLightBody) : 0;
        uint32_t lea = body ? Read<uint32_t>(body + 3) : 0;
        g_vtLight = sc.begin ? Chams::detail::FindVtable("scenesystem.dll", ".?AVCSceneLightObject@@") : 0;
        g_vtBarn  = sc.begin ? Chams::detail::FindVtable("scenesystem.dll", ".?AVCSceneBarnLightObject@@") : 0;
        if (!fn || cnt != 1 || !body || lea == 0 || lea > 0x400 || (lea & 3) || !g_vtLight || !g_vtBarn) {
            Log::Warn("[world] scene light step not verified (sig=%p x%d body=%p colour=+0x%X vt=%p/%p): light tint / night lights off",
                      (void*)fn, cnt, (void*)body, lea + 4, (void*)g_vtLight, (void*)g_vtBarn);
            return g_ppReady;
        }
        o_color = lea + 4;
        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(fn), reinterpret_cast<void*>(&hkLight),
                                     reinterpret_cast<void**>(&oLight));
        if (st != MH_OK) { Log::Error("[world] MH_CreateHook(light): %s", MH_StatusToString(st)); return g_ppReady; }
        g_target = reinterpret_cast<void*>(fn);
        g_lightReady = true;
        Log::Ok("[world] light step hooked @ scenesystem+0x%llX (colour +0x%X); exposure fields %s (min +0x%X max +0x%X ctrl +0x%X)",
                (unsigned long long)(fn - sc.begin), o_color, g_ppReady ? "ok" : "MISSING", o_min, o_max, o_ctrl);
        return true;
    }

    // Render thread (Present), every frame.
    inline void Frame(uintptr_t client) {
        using namespace detail;
        if (!g_lightReady && !g_ppReady) return;
        LARGE_INTEGER t0; QueryPerformanceCounter(&t0);

        // lights: a new map (or > 2 s out of one) = the old light objects are gone
        int epoch = GameState::MapEpoch();
        bool inMap = GameState::IsInMap();
        ULONGLONG now = GetTickCount64();
        if (inMap) g_outOfMapSince = 0; else if (!g_outOfMapSince) g_outOfMapSince = now;
        if (g_lightReady && (epoch != g_lightEpoch || (g_outOfMapSince && now - g_outOfMapSince > 2000 && g_lightUsed))) {
            ClearLights();
            g_lightEpoch = epoch;
        }
        float s[3]; LightScale(s);
        for (int i = 0; i < 3; ++i) g_scale[i].store(Bits(s[i]), std::memory_order_relaxed);
        g_lightOn.store(LightWanted() && inMap, std::memory_order_release);

        // exposure
        if (g_ppReady && client) {
            bool want = ExposureWanted() && inMap;
            bool any = false;
            for (int i = 0; i < g_volN; ++i) any |= g_vols[i].applied;
            if (want && (epoch != g_scanEpoch || (g_volN == 0 && now - g_lastScan > 2000) || now - g_lastScan > 10000)) {
                ScanVolumes(client);
                g_lastScan = now; g_scanEpoch = epoch;
            }
            if (want || any) {
                float factor = ExposureFactor();
                int n = 0;
                for (int i = 0; i < g_volN; ++i) {
                    Vol& v = g_vols[i];
                    uintptr_t e = VolEntity(client, v.handle);
                    if (!e) continue;   // gone (map change): dropped below
                    if (want) ApplyVol(e, v, factor);
                    else if (v.applied) RestoreVol(e, v);
                    g_vols[n++] = v;
                }
                g_volN = n;
            }
        }

        LARGE_INTEGER t1, f; QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&f);
        double us = (double)(t1.QuadPart - t0.QuadPart) * 1e6 / (double)f.QuadPart;
        g_frameUsSum += us; ++g_frameN;
        if (us > g_frameUsMax) g_frameUsMax = us;
    }

    // ---- read-backs for the tests / menu (render thread) ----
    inline int VolumesTracked() { return detail::g_volN; }
    inline int VolumesApplied() { int n = 0; for (int i = 0; i < detail::g_volN; ++i) n += detail::g_vols[i].applied; return n; }
    // largest |current - written| over the applied volumes (0 = our value reads back), -1 none
    inline double VolumeErr(uintptr_t client) {
        using namespace detail;
        double m = -1.0;
        for (int i = 0; i < g_volN; ++i) {
            if (!g_vols[i].applied) continue;
            uintptr_t e = VolEntity(client, g_vols[i].handle);
            if (!e) continue;
            double d = (std::max)(fabs((double)Read<float>(e + o_min) - g_vols[i].wr[0]), fabs((double)Read<float>(e + o_max) - g_vols[i].wr[1]));
            if (!Read<bool>(e + o_ctrl)) d = 1e9;
            if (d > m) m = d;
        }
        return m;
    }
    // volumes (live scan, all of them) whose min and max carry our marker: 0 = nothing of ours left
    inline int VolumesMarked(uintptr_t client) {
        using namespace detail;
        if (!g_ppReady || !client) return 0;
        int n = 0;
        ForEachVolume(client, [&](uintptr_t e, uint32_t) { n += Marked(Read<float>(e + o_min)) && Marked(Read<float>(e + o_max)); });
        return n;
    }
    inline int VolumesLive(uintptr_t client) {
        if (!g_ppReady || !client) return 0;
        int n = 0;
        detail::ForEachVolume(client, [&](uintptr_t, uint32_t) { ++n; });
        return n;
    }
    inline float LastExposure() { return detail::g_lastTarget; }

    // Render thread, teardown (hooks/Hooks.hpp TeardownOnRenderThread): volumes back now.
    inline void Stop(uintptr_t client) {
        using namespace detail;
        g_lightOn = false;
        if (!client) return;
        int n = 0;
        for (int i = 0; i < g_volN; ++i) {
            if (!g_vols[i].applied) continue;
            uintptr_t e = VolEntity(client, g_vols[i].handle);
            if (e) { RestoreVol(e, g_vols[i]); ++n; }
        }
        if (n) Log::Info("[world] teardown: %d post-processing volume(s) put back (%ld restore(s) failed so far)", n, g_ppRestoreFail);
    }

    // Eject thread, before the hooks pass through: the hook and Present put back what they see.
    inline void BeginShutdown() {
        using namespace detail;
        if (!g_lightReady && !g_ppReady) return;
        g_restoring = true;
        g_lightOn = false;
        for (int i = 0; i < 60; ++i) {
            if (g_lightApplied.load() == 0 && VolumesApplied() == 0) break;
            Sleep(5);
        }
    }
    // Eject thread, hooks disabled and idle: the lights the hook did not see again.
    inline void FinishShutdown() {
        using namespace detail;
        if (!g_lightReady) return;
        AcquireSRWLockExclusive(&g_lightLock);
        for (LightRec& r : g_lights) {
            if (!r.light || r.state != LsApplied) continue;
            bool mine = IsLightVt(Read<uintptr_t>(r.light));
            for (int i = 0; i < 3 && mine; ++i) mine = Same(Read<float>(r.light + o_color + 4 * i), r.wr[i]);
            if (mine) { for (int i = 0; i < 3; ++i) Write<float>(r.light + o_color + 4 * i, r.orig[i]); ++g_ejectDirect; }
            else ++g_ejectSkipped;
            r.state = LsRestored;
        }
        g_lightApplied.store(0);
        ReleaseSRWLockExclusive(&g_lightLock);
        Log::Info("[world] eject: lights put back %ld in the hook, %ld directly, %ld left (freed / changed by the game); volumes restored %ld (%ld failed)",
                  g_ejectHook, g_ejectDirect, g_ejectSkipped, g_ppRestores, g_ppRestoreFail);
    }
}
