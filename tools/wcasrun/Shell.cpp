#include <signal.h>
#include <stdint.h>

#include <chrono>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>

#include <unistd.h>

#include <boost/compat/move_only_function.hpp>
#include <boost/json.hpp>
#include <fmt/std.h>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/IPC/POSIX/Server.h"
#include "SKL/WCAS/Private/Image/Png.h"
#include "cmdly/terminal.h"
#include "keypoll.h"
#include "Shell.h"
#include "Support.h"

namespace wcasrun {

using namespace skl::wcas;
namespace ipc = skl::wcas::impl::ipc::posix;

volatile sig_atomic_t g_ipc_stop = 0;

void handle_ipc_stop(int) { g_ipc_stop = 1; }

// clang-format off
const Shell::CommandSpec Shell::_commands[] = {
    {"help", &Shell::cmd_help},
    {"?", &Shell::cmd_help},
    {"status", &Shell::cmd_status},
    {"cursor", &Shell::cmd_cursor},
    {"pxy", &Shell::cmd_cursor},
    {"list", &Shell::cmd_list},
    {"windows", &Shell::cmd_list},
    {"ls", &Shell::cmd_list},
    {"surfaces", &Shell::cmd_surfaces},
    {"activation", &Shell::cmd_activation},
    {"monitor", &Shell::cmd_monitor},
    {"output", &Shell::cmd_monitor},
    {"sessions", &Shell::cmd_sessions},
    {"target", &Shell::cmd_target},
    {"select", &Shell::cmd_target},
    {"screenshot", &Shell::cmd_screenshot},
    {"ss", &Shell::cmd_screenshot},
    {"drag", &Shell::cmd_drag},
    {"move", &Shell::cmd_move},
    {"click", &Shell::cmd_click},
    {"up", &Shell::cmd_up},
    {"w", &Shell::cmd_up},
    {"down", &Shell::cmd_down},
    {"s", &Shell::cmd_down},
    {"left", &Shell::cmd_left},
    {"a", &Shell::cmd_left},
    {"right", &Shell::cmd_right},
    {"d", &Shell::cmd_right},
    {"center", &Shell::cmd_center},
    {"c", &Shell::cmd_center},
    {"key", &Shell::cmd_key},
    {"press", &Shell::cmd_key},
    {"k", &Shell::cmd_key},
    {"hold", &Shell::cmd_hold},
    {"release", &Shell::cmd_release},
    {"escape", &Shell::cmd_escape},
    {"esc", &Shell::cmd_escape},
    {"type", &Shell::cmd_type},
    {"testdmabuf", &Shell::cmd_testdmabuf},
};
// clang-format on

Shell::Shell(Session session, Options options)
    : _session(std::move(session))
    , _options(std::move(options)) {
    auto result = _session.app.controller();
    if (result) {
        _controller = std::move(result.value());
    } else {
        fmt::println(stderr, "controller: {}", error_message(result.error()));
    }
}

Shell::~Shell() { stop_sdm_pump(); }

class SessionAwareIO final : public cmdly::StandardIO {
public:
    explicit SessionAwareIO(boost::compat::move_only_function<bool()> alive, int poll_ms = 100)
        : _alive(std::move(alive))
        , _poll_ms(poll_ms) {}

    cmdly::Key getKey() override {
        enterRawMode();
        cmdly::Key key = cmdly::Key::Ctrl('d');
        const auto polled = wcas::cli::poll_key(STDIN_FILENO, _alive, _poll_ms);
        if (polled.result == wcas::cli::PolledKey::Result::Key) {
            key = polled.length == 1 ? cmdly::Key(polled.bytes[0])
                                     : cmdly::Key(std::string(polled.bytes, static_cast<size_t>(polled.length)));
        }
        exitRawMode();
        return key;
    }

private:
    boost::compat::move_only_function<bool()> _alive;
    int _poll_ms;
};

void Shell::run() {
    print_startup();
    create_terminal();

    std::string line;
    while (_session.app.is_alive()) {
        if (_terminal)
            line = _terminal->readLine("wcas> ");
        else if (!std::getline(std::cin, line)) {
            // A desktop shortcut has no terminal and stdin is usually /dev/null.
            // Do not interpret EOF as "quit" unless the caller explicitly asked
            // for CLI mode; otherwise keep supervising the game until it exits.
            if (!_options.cli)
                while (_session.app.is_alive())
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
            break;
        }

        std::istringstream input(line);
        std::string command;
        input >> command;
        if (command.empty()) continue;
        if (is_quit_command(command)) break;
        if (!dispatch(command, input)) fmt::println("unknown command");
    }

    _session.app.stop();
}

void Shell::serve() {
    std::string path = _options.socket_path.empty() ? ipc::default_socket_path() : _options.socket_path;
    if (path.empty()) {
        fmt::println(stderr, "ipc: XDG_RUNTIME_DIR is not set and no --socket was provided");
        _session.app.stop();
        return;
    }
    _ipc_path = path;
    ipc::Server server(std::move(path), [this](const boost::json::object &request) { return handle_ipc(request); });
    std::string error;
    if (!server.start(error)) {
        fmt::println(stderr, "ipc: {}", error);
        _session.app.stop();
        return;
    }
    _ipc_path = server.path();
    fmt::println("IPC listening on {}", _ipc_path);
    g_ipc_stop = 0;
    signal(SIGINT, handle_ipc_stop);
    signal(SIGTERM, handle_ipc_stop);
    while (_session.app.is_alive() && g_ipc_stop == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    stop_sdm_pump();
    server.stop();
    if (_session.app.is_alive()) _session.app.stop();
}

bool Shell::dispatch(const std::string &command, std::istringstream &input) {
    for (const auto &spec : _commands) {
        if (spec.name != command) continue;
        (this->*spec.handler)(input);
        return true;
    }
    return false;
}

void Shell::create_terminal() {
    if (::isatty(STDIN_FILENO) == 0) return;

    auto io = std::make_shared<SessionAwareIO>([this] { return _session.app.is_alive(); });
    auto history = std::make_shared<cmdly::MemoryHistory>();
    auto completion = std::make_shared<cmdly::Completion>();
    for (const auto &spec : _commands)
        completion->insert(std::string(spec.name));

    _terminal = std::make_unique<cmdly::Terminal>(io, history, completion);
    _terminal->setPromptStyle(cmdly::TextStyle(cmdly::Color::Cyan));
}

void Shell::print_startup() const {
    fmt::println("started pid= {} socket= {} transport= {} graphics={}", _session.app.pid(),
        _session.harness.socket_name(), (_session.app.transport() == Transport::xwayland ? "xwayland" : "native"),
        graphics_api_name(_options.graphics_api));
    fmt::println("capture-backend set, debug={}, output-dir={}, stale-timeout={}s", _options.debug.describe(),
        _options.output_dir, _options.stale_timeout);
    fmt::println("type `help` for the command list, `quit` to stop");
}

// ── frame / cursor bookkeeping ──────────────────────────────────────────────

/// Live size of the app's current frame. Updated from the session whenever input
/// happens, so movement tracks a window that was resized after launch instead of
/// staying bounded by its startup size.
void Shell::refresh_frame_size() {
    if (const auto size = _session.app.frame_size()) _frame = *size;
}

void Shell::clamp_cursor() {
    _mouse_x = clamp_axis(_mouse_x, _frame.width);
    _mouse_y = clamp_axis(_mouse_y, _frame.height);
}

void Shell::sync_cursor_from_device() {
    auto device = _session.app.cursor_position();
    if (!device) return;
    if (_device_x < 0) {
        // First observation: adopt it only if the CLI has no position yet.
        _device_x = device->x;
        _device_y = device->y;
        if (_mouse_x < 0 || _mouse_y < 0) {
            _mouse_x = device->x;
            _mouse_y = device->y;
            _cursor_is_device = true;
        }
        return;
    }
    // Only a *change* in the device position re-seeds the cursor, so a move we
    // just injected (which does not move the physical pointer) is not clobbered
    // by the stale device position.
    if (device->x == _device_x && device->y == _device_y) return;
    // The physical mouse moved: adopt where the user actually is.
    _device_x = device->x;
    _device_y = device->y;
    _mouse_x = device->x;
    _mouse_y = device->y;
    _cursor_is_device = true;
}

FrameBarrier Shell::frame_barrier() const {
    return FrameBarrier{_session.app.total_commit_count(), _session.app.presented_frames()};
}

/// After injecting input the app redraws asynchronously; block until a new
/// frame is on screen so the next capture reflects the input instead of a frame
/// that was already in flight. Prefer `presented_frames` (the app's
/// `wl_surface.frame` -> `wl_callback.done`), which is the strongest "new frame
/// presented" signal; fall back to commits for apps that never request frame
/// callbacks. No-op for XWayland (both counters are Wayland-only).
bool Shell::wait_for_new_frame(const FrameBarrier &before, int timeout_ms) const {
    if (_session.app.transport() != Transport::wayland) return false;
    const bool use_frames = before.frames > 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (_session.app.presented_frames() > before.frames) return true;
        if (!use_frames && _session.app.total_commit_count() > before.commits) {
            // Give the commit handler a beat to publish the frame metadata.
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

// ── input helpers ───────────────────────────────────────────────────────────

void Shell::report_error(const skl::epcd::Error &error) const {
    fmt::println(stderr, "[{}:{}] {}", error.domain, error.value, error_message(error));
}

void Shell::sleep_for_key_delay() const {
    if (_options.key_delay <= 0.0) return;
    fmt::println("key-delay: waiting {:.1f}s — focus the target window now", _options.key_delay);
    std::this_thread::sleep_for(std::chrono::duration<double>(_options.key_delay));
}

void Shell::move_cursor() {
    const auto barrier = frame_barrier();
    auto result = _controller.move({_mouse_x, _mouse_y});
    if (!result) {
        report_error(result.error());
        return;
    }
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::move_to(double x, double y) {
    const auto barrier = frame_barrier();
    auto result = _controller.move({x, y});
    if (!result) {
        report_error(result.error());
        return;
    }
    _mouse_x = x;
    _mouse_y = y;
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::click_at(const std::string &arguments) {
    double x = _mouse_x;
    double y = _mouse_y;
    std::istringstream nums(arguments);
    if (!(nums >> x >> y)) {
        if (_mouse_x < 0 || _mouse_y < 0) {
            fmt::println(stderr, "no known cursor position yet; run screenshot or move X Y");
            return;
        }
        x = _mouse_x;
        y = _mouse_y;
    }
    x = clamp_axis(x, _frame.width);
    y = clamp_axis(y, _frame.height);
    const auto barrier = frame_barrier();
    auto result = _controller.click({x, y});
    if (!result) {
        report_error(result.error());
        return;
    }
    _mouse_x = x;
    _mouse_y = y;
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::nudge(bool vertical, bool positive) {
    refresh_frame_size();
    sync_cursor_from_device();
    if (_mouse_x < 0 || _mouse_y < 0) {
        fmt::println(stderr, "no known cursor position yet; run screenshot first");
        return;
    }
    // Scale the step with the current window so a full traversal takes a similar
    // number of key presses at any window size (8% of the axis, matching the old
    // 100px step on a 1280px window).
    const double step = vertical ? (_frame.height > 0 ? _frame.height * 0.08 : 100.0)
                                 : (_frame.width > 0 ? _frame.width * 0.08 : 100.0);
    const double delta = positive ? step : -step;
    if (vertical)
        _mouse_y += delta;
    else
        _mouse_x += delta;
    clamp_cursor();
    move_cursor();
}

void Shell::inject_key(const std::string &combination, std::chrono::milliseconds hold) {
    const auto barrier = frame_barrier();
    sleep_for_key_delay();
    auto result = _controller.key(combination, hold);
    if (!result) {
        report_error(result.error());
        return;
    }
    wait_for_new_frame(barrier, 1'000);
}

bool Shell::direction_delta(std::string direction, double distance, double &dx, double &dy) const {
    for (char &c : direction)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    if (direction == "r" || direction == "right")
        dx = distance;
    else if (direction == "l" || direction == "left")
        dx = -distance;
    else if (direction == "d" || direction == "down")
        dy = distance;
    else if (direction == "t" || direction == "top" || direction == "up")
        dy = -distance;
    else if (direction == "c" || direction == "center")
        dx = dy = 0.0;
    else
        return false;
    return true;
}

/// Handles `click <hold> <direction> [distance]`; returns false when `token` is
/// not a hold duration, so the caller can treat the line as `click [x y]`.
bool Shell::try_click_hold(const std::string &token, std::istringstream &args) {
    const auto hold = parse_hold(token);
    if (!hold) return false;

    std::string direction;
    double distance = 0.0;
    args >> direction;
    args >> distance;
    double dx = 0.0;
    double dy = 0.0;
    if (!direction_delta(direction, distance, dx, dy)) {
        fmt::println(stderr,
            "usage: click <hold> <Top|Down|Left|Right|Center> [distance]  "
            "e.g. `click 4s R 300`");
        return true;
    }

    double x = _mouse_x;
    double y = _mouse_y;
    if (x < 0 || y < 0) {
        x = _frame.width > 0 ? _frame.width / 2.0 : 0.0;
        y = _frame.height > 0 ? _frame.height / 2.0 : 0.0;
    }
    const auto barrier = frame_barrier();
    auto result = _controller.press_drag({x, y}, {x + dx, y + dy}, *hold);
    if (!result) {
        report_error(result.error());
        return true;
    }
    _mouse_x = x + dx;
    _mouse_y = y + dy;
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
    return true;
}

std::string Shell::target_app_id() const {
    for (const auto &w : _session.app.windows()) {
        if (w.selected && !w.app_id.empty()) return w.app_id;
    }
    for (const auto &w : _session.app.windows()) {
        if (!w.app_id.empty()) return w.app_id;
    }
    return {};
}

void Shell::select_index(int index) {
    auto result = _session.app.select_window(index);
    if (!result) {
        report_error(result.error());
        return;
    }
    fmt::println("target = [{}]", index);
}

void Shell::select_by_name(const std::string &name) {
    const auto wins = _session.app.windows();
    int found = -1;
    for (size_t i = 0; i < wins.size(); ++i) {
        if (wins[i].app_id == name || wins[i].title == name) {
            found = static_cast<int>(i);
            break;
        }
    }
    if (found < 0) {
        fmt::println(stderr, "no window matches '{}' (run `list`)", name);
        return;
    }
    auto result = _session.app.select_window(found);
    if (!result) {
        report_error(result.error());
        return;
    }
    fmt::println("target = [{}] app_id='{}' title='{}'", found, wins[found].app_id, wins[found].title);
}

void Shell::capture_screenshot(bool wait_fresh) {
    bool attempted = false;
    bool fresh = false;
    // Hard real-time: wait until a frame newer than this command exists.
    // wait_for_new_frame uses `presented_frames` (wl_surface.frame ->
    // wl_callback.done) when the app requests those, otherwise it falls back to
    // the commit counter (apps that only use wl_display.sync).
    if (wait_fresh && _session.app.transport() == Transport::wayland) {
        attempted = true;
        fresh = wait_for_new_frame(frame_barrier(), 1'000);
    }

    auto captured = _session.app.capture();
    if (!captured) {
        fmt::println(stderr, "capture failed: [{}:{}] {}", captured.error().domain, captured.error().value,
            error_message(captured.error()));
        return;
    }
    auto name = fmt::format("screenshot-{:02}.png", ++_screenshot);
    const auto path = std::filesystem::path(_options.output_dir) / name;
    if (!skl::wcas::impl::image::write_png(path.string(), captured.value())) {
        fmt::println(stderr, "capture: failed to write {}", path.string());
        return;
    }
    auto log = std::format("saved {} ({}x{})", path.string(), captured.value().cols, captured.value().rows);
    const std::string backend = capture_backend_label(_session.app.last_capture_backend());
    if (!backend.empty()) log += fmt::format(" [{}]", backend);
    if (attempted) log += fmt::format("{}", fresh ? " fresh" : " stale");
    fmt::println("{}", log);
    _frame = Size(captured.value().cols, captured.value().rows);
    if (_mouse_x < 0 || _mouse_y < 0) {
        _mouse_x = _frame.width / 2.0;
        _mouse_y = _frame.height / 2.0;
    }
}


}   // namespace wcasrun
