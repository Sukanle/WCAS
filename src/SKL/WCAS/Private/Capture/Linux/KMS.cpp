#include <stdint.h>

#include <memory>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Capture/Linux/KMS.h"
#include "drmtap.h"

namespace WCAS_IMPL capture::linux {
namespace {

/// Decode a libdrmtap frame (already linearised) into a BGR `cv::Mat`.
cv::Mat decode_kms_frame(const drmtap_frame_info &frame) {
    if (frame.data == nullptr || frame.width == 0 || frame.height == 0) return {};
    constexpr uint32_t argb8888 = 0X34325241U;
    constexpr uint32_t xrgb8888 = 0X34325258U;
    constexpr uint32_t abgr8888 = 0X34324241U;
    constexpr uint32_t xbgr8888 = 0X34324258U;
    const bool bgra = frame.format == argb8888 || frame.format == xrgb8888;
    const bool rgba = frame.format == abgr8888 || frame.format == xbgr8888;
    if (!bgra && !rgba) return {};

    cv::Mat result(static_cast<int>(frame.height), static_cast<int>(frame.width), CV_8UC3);
    const auto *base = static_cast<const unsigned char *>(frame.data);
    for (uint32_t y = 0; y < frame.height; ++y) {
        const auto *row = base + static_cast<size_t>(y) * frame.stride;
        for (uint32_t x = 0; x < frame.width; ++x) {
            const auto *pixel = row + static_cast<size_t>(x) * 4u;
            auto &dst = result.at<cv::Vec3b>(static_cast<int>(y), static_cast<int>(x));
            if (bgra)
                dst = cv::Vec3b(pixel[0], pixel[1], pixel[2]);
            else
                dst = cv::Vec3b(pixel[2], pixel[1], pixel[0]);
        }
    }
    return result;
}

}   // namespace

auto kms_screen(optional<cv::Rect> crop) -> result<cv::Mat> {
    // libdrmtap handles GPU tiling and vendor modifiers, returning linear
    // pixels. Without CAP_SYS_ADMIN (or a configured helper) this fails, and
    // the caller falls through to another capture backend.
    drmtap_ctx *ctx = drmtap_open(nullptr);
    if (ctx == nullptr) {
        return boost::outcome_v2::failure(skl::wcas::from_std_errc(std::errc::permission_denied));
    }

    drmtap_frame_info frame{};
    const int grab = drmtap_grab_mapped(ctx, &frame);
    if (grab != 0) {
        drmtap_close(ctx);
        return boost::outcome_v2::failure(skl::wcas::from_std_errc(std::errc::io_error));
    }

    cv::Mat image = decode_kms_frame(frame);
    drmtap_frame_release(ctx, &frame);
    drmtap_close(ctx);
    if (image.empty()) {
        return boost::outcome_v2::failure(skl::wcas::from_std_errc(std::errc::io_error));
    }

    if (crop.has_value()) {
        cv::Rect region(crop->x, crop->y, crop->width, crop->height);
        region &= cv::Rect(0, 0, image.cols, image.rows);
        if (region.width > 0 && region.height > 0) image = image(region).clone();
    }
    return image;
}

auto make_kms_backend() -> std::unique_ptr<ScreenBackend> {
    return std::make_unique<FunctionBackend>("kms", &kms_screen);
}

}   // namespace capture::linux
