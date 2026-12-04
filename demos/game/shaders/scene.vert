#version 450

layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec3 a_color;

layout(set = 0, binding = 0) uniform UBO {
    mat4 mvp;
    mat4 model;
    vec4 camera_pos;
    vec4 light_dir;
    vec4 light_params;
} ubo;

layout(location = 0) out vec3 v_world;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec3 v_color;

void main() {
    vec4 world = ubo.model * vec4(a_pos, 1.0);
    v_world = world.xyz;
    v_normal = mat3(ubo.model) * a_normal;
    v_color = a_color;
    gl_Position = ubo.mvp * vec4(a_pos, 1.0);
}
