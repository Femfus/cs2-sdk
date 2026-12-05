#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <MinHook.h>
#include "../Config.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../debug/Log.hpp"
#include "../hooks/InFlight.hpp"
#include "EntityList.hpp"
#include "EntityCache.hpp"

// Chams: player models drawn with our own material and colour (features/Chams.hpp).
//
// How (checked against scenesystem.dll / materialsystem2.dll / tier0.dll of build 2000951):
// - CAnimatableSceneObjectDesc vtable slot 1 (scenesystem.dll) draws an array of mesh draws
//   (stride 0x70): (desc, render context, draws, count, view, layer, ...). Each draw has
//   +0x18 the CSceneAnimatableObject it belongs to and +0x20 its CMaterial2*. The hook draws
//   a player's entries itself: through walls first (the XQZ material, no depth test), then
//   the visible material, each by calling the original for that one entry with the material
//   and colour swapped, and puts the entry back as it was. Everything else goes through
//   untouched, in the original order.
// - Verified at load: the signature must match exactly once AND be that vtable's slot 1
//   (found through the class's RTTI), and the body must still step 0x70 and read the
//   material at +0x20. The owner handle in the scene object is only trusted once a draw's
//   handle equalled a player pawn's handle (chams_owner_ok).
// - Materials: KeyValues3 constructed by tier0's own constructor (signature, unique),
//   filled by tier0's exported LoadKV3 from KV3 text, turned into a CMaterial2 by
//   CMaterialSystem2 slot 29 (CreateMaterial; must equal the signature's match). The
//   material behind each handle must have a vtable inside materialsystem2.dll.
// - Fail closed: anything that does not check out turns the feature off with one log line.
//
// Threads: the hook runs on the game's render job threads, many at once. It reads only
// atomics written once per frame by Frame() (Present): the player snapshot (pawn handle +
// enemy / team), colours, materials. The hook is in InFlight (unload waits for it), and it
// never leaves our material in a draw entry after it returns. Materials are game objects
// that stay alive after eject (nothing of ours references them any more): see ReleaseAll.
namespace Chams {

    enum Style { Flat = 0, Shaded, Glow, StyleCount };
    inline const char* kStyleNames[StyleCount] = { "Flat", "Shaded", "Glow" };

    // ---- layout (verified at load / at runtime, see above) ----
    inline uintptr_t kStride   = 0x70;   // mesh draw entry
    inline uintptr_t kObj      = 0x18;   // CSceneAnimatableObject*
    inline uintptr_t kMat      = 0x20;   // CMaterial2*
    inline uintptr_t kColor    = 0x50;   // Color (R G B A bytes, FF FF FF FF on players), painted as vertex colour
    inline std::atomic<uintptr_t> kOwner{ 0xC0 };   // CSceneAnimatableObject: owner entity handle

    // ---- state ----
    inline bool g_ok        = false;     // hook + functions resolved
    inline bool g_installed = false;
    inline bool g_matTried  = false;
    inline std::atomic<int>  g_matOk{ 0 };      // 1 all materials made, -1 failed, 0 not yet
    inline std::atomic<bool> g_active{ false }; // the hook draws (config on, materials ok)
    inline std::atomic<bool> g_ownerOk{ false };

    // counters (tests / debug): entries we drew, by kind; xqz passes
    inline std::atomic<long> g_enemyDraws{ 0 }, g_teamDraws{ 0 }, g_xqzDraws{ 0 }, g_calls{ 0 };
    inline std::atomic<long> g_drawsFrame{ 0 };   // entries drawn during the last frame
    inline std::atomic<int>  g_entities{ 0 };     // players in the snapshot
    inline std::atomic<int>  g_enemies{ 0 }, g_mates{ 0 };

    namespace detail {
        using tDrawArray = void(__fastcall*)(void*, void*, uint8_t*, int, void*, void*, void*, void*);
        using tKV3Ctor   = void*(__fastcall*)(void* kv, uint8_t type, uint8_t subtype);
        using tLoadKV3   = bool(__fastcall*)(void* kv, void* err, const char* text, const void* fmt, const char* desc, unsigned flags);
        using tCreateMat = void*(__fastcall*)(void* ms, void** out, const char* name, void* kv, unsigned flags, uint8_t unk);

        inline tDrawArray oDrawArray = nullptr;
        inline void*      g_target   = nullptr;
        inline tKV3Ctor   g_kv3Ctor  = nullptr;
        inline tLoadKV3   g_loadKV3  = nullptr;
        inline tCreateMat g_createMat = nullptr;
        inline void*      g_matSys   = nullptr;
        inline Pattern::Range g_scene{}, g_matImg{};

        // [style][0 vis, 1 xqz]: the resource binding (CStrongHandle) and the CMaterial2 behind it
        inline void* g_bind[StyleCount][2] = {};
        inline std::atomic<uintptr_t> g_mat[StyleCount][2] = {};

        // snapshot for the render threads: (pawn handle << 8) | kind (1 enemy, 2 team)
        constexpr int kSnap = 64;
        inline std::atomic<uint64_t> g_snap[kSnap] = {};
        inline std::atomic<int>      g_snapN{ 0 };
        inline std::atomic<uint32_t> g_colVis{ 0xFFFFFFFF }, g_colXqz{ 0xFFFFFFFF };
        inline std::atomic<int>      g_style{ 0 };
        inline std::atomic<bool>     g_xqz{ false };
        inline long g_lastTotal = 0;

        // owner offset check: a draw whose handle at kOwner is a player pawn's
        inline std::atomic<int> g_probeLeft{ 0 };

        constexpr const char* kSigDraw  = "48 8B C4 48 89 50 10 48 89 48 08 53 56 41 57 48 81 EC ? ? ? ? 49 63 F1 49 8B D8 4C 8B FA 83 FE 01";
        constexpr const char* kSigMat   = "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 81 EC ? ? ? ? 48 8B 05 ? ? ? ? 48 8B F2 BA E0 07 00 00";
        constexpr const char* kSigKV3   = "40 53 48 83 EC 30 80 FA 06 0F B6 C2 41 B9 16 00 00 00";
        constexpr const char* kLoadKV3  = "?LoadKV3@@YA_NPEAVKeyValues3@@PEAVCUtlString@@PEBDAEBUKV3ID_t@@2I@Z";
        constexpr int kCreateMatSlot = 29;     // CMaterialSystem2
        constexpr int kDrawSlot      = 1;      // CAnimatableSceneObjectDesc

        struct KV3ID { const char* name; uint64_t a, b; };
        inline const KV3ID kGeneric = { "generic", 0x469806E97412167Cull, 0xE73790B53EE6F2AFull };

        inline bool In(const Pattern::Range& r, uintptr_t p) { return p >= r.begin && p < r.end; }

        // vtable of a class by its RTTI name (".?AVName@@"), or 0
        inline uintptr_t FindVtable(const char* module, const char* rttiName) {
            Pattern::Range img = Pattern::Image(module);
            if (!img.begin) return 0;
            size_t nlen = strlen(rttiName);
            uintptr_t td = 0;
            for (uintptr_t p = img.begin; p + nlen < img.end; ++p)
                if (*(const char*)p == '.' && !memcmp((const void*)p, rttiName, nlen + 1)) { td = p - 0x10; break; }
            if (!td) return 0;
            uint32_t tdRva = (uint32_t)(td - img.begin);
            for (uintptr_t p = img.begin; p + 24 < img.end; p += 4) {
                const uint32_t* c = (const uint32_t*)p;
                if (c[0] != 1 || c[1] != 0 || c[3] != tdRva || c[5] != (uint32_t)(p - img.begin)) continue;
                for (uintptr_t q = img.begin; q + 16 < img.end; q += 8)
                    if (*(const uintptr_t*)q == p) return q + 8;
            }
            return 0;
        }

        // Does the function body (first n bytes) contain these bytes?
        inline bool BodyHas(uintptr_t fn, size_t n, const uint8_t* b, size_t bl) {
            for (size_t i = 0; i + bl <= n; ++i) if (!memcmp((const void*)(fn + i), b, bl)) return true;
            return false;
        }

        // ---- the hook ----
        // 0 = not ours, 1 = enemy, 2 = team mate (SEH-guarded reads only)
        inline int Classify(uint8_t* e) {
            uintptr_t obj = Read<uintptr_t>((uintptr_t)e + kObj);
            if (!obj) return 0;
            uint32_t h = Read<uint32_t>(obj + kOwner.load(std::memory_order_relaxed));
            if (!h || h == 0xFFFFFFFF) return 0;
            int n = g_snapN.load(std::memory_order_acquire);
            for (int i = 0; i < n; ++i) {
                uint64_t s = g_snap[i].load(std::memory_order_relaxed);
                if ((uint32_t)(s >> 8) == h) return (int)(s & 0xFF);
            }
            return 0;
        }

        // Until the owner offset is confirmed: look for a snapshot pawn handle anywhere in the
        // scene object. Logged once with the entry's bytes; found at the same other offset twice,
        // that offset is taken (a game update moved it).
        inline std::atomic<uintptr_t> g_probeLast{ 0 };
        inline void Probe(uint8_t* e) {
            uintptr_t obj = Read<uintptr_t>((uintptr_t)e + kObj);
            if (!obj) return;
            int n = g_snapN.load(std::memory_order_acquire);
            for (uintptr_t off = 0; off < 0x400; off += 4) {
                uint32_t v = Read<uint32_t>(obj + off);
                if (!v || v == 0xFFFFFFFF) continue;
                for (int i = 0; i < n; ++i) {
                    if ((uint32_t)(g_snap[i].load(std::memory_order_relaxed) >> 8) != v) continue;
                    int left = g_probeLeft.fetch_sub(1);
                    if (left <= 0) return;
                    if (left == 3) {
                        char hex[0x70 * 3 + 1]; int o = 0;
                        for (uintptr_t k = 0; k < kStride; ++k) o += sprintf_s(hex + o, sizeof(hex) - o, "%02X ", Read<uint8_t>((uintptr_t)e + k));
                        Log::Info("[chams] probe: pawn handle 0x%X at scene object +0x%llX (expected +0x%llX); entry: %s", v,
                                  (unsigned long long)off, (unsigned long long)kOwner.load(), hex);
                    }
                    if (off != kOwner.load() && g_probeLast.exchange(off) == off) {
                        Log::Warn("[chams] owner handle found at scene object +0x%llX twice: using it", (unsigned long long)off);
                        kOwner.store(off);
                    }
                    return;
                }
            }
        }

        inline void DrawWith(void* desc, void* ctx, uint8_t* e, void* view, void* layer, void* a7, void* a8,
                             uintptr_t mat, uint32_t col) {
            uintptr_t oldMat = Read<uintptr_t>((uintptr_t)e + kMat);
            uint32_t  oldCol = Read<uint32_t>((uintptr_t)e + kColor);
            if (!Write<uintptr_t>((uintptr_t)e + kMat, mat)) return;
            Write<uint32_t>((uintptr_t)e + kColor, col);
            oDrawArray(desc, ctx, e, 1, view, layer, a7, a8);
            Write<uintptr_t>((uintptr_t)e + kMat, oldMat);
            Write<uint32_t>((uintptr_t)e + kColor, oldCol);
        }

        inline void __fastcall hkDrawArray(void* desc, void* ctx, uint8_t* arr, int n, void* view, void* layer, void* a7, void* a8) {
            InFlight::Guard inflight(InFlight::SceneDraw);   // R7: unload waits for this hook to return
            if (!g_active.load(std::memory_order_acquire) || !arr || n <= 0 || n > 4096 ||
                g_snapN.load(std::memory_order_relaxed) == 0)
                return oDrawArray(desc, ctx, arr, n, view, layer, a7, a8);
            g_calls.fetch_add(1, std::memory_order_relaxed);
            int style = g_style.load(std::memory_order_relaxed);
            uintptr_t mVis = g_mat[style][0].load(std::memory_order_relaxed);
            uintptr_t mXqz = g_mat[style][1].load(std::memory_order_relaxed);
            bool xqz = g_xqz.load(std::memory_order_relaxed);
            if (!mVis || (xqz && !mXqz)) return oDrawArray(desc, ctx, arr, n, view, layer, a7, a8);
            uint32_t cVis = g_colVis.load(std::memory_order_relaxed), cXqz = g_colXqz.load(std::memory_order_relaxed);

            int start = 0;
            for (int i = 0; i < n; ++i) {
                uint8_t* e = arr + (size_t)i * kStride;
                if (!g_ownerOk.load(std::memory_order_relaxed) && g_probeLeft.load(std::memory_order_relaxed) > 0) Probe(e);
                int kind = Classify(e);
                if (!kind) continue;
                g_ownerOk.store(true, std::memory_order_relaxed);
                if (i > start) oDrawArray(desc, ctx, arr + (size_t)start * kStride, i - start, view, layer, a7, a8);
                if (xqz) { DrawWith(desc, ctx, e, view, layer, a7, a8, mXqz, cXqz); g_xqzDraws.fetch_add(1, std::memory_order_relaxed); }
                DrawWith(desc, ctx, e, view, layer, a7, a8, mVis, cVis);
                (kind == 1 ? g_enemyDraws : g_teamDraws).fetch_add(1, std::memory_order_relaxed);
                start = i + 1;
            }
            if (start < n) oDrawArray(desc, ctx, arr + (size_t)start * kStride, n - start, view, layer, a7, a8);
        }

        // ---- materials ----
        // Every material paints the entry's colour as vertex colour; the XQZ copies draw
        // without the depth test (through walls).
        inline const char* kHeader =
            "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n";
        inline const char* kBody[StyleCount] = {
            // Flat: unlit, one colour
            "  shader = \"csgo_unlitgeneric.vfx\"\n"
            "  F_PAINT_VERTEX_COLORS = 1\n  F_TRANSLUCENT = 1\n  F_BLEND_MODE = 1\n"
            "  g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
            "  TextureAmbientOcclusion = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tAmbientOcclusion = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tColor = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tNormal = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tTintMask = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n",
            // Shaded: lit by the scene (shape and shadows visible), coloured
            "  shader = \"csgo_complex.vfx\"\n"
            "  F_PAINT_VERTEX_COLORS = 1\n  F_TRANSLUCENT = 1\n"
            "  g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
            "  g_flMetalness = 0.000\n  g_flRoughness = 0.6\n"
            "  TextureRoughness = [0.6, 0.6, 0.6, 0.0]\n"
            "  g_tColor = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tNormal = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tAmbientOcclusion = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tTintMask = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n",
            // Glow: self-illuminated, bright
            "  shader = \"csgo_complex.vfx\"\n"
            "  F_SELF_ILLUM = 1\n  F_PAINT_VERTEX_COLORS = 1\n  F_TRANSLUCENT = 1\n"
            "  g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
            "  g_flSelfIllumScale = [3.0, 3.0, 3.0, 3.0]\n  g_flSelfIllumBrightness = [3.0, 3.0, 3.0, 3.0]\n"
            "  g_vSelfIllumTint = [10.0, 10.0, 10.0, 10.0]\n"
            "  g_tColor = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tNormal = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tAmbientOcclusion = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n"
            "  g_tSelfIllumMask = resource:\"materials/default/default_mask_tga_fde710a5.vtex\"\n",
        };
        inline const char* kXqz = "  F_DISABLE_Z_BUFFERING = 1\n  F_IGNOREZ = 1\n  F_DISABLE_Z_WRITE = 1\n";

        // SEH frame of its own: no C++ objects with destructors in here
        inline uintptr_t CreateOne(const char* name, const char* text, void** bindOut, char* err, size_t errN) {
            err[0] = 0;
            // KeyValues3 (16 bytes) + CUtlString for the error; from the process heap and never
            // freed: the material may keep pointers into the parsed tree
            uint8_t* kv = (uint8_t*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 0x40);
            if (!kv) { strcpy_s(err, errN, "out of memory"); return 0; }
            void** errStr = (void**)(kv + 0x20);
            void* bind = nullptr;
            __try {
                g_kv3Ctor(kv, 1, 8);
                if (!g_loadKV3(kv, errStr, text, &kGeneric, "molly chams", 0)) {
                    const char* m = (const char*)*errStr;
                    sprintf_s(err, errN, "LoadKV3 failed: %.120s", m ? m : "?");
                    return 0;
                }
                g_createMat(g_matSys, &bind, name, kv, 0, 1);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                sprintf_s(err, errN, "exception 0x%08X", (unsigned)GetExceptionCode());
                return 0;
            }
            *bindOut = bind;
            uintptr_t mat = bind ? Read<uintptr_t>((uintptr_t)bind) : 0;
            uintptr_t vt  = mat ? Read<uintptr_t>(mat) : 0;
            if (!mat || !In(g_matImg, vt)) { sprintf_s(err, errN, "no material behind the handle (bind=%p mat=%p)", bind, (void*)mat); return 0; }
            return mat;
        }
    }

    // ---- load: resolve and check everything, install the hook (enabled with the others) ----
    inline bool Install() {
        using namespace detail;
        g_scene  = Pattern::Image("scenesystem.dll");
        g_matImg = Pattern::Image("materialsystem2.dll");
        HMODULE t0 = GetModuleHandleA("tier0.dll");
        HMODULE ms = GetModuleHandleA("materialsystem2.dll");
        if (!g_scene.begin || !g_matImg.begin || !t0) { Log::Warn("[chams] scenesystem / materialsystem2 / tier0 not loaded: chams off"); return false; }

        // draw function: signature, unique, == CAnimatableSceneObjectDesc vtable slot 1, body layout
        uintptr_t fn = Pattern::Find("scenesystem.dll", kSigDraw);
        int cnt = fn ? Pattern::Count("scenesystem.dll", kSigDraw, 2) : 0;
        uintptr_t vt = FindVtable("scenesystem.dll", ".?AVCAnimatableSceneObjectDesc@@");
        uintptr_t slot = vt ? Read<uintptr_t>(vt + kDrawSlot * 8) : 0;
        static const uint8_t kStep[]   = { 0x48, 0x83, 0xC7, 0x70 };   // add rdi, 0x70 (next draw)
        static const uint8_t kReadMat[] = { 0x48, 0x8B, 0x4F, 0x20 };  // mov rcx, [rdi+0x20] (its material)
        if (!fn || cnt != 1 || !vt || slot != fn ||
            !BodyHas(fn, 0x600, kStep, sizeof(kStep)) || !BodyHas(fn, 0x600, kReadMat, sizeof(kReadMat))) {
            Log::Warn("[chams] scene draw not verified (sig=%p x%d, vtable=%p slot1=%p): chams off", (void*)fn, cnt, (void*)vt, (void*)slot);
            return false;
        }

        // material functions
        auto ci = reinterpret_cast<void*(__cdecl*)(const char*, int*)>(ms ? GetProcAddress(ms, "CreateInterface") : nullptr);
        g_matSys = ci ? ci("VMaterialSystem2_001", nullptr) : nullptr;
        uintptr_t msVt = g_matSys ? Read<uintptr_t>((uintptr_t)g_matSys) : 0;
        uintptr_t cm = Pattern::Find("materialsystem2.dll", kSigMat);
        uintptr_t cmSlot = msVt ? Read<uintptr_t>(msVt + kCreateMatSlot * 8) : 0;
        uintptr_t kc = Pattern::Find("tier0.dll", kSigKV3);
        int kcN = kc ? Pattern::Count("tier0.dll", kSigKV3, 2) : 0;
        g_loadKV3 = reinterpret_cast<tLoadKV3>(GetProcAddress(t0, kLoadKV3));
        if (!g_matSys || !cm || cm != cmSlot || !kc || kcN != 1 || !g_loadKV3) {
            Log::Warn("[chams] material functions not verified (matsys=%p create=%p slot29=%p kv3ctor=%p x%d loadkv3=%p): chams off",
                      g_matSys, (void*)cm, (void*)cmSlot, (void*)kc, kcN, (void*)g_loadKV3);
            return false;
        }
        g_createMat = reinterpret_cast<tCreateMat>(cm);
        g_kv3Ctor   = reinterpret_cast<tKV3Ctor>(kc);

        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(fn), reinterpret_cast<void*>(&hkDrawArray),
                                     reinterpret_cast<void**>(&oDrawArray));
        if (st != MH_OK) { Log::Error("[chams] MH_CreateHook: %s", MH_StatusToString(st)); return false; }
        g_target = reinterpret_cast<void*>(fn);
        g_installed = g_ok = true;
        g_probeLeft = 3;
        Log::Ok("[chams] hooked CAnimatableSceneObjectDesc draw @ scenesystem+0x%llX (vtable slot %d); CreateMaterial @ materialsystem2+0x%llX (slot %d)",
                (unsigned long long)(fn - g_scene.begin), kDrawSlot, (unsigned long long)(cm - g_matImg.begin), kCreateMatSlot);
        return true;
    }

    // Render thread (Present), once, the first time chams are switched on.
    inline bool CreateMaterials() {
        using namespace detail;
        g_matTried = true;
        unsigned tag = (unsigned)(GetTickCount64() & 0xFFFFFF);   // a new name per injection
        static const char* kStyleTag[StyleCount] = { "flat", "shaded", "glow" };
        for (int s = 0; s < StyleCount; ++s)
            for (int z = 0; z < 2; ++z) {
                char name[96], text[2048], err[192];
                sprintf_s(name, "materials/dev/molly_chams_%s_%s_%06x.vmat", kStyleTag[s], z ? "xqz" : "vis", tag);
                sprintf_s(text, "%s{\n%s%s}\n", kHeader, kBody[s], z ? kXqz : "");
                uintptr_t m = CreateOne(name, text, &g_bind[s][z], err, sizeof(err));
                if (!m) {
                    Log::Warn("[chams] material %s: %s: chams off", name, err);
                    g_matOk = -1;
                    return false;
                }
                g_mat[s][z].store(m, std::memory_order_release);
            }
        g_matOk = 1;
        Log::Ok("[chams] %d materials created (%s / %s / %s, visible + through walls)", StyleCount * 2,
                kStyleNames[0], kStyleNames[1], kStyleNames[2]);
        return true;
    }

    inline uint32_t Pack(const float c[4]) {
        auto b = [](float v) { return (uint32_t)((v < 0.f ? 0.f : v > 1.f ? 1.f : v) * 255.f + 0.5f); };
        return b(c[0]) | (b(c[1]) << 8) | (b(c[2]) << 16) | (b(c[3]) << 24);
    }

    // Present, after EntityCache::Update: the snapshot and settings the hook reads.
    inline void Frame(uintptr_t client_base, uintptr_t local_pawn) {
        using namespace detail;
        long total = g_enemyDraws.load() + g_teamDraws.load();
        g_drawsFrame = total - g_lastTotal;
        g_lastTotal = total;

        if (!g_ok || !g_cfg.chams_enabled) { g_active = false; g_snapN = 0; g_entities = 0; return; }
        if (!g_matTried) CreateMaterials();
        if (g_matOk.load() != 1) { g_active = false; return; }

        // the material behind each handle (a reload may move it); a bad one switches chams off
        for (int s = 0; s < StyleCount; ++s)
            for (int z = 0; z < 2; ++z) {
                uintptr_t m = Read<uintptr_t>((uintptr_t)g_bind[s][z]);
                if (!m || !In(g_matImg, Read<uintptr_t>(m))) {
                    Log::Warn("[chams] material %d/%d no longer valid: chams off", s, z);
                    g_matOk = -1; g_active = false; return;
                }
                g_mat[s][z].store(m, std::memory_order_relaxed);
            }

        int n = 0, en = 0, tm = 0;
        if (local_pawn) {
            for (const CachedPlayer& pl : EntityCache::Alive()) {
                if (pl.pawn == local_pawn || n >= kSnap) continue;
                if (!pl.enemy && !g_cfg.chams_team) continue;
                uint32_t h = Read<uint32_t>(pl.controller + EO::m_hPlayerPawn);
                if (!h || h == 0xFFFFFFFF) continue;
                g_snap[n++].store(((uint64_t)h << 8) | (pl.enemy ? 1u : 2u), std::memory_order_relaxed);
                ++(pl.enemy ? en : tm);
            }
        }
        g_snapN.store(n, std::memory_order_release);
        g_entities = n; g_enemies = en; g_mates = tm;
        int st = g_cfg.chams_material;
        g_style  = st < 0 ? 0 : st >= StyleCount ? StyleCount - 1 : st;
        g_xqz    = g_cfg.chams_xqz;
        g_colVis = Pack(g_cfg.chams_col_vis);
        g_colXqz = Pack(g_cfg.chams_col_xqz);
        g_active.store(true, std::memory_order_release);
    }

    // Unload (render thread teardown): the hook passes everything through from now on.
    // The materials stay: they are the game's objects, referenced by nothing of ours once
    // the hook is out; dropping the handles is left to the resource system (see report).
    inline void Stop() { g_active = false; detail::g_snapN = 0; }
}
