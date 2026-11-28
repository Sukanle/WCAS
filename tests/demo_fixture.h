#pragma once

// Shared helpers for integration tests that launch the demo executables.
//
// The test targets receive WCAS_DEMO_GL / WCAS_DEMO_VK as compile definitions
// from the top-level CMakeLists, so tests work from any build directory.

#include "SKL/WCAS/Private/Compositor/Linux/X11.h"
#include "SKL/WCAS/WCAS.h"
#include "SKL/WCAS/Window.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace wcas_test {

struct DemoProgram {
    std::string path;
    std::string api;
};

inline bool executable(const char *path) { return path != nullptr && path[0] != '\0' && ::access(path, X_OK) == 0; }

/// Prefer Vulkan, then OpenGL. Windows/D3D demos are not used here because the
/// Linux integration tests run natively and Xwayland is an X11 surface.
inline std::optional<DemoProgram> find_demo_program() {
#ifdef WCAS_DEMO_VK
    if (executable(WCAS_DEMO_VK)) return DemoProgram{WCAS_DEMO_VK, "vk"};
#endif
#ifdef WCAS_DEMO_GL
    if (executable(WCAS_DEMO_GL)) return DemoProgram{WCAS_DEMO_GL, "gl"};
#endif
    if (executable(std::getenv("WCAS_DEMO_VK"))) return DemoProgram{std::getenv("WCAS_DEMO_VK"), "vk"};
    if (executable(std::getenv("WCAS_DEMO_GL"))) return DemoProgram{std::getenv("WCAS_DEMO_GL"), "gl"};
    return std::nullopt;
}

inline pid_t spawn_demo(const DemoProgram &demo, const std::string &display, const std::string &xauthority) {
    const pid_t pid = ::fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (!display.empty()) ::setenv("DISPLAY", display.c_str(), 1);
        if (!xauthority.empty()) ::setenv("XAUTHORITY", xauthority.c_str(), 1);
        ::setenv("SDL_VIDEODRIVER", "x11", 1);
        ::setenv("SDL_AUDIODRIVER", "dummy", 1);
        ::unsetenv("WAYLAND_DISPLAY");
        ::unsetenv("WAYLAND_SOCKET");
        ::execl(demo.path.c_str(), demo.path.c_str(), "--api", demo.api.c_str(), "--windows", "1",
            static_cast<char *>(nullptr));
        ::_exit(127);
    }
    return pid;
}

inline void stop_demo(pid_t pid) {
    if (pid <= 0) return;
    ::kill(pid, SIGTERM);
    int status = 0;
    ::waitpid(pid, &status, 0);
}

inline std::optional<cv::Mat> wait_demo_frame(const std::string &display, const std::string &xauthority,
    const skl::wcas::WindowInfo &window, int timeout_ms = 5'000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        auto frame = skl::wcas::impl::compositor::linux::capture_x11_window(display, xauthority, window.target.value);
        if (frame.has_value()
            && !frame.value().empty()
            && skl::wcas::impl::compositor::linux::x11_frame_has_visible_content(frame.value())) {
            return frame.value();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return std::nullopt;
}

inline std::optional<skl::wcas::WindowInfo> wait_demo_window(
    const std::string &display, const std::string &xauthority, int timeout_ms = 5'000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        auto windows = skl::wcas::impl::compositor::linux::list_x11_windows(display, xauthority);
        if (windows.has_value()) {
            for (const auto &window : windows.value()) {
                if (window.title.find("WCAS demo") != std::string::npos) return window;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return std::nullopt;
}

}   // namespace wcas_test
