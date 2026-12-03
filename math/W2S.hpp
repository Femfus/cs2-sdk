#pragma once
#include "Vector.hpp"
#include "Matrix.hpp"

// Project a 3D world position onto the 2D screen using CS2's view-projection matrix.
// Returns false if the point is behind the camera (w <= 0).
//
// Usage:
//   Matrix4x4 vm = *reinterpret_cast<Matrix4x4*>(client_base + offsets::dwViewMatrix);
//   Vector2 screen;
//   if (W2S(enemy_pos, screen, vm, screen_w, screen_h)) { /* draw */ }
inline bool W2S(const Vector3& world, Vector2& screen,
                const Matrix4x4& vm, int width, int height)
{
    // Transform world position through the view-projection matrix (row-major).
    //   _x = row0 · [wx, wy, wz, 1]
    //   _y = row1 · [wx, wy, wz, 1]
    //   _w = row3 · [wx, wy, wz, 1]  (clip-space W for perspective divide)
    float _x = vm[0][0]*world.x + vm[0][1]*world.y + vm[0][2]*world.z + vm[0][3];
    float _y = vm[1][0]*world.x + vm[1][1]*world.y + vm[1][2]*world.z + vm[1][3];
    float _w = vm[3][0]*world.x + vm[3][1]*world.y + vm[3][2]*world.z + vm[3][3];

    if (_w < 0.001f)
        return false; // behind camera

    float inv_w = 1.f / _w;
    screen.x = (width  * 0.5f) + (_x * inv_w) * (width  * 0.5f);
    screen.y = (height * 0.5f) - (_y * inv_w) * (height * 0.5f);
    return true;
}
