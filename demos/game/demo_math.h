#pragma once

#include <cmath>

namespace demo {

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vec3 operator*(float s, Vec3 a) { return a * s; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3 v) { return std::sqrt(dot(v, v)); }
inline Vec3 normalize(Vec3 v) {
    const float len = length(v);
    return len > 0.0f ? v * (1.0f / len) : Vec3{0, 0, 0};
}

/// Column-major 4x4 matrix, suitable for OpenGL, Vulkan and HLSL uploads.
struct Mat4 {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

inline Mat4 mat_mul(const Mat4 &a, const Mat4 &b) {
    Mat4 out{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float value = 0.0f;
            for (int k = 0; k < 4; ++k)
                value += a.m[k * 4 + row] * b.m[col * 4 + k];
            out.m[col * 4 + row] = value;
        }
    }
    return out;
}

inline Mat4 mat_perspective(
    float fovy, float aspect, float near_plane, float far_plane, bool zero_to_one, bool flip_y) {
    const float f = 1.0f / std::tan(fovy * 0.5f);
    Mat4 out{};
    out.m[0] = f / (aspect > 0.0f ? aspect : 1.0f);
    out.m[5] = flip_y ? -f : f;
    out.m[11] = -1.0f;
    if (zero_to_one) {
        out.m[10] = far_plane / (near_plane - far_plane);
        out.m[14] = (far_plane * near_plane) / (near_plane - far_plane);
    } else {
        out.m[10] = (far_plane + near_plane) / (near_plane - far_plane);
        out.m[14] = (2.0f * far_plane * near_plane) / (near_plane - far_plane);
    }
    return out;
}

inline Mat4 mat_look_at(Vec3 eye, Vec3 center, Vec3 up) {
    const Vec3 f = normalize(center - eye);
    const Vec3 s = normalize(cross(f, up));
    const Vec3 u = cross(s, f);

    Mat4 out{};
    out.m[0] = s.x;
    out.m[4] = s.y;
    out.m[8] = s.z;
    out.m[1] = u.x;
    out.m[5] = u.y;
    out.m[9] = u.z;
    out.m[2] = -f.x;
    out.m[6] = -f.y;
    out.m[10] = -f.z;
    out.m[12] = -dot(s, eye);
    out.m[13] = -dot(u, eye);
    out.m[14] = dot(f, eye);
    out.m[15] = 1.0f;
    return out;
}

inline Mat4 mat_rotation_x(float angle) {
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    Mat4 out{};
    out.m[5] = c;
    out.m[6] = s;
    out.m[9] = -s;
    out.m[10] = c;
    return out;
}

inline Mat4 mat_rotation_y(float angle) {
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    Mat4 out{};
    out.m[0] = c;
    out.m[2] = -s;
    out.m[8] = s;
    out.m[10] = c;
    return out;
}

}   // namespace demo
