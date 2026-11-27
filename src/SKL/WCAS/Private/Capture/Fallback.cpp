#include "SKL/WCAS/Private/Capture/Fallback.h"

#include "SKL/WCAS/Error.h"

#include <system_error>
#include <utility>

namespace WCAS_IMPL capture {

auto capture_first(const std::vector<std::unique_ptr<ScreenBackend>> &backends, optional<cv::Rect> region)
    -> result<cv::Mat> {
    for (const auto &backend : backends) {
        auto frame = backend->capture(region);
        if (frame.has_value()) return std::move(frame);
    }
    return boost::outcome_v2::failure(from_std_errc(std::errc::io_error));
}

}   // namespace WCAS_IMPL capture