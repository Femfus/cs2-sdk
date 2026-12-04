#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cmath>
#include "../debug/Log.hpp"
#include "../memory/Memory.hpp"
#include "../memory/Pattern.hpp"

// Client console commands from the DLL (used by the in-game tests, later Lua).
//
// engine2.dll exports CreateInterface; "Source2EngineToClient001" is the engine's client
// interface. Its vtable slot 51 (byte offset 0x198) is ExecuteClientCmd, checked on
// engine2.dll / client.dll build 2000951:
//   void ExecuteClientCmd(this, int slot, const char* cmd, bool unrestricted,
//                         double delay /* NaN = now */, uint64_t /* 0 */)
//   - engine2+0x738D0: formats "%s\n" and calls engine2+0x1C39D0, which ends in tier0's
//     CCommandBuffer::AddText (imported); before/after it optionally queues
//     "__beginseq" / "__endseq" through engine2+0x71720 (also AddText).
//   - unrestricted = false adds the 0x10000000 restriction flag when the interface's
//     "restricted" byte (+0x28) is set; we pass true like a typed console command.
//   - the client itself calls [engine + 0x198] this way, e.g. client+0x3E5841
//     ("replay_stop", slot 0, unrestricted 0, delay = NaN from client+0x1B16870, 0).
// Checked at load (fails closed, every Exec then returns false with one log line):
//   the interface exists, the slot is inside engine2's code, and a call inside its first
//   0x180 bytes reaches a function whose first 0x300 bytes call tier0's
//   CCommandBuffer::AddText through engine2's import table.
//
// Game thread only (CreateMove): commands go into the command buffer the engine
// executes at the start of its next frame. Nothing is executed synchronously.
namespace Console {

    using tExec = void(__fastcall*)(void* self, int slot, const char* cmd, bool unrestricted,
                                    double delay, uint64_t unk);
    constexpr int kVtExecuteClientCmd = 51;

    inline void*  g_engine   = nullptr;
    inline tExec  g_exec     = nullptr;
    inline bool   g_failLogged = false;
    inline volatile LONG g_count = 0;   // commands sent (debug)

    inline bool Ok() { return g_exec != nullptr; }

    namespace detail {
        inline bool SafeReadPtr(uintptr_t a, uintptr_t& out) {
            __try { out = *reinterpret_cast<const uintptr_t*>(a); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // Does [fn, fn+len) contain `call [rip+X]` whose slot holds `target`?
        inline bool CallsImport(uintptr_t fn, size_t len, uintptr_t target) {
            for (size_t i = 0; i + 6 <= len; ++i) {
                if (Read<uint8_t>(fn + i) != 0xFF || Read<uint8_t>(fn + i + 1) != 0x15) continue;
                uintptr_t slot = fn + i + 6 + Read<int32_t>(fn + i + 2);
                uintptr_t v = 0;
                if (SafeReadPtr(slot, v) && v == target) return true;
            }
            return false;
        }

        inline bool SafeExec(tExec fn, void* self, const char* cmd) {
            __try {
                fn(self, 0, cmd, true, std::nan(""), 0);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }
    }

    // Call once at load (hooks/Hooks.hpp, Init).
    inline bool Resolve() {
        using namespace detail;
        g_engine = nullptr; g_exec = nullptr;
        HMODULE eng = GetModuleHandleA("engine2.dll");
        HMODULE t0  = GetModuleHandleA("tier0.dll");
        auto ci = eng ? reinterpret_cast<void*(__cdecl*)(const char*, int*)>(GetProcAddress(eng, "CreateInterface")) : nullptr;
        uintptr_t addText = t0 ? (uintptr_t)GetProcAddress(t0, "?AddText@CCommandBuffer@@QEAA_NPEBDHH_NN_K@Z") : 0;
        if (!ci || !addText) { Log::Warn("[console] engine2 CreateInterface / tier0 AddText missing: console commands off"); return false; }
        void* e = ci("Source2EngineToClient001", nullptr);
        uintptr_t vt = 0, fn = 0;
        if (!e || !SafeReadPtr((uintptr_t)e, vt) || !SafeReadPtr(vt + kVtExecuteClientCmd * 8, fn) ||
            !Pattern::InCode("engine2.dll", fn)) {
            Log::Warn("[console] Source2EngineToClient001 / vtable slot %d not found: console commands off", kVtExecuteClientCmd);
            return false;
        }
        // one of its direct calls must reach AddText
        bool ok = false;
        for (size_t i = 0; i + 5 <= 0x180 && !ok; ++i) {
            if (Read<uint8_t>(fn + i) != 0xE8) continue;
            uintptr_t callee = fn + i + 5 + Read<int32_t>(fn + i + 1);
            if (!Pattern::InCode("engine2.dll", callee)) continue;
            ok = CallsImport(callee, 0x300, addText);
        }
        if (!ok) {
            Log::Warn("[console] engine vtable slot %d (engine2+0x%llX) does not reach CCommandBuffer::AddText: console commands off",
                      kVtExecuteClientCmd, (unsigned long long)(fn - (uintptr_t)eng));
            return false;
        }
        g_engine = e; g_exec = reinterpret_cast<tExec>(fn);
        Log::Ok("[console] ExecuteClientCmd = engine vtable[%d] (engine2+0x%llX)", kVtExecuteClientCmd,
                (unsigned long long)(fn - (uintptr_t)eng));
        return true;
    }

    // Queues one console line (several commands may be separated by ';'). Game thread.
    inline bool Exec(const char* cmd) {
        if (!g_exec) {
            if (!g_failLogged) { g_failLogged = true; Log::Warn("[console] not resolved: \"%s\" not sent", cmd); }
            return false;
        }
        if (!detail::SafeExec(g_exec, g_engine, cmd)) {
            Log::Error("[console] ExecuteClientCmd faulted on \"%s\": console commands off", cmd);
            g_exec = nullptr;
            return false;
        }
        InterlockedIncrement(&g_count);
        return true;
    }

    inline bool ExecF(const char* fmt, ...) {
        char buf[512];
        va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
        return Exec(buf);
    }
}
