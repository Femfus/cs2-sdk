#pragma once
#include <memory>
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <cmath>
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"
#include "../math/Vector.hpp"
#include "../debug/Log.hpp"
#include "EntityList.hpp"

// Bones and hitboxes by name (ROADMAP R2).
//
// A player's scene node is a CSkeletonInstance. From it:
//   node + m_modelState (0x140)                    CModelState
//   modelState + m_pBoneData (0x80)                CTransform[] in world space, 0x20 each:
//                                                  vec4 position, then a quaternion (x y z w)
//   modelState + m_hModel (0xA0, schema)           model handle; *handle is the CModel*
// The CModel holds the bone names and parents, so the index of "head_0" is looked up
// by name once per model instead of being a constant that breaks on the next model change.
//
// CModel layout (client.dll build 2000951). The bone accessors take CModel + 0x130 (the
// skeleton part of the model) and read, relative to that:
//   +0x38 const char** names   (GetBoneName    client+0x1773FC0)
//   +0x48 int32        count   (GetNumBones    client+0x1772A6B, and both accessors' bound)
//   +0x50 int16*       parents (GetBoneParent  client+0x1775E10)
// Init() re-reads these three displacements from the accessors' code at injection, so a
// layout change follows along or, if the code isn't found, we fall back to the old
// hardcoded indices with a warning (fail closed: nothing reads the model then).
namespace MO {   // CModel offsets
    inline uintptr_t kSkelBase = 0x130;   // the accessors are called with CModel + 0x130
    inline uintptr_t names     = 0x168;   // const char*[count]
    inline uintptr_t count     = 0x178;   // int32
    inline uintptr_t parents   = 0x180;   // int16[count]
    // Hitboxes (read by the routine at client+0x1774B60 that looks a hitbox set up by hash):
    inline uintptr_t meshCount = 0x70;    // int32
    inline uintptr_t meshes    = 0x78;    // CRenderMesh*[meshCount]
    // per mesh: an array of hitbox-set elements, 0x48 bytes each
    inline uintptr_t meshSetsValid = 0x164;   // (value & 0x7FFFFFFF) == 0 means "no sets"
    inline uintptr_t meshSets      = 0x168;   // element*
    inline uintptr_t meshSetCount  = 0x174;   // int32
    // per element (the CHitBoxSet starts at +0x18)
    inline uintptr_t setName   = 0x18;    // CUtlString (char*)
    inline uintptr_t setHash   = 0x20;    // uint32
    inline uintptr_t setCount  = 0x28;    // int32  (CUtlVector<CHitBox>)
    inline uintptr_t setBoxes  = 0x30;    // CHitBox*
    constexpr uintptr_t kSetStride = 0x48;
    // CHitBox, 0x70 bytes
    constexpr uintptr_t kBoxStride = 0x70;
    inline uintptr_t hbName    = 0x00;    // CUtlString
    inline uintptr_t hbBone    = 0x10;    // CUtlString m_sBoneName
    inline uintptr_t hbMin     = 0x18;    // Vector m_vMinBounds
    inline uintptr_t hbMax     = 0x24;    // Vector m_vMaxBounds
    inline uintptr_t hbRadius  = 0x30;    // float  m_flShapeRadius
    inline uintptr_t hbGroup   = 0x38;    // int32  m_nGroupId
    inline uintptr_t hbShape   = 0x3C;    // uint8  m_nShapeType
}

namespace Skeleton {

    // The bones the SDK uses, by name. Order = the Id enum.
    enum Id {
        Head, Neck, Spine3, Spine2, Spine1, Pelvis,
        ArmUpperL, ArmLowerL, HandL, ArmUpperR, ArmLowerR, HandR,
        LegUpperL, LegLowerL, AnkleL, LegUpperR, LegLowerR, AnkleR,
        Count
    };
    inline const char* const kNames[Count] = {
        "head_0", "neck_0", "spine_3", "spine_2", "spine_1", "pelvis",
        "arm_upper_L", "arm_lower_L", "hand_L", "arm_upper_R", "arm_lower_R", "hand_R",
        "leg_upper_L", "leg_lower_L", "ankle_L", "leg_upper_R", "leg_lower_R", "ankle_R",
    };
    // Fallback when the model can't be read: the indices every agent model had in build
    // 2000951 (all 78 share the first 23 bones: 0 root_motion 1 pelvis 2 spine_0 3 spine_1
    // 4 spine_2 5 spine_3 6 neck_0 7 head_0 8 clavicle_L 9..11 left arm 12 clavicle_R
    // 13..15 right arm 16 jiggle_primary 17..19 left leg 20..22 right leg).
    inline constexpr int kFallback[Count] = {
        7, 6, 5, 4, 3, 1,
        9, 10, 11, 13, 14, 15,
        17, 18, 19, 20, 21, 22,
    };

    // Lines drawn by the skeleton ESP.
    inline constexpr int kPairs[][2] = {
        { Head, Neck }, { Neck, Spine3 }, { Spine3, Spine2 }, { Spine2, Spine1 }, { Spine1, Pelvis },
        { Spine3, ArmUpperL }, { ArmUpperL, ArmLowerL }, { ArmLowerL, HandL },
        { Spine3, ArmUpperR }, { ArmUpperR, ArmLowerR }, { ArmLowerR, HandR },
        { Pelvis, LegUpperL }, { LegUpperL, LegLowerL }, { LegLowerL, AnkleL },
        { Pelvis, LegUpperR }, { LegUpperR, LegLowerR }, { LegLowerR, AnkleR },
    };
    inline constexpr int kPairCount = sizeof(kPairs) / sizeof(kPairs[0]);

    constexpr int kMaxBones   = 256;   // sanity bound on a model's bone count
    constexpr int kMaxRead    = 128;   // most bones copied per player (4 KB)
    constexpr int kMaxSets    = 4;
    constexpr int kMaxBoxes   = 32;

    struct Hitbox {
        char    name[24];
        int16_t bone;       // index in the model, -1 if the bone name isn't found
        uint8_t shape;
        int32_t group;
        float   radius;
        Vector3 mins, maxs; // capsule end points (bone space, see DrawHitboxes)
    };
    struct HitboxSet {
        char     name[24];
        uint32_t hash;
        int      count;
        Hitbox box[kMaxBoxes];
    };

    // One entry per CModel seen. Keyed by the pointer, and re-checked against the model's
    // bone count and name array so a freed and reused address doesn't match a stale entry.
    struct Model {
        uintptr_t ptr;
        uintptr_t names;
        int       numBones;
        bool      byName;          // false: the fallback indices are used
        int16_t   idx[Count];
        int       maxIdx;          // highest index in idx (bounds the per-player block read)
        int       setCount;
        HitboxSet sets[kMaxSets];
        int       maxBoxBone;
    };

    constexpr int kCacheSize = 16;
    inline Model   g_cache[kCacheSize];
    inline int     g_used  = 0;
    inline int     g_next  = 0;     // round-robin slot to replace when full
    inline SRWLOCK g_lock  = SRWLOCK_INIT;   // render thread (ESP) and game thread (aimbot)

    inline bool g_ok = false;       // CModel offsets verified at injection
    inline long g_models = 0;       // models read since the last map change (debug line)
    inline long g_missing = 0;      // wanted names not found, summed over those models
    inline bool g_drawHitboxes = false;   // debug draw, PAGE UP toggles (debug builds)

    // ---- SEH-safe helpers (no C++ objects in these, so __try is allowed) ----
    inline bool SafeCopy(void* dst, uintptr_t src, size_t n) {
        if (src < 0x10000) return false;
        __try { memcpy(dst, reinterpret_cast<const void*>(src), n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    // Copies a C string (truncated, always terminated). False if unreadable or empty.
    inline bool SafeStr(uintptr_t p, char* out, size_t cap) {
        out[0] = 0;
        if (p < 0x10000) return false;
        __try {
            size_t i = 0;
            const char* s = reinterpret_cast<const char*>(p);
            for (; i + 1 < cap && s[i]; ++i) {
                unsigned char c = (unsigned char)s[i];
                out[i] = (c < 0x20 || c > 0x7E) ? '?' : (char)c;
            }
            out[i] = 0;
            return i > 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
    }

    // ---- init: verify the CModel offsets from the game's own accessors ----
    inline void Init() {
        g_ok = false;
        // GetBoneName / GetBoneParent: test edx,edx ; js ; cmp edx,[rcx+COUNT] ; jge ;
        // mov rax,[rcx+ARRAY] ; movsxd rdx,edx ; then the element read. COUNT is the byte
        // at +6, ARRAY the byte at +12. The literal pattern is tried first, then the same
        // with both displacements wildcarded (must then match exactly once).
        struct Acc { const char* exact; const char* loose; uintptr_t* slot; const char* what; };
        const Acc acc[] = {
            { "85 D2 78 ? 3B 51 48 7D ? 48 8B 41 38 48 63 D2 48 8B 0C D0",
              "85 D2 78 ? 3B 51 ? 7D ? 48 8B 41 ? 48 63 D2 48 8B 0C D0", &MO::names,   "GetBoneName" },
            { "85 D2 78 ? 3B 51 48 7D ? 48 8B 41 50 48 63 D2 0F BF 04 50",
              "85 D2 78 ? 3B 51 ? 7D ? 48 8B 41 ? 48 63 D2 0F BF 04 50", &MO::parents, "GetBoneParent" },
        };
        uintptr_t count[2] = {};
        for (int i = 0; i < 2; ++i) {
            uintptr_t m = Pattern::Find("client.dll", acc[i].exact);
            if (!m && Pattern::Count("client.dll", acc[i].loose, 2) == 1) m = Pattern::Find("client.dll", acc[i].loose);
            if (!m) {
                Log::Warn("[skeleton] %s not found: bones use the built-in indices", acc[i].what);
                return;
            }
            count[i]     = MO::kSkelBase + Read<uint8_t>(m + 6);
            *acc[i].slot = MO::kSkelBase + Read<uint8_t>(m + 12);
            Log::Info("[skeleton] %-13s client+0x%llX  count +0x%llX  array +0x%llX",
                      acc[i].what, (unsigned long long)(m - Offsets::ClientBase()),
                      (unsigned long long)count[i], (unsigned long long)*acc[i].slot);
        }
        if (count[0] != count[1]) {
            Log::Warn("[skeleton] the accessors disagree on the bone count offset: built-in indices");
            return;
        }
        MO::count = count[0];

        // LookupBone(node, name) reads the model handle at [node + X]; X must equal
        // m_modelState + m_hModel or our path to the model is wrong.
        if (uintptr_t m = Pattern::Find("client.dll",
                "40 53 48 83 EC 20 48 8B C2 48 8B D9 48 85 D2 74 ? 80 3A 00 74 ? BA 26 59 41 31")) {
            uint32_t x = Read<uint32_t>(m + 0x2A);
            uintptr_t want = EO::m_modelState + EO::m_hModel;
            if (x != want) {
                Log::Warn("[skeleton] LookupBone reads the model at node+0x%X, expected 0x%llX: built-in indices",
                          x, (unsigned long long)want);
                return;
            }
            Log::Info("[skeleton] LookupBone      client+0x%llX  model handle at node+0x%X (= modelState + m_hModel)",
                      (unsigned long long)(m - Offsets::ClientBase()), x);
        } else {
            Log::Warn("[skeleton] LookupBone not found: model handle offset unchecked (schema value used)");
        }
        g_ok = true;
        Log::Ok("[skeleton] CModel offsets verified: names +0x%llX count +0x%llX parents +0x%llX",
                (unsigned long long)MO::names, (unsigned long long)MO::count, (unsigned long long)MO::parents);
    }

    // ---- model access ----
    inline uintptr_t Node(uintptr_t pawn) { return pawn ? Read<uintptr_t>(pawn + EO::m_pGameSceneNode) : 0; }

    // Re-read every time: a player's model changes on respawn, team or agent switch.
    inline uintptr_t ModelOf(uintptr_t node) {
        if (!node) return 0;
        uintptr_t handle = Read<uintptr_t>(node + EO::m_modelState + EO::m_hModel);
        return handle ? Read<uintptr_t>(handle) : 0;
    }

    // Index of a bone by name (case-insensitive), or -1. Walks the name array.
    inline int FindBone(uintptr_t model, uintptr_t names, int numBones, const char* want) {
        char buf[64];
        for (int i = 0; i < numBones; ++i)
            if (SafeStr(Read<uintptr_t>(names + 8ull * i), buf, sizeof(buf)) && !_stricmp(buf, want)) return i;
        (void)model;
        return -1;
    }

    inline const char* BoneName(const Model& m, int i, char* buf, size_t cap) {
        if (i < 0 || i >= m.numBones || !SafeStr(Read<uintptr_t>(m.names + 8ull * i), buf, cap)) {
            snprintf(buf, cap, "#%d", i);
        }
        return buf;
    }

    // Hitbox sets of a model: logged once and kept for the debug draw / later multipoint.
    inline void ReadHitboxes(Model& m) {
        m.setCount = 0; m.maxBoxBone = -1;
        int meshes = Read<int32_t>(m.ptr + MO::meshCount);
        uintptr_t arr = Read<uintptr_t>(m.ptr + MO::meshes);
        if (meshes <= 0 || meshes > 16 || !arr) {
            Log::Warn("[skeleton]   hitboxes: mesh count %d / array %p implausible", meshes, (void*)arr);
            return;
        }
        for (int mi = 0; mi < meshes && m.setCount < kMaxSets; ++mi) {
            uintptr_t mesh = Read<uintptr_t>(arr + 8ull * mi);
            if (!mesh || !(Read<uint32_t>(mesh + MO::meshSetsValid) & 0x7FFFFFFF)) continue;
            uintptr_t el = Read<uintptr_t>(mesh + MO::meshSets);
            int n = Read<int32_t>(mesh + MO::meshSetCount);
            if (!el || n <= 0 || n > 16) continue;
            for (int si = 0; si < n && m.setCount < kMaxSets; ++si) {
                uintptr_t e = el + MO::kSetStride * si;
                HitboxSet& s = m.sets[m.setCount];
                SafeStr(Read<uintptr_t>(e + MO::setName), s.name, sizeof(s.name));
                uint32_t hash = Read<uint32_t>(e + MO::setHash);
                // Every mesh (LOD) of a player model carries the same "cstrike" set: keep
                // each set once, by name hash.
                bool dup = false;
                for (int k = 0; k < m.setCount; ++k) dup |= m.sets[k].hash == hash;
                if (dup) { Log::Info("[skeleton]   mesh %d set %d \"%s\": same as an earlier mesh", mi, si, s.name); continue; }
                s.hash = hash;
                int boxes = Read<int32_t>(e + MO::setCount);
                uintptr_t hb = Read<uintptr_t>(e + MO::setBoxes);
                if (boxes <= 0 || boxes > 64 || !hb) {
                    Log::Warn("[skeleton]   mesh %d set %d \"%s\": %d hitboxes at %p, skipped", mi, si, s.name, boxes, (void*)hb);
                    continue;
                }
                Log::Info("[skeleton]   mesh %d set %d \"%s\" hash 0x%08X: %d hitboxes", mi, si, s.name, hash, boxes);
                s.count = 0;
                for (int b = 0; b < boxes && s.count < kMaxBoxes; ++b) {
                    uintptr_t h = hb + MO::kBoxStride * b;
                    Hitbox& x = s.box[s.count++];
                    char bone[64];
                    SafeStr(Read<uintptr_t>(h + MO::hbName), x.name, sizeof(x.name));
                    SafeStr(Read<uintptr_t>(h + MO::hbBone), bone, sizeof(bone));
                    x.bone   = (int16_t)FindBone(m.ptr, m.names, m.numBones, bone);
                    x.mins   = Read<Vector3>(h + MO::hbMin);
                    x.maxs   = Read<Vector3>(h + MO::hbMax);
                    x.radius = Read<float>(h + MO::hbRadius);
                    x.group  = Read<int32_t>(h + MO::hbGroup);
                    x.shape  = Read<uint8_t>(h + MO::hbShape);
                    if (x.bone > m.maxBoxBone) m.maxBoxBone = x.bone;
                    Log::Info("[skeleton]     %-14s bone %-12s (%3d) r=%.2f min=(%.2f %.2f %.2f) max=(%.2f %.2f %.2f) shape=%u group=%d",
                              x.name, bone, x.bone, x.radius, x.mins.x, x.mins.y, x.mins.z,
                              x.maxs.x, x.maxs.y, x.maxs.z, x.shape, x.group);
                }
                ++m.setCount;
            }
        }
        if (!m.setCount) Log::Warn("[skeleton]   no hitbox sets found");
    }

    // Reads a new model's bone indices by name into m (not in the cache yet, so no lock:
    // the hundred-odd name reads and log lines used to stall the other thread's lookups).
    // Returns the number of wanted names that were not found.
    inline int Fill(Model& m, uintptr_t model, uintptr_t names, int numBones) {
        m.ptr = model; m.names = names; m.numBones = numBones;
        m.byName = true; m.maxIdx = 0; m.setCount = 0; m.maxBoxBone = -1;
        int missing = 0;
        char line[512]; int len = 0;
        for (int k = 0; k < Count; ++k) {
            int i = FindBone(model, names, numBones, kNames[k]);
            if (i < 0) {   // not drawn: a fallback index points at an unrelated bone on a non-standard model
                ++missing;
                Log::Warn("[skeleton]   bone \"%s\" not in model %p: skipped", kNames[k], (void*)model);
            }
            m.idx[k] = (int16_t)i;
            if (i > m.maxIdx) m.maxIdx = i;
            if (len < (int)sizeof(line) - 32) len += snprintf(line + len, sizeof(line) - len, " %s=%d", kNames[k], i);
        }
        if (m.idx[Head] < 0) m.byName = false;   // no head_0: not a model we can read, the fallback indices

        char parent[64] = "?";
        int16_t p = -1;
        if (m.idx[Head] >= 0) {
            p = Read<int16_t>(Read<uintptr_t>(model + MO::parents) + 2ull * m.idx[Head]);
            BoneName(m, p, parent, sizeof(parent));
        }
        Log::Info("[skeleton] model %p: %d bones, %d/%d named bones found, parent(head_0)=%s (%d)",
                  (void*)model, numBones, Count - missing, Count, parent, p);
        Log::Info("[skeleton]  %s", line);
        ReadHitboxes(m);
        return missing;
    }

    // Cached entry for a model, adding it on first sight. Returns a copy of the fields the
    // caller needs, so nothing points into the cache after the lock is released.
    struct View {
        bool      valid = false;
        bool      byName = false;
        int       numBones = 0;
        int       maxIdx = 0;
        int16_t   idx[Count] = {};
    };

    inline Model* FindLocked(uintptr_t model, uintptr_t names, int numBones) {
        for (int i = 0; i < g_used; ++i)
            if (g_cache[i].ptr == model && g_cache[i].names == names && g_cache[i].numBones == numBones)
                return &g_cache[i];
        return nullptr;
    }

    // Looks the model up (adding it if new) and calls fn(const Model&) under the lock.
    template<typename Fn>
    inline bool WithModel(uintptr_t model, Fn&& fn) {
        if (!g_ok || !model) return false;
        uintptr_t names = Read<uintptr_t>(model + MO::names);
        int numBones    = Read<int32_t>(model + MO::count);
        if (!names || numBones <= 0 || numBones > kMaxBones) return false;

        AcquireSRWLockShared(&g_lock);
        Model* m = FindLocked(model, names, numBones);
        if (m) { fn(*m); ReleaseSRWLockShared(&g_lock); return true; }
        ReleaseSRWLockShared(&g_lock);

        // read it outside the lock, insert under it (rare: once per model per map)
        std::unique_ptr<Model> fresh(new Model());
        int missing = Fill(*fresh, model, names, numBones);

        AcquireSRWLockExclusive(&g_lock);
        m = FindLocked(model, names, numBones);   // the other thread may have added it meanwhile
        if (!m) {
            int slot = g_used < kCacheSize ? g_used++ : (g_next++ % kCacheSize);
            m = &g_cache[slot];
            *m = *fresh;
            g_missing += missing;
            ++g_models;
        }
        fn(*m);
        ReleaseSRWLockExclusive(&g_lock);
        return true;
    }

    inline View ForPawn(uintptr_t pawn) {
        View v;
        WithModel(ModelOf(Node(pawn)), [&](const Model& m) {
            v.valid = true; v.byName = m.byName; v.numBones = m.numBones; v.maxIdx = m.maxIdx;
            memcpy(v.idx, m.idx, sizeof(v.idx));
        });
        if (!v.valid || !v.byName) {      // model not readable: the old hardcoded indices
            for (int k = 0; k < Count; ++k) v.idx[k] = (int16_t)kFallback[k];
            v.maxIdx = 22; v.numBones = 0;
        }
        return v;
    }

    // Clear the cache when the map changes (models are unloaded and their memory reused).
    // The local pawn pointer changes on every map load; it does not always go to 0 first
    // (a `map` reload kept the old pointer through the loading screen), so any change
    // clears. Re-reading a model costs about a hundred name reads. Render thread, per frame.
    // A death and respawn keeps the pointer (checked: same pawn and models=1 across `kill`),
    // so this does not fire per life.
    inline void Frame(uintptr_t localPawn) {
        static uintptr_t s_last = 0;
        if (localPawn != s_last) {
            AcquireSRWLockExclusive(&g_lock);
            g_used = 0; g_next = 0; g_models = 0; g_missing = 0;
            ReleaseSRWLockExclusive(&g_lock);
            s_last = localPawn;
        }
    }

    // ---- bone positions ----
    struct Transform { float px, py, pz, pw; float qx, qy, qz, qw; };   // CTransform, 0x20

    // All the named bones of one player, from one block read of the bone array (ROADMAP O5).
    struct Pose {
        Vector3 pos[Count];
        bool    ok[Count];
        int     valid;
    };

    inline uintptr_t BoneArray(uintptr_t node) {
        return node ? Read<uintptr_t>(node + EO::m_modelState + EO::m_pBoneData) : 0;
    }

    inline bool ReadBones(uintptr_t pawn, Pose& out) {
        memset(&out, 0, sizeof(out));
        View v = ForPawn(pawn);
        uintptr_t arr = BoneArray(Node(pawn));
        if (!arr) return false;
        int n = v.maxIdx + 1;
        if (v.numBones && n > v.numBones) n = v.numBones;
        if (n <= 0 || n > kMaxRead) return false;
        Transform t[kMaxRead];
        if (!SafeCopy(t, arr, sizeof(Transform) * n)) return false;
        for (int k = 0; k < Count; ++k) {
            int i = v.idx[k];
            if (i < 0 || i >= n) continue;
            out.pos[k] = { t[i].px, t[i].py, t[i].pz };
            out.ok[k]  = !out.pos[k].IsZero() && std::isfinite(out.pos[k].x) &&
                         std::isfinite(out.pos[k].y) && std::isfinite(out.pos[k].z);
            out.valid += out.ok[k];
        }
        return out.valid > 0;
    }

    // One bone (the aimbot's head).
    inline bool BonePos(uintptr_t pawn, Id id, Vector3& out) {
        View v = ForPawn(pawn);
        int i = v.idx[id];
        if (i < 0 || (v.numBones && i >= v.numBones)) return false;
        uintptr_t arr = BoneArray(Node(pawn));
        if (!arr) return false;
        Transform t;
        if (!SafeCopy(&t, arr + sizeof(Transform) * i, sizeof(t))) return false;
        out = { t.px, t.py, t.pz };
        return !out.IsZero() && std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
    }

    // ---- hitboxes ----
    // Rotate v by the unit quaternion q (x y z w).
    inline Vector3 Rotate(const Transform& t, const Vector3& v) {
        Vector3 u(t.qx, t.qy, t.qz);
        float s = t.qw;
        Vector3 c(u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x);
        return u * (2.f * u.Dot(v)) + v * (s * s - u.Dot(u)) + c * (2.f * s);
    }

    struct Capsule { Vector3 a, b; float radius; uint8_t shape; int group; char name[24]; };

    // World-space capsules of a pawn's hitbox set (m_nHitboxSet, else the first set).
    // Assumes min/max are bone-space end points: the debug draw is how that was checked.
    inline int HitboxPoints(uintptr_t pawn, Capsule* out, int cap) {
        uintptr_t node = Node(pawn);
        uintptr_t arr  = BoneArray(node);
        if (!arr) return 0;
        int setIdx = Read<uint8_t>(node + EO::m_nHitboxSet);
        static bool s_logged = false;
        if (!s_logged) { s_logged = true; Log::Info("[skeleton] m_nHitboxSet of the first player drawn: %d", setIdx); }
        HitboxSet set; set.count = 0;
        int numBones = 0;
        WithModel(ModelOf(node), [&](const Model& m) {
            if (!m.setCount) return;
            const HitboxSet& s = m.sets[setIdx < m.setCount ? setIdx : 0];
            memcpy(&set, &s, sizeof(set));
            numBones = m.numBones;
        });
        int n = 0;
        for (int i = 0; i < set.count && n < cap; ++i) {
            const Hitbox& h = set.box[i];
            if (h.bone < 0 || h.bone >= numBones) continue;
            Transform t;
            if (!SafeCopy(&t, arr + sizeof(Transform) * h.bone, sizeof(t))) continue;
            Vector3 o(t.px, t.py, t.pz);
            Capsule& c = out[n++];
            c.a = o + Rotate(t, h.mins);
            c.b = o + Rotate(t, h.maxs);
            c.radius = h.radius; c.shape = h.shape; c.group = h.group;
            memcpy(c.name, h.name, sizeof(c.name));
        }
        return n;
    }

    // ---- per-tick capsule cache (game thread only) ----
    // HitboxPoints copies the hitbox set under the model lock and reads each bone with SEH;
    // the ragebot asks for the same pawn's capsules many times a tick (BuildPoints per phase,
    // the hit chance per evaluation, the seed, BetterPoint, the visibility check). The
    // capsules of one (pawn, tick, bone array) are computed once and copied out after that.
    // The bones only move between ticks for these callers (they decide on the tick's first
    // CreateMove call), so the cache is keyed by the tick. Not for the render thread (ESP):
    // it reads HitboxPoints itself, with interpolated bones per frame.
    struct TickCaps {
        uintptr_t pawn = 0, bones = 0;
        int       tick = -1, n = 0;
        Capsule   caps[kMaxBoxes];
    };
    constexpr int kTickCaps = 16;
    inline TickCaps      g_tickCaps[kTickCaps];
    inline int           g_tickCapsNext = 0;
    inline volatile LONG g_capsHits = 0, g_capsMisses = 0;   // debug: cache hits / fills

    // Backtrack (features/Records.hpp): while set, HitboxPointsAt (tick >= 0) gives this pawn
    // the capsules of an older record instead of its bones now. Game thread only; set and
    // cleared inside one ragebot decision.
    struct CapsOverride { uintptr_t pawn = 0; int n = 0; const Capsule* caps = nullptr; };
    inline CapsOverride g_capsOverride{};

    // Tick poses (rage_tickpose, features/Records.hpp + TickPose.hpp): while g_livePoseOn, a
    // pawn's capsules for the ragebot (tick >= 0) are its newest tick record's instead of the
    // rendered bones. Set per decision tick by Records::Capture, game thread only.
    inline CapsOverride g_livePose[65]{};
    inline bool         g_livePoseOn = false;

    // HitboxPoints through the cache. tick < 0: no caching.
    inline int HitboxPointsAt(uintptr_t pawn, int tick, Capsule* out, int cap) {
        if (tick >= 0 && pawn && pawn == g_capsOverride.pawn && g_capsOverride.caps) {
            int n = g_capsOverride.n < cap ? g_capsOverride.n : cap;
            memcpy(out, g_capsOverride.caps, sizeof(Capsule) * (size_t)(n > 0 ? n : 0));
            return n;
        }
        if (tick >= 0 && pawn && g_livePoseOn) {
            for (const CapsOverride& lp : g_livePose) {
                if (lp.pawn != pawn || !lp.caps) continue;
                int n = lp.n < cap ? lp.n : cap;
                memcpy(out, lp.caps, sizeof(Capsule) * (size_t)(n > 0 ? n : 0));
                return n;
            }
        }
        if (tick < 0 || !pawn) return HitboxPoints(pawn, out, cap);
        uintptr_t bones = BoneArray(Node(pawn));
        if (!bones) return 0;
        for (TickCaps& e : g_tickCaps) {
            if (e.pawn != pawn || e.tick != tick || e.bones != bones) continue;
            int n = e.n < cap ? e.n : cap;
            memcpy(out, e.caps, sizeof(Capsule) * (size_t)n);
            InterlockedIncrement(&g_capsHits);
            return n;
        }
        // a slot of an older tick first, else round robin
        TickCaps* slot = nullptr;
        for (TickCaps& e : g_tickCaps) if (e.tick != tick) { slot = &e; break; }
        if (!slot) slot = &g_tickCaps[g_tickCapsNext++ % kTickCaps];
        slot->n = HitboxPoints(pawn, slot->caps, kMaxBoxes);
        slot->pawn = pawn; slot->tick = tick; slot->bones = bones;
        InterlockedIncrement(&g_capsMisses);
        int n = slot->n < cap ? slot->n : cap;
        memcpy(out, slot->caps, sizeof(Capsule) * (size_t)n);
        return n;
    }
}
