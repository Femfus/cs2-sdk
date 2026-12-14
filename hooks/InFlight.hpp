#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdio>

// Clean unload (ROADMAP R7).
//
// Every hook body starts with `InFlight::Guard g(InFlight::Present);` (its own id). Unload
// disables the hooks (no new calls can enter), then waits until no call is still inside
// one before the DLL's code is freed. Before this, Shutdown slept 200 ms and hoped; a
// Present blocked on vsync or a WndProc inside a window-drag loop can stay inside a hook
// much longer than that.
namespace InFlight {

    enum Id : int { Present, ResizeBuffers, WndProc, RawInput, SetRelMouse, HideCursor, CreateMove, OverrideView, SceneDraw, SceneLight, FrameStage,
                WorldAgg, WorldMesh, WorldSky, Smoke, kCount };
    inline const char* kNames[kCount] = { "Present", "ResizeBuffers", "WndProc", "GetRawInputData",
                                          "SDL_SetRelativeMouseMode", "SDL_HideCursor", "CreateMove", "OverrideView", "SceneDraw", "SceneLight",
                                          "FrameStageNotify", "WorldAggregate", "WorldMesh", "WorldSky", "RenderSmoke" };

    // Set by the eject thread (Hooks::Shutdown). Hooks pass straight to the game once it is
    // set: features stop at once instead of running on until the hooks are disabled.
    inline std::atomic<bool> g_unloading{ false };

    inline std::atomic<int> g_count{ 0 };
    inline std::atomic<int> g_per[kCount] = {};

    struct Guard {
        int id;
        explicit Guard(int i) : id(i) {
            g_count.fetch_add(1, std::memory_order_acq_rel);
            g_per[id].fetch_add(1, std::memory_order_relaxed);
        }
        ~Guard() {
            g_per[id].fetch_sub(1, std::memory_order_relaxed);
            g_count.fetch_sub(1, std::memory_order_acq_rel);
        }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;
    };

    // True once no hook has been running for `quietMs` in a row (covers the few instructions
    // between a hook's entry jump and the Guard, and between the Guard and the return).
    inline bool WaitIdle(DWORD timeoutMs, DWORD quietMs = 50) {
        ULONGLONG start = GetTickCount64(), quietSince = 0;
        while (GetTickCount64() - start < timeoutMs) {
            if (g_count.load(std::memory_order_acquire) == 0) {
                if (!quietSince) quietSince = GetTickCount64();
                if (GetTickCount64() - quietSince >= quietMs) return true;
            } else {
                quietSince = 0;
            }
            Sleep(5);
        }
        return false;
    }

    // "Present=1 WndProc=1" for the hooks that are still inside a call.
    inline void Busy(char* out, size_t n) {
        size_t o = 0; out[0] = 0;
        for (int i = 0; i < kCount && o + 40 < n; ++i)
            if (int c = g_per[i].load()) o += (size_t)sprintf_s(out + o, n - o, "%s%s=%d", o ? " " : "", kNames[i], c);
    }
}
