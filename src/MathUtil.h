// Small vector types used by the simulation and editor.
// World space is right handed and Z-up: X = east, Y = north, Z = up. Units are meters.
#pragma once
#include "pch.h"

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRadToDeg = 180.0f / kPi;

struct V2
{
    float x = 0, y = 0;
    V2() = default;
    constexpr V2(float x_, float y_) : x(x_), y(y_) {}
    V2 operator+(const V2& o) const { return { x + o.x, y + o.y }; }
    V2 operator-(const V2& o) const { return { x - o.x, y - o.y }; }
    V2 operator*(float s) const { return { x * s, y * s }; }
    V2 operator/(float s) const { return { x / s, y / s }; }
    V2 operator-() const { return { -x, -y }; }
    V2& operator+=(const V2& o) { x += o.x; y += o.y; return *this; }
    V2& operator-=(const V2& o) { x -= o.x; y -= o.y; return *this; }
    V2& operator*=(float s) { x *= s; y *= s; return *this; }
};

inline float Dot(V2 a, V2 b) { return a.x * b.x + a.y * b.y; }
inline float Cross(V2 a, V2 b) { return a.x * b.y - a.y * b.x; }
inline float Length(V2 a) { return std::sqrt(Dot(a, a)); }
inline V2 Normalize(V2 a) { float l = Length(a); return l > 1e-6f ? a / l : V2(1, 0); }
inline V2 Perp(V2 a) { return { -a.y, a.x }; } // rotate 90 degrees counter-clockwise (to the left)
inline V2 FromAngle(float rad) { return { std::cos(rad), std::sin(rad) }; }
inline float AngleOf(V2 a) { return std::atan2(a.y, a.x); }

struct V3
{
    float x = 0, y = 0, z = 0;
    V3() = default;
    constexpr V3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    V3(V2 v, float z_) : x(v.x), y(v.y), z(z_) {}
    V3 operator+(const V3& o) const { return { x + o.x, y + o.y, z + o.z }; }
    V3 operator-(const V3& o) const { return { x - o.x, y - o.y, z - o.z }; }
    V3 operator*(float s) const { return { x * s, y * s, z * s }; }
    V3& operator+=(const V3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    V2 xy() const { return { x, y }; }
};

inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline float Length(V3 a) { return std::sqrt(Dot(a, a)); }
inline V3 Normalize(V3 a) { float l = Length(a); return l > 1e-9f ? a * (1.0f / l) : V3(0, 0, 1); }

inline float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }

// Wrap an angle in radians to (-pi, pi].
inline float WrapAngle(float a)
{
    while (a > kPi) a -= 2 * kPi;
    while (a <= -kPi) a += 2 * kPi;
    return a;
}

struct Ray
{
    V3 origin;
    V3 dir;
};

// Distance from point p to segment ab; returns parameter t along the segment.
inline float DistanceToSegment(V2 p, V2 a, V2 b, float& t)
{
    V2 ab = b - a;
    float len2 = Dot(ab, ab);
    t = len2 > 1e-9f ? Clamp(Dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    return Length(p - (a + ab * t));
}

inline DirectX::XMFLOAT3 ToXM(V3 v) { return { v.x, v.y, v.z }; }
