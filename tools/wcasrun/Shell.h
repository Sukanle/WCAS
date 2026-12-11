#pragma once

#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

#include <boost/json.hpp>
#include "SKL/EPCD/Core/Result.h"

#include "SKL/WCAS/WCAS.h"

#include "SKL/WCAS/Private/SDM/POSIX/Channel.h"
#include "Launch.h"
#include "Options.h"

namespace cmdly {
class Terminal;
}   // namespace cmdly

namespace wcasrun {

namespace sdm = skl::wcas::impl::sdm::posix;

using skl::wcas::Controller;
using skl::wcas::Image;
using skl::wcas::Size;

struct FrameBarrier {
    uint64_t commits = 0;
    uint64_t frames = 0;
};

/// Reads one command line at a time and runs it against a launched app.
class Shell {
public:
    Shell(Session session, Options options);
    ~Shell();

    void run();
    void serve();

private:
    using Handler = void (Shell::*)(std::istringstream &);

    struct CommandSpec {
        std::string_view name;
        Handler handler;
    };

    // dispatch / setup
    bool dispatch(const std::string &command, std::istringstream &input);
    void create_terminal();
    void print_startup() const;
    boost::json::object handle_ipc(const boost::json::object &request);
    bool ensure_sdm_channel(size_t bytes, std::string &error);
    bool write_sdm_frame(const Image &image, std::string &error);
    boost::json::object sdm_metadata();
    void stop_sdm_pump();

    // cursor and frame bookkeeping
    void refresh_frame_size();
    void clamp_cursor();
    void sync_cursor_from_device();
    [[nodiscard]] FrameBarrier frame_barrier() const;
    bool wait_for_new_frame(const FrameBarrier &before, int timeout_ms) const;

    // input helpers
    void report_error(const skl::epcd::Error &error) const;
    void sleep_for_key_delay() const;
    void move_cursor();
    void move_to(double x, double y);
    void click_at(const std::string &arguments);
    void nudge(bool vertical, bool positive);
    void inject_key(const std::string &combination, std::chrono::milliseconds hold);
    [[nodiscard]] bool direction_delta(std::string direction, double distance, double &dx, double &dy) const;
    [[nodiscard]] bool try_click_hold(const std::string &token, std::istringstream &args);
    [[nodiscard]] std::string target_app_id() const;
    void select_index(int index);
    void select_by_name(const std::string &name);
    void capture_screenshot(bool wait_fresh);

    // commands
    void cmd_help(std::istringstream &input);
    void cmd_status(std::istringstream &input);
    void cmd_cursor(std::istringstream &input);
    void cmd_list(std::istringstream &input);
    void cmd_surfaces(std::istringstream &input);
    void cmd_activation(std::istringstream &input);
    void cmd_monitor(std::istringstream &input);
    void cmd_sessions(std::istringstream &input);
    void cmd_target(std::istringstream &input);
    void cmd_screenshot(std::istringstream &input);
    void cmd_drag(std::istringstream &input);
    void cmd_move(std::istringstream &input);
    void cmd_click(std::istringstream &input);
    void cmd_up(std::istringstream &input);
    void cmd_down(std::istringstream &input);
    void cmd_left(std::istringstream &input);
    void cmd_right(std::istringstream &input);
    void cmd_center(std::istringstream &input);
    void cmd_key(std::istringstream &input);
    void cmd_hold(std::istringstream &input);
    void cmd_release(std::istringstream &input);
    void cmd_escape(std::istringstream &input);
    void cmd_type(std::istringstream &input);
    void cmd_testdmabuf(std::istringstream &input);

    static const CommandSpec _commands[];

    Session _session;
    Options _options;
    Controller _controller;
    std::unique_ptr<sdm::Channel> _sdm_channel;
    sdm::FrameInfo _sdm_info{};
    std::mutex _sdm_mutex;
    std::thread _sdm_pump_thread;
    std::atomic<bool> _sdm_pump_stop{false};
    std::atomic<uint64_t> _sdm_pump_attempts{0};
    std::atomic<uint64_t> _sdm_pump_writes{0};
    std::atomic<uint64_t> _sdm_pump_errors{0};
    std::string _ipc_path;
    Size _frame;
    uint32_t _screenshot = 0;
    double _mouse_x = -1;
    double _mouse_y = -1;
    // Last compositor-reported position we saw, and whether the CLI cursor was
    // last set by the physical device (true) or by our own injection (false).
    double _device_x = -1.0;
    double _device_y = -1.0;
    bool _cursor_is_device = false;
    std::unique_ptr<cmdly::Terminal> _terminal;
};

}   // namespace wcasrun
