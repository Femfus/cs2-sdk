#pragma once
#include <Windows.h>
#include <atomic>
#include <cmath>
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

#ifndef SDK_TESTS
#define SDK_TESTS SDK_DEBUG_CONSOLE   // as tests/Tests.hpp: the test hook below only in test builds
#endif

// Chams: player models drawn with our own material and colour (features/Chams.hpp).
//
// How (checked against scenesystem.dll / materialsystem2.dll / tier0.dll of build 2000951):
// - CAnimatableSceneObjectDesc vtable slot 1 (scenesystem.dll) draws an array of mesh draws
//   (stride 0x70): (desc, render context, draws, count, view, layer, ...). Each draw has
//   +0x18 the CSceneAnimatableObject it belongs to and +0x20 its CMaterial2*. The hook draws
//   a player's entries itself: through walls first (the style's XQZ passes, then the
//   overlay's, no depth test), then its visible passes (one to three materials over each
//   other; with chams off the entry's own material), then the overlay's visible passes, each
//   by calling the original for that one entry with the material and colour swapped, and puts
//   the entry back as it was. Everything else goes through untouched, in the original order.
// - Verified at load: the signature must match exactly once AND be that vtable's slot 1
//   (found through the class's RTTI), and the body must still step 0x70 and read the
//   material at +0x20 and the scene object at +0x18. At runtime (fail closed, one log line
//   each): the owner handle in the scene object is only trusted once a draw's handle
//   equalled a player pawn's handle (chams_owner_ok; looked for elsewhere in the object for
//   a bounded time, then chams off), the scene object's vtable must be in scenesystem.dll,
//   and the colour at +0x50 must read FF FF FF FF on the first player draws before we
//   write it (chams_color_ok).
// - Materials: KeyValues3 constructed by tier0's own constructor (signature, unique),
//   filled by tier0's exported LoadKV3 from KV3 text, turned into a CMaterial2 by
//   CMaterialSystem2 slot 29 (CreateMaterial; must equal the signature's match). The
//   material behind each handle must have a vtable inside materialsystem2.dll.
// - Textures: a "resource:" texture the resource system cannot give us (not in the game
//   files, or not resident: a KV3-made material does not load it) binds to an error binding
//   and draws as the pink / black checkerboard. Every material's texture bindings are read
//   after it is made (params: CMaterial2 +0x18 count, +0x20 array of 0x40-byte entries,
//   +0x28 name, +0x10 the texture's binding: +0 data, +0x18 flags, 1 loaded / 2 error, +0x1C
//   resource type). The layout is verified once per injection with two probe materials (one
//   texture that loads, one that does not exist; the loaded one gets kTexProbeWait to become
//   resident) or every textured material stays off. Only the bindings we set are checked,
//   each against its own role. A missing texture is logged by path and its role's next
//   verified fallback (kTexCand) is tried; none left = that material is unavailable (and the
//   styles / overlays drawing it). One still loading gets kTexWait.
//   Measured on build 2000951: the glitter mask Galaxy used (items/.../cu_glitter_deagle_sfx_
//   mask) is in pak01 but always binds to the error texture; see .dev-notes/chams_materials.md.
// - Styles (kStyles): Flat / Shaded / Glow; Pulse and Rainbow animate the colour per frame
//   (Present writes it, the hook paints it as the entry's vertex colour); Galaxy, Energy and
//   Rim / Crystal add csgo_effects layers whose textures scroll and pan on the GPU at speeds
//   written into the material (a changed speed / scale / rim width makes it again, debounced
//   and capped: the new pair replaces the old one once its textures loaded, kTexWait). At
//   most kMakesPerFrame pairs are made per frame (Present holds the render lock meanwhile).
//   Shader research: .dev-notes/chams_materials.md.
// - Overlays (kOverlays): an independent additive layer over the style, or over the model's
//   own material when chams are off: Glow, Pulse glow, Rim, Rainbow glow, Galaxy, Energy.
// - Fail closed: anything that does not check out turns the feature off with one log line;
//   a material that does not make only takes its styles / overlays away (menu: unavailable).
//
// Threads: the hook runs on the game's render job threads, many at once. It reads only
// atomics written once per frame by Frame() (Present): the player snapshot (pawn handle +
// enemy / team), colours, materials. The hook is in InFlight (unload waits for it), and it
// never leaves our material in a draw entry after it returns. Materials are game objects
// that stay alive after eject (nothing of ours references them any more): see Stop.
namespace Chams {

    enum Style { Flat = 0, Shaded, Glow, Pulse, Rainbow, Galaxy, Energy, Rim, Crystal, StyleCount };
    inline const char* kStyleNames[StyleCount] = { "Flat", "Shaded", "Glow", "Pulse", "Rainbow", "Galaxy", "Energy", "Rim", "Crystal" };
    enum Overlay { OGlow = 0, OPulse, ORim, ORainbow, OGalaxy, OEnergy, OverlayCount };
    inline const char* kOverlayNames[OverlayCount] = { "Glow", "Pulse glow", "Rim", "Rainbow glow", "Galaxy", "Energy" };

    // Materials we make (each twice: visible + through walls). A style / overlay draws one to
    // three of them over each other ("passes"), each in a colour picked by its role. MTest /
    // MTestFb (test builds, chams_test_missing 1 / 2) point at a texture that does not exist
    // (MTestFb's role then falls back to one that does); MTestM (3) has it as a texture other
    // than g_tColor / g_tMask1 (g_tMask2).
    enum Mat { MFlat = 0, MShaded, MGlow, MNebula, MStars, MCaustic, MRim, MCrystal,
               MOvGlow, MOvRim, MOvNebula, MOvStars, MOvCaustic, MTest, MTestFb, MTestM, MatCount };
    inline const char* kMatTag[MatCount] = { "flat", "shaded", "glow", "nebula", "stars", "caustic", "rim", "crystal",
                                             "ovglow", "ovrim", "ovnebula", "ovstars", "ovcaustic", "test", "testfb", "testmask" };
    enum Role : uint8_t {
        RPrim,      // the visible / hidden colour
        RSec,       // the secondary colour
        RStar,      // white, the primary colour's alpha
        RPulse,     // primary <-> secondary, a sine at the animation speed (per frame, Present)
        RRainbow,   // hue cycling at the animation speed, saturation / brightness from the config
        RRimPulse,  // secondary, brightness pulsing at the animation speed (steady at speed 0)
        ROv,        // overlay colour x intensity
        ROv2,       // overlay second colour x intensity (galaxy sparkles)
        ROvPulse,   // overlay colour, brightness pulsing at the overlay speed (steady at 0)
        ROvRainbow, // hue cycling at the overlay speed, x intensity
    };
    struct PassDef { uint8_t mat, role; };
    constexpr int kMaxPass = 3;
    struct StyleDef { int n; PassDef p[kMaxPass]; };
    inline const StyleDef kStyles[StyleCount] = {
        { 1, { { MFlat, RPrim } } },
        { 1, { { MShaded, RPrim } } },
        { 1, { { MGlow, RPrim } } },
        { 1, { { MGlow, RPulse } } },
        { 1, { { MGlow, RRainbow } } },
        { 3, { { MFlat, RSec }, { MNebula, RPrim }, { MStars, RStar } } },     // space base, nebula, sparkles
        { 2, { { MShaded, RSec }, { MCaustic, RPrim } } },                      // lit base, scrolling energy lines
        { 2, { { MShaded, RPrim }, { MRim, RRimPulse } } },                     // lit body, fresnel rim
        { 2, { { MCrystal, RPrim }, { MRim, RRimPulse } } },                    // see-through polished body, rim
    };
    inline const StyleDef kOverlays[OverlayCount] = {
        { 1, { { MOvGlow, ROv } } },                                            // soft fresnel glow over the body
        { 1, { { MOvGlow, ROvPulse } } },
        { 1, { { MOvRim, ROv } } },                                             // narrow bright silhouette
        { 1, { { MOvGlow, ROvRainbow } } },
        { 2, { { MOvNebula, ROv }, { MOvStars, ROv2 } } },                      // drifting nebula + sparkles
        { 1, { { MOvCaustic, ROv } } },                                         // scrolling energy lines
    };
    constexpr int kTestModes = 3;   // chams_test_missing 1..3
    constexpr StyleDef kTestOverlay[kTestModes] = { { 1, { { MTest, ROv } } }, { 1, { { MTestFb, ROv } } }, { 1, { { MTestM, ROv } } } };

    // ---- textures: roles and their verified candidates, first that loads wins ----
    // Each path checked in pak01_dir.vpk (as <path>_c) and at runtime (build 2000951): these
    // bound loaded on de_nuke and de_dust2. Paths that are in pak01 but bound to the error
    // texture (not used): every items/... paintkit / sticker glitter mask, materials/default/
    // default_noise, liquids/water_noise, effects/energyball / energysplash, cable/lightning.
    enum TexRole : uint8_t { TWhite = 0, TNoise, TCell, TCaustic, TSparkle, TTest, TTestFb, TexRoleCount };
    inline const char* kRoleName[TexRoleCount] = { "white", "noise", "cell noise", "caustics", "sparkle", "test", "test fallback" };
    constexpr int kMaxCand = 4;
    inline const char* const kTexCand[TexRoleCount][kMaxCand] = {
        { "materials/default/default_mask_tga_fde710a5.vtex" },
        { "materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex",
          "materials/default/effects/noise/perlin_a_z000_tga_8c53a467.vtex",
          "materials/dev/noise/worley_perlin_z0000_tga_638fe09a.vtex",
          "materials/dev/film_grain_noise_tga_ee035d08.vtex" },
        { "materials/dev/noise/worley_perlin_z0000_tga_37c9ebc1.vtex",
          "materials/dev/noise/worley_perlin_z0000_tga_638fe09a.vtex",
          "materials/default/effects/noise/perlin_a_z000_tga_8c53a467.vtex",
          "materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex" },
        { "materials/de_nuke/hr_nuke/caustics/caustics_004_color_mks_25af7814.vtex",
          "materials/effects/noise_normal_psd_22c7c2a7.vtex",
          "materials/dev/noise/worley_perlin_z0000_tga_37c9ebc1.vtex",
          "materials/default/effects/noise/perlin_a_z000_tga_8c53a467.vtex" },
        { "materials/dev/film_grain_noise_tga_ee035d08.vtex",
          "materials/dev/noise/worley_perlin_z0000_tga_638fe09a.vtex",
          "materials/default/effects/noise/perlin_a_z000_tga_8c53a467.vtex" },
        { "materials/dev/molly_chams_test_missing.vtex" },   // does not exist (test hook)
        { "materials/dev/molly_chams_test_missing.vtex", "materials/default/default_mask_tga_fde710a5.vtex" },
    };
    // the texture roles of a material's g_tColor, g_tMask1 and every other texture we set
    struct MatTex { uint8_t col, mask, other; };
    inline const MatTex kMatTex[MatCount] = {
        { TWhite, TWhite, TWhite }, { TWhite, TWhite, TWhite }, { TWhite, TWhite, TWhite },
        { TNoise, TCell, TWhite }, { TSparkle, TSparkle, TWhite }, { TCaustic, TNoise, TWhite },
        { TWhite, TWhite, TWhite }, { TWhite, TWhite, TWhite },
        { TWhite, TWhite, TWhite }, { TWhite, TWhite, TWhite },
        { TNoise, TCell, TWhite }, { TSparkle, TSparkle, TWhite }, { TCaustic, TNoise, TWhite },
        { TTest, TWhite, TWhite }, { TTestFb, TWhite, TWhite }, { TWhite, TWhite, TTest },
    };
    inline bool Textured(int m) { return kMatTex[m].col != TWhite || kMatTex[m].mask != TWhite || kMatTex[m].other != TWhite; }

    // ---- layout (verified at load / at runtime, see above) ----
    inline uintptr_t kStride   = 0x70;   // mesh draw entry
    inline uintptr_t kObj      = 0x18;   // CSceneAnimatableObject*
    inline uintptr_t kMat      = 0x20;   // CMaterial2*
    inline uintptr_t kColor    = 0x50;   // Color (R G B A bytes, FF FF FF FF on players: checked at runtime), painted as vertex colour
    inline std::atomic<uintptr_t> kOwner{ 0xC0 };   // CSceneAnimatableObject: owner entity handle
    // CMaterial2 parameters / resource bindings (verified by VerifyTexCheck)
    constexpr uintptr_t kParamCount = 0x18, kParamArr = 0x20, kParamSize = 0x40;
    constexpr uintptr_t kParamTex = 0x10, kParamName = 0x28, kParamStr = 0x30;
    constexpr uintptr_t kBindData = 0x00, kBindFlags = 0x18, kBindType = 0x1C;
    constexpr uint16_t  kBindLoaded = 0x1, kBindError = 0x2;

    // ---- state ----
    inline bool g_ok        = false;     // hook + functions resolved
    inline bool g_installed = false;
    inline bool g_matTried  = false;
    inline std::atomic<int>  g_matOk{ 0 };      // 1 a style or overlay available, -1 none (all settled), 0 not yet
    inline std::atomic<bool> g_active{ false }; // the hook draws (config on, materials ok)
    inline std::atomic<bool> g_ownerOk{ false };
    inline std::atomic<bool> g_ownerFail{ false };   // owner handle never confirmed (bounded probe): chams off
    inline std::atomic<int>  g_colorOk{ 0 };    // the entry colour at kColor read FF FF FF FF on players: 1 yes, -1 no (chams off), 0 not yet
    inline std::atomic<bool> g_styleOk[StyleCount] = {};     // every material of the style ready (menu: "unavailable")
    inline std::atomic<bool> g_ovOk[OverlayCount] = {};      // the same for the overlays
    inline std::atomic<bool> g_texCheck{ false };            // texture bindings readable (VerifyTexCheck)
#if SDK_TESTS
    inline std::atomic<int>  g_testMissing{ 0 };    // test hook: the overlay draws MTest (1: a missing texture) / MTestFb (2: one with a fallback) / MTestM (3: a missing g_tMask2)
    inline std::atomic<int>  g_testNoFlat{ 0 };     // test hook: the Flat material counts as unavailable (its styles off, overlays still draw)
    inline std::atomic<int>  g_testSlow{ 0 };       // test hook: a remade pair's textures read "still loading" for kTestSlowT
#endif

    // counters (tests / debug): entries we drew, by kind; xqz passes
    inline std::atomic<long> g_enemyDraws{ 0 }, g_teamDraws{ 0 }, g_xqzDraws{ 0 }, g_calls{ 0 };
    inline std::atomic<long> g_ovDraws{ 0 }, g_ovXqzDraws{ 0 }; // entries the overlay drew over (visible / through walls)
    inline std::atomic<long> g_origDraws{ 0 };    // entries drawn with their own material (chams off, overlay on)
    inline std::atomic<long> g_drawsFrame{ 0 };   // entries drawn during the last frame
    inline std::atomic<int>  g_entities{ 0 };     // players in the snapshot
    inline std::atomic<int>  g_enemies{ 0 }, g_mates{ 0 };
    inline std::atomic<uint32_t> g_colShown{ 0 };   // the style's main visible colour this frame (animated or not)
    inline std::atomic<long> g_colChanges{ 0 };     // frames where g_colShown changed
    inline std::atomic<uint32_t> g_ovColShown{ 0 }; // the overlay's first visible colour this frame
    inline std::atomic<long> g_ovColChanges{ 0 };
    inline std::atomic<long> g_remade{ 0 };         // material pairs made again for new baked settings (speed, scale, rim width); every one counts toward kMaxRemade
    inline std::atomic<long> g_remakeLive{ 0 };     // remade pairs that replaced the drawn one (their textures loaded)
    inline std::atomic<int>  g_remakePending{ 0 };  // remade pairs waiting for their textures now
    inline std::atomic<long> g_pairsMade{ 0 };      // material pairs made (or begun) this injection, any reason
    inline std::atomic<int>  g_layers{ 0 }, g_views{ 0 };   // distinct layer / view arguments of the draws we painted last frame
    inline std::atomic<int>  g_layersOther{ 0 };            // of those layers, ones not the colour pass (CsgoForward): 0 with the layer filter
    inline std::atomic<int>  g_passes{ 0 };         // passes the current style draws
    inline std::atomic<int>  g_ovPasses{ 0 };       // passes the current overlay draws
    inline std::atomic<long> g_texMissing{ 0 };     // textures found missing (logged, fallback tried)
    inline std::atomic<int>  g_texturesOk{ 0 };     // the drawn materials' textures all loaded (checked this frame)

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

        // A material's two copies [0 vis, 1 xqz]: the resource binding (CStrongHandle) and the
        // CMaterial2 behind it, the baked settings (BakedKey) and the role candidates it was made with.
        struct Pair { void* bind[2]; uintptr_t mat[2]; int key; int8_t idx[TexRoleCount]; };
        // per material (render thread only: Present); the hook reads the published passes below
        enum MState { MNotMade = 0, MPending, MReady, MFailed = -1 };
        inline Pair      g_live[MatCount]    = {};   // the pair drawn
        inline int       g_mState[MatCount]  = {};   // MState
        inline double    g_mPendT[MatCount]  = {};   // made, textures still loading since
        inline double    g_mCheckT[MatCount] = {};   // textures last checked
        inline int       g_mTries[MatCount]  = {};
        inline Pair      g_rem[MatCount]     = {};   // a remade pair waiting for its textures
        inline bool      g_remOn[MatCount]   = {};
        inline double    g_remT[MatCount]    = {};   // made at
        inline int       g_remBad[MatCount]  = {};   // a key whose remake failed (not tried again); 0 none
        inline int       g_roleIdx[TexRoleCount] = {};   // the candidate in use per texture role
        inline uint16_t  g_texType = 0;              // resource type of a texture binding (VerifyTexCheck)
        inline int       g_makeBudget = 0;           // pairs that may still be made this frame

        // the passes the hook draws this frame: material + colour, [pass][0 vis, 1 xqz]
        inline std::atomic<uintptr_t> g_passMat[kMaxPass][2] = {};
        inline std::atomic<uint32_t>  g_passCol[kMaxPass][2] = {};
        inline std::atomic<int>       g_passN{ 0 };
        inline std::atomic<uintptr_t> g_ovMat[kMaxPass][2] = {};
        inline std::atomic<uint32_t>  g_ovCol[kMaxPass][2] = {};
        inline std::atomic<int>       g_ovN{ 0 };

        // snapshot for the render threads: (pawn handle << 8) | kind (1 enemy, 2 team)
        constexpr int kSnap = 64;
        inline std::atomic<uint64_t> g_snap[kSnap] = {};
        inline std::atomic<int>      g_snapN{ 0 };
        inline std::atomic<bool>     g_xqz{ false }, g_ovXqz{ false };
        inline long g_lastTotal = 0;

        // animation clock (Present), material remakes waiting for a setting to settle
        inline LARGE_INTEGER g_qpf{}, g_qp0{};
        inline int    g_pendKey[MatCount] = {};
        inline double g_pendT[MatCount]   = {};
        constexpr int    kMaxRemade  = 64;     // per injection (every remake leaks one material pair, see Stop)
        constexpr double kSettle     = 0.4;    // s a baked setting must stay put before the material is made again
        constexpr double kTexWait    = 2.0;    // s a texture may stay "loading" before it counts as missing
        constexpr double kTexRecheck = 1.0;    // s between texture checks of a ready material
        constexpr int    kMaxTries   = 6;      // makes per material (fallbacks) per injection
        constexpr int    kMakesPerFrame = 2;   // material pairs made per frame at most (Present holds the render lock)
        constexpr double kTexProbeWait  = 3.0; // s the texture check's loaded probe may take to become resident
        constexpr double kTexProbeRemake = 1.0;// s between new loaded probes while it is not
        constexpr double kTestSlowT  = 1.0;    // s a remade pair reads "still loading" (test hook g_testSlow)

        // owner offset check: a draw whose handle at kOwner is a player pawn's. Until it is
        // confirmed, at most kProbePerFrame entries a frame are searched for a snapshot handle,
        // for at most kProbeGiveUp s of frames with players in the snapshot (then chams off).
        inline std::atomic<int> g_probeLeft{ 0 };
        inline std::atomic<int> g_probeBudget{ 0 };
        constexpr int    kProbePerFrame = 16;
        constexpr double kProbeGiveUp   = 120.0;
        inline double    g_probeTime = 0.0;    // s spent unconfirmed with players in the snapshot (Present)

        // entry colour check (kColor): player entries read before we first write one
        inline std::atomic<int> g_colGood{ 0 }, g_colBad{ 0 };
        constexpr int kColNeed = 4, kColBadMax = 32;

        // layers / views the player draws came in this frame (test metrics chams_layers / chams_views)
        constexpr int kLayerSlots = 16;
        inline std::atomic<uintptr_t> g_layerSeen[kLayerSlots] = {}, g_viewSeen[kLayerSlots] = {};
        inline std::atomic<long>      g_layerN[kLayerSlots] = {};
        inline std::atomic<uint32_t>  g_layerMode[kLayerSlots] = {};   // its mode when drawn (layers are reused: read later it may be another)
        inline void NoteSeen(std::atomic<uintptr_t>* tab, std::atomic<long>* cnt, uintptr_t v, uint32_t mode = 0) {
            if (!v) return;
            for (int i = 0; i < kLayerSlots; ++i) {
                uintptr_t cur = tab[i].load(std::memory_order_relaxed);
                if (!cur) {
                    uintptr_t expect = 0;
                    if (tab[i].compare_exchange_strong(expect, v)) { if (cnt) g_layerMode[i] = mode; cur = v; }
                    else cur = expect;
                }
                if (cur == v) { if (cnt) cnt[i].fetch_add(1, std::memory_order_relaxed); return; }
            }
        }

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
                if ((uint32_t)(s >> 8) != h) continue;
                if (!In(g_scene, Read<uintptr_t>(obj))) return 0;   // kObj: a scene object (vtable in scenesystem.dll)
                return (int)(s & 0xFF);
            }
            return 0;
        }

        // Players are drawn in several layers a frame (measured on build 2000951: depth prepass,
        // shadow / "Default" layers, ...); only the colour pass is ours to paint. The layer's
        // +0x30 is the material mode it asks each material for (the draw passes it to the
        // material's slot 5): MurmurHash2 of the mode name, seed 0x31415926. Other layers pass
        // through untouched.
        constexpr uintptr_t kLayerMode = 0x30;
        constexpr uint32_t  kModeCsgoForward = 0xBD79F698;   // "CsgoForward"
        inline uint32_t LayerMode(void* layer) { return layer ? Read<uint32_t>((uintptr_t)layer + kLayerMode) : 0; }

        // kColor: until the first player entries read FF FF FF FF there (as measured), we
        // write no colour and draw nothing of ours; anything else at first = chams off.
        inline bool ColorVerified(uint8_t* e) {
            int cs = g_colorOk.load(std::memory_order_relaxed);
            if (cs) return cs == 1;
            int expect = 0;
            if (Read<uint32_t>((uintptr_t)e + kColor) == 0xFFFFFFFFu) {
                if (g_colGood.fetch_add(1) + 1 >= kColNeed) g_colorOk.compare_exchange_strong(expect, 1);
            } else if (g_colBad.fetch_add(1) + 1 >= kColBadMax && g_colGood.load() < kColNeed)
                g_colorOk.compare_exchange_strong(expect, -1);
            return false;
        }

        // Until the owner offset is confirmed: look for a snapshot pawn handle anywhere in the
        // scene object. Found at the same other offset twice, that offset is taken (a game
        // update moved it).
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
                    if (off != kOwner.load() && g_probeLast.exchange(off) == off) {
                        Log::Warn("[chams] owner handle found at scene object +0x%llX twice: using it", (unsigned long long)off);
                        kOwner.store(off);
                    }
                    return;
                }
            }
        }

        // Hook statistics (tests / debug): many render job threads run the hook at once, so the
        // shared counters are only touched in test builds (no cache-line traffic per draw otherwise).
        inline void Count(std::atomic<long>& c) {
#if SDK_TESTS
            c.fetch_add(1, std::memory_order_relaxed);
#else
            (void)c;
#endif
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
            if (InFlight::g_unloading.load()) return oDrawArray(desc, ctx, arr, n, view, layer, a7, a8);
            if (!g_active.load(std::memory_order_acquire) || !arr || n <= 0 || n > 4096 ||
                g_snapN.load(std::memory_order_relaxed) == 0)
                return oDrawArray(desc, ctx, arr, n, view, layer, a7, a8);
            const uint32_t mode = LayerMode(layer);
            if (mode != kModeCsgoForward) return oDrawArray(desc, ctx, arr, n, view, layer, a7, a8);   // depth / shadow / ...: not ours
            Count(g_calls);
            int np = g_passN.load(std::memory_order_acquire);
            int no = g_ovN.load(std::memory_order_acquire);
            if (np < 0 || np > kMaxPass || no < 0 || no > kMaxPass || (np == 0 && no == 0))
                return oDrawArray(desc, ctx, arr, n, view, layer, a7, a8);
            uintptr_t mat[kMaxPass][2], omat[kMaxPass][2]; uint32_t col[kMaxPass][2], ocol[kMaxPass][2];
            bool xqz = np > 0 && g_xqz.load(std::memory_order_relaxed);
            bool oxqz = no > 0 && g_ovXqz.load(std::memory_order_relaxed);
            for (int p = 0; p < np; ++p)
                for (int z = 0; z < 2; ++z) {
                    mat[p][z] = g_passMat[p][z].load(std::memory_order_relaxed);
                    col[p][z] = g_passCol[p][z].load(std::memory_order_relaxed);
                    if (!mat[p][z] && (z == 0 || xqz)) return oDrawArray(desc, ctx, arr, n, view, layer, a7, a8);
                }
            for (int p = 0; p < no; ++p)
                for (int z = 0; z < 2; ++z) {
                    omat[p][z] = g_ovMat[p][z].load(std::memory_order_relaxed);
                    ocol[p][z] = g_ovCol[p][z].load(std::memory_order_relaxed);
                    if (!omat[p][z] && (z == 0 || oxqz)) return oDrawArray(desc, ctx, arr, n, view, layer, a7, a8);
                }

            int start = 0;
            for (int i = 0; i < n; ++i) {
                uint8_t* e = arr + (size_t)i * kStride;
                if (!g_ownerOk.load(std::memory_order_relaxed) && g_probeLeft.load(std::memory_order_relaxed) > 0 &&
                    g_probeBudget.fetch_sub(1, std::memory_order_relaxed) > 0) Probe(e);
                int kind = Classify(e);
                if (!kind) continue;
                if (!g_ownerOk.load(std::memory_order_relaxed)) g_ownerOk.store(true, std::memory_order_relaxed);
                if (!ColorVerified(e)) continue;
#if SDK_TESTS
                NoteSeen(g_layerSeen, g_layerN, (uintptr_t)layer, mode);
                NoteSeen(g_viewSeen, nullptr, (uintptr_t)view);
#endif
                if (i > start) oDrawArray(desc, ctx, arr + (size_t)start * kStride, i - start, view, layer, a7, a8);
                if (xqz) {
                    for (int p = 0; p < np; ++p) DrawWith(desc, ctx, e, view, layer, a7, a8, mat[p][1], col[p][1]);
                    Count(g_xqzDraws);
                }
                if (oxqz) {
                    for (int p = 0; p < no; ++p) DrawWith(desc, ctx, e, view, layer, a7, a8, omat[p][1], ocol[p][1]);
                    Count(g_ovXqzDraws);
                }
                if (np > 0) for (int p = 0; p < np; ++p) DrawWith(desc, ctx, e, view, layer, a7, a8, mat[p][0], col[p][0]);
                else {   // chams off, overlay on: the model as the game draws it, the overlay over it
                    oDrawArray(desc, ctx, e, 1, view, layer, a7, a8);
                    Count(g_origDraws);
                }
                if (no > 0) {
                    for (int p = 0; p < no; ++p) DrawWith(desc, ctx, e, view, layer, a7, a8, omat[p][0], ocol[p][0]);
                    Count(g_ovDraws);
                }
                Count(kind == 1 ? g_enemyDraws : g_teamDraws);
                start = i + 1;
            }
            if (start < n) oDrawArray(desc, ctx, arr + (size_t)start * kStride, n - start, view, layer, a7, a8);
        }

        // ---- materials ----
        // Every material paints the entry's colour as vertex colour; the XQZ copies draw
        // without the depth test (through walls). The animated ones scroll / pan their textures
        // on the GPU (shader time), at speeds written into the material: a new speed / scale /
        // rim width means a new material (Remake). Research: .dev-notes/chams_materials.md.
        inline const char* kHeader =
            "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n";
#define CHAMS_TEX(p) "resource:\"" p "\""
#define CHAMS_WHITE  CHAMS_TEX("materials/default/default_mask_tga_fde710a5.vtex")
        inline const char* kBase[3] = {
            // Flat: unlit, one colour
            "  shader = \"csgo_unlitgeneric.vfx\"\n"
            "  F_PAINT_VERTEX_COLORS = 1\n  F_TRANSLUCENT = 1\n  F_BLEND_MODE = 1\n"
            "  g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
            "  TextureAmbientOcclusion = " CHAMS_WHITE "\n"
            "  g_tAmbientOcclusion = " CHAMS_WHITE "\n"
            "  g_tColor = " CHAMS_WHITE "\n"
            "  g_tNormal = " CHAMS_WHITE "\n"
            "  g_tTintMask = " CHAMS_WHITE "\n",
            // Shaded: lit by the scene (shape and shadows visible), coloured
            "  shader = \"csgo_complex.vfx\"\n"
            "  F_PAINT_VERTEX_COLORS = 1\n  F_TRANSLUCENT = 1\n"
            "  g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
            "  g_flMetalness = 0.000\n  g_flRoughness = 0.6\n"
            "  TextureRoughness = [0.6, 0.6, 0.6, 0.0]\n"
            "  g_tColor = " CHAMS_WHITE "\n"
            "  g_tNormal = " CHAMS_WHITE "\n"
            "  g_tAmbientOcclusion = " CHAMS_WHITE "\n"
            "  g_tTintMask = " CHAMS_WHITE "\n",
            // Glow: self-illuminated, bright
            "  shader = \"csgo_complex.vfx\"\n"
            "  F_SELF_ILLUM = 1\n  F_PAINT_VERTEX_COLORS = 1\n  F_TRANSLUCENT = 1\n"
            "  g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
            "  g_flSelfIllumScale = [3.0, 3.0, 3.0, 3.0]\n  g_flSelfIllumBrightness = [3.0, 3.0, 3.0, 3.0]\n"
            "  g_vSelfIllumTint = [10.0, 10.0, 10.0, 10.0]\n"
            "  g_tColor = " CHAMS_WHITE "\n"
            "  g_tNormal = " CHAMS_WHITE "\n"
            "  g_tAmbientOcclusion = " CHAMS_WHITE "\n"
            "  g_tSelfIllumMask = " CHAMS_WHITE "\n",
        };
        // csgo_effects, additive: colour = g_tColor (scrolled) * vertex colour * boost, opacity =
        // alpha * the three masks (each panned) * fresnel. %s colour, %s mask 1, then the numbers.
        inline const char* kFx =
            "  shader = \"csgo_effects.vfx\"\n"
            "  F_ADDITIVE_BLEND = 1\n  F_PAINT_VERTEX_COLORS = 1\n"
            "  g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
            "  g_flColorBoost = %.3f\n  g_flOpacityScale = 1.0\n"
            "  g_tColor = %s\n"
            "  g_vTexCoordScrollSpeed = [%.4f, %.4f]\n"
            "  g_vTexCoordScale = [%.3f, %.3f]\n"
            "  g_vTexCoordXform0 = [%.3f, 0.0, 0.0, 0.0]\n  g_vTexCoordXform1 = [0.0, %.3f, 0.0, 0.0]\n"
            "  g_tMask1 = %s\n  g_vMask1Scale = [%.3f, %.3f]\n  g_vMask1PanSpeed = [%.4f, %.4f]\n"
            "  g_tMask2 = " CHAMS_WHITE "\n  g_vMask2Scale = [1.0, 1.0]\n  g_vMask2PanSpeed = [0.0, 0.0]\n"
            "  g_tMask3 = " CHAMS_WHITE "\n  g_vMask3Scale = [1.0, 1.0]\n  g_vMask3PanSpeed = [0.0, 0.0]\n"
            "  g_flFresnelExponent = %.3f\n  g_flFresnelFalloff = 1.0\n  g_flFresnelMin = %.3f\n  g_flFresnelMax = %.3f\n"
            "  g_flFadeDistance = 1.0\n  g_flFadeFalloff = 1.0\n  g_flFadeMin = 1.0\n  g_flFadeMax = 1.0\n"
            "  g_tTintMask = " CHAMS_WHITE "\n";
        // Crystal: polished, see-through (the colour's alpha), reflects the scene's cubemaps
        inline const char* kCrystal =
            "  shader = \"csgo_complex.vfx\"\n"
            "  F_PAINT_VERTEX_COLORS = 1\n  F_TRANSLUCENT = 1\n"
            "  g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
            "  g_flMetalness = 0.6\n  g_flRoughness = 0.05\n"
            "  TextureRoughness = [0.05, 0.05, 0.05, 0.0]\n"
            "  g_tColor = " CHAMS_WHITE "\n"
            "  g_tNormal = " CHAMS_WHITE "\n"
            "  g_tAmbientOcclusion = " CHAMS_WHITE "\n"
            "  g_tTintMask = " CHAMS_WHITE "\n";
#undef CHAMS_WHITE
#undef CHAMS_TEX
        inline const char* kXqz = "  F_DISABLE_Z_BUFFERING = 1\n  F_IGNOREZ = 1\n  F_DISABLE_Z_WRITE = 1\n";

        // the texture in use for a role ("resource:\"<path>\""), or nullptr once none is left
        inline const char* RolePath(int r) {
            int i = g_roleIdx[r];
            return i >= 0 && i < kMaxCand ? kTexCand[r][i] : nullptr;
        }
        inline void RoleRes(int r, char* out, size_t n) {
            const char* p = RolePath(r);
            sprintf_s(out, n, "resource:\"%s\"", p ? p : kTexCand[TWhite][0]);
        }

        // The settings written into a material, rounded (speed / scale to 0.05, rim width to 0.1):
        // equal keys = the same material. 0 for the ones with nothing baked.
        inline int BakedKey(int m, const Config& c) {
            auto q = [](float v, float step) { return (int)(v / step + 0.5f); };
            switch (m) {
            case MNebula: case MStars: case MCaustic: return 1 + q(c.chams_anim_speed, 0.05f) * 1000 + q(c.chams_anim_scale, 0.05f);
            case MRim: return 1 + q(c.chams_rim_width, 0.1f);
            case MOvNebula: case MOvStars: case MOvCaustic: return 1 + q(c.chams_ov_speed, 0.05f);
            default: return 0;
            }
        }

        // The KV3 lines of material m (before the numbers are filled in): which textures we set
        inline const char* MatTemplate(int m) {
            switch (m) {
            case MFlat: case MShaded: case MGlow: return kBase[m];
            case MCrystal: return kCrystal;
            default: return kFx;
            }
        }
        // The texture role of parameter `name` of material m if we set it, else -1 (a binding
        // the shader added with its own default: not ours to check or blame)
        inline int ParamRole(int m, const char* name) {
            char key[64]; sprintf_s(key, "  %s = ", name);
            const char* t = MatTemplate(m);
            const char* f = strstr(t, key);
            while (f && f != t && f[-1] != '\n') f = strstr(f + 1, key);
            if (!f) return -1;
            if (!strcmp(name, "g_tColor")) return kMatTex[m].col;
            if (!strcmp(name, "g_tMask1")) return kMatTex[m].mask;
            return kMatTex[m].other;
        }
        // Every texture line we set other than g_tColor / g_tMask1 points at role r's texture
        inline void OtherTex(char* body, size_t n, int r) {
            char res[160], out[3072]; size_t o = 0;
            RoleRes(r, res, sizeof(res));
            for (const char* p = body; *p; ) {
                const char* eol = strchr(p, '\n');
                size_t len = eol ? (size_t)(eol - p) + 1 : strlen(p);
                const char* eq = strstr(p, " = resource:");
                bool mine = eq && eq < p + len && strncmp(p, "  g_tColor ", 11) && strncmp(p, "  g_tMask1 ", 11);
                size_t keep = mine ? (size_t)(eq - p) + 3 : len;
                if (o + keep + strlen(res) + 2 >= sizeof(out)) break;
                memcpy(out + o, p, keep); o += keep;
                if (mine) { memcpy(out + o, res, strlen(res)); o += strlen(res); out[o++] = '\n'; }
                p += len;
            }
            out[o] = 0;
            strcpy_s(body, n, out);
        }

        // KV3 text of material m from its key's settings and its roles' textures
        inline void BuildText(int m, int z, const Config& c, char* out, size_t outN) {
            char body[3072], tc[160], tm[160], tw[160];
            RoleRes(kMatTex[m].col, tc, sizeof(tc));
            RoleRes(kMatTex[m].mask, tm, sizeof(tm));
            RoleRes(TWhite, tw, sizeof(tw));
            bool ov = m >= MOvGlow;
            float sp = (int)((ov ? c.chams_ov_speed : c.chams_anim_speed) / 0.05f + 0.5f) * 0.05f;
            float sc = ov ? 1.f : (int)(c.chams_anim_scale / 0.05f + 0.5f) * 0.05f;
            float rw = (int)(c.chams_rim_width / 0.1f + 0.5f) * 0.1f;
            switch (m) {
            case MFlat: case MShaded: case MGlow: strcpy_s(body, kBase[m]); break;
            case MNebula: case MOvNebula:   // fractal noise drifting one way, cellular noise mask the other: slow swirling clouds
                sprintf_s(body, kFx, 2.5, tc, 0.03 * sp, 0.05 * sp, 1.5 * sc, 1.5 * sc, 1.5 * sc, 1.5 * sc,
                          tm, 0.8 * sc, 0.8 * sc, -0.04 * sp, 0.02 * sp, 0.001, 1.0, 1.0);
                break;
            case MStars: case MOvStars:     // fine grain masked by the same grain panning across it: sparse twinkling points
                sprintf_s(body, kFx, 6.0, tc, 0.01 * sp, -0.015 * sp, 4.0 * sc, 4.0 * sc, 4.0 * sc, 4.0 * sc,
                          tm, 3.1 * sc, 3.1 * sc, 0.12 * sp, 0.09 * sp, 0.001, 1.0, 1.0);
                break;
            case MCaustic: case MOvCaustic: // caustic lines scrolling up, a noise mask panning sideways
                sprintf_s(body, kFx, 3.0, tc, 0.0, 0.15 * sp, 2.0 * sc, 2.0 * sc, 2.0 * sc, 2.0 * sc,
                          tm, 1.0 * sc, 1.0 * sc, 0.06 * sp, 0.0, 0.001, 1.0, 1.0);
                break;
            case MRim:      // fresnel: bright at the silhouette (min 1), nothing facing us (max 0)
                sprintf_s(body, kFx, 2.0, tw, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, tw, 1.0, 1.0, 0.0, 0.0, (double)rw, 1.0, 0.0);
                break;
            case MCrystal: strcpy_s(body, kCrystal); break;
            case MOvGlow:   // soft glow: the whole body faintly (max 0.2), strong towards the silhouette
                sprintf_s(body, kFx, 1.6, tw, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, tw, 1.0, 1.0, 0.0, 0.0, 1.2, 1.0, 0.2);
                break;
            case MOvRim:    // narrow bright outline
                sprintf_s(body, kFx, 2.5, tw, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, tw, 1.0, 1.0, 0.0, 0.0, 3.0, 1.0, 0.0);
                break;
            case MTest: case MTestFb: case MTestM:   // a glow with a texture that does not exist: must be found missing, never drawn
                sprintf_s(body, kFx, 1.6, tc, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, tw, 1.0, 1.0, 0.0, 0.0, 1.2, 1.0, 0.2);
                break;
            default: body[0] = 0;
            }
            if (kMatTex[m].other != TWhite) OtherTex(body, sizeof(body), kMatTex[m].other);
            sprintf_s(out, outN, "%s{\n%s%s}\n", kHeader, body, z ? kXqz : "");
        }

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

        // ---- texture check (layout above, verified by VerifyTexCheck) ----
        inline void ReadStr(uintptr_t p, char* out, size_t n) {
            out[0] = 0;
            if (!p) return;
            for (size_t k = 0; k + 1 < n; ++k) { out[k] = Read<char>(p + k); out[k + 1] = 0; if (!out[k]) break; }
        }
        // The binding of parameter `name` of a material, or 0
        inline uintptr_t ParamTex(uintptr_t mat, const char* name) {
            int cnt = Read<int>(mat + kParamCount);
            uintptr_t arr = Read<uintptr_t>(mat + kParamArr);
            if (cnt <= 0 || cnt > 512 || !arr) return 0;
            for (int i = 0; i < cnt; ++i) {
                char nm[48]; ReadStr(Read<uintptr_t>(arr + i * kParamSize + kParamName), nm, sizeof(nm));
                if (!strcmp(nm, name)) return Read<uintptr_t>(arr + i * kParamSize + kParamTex);
            }
            return 0;
        }
        // The textures we set in material m (ParamRole): 1 all loaded, 0 one still loading, -1
        // one missing (the error binding), -2 not the layout VerifyTexCheck saw (fail closed).
        // `bad` = the first of ours not loaded. Bindings the shader added itself are only
        // checked for the layout.
        inline int TexState(int m, uintptr_t mat, char* bad, size_t badN) {
            bad[0] = 0;
            int cnt = Read<int>(mat + kParamCount);
            uintptr_t arr = Read<uintptr_t>(mat + kParamArr);
            if (!mat || cnt <= 0 || cnt > 512 || !arr) return -2;
            int res = 1, ours = 0;
            for (int i = 0; i < cnt; ++i) {
                uintptr_t e = arr + i * kParamSize;
                uintptr_t bd = Read<uintptr_t>(e + kParamTex);
                if (!bd) continue;
                char nm[48]; ReadStr(Read<uintptr_t>(e + kParamName), nm, sizeof(nm));
                if (strncmp(nm, "g_t", 3) && strncmp(nm, "Texture", 7)) return -2;   // a binding where we know none
                if (Read<uint16_t>(bd + kBindType) != g_texType) return -2;
                if (ParamRole(m, nm) < 0) continue;
                uint16_t fl = Read<uint16_t>(bd + kBindFlags);
                uintptr_t data = Read<uintptr_t>(bd + kBindData);
                ++ours;
                if ((fl & kBindError) || ((fl & kBindLoaded) && !data)) { strcpy_s(bad, badN, nm); return -1; }
                if (!(fl & kBindLoaded) && res == 1) { res = 0; strcpy_s(bad, badN, nm); }
            }
            return ours ? res : -2;
        }

        // Both copies of material m from the config's baked settings (not published), counted in
        // g_pairsMade (a pair that fails halfway too: its first copy cannot be released). One
        // log line on failure.
        inline unsigned g_tag = 0;
        inline int g_serial = 0;
        inline bool MakePair(int m, const Config& c, Pair& out) {
            int serial = g_serial++;
            out = {};
            out.key = BakedKey(m, c);
            for (int r = 0; r < TexRoleCount; ++r) out.idx[r] = (int8_t)g_roleIdx[r];
            g_pairsMade.fetch_add(1);
            --g_makeBudget;
            for (int z = 0; z < 2; ++z) {
                char name[112], text[4096], err[192];
                sprintf_s(name, "materials/dev/molly_chams_%s_%s_%06x_%d.vmat", kMatTag[m], z ? "xqz" : "vis", g_tag, serial);
                BuildText(m, z, c, text, sizeof(text));
                out.mat[z] = CreateOne(name, text, &out.bind[z], err, sizeof(err));
                if (!out.mat[z]) { Log::Warn("[chams] material %s: %s", name, err); return false; }
            }
            return true;
        }
        // The materials behind a pair's handles (a reload may move them): false if one is gone
        inline bool Refresh(Pair& p) {
            uintptr_t q[2];
            for (int z = 0; z < 2; ++z) {
                q[z] = p.bind[z] ? Read<uintptr_t>((uintptr_t)p.bind[z]) : 0;
                if (!q[z] || !In(g_matImg, Read<uintptr_t>(q[z]))) return false;
            }
            p.mat[0] = q[0]; p.mat[1] = q[1];
            return true;
        }
        // worst texture state of both copies
        inline int PairTex(int m, const Pair& pr, char* bad, size_t badN) {
            int ts = 1;
            for (int z = 0; z < 2 && ts >= 0; ++z) {
                char b[48]; int t = TexState(m, pr.mat[z], b, sizeof(b));
                if (t < ts) { ts = t; strcpy_s(bad, badN, b); }
            }
            return ts;
        }

        // The hook's published passes: a material that moved is swapped in place, one that is
        // gone takes its pass list away (the next Frame publishes again)
        inline void Republish(uintptr_t from, uintptr_t to) {
            if (!from || from == to) return;
            for (auto* tab : { &g_passMat, &g_ovMat }) {
                std::atomic<int>& n = tab == &g_passMat ? g_passN : g_ovN;
                for (int p = 0; p < kMaxPass; ++p)
                    for (int z = 0; z < 2; ++z) {
                        uintptr_t cur = from;
                        if ((*tab)[p][z].load(std::memory_order_relaxed) != from) continue;
                        if (!to) n.store(0, std::memory_order_release);
                        else (*tab)[p][z].compare_exchange_strong(cur, to);
                    }
            }
        }

        // Once per injection: a material whose texture loads and one whose texture does not
        // exist must show the layout above (the loaded / error flags, the same resource type).
        // The loaded one may need a moment to become resident: re-read each frame, made again
        // every kTexProbeRemake, for kTexProbeWait. Not as expected: no texture can be checked,
        // so every textured material stays off.
        enum { TcNone = 0, TcWait, TcOk, TcFailed };
        inline int       g_tcState = TcNone;
        inline Pair      g_tcProbe = {};     // [0] loaded probe, [1] missing probe
        inline double    g_tcT0 = 0.0, g_tcMadeT = 0.0;
        inline int       g_tcMakes = 0;
        inline bool MakeProbe(int k) {
            char tw[160], body[3072], text[4096], err[192], name[112];
            RoleRes(TWhite, tw, sizeof(tw));
            const char* miss = "resource:\"materials/dev/molly_chams_texprobe_missing.vtex\"";
            sprintf_s(body, kFx, 1.0, k ? miss : tw, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, tw, 1.0, 1.0, 0.0, 0.0, 1.0, 1.0, 1.0);
            sprintf_s(text, "%s{\n%s}\n", kHeader, body);
            sprintf_s(name, "materials/dev/molly_chams_texprobe_%s_%06x_%d.vmat", k ? "missing" : "ok", g_tag, g_tcMakes++);
            g_tcProbe.mat[k] = CreateOne(name, text, &g_tcProbe.bind[k], err, sizeof(err));
            if (!g_tcProbe.mat[k]) { Log::Warn("[chams] texture probe %s: %s: textured styles / overlays off", name, err); g_tcState = TcFailed; return false; }
            return true;
        }
        inline void VerifyTexCheck(double now) {
            g_tcState = TcWait; g_tcT0 = g_tcMadeT = now;
            for (int k = 0; k < 2; ++k) if (!MakeProbe(k)) return;
        }
        inline void TexCheckStep(double now) {
            if (g_tcState != TcWait) return;
            if (!Refresh(g_tcProbe)) { Log::Warn("[chams] texture probe no longer valid: textured styles / overlays off"); g_tcState = TcFailed; return; }
            const uintptr_t* pm = g_tcProbe.mat;
            char sh[48]; uintptr_t arr = Read<uintptr_t>(pm[0] + kParamArr);
            ReadStr(Read<uintptr_t>(arr + kParamName), sh, sizeof(sh));
            char shv[48]; ReadStr(Read<uintptr_t>(arr + kParamStr), shv, sizeof(shv));
            uintptr_t okB = ParamTex(pm[0], "g_tColor"), msB = ParamTex(pm[1], "g_tColor");
            uint16_t okF = Read<uint16_t>(okB + kBindFlags), msF = Read<uint16_t>(msB + kBindFlags);
            uint16_t okT = Read<uint16_t>(okB + kBindType), msT = Read<uint16_t>(msB + kBindType);
            uintptr_t okD = Read<uintptr_t>(okB + kBindData), msD = Read<uintptr_t>(msB + kBindData);
            bool layout = !strcmp(sh, "shader") && !strcmp(shv, "csgo_effects.vfx") && okB && msB && okB != msB;
            bool loaded = (okF & kBindLoaded) && !(okF & kBindError) && okD;
            bool missErr = (msF & kBindError) && !msD;
            if (layout && loaded && missErr && okT && okT == msT) {
                g_texType = okT;
                g_texCheck = true;
                g_tcState = TcOk;
                Log::Ok("[chams] texture check verified after %.1f s: loaded binding flags 0x%X, missing (error texture) 0x%X, type %u",
                        now - g_tcT0, okF, msF, okT);
                return;
            }
            if (layout && now - g_tcT0 < kTexProbeWait) {   // not resident yet: wait, now and then a new loaded probe
                if ((okF & kBindError) && now - g_tcMadeT >= kTexProbeRemake) { g_tcMadeT = now; MakeProbe(0); }
                return;
            }
            Log::Warn("[chams] texture bindings not as expected after %.1f s (param0 \"%s\" = \"%s\", loaded %p flags 0x%X type %u, missing %p flags 0x%X type %u): textured styles / overlays off",
                      now - g_tcT0, sh, shv, (void*)okB, okF, okT, (void*)msB, msF, msT);
            g_tcState = TcFailed;
        }

        inline double Now() {
            LARGE_INTEGER t; QueryPerformanceCounter(&t);
            return g_qpf.QuadPart ? (double)(t.QuadPart - g_qp0.QuadPart) / (double)g_qpf.QuadPart : 0.0;
        }

        inline void Hsv(float h, float s, float v, float out[3]) {
            h -= floorf(h); h *= 6.f;
            int i = (int)h; float f = h - i;
            float p = v * (1.f - s), q = v * (1.f - s * f), t = v * (1.f - s * (1.f - f));
            float r[6][3] = { { v, t, p }, { q, v, p }, { p, v, t }, { p, q, v }, { t, p, v }, { v, p, q } };
            for (int k = 0; k < 3; ++k) out[k] = r[i % 6][k];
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
        // the other loops over the same array (rbx): add rbx, 0x70 and the scene object at +0x18
        static const uint8_t kStepB[]  = { 0x48, 0x83, 0xC3, 0x70 };   // add rbx, 0x70
        static const uint8_t kObjA[]   = { 0x48, 0x8B, 0x43, 0x18 };   // mov rax, [rbx+0x18]
        static const uint8_t kObjC[]   = { 0x48, 0x8B, 0x4B, 0x18 };   // mov rcx, [rbx+0x18]
        bool objOk = kObj == 0x18 && BodyHas(fn, 0x600, kStepB, sizeof(kStepB)) &&
                     BodyHas(fn, 0x600, kObjA, sizeof(kObjA)) && BodyHas(fn, 0x600, kObjC, sizeof(kObjC));
        if (!fn || cnt != 1 || !vt || slot != fn || !objOk ||
            !BodyHas(fn, 0x600, kStep, sizeof(kStep)) || !BodyHas(fn, 0x600, kReadMat, sizeof(kReadMat))) {
            Log::Warn("[chams] scene draw not verified (sig=%p x%d, vtable=%p slot1=%p, object read %d): chams off", (void*)fn, cnt, (void*)vt, (void*)slot, (int)objOk);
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

    // Render thread (Present), once, the first time chams or the overlay are switched on: the
    // clock and the texture check's probes. The materials are made by Pump once the check
    // settled (normally this frame).
    inline void CreateMaterials() {
        using namespace detail;
        g_matTried = true;
        g_tag = (unsigned)(GetTickCount64() & 0xFFFFFF);   // a new name per injection
        QueryPerformanceFrequency(&g_qpf); QueryPerformanceCounter(&g_qp0);
        VerifyTexCheck(Now());
    }

    namespace detail {
        // Material m can be drawn now (test hook g_testNoFlat: Flat counts as unavailable)
        inline bool Usable(int m) {
#if SDK_TESTS
            if (m == MFlat && g_testNoFlat.load()) return false;
#endif
            return g_mState[m] == MReady;
        }
        inline bool DefReady(const StyleDef* d) {
            if (!d) return false;
            for (int p = 0; p < d->n; ++p) if (!Usable(d->p[p].mat)) return false;
            return true;
        }
        // m stops being drawable: out of the hook's passes now, not at the next publish
        inline void Unpublish(int m) { for (int z = 0; z < 2; ++z) Republish(g_live[m].mat[z], 0); }
        inline void Fail(int m, const char* why) {
            if (g_mState[m] != MFailed) Log::Warn("[chams] material %s unavailable: %s", kMatTag[m], why);
            Unpublish(m);
            g_mState[m] = MFailed;
            g_remOn[m] = false;
        }
        // A texture we set in material m is missing (logged with its path): its own role's next
        // candidate is tried (the material is made again), or, none left, only this material is
        // unavailable (the role keeps its last candidate for the others).
        inline void Missing(int m, const char* param, bool loading) {
            int role = ParamRole(m, param);
            if (role < 0) { Fail(m, "a texture binding not ours reported missing"); return; }   // TexState reports only ours
            int used = g_live[m].idx[role];
            const char* path = used >= 0 && used < kMaxCand ? kTexCand[role][used] : nullptr;
            if (g_roleIdx[role] == used) {   // first to see it: log, count, next candidate if any
                g_texMissing.fetch_add(1);
                Log::Warn("[chams] texture missing%s: %s (%s of %s, %s): never drawn", loading ? " (still not loaded)" : "",
                          path ? path : "?", param, kMatTag[m], kRoleName[role]);
                if (used + 1 < kMaxCand && kTexCand[role][used + 1]) {
                    ++g_roleIdx[role];
                    Log::Info("[chams] %s texture: trying fallback %s", kRoleName[role], RolePath(role));
                }
            }
            Unpublish(m);
            if (g_roleIdx[role] != used) { g_mState[m] = MNotMade; g_remOn[m] = false; }
            else Fail(m, "no texture of its role loads");
        }

        // Each frame (Present): settle the texture check, make what is not made yet (at most
        // g_makeBudget pairs), check the textures of what is (every kTexRecheck once ready),
        // publish which styles / overlays can draw.
        inline bool g_summary = false;
        inline void Pump(double now, int wantTest) {
            const Config& c = g_cfg;
            TexCheckStep(now);
            if (g_tcState == TcWait) return;   // nothing made until the texture check settled (normally the first frame)
            for (int m = 0; m < MatCount; ++m) {
                if (m >= MTest && m - MTest + 1 != wantTest) continue;
                int& st = g_mState[m];
                if (st == MFailed) continue;
                if (st != MNotMade) {   // the material behind each handle (a reload may move it): republished at once
                    uintptr_t old[2] = { g_live[m].mat[0], g_live[m].mat[1] };
                    if (!Refresh(g_live[m])) { Fail(m, "no longer valid"); continue; }
                    for (int z = 0; z < 2; ++z) Republish(old[z], g_live[m].mat[z]);
                }
                if (st == MNotMade) {
                    if (Textured(m) && !g_texCheck) { Fail(m, "its textures cannot be checked"); continue; }
                    if (g_makeBudget <= 0) continue;   // next frame
                    if (++g_mTries[m] > kMaxTries) { Fail(m, "made too often"); continue; }
                    Pair np;
                    if (!MakePair(m, c, np)) { Fail(m, "material did not make"); continue; }
                    g_live[m] = np; g_pendKey[m] = np.key; g_remOn[m] = false;
                    st = MPending; g_mPendT[m] = now; g_mCheckT[m] = -1e9;
                }
                if (!g_texCheck) { st = MReady; continue; }   // white only (textured ones failed above)
                if (st == MReady && now - g_mCheckT[m] < kTexRecheck) continue;
                g_mCheckT[m] = now;
                char bad[48] = {};
                int ts = PairTex(m, g_live[m], bad, sizeof(bad));
                if (ts == 1) st = MReady;
                else if (ts == 0) {
                    if (st == MReady) { st = MPending; g_mPendT[m] = now; Unpublish(m); }
                    else if (now - g_mPendT[m] > kTexWait) Missing(m, bad, true);
                }
                else if (ts == -1) Missing(m, bad, false);
                else Fail(m, "its texture bindings are not as expected");
            }
            int styles = 0, ovs = 0, made = 0, wait = 0;
            for (int s = 0; s < StyleCount; ++s) styles += (g_styleOk[s] = DefReady(&kStyles[s])) ? 1 : 0;
            for (int o = 0; o < OverlayCount; ++o) ovs += (g_ovOk[o] = DefReady(&kOverlays[o])) ? 1 : 0;
            for (int m = 0; m < MTest; ++m) { made += g_mState[m] == MReady; wait += g_mState[m] == MNotMade || g_mState[m] == MPending; }
            g_matOk = styles || ovs ? 1 : wait ? 0 : -1;   // per style / overlay: one material failing takes only its own away

            if (!g_summary && !wait) {   // once everything settled: one line
                g_summary = true;
                for (int s = 0; s < StyleCount; ++s) if (!g_styleOk[s]) Log::Warn("[chams] style %s unavailable (a material did not make or a texture is missing)", kStyleNames[s]);
                for (int o = 0; o < OverlayCount; ++o) if (!g_ovOk[o]) Log::Warn("[chams] overlay %s unavailable (a material did not make or a texture is missing)", kOverlayNames[o]);
                if (g_matOk == -1) Log::Warn("[chams] no style or overlay material made: chams off");
                Log::Ok("[chams] %d/%d materials ready (visible + through walls, textures checked: %s), %d/%d styles, %d/%d overlays available",
                        made, (int)MTest, g_texCheck ? "yes" : "no", styles, StyleCount, ovs, OverlayCount);
            }
        }

        // A baked setting of a drawn material changed: made again once it stays put (kSettle),
        // as a pending pair that replaces the drawn one once its textures loaded (kTexWait; until
        // then the old one draws and keeps its key). Not loaded in time / missing: dropped, that
        // key not tried again. Every pair made counts toward kMaxRemade (none can be released).
        inline bool g_capLogged = false;
        inline void RemakeStep(const StyleDef* sd, const StyleDef* od, double now) {
            const Config& c = g_cfg;
            int pending = 0;
            for (int m = 0; m < MatCount; ++m) {   // pending pairs
                if (!g_remOn[m]) continue;
                Pair& r = g_rem[m];
                // the drawn pair is being made again anyway / the setting went back to the drawn one
                if (g_mState[m] != MReady || BakedKey(m, c) == g_live[m].key) { g_remOn[m] = false; continue; }
                char bad[48] = {};
                int ts = !Refresh(r) ? -2 : g_texCheck ? PairTex(m, r, bad, sizeof(bad)) : 1;
#if SDK_TESTS
                if (ts == 1 && g_testSlow.load() && now - g_remT[m] < kTestSlowT) ts = 0;
#endif
                if (ts == 1) {
                    g_live[m] = r; g_remOn[m] = false; g_mCheckT[m] = now;   // published by Frame below
                    g_remakeLive.fetch_add(1);
                } else if (ts == 0 && now - g_remT[m] <= kTexWait) ++pending;
                else {
                    Log::Warn("[chams] material %s made again but texture %s %s: kept the old one", kMatTag[m], bad[0] ? bad : "?",
                              ts == 0 ? "still not loaded" : ts == -1 ? "missing" : "not as expected");
                    g_remBad[m] = r.key; g_remOn[m] = false;
                }
            }
            for (const StyleDef* d : { sd, od }) {
                if (!d) continue;
                for (int p = 0; p < d->n; ++p) {
                    int m = d->p[p].mat, key = BakedKey(m, c);
                    if (g_mState[m] != MReady || key == g_live[m].key) { g_pendKey[m] = g_live[m].key; continue; }
                    if (key == g_remBad[m] || (g_remOn[m] && key == g_rem[m].key)) { g_pendKey[m] = key; g_pendT[m] = now; continue; }
                    if (key != g_pendKey[m]) { g_pendKey[m] = key; g_pendT[m] = now; continue; }
                    if (now - g_pendT[m] < kSettle || g_remOn[m]) continue;   // settling / one pending at a time (this key next)
                    if (g_remade.load() >= kMaxRemade) {
                        if (!g_capLogged) { Log::Warn("[chams] %d material remakes this injection: new speed / scale / rim width apply after a reinject", kMaxRemade); g_capLogged = true; }
                        continue;
                    }
                    if (g_makeBudget <= 0) continue;   // next frame
                    g_remade.fetch_add(1);
                    Pair np;
                    if (!MakePair(m, c, np)) { g_remBad[m] = key; continue; }   // keep the old one, don't retry this key
                    g_rem[m] = np; g_remOn[m] = true; g_remT[m] = now; ++pending;
                }
            }
            g_remakePending = pending;
        }

        // Live: every texture of the passes' materials loaded right now (tests: chams_textures_ok)
        inline bool PassesTexOk(const StyleDef* d) {
            if (!d) return true;
            for (int p = 0; p < d->n; ++p) {
                int m = d->p[p].mat;
                if (!Usable(m)) return false;
                char bad[48];
                if (g_texCheck && PairTex(m, g_live[m], bad, sizeof(bad)) != 1) return false;
            }
            return true;
        }
    }

    inline uint32_t Pack(const float c[4]) {
        auto b = [](float v) { return (uint32_t)((v < 0.f ? 0.f : v > 1.f ? 1.f : v) * 255.f + 0.5f); };
        return b(c[0]) | (b(c[1]) << 8) | (b(c[2]) << 16) | (b(c[3]) << 24);
    }

    // The colour of a pass with this role at time t; base = the visible or the hidden colour.
    // hiddenTint (the style's through-walls copy): the roles that do not follow `base` (secondary,
    // sparkles, rainbow, rim) are multiplied by it, so the hidden colour shows on every style
    // (a white hidden colour leaves them as they are).
    inline uint32_t RoleColor(int role, const float base[4], double t, const float* hiddenTint = nullptr) {
        const Config& c = g_cfg;
        float o[4] = { base[0], base[1], base[2], base[3] };
        double ph = t * c.chams_anim_speed, oph = t * c.chams_ov_speed;
        const float I = c.chams_ov_intensity;
        switch (role) {
        case RSec: for (int k = 0; k < 4; ++k) o[k] = c.chams_col_sec[k]; break;
        case RStar: o[0] = o[1] = o[2] = 1.f; break;
        case RPulse: {                       // speed = pulses per second; the primary colour at speed 0
            float w = c.chams_anim_speed > 0.f ? 0.5f + 0.5f * (float)sin(ph * 6.283185307) : 0.f;
            for (int k = 0; k < 4; ++k) o[k] = base[k] + (c.chams_col_sec[k] - base[k]) * w;
            break;
        }
        case RRainbow:                       // speed 1 = one trip round the colour wheel in 4 s
            detail::Hsv((float)fmod(ph * 0.25, 1.0), c.chams_rainbow_sat, c.chams_brightness, o);
            break;
        case RRimPulse: {
            float w = c.chams_anim_speed > 0.f ? 0.3f + 0.7f * (0.5f + 0.5f * (float)sin(ph * 6.283185307)) : 1.f;
            for (int k = 0; k < 3; ++k) o[k] = c.chams_col_sec[k] * w;
            o[3] = c.chams_col_sec[3];
            break;
        }
        case ROv: case ROv2: {
            const float* s = role == ROv ? c.chams_ov_col : c.chams_ov_col2;
            for (int k = 0; k < 3; ++k) o[k] = s[k] * I;
            o[3] = s[3];
            break;
        }
        case ROvPulse: {                     // brightness 15..100 %, speed = pulses per second; steady at 0
            float w = c.chams_ov_speed > 0.f ? 0.15f + 0.85f * (0.5f + 0.5f * (float)sin(oph * 6.283185307)) : 1.f;
            for (int k = 0; k < 3; ++k) o[k] = c.chams_ov_col[k] * I * w;
            o[3] = c.chams_ov_col[3];
            break;
        }
        case ROvRainbow:                     // speed 1 = one trip round the colour wheel in 4 s
            detail::Hsv((float)fmod(oph * 0.25, 1.0), 1.f, 1.f, o);
            for (int k = 0; k < 3; ++k) o[k] *= I;
            o[3] = c.chams_ov_col[3];
            break;
        default: break;
        }
        if (hiddenTint && (role == RSec || role == RStar || role == RRainbow || role == RRimPulse)) {
            for (int k = 0; k < 3; ++k) o[k] *= hiddenTint[k];
            o[3] = base[3];   // the hidden colour's alpha (RStar / RRainbow had it already)
        }
        return Pack(o);
    }

    // Present, after EntityCache::Update: the snapshot and settings the hook reads.
    inline void Frame(uintptr_t client_base, uintptr_t local_pawn) {
        using namespace detail;
        long total = g_enemyDraws.load() + g_teamDraws.load();
        g_drawsFrame = total - g_lastTotal;
        g_lastTotal = total;
        {   // layers / views the player draws came in since the last frame
            int nl = 0, nv = 0, no = 0;
            for (int i = 0; i < kLayerSlots; ++i) {
                uintptr_t l = g_layerSeen[i].load();
                bool on = l && g_layerN[i].load() > 0;
                nl += on;
                no += on && g_layerMode[i].load() != kModeCsgoForward;
                nv += g_viewSeen[i].load() != 0;
            }
#if SDK_TESTS
            static double s_layerLogT = -1e9;
            double t = Now();
            if ((nl != g_layers.load() || nv != g_views.load()) && nl && t - s_layerLogT > 5.0) {   // what the layers are (test builds)
                s_layerLogT = t;
                char line[512]; int o = 0;
                for (int i = 0; i < kLayerSlots && o < 440; ++i) {
                    uintptr_t l = g_layerSeen[i].load();
                    if (!l) continue;
                    o += sprintf_s(line + o, sizeof(line) - o, " [%p n=%ld mode %08X, now +30=%08X +48=%08X]", (void*)l, g_layerN[i].load(),
                                   g_layerMode[i].load(), Read<uint32_t>(l + kLayerMode), Read<uint32_t>(l + 0x48));
                }
                Log::Info("[chams] player draws last frame: %d layer(s), %d view(s):%s", nl, nv, o ? line : "");
            }
#endif
            g_layers = nl; g_views = nv; g_layersOther = no;
            for (int i = 0; i < kLayerSlots; ++i) { g_layerSeen[i] = 0; g_layerN[i] = 0; g_layerMode[i] = 0; g_viewSeen[i] = 0; }
        }

        const bool base = g_cfg.chams_enabled, ov = g_cfg.chams_ov_enabled;
        if (!g_ok || (!base && !ov)) { g_active = false; g_snapN = 0; g_entities = 0; g_texturesOk = 0; return; }
        if (!g_matTried) CreateMaterials();
        double now = Now();
        g_makeBudget = kMakesPerFrame;

        // fail closed: the owner handle never confirmed (bounded search), or the entry colour
        // not the layout we write (one log line each)
        static double s_last = 0.0;
        double dt = now - s_last; s_last = now;
        g_probeBudget.store(kProbePerFrame, std::memory_order_relaxed);
        if (!g_ownerOk.load() && !g_ownerFail.load() && g_snapN.load() > 0 && g_active.load() && dt > 0.0 && dt < 1.0) {
            g_probeTime += dt;
            if (g_probeTime > kProbeGiveUp) {
                g_ownerFail = true;
                Log::Warn("[chams] owner handle not found in %.0f s of drawing with players in the snapshot (scene object +0x%llX and the search around it): chams off",
                          g_probeTime, (unsigned long long)kOwner.load());
            }
        }
        static bool s_colLogged = false;
        if (g_colorOk.load() == -1 && !s_colLogged) {
            s_colLogged = true;
            Log::Warn("[chams] draw entry colour at +0x%llX not FF FF FF FF on players (%d of %d): layout changed, chams off",
                      (unsigned long long)kColor, g_colBad.load(), g_colBad.load() + g_colGood.load());
        } else if (g_colorOk.load() == 1 && !s_colLogged) {
            s_colLogged = true;
            Log::Ok("[chams] draw entry colour at +0x%llX verified on %d player draws", (unsigned long long)kColor, g_colGood.load());
        }
        if (g_ownerFail.load() || g_colorOk.load() == -1) { g_active = false; g_snapN = 0; g_passN = 0; g_ovN = 0; g_texturesOk = 0; return; }

#if SDK_TESTS
        int test = g_testMissing.load();
        test = test >= 1 && test <= kTestModes ? test : 0;
        static int s_testWas = 0;
        if (test && test != s_testWas) {   // each time it is set: found again
            const int ms[kTestModes] = { MTest, MTestFb, MTestM }, rs[kTestModes] = { TTest, TTestFb, TTest };
            int m = ms[test - 1];
            Unpublish(m);
            g_mState[m] = MNotMade; g_mTries[m] = 0; g_roleIdx[rs[test - 1]] = 0;
        }
        s_testWas = test;
#else
        const int test = 0;
#endif
        Pump(now, test);

        int st = g_cfg.chams_material;
        st = st < 0 ? 0 : st >= StyleCount ? StyleCount - 1 : st;
        int ot = g_cfg.chams_ov_type;
        ot = ot < 0 ? 0 : ot >= OverlayCount ? OverlayCount - 1 : ot;
        const StyleDef* sd = base ? &kStyles[st] : nullptr;
        const StyleDef* od = ov ? (test ? &kTestOverlay[test - 1] : &kOverlays[ot]) : nullptr;
        if (g_tcState != TcWait) RemakeStep(sd, od, now);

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
        g_xqz = g_cfg.chams_xqz;
        g_ovXqz = g_cfg.chams_ov_xqz;

        // the passes: materials first, then the count (the hook never sees a pass without one).
        // Only usable materials (every texture loaded) are published; the style and the overlay
        // each on their own (one unavailable: the other still draws).
        auto publish = [&](const StyleDef* d, std::atomic<uintptr_t> (*pm)[2], std::atomic<uint32_t> (*pc)[2],
                           std::atomic<int>& pn, const float* vis, const float* hid, const float* hidTint) {
            if (!DefReady(d)) { pn.store(0, std::memory_order_release); return 0; }
            for (int p = 0; p < d->n; ++p)
                for (int z = 0; z < 2; ++z) {
                    pm[p][z].store(g_live[d->p[p].mat].mat[z], std::memory_order_relaxed);
                    pc[p][z].store(RoleColor(d->p[p].role, z ? hid : vis, now, z ? hidTint : nullptr), std::memory_order_relaxed);
                }
            pn.store(d->n, std::memory_order_release);
            return d->n;
        };
        int np = publish(sd, g_passMat, g_passCol, g_passN, g_cfg.chams_col_vis, g_cfg.chams_col_xqz, g_cfg.chams_col_xqz);
        int no = publish(od, g_ovMat, g_ovCol, g_ovN, g_cfg.chams_ov_col, g_cfg.chams_ov_col, nullptr);
        g_passes = np;
        g_ovPasses = no;
#if SDK_TESTS
        // a full texture-binding walk: only for the test metric chams_textures_ok
        g_texturesOk = (np || no) && (!sd || np) && (!od || no) && PassesTexOk(sd) && PassesTexOk(od) ? 1 : 0;
#else
        g_texturesOk = (np || no) && (!sd || np) && (!od || no) ? 1 : 0;
#endif

        if (np) {
            uint32_t shown = 0; bool shownSet = false;
            for (int p = 0; p < sd->n; ++p) {
                int role = sd->p[p].role;
                bool anim = role == RPulse || role == RRainbow || role == RRimPulse;
                if (anim || (!shownSet && role == RPrim)) { shown = g_passCol[p][0].load(std::memory_order_relaxed); shownSet = true; }
            }
            if (g_colShown.exchange(shown) != shown) g_colChanges.fetch_add(1);
        }
        if (no) {
            uint32_t shown = g_ovCol[0][0].load(std::memory_order_relaxed);
            if (g_ovColShown.exchange(shown) != shown) g_ovColChanges.fetch_add(1);
        }
        g_active.store(np > 0 || no > 0, std::memory_order_release);
    }

    // Unload (render thread teardown): the hook passes everything through from now on.
    // The materials stay: they are the game's objects, referenced by nothing of ours once
    // the hook is out; dropping the handles is left to the resource system (see report).
    // Every injection makes up to MatCount pairs plus the two texture probes, one pair per
    // remake (at most kMaxRemade) and one per texture fallback tried.
    inline void Stop() { g_active = false; detail::g_snapN = 0; detail::g_passN = 0; detail::g_ovN = 0; }
}
