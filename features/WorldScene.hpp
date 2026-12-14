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
#include "../engine/GameState.hpp"
#include "World.hpp"    // World::detail::Mark / Marked / Same / Bits / Flt
#include "Chams.hpp"    // Chams::detail::FindVtable / BodyHas

// World visuals, part 2 (features/WorldScene.hpp): the static world's colour (night mode / world
// tint reach the baked map too, not only the dynamic lights of features/World.hpp), the sky's
// colour, and smoke removal. Four hooks, each verified at load and off on its own (one log line):
//
// 1) World geometry (aggregate scene objects: the map's baked meshes). CAggregateSceneObjectDesc
//    vtable slot 7 (scenesystem.dll) fills, once per frame per object, a run of 32-byte records in
//    the frame's per-object data queue: (call args: desc, view, data) data+8 = the object's
//    render data, +4 its record count, +0x38 its first record index (-1 = not filled yet this
//    frame); queue (a global pointer) +0x18 records base, +8 committed end; record +0 = the
//    object's colour, R G B A bytes. The hook remembers whether the index was -1 before the
//    original ran; only when this call filled the run does it scale R G B of those records (so
//    each record is scaled once: a second view in the same frame finds it filled and skips).
//    The queue is rebuilt every frame, so nothing needs putting back: off = the next frame is
//    the game's own colour. Verified at load: signature unique == that vtable slot, and the body
//    holds the -1 check, the count read, the queue base / end reads (the queue global resolved
//    from it) and the record writes (+0 colour, +4, +8 = -1).
//
// 2) Mesh draws (BaseSceneObjectDesc vtable slot 1: static props / generic meshes; the same 0x70
//    draw entries as Chams: +0x20 CMaterial2*, +0x50 colour R G B A bytes). For each entry whose
//    material is not sky / sun / cloud / fog / glass / decal / weapon / character (by material
//    name, cached per material, cleared on a map change) the colour is scaled, the original
//    draws, and the colour is put back (write / call / restore: nothing stays changed). Verified:
//    signature unique == the vtable slot, its call into CSceneObjectDesc slot 1, and that body
//    reading +0x50 / +0x20 and stepping 0x70; CMaterial2 vtable slot 0 (GetName) = [this+0x10].
//
// 3) Sky (CSkyBoxObjectDesc vtable slot 1): the draw takes the CSceneSkyBoxObject from the last
//    entry (arr + n*0x70 - 0x58) and sends its colour (float r, g, b at +0xE8) to the shader. The
//    hook scales that colour before the draw (world_sky colour x night), remembers the original
//    per object (small table, marker bits like World.hpp), and writes the original back the next
//    time it sees the object once off; eject: BeginShutdown lets the hook do it, FinishShutdown
//    puts back the ones it did not see (vtable still the sky's and value still ours).
//
// 4) Smoke (client.dll): the per-frame smoke volume render function (it locks the
//    SmokeConstantBuffer_t constant buffer: checked by its string in the body) returns at once
//    with world_nosmoke on. Nothing is written.
//
// Fog: not done. The candidate (euphoria's "setup_fog", client.dll) is a shader-parameter map
// walk whose fog parameter hashes could not be confirmed on this build without the game, so
// there is no verified, fail-closed way to turn fog off here (see the commit message).
//
// Threads: the hooks run on render job threads (several at once); settings reach them through
// atomics written by Frame (Present); the material cache and the sky table are lock-free /
// SRW-locked. No allocation anywhere.
namespace WorldScene {

    namespace detail {
        using World::detail::Mark; using World::detail::Marked; using World::detail::Same;
        using World::detail::Bits; using World::detail::Flt;

        // ---- signatures (scenesystem.dll / client.dll / materialsystem2.dll), each unique ----
        constexpr const char* kSigAgg  = "48 8B C4 48 89 50 ? 48 89 48 ? 55 53 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 0F 29 70 ?";
        constexpr const char* kSigMesh = "48 83 EC 48 41 83 F9 01 7C ? B8 00 20 00 00 66 41 85 40 62";
        constexpr const char* kSigSky  = "45 85 C9 0F 8E ? ? ? ? 4C 8B DC 55 41 56 49 8D AB ? ? ? ? 48 81 EC ? ? ? ? 49 63 C1 4C 8B F2 48 6B C8 70";
        constexpr const char* kSigSmoke = "48 89 54 24 10 55 57 41 54 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 48 8B 05 ? ? ? ? 4C 8B E2 48 8B BD";
        // aggregate body: the layout the hook relies on
        constexpr const char* kAggData   = "49 8B 07 49 8B CD 4D 8B 7F 08";            // r15 = [data+8]
        constexpr const char* kAggCheck  = "41 83 7F 38 FF 0F 85";                     // cmp [od+0x38], -1
        constexpr const char* kAggCount  = "49 63 57 04";                              // movsxd rdx, [od+4]
        constexpr const char* kAggQueue  = "4C 8B 35 ? ? ? ? C1 E0 05 48 63 D0 49 03 56 18 49 3B 56 08";   // queue, +0x18 base, +8 end
        constexpr const char* kAggStore  = "48 63 F3 48 C1 E6 05 49 03 76 18 41 89 5F 38";               // index << 5, [od+0x38] = index
        constexpr const char* kAggRecord = "89 04 33 89 4C 33 04 C7 44 33 08 FF FF FF FF";               // record +0 colour, +4, +8 = -1
        // mesh wrapper: "call special; add rsp,48h; ret; call generic"
        constexpr const char* kMeshCalls = "E8 ? ? ? ? 48 83 C4 48 C3 E8 ? ? ? ?";
        constexpr const char* kMatName   = "48 8B 51 10 48 8D 05 ? ? ? ? 48 85 D2 48 0F 45 C2 C3";        // GetName: [this+0x10]

        constexpr uintptr_t kOdCount = 0x04, kOdIndex = 0x38, kQBase = 0x18, kQEnd = 0x08, kRecSize = 0x20;
        constexpr uintptr_t kStride = 0x70, kMat = 0x20, kColor = 0x50, kMatNameOff = 0x10;
        constexpr uintptr_t kSkyObjBack = 0x58, kSkyColor = 0xE8;
        constexpr int       kAggMaxRun  = 1 << 16;
        constexpr int       kMeshChunk  = 1024;     // colours saved on the stack per original call
        constexpr int       kMatSlots   = 4096;     // power of two
        constexpr int       kSkySlots   = 8;
        constexpr float     kNightWorld = 0.75f;    // world colour x (1 - kNightWorld * strength)
        constexpr float     kNightSky   = 0.85f;    // sky colour x (1 - kNightSky * strength)

        using tAgg   = void*(__fastcall*)(void*, void*, void*, void*);
        using tDraw  = void(__fastcall*)(void*, void*, uint8_t*, int, void*, void*, void*, void*);
        using tSmoke = void(__fastcall*)(void*, void*, void*, int, void*, void*, void*);
        inline tAgg   oAgg = nullptr;
        inline tDraw  oMesh = nullptr, oSky = nullptr;
        inline tSmoke oSmoke = nullptr;
        inline void *g_tAgg = nullptr, *g_tMesh = nullptr, *g_tSky = nullptr, *g_tSmoke = nullptr;
        inline uintptr_t g_queueVar = 0;           // &(queue pointer)
        inline uintptr_t g_vtMat = 0, g_vtSky = 0;

        // ---- settings for the hooks (written by Frame) ----
        inline std::atomic<bool>     g_worldOn{ false }, g_skyOn{ false }, g_noSmoke{ false }, g_skyRestoring{ false };
        inline std::atomic<uint32_t> g_worldScale[3] = {}, g_skyScale[3] = {};   // float bits

        // ---- material cache: value = material pointer | class (1 tint, 2 leave) ----
        inline std::atomic<uintptr_t> g_matCache[kMatSlots] = {};
        enum : uintptr_t { MatTint = 1, MatLeave = 2 };

        // ---- sky objects we changed ----
        struct SkyRec { uintptr_t obj; float orig[3]; float wr[3]; bool applied; };
        inline SkyRec  g_sky[kSkySlots] = {};
        inline SRWLOCK g_skyLock = SRWLOCK_INIT;
        inline int     g_epoch = -1;
    }

    // ---- state and counters (tests/ScriptWorld.hpp) ----
    inline bool g_aggReady = false, g_meshReady = false, g_skyReady = false, g_smokeReady = false;
    inline std::atomic<long> g_aggCalls{ 0 }, g_aggFills{ 0 }, g_aggRecords{ 0 }, g_aggBad{ 0 };
    inline std::atomic<long> g_meshCalls{ 0 }, g_meshTinted{ 0 }, g_meshLeft{ 0 }, g_meshMatOther{ 0 }, g_meshRestoreFail{ 0 };
    inline std::atomic<long> g_skyCalls{ 0 }, g_skyWrites{ 0 }, g_skyRestores{ 0 }, g_skyApplied{ 0 }, g_skyOther{ 0 }, g_skyFull{ 0 }, g_skyLeftover{ 0 };
    inline std::atomic<long> g_smokeCalls{ 0 }, g_smokeSkipped{ 0 };
    inline std::atomic<long> g_faults{ 0 };
    inline std::atomic<uint32_t> g_aggLastIn{ 0 }, g_aggLastOut{ 0 }, g_meshLastIn{ 0 }, g_meshLastOut{ 0 };   // R G B A
    inline std::atomic<uint32_t> g_skyLastOrigR{ 0 }, g_skyLastWrR{ 0 };   // float bits
    inline long g_ejectHook = 0, g_ejectDirect = 0, g_ejectSkipped = 0;

    // ---- settings -> factors ----
    inline bool NightOn() { return g_cfg.world_night && !g_cfg.world_fullbright; }
    inline bool WorldWanted() { return (g_aggReady || g_meshReady) && (NightOn() || g_cfg.world_tint); }
    inline bool SkyWanted() { return g_skyReady && !detail::g_skyRestoring.load() && (NightOn() || g_cfg.world_sky); }
    inline void WorldScale(float out[3]) {
        float s = NightOn() ? 1.f - detail::kNightWorld * g_cfg.world_night_strength : 1.f;
        for (int i = 0; i < 3; ++i) out[i] = s * (g_cfg.world_tint ? g_cfg.world_tint_col[i] : 1.f);
    }
    inline void SkyScale(float out[3]) {
        float s = NightOn() ? 1.f - detail::kNightSky * g_cfg.world_night_strength : 1.f;
        for (int i = 0; i < 3; ++i) out[i] = s * (g_cfg.world_sky ? g_cfg.world_sky_col[i] : 1.f);
    }
    // R G B (bytes) x scale, alpha kept; the same arithmetic the tests expect
    inline uint32_t ScaleRGBA(uint32_t c, const float s[3]) {
        uint32_t out = c & 0xFF000000u;
        for (int i = 0; i < 3; ++i) {
            float v = (float)((c >> (8 * i)) & 0xFF) * s[i];
            uint32_t b = (uint32_t)(std::min)(255.f, (std::max)(0.f, v + 0.5f));
            out |= b << (8 * i);
        }
        return out;
    }

    namespace detail {
        inline void LoadScale(const std::atomic<uint32_t>* a, float s[3]) {
            for (int i = 0; i < 3; ++i) s[i] = Flt(a[i].load(std::memory_order_relaxed));
        }

        // ---- 1) aggregate records ----
        inline void ScaleRun(uintptr_t od) {
            int idx = Read<int32_t>(od + kOdIndex), cnt = Read<int32_t>(od + kOdCount);
            uintptr_t q = Read<uintptr_t>(g_queueVar);
            uintptr_t base = q ? Read<uintptr_t>(q + kQBase) : 0, end = q ? Read<uintptr_t>(q + kQEnd) : 0;
            if (idx < 0 || cnt <= 0 || cnt > kAggMaxRun || !base ||
                base + ((uintptr_t)idx + (uintptr_t)cnt) * kRecSize > end) {
                if (idx >= 0) g_aggBad.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            float s[3]; LoadScale(g_worldScale, s);
            uint32_t in = 0, out = 0;
            for (int i = 0; i < cnt; ++i) {
                uintptr_t r = base + ((uintptr_t)idx + i) * kRecSize;
                in = Read<uint32_t>(r);
                out = ScaleRGBA(in, s);
                if (out != in && !Write<uint32_t>(r, out)) { g_faults.fetch_add(1, std::memory_order_relaxed); return; }
            }
            g_aggFills.fetch_add(1, std::memory_order_relaxed);
            g_aggRecords.fetch_add(cnt, std::memory_order_relaxed);
            g_aggLastIn.store(in, std::memory_order_relaxed);
            g_aggLastOut.store(out, std::memory_order_relaxed);
        }

        inline void* __fastcall hkAgg(void* desc, void* view, void* data, void* a4) {
            InFlight::Guard inflight(InFlight::WorldAgg);   // R7: unload waits for this hook to return
            if (InFlight::g_unloading.load() || !data || !g_worldOn.load(std::memory_order_relaxed))
                return oAgg(desc, view, data, a4);
            g_aggCalls.fetch_add(1, std::memory_order_relaxed);
            uintptr_t od = Read<uintptr_t>((uintptr_t)data + 8);
            int before = od ? Read<int32_t>(od + kOdIndex) : 0;
            void* r = oAgg(desc, view, data, a4);
            if (od && before == -1) ScaleRun(od);   // this call filled the run: scale it once
            return r;
        }

        // ---- 2) mesh draws ----
        inline bool Has(const char* s, const char* n) { return strstr(s, n) != nullptr; }
        inline uintptr_t ClassifyName(uintptr_t mat) {
            uintptr_t np = Read<uintptr_t>(mat + kMatNameOff);
            if (!np) return MatLeave;
            char b[192]; int k = 0;
            for (; k < (int)sizeof(b) - 1; ++k) {
                char c = Read<char>(np + k);
                if (!c) break;
                b[k] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
            }
            b[k] = 0;
            if (!k) return MatLeave;
            static const char* kLeave[] = { "sky", "sun", "cloud", "fog", "glass", "sprays", "stickers", "patches", "blood",
                                            "decal", "models/weapons", "weapons/models", "characters/models", "compmat_",
                                            "_ignorez", "chams_" };
            for (const char* n : kLeave) if (Has(b, n)) return MatLeave;
            return MatTint;
        }
        inline uintptr_t MatClass(uintptr_t mat) {
            if (!mat) return MatLeave;
            if (Read<uintptr_t>(mat) != g_vtMat) { g_meshMatOther.fetch_add(1, std::memory_order_relaxed); return MatLeave; }
            if (mat & 3) return ClassifyName(mat);   // cannot carry the class bits: not cached
            uint32_t h = (uint32_t)((mat >> 4) * 2654435761u) & (kMatSlots - 1);
            for (int i = 0; i < 16; ++i) {
                std::atomic<uintptr_t>& slot = g_matCache[(h + i) & (kMatSlots - 1)];
                uintptr_t v = slot.load(std::memory_order_relaxed);
                if (v && (v & ~(uintptr_t)3) == mat) return v & 3;
                if (!v) {
                    uintptr_t cls = ClassifyName(mat);
                    uintptr_t expect = 0;
                    slot.compare_exchange_strong(expect, mat | cls, std::memory_order_relaxed);
                    return cls;
                }
            }
            return ClassifyName(mat);   // probe run full: classify without caching
        }

        inline void __fastcall hkMesh(void* desc, void* ctx, uint8_t* arr, int n, void* a5, void* a6, void* a7, void* a8) {
            InFlight::Guard inflight(InFlight::WorldMesh);   // R7: unload waits for this hook to return
            if (InFlight::g_unloading.load() || !arr || n <= 0 || n > (1 << 20) || !g_worldOn.load(std::memory_order_relaxed))
                return oMesh(desc, ctx, arr, n, a5, a6, a7, a8);
            g_meshCalls.fetch_add(1, std::memory_order_relaxed);
            float s[3]; LoadScale(g_worldScale, s);
            uint32_t saved[kMeshChunk];
            for (int start = 0; start < n; start += kMeshChunk) {
                int cnt = (std::min)(kMeshChunk, n - start);
                uint8_t* chunk = arr + (size_t)start * kStride;
                long tinted = 0, left = 0;
                for (int i = 0; i < cnt; ++i) {
                    uintptr_t e = (uintptr_t)(chunk + (size_t)i * kStride);
                    saved[i] = 0;
                    uint32_t c = Read<uint32_t>(e + kColor);
                    saved[i] = c;
                    if (MatClass(Read<uintptr_t>(e + kMat)) != MatTint) { ++left; continue; }
                    uint32_t out = ScaleRGBA(c, s);
                    if (out == c) continue;
                    if (!Write<uint32_t>(e + kColor, out)) { g_faults.fetch_add(1, std::memory_order_relaxed); continue; }
                    ++tinted;
                    g_meshLastIn.store(c, std::memory_order_relaxed);
                    g_meshLastOut.store(out, std::memory_order_relaxed);
                }
                oMesh(desc, ctx, chunk, cnt, a5, a6, a7, a8);
                for (int i = 0; i < cnt; ++i) {
                    uintptr_t e = (uintptr_t)(chunk + (size_t)i * kStride);
                    if (Read<uint32_t>(e + kColor) != saved[i] && !Write<uint32_t>(e + kColor, saved[i]))
                        g_meshRestoreFail.fetch_add(1, std::memory_order_relaxed);
                }
                g_meshTinted.fetch_add(tinted, std::memory_order_relaxed);
                g_meshLeft.fetch_add(left, std::memory_order_relaxed);
            }
        }

        // ---- 3) sky colour ----
        inline SkyRec* SkyFind(uintptr_t o, bool insert) {
            SkyRec* fr = nullptr;
            for (SkyRec& r : g_sky) { if (r.obj == o) return &r; if (!r.obj && !fr) fr = &r; }
            if (!insert || !fr) return nullptr;
            *fr = SkyRec{ o, {}, {}, false };
            return fr;
        }
        inline void OnSky(uintptr_t o) {
            bool want = g_skyOn.load(std::memory_order_relaxed) && !g_skyRestoring.load(std::memory_order_relaxed);
            if (!want && g_skyApplied.load(std::memory_order_relaxed) == 0) return;
            if (!o || Read<uintptr_t>(o) != g_vtSky) { if (o) g_skyOther.fetch_add(1, std::memory_order_relaxed); return; }
            float sc[3]; LoadScale(g_skyScale, sc);
            AcquireSRWLockExclusive(&g_skyLock);
            SkyRec* r = SkyFind(o, want);
            float cur[3];
            for (int i = 0; i < 3; ++i) cur[i] = Read<float>(o + kSkyColor + 4 * i);
            if (want && r) {
                float orig[3]; bool marked = true;
                for (int i = 0; i < 3; ++i) {
                    orig[i] = r->applied && Same(cur[i], r->wr[i]) ? r->orig[i] : cur[i];
                    if (!Marked(orig[i])) marked = false;
                }
                if (marked) {    // ours from an earlier copy (not put back): left alone, no compounding
                    g_skyLeftover.fetch_add(1, std::memory_order_relaxed);
                } else {
                    float wr[3]; bool ok = true;
                    for (int i = 0; i < 3; ++i) wr[i] = Mark(orig[i] * sc[i]);
                    for (int i = 0; i < 3; ++i) if (!Same(cur[i], wr[i])) ok &= Write<float>(o + kSkyColor + 4 * i, wr[i]);
                    if (!ok) g_faults.fetch_add(1, std::memory_order_relaxed);
                    bool changed = false;
                    for (int i = 0; i < 3; ++i) { changed |= !Same(r->wr[i], wr[i]); r->orig[i] = orig[i]; r->wr[i] = wr[i]; }
                    if (!r->applied) { r->applied = true; g_skyApplied.fetch_add(1, std::memory_order_relaxed); changed = true; }
                    if (changed) g_skyWrites.fetch_add(1, std::memory_order_relaxed);
                    g_skyLastOrigR.store(Bits(orig[0]), std::memory_order_relaxed);
                    g_skyLastWrR.store(Bits(wr[0]), std::memory_order_relaxed);
                }
            } else if (want) {
                g_skyFull.fetch_add(1, std::memory_order_relaxed);
            } else if (r && r->applied) {
                // off (or ejecting): the original back unless the game changed the colour meanwhile
                if (Same(cur[0], r->wr[0]) && Same(cur[1], r->wr[1]) && Same(cur[2], r->wr[2])) {
                    bool ok = true;
                    for (int i = 0; i < 3; ++i) ok &= Write<float>(o + kSkyColor + 4 * i, r->orig[i]);
                    if (!ok) g_faults.fetch_add(1, std::memory_order_relaxed);
                }
                r->applied = false;
                r->obj = 0;
                g_skyApplied.fetch_sub(1, std::memory_order_relaxed);
                g_skyRestores.fetch_add(1, std::memory_order_relaxed);
                if (g_skyRestoring.load(std::memory_order_relaxed)) ++g_ejectHook;
            }
            ReleaseSRWLockExclusive(&g_skyLock);
        }

        inline void __fastcall hkSky(void* desc, void* ctx, uint8_t* arr, int n, void* a5, void* a6, void* a7, void* a8) {
            InFlight::Guard inflight(InFlight::WorldSky);   // R7: unload waits for this hook to return
            if (!InFlight::g_unloading.load() && arr && n > 0 && n < (1 << 16)) {
                g_skyCalls.fetch_add(1, std::memory_order_relaxed);
                OnSky(Read<uintptr_t>((uintptr_t)arr + (uintptr_t)n * kStride - kSkyObjBack));
            }
            oSky(desc, ctx, arr, n, a5, a6, a7, a8);
        }

        // ---- 4) smoke ----
        inline void __fastcall hkSmoke(void* a1, void* a2, void* a3, int a4, void* a5, void* a6, void* a7) {
            InFlight::Guard inflight(InFlight::Smoke);   // R7: unload waits for this hook to return
            if (!InFlight::g_unloading.load()) {
                g_smokeCalls.fetch_add(1, std::memory_order_relaxed);
                if (g_noSmoke.load(std::memory_order_relaxed)) { g_smokeSkipped.fetch_add(1, std::memory_order_relaxed); return; }
            }
            oSmoke(a1, a2, a3, a4, a5, a6, a7);
        }

        // ---- install helpers ----
        inline bool Has(uintptr_t fn, size_t n, const char* sig) { return fn && Pattern::FindIn(fn, n, sig) != 0; }
        inline bool Hook(uintptr_t fn, void* detour, void** orig, void** target, const char* what) {
            MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(fn), detour, orig);
            if (st != MH_OK) { Log::Error("[world] MH_CreateHook(%s): %s", what, MH_StatusToString(st)); return false; }
            *target = reinterpret_cast<void*>(fn);
            return true;
        }
        // does the function load (lea rdx, [rip+X]) a string containing `text` in its first n bytes?
        inline bool LoadsString(uintptr_t fn, size_t n, const char* text, const Pattern::Range& img) {
            size_t tl = strlen(text);
            for (size_t i = 0; i + 7 <= n; ++i) {
                const uint8_t* p = (const uint8_t*)(fn + i);
                if (p[0] != 0x48 || p[1] != 0x8D || p[2] != 0x15) continue;
                uintptr_t s = fn + i + 7 + (intptr_t)*(const int32_t*)(p + 3);
                if (s < img.begin || s + 256 > img.end) continue;
                for (size_t k = 0; k + tl <= 200; ++k) {
                    const char* c = (const char*)(s + k);
                    if (!*c) break;
                    if (!memcmp(c, text, tl)) return true;
                }
            }
            return false;
        }
    }

    // ---- load: resolve and verify each part; create its hook (enabled with the others) ----
    inline bool Install() {
        using namespace detail;
        using Chams::detail::FindVtable;
        Pattern::Range sc = Pattern::Image("scenesystem.dll");
        Pattern::Range cl = Pattern::Image("client.dll");
        if (!sc.begin) { Log::Warn("[world] scenesystem.dll not loaded: world colour / sky off"); }

        // 1) aggregate records
        if (sc.begin) {
            uintptr_t fn = Pattern::Find("scenesystem.dll", kSigAgg);
            int cnt = fn ? Pattern::Count("scenesystem.dll", kSigAgg, 2) : 0;
            uintptr_t vt = FindVtable("scenesystem.dll", ".?AVCAggregateSceneObjectDesc@@");
            uintptr_t slot = vt ? Read<uintptr_t>(vt + 7 * 8) : 0;
            uintptr_t q = fn ? Pattern::FindIn(fn, 0x1000, kAggQueue) : 0;
            g_queueVar = q ? Pattern::Rel(q, 3, 7) : 0;
            bool body = Has(fn, 0x1000, kAggData) && Has(fn, 0x1000, kAggCheck) && Has(fn, 0x1000, kAggCount) &&
                        Has(fn, 0x1000, kAggStore) && Has(fn, 0x1000, kAggRecord);
            if (!fn || cnt != 1 || !vt || slot != fn || !body || !g_queueVar || g_queueVar < sc.begin || g_queueVar >= sc.end)
                Log::Warn("[world] aggregate colour step not verified (sig=%p x%d slot7=%p body=%d queue=%p): world geometry colour off",
                          (void*)fn, cnt, (void*)slot, (int)body, (void*)g_queueVar);
            else if (Hook(fn, (void*)&hkAgg, (void**)&oAgg, &g_tAgg, "aggregate")) {
                g_aggReady = true;
                Log::Ok("[world] aggregate colour step hooked @ scenesystem+0x%llX (queue scenesystem+0x%llX)",
                        (unsigned long long)(fn - sc.begin), (unsigned long long)(g_queueVar - sc.begin));
            }
        }

        // 2) mesh draws
        if (sc.begin) {
            uintptr_t fn = Pattern::Find("scenesystem.dll", kSigMesh);
            int cnt = fn ? Pattern::Count("scenesystem.dll", kSigMesh, 2) : 0;
            uintptr_t vt = FindVtable("scenesystem.dll", ".?AVCBaseSceneObjectDesc@@");
            uintptr_t gvt = FindVtable("scenesystem.dll", ".?AVCSceneObjectDesc@@");
            uintptr_t slot = vt ? Read<uintptr_t>(vt + 8) : 0, gslot = gvt ? Read<uintptr_t>(gvt + 8) : 0;
            uintptr_t calls = fn ? Pattern::FindIn(fn, 0x60, kMeshCalls) : 0;
            uintptr_t generic = calls ? Pattern::Rel(calls + 10, 1, 5) : 0;
            static const uint8_t kReadCol[] = { 0x41, 0x8B, 0x47, 0x50 };   // mov eax, [r15+0x50]
            static const uint8_t kReadMat[] = { 0x4D, 0x8B, 0x6F, 0x20 };   // mov r13, [r15+0x20]
            static const uint8_t kStep[]    = { 0x48, 0x83, 0xC6, 0x70 };   // add rsi, 0x70
            bool body = generic && generic == gslot && Chams::detail::BodyHas(generic, 0xC00, kReadCol, sizeof(kReadCol)) &&
                        Chams::detail::BodyHas(generic, 0xC00, kReadMat, sizeof(kReadMat)) &&
                        Chams::detail::BodyHas(generic, 0xC00, kStep, sizeof(kStep));
            g_vtMat = FindVtable("materialsystem2.dll", ".?AVCMaterial2@@");
            uintptr_t getName = g_vtMat ? Read<uintptr_t>(g_vtMat) : 0;
            bool nameOk = getName && Pattern::FindIn(getName, 19, kMatName) == getName;
            if (!fn || cnt != 1 || !vt || slot != fn || !body || !nameOk)
                Log::Warn("[world] mesh draw not verified (sig=%p x%d slot1=%p generic=%p/%p body=%d material name=%d): world mesh colour off",
                          (void*)fn, cnt, (void*)slot, (void*)generic, (void*)gslot, (int)body, (int)nameOk);
            else if (Hook(fn, (void*)&hkMesh, (void**)&oMesh, &g_tMesh, "mesh")) {
                g_meshReady = true;
                Log::Ok("[world] mesh draw hooked @ scenesystem+0x%llX", (unsigned long long)(fn - sc.begin));
            }
        }

        // 3) sky
        if (sc.begin) {
            uintptr_t fn = Pattern::Find("scenesystem.dll", kSigSky);
            int cnt = fn ? Pattern::Count("scenesystem.dll", kSigSky, 2) : 0;
            uintptr_t vt = FindVtable("scenesystem.dll", ".?AVCSkyBoxObjectDesc@@");
            uintptr_t slot = vt ? Read<uintptr_t>(vt + 8) : 0;
            g_vtSky = FindVtable("scenesystem.dll", ".?AVCSceneSkyBoxObject@@");
            bool body = Has(fn, 0x40, "4A 8B 7C 01 A8") &&                      // rdi = [arr + n*0x70 - 0x58]
                        Has(fn, 0x300, "F2 0F 10 8F E8 00 00 00") &&             // colour r g  [rdi+0xE8]
                        Has(fn, 0x300, "F3 0F 10 9F F0 00 00 00");               // colour b    [rdi+0xF0]
            if (!fn || cnt != 1 || !vt || slot != fn || !body || !g_vtSky)
                Log::Warn("[world] sky draw not verified (sig=%p x%d slot1=%p body=%d object vt=%p): sky colour off",
                          (void*)fn, cnt, (void*)slot, (int)body, (void*)g_vtSky);
            else if (Hook(fn, (void*)&hkSky, (void**)&oSky, &g_tSky, "sky")) {
                g_skyReady = true;
                Log::Ok("[world] sky draw hooked @ scenesystem+0x%llX", (unsigned long long)(fn - sc.begin));
            }
        }

        // 4) smoke
        if (cl.begin) {
            uintptr_t fn = Pattern::Find("client.dll", kSigSmoke);
            int cnt = fn ? Pattern::Count("client.dll", kSigSmoke, 2) : 0;
            bool body = fn && LoadsString(fn, 0x400, "SmokeConstantBuffer_t", cl);
            if (!fn || cnt != 1 || !body)
                Log::Warn("[world] smoke render not verified (sig=%p x%d SmokeConstantBuffer_t=%d): smoke removal off", (void*)fn, cnt, (int)body);
            else if (Hook(fn, (void*)&hkSmoke, (void**)&oSmoke, &g_tSmoke, "smoke")) {
                g_smokeReady = true;
                Log::Ok("[world] smoke render hooked @ client+0x%llX", (unsigned long long)(fn - cl.begin));
            }
        }
        return g_aggReady || g_meshReady || g_skyReady || g_smokeReady;
    }

    // Render thread (Present), every frame, after World::Frame.
    inline void Frame() {
        using namespace detail;
        bool inMap = GameState::IsInMap();
        int epoch = GameState::MapEpoch();
        if (epoch != g_epoch) {   // a new map: its materials and sky objects are new ones
            for (auto& s : g_matCache) s.store(0, std::memory_order_relaxed);
            AcquireSRWLockExclusive(&g_skyLock);
            for (SkyRec& r : g_sky) r = SkyRec{};
            g_skyApplied.store(0);
            ReleaseSRWLockExclusive(&g_skyLock);
            g_epoch = epoch;
        }
        float w[3], s[3]; WorldScale(w); SkyScale(s);
        for (int i = 0; i < 3; ++i) {
            g_worldScale[i].store(Bits(w[i]), std::memory_order_relaxed);
            g_skyScale[i].store(Bits(s[i]), std::memory_order_relaxed);
        }
        g_worldOn.store(WorldWanted() && inMap, std::memory_order_release);
        g_skyOn.store(SkyWanted() && inMap, std::memory_order_release);
        g_noSmoke.store(g_smokeReady && g_cfg.world_nosmoke, std::memory_order_release);
    }

    // Eject thread, before the hooks pass through: the sky hook puts the sky back while it runs.
    inline void BeginShutdown() {
        using namespace detail;
        g_worldOn = false; g_noSmoke = false; g_skyOn = false;
        if (!g_skyReady) return;
        g_skyRestoring = true;
        for (int i = 0; i < 60 && g_skyApplied.load() != 0; ++i) Sleep(5);
    }
    // Eject thread, hooks disabled and idle: sky objects the hook did not see again.
    inline void FinishShutdown() {
        using namespace detail;
        if (!g_skyReady) return;
        AcquireSRWLockExclusive(&g_skyLock);
        for (SkyRec& r : g_sky) {
            if (!r.obj || !r.applied) continue;
            bool mine = Read<uintptr_t>(r.obj) == g_vtSky;
            for (int i = 0; i < 3 && mine; ++i) mine = Same(Read<float>(r.obj + kSkyColor + 4 * i), r.wr[i]);
            if (mine) { for (int i = 0; i < 3; ++i) Write<float>(r.obj + kSkyColor + 4 * i, r.orig[i]); ++g_ejectDirect; }
            else ++g_ejectSkipped;
            r.applied = false;
        }
        g_skyApplied.store(0);
        ReleaseSRWLockExclusive(&g_skyLock);
        Log::Info("[world] eject: sky put back %ld in the hook, %ld directly, %ld left (freed / changed by the game)",
                  g_ejectHook, g_ejectDirect, g_ejectSkipped);
    }

    // ---- read-backs for the tests ----
    // sky objects (in the table) whose colour still carries our marker: 0 = nothing of ours left
    inline int SkyMarked() {
        using namespace detail;
        int n = 0;
        AcquireSRWLockShared(&g_skyLock);
        for (SkyRec& r : g_sky)
            if (r.obj && Read<uintptr_t>(r.obj) == g_vtSky && Marked(Read<float>(r.obj + kSkyColor))) ++n;
        ReleaseSRWLockShared(&g_skyLock);
        return n;
    }
}
