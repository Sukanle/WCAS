#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace demo {

using Vec3 = glm::vec3;

enum class Api : uint8_t {
    GL,
    VK,
    D3D11,
    D3D12,
};

enum class Key : uint8_t {
    Unknown,
    W,
    A,
    S,
    D,
    Space,
    R,
    Escape,
    Left,
    Right,
    Up,
    Down,
};

struct InputEvent {
    enum class Type : uint8_t {
        MouseDown,
        MouseUp,
        MouseMove,
        Scroll,
        KeyDown,
        KeyUp,
        Resize,
        Close,
    };

    Type type = Type::Close;
    int window = -1;
    int x = 0;
    int y = 0;
    int dx = 0;
    int dy = 0;
    int button = 0;   // 0 left, 1 right, 2 middle
    float scroll = 0;
    Key key = Key::Unknown;
    int width = 0;
    int height = 0;
};

class Window {
public:
    virtual ~Window() = default;

    [[nodiscard]] virtual int index() const = 0;
    [[nodiscard]] virtual void *native_handle() const = 0;
    [[nodiscard]] virtual int width() const = 0;
    [[nodiscard]] virtual int height() const = 0;
    [[nodiscard]] virtual bool should_close() const = 0;
    virtual void close() = 0;
    virtual void set_title(const std::string &title) = 0;

    virtual bool make_gl_current() = 0;
    virtual void swap_gl() = 0;
    [[nodiscard]] virtual void *gl_proc(const char *name) = 0;

    /// Relative mouse mode hides the cursor and reports motion deltas, like a
    /// captured game camera.
    virtual void set_relative_mouse(bool enabled) = 0;
};

class Platform {
public:
    virtual ~Platform() = default;

    virtual bool init(Api api) = 0;
    [[nodiscard]] virtual std::unique_ptr<Window> create_window(
        int index, int width, int height, const std::string &title) = 0;
    virtual bool poll(InputEvent &event) = 0;
    virtual void delay(int milliseconds) = 0;
    virtual void shutdown() = 0;
};

std::unique_ptr<Platform> create_platform();

struct WindowState {
    int index = 0;
    int width = 960;
    int height = 640;

    Vec3 position{0.0f, 1.2f, 5.5f};
    float yaw = -1.5707963f;   // -90 degrees, looking toward -Z
    float pitch = -0.12f;      // slightly down
    float fov = 0.7853982f;    // 45 degrees

    float model_yaw = 0.4f;
    float model_pitch = 0.2f;

    int clicks = 0;
    bool left_down = false;
    int left_drag = 0;
    int press_x = 0;
    int press_y = 0;
    bool cursor_bound = false;

    bool move_forward = false;
    bool move_back = false;
    bool move_left = false;
    bool move_right = false;

    bool auto_rotate = true;
    float flash = 0.0f;
    float title_timer = 0.0f;
    Vec3 clear{0.08f, 0.09f, 0.13f};
};

inline Vec3 camera_front(const WindowState &state) {
    return glm::normalize(Vec3{std::cos(state.pitch) * std::cos(state.yaw), std::sin(state.pitch),
        std::cos(state.pitch) * std::sin(state.yaw)});
}

inline Vec3 camera_right(const WindowState &state) {
    return glm::normalize(glm::cross(camera_front(state), Vec3{0, 1, 0}));
}

/// World-space uniform block shared by all backends.
struct Uniforms {
    float mvp[16];
    float model[16];
    float camera_pos[4];
    float light_dir[4];
    /// x = inner cutoff cosine, y = outer cutoff cosine, zw reserved.
    float light_params[4];
};

struct RenderFrame {
    Uniforms uniforms{};
    Vec3 clear{};
};

class Renderer {
public:
    virtual ~Renderer() = default;

    virtual bool init() = 0;
    virtual void resize(int width, int height) = 0;
    virtual void draw(const RenderFrame &frame) = 0;
    virtual void present() = 0;
};

std::unique_ptr<Renderer> create_renderer(Api api, Window &window);
std::unique_ptr<Renderer> create_gl_renderer(Window &window);
std::unique_ptr<Renderer> create_vk_renderer(Window &window);
std::unique_ptr<Renderer> create_d3d11_renderer(Window &window);
std::unique_ptr<Renderer> create_d3d12_renderer(Window &window);

const char *api_name(Api api);

}   // namespace demo
