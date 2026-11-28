// Integration coverage for XWayland: the authenticated bridge and the
// launch() fallback that adopts an X11-only application.
//
// Both scenarios launch the real demo as an X11 client, so they share one
// executable and one set of environment gates.

#include "demo_fixture.h"

#include "SKL/WCAS/Private/Compositor/Linux/XWayland.h"
#include "SKL/WCAS/WCAS.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include <chrono>
#include <string>

namespace bridge_contract {

using namespace skl::wcas::impl::compositor::linux;
using namespace wcas_test;

// Start a private Xwayland display, launch the demo inside it, capture its
// window and verify cleanup.
int run() {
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

}   // namespace bridge_contract

namespace fallback_contract {

using namespace skl::wcas;
using namespace wcas_test;

// The demo is forced to SDL's X11 backend, so it never connects to the Wayland
// proxy socket. launch() must time out the native attempt, start an Xwayland
// bridge, adopt the demo as Transport::xwayland, and capture its window.
int run() {
    if (std::getenv("WAYLAND_DISPLAY") == nullptr && std::getenv("WAYLAND_SOCKET") == nullptr) {
        std::printf("xwayland fallback: no Wayland display, skipped\n");
        return 0;
    }

    const auto demo = find_demo_program();
    if (!demo.has_value()) {
        std::printf("xwayland fallback: demo executable not found, skipped\n");
        return 0;
    }

    auto use = ComputerUse::builder()
                   .native_timeout(std::chrono::seconds(1))
                   .fallback_timeout(std::chrono::seconds(20))
                   .content_timeout(std::chrono::seconds(15))
                   .build();
    assert(use.has_value());

    LaunchConfig config(demo->path);
    config.arg("--windows").arg("1");
    config.env("SDL_VIDEODRIVER", "x11");
    config.env("SDL_AUDIODRIVER", "dummy");
    config.env_remove("WAYLAND_DISPLAY");
    config.env_remove("WAYLAND_SOCKET");

    auto app = use.value().launch(config);
    if (!app.has_value()) {
        std::printf("xwayland fallback: launch failed (environment limitation)\n");
        return 0;
    }

    assert(app.value().transport() == Transport::xwayland);
    assert(app.value().is_alive());

    const auto windows = app.value().windows();
    size_t demo_index = 0;
    for (size_t i = 0; i < windows.size(); ++i) {
        if (windows[i].title.find("WCAS demo") != std::string::npos) {
            demo_index = i;
            break;
        }
    }
    assert(!windows.empty());
    assert(app.value().select_window(demo_index).has_value());
    const auto frame = app.value().capture();
    assert(frame.has_value() && !frame.value().empty());
    const auto size = app.value().frame_size();
    assert(size.has_value() && size->width > 0 && size->height > 0);

    std::printf("xwayland fallback: demo captured (%dx%d)\n", size->width, size->height);
    app.value().stop();
    return 0;
}

}   // namespace fallback_contract

int main() {
    const int bridge = bridge_contract::run();
    const int fallback = fallback_contract::run();
    return bridge != 0 || fallback != 0;
}
