#pragma once
#include <string>
#include <cmath>
#include <cstring>
#include "../features/World.hpp"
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
namespace Tests { namespace Script { namespace Wld {

    struct Base {
        long calls = 0, writes = 0, restores = 0, vtOther = 0, leftover = 0, full = 0, faults = 0;
        long hookNs = 0, hookN = 0, ppRestores = 0, ppFail = 0, ppLeft = 0;
        double usSum = 0.0; long usN = 0;
    };
    inline Base g_base{};

    inline void CaseStart() {
        g_base.calls = World::g_lightCalls; g_base.writes = World::g_lightWrites; g_base.restores = World::g_lightRestores;
        g_base.vtOther = World::g_vtOther; g_base.leftover = World::g_leftover; g_base.full = World::g_tableFull;
        g_base.faults = World::g_faults; g_base.hookNs = World::g_hookNs; g_base.hookN = World::g_hookNsN;
        g_base.ppRestores = World::g_ppRestores; g_base.ppFail = World::g_ppRestoreFail; g_base.ppLeft = World::g_ppLeftover;
        g_base.usSum = World::g_frameUsSum; g_base.usN = World::g_frameN;
        World::g_frameUsMax = 0.0;
    }

    inline double None() { return std::nan(""); }
    inline double F(uint32_t bits) { float f; memcpy(&f, &bits, 4); return f; }

    inline bool Metric(const std::string& m, double& v) {
        if (m.compare(0, 6, "world_") != 0) return false;
        uintptr_t client = Offsets::ClientBase();
        const Config& c = g_cfg;
        if (m == "world_light_ok") v = World::g_lightReady;
        else if (m == "world_pp_ok") v = World::g_ppReady;
        else if (m == "world_on") v = c.world_night || c.world_fullbright || c.world_tint || c.world_exposure;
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
        else return false;
        return true;
    }

}}}
