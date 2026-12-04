#pragma once

#include <stdint.h>

#include <string_view>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"

namespace WCAS_IMPL geometry {

// Private window-geometry entry points. Public consumers use `WindowResolver`;
// the harness providers use these helpers.
auto find_window(int32_t pid) -> optional<cv::Rect>;
auto find_window(cv::Size size, optional<std::string_view> title) -> optional<cv::Rect>;

}   // namespace WCAS_IMPL geometry