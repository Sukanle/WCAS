#include "common.h"
#include "scene.h"

#include <glad/gl.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

namespace demo {
namespace {

const char *kVertexShader = R"(#version 330 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec3 a_color;

uniform mat4 u_mvp;
uniform mat4 u_model;

out vec3 v_world;
out vec3 v_normal;
out vec3 v_color;

void main() {
    vec4 world = u_model * vec4(a_pos, 1.0);
    v_world = world.xyz;
    v_normal = mat3(u_model) * a_normal;
    v_color = a_color;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)";

const char *kFragmentShader = R"(#version 330 core
in vec3 v_world;
in vec3 v_normal;
in vec3 v_color;

uniform vec3 u_camera_pos;
uniform vec3 u_light_dir;
uniform vec4 u_light_params;

out vec4 frag_color;

void main() {
    vec3 N = normalize(v_normal);
    vec3 L = normalize(u_camera_pos - v_world);
    float diffuse = max(dot(N, L), 0.0);

    vec3 V = normalize(u_camera_pos - v_world);
    vec3 R = reflect(-L, N);
    float specular = pow(max(dot(V, R), 0.0), 32.0);

    float distance = length(u_camera_pos - v_world);
    float attenuation = 1.0 / (1.0 + 0.09 * distance + 0.032 * distance * distance);

    vec3 to_fragment = normalize(v_world - u_camera_pos);
    float theta = dot(to_fragment, normalize(u_light_dir));
    float spot = smoothstep(u_light_params.y, u_light_params.x, theta);

    vec3 ambient = 0.08 * v_color;
    vec3 lit = (diffuse + specular * 0.35) * spot * attenuation * v_color;
    frag_color = vec4(ambient + lit, 1.0);
}
)";

GLuint compile_shader(GLenum type, const char *source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint length = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<size_t>(length > 1 ? length : 1), '\0');
        glGetShaderInfoLog(shader, length, nullptr, log.data());
        std::fprintf(stderr, "OpenGL shader compile failed: %s\n", log.c_str());
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLADapiproc load_gl(void *user, const char *name) {
    return reinterpret_cast<GLADapiproc>(static_cast<Window *>(user)->gl_proc(name));
}

class GlRenderer final : public Renderer {
public:
    explicit GlRenderer(Window &window)
        : _window(window) {}
    ~GlRenderer() override;

    bool init() override;
    void resize(int width, int height) override;
    void draw(const RenderFrame &frame) override;
    void present() override;

private:
    Window &_window;
    GLuint _program = 0;
    GLuint _vao = 0;
    GLuint _vbo = 0;
    GLuint _ibo = 0;
    GLint _mvp = -1;
    GLint _model = -1;
    GLint _camera_pos = -1;
    GLint _light_dir = -1;
    GLint _light_params = -1;
};

GlRenderer::~GlRenderer() {
    if (!_window.make_gl_current()) return;
    if (_ibo != 0) glDeleteBuffers(1, &_ibo);
    if (_vbo != 0) glDeleteBuffers(1, &_vbo);
    if (_vao != 0) glDeleteVertexArrays(1, &_vao);
    if (_program != 0) glDeleteProgram(_program);
}

bool GlRenderer::init() {
    if (!_window.make_gl_current()) return false;
    if (gladLoadGLUserPtr(load_gl, &_window) == 0) {
        std::fprintf(stderr, "OpenGL: gladLoadGL failed\n");
        return false;
    }

    const GLuint vs = compile_shader(GL_VERTEX_SHADER, kVertexShader);
    const GLuint fs = compile_shader(GL_FRAGMENT_SHADER, kFragmentShader);
    if (vs == 0 || fs == 0) return false;

    _program = glCreateProgram();
    glAttachShader(_program, vs);
    glAttachShader(_program, fs);
    glLinkProgram(_program);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = GL_FALSE;
    glGetProgramiv(_program, GL_LINK_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint length = 0;
        glGetProgramiv(_program, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<size_t>(length > 1 ? length : 1), '\0');
        glGetProgramInfoLog(_program, length, nullptr, log.data());
        std::fprintf(stderr, "OpenGL link failed: %s\n", log.c_str());
        return false;
    }

    _mvp = glGetUniformLocation(_program, "u_mvp");
    _model = glGetUniformLocation(_program, "u_model");
    _camera_pos = glGetUniformLocation(_program, "u_camera_pos");
    _light_dir = glGetUniformLocation(_program, "u_light_dir");
    _light_params = glGetUniformLocation(_program, "u_light_params");

    glGenVertexArrays(1, &_vao);
    glBindVertexArray(_vao);

    const Mesh &mesh = scene_mesh();
    glGenBuffers(1, &_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, _vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.vertices.size() * sizeof(Vertex)), mesh.vertices.data(),
        GL_STATIC_DRAW);

    glGenBuffers(1, &_ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(uint16_t)),
        mesh.indices.data(), GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void *>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void *>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void *>(6 * sizeof(float)));

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    resize(_window.width(), _window.height());
    return true;
}

void GlRenderer::resize(int width, int height) { glViewport(0, 0, width, height); }

void GlRenderer::draw(const RenderFrame &frame) {
    if (!_window.make_gl_current()) return;

    glClearColor(frame.clear.x, frame.clear.y, frame.clear.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glUseProgram(_program);
    glUniformMatrix4fv(_mvp, 1, GL_FALSE, frame.uniforms.mvp.m);
    glUniformMatrix4fv(_model, 1, GL_FALSE, frame.uniforms.model.m);
    glUniform3fv(_camera_pos, 1, frame.uniforms.camera_pos);
    glUniform3fv(_light_dir, 1, frame.uniforms.light_dir);
    glUniform4fv(_light_params, 1, frame.uniforms.light_params);
    glBindVertexArray(_vao);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(scene_mesh().indices.size()), GL_UNSIGNED_SHORT, nullptr);
}

void GlRenderer::present() { _window.swap_gl(); }

}   // namespace

std::unique_ptr<Renderer> create_gl_renderer(Window &window) { return std::make_unique<GlRenderer>(window); }

std::unique_ptr<Renderer> create_renderer(Api api, Window &window) {
    if (api != Api::GL) return nullptr;
    return create_gl_renderer(window);
}

}   // namespace demo
