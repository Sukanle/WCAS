#include <stdint.h>

#include <chrono>
#include <limits>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <boost/json.hpp>
#include <fmt/std.h>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/IPC/POSIX/Server.h"
#include "SKL/WCAS/Private/Image/Png.h"
#include "SKL/WCAS/Private/SDM/POSIX/Channel.h"
#include "Shell.h"
#include "Support.h"

namespace wcasrun {

using namespace skl::wcas;
namespace ipc = skl::wcas::impl::ipc::posix;

void Shell::stop_sdm_pump() {
    _sdm_pump_stop.store(true, std::memory_order_release);
    if (_sdm_pump_thread.joinable()) _sdm_pump_thread.join();
    _sdm_pump_stop.store(false, std::memory_order_release);
}

bool Shell::write_sdm_frame(const Image &image, std::string &error) {
    error.clear();
    if (image.empty() || image.depth() != Image::Depth8U || (image.channels() != 3 && image.channels() != 4)) {
        error = "unsupported capture format for SDM";
        return false;
    }
    const size_t bytes = image.step[0] * image.rows;
    if (bytes > std::numeric_limits<uint32_t>::max()) {
        error = "frame too large for SDM channel";
        return false;
    }

    std::lock_guard lock(_sdm_mutex);
    if (!ensure_sdm_channel(bytes, error)) return false;

    sdm::FrameInfo info;
    info.width = static_cast<uint32_t>(image.cols);
    info.height = static_cast<uint32_t>(image.rows);
    info.stride = static_cast<uint32_t>(image.step[0]);
    info.format = image.channels() == 3 ? sdm::PixelFormat::Bgr8 : sdm::PixelFormat::Bgra8;
    info.timestamp_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    if (!_sdm_channel->write(image.data(), bytes, info, error)) return false;
    _sdm_info = info;
    return true;
}

boost::json::object Shell::sdm_metadata() {
    std::lock_guard lock(_sdm_mutex);
    boost::json::object result;
    result["running"] = _sdm_pump_thread.joinable() && !_sdm_pump_stop.load(std::memory_order_acquire);
    result["attempts"] = _sdm_pump_attempts.load(std::memory_order_acquire);
    result["writes"] = _sdm_pump_writes.load(std::memory_order_acquire);
    result["errors"] = _sdm_pump_errors.load(std::memory_order_acquire);
    const std::string backend = capture_backend_label(_session.app.last_capture_backend());
    if (!backend.empty()) result["backend"] = backend;
    if (!_sdm_channel) return result;
    result["channel"] = _sdm_channel->name();
    result["seq"] = _sdm_channel->latest_seq();
    result["slot_count"] = _sdm_channel->slot_count();
    result["slot_bytes"] = _sdm_channel->slot_bytes();
    if (_sdm_info.width > 0 && _sdm_info.height > 0) {
        result["width"] = _sdm_info.width;
        result["height"] = _sdm_info.height;
        result["stride"] = _sdm_info.stride;
        result["format"] = _sdm_info.format == sdm::PixelFormat::Bgr8 ? "bgr8" : "bgra8";
    }
    return result;
}

boost::json::object Shell::handle_ipc(const boost::json::object &request) {
    using boost::json::array;
    using boost::json::object;

    const auto *method_it = request.find("method");
    if (method_it == request.end() || !method_it->value().is_string()) return ipc::error(-32'600, "missing method");

    const std::string method(method_it->value().as_string());
    object params;
    if (const auto *params_it = request.find("params"); params_it != request.end() && params_it->value().is_object())
        params = params_it->value().as_object();

    const auto number = [&params](std::string_view key, double fallback) {
        const auto *it = params.find(key);
        return it == params.end() ? fallback : it->value().to_number<double>();
    };
    const auto text = [&params](std::string_view key) -> std::string {
        const auto *it = params.find(key);
        return it == params.end() ? std::string{} : std::string(it->value().as_string());
    };
    const auto ok = [](boost::json::value result = boost::json::object{}) { return ipc::success(std::move(result)); };
    const auto fail = [](int code, std::string message) { return ipc::error(code, std::move(message)); };

    if (method == "hello") {
        object result;
        result["protocol"] = ipc::kProtocolVersion;
        result["pid"] = _session.app.pid();
        result["transport"] = _session.app.transport() == Transport::xwayland ? "xwayland" : "native_wayland";
        result["socket"] = _ipc_path;
        array capabilities;
        for (const char *capability : {"capture", "input", "pointer", "keyboard", "windows", "stop", "sdm", "frames"}) {
            capabilities.emplace_back(capability);
        }
        if (_controller.has_relative_pointer()) capabilities.emplace_back("relative_pointer");
        if (_controller.has_touch()) capabilities.emplace_back("touch");
        result["capabilities"] = std::move(capabilities);
        result["relative_pointer"] = _controller.has_relative_pointer();
        result["touch"] = _controller.has_touch();
        refresh_frame_size();
        if (_frame.width > 0 && _frame.height > 0)
            result["frame"] = object{
                { "width",  _frame.width},
                {"height", _frame.height}
            };

        const auto windows = _session.app.windows();
        if (!windows.empty()) result["app_id"] = windows.front().app_id;
        return ok(std::move(result));
    }

    if (method == "status") {
        refresh_frame_size();
        const auto windows = _session.app.windows();
        object result;
        result["pid"] = _session.app.pid();
        result["alive"] = _session.app.is_alive();
        result["transport"] = _session.app.transport() == Transport::xwayland ? "xwayland" : "native_wayland";
        result["commit"] = _session.app.total_commit_count();
        result["frames"] = _session.app.presented_frames();
        result["windows"] = static_cast<uint64_t>(windows.size());
        result["socket"] = _ipc_path;
        result["relative_pointer"] = _controller.has_relative_pointer();
        result["touch"] = _controller.has_touch();
        if (_frame.width > 0 && _frame.height > 0)
            result["frame"] = object{
                { "width",  _frame.width},
                {"height", _frame.height}
            };

        return ok(std::move(result));
    }

    if (method == "capture") {
        auto captured = _session.app.capture();
        if (!captured) return fail(-32'001, error_message(captured.error()));
        auto png = skl::wcas::impl::image::encode_png(captured.value());
        if (!png) return fail(-32'002, "PNG encoding failed");
        std::vector<unsigned char> encoded(png.value().begin(), png.value().end());
        _frame = Size(captured.value().cols, captured.value().rows);
        object result;
        result["format"] = "png";
        result["width"] = _frame.width;
        result["height"] = _frame.height;
        const std::string backend = capture_backend_label(_session.app.last_capture_backend());
        if (!backend.empty()) result["backend"] = backend;
        result["data"] =
            ipc::base64_encode(std::string_view(reinterpret_cast<const char *>(encoded.data()), encoded.size()));
        return ok(std::move(result));
    }

    if (method == "capture_sdm") {
        auto captured = _session.app.capture();
        if (!captured) return fail(-32'001, error_message(captured.error()));
        std::string error;
        if (!write_sdm_frame(captured.value(), error)) return fail(-32'006, std::move(error));
        _frame = Size(captured.value().cols, captured.value().rows);
        return ok(sdm_metadata());
    }

    if (method == "frames.subscribe") {
        stop_sdm_pump();
        auto captured = _session.app.capture();
        if (!captured) return fail(-32'001, error_message(captured.error()));
        std::string error;
        if (!write_sdm_frame(captured.value(), error)) return fail(-32'006, std::move(error));

        const double fps = std::clamp(number("fps", 30.0), 1.0, 240.0);
        const auto interval = std::chrono::milliseconds(std::max(1, static_cast<int>(1000.0 / fps)));
        _sdm_pump_stop.store(false, std::memory_order_release);
        _sdm_pump_attempts.store(0, std::memory_order_release);
        _sdm_pump_writes.store(0, std::memory_order_release);
        _sdm_pump_errors.store(0, std::memory_order_release);
        _sdm_pump_thread = std::thread([this, interval] {
            while (!_sdm_pump_stop.load(std::memory_order_acquire)) {
                _sdm_pump_attempts.fetch_add(1, std::memory_order_acq_rel);
                auto frame = _session.app.capture();
                if (frame) {
                    std::string error;
                    if (write_sdm_frame(frame.value(), error))
                        _sdm_pump_writes.fetch_add(1, std::memory_order_acq_rel);
                    else
                        _sdm_pump_errors.fetch_add(1, std::memory_order_acq_rel);

                } else
                    _sdm_pump_errors.fetch_add(1, std::memory_order_acq_rel);

                const auto deadline = std::chrono::steady_clock::now() + interval;
                while (!_sdm_pump_stop.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
        });

        auto metadata = sdm_metadata();
        metadata["fps"] = fps;
        metadata["running"] = true;
        return ok(std::move(metadata));
    }

    if (method == "frames.unsubscribe") {
        stop_sdm_pump();
        auto metadata = sdm_metadata();
        metadata["running"] = false;
        return ok(std::move(metadata));
    }

    if (method == "frames.status") return ok(sdm_metadata());

    if (method == "pointer.move" || method == "pointer.click") {
        refresh_frame_size();
        const double x = clamp_axis(number("x", _frame.width / 2.0), _frame.width);
        const double y = clamp_axis(number("y", _frame.height / 2.0), _frame.height);
        auto result = method == "pointer.click" ? _controller.click({x, y}) : _controller.move({x, y});
        if (!result) return fail(-32'003, error_message(result.error()));
        _mouse_x = x;
        _mouse_y = y;
        _cursor_is_device = false;
        return ok();
    }

    if (method == "pointer.scroll") {
        refresh_frame_size();
        const double x = clamp_axis(number("x", _frame.width / 2.0), _frame.width);
        const double y = clamp_axis(number("y", _frame.height / 2.0), _frame.height);
        const int dx = static_cast<int>(number("dx", 0.0));
        const int dy = static_cast<int>(number("dy", 0.0));
        auto result = _controller.scroll({x, y}, {dx, dy});
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "pointer.relative") {
        const double dx = number("dx", 0.0);
        const double dy = number("dy", 0.0);
        const bool native_relative = _controller.has_relative_pointer();
        auto result = _controller.relative_move({dx, dy});
        if (!result) return fail(-32'003, error_message(result.error()));
        object metadata;
        metadata["mode"] = _session.app.transport() == Transport::xwayland
                             ? "x11"
                             : (native_relative ? "relative" : "absolute_fallback");
        metadata["relative_pointer"] = native_relative;
        return ok(std::move(metadata));
    }

    if (method == "touch.down" || method == "touch.move" || method == "touch.up") {
        refresh_frame_size();
        const int contact = static_cast<int>(number("contact", 0.0));
        if (method == "touch.up") {
            auto result = _controller.touch_up(contact);
            if (!result) return fail(-32'003, error_message(result.error()));
            return ok();
        }
        const double x = clamp_axis(number("x", _frame.width / 2.0), _frame.width);
        const double y = clamp_axis(number("y", _frame.height / 2.0), _frame.height);
        auto result =
            method == "touch.down" ? _controller.touch_down(contact, {x, y}) : _controller.touch_move(contact, {x, y});
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "pointer.down" || method == "pointer.up" || method == "pointer.drag") {
        refresh_frame_size();
        const auto button = [&]() {
            const std::string value = text("button");
            if (value == "right") return PointerButton::right;
            if (value == "middle") return PointerButton::middle;
            return PointerButton::left;
        }();
        if (method == "pointer.up") {
            auto result = _controller.pointer_up(button);
            if (!result) return fail(-32'003, error_message(result.error()));
            return ok();
        }
        if (method == "pointer.drag") {
            const double from_x = clamp_axis(number("from_x", _frame.width / 2.0), _frame.width);
            const double from_y = clamp_axis(number("from_y", _frame.height / 2.0), _frame.height);
            const double to_x = clamp_axis(number("to_x", from_x), _frame.width);
            const double to_y = clamp_axis(number("to_y", from_y), _frame.height);
            const auto hold =
                std::chrono::milliseconds(std::clamp(static_cast<int>(number("hold_ms", 0.0)), 0, 60'000));
            auto result = _controller.press_drag({from_x, from_y}, {to_x, to_y}, hold);
            if (!result) return fail(-32'003, error_message(result.error()));
            _mouse_x = to_x;
            _mouse_y = to_y;
            _cursor_is_device = false;
            return ok();
        }
        const double x = clamp_axis(number("x", _frame.width / 2.0), _frame.width);
        const double y = clamp_axis(number("y", _frame.height / 2.0), _frame.height);
        auto result = _controller.pointer_down({x, y}, button);
        if (!result) return fail(-32'003, error_message(result.error()));
        _mouse_x = x;
        _mouse_y = y;
        _cursor_is_device = false;
        return ok();
    }

    if (method == "key.down" || method == "key.up") {
        const std::string combination = text("combo");
        if (combination.empty()) return fail(-32'602, "missing combo");
        auto result = method == "key.down" ? _controller.key_down(combination) : _controller.key_up(combination);
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "key") {
        const std::string combination = text("combo");
        if (combination.empty()) return fail(-32'602, "missing combo");
        const auto hold = std::chrono::milliseconds(static_cast<int>(number("hold_ms", 50.0)));
        auto result = _controller.key(combination, hold);
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "type") {
        const std::string value = text("text");
        if (value.empty()) return fail(-32'602, "missing text");
        auto result = _controller.type_text(value);
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "window.list") {
        const auto windows = _session.app.windows();
        array result;
        for (size_t index = 0; index < windows.size(); ++index) {
            const auto &window = windows[index];
            object item;
            item["index"] = static_cast<uint64_t>(index);
            item["app_id"] = window.app_id;
            item["title"] = window.title;
            item["width"] = window.width;
            item["height"] = window.height;
            item["pid"] = window.pid;
            item["selected"] = window.selected;
            result.emplace_back(std::move(item));
        }
        return ok(boost::json::value(std::move(result)));
    }

    if (method == "window.select") {
        const int index = static_cast<int>(number("index", -1.0));
        if (index < 0) return fail(-32'602, "missing index");
        auto result = _session.app.select_window(index);
        if (!result) return fail(-32'004, error_message(result.error()));
        return ok();
    }

    if (method == "stop") {
        stop_sdm_pump();
        _session.app.stop();
        return ok();
    }

    if (method == "ping") return ok();

    return fail(-32'601, "method not found: " + method);
}

bool Shell::ensure_sdm_channel(size_t bytes, std::string &error) {
    if (_sdm_channel && _sdm_channel->slot_bytes() >= bytes) return true;
    _sdm_channel.reset();
    if (bytes == 0 || bytes > std::numeric_limits<uint32_t>::max()) {
        error = "invalid SDM slot size";
        return false;
    }
    sdm::Config config;
    config.slot_count = 4;
    config.slot_bytes = static_cast<uint32_t>(bytes);
    auto channel = sdm::Channel::create(sdm::Channel::unique_name("wcas-sdm"), config, error);
    if (!channel) return false;
    _sdm_channel = std::move(channel);
    return true;
}

}   // namespace wcasrun
