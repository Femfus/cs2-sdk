#pragma once
#include <cstdint>

// CS2 client.dll offsets (RVAs).
//
// The values below are the built-in defaults from a2x/cs2-dumper (2026-12-03, build
// 2000951 / 1.42.0.1). They are NOT constants: offsets/Runtime.hpp re-resolves every
// one it can by signature at injection and overwrites these variables, so a game update
// that only moves data does not break anything. A default is only used when its
// signature fails, and the debug console says so.
namespace offsets {

    // client.dll
    namespace client {
        inline uintptr_t dwViewMatrix             = 0x25643D0; // Matrix4x4 (view-projection, 16 floats)
        inline uintptr_t dwViewAngles             = 0x2574BE8; // dwCSGOInput + 0x688
        inline uintptr_t dwViewRender             = 0x2564D98; // unused, not scanned
        inline uintptr_t dwLocalPlayerPawn        = 0x255EAB8; // fallback only, see GetLocalPawn()
        inline uintptr_t dwLocalPlayerController  = 0x2536300;
        inline uintptr_t dwEntityList             = 0x27145B0;
        inline uintptr_t dwGlowManager            = 0x255B110; // unused, not scanned
        inline uintptr_t dwCSGOInput              = 0x2574560;
    }

    // client.dll input buttons (cs2-dumper buttons.hpp)
    namespace buttons {
        inline uintptr_t jump = 0x222EE90; // int32 button state: 65537 = down, 256 = up
    }

    // Per-entity field offsets live in features/EntityList.hpp (namespace EO) and are
    // resolved from the schema system at runtime (offsets/SchemaTable.hpp).

} // namespace offsets
