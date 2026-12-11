#pragma once

#include <stdint.h>

#include <string_view>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"

namespace WCAS_IMPL geometry {

// Private window-geometry entry points. Public consumers use `WindowResolver`;
// the harness providers use these helpers.
auto find_window(int32_t pid) -> optional<Rect>;
auto find_window(Size size, optional<std::string_view> title) -> optional<Rect>;

}   // namespace WCAS_IMPL geometry