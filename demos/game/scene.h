#pragma once

#include "common.h"

#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace demo {

struct Vertex {
    float px, py, pz;
    float nx, ny, nz;
    float r, g, b;
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
};

inline const Mesh &scene_mesh() {
    static const Mesh mesh = [] {
        Mesh out;

        const auto add_face = [&out](Vec3 center, float half, Vec3 normal, const std::array<Vec3, 4> &corners,
                                  Vec3 color) {
            const auto base = static_cast<uint16_t>(out.vertices.size());
            for (const Vec3 &corner : corners) {
                const Vec3 p = center + corner * half;
                out.vertices.push_back(Vertex{p.x, p.y, p.z, normal.x, normal.y, normal.z, color.x, color.y, color.z});
            }
            const uint16_t indices[] = {base, static_cast<uint16_t>(base + 1), static_cast<uint16_t>(base + 2), base,
                static_cast<uint16_t>(base + 2), static_cast<uint16_t>(base + 3)};
            out.indices.insert(out.indices.end(), std::begin(indices), std::end(indices));
        };

        const auto add_cube = [&add_face](Vec3 center, float half, Vec3 color) {
            add_face(center, half,
                {
                    1, 0, 0
            },
                {{{1, -1, -1}, {1, -1, 1}, {1, 1, 1}, {1, 1, -1}}}, color);
            add_face(center, half,
                {
                    -1, 0, 0
            },
                {{{-1, -1, 1}, {-1, -1, -1}, {-1, 1, -1}, {-1, 1, 1}}}, color);
            add_face(center, half,
                {
                    0, 1, 0
            },
                {{{-1, 1, -1}, {1, 1, -1}, {1, 1, 1}, {-1, 1, 1}}}, color);
            add_face(center, half,
                {
                    0, -1, 0
            },
                {{{-1, -1, 1}, {1, -1, 1}, {1, -1, -1}, {-1, -1, -1}}}, color);
            add_face(center, half,
                {
                    0, 0, 1
            },
                {{{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}}, color);
            add_face(center, half,
                {
                    0, 0, -1
            },
                {{{1, -1, -1}, {-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}}}, color);
        };

        // Floor at y = -1.
        const auto base = static_cast<uint16_t>(out.vertices.size());
        const float y = -1.0f;
        const Vec3 floor_color{0.35f, 0.35f, 0.38f};
        const Vec3 floor_normal{0, 1, 0};
        const std::array<Vec3, 4> floor_corners = {
            {{-5, y, -5}, {5, y, -5}, {5, y, 5}, {-5, y, 5}}
        };
        for (const Vec3 &corner : floor_corners) {
            out.vertices.push_back(Vertex{corner.x, corner.y, corner.z, floor_normal.x, floor_normal.y, floor_normal.z,
                floor_color.x, floor_color.y, floor_color.z});
        }
        const uint16_t floor_indices[] = {base, static_cast<uint16_t>(base + 1), static_cast<uint16_t>(base + 2), base,
            static_cast<uint16_t>(base + 2), static_cast<uint16_t>(base + 3)};
        out.indices.insert(out.indices.end(), std::begin(floor_indices), std::end(floor_indices));

        add_cube({-1.4f, -0.55f, -1.0f}, 0.45f, {0.95f, 0.45f, 0.25f});
        add_cube({0.0f, -0.50f, 0.0f}, 0.50f, {0.30f, 0.55f, 0.95f});
        add_cube({1.4f, -0.60f, 1.0f}, 0.40f, {0.35f, 0.85f, 0.45f});

        return out;
    }();
    return mesh;
}

inline RenderFrame make_frame(const WindowState &state, Api api) {
    const float aspect = state.height > 0 ? static_cast<float>(state.width) / static_cast<float>(state.height) : 1.0f;
    const bool zero_to_one = api != Api::GL;
    const bool flip_y = api == Api::VK;

    glm::mat4 projection = zero_to_one ? glm::perspectiveRH_ZO(state.fov, aspect, 0.1f, 100.0f)
                                       : glm::perspectiveRH_NO(state.fov, aspect, 0.1f, 100.0f);
    if (flip_y) projection[1][1] *= -1.0f;

    const Vec3 front = camera_front(state);
    const Vec3 right = camera_right(state);
    const Vec3 up = glm::normalize(glm::cross(right, front));
    const glm::mat4 view = glm::lookAt(state.position, state.position + front, up);
    const glm::mat4 model = glm::rotate(glm::mat4(1.0f), state.model_yaw, glm::vec3(0, 1, 0))
                          * glm::rotate(glm::mat4(1.0f), state.model_pitch, glm::vec3(1, 0, 0));
    const glm::mat4 mvp = projection * view * model;

    RenderFrame frame;
    std::memcpy(frame.uniforms.mvp, glm::value_ptr(mvp), sizeof(frame.uniforms.mvp));
    std::memcpy(frame.uniforms.model, glm::value_ptr(model), sizeof(frame.uniforms.model));
    frame.uniforms.camera_pos[0] = state.position.x;
    frame.uniforms.camera_pos[1] = state.position.y;
    frame.uniforms.camera_pos[2] = state.position.z;
    frame.uniforms.camera_pos[3] = 1.0f;

    frame.uniforms.light_dir[0] = front.x;
    frame.uniforms.light_dir[1] = front.y;
    frame.uniforms.light_dir[2] = front.z;
    frame.uniforms.light_dir[3] = 0.0f;

    constexpr float deg = 3.14159265358979323846f / 180.0f;
    frame.uniforms.light_params[0] = std::cos(12.5f * deg);
    frame.uniforms.light_params[1] = std::cos(17.5f * deg);
    frame.uniforms.light_params[2] = 1.0f;
    frame.uniforms.light_params[3] = 0.0f;

    frame.clear = state.clear + Vec3{state.flash, state.flash, state.flash};
    return frame;
}

}   // namespace demo
