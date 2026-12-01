#pragma once

#include <string>

#ifndef _WIN32
#  include <sys/types.h>
#endif

#include "SKL/WCAS/Private/Config.h"

namespace WCAS_IMPL compositor::linux {

/// An authenticated XWayland bridge bound to a private Wayland display.
///
/// Starts a dedicated `Xwayland` process that renders into a Wayland surface on
/// the display named by `WAYLAND_DISPLAY`, giving X11-only applications a
/// compatibility path. The process and its Xauthority file are cleaned up on
/// destruction.
class XwaylandBridge {
public:
    XwaylandBridge() = default;
    ~XwaylandBridge();
    XwaylandBridge(const XwaylandBridge &) = delete;
    XwaylandBridge &operator=(const XwaylandBridge &) = delete;

    /// Start Xwayland against `wayland_display`, allocating X display
    /// `display_number` (e.g. 5 for ":5"). Returns false when Xwayland is
    /// unavailable or never becomes reachable.
    bool start(const std::string &wayland_display, int display_number, int width = 1'920, int height = 1'080);
    void stop() noexcept;

    [[nodiscard]] bool running() const noexcept { return _child > 0; }
    [[nodiscard]] const std::string &display() const noexcept { return _display; }
    [[nodiscard]] const std::string &xauthority() const noexcept { return _xauthority; }
    [[nodiscard]] const std::string &runtime_dir() const noexcept { return _runtime_dir; }

private:
    pid_t _child = -1;
    std::string _runtime_dir;
    std::string _display;
    std::string _xauthority;
};

}   // namespace compositor::linux
