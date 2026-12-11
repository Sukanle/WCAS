#include <ctype.h>
#include <stdlib.h>

#include <algorithm>
#include <chrono>
#include <string>

#include <fmt/std.h>

#include "SKL/WCAS/Private/NativeBuf/Linux/DMABufProbe.h"
#include "Support.h"

namespace wcasrun {

using namespace skl::wcas::impl::native_buf::linux;

optional<std::chrono::milliseconds> parse_hold(const std::string &token) {
    std::string number;
    std::string unit;
    for (const char c : token) {
        if (isdigit(static_cast<unsigned char>(c)) || c == '.')
            number += c;
        else
            unit += c;
    }
    if (number.empty() || unit.empty()) return std::nullopt;
    double value = 0.0;
    try {
        value = std::stod(number);
    } catch (...) {
        return std::nullopt;
    }

    if (unit == "ms") return std::chrono::milliseconds(static_cast<long long>(value));

    return std::chrono::milliseconds(static_cast<long long>(value * 1000.0));
}

/// Split an optional trailing hold duration off a key combination, so
/// `key Enter 3s` becomes combination `Enter` + hold 3s.
void split_hold(std::string &combination, std::chrono::milliseconds &hold) {
    const auto last = combination.find_last_of(" \t");
    if (last == std::string::npos) return;
    const std::string tail = combination.substr(last + 1);
    if (tail == combination) return;
    const auto parsed = parse_hold(tail);
    if (!parsed) return;
    hold = *parsed;
    combination = combination.substr(0, last);
}

/// Move the window whose app_id is `cls` to monitor `monitor` using Hyprland's
/// IPC. Wayland gives a client no way to place its own window, so this is
/// compositor-specific (Hyprland only); it fails quietly elsewhere.
int hyprctl_move_to_monitor(const std::string &cls, const std::string &monitor) {
    if (cls.empty() || monitor.empty()) return -1;
    const std::string focus = "hyprctl dispatch focuswindow class:^(" + cls + ")$ >/dev/null 2>&1";
    const std::string move = "hyprctl dispatch movewindow mon:" + monitor + " >/dev/null 2>&1";
    return system((focus + "; " + move).c_str());
}

void run_dmabuf_probe(int fd) {
    fmt::print("\n═══ DMA-BUF 同步能力测试 (FD={}) ═══\n", fd);
    DMABufSyncProbe probe(fd);
    fmt::print("{}", probe.run_all().report());
}

/// Compact label for the capture path: Vulkan -> VK, EGL -> EGL, and every
/// other source uppercased (`cpu` -> `CPU`, `shm` -> `SHM`, ...).
std::string capture_backend_label(std::string backend) {
    if (backend == "vulkan") return "VK";
    if (backend == "egl") return "EGL";
    for (char &ch : backend)
        ch = static_cast<char>(::toupper(static_cast<unsigned char>(ch)));
    return backend;
}

// ── option parsing ──────────────────────────────────────────────────────────

double clamp_axis(double value, int extent) {
    if (extent <= 0) return value;
    return std::clamp(value, 0.0, static_cast<double>(extent - 1));
}

bool is_quit_command(const std::string &command) { return command == "quit" || command == "exit" || command == "q"; }

}   // namespace wcasrun
