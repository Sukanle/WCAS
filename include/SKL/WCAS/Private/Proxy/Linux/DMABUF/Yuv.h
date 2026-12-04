#pragma once

#include <stdint.h>

#include <array>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

namespace WCAS_IMPL proxy::linux {

/// Explicit CPU YUV -> BGR conversion for linear, mappable multi-plane surfaces.
/// Uses NativeBufDesc::color_space / color_range / chroma_siting; returns
/// nullopt for unsupported formats, unknown colour metadata, or non-linear
/// layouts. GPU/EGL paths remain preferred.
[[nodiscard]] optional<cv::Mat> decode_yuv_native(const native_buf::NativeBuf &surface);

/// Convert already-extracted plane pointers. Used by the Vulkan plane-copy
/// path after GPU readback.
[[nodiscard]] optional<cv::Mat> decode_yuv_planes(const native_buf::NativeBufDesc &desc,
    const std::array<const uint8_t *, 4> &plane_data, const std::array<uint32_t, 4> &plane_stride);

/// Cheap capability check for the CPU YUV path (no mmap/import attempted).
[[nodiscard]] bool can_decode_yuv_native(const native_buf::NativeBufDesc &desc);

}   // namespace proxy::linux
