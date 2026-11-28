// Integration coverage for the authenticated XWayland bridge: start a private
// Xwayland display, launch the real demo as an X11 client inside it, capture
// the demo window, and verify cleanup.

#include "demo_fixture.h"

#include "SKL/WCAS/Private/Compositor/Linux/XWayland.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

using namespace skl::wcas::impl::compositor::linux;
using namespace wcas_test;

int main() {
    const char *wayland = std::getenv("WAYLAND_DISPLAY");
    if (wayland == nullptr || wayland[0] == '\0') {
        std::printf("xwayland bridge: no WAYLAND_DISPLAY, skipped\n");
        return 0;
    }

    const auto demo = find_demo_program();
    if (!demo.has_value()) {
        std::printf("xwayland bridge: demo executable not found, skipped\n");
        return 0;
    }

    XwaylandBridge bridge;
    if (!bridge.start(wayland, 29)) {
        std::printf("xwayland bridge: unavailable (Xwayland could not start)\n");
        return 0;
    }

    assert(bridge.running());
    assert(!bridge.display().empty());
    assert(!bridge.xauthority().empty());

    const pid_t pid = spawn_demo(*demo, bridge.display(), bridge.xauthority());
    if (pid < 0) {
        std::printf("xwayland bridge: could not start demo\n");
        bridge.stop();
        return 1;
    }

    const auto window = wait_demo_window(bridge.display(), bridge.xauthority(), 8'000);
    if (!window.has_value()) {
        stop_demo(pid);
        bridge.stop();
        std::printf("xwayland bridge: demo window not found\n");
        return 1;
    }

    auto frame = wait_demo_frame(bridge.display(), bridge.xauthority(), *window);
    stop_demo(pid);
    bridge.stop();
    assert(!bridge.running());
    assert(frame.has_value());
    assert(frame->cols > 0 && frame->rows > 0);

    std::printf("xwayland bridge: demo window captured (%dx%d)\n", frame->cols, frame->rows);
    return 0;
}
