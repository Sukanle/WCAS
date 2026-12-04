#pragma once

#include <string_view>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"

namespace WCAS_IMPL geometry::linux {

// Linux compositor parsers. They are pure functions so the geometry unit test
// can feed fixed swaymsg/xdotool payloads without a desktop session. Everything
// else about the Linux implementation stays under Geometry/Linux/.
auto extract(std::string_view str, std::string_view key) -> optional<cv::Rect::value_type>;
auto parse(std::string_view str) -> optional<cv::Rect>;
auto parse_xdotool(std::string_view str) -> optional<cv::Rect>;
auto from_swaytree(std::string_view json, cv::Size size, optional<std::string_view> title) -> optional<cv::Rect>;

}   // namespace geometry::linux
