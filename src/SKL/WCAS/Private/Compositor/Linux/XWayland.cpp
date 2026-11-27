#include <stdlib.h>
#include <signal.h>

#include <random>
#include <fstream>

#ifdef _WIN32
#else
#  include <fcntl.h>
#  include <unistd.h>
#  include <sys/stat.h>
#  include <sys/wait.h>
#  ifdef __linux
#    include <xcb/xcb.h>
#  endif
#endif

#include "SKL/WCAS/Private/Debug.h"
#include "SKL/WCAS/Private/Compositor/Linux/XWayland.h"

namespace WCAS_IMPL compositor::linux {
namespace {

/// 128-bit MIT-MAGIC-COOKIE-1 value rendered as hex.
std::string generate_cookie() {
    std::random_device device;
    std::mt19937_64 generator(device());
    std::uniform_int_distribution<int> distribution(0, 15);
    static constexpr char digits[] = "0123456789abcdef";
    std::string cookie;
    cookie.reserve(32);
    for (int i = 0; i < 32; ++i)
        cookie += digits[distribution(generator)];
    return cookie;
}

/// Write a FamilyWild Xauthority file so the cookie matches any local display.
bool write_xauthority(const std::string &path, const std::string &cookie) {
    std::ofstream file(path, std::ios::trunc);
    if (!file) return false;
    file << "ffff 0000 0000 MIT-MAGIC-COOKIE-1 " << cookie << "\n";
    return file.good();
}

/// Probe the display until Xwayland starts serving, or `timeout_ms` elapses.
bool wait_until_serving(const std::string &display, int timeout_ms) {
    constexpr int step_ms = 50;
    for (int waited = 0; waited <= timeout_ms; waited += step_ms) {
        xcb_connection_t *connection = xcb_connect(display.c_str(), nullptr);
        if (connection != nullptr && !xcb_connection_has_error(connection)) {
            xcb_disconnect(connection);
            return true;
        }
        if (connection != nullptr) xcb_disconnect(connection);
        ::usleep(step_ms * 1'000);
    }
    return false;
}

}   // namespace

XwaylandBridge::~XwaylandBridge() { stop(); }

bool XwaylandBridge::start(const std::string &wayland_display, int display_number, int width, int height) {
    if (running()) return false;
    if (width < 160 || height < 120) return false;
    if (::access("/usr/bin/Xwayland", X_OK) != 0 && ::access("/usr/local/bin/Xwayland", X_OK) != 0) {
        return false;
    }

    const char *runtime = std::getenv("XDG_RUNTIME_DIR");
    _runtime_dir =
        std::string(runtime != nullptr ? runtime : "/tmp") + "/wcas-xwayland-" + std::to_string(display_number);
    if (::mkdir(_runtime_dir.c_str(), 0700) != 0 && errno != EEXIST) return false;

    _display = ":" + std::to_string(display_number);
    _xauthority = _runtime_dir + "/Xauthority";
    debug_trace(
        DebugCategory::Xwayland, fmt::format("bridge starting display={} wayland={}", _display, wayland_display));
    const std::string cookie = generate_cookie();
    if (!write_xauthority(_xauthority, cookie)) return false;

    _child = ::fork();
    if (_child < 0) {
        _child = -1;
        stop();
        return false;
    }
    if (_child == 0) {
        // Child: bind the bridge to the private Wayland display and serve X.
        ::setenv("WAYLAND_DISPLAY", wayland_display.c_str(), 1);
        ::unsetenv("DISPLAY");
        if (::getenv("WCAS_XWAYLAND_TRACE") != nullptr) {
            ::setenv("WAYLAND_DEBUG", "1", 1);
            const std::string log = "/tmp/wcas-xwayland-trace.log";
            const int fd = ::open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd >= 0) {
                ::dup2(fd, 2);
                ::close(fd);
            }
        }
        const std::string geometry = std::to_string(width) + "x" + std::to_string(height);
        ::execlp("Xwayland", "Xwayland", _display.c_str(), "-auth", _xauthority.c_str(), "-geometry", geometry.c_str(),
            "-noreset", static_cast<char *>(nullptr));
        _exit(127);
    }

    if (!wait_until_serving(_display, 5'000)) {
        debug_trace(DebugCategory::Xwayland, fmt::format("bridge failed to serve display={}", _display));
        stop();
        return false;
    }
    debug_trace(DebugCategory::Xwayland,
        fmt::format("bridge serving display={} (child pid={})", _display, static_cast<long>(_child)));
    return true;
}

void XwaylandBridge::stop() noexcept {
    if (_child > 0) {
        ::kill(_child, SIGTERM);
        int status = 0;
        while (::waitpid(_child, &status, 0) < 0 && errno == EINTR) {}
        _child = -1;
    }
    if (!_runtime_dir.empty()) {
        if (!_xauthority.empty()) ::unlink(_xauthority.c_str());
        ::rmdir(_runtime_dir.c_str());
        _runtime_dir.clear();
        _xauthority.clear();
    }
    _display.clear();
}

}   // namespace compositor::linux
