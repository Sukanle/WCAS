#version 450

layout(location = 0) in vec3 v_world;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec3 v_color;

layout(set = 0, binding = 0) uniform UBO {
    mat4 mvp;
    mat4 model;
    vec4 camera_pos;
    vec4 light_dir;
    vec4 light_params;
} ubo;

layout(location = 0) out vec4 frag_color;

void main() {
    vec3 N = normalize(v_normal);
    vec3 L = normalize(ubo.camera_pos.xyz - v_world);
    float diffuse = max(dot(N, L), 0.0);

    vec3 V = normalize(ubo.camera_pos.xyz - v_world);
    vec3 R = reflect(-L, N);
    float specular = pow(max(dot(V, R), 0.0), 32.0);

    float distance = length(ubo.camera_pos.xyz - v_world);
    float attenuation = 1.0 / (1.0 + 0.09 * distance + 0.032 * distance * distance);

    vec3 to_fragment = normalize(v_world - ubo.camera_pos.xyz);
    float theta = dot(to_fragment, normalize(ubo.light_dir.xyz));
    float spot = smoothstep(ubo.light_params.y, ubo.light_params.x, theta);

    vec3 ambient = 0.08 * v_color;
    vec3 lit = (diffuse + specular * 0.35) * spot * attenuation * v_color;
    frag_color = vec4(ambient + lit, 1.0);
}
