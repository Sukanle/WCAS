#include "common.h"
#include "scene.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace demo {

const char *api_name(Api api) {
    switch (api) {
        case Api::GL:    return "opengl";
        case Api::VK:    return "vulkan";
        case Api::D3D11: return "d3d11";
        case Api::D3D12: return "d3d12";
    }
    return "unknown";
}

namespace {

/// Backend baked into the executable by CMake / build-windows.py. Each target
/// links exactly one renderer, so the backend is fixed at build time.
Api builtin_api() {
#if defined(DEMO_DEFAULT_API_VK)
    return Api::VK;
#elif defined(DEMO_DEFAULT_API_D3D11)
    return Api::D3D11;
#elif defined(DEMO_DEFAULT_API_D3D12)
    return Api::D3D12;
#else
    return Api::GL;
#endif
}

std::string state_title(const WindowState &state, Api api) {
    constexpr float rad_to_deg = 57.29577951308232f;
    char buffer[320];
    std::snprintf(buffer, sizeof(buffer),
        "WCAS demo %s #%d  clicks=%d  pos=(%.2f,%.2f,%.2f)  yaw=%.1f pitch=%.1f fov=%.1f  cursor=%s  auto=%s",
        api_name(api), state.index + 1, state.clicks, state.position.x, state.position.y, state.position.z,
        state.yaw * rad_to_deg, state.pitch * rad_to_deg, state.fov * rad_to_deg, state.cursor_bound ? "bound" : "free",
        state.auto_rotate ? "on" : "off");
    return buffer;
}

void reset_state(WindowState &state) {
    state.position = Vec3{0.0f, 1.2f, 5.5f};
    state.yaw = -1.5707963f;
    state.pitch = -0.12f;
    state.fov = 0.7853982f;
    state.model_yaw = 0.4f;
    state.model_pitch = 0.2f;
    state.clicks = 0;
    state.flash = 0.0f;
    state.clear = Vec3{0.08f, 0.09f, 0.13f};
    state.auto_rotate = true;
    state.move_forward = state.move_back = state.move_left = state.move_right = false;
}

void cycle_clear(WindowState &state) {
    static const Vec3 colors[] = {
        {0.08f, 0.09f, 0.13f},
        {0.20f, 0.10f, 0.08f},
        {0.08f, 0.18f, 0.10f},
        {0.10f, 0.10f, 0.24f},
        {0.22f, 0.18f, 0.08f},
    };
    state.clear = colors[static_cast<size_t>(state.clicks) % (sizeof(colors) / sizeof(colors[0]))];
}

void handle_event(const InputEvent &event, std::vector<WindowState> &states,
    std::vector<std::unique_ptr<Window>> &windows, std::vector<std::unique_ptr<Renderer>> &renderers, Api api) {
    if (event.window < 0 || event.window >= static_cast<int>(states.size())) return;
    WindowState &state = states[static_cast<size_t>(event.window)];
    Window &window = *windows[static_cast<size_t>(event.window)];
    Renderer &renderer = *renderers[static_cast<size_t>(event.window)];

    switch (event.type) {
        case InputEvent::Type::MouseDown:
            if (event.button == 0) {
                state.left_down = true;
                state.left_drag = 0;
                state.press_x = event.x;
                state.press_y = event.y;
            }
            break;

        case InputEvent::Type::MouseUp:
            if (event.button == 0) {
                if (state.left_down && state.left_drag < 6) {
                    ++state.clicks;
                    state.flash = 0.35f;
                    cycle_clear(state);
                }
                state.left_down = false;
            } else if (event.button == 1) {
                // Right click toggles game-style mouse capture: bound = hidden
                // cursor + camera rotation, free = visible cursor.
                state.cursor_bound = !state.cursor_bound;
                window.set_relative_mouse(state.cursor_bound);
                if (state.cursor_bound) {
                    for (size_t i = 0; i < states.size(); ++i) {
                        if (i == static_cast<size_t>(event.window)) continue;
                        states[i].cursor_bound = false;
                        windows[i]->set_relative_mouse(false);
                    }
                }
            }
            break;

        case InputEvent::Type::MouseMove:
            if (state.left_down) {
                state.model_yaw += static_cast<float>(event.dx) * 0.010f;
                state.model_pitch += static_cast<float>(event.dy) * 0.010f;
                state.model_pitch = std::clamp(state.model_pitch, -1.4f, 1.4f);
                state.left_drag += std::abs(event.dx) + std::abs(event.dy);
            }
            if (state.cursor_bound) {
                constexpr float sensitivity = 0.0022f;
                state.yaw += static_cast<float>(event.dx) * sensitivity;
                state.pitch -= static_cast<float>(event.dy) * sensitivity;
                state.pitch = std::clamp(state.pitch, -1.5533f, 1.5533f);
            }
            break;

        case InputEvent::Type::Scroll:
            // Matches LearnOpenGL mouseScroll: wheel up zooms in.
            state.fov -= event.scroll * (2.0f * 3.14159265358979323846f / 180.0f);
            state.fov = std::clamp(
                state.fov, 15.0f * 3.14159265358979323846f / 180.0f, 90.0f * 3.14159265358979323846f / 180.0f);
            break;

        case InputEvent::Type::KeyDown:
            switch (event.key) {
                case Key::W:     state.move_forward = true; break;
                case Key::S:     state.move_back = true; break;
                case Key::A:     state.move_left = true; break;
                case Key::D:     state.move_right = true; break;
                case Key::Up:    state.pitch = std::clamp(state.pitch + 0.06f, -1.5533f, 1.5533f); break;
                case Key::Down:  state.pitch = std::clamp(state.pitch - 0.06f, -1.5533f, 1.5533f); break;
                case Key::Left:  state.yaw -= 0.08f; break;
                case Key::Right: state.yaw += 0.08f; break;
                case Key::Space: state.auto_rotate = !state.auto_rotate; break;
                case Key::R:     reset_state(state); break;
                case Key::Escape:
                    state.cursor_bound = false;
                    window.set_relative_mouse(false);
                    window.close();
                    break;
                default: break;
            }
            break;

        case InputEvent::Type::KeyUp:
            switch (event.key) {
                case Key::W: state.move_forward = false; break;
                case Key::S: state.move_back = false; break;
                case Key::A: state.move_left = false; break;
                case Key::D: state.move_right = false; break;
                default:     break;
            }
            break;

        case InputEvent::Type::Resize:
            state.width = std::max(1, event.width);
            state.height = std::max(1, event.height);
            renderer.resize(state.width, state.height);
            break;

        case InputEvent::Type::Close:
            state.cursor_bound = false;
            window.set_relative_mouse(false);
            window.close();
            break;
    }

    window.set_title(state_title(state, api));
}

}   // namespace

int run_demo(Api api, int window_count, int frames) {
    window_count = std::clamp(window_count, 1, 8);

    auto platform = create_platform();
    if (!platform->init(api)) {
        std::fprintf(stderr, "demo: platform init failed for %s\n", api_name(api));
        return 1;
    }

    std::vector<std::unique_ptr<Window>> windows;
    std::vector<std::unique_ptr<Renderer>> renderers;
    std::vector<WindowState> states;

    for (int i = 0; i < window_count; ++i) {
        WindowState state;
        state.index = i;
        state.width = 960 + i * 48;
        state.height = 640 + i * 32;

        auto window = platform->create_window(i, state.width, state.height, state_title(state, api));
        if (!window) {
            std::fprintf(stderr, "demo: could not create window %d\n", i);
            renderers.clear();
            windows.clear();
            platform->shutdown();
            return 1;
        }

        auto renderer = create_renderer(api, *window);
        if (!renderer || !renderer->init()) {
            std::fprintf(stderr, "demo: renderer init failed for %s\n", api_name(api));
            renderers.clear();
            windows.clear();
            platform->shutdown();
            return 1;
        }

        window->set_title(state_title(state, api));
        windows.push_back(std::move(window));
        renderers.push_back(std::move(renderer));
        states.push_back(state);
    }

    auto last = std::chrono::steady_clock::now();
    int rendered_frames = 0;
    for (;;) {
        InputEvent event;
        while (platform->poll(event))
            handle_event(event, states, windows, renderers, api);

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - last).count();
        last = now;

        bool any_open = false;
        for (size_t i = 0; i < windows.size(); ++i) {
            if (windows[i]->should_close()) continue;
            any_open = true;

            WindowState &state = states[i];
            if (state.auto_rotate) state.model_yaw += dt * 0.6f;
            state.flash = std::max(0.0f, state.flash - dt * 1.5f);

            Vec3 wish(0.0f);
            const Vec3 front = camera_front(state);
            const Vec3 right = camera_right(state);
            if (state.move_forward) wish = wish + front;
            if (state.move_back) wish = wish - front;
            if (state.move_left) wish = wish - right;
            if (state.move_right) wish = wish + right;
            if (glm::length(wish) > 0.0f) state.position = state.position + glm::normalize(wish) * (2.5f * dt);

            state.title_timer += dt;
            if (state.title_timer >= 0.2f) {
                state.title_timer = 0.0f;
                windows[i]->set_title(state_title(state, api));
            }

            RenderFrame frame = make_frame(state, api);
            renderers[i]->draw(frame);
            renderers[i]->present();
        }

        if (!any_open) break;
        ++rendered_frames;
        if (frames > 0 && rendered_frames >= frames) break;
        platform->delay(16);
    }

    // Destroy API objects and windows before SDL_Quit; Vulkan/Wayland swapchain
    // teardown still needs the live SDL display connection.
    renderers.clear();
    windows.clear();
    platform->shutdown();
    return 0;
}

}   // namespace demo

int main(int argc, char **argv) {
    using namespace demo;

    const Api api = builtin_api();
    int windows = 1;
    int frames = 0;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--windows") == 0 && i + 1 < argc) {
            windows = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::printf("usage: %s [--windows N] [--frames N]\n", argv[0]);
            std::printf("       backend: %s\n", api_name(api));
            return 0;
        } else {
            std::fprintf(stderr, "unknown argument '%s' (try --help)\n", argv[i]);
            return 2;
        }
    }

    return run_demo(api, windows, frames);
}
