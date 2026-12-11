#include <stdint.h>

#include <chrono>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <fmt/std.h>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/NativeBuf/Linux/DMABufProbe.h"
#include "Shell.h"
#include "Support.h"

namespace wcasrun {

using namespace skl::wcas;
using namespace skl::wcas::impl::native_buf::linux;

void Shell::cmd_help(std::istringstream &) {
    struct Entry {
        const char *usage;
        const char *description;
    };
    static constexpr Entry entries[] = {
        {                              "status",    "show pid, frame size, counters and the selected target"},
        {                         "cursor, pxy",               "show the CLI cursor position and its source"},
        {                   "list, windows, ls",                    "list windows and mark the selected one"},
        {                            "surfaces",                             "list tracked Wayland surfaces"},
        {                            "sessions",                           "list connected Wayland sessions"},
        {         "target, select <index|name>",          "select a target window by index, app_id or title"},
        {                 "activation <on|off>",           "allow or block activation requests from the app"},
        {              "monitor, output <name>",              "move the target window to a Hyprland monitor"},
        {            "screenshot, ss [now|raw]",        "save a PNG; waits for a fresh frame unless now/raw"},
        {                          "move [x y]",      "move the pointer, defaulting to the current position"},
        {                      "drag <dx> <dy>",         "relative pointer motion without pressing a button"},
        {                         "click [x y]",                    "click at the current or given position"},
        {       "click <hold> <dir> [distance]", "press, drag and release; dir = Top/Down/Left/Right/Center"},
        {"up, w / down, s / left, a / right, d",                "nudge the pointer by 8% of the window size"},
        {                           "center, c",                     "move the pointer to the window center"},
        {  "key, press, k <combination> [hold]",        "press a key or chord, e.g. `key ctrl+s`, `key w+a`"},
        {                  "hold <combination>",                      "press and hold keys, e.g. `hold w+a`"},
        {               "release <combination>",                          "release keys pressed with `hold`"},
        {                         "escape, esc",                                              "press Escape"},
        {                         "type <text>",                          "type text into the target window"},
        {                     "testdmabuf [fd]",        "probe tracked or explicit DMA-BUF file descriptors"},
        {                             "help, ?",                                            "show this help"},
        {                       "quit, exit, q",                   "stop the target app and leave the shell"},
    };

    fmt::println("commands:");
    for (const auto &entry : entries)
        fmt::println("  {:<42} {}", entry.usage, entry.description);
    fmt::println("type `quit`, `exit` or `q` to leave the shell");
}

void Shell::cmd_status(std::istringstream &) {
    refresh_frame_size();
    fmt::print("pid={} alive={} commit={} frames={}", _session.app.pid(), _session.app.is_alive(),
        _session.app.total_commit_count(), _session.app.presented_frames());
    if (_frame.width > 0 && _frame.height > 0) fmt::print(" window={}x{}", _frame.width, _frame.height);
    for (const auto &w : _session.app.windows()) {
        if (!w.selected) continue;
        fmt::print(" target_pid={} target='{}'", w.pid, w.title.empty() ? w.app_id : w.title);
    }
    fmt::println("");
}

void Shell::cmd_cursor(std::istringstream &) {
    refresh_frame_size();
    optional<double> cx;
    optional<double> cy;
    const char *source = "?";
    // Adopt the physical position only if the mouse actually moved since we last
    // looked; otherwise report where we last injected.
    sync_cursor_from_device();
    if (_mouse_x >= 0 && _mouse_y >= 0) {
        cx = _mouse_x;
        cy = _mouse_y;
        source = _cursor_is_device ? "device" : "injected";
    }
    if (!cx || !cy) {
        fmt::println(
            "cursor: unknown (move the physical mouse over the app, "
            "or run screenshot/move/center first)");
        return;
    }
    fmt::print("cursor={},{} source={}", static_cast<ssize_t>(*cx), static_cast<ssize_t>(*cy), source);
    if (_frame.width > 0 && _frame.height > 0) fmt::print(" window={}x{}", _frame.width, _frame.height);
    fmt::println("");
}

void Shell::cmd_list(std::istringstream &) {
    const auto wins = _session.app.windows();
    if (wins.empty()) {
        fmt::println("no windows ({} sessions, none rendered) — try `sessions`", _session.app.sessions().size());
        return;
    }
    for (size_t i = 0; i < wins.size(); ++i) {
        const auto &w = wins[i];
        const char *origin = w.origin == WindowOrigin::Toplevel   ? "toplevel"
                           : w.origin == WindowOrigin::Subsurface ? "subsurface"
                                                                  : "bare";
        fmt::println("[{}]{} pid={} sid={} {}x{} [{}] app_id='{}' title='{}'", i, w.selected ? "*" : " ", w.pid,
            w.surface_id, w.width, w.height, origin, w.app_id, w.title);
    }
}

void Shell::cmd_surfaces(std::istringstream &) {
    const auto surfaces = _session.app.surfaces();
    if (surfaces.empty()) {
        fmt::println("no tracked surfaces");
        return;
    }
    for (const auto &s : surfaces)
        fmt::println("pid={} sid={} role='{}' parent={} toplevel={} {}x{} frame={} seq={} app_id='{}' title='{}'",
            s.pid, s.surface_id, s.role, s.parent_surface_id, s.toplevel_id, s.width, s.height, s.has_frame ? 1 : 0,
            s.last_commit_seq, s.app_id, s.title);
}

void Shell::cmd_activation(std::istringstream &input) {
    std::string value;
    input >> value;
    if (value == "on")
        _options.allow_activation = true;
    else if (value == "off")
        _options.allow_activation = false;
    _session.app.set_allow_activation(_options.allow_activation);
    fmt::println("activation = {}", _options.allow_activation ? "on" : "off");
}

void Shell::cmd_monitor(std::istringstream &input) {
    std::string name;
    input >> name;
    if (name.empty()) {
        fmt::println(stderr, "usage: monitor <DP-1|DP-2|HDMI-A-1|...>");
        return;
    }
    const auto cls = target_app_id();
    if (cls.empty()) {
        fmt::println("monitor: no window with an app_id (run `list`)");
        return;
    }
    const int rc = hyprctl_move_to_monitor(cls, name);
    fmt::println("monitor: '{}' -> {} ({})", cls, name, rc == 0 ? "ok" : "failed");
}

void Shell::cmd_sessions(std::istringstream &) {
    const auto sessions = _session.app.sessions();
    if (sessions.empty()) {
        fmt::println("no sessions");
        return;
    }
    for (const auto &s : sessions)
        fmt::println(
            "pid={} connected={} matched={} windows={} surfaces={} toplevels={} kbd={} ptr={} keymap={} "
            "cmd='{}'",
            s.pid, s.connected, s.matched, s.windows, s.surfaces, s.toplevels, s.has_keyboard ? 1 : 0,
            s.has_pointer ? 1 : 0, s.has_keymap ? 1 : 0, s.command);
}

void Shell::cmd_target(std::istringstream &input) {
    int index = -1;
    if (input >> index) {
        select_index(index);
        return;
    }
    std::string name;
    std::getline(input >> std::ws, name);
    select_by_name(name);
}

void Shell::cmd_screenshot(std::istringstream &input) {
    // Hard real-time by default: wait until the app presents a frame that is at
    // least as new as this command, so `ss` never returns a frame that predates
    // the interaction. `ss now` skips the wait.
    std::string mode;
    input >> mode;
    capture_screenshot(mode != "now" && mode != "raw");
}

void Shell::cmd_drag(std::istringstream &input) {
    // `drag <dx> <dy>`: move the view/cursor by a 2D delta **without** pressing
    // any button, so a pointer-locked camera follows the motion and the game
    // never sees a click.
    refresh_frame_size();
    sync_cursor_from_device();
    std::string arguments;
    std::getline(input >> std::ws, arguments);
    std::istringstream args(arguments);
    double dx = 0.0;
    double dy = 0.0;
    if (!(args >> dx >> dy)) {
        fmt::println(stderr, "usage: drag <dx> <dy>  e.g. `drag 300 -120`");
        return;
    }
    double x = _mouse_x;
    double y = _mouse_y;
    if (x < 0 || y < 0) {
        x = _frame.width > 0 ? _frame.width / 2.0 : 0.0;
        y = _frame.height > 0 ? _frame.height / 2.0 : 0.0;
    }
    const auto barrier = frame_barrier();
    auto result = _controller.rel_drag({x, y}, {x + dx, y + dy});
    if (!result) {
        report_error(result.error());
        return;
    }
    _mouse_x = x + dx;
    _mouse_y = y + dy;
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_move(std::istringstream &input) {
    refresh_frame_size();
    sync_cursor_from_device();
    double x = _mouse_x;
    double y = _mouse_y;
    if (!(input >> x >> y)) {
        if (_mouse_x < 0 || _mouse_y < 0) {
            fmt::println(stderr, "no known cursor position yet; run screenshot or move X Y");
            return;
        }
        x = _mouse_x;
        y = _mouse_y;
    }
    move_to(clamp_axis(x, _frame.width), clamp_axis(y, _frame.height));
}

void Shell::cmd_click(std::istringstream &input) {
    refresh_frame_size();
    sync_cursor_from_device();
    std::string arguments;
    std::getline(input >> std::ws, arguments);
    std::istringstream args(arguments);
    std::string first;
    if ((args >> first) && try_click_hold(first, args)) return;
    click_at(arguments);
}

void Shell::cmd_up(std::istringstream &) { nudge(true, false); }

void Shell::cmd_down(std::istringstream &) { nudge(true, true); }

void Shell::cmd_left(std::istringstream &) { nudge(false, false); }

void Shell::cmd_right(std::istringstream &) { nudge(false, true); }

void Shell::cmd_center(std::istringstream &) {
    auto captured = _session.app.capture();
    if (!captured) {
        fmt::println("capture failed: {}", error_message(captured.error()));
        return;
    }
    _frame = Size(captured.value().cols, captured.value().rows);
    _mouse_x = _frame.width / 2.0;
    _mouse_y = _frame.height / 2.0;
    const auto barrier = frame_barrier();
    auto result = _controller.move({_mouse_x, _mouse_y});
    if (!result) {
        report_error(result.error());
        return;
    }
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_key(std::istringstream &input) {
    std::string combination;
    std::getline(input >> std::ws, combination);
    if (combination.empty()) {
        fmt::println(stderr,
            "usage: key <combination> [hold]  e.g. `key Enter`, `key Alt-C`, "
            "`key ctrl+s`, `key w+a`, `key Space 3s`, `key Enter 500ms`");
        return;
    }
    // An optional trailing duration makes it a long press.
    std::chrono::milliseconds hold{0};
    split_hold(combination, hold);
    inject_key(combination, hold);
}

void Shell::cmd_hold(std::istringstream &input) {
    std::string combination;
    std::getline(input >> std::ws, combination);
    if (combination.empty()) {
        fmt::println(stderr, "usage: hold <combination>  e.g. `hold w+a`, `hold ctrl`");
        return;
    }
    const auto barrier = frame_barrier();
    sleep_for_key_delay();
    auto result = _controller.key_down(combination);
    if (!result) {
        report_error(result.error());
        return;
    }
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_release(std::istringstream &input) {
    std::string combination;
    std::getline(input >> std::ws, combination);
    if (combination.empty()) {
        fmt::println(stderr, "usage: release <combination>  e.g. `release w+a`, `release ctrl`");
        return;
    }
    const auto barrier = frame_barrier();
    auto result = _controller.key_up(combination);
    if (!result) {
        report_error(result.error());
        return;
    }
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_escape(std::istringstream &) { inject_key("Escape", std::chrono::milliseconds{0}); }

void Shell::cmd_type(std::istringstream &input) {
    std::string text;
    std::getline(input >> std::ws, text);
    const auto barrier = frame_barrier();
    sleep_for_key_delay();
    auto result = _controller.type_text(text);
    if (!result) {
        report_error(result.error());
        return;
    }
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_testdmabuf(std::istringstream &input) {
    int fd = _options.test_dmabuf_fd.value_or(-1);
    input >> fd;
    if (fd >= 0) {
        run_dmabuf_probe(fd);
        return;
    }
    const auto tracked = tracked_dmabuf_fds();
    if (tracked.empty()) {
        fmt::println("no tracked DMA-BUF fds (use --probe-dmabuf)");
        return;
    }
    for (const int candidate : tracked)
        run_dmabuf_probe(candidate);
}


}   // namespace wcasrun
