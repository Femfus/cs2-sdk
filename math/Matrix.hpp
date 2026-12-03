#pragma once

// Row-major 4x4 matrix as stored in CS2's view/projection matrix.
struct Matrix4x4 {
    float m[4][4];

    float* operator[](int row)             { return m[row]; }
    const float* operator[](int row) const { return m[row]; }
};
