#include <signal.h>
#include <stdlib.h>

#include <fstream>
#include <string>
#include <vector>
#include <chrono>
#include <thread>

#ifdef _WIN32
#else
#  include <fcntl.h>
#  include <unistd.h>
#  include <sys/wait.h>
#  ifdef __linux__
#    include <sys/prctl.h>
#  endif
#endif

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Debug.h"
#include "SKL/WCAS/Private/Harness/POSIX/ProcessHost.h"

namespace WCAS_IMPL harness::posix {
namespace {
skl::epcd::Error code(errc value) { return make_error(value); }

#ifdef __linux__
bool process_is_zombie(pid_t pid) {
    std::ifstream file("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!std::getline(file, line)) return false;
    const auto close_paren = line.rfind(')');
    if (close_paren == std::string::npos || close_paren + 2 >= line.size()) return false;
    return line[close_paren + 2] == 'Z';
}
#endif
}   // namespace

ProcessHost::~ProcessHost() { terminate(); }

result<void> ProcessHost::spawn(const ProcessSpec &spec) {
    if (spec.program.empty()) return code(errc::process_spawn_failed);
    if (_child > 0 && !_exited) return code(errc::process_spawn_failed);

    const pid_t child = ::fork();
    if (child < 0) return code(errc::process_spawn_failed);
    if (child == 0) {
        ::setpgid(0, 0);
#ifdef __linux__
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
        if (!spec.inherit_diagnostics) {
            const int fd = ::open("/dev/null", O_WRONLY | O_CLOEXEC);
            if (fd >= 0) {
                ::dup2(fd, 1);
                ::dup2(fd, 2);
                if (fd > 2) ::close(fd);
            }
        }
        if (spec.current_dir) ::chdir(spec.current_dir->c_str());
        if (spec.use_x11) {
            ::setenv("DISPLAY", spec.display.c_str(), 1);
            ::setenv("XAUTHORITY", spec.xauthority.c_str(), 1);
            ::setenv("XDG_SESSION_TYPE", "x11", 1);
            ::unsetenv("WAYLAND_DISPLAY");
        } else {
            // Force the native path even when the host session also exposes
            // Xwayland. Wine/Proton otherwise prefers DISPLAY and renders the
            // window as an X11 client, which never connects to the WCAS proxy.
            // The X11 fallback branch below re-adds DISPLAY and WAYLAND is
            // cleared there, so the two transports stay disjoint.
            ::unsetenv("DISPLAY");
            ::unsetenv("XAUTHORITY");
            ::setenv("XDG_SESSION_TYPE", "wayland", 1);
            ::setenv("WAYLAND_DISPLAY", spec.wayland_socket.c_str(), 1);
            ::setenv("GDK_BACKEND", "wayland", 1);
            ::setenv("QT_QPA_PLATFORM", "wayland", 1);
        }
        if (!spec.gpu_accelerated) ::setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
        switch (spec.graphics_api) {
            case GraphicsApi::opengl: ::setenv("PROTON_USE_WINED3D", "1", 1); break;
            case GraphicsApi::vulkan:
                ::unsetenv("PROTON_USE_WINED3D");
                {
                    // Preserve overrides inherited from the launcher (DXVK
                    // d3dcompiler entries, winemenubuilder, ...); only disable
                    // the D3D modules that this game handles natively.
                    std::string overrides;
                    if (const char *existing = ::getenv("WINEDLLOVERRIDES"); existing != nullptr && *existing != '\0') {
                        overrides = existing;
                        overrides += ';';
                    }
                    overrides += "d3d9,d3d10core,d3d11,dxgi=n";
                    ::setenv("WINEDLLOVERRIDES", overrides.c_str(), 1);
                }
                break;
            case GraphicsApi::dxvk: ::unsetenv("PROTON_USE_WINED3D"); break;
        }
        for (const auto &e : spec.env) {
            if (e.second)
                ::setenv(e.first.c_str(), e.second->c_str(), 1);
            else
                ::unsetenv(e.first.c_str());
        }
        if (spec.use_x11) {
            // Force X11 last: the caller's env may enable Wayland (e.g.
            // PROTON_ENABLE_WAYLAND=1 from the wrapper) and is applied just
            // above. Without clearing it the fallback still runs winewayland,
            // which hits an unimplemented INBV path on some Proton builds
            // (ntoskrnl.exe.InbvAcquireDisplayOwnership) and aborts the game.
            ::unsetenv("WAYLAND_DISPLAY");
            ::unsetenv("PROTON_ENABLE_WAYLAND");
            ::unsetenv("PROTON_USE_WAYLAND");
            ::unsetenv("GDK_BACKEND");
            ::unsetenv("QT_QPA_PLATFORM");
        }
        std::vector<char *> argv{const_cast<char *>(spec.program.c_str())};
        for (const auto &arg : spec.args)
            argv.push_back(const_cast<char *>(arg.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        _exit(127);
    }

    ::setpgid(child, child);
    _child = child;
    _process_group = child;
    _exited = false;
    _exit_status = 0;
    return skl::epcd::Status::success();
}

bool ProcessHost::alive() const noexcept {
    if (_exited || _child <= 0) return false;
    if (::kill(_child, 0) != 0) return false;
#ifdef __linux__
    if (process_is_zombie(_child)) return false;
#endif
    return true;
}

bool ProcessHost::poll_exited() noexcept {
    if (_exited || _child <= 0) return true;
    int status = 0;
    const pid_t result = ::waitpid(_child, &status, WNOHANG);
    if (result != _child) return false;
    _exited = true;
    _exit_status = status;
    return true;
}

void ProcessHost::terminate() noexcept {
    if (_child > 0 && !_exited) {
        terminate_group(_process_group > 0 ? _process_group : _child);
        _exited = true;
    }
    _child = -1;
    _process_group = -1;
}

void terminate_group(pid_t pid) noexcept {
    if (pid <= 0) return;
    debug_trace(DebugCategory::Harness, fmt::format("terminating process group pid={}", pid));
    const auto group = -pid;
    ::kill(group, SIGINT);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    int status = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        if (::waitpid(pid, &status, WNOHANG) == pid) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ::kill(group, SIGTERM);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    ::kill(group, SIGKILL);
    (void)::waitpid(pid, &status, 0);
}

}   // namespace harness::posix
