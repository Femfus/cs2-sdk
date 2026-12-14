#pragma once
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "../debug/Log.hpp"
#include "../debug/Profile.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../offsets/patterns.hpp"
#include "../interfaces/Schema.hpp"
#include "../math/Vector.hpp"
#include "../features/EntityList.hpp"
#include "Trace.hpp"

// Autowall: the damage a bullet from the local eye would do to a target through whatever
// is in the way, predicted with the game's own bullet code (client.dll build 2000951).
//
// CS2 has no CS:GO-style TraceToExit: FireBullet (client+0x888000, the server's is the same
// code) makes ONE physics query that collects every surface along the whole ray, then spends
// the damage on each record. Damage() calls exactly that chain:
//   InitTraceData(td)
//   InitFilter(filter, localPawn, 0x1C300B, 3, 0x0F)       (the bullet variant, not Trace.hpp's)
//     + the game's two tweaks: filter[+0x39] |= 2, *(u64*)(filter+0x10) |= 1 << 38
//   CreateTrace(td, &eye, &delta, filter, 4, 1)              delta = dir * vdata.m_flRange
//   PenetrateAll(td, m_nDamage, m_flPenetration, m_flRangeModifier, 4, localTeam, null)
//     (HandleBulletPenetration per record: material, thickness, range falloff)
//   for each non-solid record (flags & 1 == 0): GetTraceInfo -> hit entity; stop at the target,
//     its record's damage (+8) is what the server deals before hitgroup / armor scaling
//   TraceData destructor (frees what the query put on the heap; always runs)
// then the hitgroup and armor scaling of the server's damage code (client copy +0x89DB10):
//   head x m_flHeadshotMultiplier x mp_damage_scale_<team>_head, stomach x1.25, legs x0.75,
//   others x1, all but the head x mp_damage_scale_<team>_body; armor (not legs, head only
//   with a helmet): dmg x m_flArmorRatio/2, but at most armor x2 absorbed.
//
// Every function is found from five anchors inside FireBullet / PenetrateAll (all unique),
// and cross-checked against the older standalone patterns (offsets/patterns.hpp); the struct
// offsets (record count / array, element array, filter tweaks) are read from the same code.
// Anything that doesn't resolve or agree: Ok() stays false with one log line, and the ragebot
// stays visible-only. It runs only while the engine trace may (Trace::Ok: in a map, not
// paused); an exception inside the chain pauses it (GameState::MapPause: back at the next
// map, or after 10 s on the same map, at most 3 faults a map), one line each way.
//
// Game thread only (CreateMove), like Trace: it uses static buffers and the physics query.
namespace Autowall {

    constexpr int kMaxPen = 4;   // FX_FireBullets passes the literal 4 (client+0xD215B7)

    namespace detail {
        // A: FireBullet's trace block (client+0x888200)
        //   mov r9d,3 ; mov byte [rsp+20h],0Fh ; mov r8d,1C300Bh ; call InitFilter
        //   mov r12d,[rbp+X] ; lea r9,[rbp+FILTER] ; or byte [rbp+FILTER+39h],2 ; lea r8,[rsp+X]
        //   mov rax,4000000000h ; mov byte [rsp+28h],1 ; or [rbp+FILTER+10h],rax
        //   lea rcx,[rbp+TD] ; mov rdx,rbx ; mov [rsp+20h],r12d ; call CreateTrace
        inline constexpr const char* kSigFire =
            "41 B9 03 00 00 00 C6 44 24 20 0F 41 B8 0B 30 1C 00 E8 ? ? ? ? 44 8B A5 ? ? ? ? 4C 8D 8D ? ? ? ? "
            "80 8D ? ? ? ? 02 4C 8D 44 24 ? 48 B8 00 00 00 00 40 00 00 00 C6 44 24 28 01 48 09 85 ? ? ? ? "
            "48 8D 8D ? ? ? ? 48 8B D3 44 89 64 24 20 E8";
        constexpr int kFMask       = 0x0D;  // imm32 of mov r8d (the trace mask)
        constexpr int kFInitFilter = 0x11;  // call InitFilter
        constexpr int kFFilter     = 0x20;  // disp32 of lea r9,[rbp+FILTER]
        constexpr int kFOrByte     = 0x26;  // disp32 of or byte [rbp+D],imm8 (imm8 at +0x2A)
        constexpr int kFOrQword    = 0x42;  // disp32 of or [rbp+D],rax
        constexpr int kFImm64      = 0x32;  // imm64 of mov rax
        constexpr int kFCreate     = 0x55;  // call CreateTrace
        // B: PenetrateAll call (client+0x8882CC), call at +0x21
        inline constexpr const char* kSigPenAll =
            "F3 0F 10 9D ? ? ? ? F3 0F 10 95 ? ? ? ? 48 89 5C 24 30 89 44 24 28 0F 5B C9 44 89 64 24 20 E8";
        constexpr int kBCall = 0x21;
        // C: HandleBulletPenetration call inside PenetrateAll (client+0x885A30):
        //   mov rbp,[r14+UPDATES] ; ... ; call HBP     (UPDATES = record array, 0x1C28)
        inline constexpr const char* kSigHbpCall =
            "49 8B AE ? ? ? ? 48 8D 54 24 ? 48 03 EE 4C 89 7C 24 20 4C 8B C5 45 8B CC 49 8B CE E8";
        constexpr int kCUpdates = 3, kCCall = 0x1D;
        // PenetrateAll also has lea rdi,[r14+COUNT] (49 8D BE disp32, the record count, 0x1C20)
        // before the HBP call: Resolve() looks for it there.
        // D: GetTraceInfo in FireBullet's record loop (client+0x8884BA):
        //   call InitTraceInfo ; movzx eax,word [r12+12h] ; lea rdx,[rbp+X] ; movss xmm2,[r12+4]
        //   lea rcx,[rbp+TD] ; imul r9,rax,38h ; add r9,[rbp+TD+ELEMS] ; call GetTraceInfo
        inline constexpr const char* kSigInfo =
            "E8 ? ? ? ? 41 0F B7 44 24 12 48 8D 95 ? ? ? ? F3 41 0F 10 54 24 04 48 8D 8D ? ? ? ? "
            "4C 6B C8 38 4C 03 8D ? ? ? ? E8";
        constexpr int kDExitIdx = 0x0A, kDTd = 0x1C, kDStride = 0x23, kDElems = 0x27, kDCall = 0x2B;
        // E: TraceData destructor call at FireBullet's end (client+0x8896DA): lea rcx,[rbp+TD] ... call
        inline constexpr const char* kSigDtor = "48 8D 8D ? ? ? ? 48 89 85 ? ? ? ? E8 ? ? ? ? 8B 8D";
        constexpr int kETd = 3, kECall = 0x0E;
        // Damage scale cvars (client+0x89DC91, the damage code's team checks):
        //   call GetTeam ; cmp eax,3 ; mov rax,[CT body] ; je ; mov rax,[T body] ; movss xmm8,[rax+58h]
        //   ... call GetTeam ; cmp eax,3 ; mov rax,[CT head] ; je ; mov rax,[T head] ; movss xmm10,[rax+58h]
        inline constexpr const char* kSigScale =
            "E8 ? ? ? ? 83 F8 03 48 8B 05 ? ? ? ? 74 ? 48 8B 05 ? ? ? ? F3 44 0F 10 40 58 48 8B CE "
            "44 0F 29 94 24 ? ? ? ? E8 ? ? ? ? 83 F8 03 48 8B 05 ? ? ? ? 74 ? 48 8B 05 ? ? ? ? F3 44 0F 10 50 58";
        constexpr int kSBodyCT = 0x08, kSBodyT = 0x11, kSHeadCT = 0x32, kSHeadT = 0x3B;
        constexpr uint32_t kCvarValue = 0x58;
        // Weapon -> vdata pointer, from the vdata getters (GetSpread, GetMaxSpeed, ...):
        //   movsxd rdx,[rcx+m_weaponMode] ; mov rax,[rcx+VDATA] ; test edx,edx ; js ; cmp rdx,2 ; jae
        //   movss xmm0,[rax+rdx*4+FIELD]
        inline constexpr const char* kSigVData =
            "48 63 91 ? ? ? ? 48 8B 81 ? ? ? ? 85 D2 78 ? 48 83 FA 02 73 ? F3 0F 10 84 90";

        constexpr uint32_t kEntryStride = 0x18;   // record: +0 prevFrac, +4 curFrac, +8 damage, +0x12 exit elem, +0x14 flags
        constexpr uint32_t kTdSize      = 0x2000; // FireBullet keeps it in < 0x1E00 of its frame

        using tInitTraceData = void(__fastcall*)(void* td);
        using tDtor          = void(__fastcall*)(void* td);
        using tInitFilter    = void(__fastcall*)(void* f, void* skip, uint64_t mask, uint8_t layer, uint8_t flags);
        using tCreateTrace   = void(__fastcall*)(void* td, const Vector3* start, const Vector3* delta, void* f, int maxPen, uint8_t one);
        using tPenetrateAll  = void(__fastcall*)(void* td, float dmg, float pen, float rangeMod, int maxPen, int team, void* dbg);
        using tGetTraceInfo  = void(__fastcall*)(void* td, void* gt, float frac, void* elem);
        using tInitTraceInfo = void*(__fastcall*)(void* gt);

        inline volatile bool  g_ok    = false;
        inline bool           g_tried = false;
        inline tInitTraceData fInitTraceData = nullptr;
        inline tDtor          fDtor          = nullptr;
        inline tInitFilter    fInitFilter    = nullptr;
        inline tCreateTrace   fCreateTrace   = nullptr;
        inline tPenetrateAll  fPenetrateAll  = nullptr;
        inline tGetTraceInfo  fGetTraceInfo  = nullptr;
        inline tInitTraceInfo fInitTraceInfo = nullptr;
        inline uint32_t o_count = 0, o_updates = 0, o_elems = 0, o_exitIdx = 0, s_elem = 0;
        inline uint32_t o_fOrByte = 0, o_fOrQword = 0;
        inline uint8_t  v_fOrByte = 0;
        inline uint64_t v_fOrQword = 0;
        inline uintptr_t g_cvBody[2] = {}, g_cvHead[2] = {};   // [0] T, [1] CT: globals holding the cvar pointers
        // schema
        inline uintptr_t o_vdata = 0;   // weapon -> CCSWeaponBaseVData*
        inline uintptr_t vd_damage = 0, vd_hsMult = 0, vd_armorRatio = 0, vd_pen = 0, vd_range = 0,
                         vd_rangeMod = 0, vd_bullets = 0;
        inline uintptr_t m_pItemServices = 0, m_bHasHelmet = 0;

        // game_trace result (Trace.hpp's 0x200 is enough, the record is ~0xC0). The hit entity
        // offset is Trace.hpp's, resolved from code (o_hitEntity; 0x08 on build 2000951);
        // autowall stays off without it. The hitbox pointer / hitgroup offsets have no code
        // anchor here: they are checked on the first hits instead (CheckHitgroup), and a
        // layout that gives no valid hitgroup switches autowall off with one log line.
        constexpr uint32_t kGtHitbox = 0x10, kHbHitgroup = 0x38;
        inline uint32_t o_gtHitEntity = 0;

        alignas(16) inline uint8_t g_td[kTdSize];
        alignas(16) inline uint8_t g_filter[0x80];
        alignas(16) inline uint8_t g_gt[0x200];

        // per-tick shooter (Begin)
        inline uintptr_t g_local = 0;
        inline int       g_team  = 0;

        inline int32_t Disp(uintptr_t a) { return Read<int32_t>(a); }
        inline uintptr_t RelAt(uintptr_t a, int off, int len) { return a + len + Disp(a + off); }

        // Exactly one match, or 0.
        inline uintptr_t Unique(const char* sig, const char* what) {
            int n = Pattern::Count("client.dll", sig, 2);
            if (n != 1) { Log::Warn("[autowall] %s: %d matches (want 1)", what, n); return 0; }
            return Pattern::Find("client.dll", sig);
        }

        // An E8 call to `target` in [from, from+len)?
        inline bool CallsTo(uintptr_t from, size_t len, uintptr_t target) {
            for (size_t i = 0; i + 5 <= len; ++i)
                if (Read<uint8_t>(from + i) == 0xE8 && RelAt(from + i, 1, 5) == target) return true;
            return false;
        }

        struct RawOut { float damage; int hitgroup; int walls; int records; int found; int hbNull; };

        // The game's own init of a game_trace before GetTraceInfo (client+0x7F9370, also
        // inline at +0x8885DF): ray-ish part at +0x30 gets 1.0 at +0xC, then fields, then
        // InitTraceInfo.
        inline void InitGt(uint8_t* gt) {
            memset(gt, 0, sizeof(g_gt));
            *reinterpret_cast<float*>(gt + 0x3C)    = 1.f;
            *reinterpret_cast<uint32_t*>(gt + 0x74) = 0x7000000;
            *reinterpret_cast<int32_t*>(gt + 0x6C)  = -1;
            *reinterpret_cast<int64_t*>(gt + 0xB0)  = -1;
            fInitTraceInfo(gt);
        }

        // The TraceData destructor after a fault inside the chain (own SEH frame: the
        // half-built object may fault again; then it is left as it is).
        inline void DtorAfterFault(void* td) {
            __try { fDtor(td); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }

        // SEH-guarded, POD only. 1 = ran (out->found says if the target was reached), -1 = exception.
        // The TraceData destructor runs on both paths once InitTraceData has run.
        inline int RawRun(uintptr_t skip, const Vector3* eye, const Vector3* delta, float dmg, float pen,
                          float rangeMod, int team, uintptr_t target, RawOut* out) {
            out->damage = 0.f; out->hitgroup = 0; out->walls = 0; out->records = 0; out->found = 0; out->hbNull = 0;
            volatile bool created = false;
            __try {
                uint8_t* td = g_td;
                uint8_t* f  = g_filter;
                memset(f, 0, sizeof(g_filter));
                fInitTraceData(td);
                created = true;              // (a fault inside the init itself: nothing to destroy safely)
                fInitFilter(f, reinterpret_cast<void*>(skip), Trace::kMaskShot, 3, 0x0F);
                f[o_fOrByte] |= v_fOrByte;
                *reinterpret_cast<uint64_t*>(f + o_fOrQword) |= v_fOrQword;
                fCreateTrace(td, eye, delta, f, kMaxPen, 1);
                fPenetrateAll(td, dmg, pen, rangeMod, kMaxPen, team, nullptr);

                int n = *reinterpret_cast<int*>(td + o_count);
                uint8_t* recs  = *reinterpret_cast<uint8_t**>(td + o_updates);
                uint8_t* elems = *reinterpret_cast<uint8_t**>(td + o_elems);
                if (n < 0) n = 0;
                if (n > 256) n = 256;
                out->records = n;
                int solid = 0;
                for (int i = 0; i < n && recs && elems; ++i) {
                    uint8_t* e = recs + (size_t)i * kEntryStride;
                    if (e[0x14] & 1) { ++solid; continue; }   // a wall (penetration record)
                    InitGt(g_gt);
                    uint16_t ex = *reinterpret_cast<uint16_t*>(e + o_exitIdx);
                    // record +4 (curFrac), as the game's call: movss xmm2,[r12+4] in kSigInfo
                    fGetTraceInfo(td, g_gt, *reinterpret_cast<float*>(e + 4), elems + (size_t)ex * s_elem);
                    if (*reinterpret_cast<uintptr_t*>(g_gt + o_gtHitEntity) != target) continue;   // air, or another player: the bullet carries on
                    out->found  = 1;
                    out->damage = *reinterpret_cast<float*>(e + 8);
                    out->walls  = solid;
                    uint8_t* hb = *reinterpret_cast<uint8_t**>(g_gt + kGtHitbox);
                    out->hbNull = hb ? 0 : 1;
                    out->hitgroup = hb ? *reinterpret_cast<int*>(hb + kHbHitgroup) : 0;
                    break;
                }
                created = false;
                fDtor(td);
                return 1;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                if (created) DtorAfterFault(g_td);
                return -1;
            }
        }

        // ---- debug counters (game thread writes, the debug line reads / resets: atomics) ----
        inline volatile LONG g_calls  = 0;
        inline std::atomic<int64_t> g_nsSum{ 0 };   // since the last TakeCost (nanoseconds)
        inline std::atomic<long>    g_usN{ 0 };
        inline std::atomic<int64_t> g_nsMax{ 0 };
        inline std::atomic<float>   g_lastDmg{ -1.f };   // last Damage() result (-1 none yet)
        inline std::atomic<int>     g_lastWalls{ 0 };
        inline LARGE_INTEGER g_qpf{};

        // Hitbox / hitgroup layout check (kGtHitbox / kHbHitgroup), see CheckHitgroup.
        constexpr int kHgBadMax = 3;
        inline int  g_hgGood = 0, g_hgBadRun = 0;

        inline uintptr_t SchemaField(const char* const* classes, int n, const char* field) {
            for (int i = 0; i < n; ++i) {
                int32_t off = Schema::Offset(classes[i], field);
                if (off > 0 && off < 0x10000) return (uintptr_t)off;
            }
            return 0;
        }
    }

    namespace detail { inline GameState::MapPause g_pause{ "autowall", 10000, 3 }; }
    // Resolved, not paused after a fault, and the engine trace may run (in a map).
    inline bool Ok() { return detail::g_ok && !detail::g_pause.Paused() && Trace::Ok(); }

    // Resolves everything once (from Ragebot::Resolve, after Schema::Init). Safe to call again.
    inline bool Resolve() {
        using namespace detail;
        if (g_tried) return g_ok;
        g_tried = true;
        g_ok = false;
        QueryPerformanceFrequency(&g_qpf);
        auto fail = [](const char* why) { Log::Warn("[autowall] %s: autowall off (ragebot stays visible-only)", why); return false; };
        auto inCode = [](uintptr_t p) { return Pattern::InCode("client.dll", p); };
        Pattern::Range img = Pattern::Image("client.dll");
        auto inImage = [&](uintptr_t p) { return p >= img.begin && p < img.end; };

        // the hit entity offset of the trace result comes from Trace.hpp's code anchor
        Trace::Resolve();
        o_gtHitEntity = Trace::detail::o_hitEntity;
        if (!o_gtHitEntity || o_gtHitEntity >= 0x80 || (o_gtHitEntity & 7))
            return fail("trace result hit-entity offset not resolved by Trace.hpp");
        g_hgGood = g_hgBadRun = 0;

        uintptr_t a = Unique(kSigFire, "FireBullet trace block");
        uintptr_t b = Unique(kSigPenAll, "PenetrateAll call");
        uintptr_t c = Unique(kSigHbpCall, "HandleBulletPenetration call");
        uintptr_t d = Unique(kSigInfo, "GetTraceInfo call");
        uintptr_t e = Unique(kSigDtor, "TraceData destructor call");
        if (!a || !b || !c || !d || !e) return fail("an anchor is missing");

        fInitFilter    = reinterpret_cast<tInitFilter>(RelAt(a + kFInitFilter, 1, 5));
        fCreateTrace   = reinterpret_cast<tCreateTrace>(RelAt(a + kFCreate, 1, 5));
        fPenetrateAll  = reinterpret_cast<tPenetrateAll>(RelAt(b + kBCall, 1, 5));
        uintptr_t hbp  = RelAt(c + kCCall, 1, 5);
        fInitTraceInfo = reinterpret_cast<tInitTraceInfo>(RelAt(d, 1, 5));
        fGetTraceInfo  = reinterpret_cast<tGetTraceInfo>(RelAt(d + kDCall, 1, 5));
        fDtor          = reinterpret_cast<tDtor>(RelAt(e + kECall, 1, 5));
        fInitTraceData = reinterpret_cast<tInitTraceData>(Pattern::Find("client.dll", INITTRACEDATA_PATTERN));
        if (!inCode((uintptr_t)fInitFilter) || !inCode((uintptr_t)fCreateTrace) || !inCode((uintptr_t)fPenetrateAll) ||
            !inCode(hbp) || !inCode((uintptr_t)fInitTraceInfo) || !inCode((uintptr_t)fGetTraceInfo) ||
            !inCode((uintptr_t)fDtor) || !inCode((uintptr_t)fInitTraceData))
            return fail("a call target is outside client.dll's code");

        // cross-checks against the standalone patterns
        struct { uintptr_t got; const char* sig; const char* name; } checks[] = {
            { (uintptr_t)fInitFilter,    INITFILTER_PATTERN,              "InitFilter" },
            { (uintptr_t)fCreateTrace,   CREATETRACE_PATTERN,             "CreateTrace" },
            { hbp,                       HANDLEBULLETPENETRATION_PATTERN, "HandleBulletPenetration" },
            { (uintptr_t)fInitTraceInfo, INITTRACEINFO_PATTERN,           "InitTraceInfo" },
            { (uintptr_t)fGetTraceInfo,  GETTRACEINFO_PATTERN,            "GetTraceInfo" },
        };
        for (auto& k : checks) {
            uintptr_t p = Pattern::Find("client.dll", k.sig);
            if (p != k.got) {
                Log::Warn("[autowall] %s: anchor gives client+0x%llX, pattern client+0x%llX", k.name,
                          (unsigned long long)(k.got - img.begin), (unsigned long long)(p ? p - img.begin : 0));
                return fail("anchor and pattern disagree");
            }
        }
        // FireBullet calls InitTraceData shortly before the trace block
        if (!CallsTo(a - 0x100, 0x100, (uintptr_t)fInitTraceData)) return fail("FireBullet doesn't call INITTRACEDATA_PATTERN's function");
        // the mask is the bullet mask
        if ((uint32_t)Disp(a + kFMask) != (uint32_t)Trace::kMaskShot) return fail("trace mask differs from 0x1C300B");
        // HBP call + record count are inside PenetrateAll; count sits right before the array pointer
        uintptr_t pa = (uintptr_t)fPenetrateAll;
        if (c < pa || c > pa + 0x200) return fail("HBP call not inside PenetrateAll");
        o_updates = (uint32_t)Disp(c + kCUpdates);
        uintptr_t cnt = 0;
        for (uintptr_t p = pa; p < c && !cnt; ++p)
            if (Read<uint8_t>(p) == 0x49 && Read<uint8_t>(p + 1) == 0x8D && Read<uint8_t>(p + 2) == 0xBE) cnt = p;
        o_count = cnt ? (uint32_t)Disp(cnt + 3) : 0;
        if (!cnt || o_count + 8 != o_updates || o_updates < 0x100 || o_updates > kTdSize - 0x10)
            return fail("record count / array offsets implausible");
        // element array and stride, exit index offset, from the GetTraceInfo site; the destructor
        // must get the same TraceData (same frame offset in FireBullet)
        int32_t tdD = Disp(d + kDTd);
        o_elems   = (uint32_t)(Disp(d + kDElems) - tdD);
        s_elem    = Read<uint8_t>(d + kDStride);
        o_exitIdx = Read<uint8_t>(d + kDExitIdx);
        if (Disp(e + kETd) != tdD) return fail("destructor call isn't on FireBullet's TraceData");
        if (o_elems >= 0x100 || (o_elems & 7) || s_elem < 0x20 || s_elem > 0x80 || o_exitIdx >= kEntryStride)
            return fail("element layout implausible");
        // filter tweaks (offsets relative to the filter, values from the code)
        int32_t fb = Disp(a + kFFilter);
        o_fOrByte  = (uint32_t)(Disp(a + kFOrByte) - fb);
        v_fOrByte  = Read<uint8_t>(a + kFOrByte + 4);
        o_fOrQword = (uint32_t)(Disp(a + kFOrQword) - fb);
        v_fOrQword = Read<uint64_t>(a + kFImm64);
        if (o_fOrByte >= 0x50 || o_fOrQword > 0x48 || (o_fOrQword & 7)) return fail("filter tweak offsets implausible");
        // the visibility / ragebot line traces with the bullet mask take the same tweaks
        Trace::SetShotFilter(o_fOrByte, v_fOrByte, o_fOrQword, v_fOrQword);

        // weapon vdata: pointer from the getters, fields from the schema
        static const char* vdc[] = { "CCSWeaponBaseVData", "CBasePlayerWeaponVData" };
        vd_damage     = SchemaField(vdc, 2, "m_nDamage");
        vd_hsMult     = SchemaField(vdc, 2, "m_flHeadshotMultiplier");
        vd_armorRatio = SchemaField(vdc, 2, "m_flArmorRatio");
        vd_pen        = SchemaField(vdc, 2, "m_flPenetration");
        vd_range      = SchemaField(vdc, 2, "m_flRange");
        vd_rangeMod   = SchemaField(vdc, 2, "m_flRangeModifier");
        vd_bullets    = SchemaField(vdc, 2, "m_nNumBullets");
        if (!vd_damage || !vd_hsMult || !vd_armorRatio || !vd_pen || !vd_range || !vd_rangeMod)
            return fail("a weapon vdata field is missing from the schema");
        {
            static const char* cswb[] = { "C_CSWeaponBase", "C_CSWeaponBaseGun" };
            uintptr_t mode   = SchemaField(cswb, 2, "m_weaponMode");
            uintptr_t spread = SchemaField(vdc, 2, "m_flSpread");
            int matches = 0, bad = 0;
            bool spreadSeen = false;
            uint32_t vd = 0;
            Pattern::ForEach("client.dll", kSigVData, [&](uintptr_t g) {
                ++matches;
                uint32_t m = (uint32_t)Disp(g + 3), v = (uint32_t)Disp(g + 10);
                if (!mode || m != (uint32_t)mode || (vd && v != vd)) ++bad;
                vd = v;
                if (spread && (uint32_t)Disp(g + 0x1D) == (uint32_t)spread) spreadSeen = true;
                return matches < 32;
            });
            if (!matches || bad || !spreadSeen || vd < 0x100 || vd >= 0x10000 || (vd & 7)) {
                Log::Warn("[autowall] vdata getters: %d matches, %d disagree, spread getter %s, m_weaponMode 0x%X",
                          matches, bad, spreadSeen ? "found" : "NOT found", (unsigned)mode);
                return fail("weapon vdata pointer not confirmed");
            }
            o_vdata = vd;
        }
        static const char* pp[] = { "C_BasePlayerPawn" };
        static const char* is[] = { "CCSPlayer_ItemServices" };
        m_pItemServices = SchemaField(pp, 1, "m_pItemServices");
        m_bHasHelmet    = SchemaField(is, 1, "m_bHasHelmet");
        if (!m_pItemServices || !m_bHasHelmet)
            Log::Warn("[autowall] helmet field missing: every armored target counts as wearing a helmet");

        // damage scale cvars (optional: x1 when missing)
        g_cvBody[0] = g_cvBody[1] = g_cvHead[0] = g_cvHead[1] = 0;
        if (uintptr_t s = Unique(kSigScale, "damage scale cvars")) {
            g_cvBody[1] = RelAt(s + kSBodyCT, 3, 7); g_cvBody[0] = RelAt(s + kSBodyT, 3, 7);
            g_cvHead[1] = RelAt(s + kSHeadCT, 3, 7); g_cvHead[0] = RelAt(s + kSHeadT, 3, 7);
            for (uintptr_t* g : { &g_cvBody[0], &g_cvBody[1], &g_cvHead[0], &g_cvHead[1] })
                if (!inImage(*g)) *g = 0;
        }
        if (!g_cvBody[0] || !g_cvBody[1] || !g_cvHead[0] || !g_cvHead[1])
            Log::Warn("[autowall] mp_damage_scale_* cvars not found: damage scales assumed x1");

        g_ok = true;
        Log::Ok("[autowall] FireBullet chain: CreateTrace=client+0x%llX PenetrateAll=client+0x%llX GetTraceInfo=client+0x%llX "
                "records@+0x%X/+0x%X elems@+0x%X x0x%X filter|=[+0x%X]0x%X,[+0x%X]0x%llX vdata@+0x%X hit_entity@+0x%X",
                (unsigned long long)((uintptr_t)fCreateTrace - img.begin), (unsigned long long)(pa - img.begin),
                (unsigned long long)((uintptr_t)fGetTraceInfo - img.begin), o_count, o_updates, o_elems, s_elem,
                o_fOrByte, v_fOrByte, o_fOrQword, (unsigned long long)v_fOrQword, (unsigned)o_vdata, o_gtHitEntity);
        return true;
    }

    // ---- weapon ----
    struct Weapon { float damage, hsMult, armorRatio, pen, range, rangeMod; int bullets; };
    inline Weapon g_weapon{};
    inline bool   g_haveWeapon = false;
    // Shotguns: the spread cone (spread + inaccuracy, tangent) of this tick, set by the
    // ragebot (SetCone) for the expected pellet hits; 0 = unknown (every pellet counted).
    inline float  g_cone = 0.f;

    inline bool ReadWeapon(uintptr_t weapon, Weapon& w) {
        using namespace detail;
        if (!weapon || !o_vdata) return false;
        uintptr_t vd = Read<uintptr_t>(weapon + o_vdata);
        if (!vd) return false;
        w.damage     = (float)Read<int32_t>(vd + vd_damage);
        w.hsMult     = Read<float>(vd + vd_hsMult);
        w.armorRatio = Read<float>(vd + vd_armorRatio);
        w.pen        = Read<float>(vd + vd_pen);
        w.range      = Read<float>(vd + vd_range);
        w.rangeMod   = Read<float>(vd + vd_rangeMod);
        w.bullets    = vd_bullets ? Read<int32_t>(vd + vd_bullets) : 1;
        if (w.bullets < 1 || w.bullets > 32) w.bullets = 1;
        auto fin = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        return fin(w.damage, 1.f, 1000.f) && fin(w.hsMult, 0.f, 20.f) && fin(w.armorRatio, 0.f, 10.f) &&
               fin(w.pen, 0.f, 100.f) && fin(w.range, 64.f, 100000.f) && fin(w.rangeMod, 0.01f, 1.f);
    }

    // Once per tick before Damage / OpenDamage: the shooter and the weapon. False = no
    // prediction this tick (weapon data unreadable, or autowall off).
    inline bool Begin(uintptr_t localPawn, uintptr_t weapon) {
        g_cone = 0.f;
        g_haveWeapon = Ok() && localPawn && ReadWeapon(weapon, g_weapon);
        detail::g_local = localPawn;
        detail::g_team  = localPawn ? Read<uint8_t>(localPawn + EO::m_iTeamNum) : 0;
        // The game's bullet code takes the shooter's team (FX_FireBullets passes it) and, by
        // all appearances, lets a bullet pass through players of that team (no friendly fire).
        // On a deathmatch / FFA server (mp_teammates_are_enemies 1) half the enemies are on the
        // local team: no team then, so the simulated bullet stops on them too. (Inferred from
        // the online log of 2026-12-05: autowall 0 damage, 0 walls on every call with ~12 of 24
        // enemies sharing the team; not checked against the server's own code.)
        if (GameState::TeammatesAreEnemies() == 1) detail::g_team = 0;
        return g_haveWeapon;
    }

    inline float CvarScale(uintptr_t global) {
        if (!global) return 1.f;
        uintptr_t cv = Read<uintptr_t>(global);
        float v = cv ? Read<float>(cv + detail::kCvarValue) : 1.f;
        return (std::isfinite(v) && v >= 0.f && v <= 100.f) ? v : 1.f;
    }

    // The server's hitgroup + armor scaling of a bullet's damage (see the top).
    inline float Scale(float dmg, int hitgroup, uintptr_t target, const Weapon& w) {
        using namespace detail;
        int ct = Read<uint8_t>(target + EO::m_iTeamNum) == 3 ? 1 : 0;
        float body = CvarScale(g_cvBody[ct]), head = CvarScale(g_cvHead[ct]);
        switch (hitgroup) {
            case 1:  dmg *= w.hsMult; dmg *= head; break;
            case 2: case 4: case 5: case 8: dmg *= body; break;   // 8 neck: = the chest, measured (tests/scripts/rage_neck_dmg.txt)
            case 3:  dmg = (float)((double)dmg * 1.25) * body; break;
            case 6: case 7: dmg = (float)((double)dmg * 0.75) * body; break;
            default: break;   // generic / other: unscaled
        }
        int armor = Read<int32_t>(target + EO::m_ArmorValue);
        bool helmet = true;   // unknown -> assume the worst case for us
        if (m_pItemServices && m_bHasHelmet) {
            uintptr_t is = Read<uintptr_t>(target + m_pItemServices);
            if (is) helmet = Read<bool>(is + m_bHasHelmet);
        }
        bool armored = armor > 0 && (hitgroup == 0 || hitgroup == 2 || hitgroup == 3 || hitgroup == 4 ||
                                     hitgroup == 5 || hitgroup == 8 || (hitgroup == 1 && helmet));
        if (armored) {
            const float bonus = 0.5f;
            float ratio = w.armorRatio * 0.5f;
            float nd = dmg * ratio;
            if ((dmg - nd) * bonus > (float)armor) nd = dmg - (float)armor / bonus;
            dmg = nd;
        }
        return dmg > 0.f ? dmg : 0.f;
    }

    inline void SetCone(float cone) { g_cone = (std::isfinite(cone) && cone > 0.f) ? cone : 0.f; }

    // Pellets expected to hit at `dist` (shotguns; 1 bullet: 1). Damage x bullets assumed
    // every pellet hits. A pellet leaves at r x cone off the aim line with r uniform in
    // [0, 1] (the spread function, see Ragebot's hit chance), so the share inside a target
    // of radius kPelletR units is about kPelletR / (dist x cone). An estimate (one radius
    // for every hitbox, spread and inaccuracy taken as one cone), at least 1 pellet.
    constexpr float kPelletR = 8.f;
    inline float ExpectedPellets(float dist) {
        const Weapon& w = g_weapon;
        if (w.bullets <= 1) return 1.f;
        if (!(g_cone > 0.f) || !(dist > 0.f)) return (float)w.bullets;
        float frac = kPelletR / (dist * g_cone);
        if (frac > 1.f) frac = 1.f;
        float n = (float)w.bullets * frac;
        return n > 1.f ? n : 1.f;
    }

    // Damage at a point the eye sees directly (no wall, no penetration): range falloff and
    // scaling only, no engine call. hitgroup: of the capsule the point is on.
    inline float OpenDamage(const Vector3& eye, const Vector3& point, uintptr_t target, int hitgroup) {
        if (!g_haveWeapon) return 0.f;
        const Weapon& w = g_weapon;
        float dist = (point - eye).Length();
        if (dist > w.range) return 0.f;
        float d = w.damage * powf(w.rangeMod, dist / 500.f);
        return Scale(d, hitgroup, target, w) * ExpectedPellets(dist);
    }

    // The most any bullet through `point` can do: open air (a wall only takes damage away),
    // at the best hitgroup factor it could land on. limb: the point is on an arm / leg
    // (hitgroup 4-7): the bullet meets that limb first, so its own factor bounds it.
    // The autowall call is skipped when this is under the damage wanted.
    inline float MaxDamage(const Vector3& eye, const Vector3& point, uintptr_t target, int group) {
        if (!g_haveWeapon) return 0.f;
        bool limb = group >= 4 && group <= 7;
        if (limb) return OpenDamage(eye, point, target, group);
        float best = 0.f;
        for (int g : { 1, 2, 3, 6 }) {
            float d = OpenDamage(eye, point, target, g);
            if (d > best) best = d;
        }
        return best;
    }

    // The hitbox / hitgroup layout check on a hit of the target. The result is used as
    // before either way (no hitbox: hitgroup 0, out of range: 0); a layout that keeps giving
    // bad values switches autowall off with one log line: a hitgroup outside 0..10 kHgBadMax
    // times in a row (x4 once a good one was seen), or no hitbox pointer on the first
    // kHgBadMax x 3 hits with none good yet.
    inline void CheckHitgroup(const detail::RawOut& o) {
        using namespace detail;
        if (!o.hbNull && o.hitgroup >= 0 && o.hitgroup <= 10) {
            if (!g_hgGood) Log::Ok("[autowall] hitbox layout check: first hit on the target has hitgroup %d (hitbox@+0x%X, hitgroup@+0x%X)",
                                   o.hitgroup, kGtHitbox, kHbHitgroup);
            ++g_hgGood; g_hgBadRun = 0;
            return;
        }
        if (o.hbNull && g_hgGood) return;                 // a hit without a hitbox after good ones: not the layout
        ++g_hgBadRun;
        int limit = o.hbNull ? kHgBadMax * 3 : (g_hgGood ? kHgBadMax * 4 : kHgBadMax);
        if (g_hgBadRun >= limit) {
            Log::Error("[autowall] hitbox layout check failed %d times in a row (%s, hitgroup %d; hitbox@+0x%X, hitgroup@+0x%X): "
                       "the trace result layout changed, autowall off (ragebot stays visible-only)",
                       g_hgBadRun, o.hbNull ? "no hitbox pointer" : "hitgroup out of range", o.hitgroup, kGtHitbox, kHbHitgroup);
            g_ok = false;
        }
    }

    // Predicted damage to `target` of a bullet from `eye` through `point` (walls included),
    // 0 when it doesn't reach the target. hitgroup / walls: what it hits, and how many
    // penetration records came before. Begin() must have succeeded this tick.
    inline float Damage(const Vector3& eye, const Vector3& point, uintptr_t target, int& hitgroup, int& walls) {
        using namespace detail;
        hitgroup = 0; walls = 0;
        if (!g_ok || !g_haveWeapon || !g_local || !target || g_pause.paused.load()) return 0.f;
        if (!Trace::detail::Finite(eye) || !Trace::detail::Finite(point)) return 0.f;
        Vector3 dir = (point - eye).Normalized();
        if (dir.IsZero() || !std::isfinite(dir.x) || !std::isfinite(dir.z)) return 0.f;
        Vector3 delta = dir * g_weapon.range;

        PROFILE_ZONE("autowall", "game");
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        RawOut o;
        int rc = RawRun(g_local, &eye, &delta, g_weapon.damage, g_weapon.pen, g_weapon.rangeMod, g_team, target, &o);
        QueryPerformanceCounter(&t1);
        InterlockedIncrement(&g_calls);
        if (g_qpf.QuadPart > 0) {
            int64_t ns = (int64_t)((double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)g_qpf.QuadPart);
            g_nsSum.fetch_add(ns, std::memory_order_relaxed);
            g_usN.fetch_add(1, std::memory_order_relaxed);
            int64_t mx = g_nsMax.load(std::memory_order_relaxed);
            while (ns > mx && !g_nsMax.compare_exchange_weak(mx, ns, std::memory_order_relaxed)) {}
        }
        if (rc < 0) {
            int n = g_pause.Fault();
            Log::Error("[autowall] exception inside the game's bullet code: autowall paused until %s (fault %d on this map; ragebot visible-only meanwhile)",
                       g_pause.Until(), n);
            return 0.f;
        }
        walls = o.walls;
        g_lastWalls = o.walls;
        if (o.found) CheckHitgroup(o);
        if (!o.found || !(o.damage > 0.f) || !std::isfinite(o.damage)) { g_lastDmg = 0.f; return 0.f; }
        hitgroup = (o.hitgroup >= 0 && o.hitgroup <= 10) ? o.hitgroup : 0;
        float d = Scale(o.damage, hitgroup, target, g_weapon) * ExpectedPellets((point - eye).Length());
        g_lastDmg = d;
        return d;
    }

    // ---- debug ----
    inline long  Calls()     { return detail::g_calls; }
    inline float LastDamage(){ return detail::g_lastDmg.load(std::memory_order_relaxed); }
    inline int   LastWalls() { return detail::g_lastWalls.load(std::memory_order_relaxed); }
    // Average / max microseconds per Damage() since the last call of this (debug line).
    inline void TakeCost(float& avg, float& mx, long& n) {
        n = detail::g_usN.exchange(0, std::memory_order_relaxed);
        int64_t sum = detail::g_nsSum.exchange(0, std::memory_order_relaxed);
        int64_t m   = detail::g_nsMax.exchange(0, std::memory_order_relaxed);
        avg = n ? (float)((double)sum / 1000.0 / (double)n) : 0.f;
        mx  = (float)((double)m / 1000.0);
    }
}
