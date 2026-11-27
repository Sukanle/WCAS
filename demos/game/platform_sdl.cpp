#include "common.h"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <cstdio>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace demo {
namespace {

Key map_key(SDL_Keycode key) {
    switch (key) {
        case SDLK_W:      return Key::W;
        case SDLK_A:      return Key::A;
        case SDLK_S:      return Key::S;
        case SDLK_D:      return Key::D;
        case SDLK_SPACE:  return Key::Space;
        case SDLK_R:      return Key::R;
        case SDLK_ESCAPE: return Key::Escape;
        case SDLK_LEFT:   return Key::Left;
        case SDLK_RIGHT:  return Key::Right;
        case SDLK_UP:     return Key::Up;
        case SDLK_DOWN:   return Key::Down;
        default:          return Key::Unknown;
    }
}

int map_button(Uint8 button) {
    switch (button) {
        case SDL_BUTTON_LEFT:   return 0;
        case SDL_BUTTON_RIGHT:  return 1;
        case SDL_BUTTON_MIDDLE: return 2;
        default:                return -1;
    }
}

class SdlWindow;

class SdlPlatform;

class SdlWindow final : public Window {
public:
    friend class SdlPlatform;

    SdlWindow(SdlPlatform &platform, int index, SDL_Window *window, SDL_GLContext gl)
        : _platform(platform)
        , _index(index)
        , _window(window)
        , _gl(gl) {}
    ~SdlWindow() override;

    [[nodiscard]] int index() const override { return _index; }
    [[nodiscard]] void *native_handle() const override { return _window; }
    [[nodiscard]] int width() const override;
    [[nodiscard]] int height() const override;
    [[nodiscard]] bool should_close() const override { return _closed; }
    void close() override { _closed = true; }
    void set_title(const std::string &title) override;

    bool make_gl_current() override;
    void swap_gl() override;
    [[nodiscard]] void *gl_proc(const char *name) override;
    void set_relative_mouse(bool enabled) override;

    SDL_Window *sdl_window() const { return _window; }
    SDL_WindowID window_id() const { return _window_id; }

private:
    SdlPlatform &_platform;
    int _index = 0;
    SDL_Window *_window = nullptr;
    SDL_GLContext _gl = nullptr;
    SDL_WindowID _window_id = 0;
    bool _closed = false;
};

class SdlPlatform final : public Platform {
public:
    bool init(Api api) override;
    [[nodiscard]] std::unique_ptr<Window> create_window(
        int index, int width, int height, const std::string &title) override;
    bool poll(InputEvent &event) override;
    void delay(int milliseconds) override { SDL_Delay(static_cast<Uint32>(milliseconds)); }
    void shutdown() override;

    void push(InputEvent event) { _events.push_back(event); }
    int index_for(SDL_WindowID id) const;

private:
    void translate(const SDL_Event &event);

    Api _api = Api::GL;
    bool _initialized = false;
    std::deque<InputEvent> _events;
    std::unordered_map<SDL_WindowID, int> _window_ids;
    std::vector<SdlWindow *> _windows;
};

SdlWindow::~SdlWindow() {
    if (_gl != nullptr) SDL_GL_DestroyContext(_gl);
    if (_window != nullptr) SDL_DestroyWindow(_window);
}

int SdlWindow::width() const {
    int w = 0, h = 0;
    if (_window != nullptr) SDL_GetWindowSizeInPixels(_window, &w, &h);
    return std::max(1, w);
}

int SdlWindow::height() const {
    int w = 0, h = 0;
    if (_window != nullptr) SDL_GetWindowSizeInPixels(_window, &w, &h);
    return std::max(1, h);
}

void SdlWindow::set_title(const std::string &title) {
    if (_window != nullptr) SDL_SetWindowTitle(_window, title.c_str());
}

bool SdlWindow::make_gl_current() { return _gl != nullptr && SDL_GL_MakeCurrent(_window, _gl); }

void SdlWindow::swap_gl() {
    if (_gl != nullptr) SDL_GL_SwapWindow(_window);
}

void *SdlWindow::gl_proc(const char *name) { return reinterpret_cast<void *>(SDL_GL_GetProcAddress(name)); }

void SdlWindow::set_relative_mouse(bool enabled) {
    if (_window != nullptr) SDL_SetWindowRelativeMouseMode(_window, enabled);
}

bool SdlPlatform::init(Api api) {
    _api = api;
    SDL_SetMainReady();

    if (api == Api::GL) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
    _initialized = true;

    if (api == Api::VK) {
        if (!SDL_Vulkan_LoadLibrary(nullptr)) {
            std::fprintf(stderr, "SDL_Vulkan_LoadLibrary failed: %s\n", SDL_GetError());
            return false;
        }
    }
    return true;
}

std::unique_ptr<Window> SdlPlatform::create_window(int index, int width, int height, const std::string &title) {
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (_api == Api::GL) flags |= SDL_WINDOW_OPENGL;
    if (_api == Api::VK) flags |= SDL_WINDOW_VULKAN;

    SDL_Window *window = SDL_CreateWindow(title.c_str(), width, height, flags);
    if (window == nullptr) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return nullptr;
    }

    SDL_GLContext gl = nullptr;
    if (_api == Api::GL) {
        gl = SDL_GL_CreateContext(window);
        if (gl == nullptr) {
            std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
            SDL_DestroyWindow(window);
            return nullptr;
        }
        SDL_GL_MakeCurrent(window, gl);
        SDL_GL_SetSwapInterval(1);
    }

    auto out = std::make_unique<SdlWindow>(*this, index, window, gl);
    const SDL_WindowID id = SDL_GetWindowID(window);
    out->_window_id = id;
    _window_ids[id] = index;
    _windows.push_back(out.get());
    return out;
}

int SdlPlatform::index_for(SDL_WindowID id) const {
    const auto it = _window_ids.find(id);
    return it == _window_ids.end() ? -1 : it->second;
}

void SdlPlatform::translate(const SDL_Event &event) {
    InputEvent out;
    switch (event.type) {
        case SDL_EVENT_QUIT:
            for (SdlWindow *window : _windows) {
                if (window == nullptr) continue;
                InputEvent close;
                close.type = InputEvent::Type::Close;
                close.window = window->index();
                push(close);
            }
            break;

        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: {
            out.type = InputEvent::Type::Close;
            out.window = index_for(event.window.windowID);
            if (out.window >= 0) push(out);
            break;
        }

        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: {
            const int index = index_for(event.window.windowID);
            if (index < 0) break;
            SDL_Window *window = SDL_GetWindowFromID(event.window.windowID);
            int w = event.window.data1;
            int h = event.window.data2;
            if (window != nullptr) SDL_GetWindowSizeInPixels(window, &w, &h);
            out.type = InputEvent::Type::Resize;
            out.window = index;
            out.width = w;
            out.height = h;
            push(out);
            break;
        }

        case SDL_EVENT_MOUSE_MOTION:
            out.type = InputEvent::Type::MouseMove;
            out.window = index_for(event.motion.windowID);
            out.x = static_cast<int>(event.motion.x);
            out.y = static_cast<int>(event.motion.y);
            out.dx = static_cast<int>(event.motion.xrel);
            out.dy = static_cast<int>(event.motion.yrel);
            if (out.window >= 0) push(out);
            break;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:   {
            const int button = map_button(event.button.button);
            if (button < 0) break;
            out.type =
                event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? InputEvent::Type::MouseDown : InputEvent::Type::MouseUp;
            out.window = index_for(event.button.windowID);
            out.x = static_cast<int>(event.button.x);
            out.y = static_cast<int>(event.button.y);
            out.button = button;
            if (out.window >= 0) push(out);
            break;
        }

        case SDL_EVENT_MOUSE_WHEEL:
            out.type = InputEvent::Type::Scroll;
            out.window = index_for(event.wheel.windowID);
            out.scroll = event.wheel.y;
            if (out.window >= 0) push(out);
            break;

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:   {
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat) break;
            const Key key = map_key(event.key.key);
            if (key == Key::Unknown) break;
            out.type = event.type == SDL_EVENT_KEY_DOWN ? InputEvent::Type::KeyDown : InputEvent::Type::KeyUp;
            out.window = index_for(event.key.windowID);
            out.key = key;
            if (out.window >= 0) push(out);
            break;
        }

        default: break;
    }
}

bool SdlPlatform::poll(InputEvent &event) {
    while (_events.empty()) {
        SDL_Event sdl_event;
        if (!SDL_PollEvent(&sdl_event)) return false;
        translate(sdl_event);
    }
    event = _events.front();
    _events.pop_front();
    return true;
}

void SdlPlatform::shutdown() {
    _windows.clear();
    _window_ids.clear();
    _events.clear();
    if (_initialized) {
        SDL_Quit();
        _initialized = false;
    }
}

}   // namespace

std::unique_ptr<Platform> create_platform() { return std::make_unique<SdlPlatform>(); }

}   // namespace demo
