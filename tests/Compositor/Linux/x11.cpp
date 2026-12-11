// Integration coverage for X11 window capture using the real demo executable.
// The demo is started with SDL_VIDEODRIVER=x11 on the ambient DISPLAY, then the
// test finds its title and captures that specific window.

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "demo_fixture.h"

using namespace skl::wcas;
using namespace skl::wcas::impl::compositor::linux;
using namespace wcas_test;

int main() {
    const char *display = getenv("DISPLAY");
    if (display == nullptr || display[0] == '\0') {
        printf("x11 capture: no DISPLAY, skipped\n");
        return 0;
    }

    const auto demo = find_demo_program();
    if (!demo.has_value()) {
        printf("x11 capture: demo executable not found, skipped\n");
        return 0;
    }

    const pid_t pid = spawn_demo(*demo, display, "");
    if (pid < 0) {
        printf("x11 capture: could not start demo\n");
        return 1;
    }

    const auto window = wait_demo_window(display, "");
    if (!window.has_value()) {
        stop_demo(pid);
        printf("x11 capture: demo window not found\n");
        return 1;
    }

    auto frame = wait_demo_frame(display, "", *window);
    stop_demo(pid);
    assert(frame.has_value());
    assert(frame->cols > 0 && frame->rows > 0);
    assert(frame->type() == Image::Bgr8);
    (void)x11_frame_has_visible_content(*frame);

    printf("x11 capture: demo window captured (%dx%d)\n", frame->cols, frame->rows);
    return 0;
}
