#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include "../debug/Log.hpp"

// Minimal reader for Source 2's schema system: resolves a networked field's offset by
// class and field name at runtime, so a game update that moves fields doesn't need
// new hardcoded offsets.
//
// Everything below was checked against schemasystem.dll / client.dll build 2000951:
//   CSchemaSystem          vtable[13]  FindTypeScopeForModule(const char* module, void* out_opt)
//                                       (returns the GLOBAL scope when the module is unknown,
//                                        so the returned scope's name is checked)
//   CSchemaSystemTypeScope vtable[2]   FindDeclaredClass(SchemaClassInfoData_t** out, const char* name)
//                          vtable[28]  returns this+0x8 -> scope name (char[])
//   SchemaClassInfoData_t  +0x08 name, +0x20 int32 size, +0x24 int16 field count, +0x30 fields
//   SchemaClassFieldData_t (0x20 bytes) +0x00 name, +0x10 int32 offset
// The class layout above is newer than the one most public SDKs use (count +0x1C,
// fields +0x28). Both are tried and a layout is only accepted if its first and last field
// names look like identifiers, so a future shift fails closed instead of reading garbage.
namespace Schema {

    namespace detail {
        using tCreateInterface = void*(__cdecl*)(const char* name, int* ret);
        using tFindTypeScope   = void*(__fastcall*)(void* self, const char* module, void* out);
        using tFindClass       = void*(__fastcall*)(void* self, void** out, const char* name);

        constexpr int kVtFindTypeScope = 13;
        constexpr int kVtFindClass     = 2;

        struct Layout { uint32_t count; uint32_t fields; const char* name; };
        inline const Layout kLayouts[] = {
            { 0x24, 0x30, "2026 (count +0x24, fields +0x30)" },
            { 0x1C, 0x28, "legacy (count +0x1C, fields +0x28)" },
        };
        constexpr uint32_t kFieldStride   = 0x20;
        constexpr uint32_t kFieldName     = 0x00;
        constexpr uint32_t kFieldOffset   = 0x10;
        constexpr uint32_t kClassName     = 0x08;
        constexpr uint32_t kScopeName     = 0x08;

        inline void* g_system = nullptr;
        inline void* g_client = nullptr;   // client.dll type scope
        inline int   g_layout = -1;        // index into kLayouts once one validated

        // ---- SEH-guarded primitives (no C++ objects in these frames) ----

        inline bool SafeStrEq(const char* a, const char* b, size_t max = 128) {
            __try {
                for (size_t i = 0; i < max; ++i) {
                    if (a[i] != b[i]) return false;
                    if (!a[i]) return true;
                }
                return false;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // [A-Za-z_][A-Za-z0-9_]* with a sane length
        inline bool SafeIsIdent(const char* s) {
            __try {
                if (!s) return false;
                char c0 = s[0];
                if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') || c0 == '_')) return false;
                for (int i = 1; i < 128; ++i) {
                    char c = s[i];
                    if (!c) return true;
                    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
                        return false;
                }
                return false;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        inline void* SafeCallFindScope(void* sys, const char* module) {
            __try {
                auto fn = reinterpret_cast<tFindTypeScope>((*reinterpret_cast<void***>(sys))[kVtFindTypeScope]);
                return fn(sys, module, nullptr);
            } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
        }

        inline void* SafeCallFindClass(void* scope, const char* name) {
            __try {
                void* out = nullptr;
                auto fn = reinterpret_cast<tFindClass>((*reinterpret_cast<void***>(scope))[kVtFindClass]);
                fn(scope, &out, name);
                return out;
            } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
        }

        template<typename T>
        inline bool SafeRead(uintptr_t a, T& out) {
            __try { out = *reinterpret_cast<const T*>(a); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        // Field table of a class under layout L; false if it doesn't look right.
        inline bool Fields(uintptr_t ci, const Layout& L, uintptr_t& fields, int& count) {
            int16_t n = 0; uintptr_t f = 0, name0 = 0;
            if (!SafeRead(ci + L.count, n) || !SafeRead(ci + L.fields, f)) return false;
            if (n <= 0 || n > 4000 || f < 0x10000) return false;
            if (!SafeRead(f + kFieldName, name0) || !SafeIsIdent(reinterpret_cast<const char*>(name0))) return false;
            // the last entry too: a changed stride would still pass on the first one
            uintptr_t nameN = 0;
            if (!SafeRead(f + (uintptr_t)(n - 1) * kFieldStride + kFieldName, nameN) ||
                !SafeIsIdent(reinterpret_cast<const char*>(nameN))) return false;
            fields = f; count = n;
            return true;
        }
    }

    inline bool Ready() { return detail::g_client != nullptr && detail::g_layout >= 0; }

    // Class info pointer for a client.dll class, or 0.
    inline uintptr_t FindClass(const char* cls) {
        using namespace detail;
        if (!g_client) return 0;
        uintptr_t ci = reinterpret_cast<uintptr_t>(SafeCallFindClass(g_client, cls));
        if (ci < 0x10000) return 0;
        uintptr_t name = 0;
        if (!SafeRead(ci + kClassName, name) || !SafeStrEq(reinterpret_cast<const char*>(name), cls)) return 0;
        return ci;
    }

    // Offset of cls::field in client.dll, or -1. Only fields declared by cls itself are
    // searched (no base classes): the table in SchemaTable.hpp names the declaring class.
    inline int32_t Offset(const char* cls, const char* field) {
        using namespace detail;
        if (!Ready()) return -1;
        uintptr_t ci = FindClass(cls);
        if (!ci) return -1;
        uintptr_t fields = 0; int count = 0;
        if (!Fields(ci, kLayouts[g_layout], fields, count)) return -1;
        for (int i = 0; i < count; ++i) {
            uintptr_t f = fields + (uintptr_t)i * kFieldStride, name = 0;
            int32_t off = -1;
            if (!SafeRead(f + kFieldName, name)) return -1;
            if (!SafeStrEq(reinterpret_cast<const char*>(name), field)) continue;
            if (!SafeRead(f + kFieldOffset, off)) return -1;
            return off;
        }
        return -1;
    }

    // Finds the client.dll type scope and picks the class layout. Waits up to timeout_ms
    // for client.dll's schema bindings to be installed (they are registered during the
    // client's own init, which may still be running right after injection).
    inline bool Init(DWORD timeout_ms = 10000) {
        using namespace detail;
        HMODULE mod = GetModuleHandleA("schemasystem.dll");
        if (!mod) { Log::Error("[schema] schemasystem.dll not loaded"); return false; }
        auto ci = reinterpret_cast<tCreateInterface>(GetProcAddress(mod, "CreateInterface"));
        if (!ci) { Log::Error("[schema] CreateInterface export missing"); return false; }
        g_system = ci("SchemaSystem_001", nullptr);
        if (!g_system) { Log::Error("[schema] SchemaSystem_001 not found"); return false; }

        ULONGLONG start = GetTickCount64();
        for (;;) {
            void* scope = SafeCallFindScope(g_system, "client.dll");
            if (scope && SafeStrEq(reinterpret_cast<const char*>(scope) + kScopeName, "client.dll")) {
                g_client = scope;
                // pick the layout using a class every build has
                uintptr_t c = FindClass("C_BaseEntity");
                if (c) {
                    for (int i = 0; i < (int)(sizeof(kLayouts) / sizeof(kLayouts[0])); ++i) {
                        uintptr_t f; int n;
                        if (Fields(c, kLayouts[i], f, n)) { g_layout = i; break; }
                    }
                    if (g_layout >= 0) {
                        Log::Ok("[schema] client.dll scope=%p  class layout: %s", scope, kLayouts[g_layout].name);
                        return true;
                    }
                    Log::Error("[schema] C_BaseEntity found but no known class layout fits: using built-in offsets");
                    g_client = nullptr;
                    return false;
                }
            }
            if (GetTickCount64() - start > timeout_ms) break;
            Sleep(250);
        }
        Log::Error("[schema] client.dll schema scope/classes not available after %lums: using built-in offsets",
                   (unsigned long)timeout_ms);
        g_client = nullptr;
        return false;
    }
}
