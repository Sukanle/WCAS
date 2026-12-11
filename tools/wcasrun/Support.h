#pragma once

#include <chrono>
#include <string>

#include "SKL/WCAS/Types.h"

namespace wcasrun {

using skl::wcas::optional;

/// Parse a trailing hold duration such as `3s`, `500ms`, `1.5s`.
optional<std::chrono::milliseconds> parse_hold(const std::string &token);

/// Split an optional trailing hold duration off a key combination, so
/// `key Enter 3s` becomes combination `Enter` + hold 3s.
void split_hold(std::string &combination, std::chrono::milliseconds &hold);

/// Move the window whose app_id is `cls` to monitor `monitor` using Hyprland's
/// IPC. Wayland gives a client no way to place its own window, so this is
/// compositor-specific (Hyprland only); it fails quietly elsewhere.
int hyprctl_move_to_monitor(const std::string &cls, const std::string &monitor);

void run_dmabuf_probe(int fd);

/// Compact label for the capture path: Vulkan -> VK, EGL -> EGL, and every
/// other source uppercased (`cpu` -> `CPU`, `shm` -> `SHM`, ...).
std::string capture_backend_label(std::string backend);

double clamp_axis(double value, int extent);
bool is_quit_command(const std::string &command);

}   // namespace wcasrun
