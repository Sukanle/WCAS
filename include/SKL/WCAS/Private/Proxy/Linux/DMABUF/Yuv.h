#pragma once

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

#include "SKL/WCAS/Types.h"

namespace WCAS_IMPL proxy::linux {

/// Explicit CPU YUV -> BGR conversion for linear, mappable multi-plane surfaces.
/// Uses NativeBufDesc::color_space / color_range / chroma_siting; returns
/// nullopt for unsupported formats, unknown colour metadata, or non-linear
/// layouts. GPU/EGL paths remain preferred.
[[nodiscard]] optional<cv::Mat> decode_yuv_native(const native_buf::NativeBuf &surface);

/// Cheap capability check for the CPU YUV path (no mmap/import attempted).
[[nodiscard]] bool can_decode_yuv_native(const native_buf::NativeBufDesc &desc);

}   // namespace proxy::linux
