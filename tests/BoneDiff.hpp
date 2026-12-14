#pragma once
// Included by tests/Script.hpp (SDK_TESTS only). Script verb "bonediff on|off", metrics bd_*.
//
// Client vs server bones of the enemy bot (T66). Online most ragebot misses were "resolver"
// misses (our seed said hit, the server said miss), worst against pitch down + backward. The
// ragebot aims at the game's own hitboxes (features/Skeleton.hpp) on the CLIENT's bone matrices;
// this measures how far those are from the SERVER's for the same tick, per pose.
//
// Offline the listen server runs in cs2.exe, so server.dll's own player pawns are in our memory.
// Everything here only READS them (Read<> / Skeleton::SafeCopy are SEH-guarded) and only while a
// test script has "bonediff on"; normal play never calls it.
//
// How the server pawn is found (checked at Init and per sample, fail closed):
//   1. engine2.dll CreateInterface "GameResourceServiceClientV001" / "...ServerV001". The client
//      service holds the client CGameEntitySystem*: its offset K is found by scanning the client
//      object for the value the SDK already resolved (client + dwEntityList), and the server
//      service's entity system is read at the same K (the class is the same code). Not found:
//      K = 0x58 (the community value), logged.
//   2. Entity system + 0x10: chunk pointers, 512 CEntityIdentity of 0x70 bytes each (as the
//      client's, features/EntityList.hpp). The identity's handle (+0x10) must hold the index, the
//      entity's m_pEntity (+0x10) must point back at the identity.
//   3. The entity index is the client pawn's (client and server share indices).
//   4. Per sample the server origin must be within kMatchDist of the client's, else the sample
//      is a "mismatch" and left out.
// Server fields come from the server.dll schema scope (same walker as interfaces/Schema.hpp):
//   CBaseEntity::m_CBodyComponent -> CBodyComponent::m_pSceneNode (= the CSkeletonInstance;
//   cross-checked against m_CBodyComponent + CBodyComponentSkeletonInstance::m_skeletonInstance),
//   CSkeletonInstance::m_modelState / m_nHitboxSet, CModelState::m_hModel,
//   CGameSceneNode::m_vecAbsOrigin, CBaseEntity::m_flSimulationTime, CCSPlayerPawn::m_angEyeAngles.
//   The bone array is not a schema field: CModelState + (m_hModel - (client m_hModel -
//   m_pBoneData)), i.e. 0x80 when the server's CModelState has the client's layout.
// Bone indices and the head hitbox come from the SERVER pawn's own CModel by name
// (Skeleton::WithModel), the client's from the client pawn's.
//
// Ticks: every sample stores the server's snapshot under its sim tick (m_flSimulationTime x 64)
// in a ring. The client bones are the ones the ragebot uses (the last rendered frame:
// interpolated). They are compared with
//   net:  the server snapshot of the client's latest networked sim tick (bd_head_* ...)
//   best: the closest server snapshot within +-kBestWindow ticks of it (bd_best_head_*, and its
//         tick offset bd_lag_avg: how far behind the networked tick the client's bones are)
//   live: the server's newest snapshot (bd_live_head_avg)
// Two client poses (T76): the OLD one above (rendered bones, interpolated: bd_head_*, bd_cap_*,
// bd_head_in_pct) and the TICK pose (features/TickPose.hpp: the newest entry of the pawn's own
// hitbox history, keyed by sim tick), compared with the server snapshot of the entry's tick:
//   bd_tp_head_*   head bone (the head hitbox's transform) vs the server's head bone
//   bd_tp_cap_*    head capsule centre vs the server's head capsule centre (bd_cap_* the same
//                  for the old pose at the networked tick: the like-for-like pair)
//   bd_tp_head_in_pct  % of samples whose tick-pose head capsule centre lies in the server's
//   bd_tp_best_head_avg / bd_tp_lag_avg  the closest server snapshot within +-kBestWindow and its
//                  tick offset (non-zero: the history key is off by that many ticks)
//   bd_tp_age_avg  the client's networked tick - the entry's tick
//   bd_tp_n / bd_tp_fail (no entry / no head capsule) / bd_tp_miss (no server snapshot of its tick)
#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <limits>
#include <string>
#include "../interfaces/Schema.hpp"
#include "../offsets/Runtime.hpp"
#include "../features/EntityList.hpp"
#include "../features/Skeleton.hpp"
#include "../features/TickPose.hpp"
namespace Tests { namespace BoneDiff {

    constexpr int   kRing       = 64;
    constexpr int   kBestWindow = 8;
    constexpr float kMatchDist  = 64.f;     // server vs client origin: same player

    inline bool g_on = false;

    // ---- the server reader ----
    struct SvOff {
        int32_t body = -1, sceneNode = -1, skelInst = -1, modelState = -1, hitboxSet = -1, hModel = -1;
        int32_t absOrigin = -1, simTime = -1, eyeAng = -1, health = -1, lifeState = -1;
        uintptr_t boneData = 0;
    };
    inline SvOff      g_off;
    inline bool       g_tried = false, g_ready = false;
    inline char       g_why[200] = "not initialised";
    inline uintptr_t  g_entSys = 0;
    inline uintptr_t  g_svcOff = 0;
    inline uintptr_t  g_sSvc = 0;       // the server's game resource service (entity system re-read per sample: a map change)

    // Offset of cls::field in the server.dll schema scope (fields declared by cls itself), or -1.
    inline int32_t SvField(void* scope, const char* cls, const char* field) {
        using namespace Schema::detail;
        if (!scope || g_layout < 0) return -1;
        uintptr_t ci = reinterpret_cast<uintptr_t>(SafeCallFindClass(scope, cls));
        uintptr_t name = 0;
        if (ci < 0x10000 || !SafeRead(ci + kClassName, name) || !SafeStrEq(reinterpret_cast<const char*>(name), cls)) return -1;
        uintptr_t fields = 0; int count = 0;
        if (!Fields(ci, kLayouts[g_layout], fields, count)) return -1;
        for (int i = 0; i < count; ++i) {
            uintptr_t f = fields + (uintptr_t)i * kFieldStride, fn = 0;
            int32_t off = -1;
            if (!SafeRead(f + kFieldName, fn)) return -1;
            if (!SafeStrEq(reinterpret_cast<const char*>(fn), field)) continue;
            return SafeRead(f + kFieldOffset, off) ? off : -1;
        }
        return -1;
    }

    inline bool Fail(const char* fmt, ...) {
        va_list a; va_start(a, fmt); vsnprintf(g_why, sizeof(g_why), fmt, a); va_end(a);
        Log::Warn("[bonediff] server reader off: %s", g_why);
        return false;
    }

    inline bool Init() {
        if (g_tried) return g_ready;
        g_tried = true; g_ready = false;
        if (!GetModuleHandleA("server.dll")) return Fail("no server.dll in this process (not a local listen server)");
        if (!Schema::Ready() || !Schema::detail::g_system) return Fail("schema system not ready");
        void* scope = Schema::detail::SafeCallFindScope(Schema::detail::g_system, "server.dll");
        if (!scope || !Schema::detail::SafeStrEq(reinterpret_cast<const char*>(scope) + Schema::detail::kScopeName, "server.dll"))
            return Fail("server.dll schema scope not found");
        SvOff& o = g_off;
        o.body       = SvField(scope, "CBaseEntity", "m_CBodyComponent");
        o.sceneNode  = SvField(scope, "CBodyComponent", "m_pSceneNode");
        o.skelInst   = SvField(scope, "CBodyComponentSkeletonInstance", "m_skeletonInstance");
        o.modelState = SvField(scope, "CSkeletonInstance", "m_modelState");
        o.hitboxSet  = SvField(scope, "CSkeletonInstance", "m_nHitboxSet");
        o.hModel     = SvField(scope, "CModelState", "m_hModel");
        o.absOrigin  = SvField(scope, "CGameSceneNode", "m_vecAbsOrigin");
        o.simTime    = SvField(scope, "CBaseEntity", "m_flSimulationTime");
        o.eyeAng     = SvField(scope, "CCSPlayerPawn", "m_angEyeAngles");
        o.health     = SvField(scope, "CBaseEntity", "m_iHealth");
        o.lifeState  = SvField(scope, "CBaseEntity", "m_lifeState");
        Log::Info("[bonediff] server schema: m_CBodyComponent 0x%X m_pSceneNode 0x%X m_skeletonInstance 0x%X m_modelState 0x%X "
                  "m_nHitboxSet 0x%X m_hModel 0x%X m_vecAbsOrigin 0x%X m_flSimulationTime 0x%X m_angEyeAngles 0x%X m_iHealth 0x%X m_lifeState 0x%X",
                  o.body, o.sceneNode, o.skelInst, o.modelState, o.hitboxSet, o.hModel, o.absOrigin, o.simTime, o.eyeAng, o.health, o.lifeState);
        if (o.body <= 0 || o.sceneNode < 0 || o.modelState <= 0 || o.hModel <= 0 || o.absOrigin <= 0 || o.simTime <= 0 || o.eyeAng <= 0)
            return Fail("a server schema field is missing (see the line above)");
        // bone array: as far below m_hModel as on the client (0x80 vs 0xA0 there)
        uintptr_t gap = EO::m_hModel - EO::m_pBoneData;
        if ((uintptr_t)o.hModel < gap) return Fail("server m_hModel 0x%X below the client's bone-data gap 0x%llX", o.hModel, (unsigned long long)gap);
        o.boneData = (uintptr_t)o.hModel - gap;
        Log::Info("[bonediff] server CModelState: m_hModel 0x%X (client 0x%llX) -> bone array at +0x%llX%s", o.hModel,
                  (unsigned long long)EO::m_hModel, (unsigned long long)o.boneData,
                  (uintptr_t)o.hModel == EO::m_hModel ? " (same layout as the client)" : " (layout DIFFERS from the client: derived)");

        // the server entity system through the game resource services
        HMODULE eng = GetModuleHandleA("engine2.dll");
        auto ci = eng ? reinterpret_cast<void*(__cdecl*)(const char*, int*)>(GetProcAddress(eng, "CreateInterface")) : nullptr;
        if (!ci) return Fail("engine2 CreateInterface missing");
        uintptr_t cSvc = reinterpret_cast<uintptr_t>(ci("GameResourceServiceClientV001", nullptr));
        uintptr_t sSvc = reinterpret_cast<uintptr_t>(ci("GameResourceServiceServerV001", nullptr));
        if (!cSvc || !sSvc) return Fail("GameResourceService client %p / server %p missing", (void*)cSvc, (void*)sSvc);
        uintptr_t cEnt = Read<uintptr_t>(Offsets::ClientBase() + offsets::client::dwEntityList);
        g_svcOff = 0;
        for (uintptr_t k = 8; k < 0x200 && cEnt; k += 8)
            if (Read<uintptr_t>(cSvc + k) == cEnt) { g_svcOff = k; break; }
        const char* how = "found: the client service holds the client entity system there";
        if (!g_svcOff) { g_svcOff = 0x58; how = "NOT found in the client service: community default"; }
        g_sSvc = sSvc;
        g_entSys = Read<uintptr_t>(sSvc + g_svcOff);
        Log::Info("[bonediff] entity system at service +0x%llX (%s): client %p server %p", (unsigned long long)g_svcOff, how,
                  (void*)cEnt, (void*)g_entSys);
        if (!g_entSys || g_entSys == cEnt) return Fail("server entity system %p implausible", (void*)g_entSys);
        g_ready = true;
        snprintf(g_why, sizeof(g_why), "ready");
        Log::Ok("[bonediff] server reader ready");
        return true;
    }

    // The server entity of an index, 0 if the slot does not hold it.
    inline uintptr_t SvEntity(int index) {
        if (!g_ready || index <= 0 || index >= 0x8000) return 0;
        g_entSys = Read<uintptr_t>(g_sSvc + g_svcOff);
        if (!g_entSys) return 0;
        uintptr_t chunk = Read<uintptr_t>(g_entSys + 0x10 + 8ull * (index >> 9));
        if (!chunk) return 0;
        uintptr_t id = chunk + (uintptr_t)(index & 0x1FF) * 0x70;
        uint32_t h = Read<uint32_t>(id + 0x10);
        if (h == 0xFFFFFFFF || (int)(h & 0x7FFF) != index) return 0;
        uintptr_t ent = Read<uintptr_t>(id);
        if (!ent || Read<uintptr_t>(ent + 0x10) != id) return 0;     // CEntityInstance::m_pEntity
        return ent;
    }
    inline int EntIndex(uintptr_t ent) {
        uintptr_t id = ent ? Read<uintptr_t>(ent + 0x10) : 0;
        uint32_t h = id ? Read<uint32_t>(id + 0x10) : 0xFFFFFFFF;
        return h == 0xFFFFFFFF ? -1 : (int)(h & 0x7FFF);
    }

    // ---- one side's pose ----
    struct Pose {
        bool ok = false, capOk = false;
        int tick = -1;
        Vector3 origin{}, head{}, neck{}, pelvis{}, eye{};
        Vector3 capA{}, capB{}; float capR = 0.f;
    };

    // Head hitbox (group 1) of a model's set on a bone array: capsule end points.
    inline bool HeadCapsule(uintptr_t model, int setIdx, uintptr_t bones, Vector3& a, Vector3& b, float& r) {
        Skeleton::Hitbox hb{}; bool have = false; int numBones = 0;
        Skeleton::WithModel(model, [&](const Skeleton::Model& m) {
            if (!m.setCount) return;
            const Skeleton::HitboxSet& s = m.sets[setIdx >= 0 && setIdx < m.setCount ? setIdx : 0];
            for (int i = 0; i < s.count; ++i) if (s.box[i].group == 1) { hb = s.box[i]; have = true; break; }
            numBones = m.numBones;
        });
        if (!have || hb.bone < 0 || hb.bone >= numBones || !bones) return false;
        Skeleton::Transform t;
        if (!Skeleton::SafeCopy(&t, bones + sizeof(Skeleton::Transform) * hb.bone, sizeof(t))) return false;
        Vector3 o(t.px, t.py, t.pz);
        a = o + Skeleton::Rotate(t, hb.mins); b = o + Skeleton::Rotate(t, hb.maxs); r = hb.radius;
        return std::isfinite(a.x) && std::isfinite(b.x);
    }

    // Head / neck / pelvis of a bone array, indices by name from `model`.
    inline bool NamedBones(uintptr_t model, uintptr_t bones, Pose& p) {
        int16_t idx[Skeleton::Count] = {}; bool byName = false; int numBones = 0;
        Skeleton::WithModel(model, [&](const Skeleton::Model& m) { byName = m.byName; numBones = m.numBones; memcpy(idx, m.idx, sizeof(idx)); });
        if (!byName || !bones) return false;
        const int want[3] = { Skeleton::Head, Skeleton::Neck, Skeleton::Pelvis };
        Vector3* out[3] = { &p.head, &p.neck, &p.pelvis };
        for (int k = 0; k < 3; ++k) {
            int i = idx[want[k]];
            if (i < 0 || i >= numBones) return false;
            Skeleton::Transform t;
            if (!Skeleton::SafeCopy(&t, bones + sizeof(Skeleton::Transform) * i, sizeof(t))) return false;
            *out[k] = { t.px, t.py, t.pz };
            if (out[k]->IsZero() || !std::isfinite(out[k]->x)) return false;
        }
        return true;
    }

    inline int SimTick(float t) { return (std::isfinite(t) && t > 0.f) ? (int)floorf(t * 64.f + 0.5f) : -1; }

    inline bool ReadServer(uintptr_t ent, Pose& p) {
        p = {};
        const SvOff& o = g_off;
        uintptr_t body = Read<uintptr_t>(ent + o.body);
        if (!body) return false;
        uintptr_t node = Read<uintptr_t>(body + o.sceneNode);
        if (!node) return false;
        uintptr_t ms = node + o.modelState;
        uintptr_t handle = Read<uintptr_t>(ms + o.hModel);
        uintptr_t model = handle ? Read<uintptr_t>(handle) : 0;
        uintptr_t bones = Read<uintptr_t>(ms + o.boneData);
        if (!model || !bones) return false;
        p.origin = Read<Vector3>(node + o.absOrigin);
        p.eye = Read<Vector3>(ent + o.eyeAng);
        p.tick = SimTick(Read<float>(ent + o.simTime));
        if (!NamedBones(model, bones, p)) return false;
        int set = o.hitboxSet > 0 ? Read<uint8_t>(node + o.hitboxSet) : 0;
        p.capOk = HeadCapsule(model, set, bones, p.capA, p.capB, p.capR);
        p.ok = true;
        return true;
    }

    inline int32_t g_cSimTime = -2;
    inline bool ReadClient(uintptr_t pawn, Pose& p) {
        p = {};
        if (g_cSimTime == -2) g_cSimTime = Schema::Offset("C_BaseEntity", "m_flSimulationTime");
        uintptr_t node = Skeleton::Node(pawn);
        uintptr_t model = Skeleton::ModelOf(node);
        uintptr_t bones = Skeleton::BoneArray(node);
        if (!model || !bones) return false;
        p.origin = GetAbsOrigin(pawn);
        p.eye = Read<Vector3>(pawn + EO::m_angEyeAngles);
        p.tick = g_cSimTime > 0 ? SimTick(Read<float>(pawn + g_cSimTime)) : -1;
        if (!NamedBones(model, bones, p)) return false;
        p.capOk = HeadCapsule(model, Read<uint8_t>(node + EO::m_nHitboxSet), bones, p.capA, p.capB, p.capR);
        p.ok = true;
        return true;
    }

    // ---- per case ----
    struct Stat { int n = 0; double sum = 0.0; float max = 0.f;
                  void Add(float v) { ++n; sum += v; if (v > max) max = v; }
                  double Avg() const { return n ? sum / n : std::numeric_limits<double>::quiet_NaN(); }
                  double Max() const { return n ? (double)max : std::numeric_limits<double>::quiet_NaN(); } };
    struct Acc {
        Stat head, neck, pelvis, best, live, lag, eyePitch, eyeYaw, outCap, svPitch, svYawRel, svHeadH;
        Stat cap, tpHead, tpCap, tpBest, tpLag, tpAge;
        double fwd = 0.0, right = 0.0, up = 0.0;
        int capN = 0, capIn = 0, mismatch = 0, fail = 0, netMiss = 0, stale = 0, samples = 0;
        int tpN = 0, tpIn = 0, tpFail = 0, tpMiss = 0;
    };
    inline Acc   g_acc;
    inline Pose  g_ring[kRing];
    inline int   g_ringN = 0, g_lastSvTick = -1;
    inline Pose  g_prevSv;
    inline bool  g_havePrev = false;
    inline uintptr_t g_ringPawn = 0;   // the ring holds this pawn's snapshots

    inline void ResetCase() { g_acc = Acc{}; }

    inline float AngDiff(float a, float b) { float d = fmodf(a - b + 540.f, 360.f) - 180.f; return d; }
    inline float SegDist(const Vector3& p, const Vector3& a, const Vector3& b) {
        Vector3 ab = b - a; float l2 = ab.Dot(ab);
        float t = l2 > 1e-6f ? (p - a).Dot(ab) / l2 : 0.f;
        t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
        return (p - (a + ab * t)).Length();
    }

    // The tick pose: the pawn's newest hitbox history entry, its head bone and head capsule.
    struct TpPose { bool ok = false; int tick = -1; Vector3 head{}, capA{}, capB{}; float capR = 0.f; };
    inline bool ReadTickPose(uintptr_t pawn, TpPose& t) {
        t = {};
        static TickPose::Entry e;
        if (!TickPose::ReadEntry(pawn, 0, e)) return false;
        Skeleton::Capsule caps[Skeleton::kMaxBoxes];
        int n = TickPose::Capsules(pawn, e.xf, e.n, caps, Skeleton::kMaxBoxes);
        for (int i = 0; i < n; ++i) {
            if (caps[i].group != 1) continue;
            t.head = Vector3(e.xf[i].px, e.xf[i].py, e.xf[i].pz);
            t.capA = caps[i].a; t.capB = caps[i].b; t.capR = caps[i].radius;
            t.tick = e.tick; t.ok = true;
            return true;
        }
        return false;
    }

    // Once per game tick (tests/Script.hpp SampleConditions), the enemy bot's client pawn.
    inline void Sample(uintptr_t local, uintptr_t pawn) {
        if (!g_on || !pawn || !Init()) return;
        ++g_acc.samples;
        if (pawn != g_ringPawn) { g_ringPawn = pawn; g_ringN = 0; g_lastSvTick = -1; g_havePrev = false; }
        uintptr_t ent = SvEntity(EntIndex(pawn));
        Pose sv, cl;
        if (!ent || !ReadServer(ent, sv) || !ReadClient(pawn, cl)) { ++g_acc.fail; return; }
        if (g_off.health > 0 && Read<int32_t>(ent + g_off.health) <= 0) { ++g_acc.fail; return; }
        if ((sv.origin - cl.origin).Length() > kMatchDist) { ++g_acc.mismatch; return; }
        // server bones not refreshed: the sim tick advanced and the origin moved, the head did not
        if (g_havePrev && sv.tick != g_prevSv.tick && (sv.origin - g_prevSv.origin).Length() > 0.5f &&
            (sv.head - g_prevSv.head).Length() < 0.01f) ++g_acc.stale;
        g_prevSv = sv; g_havePrev = true;
        if (sv.tick >= 0 && sv.tick != g_lastSvTick) { g_ring[g_ringN++ % kRing] = sv; g_lastSvTick = sv.tick; }

        // net: the server snapshot of the client's networked tick; best: the closest one around it
        const Pose* net = nullptr; const Pose* best = nullptr; float bestD = 1e9f;
        int n = g_ringN < kRing ? g_ringN : kRing;
        for (int i = 0; i < n; ++i) {
            const Pose& s = g_ring[i];
            if (cl.tick >= 0 && s.tick == cl.tick) net = &s;
            if (cl.tick >= 0 && abs(s.tick - cl.tick) > kBestWindow) continue;
            float d = (cl.head - s.head).Length();
            if (d < bestD) { bestD = d; best = &s; }
        }
        g_acc.live.Add((cl.head - sv.head).Length());
        // the tick pose against the server snapshot of its own tick
        TpPose tp;
        if (!ReadTickPose(pawn, tp)) ++g_acc.tpFail;
        else {
            const Pose* at = nullptr; const Pose* tb = nullptr; float tbD = 1e9f;
            int nr = g_ringN < kRing ? g_ringN : kRing;
            for (int i = 0; i < nr; ++i) {
                const Pose& s = g_ring[i];
                if (s.tick == tp.tick) at = &s;
                if (abs(s.tick - tp.tick) > kBestWindow) continue;
                float d = (tp.head - s.head).Length();
                if (d < tbD) { tbD = d; tb = &s; }
            }
            if (cl.tick >= 0) g_acc.tpAge.Add((float)(cl.tick - tp.tick));
            if (tb) { g_acc.tpBest.Add(tbD); g_acc.tpLag.Add((float)(tb->tick - tp.tick)); }
            if (!at) ++g_acc.tpMiss;
            else {
                ++g_acc.tpN;
                g_acc.tpHead.Add((tp.head - at->head).Length());
                if (at->capOk) {
                    Vector3 c = (tp.capA + tp.capB) * 0.5f;
                    g_acc.tpCap.Add((c - (at->capA + at->capB) * 0.5f).Length());
                    if (SegDist(c, at->capA, at->capB) - at->capR <= 0.f) ++g_acc.tpIn;
                }
            }
        }
        if (best) { g_acc.best.Add(bestD); if (cl.tick >= 0) g_acc.lag.Add((float)(best->tick - cl.tick)); }
        if (!net) { ++g_acc.netMiss; return; }
        const Pose& s = *net;
        g_acc.head.Add((cl.head - s.head).Length());
        g_acc.neck.Add((cl.neck - s.neck).Length());
        g_acc.pelvis.Add((cl.pelvis - s.pelvis).Length());
        // the head offset (client - server) in the bot's frame: its server eye yaw
        const float kRad = 0.017453292f;
        float y = s.eye.y * kRad;
        Vector3 d = cl.head - s.head;
        g_acc.fwd += d.x * cosf(y) + d.y * sinf(y);
        g_acc.right += d.x * sinf(y) - d.y * cosf(y);
        g_acc.up += d.z;
        if (cl.capOk && s.capOk) {
            ++g_acc.capN;
            float out = SegDist((cl.capA + cl.capB) * 0.5f, s.capA, s.capB) - s.capR;
            g_acc.cap.Add(((cl.capA + cl.capB) * 0.5f - (s.capA + s.capB) * 0.5f).Length());
            if (out <= 0.f) ++g_acc.capIn;
            g_acc.outCap.Add(out > 0.f ? out : 0.f);
        }
        g_acc.eyePitch.Add(fabsf(cl.eye.x - s.eye.x));
        g_acc.eyeYaw.Add(fabsf(AngDiff(cl.eye.y, s.eye.y)));
        g_acc.svPitch.Add(s.eye.x);
        if (local) {
            Vector3 to = GetAbsOrigin(local) - s.origin;
            g_acc.svYawRel.Add(fabsf(AngDiff(s.eye.y, atan2f(to.y, to.x) / kRad)));
        }
        g_acc.svHeadH.Add(s.head.z - s.origin.z);
    }

    // One line per case (empty when off and nothing sampled).
    inline std::string Line(const std::string& name) {
        const Acc& a = g_acc;
        if (!g_on && !a.samples) return {};
        char b[1536];
        int hn = a.head.n;
        snprintf(b, sizeof(b),
                 "[bonediff] %s: %s; %d samples, %d at the networked tick (net miss %d, fail %d, mismatch %d, server bones stale %d) | "
                 "client - server, net tick: head %.2f/%.2f neck %.2f/%.2f pelvis %.2f/%.2f (avg/max) | best within +-%d t: head %.2f/%.2f at %+.1f t | live head %.2f | "
                 "head offset in the bot's frame fwd %+.2f right %+.2f up %+.2f | client head centre in the server head capsule %d/%d (worst %.2f outside) | "
                 "eye diff pitch %.2f/%.2f yaw %.2f/%.2f | server eye pitch %.1f yaw_rel %.1f, head %.1f above origin | "
                 "head capsule centre: old %.2f/%.2f, tick pose %.2f/%.2f | tick pose (%d, fail %d, miss %d, age %.1f t): head %.2f/%.2f, "
                 "in the server capsule %d/%d, best %.2f at %+.1f t",
                 name.c_str(), g_ready ? "server ok" : g_why, a.samples, hn, a.netMiss, a.fail, a.mismatch, a.stale,
                 a.head.Avg(), a.head.Max(), a.neck.Avg(), a.neck.Max(), a.pelvis.Avg(), a.pelvis.Max(),
                 kBestWindow, a.best.Avg(), a.best.Max(), a.lag.Avg(), a.live.Avg(),
                 hn ? a.fwd / hn : 0.0, hn ? a.right / hn : 0.0, hn ? a.up / hn : 0.0, a.capIn, a.capN, a.outCap.Max(),
                 a.eyePitch.Avg(), a.eyePitch.Max(), a.eyeYaw.Avg(), a.eyeYaw.Max(), a.svPitch.Avg(), a.svYawRel.Avg(), a.svHeadH.Avg(),
                 a.cap.Avg(), a.cap.Max(), a.tpCap.Avg(), a.tpCap.Max(), a.tpN, a.tpFail, a.tpMiss, a.tpAge.Avg(),
                 a.tpHead.Avg(), a.tpHead.Max(), a.tpIn, a.tpCap.n, a.tpBest.Avg(), a.tpLag.Avg());
        return b;
    }

    inline const char* const kMetrics[] = {
        "bd_ok", "bd_samples", "bd_n", "bd_fail", "bd_mismatch", "bd_net_miss", "bd_stale",
        "bd_head_avg", "bd_head_max", "bd_neck_avg", "bd_neck_max", "bd_pelvis_avg", "bd_pelvis_max",
        "bd_best_head_avg", "bd_best_head_max", "bd_lag_avg", "bd_live_head_avg",
        "bd_head_fwd", "bd_head_right", "bd_head_up", "bd_head_in_pct", "bd_head_out_max",
        "bd_eye_pitch_diff_avg", "bd_eye_pitch_diff_max", "bd_eye_yaw_diff_avg", "bd_eye_yaw_diff_max",
        "bd_sv_pitch", "bd_sv_yaw_rel", "bd_sv_head_height",
        "bd_cap_avg", "bd_cap_max", "bd_tp_ok", "bd_tp_n", "bd_tp_fail", "bd_tp_miss", "bd_tp_head_avg", "bd_tp_head_max",
        "bd_tp_cap_avg", "bd_tp_cap_max", "bd_tp_head_in_pct", "bd_tp_best_head_avg", "bd_tp_lag_avg", "bd_tp_age_avg",
    };
    inline bool Known(const std::string& m) { for (auto* k : kMetrics) if (m == k) return true; return false; }

    // bd_* metrics (NaN = nothing measured: expect fails it as unavailable).
    inline bool Metric(const std::string& m, double& v) {
        if (m.compare(0, 3, "bd_") != 0) return false;
        const Acc& a = g_acc;
        const double nan = std::numeric_limits<double>::quiet_NaN();
        int hn = a.head.n;
        if (m == "bd_ok") v = g_ready ? 1.0 : 0.0;
        else if (m == "bd_samples") v = a.samples;
        else if (m == "bd_n") v = hn;
        else if (m == "bd_fail") v = a.fail;
        else if (m == "bd_mismatch") v = a.mismatch;
        else if (m == "bd_net_miss") v = a.netMiss;
        else if (m == "bd_stale") v = a.stale;
        else if (m == "bd_head_avg") v = a.head.Avg();
        else if (m == "bd_head_max") v = a.head.Max();
        else if (m == "bd_neck_avg") v = a.neck.Avg();
        else if (m == "bd_neck_max") v = a.neck.Max();
        else if (m == "bd_pelvis_avg") v = a.pelvis.Avg();
        else if (m == "bd_pelvis_max") v = a.pelvis.Max();
        else if (m == "bd_best_head_avg") v = a.best.Avg();
        else if (m == "bd_best_head_max") v = a.best.Max();
        else if (m == "bd_lag_avg") v = a.lag.Avg();
        else if (m == "bd_live_head_avg") v = a.live.Avg();
        else if (m == "bd_head_fwd") v = hn ? a.fwd / hn : nan;
        else if (m == "bd_head_right") v = hn ? a.right / hn : nan;
        else if (m == "bd_head_up") v = hn ? a.up / hn : nan;
        else if (m == "bd_head_in_pct") v = a.capN ? 100.0 * a.capIn / a.capN : nan;
        else if (m == "bd_head_out_max") v = a.outCap.Max();
        else if (m == "bd_eye_pitch_diff_avg") v = a.eyePitch.Avg();
        else if (m == "bd_eye_pitch_diff_max") v = a.eyePitch.Max();
        else if (m == "bd_eye_yaw_diff_avg") v = a.eyeYaw.Avg();
        else if (m == "bd_eye_yaw_diff_max") v = a.eyeYaw.Max();
        else if (m == "bd_sv_pitch") v = a.svPitch.Avg();
        else if (m == "bd_sv_yaw_rel") v = a.svYawRel.Avg();
        else if (m == "bd_sv_head_height") v = a.svHeadH.Avg();
        else if (m == "bd_cap_avg") v = a.cap.Avg();
        else if (m == "bd_cap_max") v = a.cap.Max();
        else if (m == "bd_tp_ok") v = TickPose::g_ok ? 1.0 : 0.0;
        else if (m == "bd_tp_n") v = a.tpN;
        else if (m == "bd_tp_fail") v = a.tpFail;
        else if (m == "bd_tp_miss") v = a.tpMiss;
        else if (m == "bd_tp_head_avg") v = a.tpHead.Avg();
        else if (m == "bd_tp_head_max") v = a.tpHead.Max();
        else if (m == "bd_tp_cap_avg") v = a.tpCap.Avg();
        else if (m == "bd_tp_cap_max") v = a.tpCap.Max();
        else if (m == "bd_tp_head_in_pct") v = a.tpCap.n ? 100.0 * a.tpIn / a.tpCap.n : nan;
        else if (m == "bd_tp_best_head_avg") v = a.tpBest.Avg();
        else if (m == "bd_tp_lag_avg") v = a.tpLag.Avg();
        else if (m == "bd_tp_age_avg") v = a.tpAge.Avg();
        else return false;
        return true;
    }
}}
