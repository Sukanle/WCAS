#include <stdint.h>

#include "SKL/WCAS/Private/Geometry/Lookup.h"
#include "SKL/WCAS/Private/Geometry/ProcessTree.h"
#include "SKL/WCAS/Private/Geometry/Resolver.h"

namespace WCAS_IMPL geometry {

auto find_window(int32_t pid) -> optional<Rect> {
    for (const auto candidate : collect_descendant(pid)) {
        for (const auto &resolver : window_resolvers()) {
            if (auto rect = resolver->by_pid(candidate)) return rect;
        }
    }
    return std::nullopt;
}

auto find_window(Size size, optional<std::string_view> title) -> optional<Rect> {
    for (const auto &resolver : window_resolvers()) {
        if (auto rect = resolver->by_size_and_title(size, title)) return rect;
    }
    return std::nullopt;
}

}   // namespace WCAS_IMPL geometry