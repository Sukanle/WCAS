#pragma once

#include "SKL/WCAS/Private/Config.h"

#include "SKL/WCAS/Private/Capture/Backend.h"

#include <memory>
#include <vector>

namespace WCAS_IMPL capture {

/// Try each backend in order and return the first successful frame. The final
/// failure is reported as an I/O error, matching the old per-tool behaviour.
auto capture_first(const std::vector<std::unique_ptr<ScreenBackend>> &backends, optional<cv::Rect> region)
    -> result<cv::Mat>;

}   // namespace WCAS_IMPL capture