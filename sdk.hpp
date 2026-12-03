#pragma once

// CS2 Internal SDK — master include
#include "math/Vector.hpp"
#include "math/Matrix.hpp"
#include "math/W2S.hpp"
#include "offsets/offsets.hpp"
#include "memory/Memory.hpp"
#include "memory/PatternScan.hpp"

// Quick-access globals populated once per frame.
namespace sdk {
    inline uintptr_t client_base = 0;

    inline void Init() {
        client_base = GetModuleBase("client.dll");
    }

    // Read the current view-projection matrix from client.dll.
    inline Matrix4x4 GetViewMatrix() {
        return Read<Matrix4x4>(client_base + offsets::client::dwViewMatrix);
    }
}
