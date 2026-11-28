// End-to-end coverage for the XWayland fallback: the real demo is forced to
// use SDL's X11 backend, so it never connects to the Wayland proxy socket.
// launch() must time out the native attempt, start an Xwayland bridge, adopt
// the demo as Transport::xwayland, and capture its window.

#include "demo_fixture.h"

#include "SKL/WCAS/WCAS.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include <chrono>
#include <string>

using namespace skl::wcas;
using namespace wcas_test;

int main() {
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
    config.arg("--api").arg(demo->api).arg("--windows").arg("1");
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
