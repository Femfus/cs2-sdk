#pragma once
#include <cmath>

struct Vector2 {
    float x, y;
    Vector2() : x(0.f), y(0.f) {}
    Vector2(float x, float y) : x(x), y(y) {}
};

struct Vector3 {
    float x, y, z;
    Vector3() : x(0.f), y(0.f), z(0.f) {}
    Vector3(float x, float y, float z) : x(x), y(y), z(z) {}

    Vector3 operator+(const Vector3& v) const { return { x + v.x, y + v.y, z + v.z }; }
    Vector3 operator-(const Vector3& v) const { return { x - v.x, y - v.y, z - v.z }; }
    Vector3 operator*(float s)          const { return { x * s,   y * s,   z * s   }; }

    float Length()      const { return sqrtf(x*x + y*y + z*z); }
    float Length2D()    const { return sqrtf(x*x + y*y); }
    float DistanceTo(const Vector3& v) const { return (*this - v).Length(); }
    bool  IsZero()      const { return x == 0.f && y == 0.f && z == 0.f; }

    Vector3 Normalized() const {
        float len = Length();
        return len > 0.f ? Vector3(x/len, y/len, z/len) : Vector3();
    }

    float Dot(const Vector3& v) const { return x*v.x + y*v.y + z*v.z; }
};
