#pragma once

#include <stdint.h>

#include <memory>
#include <string_view>
#include <vector>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"

namespace WCAS_IMPL geometry {

// Private window-geometry backend.
//
// The public contract is `WindowResolver` (include/SKL/WCAS/Window.h). A
// compositor or OS implementation lives behind this interface; the generic
// lookup in Private/Geometry/Lookup.cpp tries resolvers in priority order.
class Resolver {
public:
    virtual ~Resolver() = default;

    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual optional<cv::Rect> by_pid(int32_t pid) const = 0;
    [[nodiscard]] virtual optional<cv::Rect> by_size_and_title(
        cv::Size size, optional<std::string_view> title) const = 0;
};

/// Platform hook. Implemented under Private/Geometry/Linux/ (or another
/// platform directory) and returned in priority order.
auto window_resolvers() -> const std::vector<std::unique_ptr<Resolver>> &;

}   // namespace WCAS_IMPL geometry