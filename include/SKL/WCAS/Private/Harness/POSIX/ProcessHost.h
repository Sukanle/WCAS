#pragma once

#include "SKL/WCAS/Private/Config.h"

#include <sys/types.h>

#include <string>

#include "SKL/WCAS/WCAS.h"
#include "SKL/WCAS/Transport.h"

namespace WCAS_IMPL harness::posix {

/// Platform-specific process launch description. The POSIX implementation
/// forks/execs and owns the child process group; a future Windows provider can
/// map the same fields to CreateProcess/job objects.
struct ProcessSpec : LaunchSpec {
    bool inherit_diagnostics = false;
    bool gpu_accelerated = false;
    GraphicsApi graphics_api = GraphicsApi::vulkan;

    bool use_x11 = false;
    std::string display;
    std::string xauthority;
    std::string wayland_socket;
};

/// Owns one launched process/process group. This is deliberately a component,
/// not an ABIX interface: transport providers compose it, while POSIX details
/// (fork, setsid/process group, PDEATHSIG, signals) stay inside the provider.
class ProcessHost {
public:
    ProcessHost() = default;
    ~ProcessHost();
    ProcessHost(const ProcessHost &) = delete;
    ProcessHost &operator=(const ProcessHost &) = delete;
    ProcessHost(ProcessHost &&) = delete;
    ProcessHost &operator=(ProcessHost &&) = delete;

    [[nodiscard]] result<void> spawn(const ProcessSpec &spec);
    [[nodiscard]] pid_t pid() const noexcept { return _child; }
    [[nodiscard]] pid_t process_group() const noexcept { return _process_group; }
    [[nodiscard]] bool alive() const noexcept;
    /// Reap the child if it exited. Returns true once it has exited.
    [[nodiscard]] bool poll_exited() noexcept;
    [[nodiscard]] int exit_status() const noexcept { return _exit_status; }

    void terminate() noexcept;

private:
    pid_t _child = -1;
    pid_t _process_group = -1;
    bool _exited = false;
    int _exit_status = 0;
};

/// SIGINT -> bounded wait -> SIGTERM -> SIGKILL a process group and reap the
/// leader process.
void terminate_group(pid_t pid) noexcept;

}   // namespace harness::posix
