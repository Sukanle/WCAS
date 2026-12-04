#pragma once

#include <stdint.h>

#include <vector>

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/Capture/Backend.h"

namespace WCAS_IMPL capture::linux {

auto via_grim(optional<cv::Rect> rect) -> result<cv::Mat>;
auto via_spectacle() -> result<cv::Mat>;
auto gnome_screenshot() -> result<cv::Mat>;

/// Ordered grim -> spectacle -> gnome-screenshot fallbacks.
auto compositor_backends() -> const std::vector<std::unique_ptr<ScreenBackend>> &;

/// Resolve `pid` to a window when possible, then try the compositor backends.
auto compositor_screen(uint32_t pid) -> result<cv::Mat>;

}   // namespace capture::linux
