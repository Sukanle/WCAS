#include <system_error>
#include <utility>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Capture/Fallback.h"

namespace WCAS_IMPL capture {

auto capture_first(const std::vector<std::unique_ptr<ScreenBackend>> &backends, optional<Rect> region)
    -> result<Image> {
    for (const auto &backend : backends) {
        auto frame = backend->capture(region);
        if (frame.has_value()) return std::move(frame);
    }
    return from_std_errc(std::errc::io_error);
}

}   // namespace WCAS_IMPL capture