#pragma once
#include <string>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include "../features/World.hpp"
#include "../features/WorldScene.hpp"
#include "../offsets/Runtime.hpp"

// World visuals metrics for the test scripts (tests/scripts/world.txt, world_eject.txt;
// features/World.hpp), kept out of tests/Script.hpp (C1061) like tests/ScriptCounters.hpp:
// Script.hpp calls Wld::CaseStart at every case start and Wld::Metric first in MetricRaw.
//
// Ready / signatures:
//   world_light_ok     the light step hook verified (signature unique, body, RTTI vtables) and created
//   world_pp_ok        C_PostProcessingVolume exposure fields resolved by schema
//   world_on           a world setting is on now (night / fullbright / tint / exposure)
// Scene lights (counters since the case start unless "now"):
//   world_light_calls  hook calls; world_light_writes lights written; world_light_restores put back
//   world_lights_applied   lights holding our colour now (0 once off and seen again)
//   world_light_scale  the red scale the settings ask for now
//   world_light_ratio  last written red / its original (reads back the scaled value); NaN = no write yet
//   world_light_ratio_err  |ratio - scale| (the marker bits: <= ~1e-4)
//   world_vt_other / world_leftover / world_table_full / world_faults   lights skipped (other vtable,
//                      already marked = not an original, table full), writes that faulted
// Exposure (post-processing volumes):
//   world_pp_live      volumes in the map now (live scan); world_pp_tracked / world_pp_applied ours
//   world_pp_err       max |min / max exposure - what we wrote| over the applied volumes (NaN: none applied)
//   world_pp_exposure  the last exposure written
//   world_pp_marked    volumes (live scan) whose min and max still carry our marker: 0 = all put back
//   world_pp_restores / world_pp_restore_fail / world_pp_leftover   since the case start
// Cost:
//   world_us_avg / world_us_max   World::Frame per Present since the case start
//   world_hook_ns_avg  the hook's work per call that touched a light, since the case start
// Map geometry / sky / smoke (features/WorldScene.hpp; counters since the case start unless "now"):
//   world_agg_ok / world_mesh_ok / world_sky_ok / world_smoke_ok   that part verified and hooked
//   world_scene_scale  the red scale night / tint ask of the map's colour now
//   world_agg_calls / world_agg_fills / world_agg_records   aggregate steps seen while on, runs
//                      this hook scaled (once each), records scaled; world_agg_bad: a run out of
//                      the queue's bounds (skipped)
//   world_agg_err      max byte |last record written - its original x the scale now| (0 = exact;
//                      NaN: no run scaled since the case start)
//   world_mesh_calls / world_mesh_tinted / world_mesh_left   mesh draw calls while on, entries
//                      tinted, entries left alone (sky / sun / cloud / glass / ... by material name)
//   world_mesh_mat_other  entries whose material is not a CMaterial2 (left alone)
//   world_mesh_restore_fail  entry colours that did not go back after the draw (want 0)
//   world_mesh_err     as world_agg_err for the last mesh entry tinted
//   world_sky_scale    the red scale the sky gets now; world_sky_calls / _writes / _restores
//   world_sky_applied  sky objects holding our colour now; world_sky_ratio_err |written / original - scale|
//   world_sky_other / world_sky_full / world_sky_leftover   skipped (other vtable, table full,
//                      already marked = ours from an earlier copy); world_sky_marked: tracked sky
//                      objects still carrying our marker now
//   world_smoke_calls / world_smoke_skipped   smoke render calls, and the ones we returned from
//   world_scene_faults writes that faulted
namespace Tests { namespace Script { namespace Wld {

    struct Base {
        long calls = 0, writes = 0, restores = 0, vtOther = 0, leftover = 0, full = 0, faults = 0;
        long hookNs = 0, hookN = 0, ppRestores = 0, ppFail = 0, ppLeft = 0;
        double usSum = 0.0; long usN = 0;
        long aggCalls = 0, aggFills = 0, aggRecords = 0, aggBad = 0;
        long meshCalls = 0, meshTinted = 0, meshLeft = 0, meshOther = 0, meshFail = 0;
        long skyCalls = 0, skyWrites = 0, skyRestores = 0, skyOther = 0, skyFull = 0, skyLeft = 0;
        long smokeCalls = 0, smokeSkipped = 0, sceneFaults = 0;
    };
    inline Base g_base{};

    inline void CaseStart() {
        g_base.calls = World::g_lightCalls; g_base.writes = World::g_lightWrites; g_base.restores = World::g_lightRestores;
        g_base.vtOther = World::g_vtOther; g_base.leftover = World::g_leftover; g_base.full = World::g_tableFull;
        g_base.faults = World::g_faults; g_base.hookNs = World::g_hookNs; g_base.hookN = World::g_hookNsN;
        g_base.ppRestores = World::g_ppRestores; g_base.ppFail = World::g_ppRestoreFail; g_base.ppLeft = World::g_ppLeftover;
        g_base.usSum = World::g_frameUsSum; g_base.usN = World::g_frameN;
        World::g_frameUsMax = 0.0;
        g_base.aggCalls = WorldScene::g_aggCalls; g_base.aggFills = WorldScene::g_aggFills;
        g_base.aggRecords = WorldScene::g_aggRecords; g_base.aggBad = WorldScene::g_aggBad;
        g_base.meshCalls = WorldScene::g_meshCalls; g_base.meshTinted = WorldScene::g_meshTinted;
        g_base.meshLeft = WorldScene::g_meshLeft; g_base.meshOther = WorldScene::g_meshMatOther;
        g_base.meshFail = WorldScene::g_meshRestoreFail;
        g_base.skyCalls = WorldScene::g_skyCalls; g_base.skyWrites = WorldScene::g_skyWrites;
        g_base.skyRestores = WorldScene::g_skyRestores; g_base.skyOther = WorldScene::g_skyOther;
        g_base.skyFull = WorldScene::g_skyFull; g_base.skyLeft = WorldScene::g_skyLeftover;
        g_base.smokeCalls = WorldScene::g_smokeCalls; g_base.smokeSkipped = WorldScene::g_smokeSkipped;
        g_base.sceneFaults = WorldScene::g_faults;
    }

    // max byte difference between what was written and the original x the scale asked for now
    inline double ByteErr(uint32_t in, uint32_t out) {
        float s[3]; WorldScene::WorldScale(s);
        uint32_t want = WorldScene::ScaleRGBA(in, s);
        int m = 0;
        for (int i = 0; i < 4; ++i) m = (std::max)(m, abs((int)((want >> (8 * i)) & 0xFF) - (int)((out >> (8 * i)) & 0xFF)));
        return m;
    }
    inline double D(const std::atomic<long>& a, long base) { return (double)(a.load() - base); }

    inline double None() { return std::nan(""); }
    inline double F(uint32_t bits) { float f; memcpy(&f, &bits, 4); return f; }

    inline bool Metric(const std::string& m, double& v) {
        if (m.compare(0, 6, "world_") != 0) return false;
        uintptr_t client = Offsets::ClientBase();
        const Config& c = g_cfg;
        if (m == "world_light_ok") v = World::g_lightReady;
        else if (m == "world_pp_ok") v = World::g_ppReady;
        else if (m == "world_on") v = c.world_night || c.world_fullbright || c.world_tint || c.world_exposure || c.world_sky || c.world_nosmoke;
        else if (m == "world_light_calls") v = (double)(World::g_lightCalls - g_base.calls);
        else if (m == "world_light_writes") v = (double)(World::g_lightWrites - g_base.writes);
        else if (m == "world_light_restores") v = (double)(World::g_lightRestores - g_base.restores);
        else if (m == "world_lights_applied") v = (double)World::g_lightApplied.load();
        else if (m == "world_light_scale" || m == "world_light_ratio" || m == "world_light_ratio_err") {
            float s[3]; World::LightScale(s);
            double o = F(World::g_lastOrigR.load()), w = F(World::g_lastWrR.load());
            double ratio = (World::g_lightWrites - g_base.writes) > 0 && o != 0.0 ? w / o : None();
            v = m == "world_light_scale" ? (double)s[0] : m == "world_light_ratio" ? ratio : fabs(ratio - s[0]);
        }
        else if (m == "world_vt_other") v = (double)(World::g_vtOther - g_base.vtOther);
        else if (m == "world_leftover") v = (double)(World::g_leftover - g_base.leftover);
        else if (m == "world_table_full") v = (double)(World::g_tableFull - g_base.full);
        else if (m == "world_faults") v = (double)(World::g_faults - g_base.faults);
        else if (m == "world_pp_live") v = World::VolumesLive(client);
        else if (m == "world_pp_tracked") v = World::VolumesTracked();
        else if (m == "world_pp_applied") v = World::VolumesApplied();
        else if (m == "world_pp_err") { double e = World::VolumeErr(client); v = e < 0.0 ? None() : e; }
        else if (m == "world_pp_exposure") v = World::LastExposure();
        else if (m == "world_pp_marked") v = World::VolumesMarked(client);
        else if (m == "world_pp_restores") v = (double)(World::g_ppRestores - g_base.ppRestores);
        else if (m == "world_pp_restore_fail") v = (double)(World::g_ppRestoreFail - g_base.ppFail);
        else if (m == "world_pp_leftover") v = (double)(World::g_ppLeftover - g_base.ppLeft);
        else if (m == "world_us_avg") { long n = World::g_frameN - g_base.usN; v = n > 0 ? (World::g_frameUsSum - g_base.usSum) / n : None(); }
        else if (m == "world_us_max") v = World::g_frameUsMax;
        else if (m == "world_hook_ns_avg") { long n = World::g_hookNsN - g_base.hookN; v = n > 0 ? (double)(World::g_hookNs - g_base.hookNs) / n : None(); }
        // map geometry / sky / smoke (features/WorldScene.hpp)
        else if (m == "world_agg_ok") v = WorldScene::g_aggReady;
        else if (m == "world_mesh_ok") v = WorldScene::g_meshReady;
        else if (m == "world_sky_ok") v = WorldScene::g_skyReady;
        else if (m == "world_smoke_ok") v = WorldScene::g_smokeReady;
        else if (m == "world_scene_scale") { float s[3]; WorldScene::WorldScale(s); v = s[0]; }
        else if (m == "world_agg_calls") v = D(WorldScene::g_aggCalls, g_base.aggCalls);
        else if (m == "world_agg_fills") v = D(WorldScene::g_aggFills, g_base.aggFills);
        else if (m == "world_agg_records") v = D(WorldScene::g_aggRecords, g_base.aggRecords);
        else if (m == "world_agg_bad") v = D(WorldScene::g_aggBad, g_base.aggBad);
        else if (m == "world_agg_err")
            v = WorldScene::g_aggFills - g_base.aggFills > 0 ? ByteErr(WorldScene::g_aggLastIn, WorldScene::g_aggLastOut) : None();
        else if (m == "world_mesh_calls") v = D(WorldScene::g_meshCalls, g_base.meshCalls);
        else if (m == "world_mesh_tinted") v = D(WorldScene::g_meshTinted, g_base.meshTinted);
        else if (m == "world_mesh_left") v = D(WorldScene::g_meshLeft, g_base.meshLeft);
        else if (m == "world_mesh_mat_other") v = D(WorldScene::g_meshMatOther, g_base.meshOther);
        else if (m == "world_mesh_restore_fail") v = D(WorldScene::g_meshRestoreFail, g_base.meshFail);
        else if (m == "world_mesh_err")
            v = WorldScene::g_meshTinted - g_base.meshTinted > 0 ? ByteErr(WorldScene::g_meshLastIn, WorldScene::g_meshLastOut) : None();
        else if (m == "world_sky_scale") { float s[3]; WorldScene::SkyScale(s); v = s[0]; }
        else if (m == "world_sky_calls") v = D(WorldScene::g_skyCalls, g_base.skyCalls);
        else if (m == "world_sky_writes") v = D(WorldScene::g_skyWrites, g_base.skyWrites);
        else if (m == "world_sky_restores") v = D(WorldScene::g_skyRestores, g_base.skyRestores);
        else if (m == "world_sky_applied") v = (double)WorldScene::g_skyApplied.load();
        else if (m == "world_sky_other") v = D(WorldScene::g_skyOther, g_base.skyOther);
        else if (m == "world_sky_full") v = D(WorldScene::g_skyFull, g_base.skyFull);
        else if (m == "world_sky_leftover") v = D(WorldScene::g_skyLeftover, g_base.skyLeft);
        else if (m == "world_sky_marked") v = WorldScene::SkyMarked();
        else if (m == "world_sky_ratio_err") {
            float s[3]; WorldScene::SkyScale(s);
            double o = F(WorldScene::g_skyLastOrigR.load()), w = F(WorldScene::g_skyLastWrR.load());
            v = WorldScene::g_skyWrites - g_base.skyWrites > 0 && o != 0.0 ? fabs(w / o - s[0]) : None();
        }
        else if (m == "world_smoke_calls") v = D(WorldScene::g_smokeCalls, g_base.smokeCalls);
        else if (m == "world_smoke_skipped") v = D(WorldScene::g_smokeSkipped, g_base.smokeSkipped);
        else if (m == "world_scene_faults") v = D(WorldScene::g_faults, g_base.sceneFaults);
        else return false;
        return true;
    }

}}}
