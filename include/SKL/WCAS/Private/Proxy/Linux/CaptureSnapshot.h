#pragma once

#include <memory>
#include <string>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

namespace WCAS_IMPL proxy::linux {

/// One decoded frame plus the native buffer it came from. `surface` is null
/// for CPU-only paths (shm, KMS, compositor, X11).
struct CaptureSnapshot {
    cv::Mat image;
    std::shared_ptr<const native_buf::NativeBuf> surface;
    /// Decoder that produced `image` (`vulkan`, `egl`, `cpu`, `shm`, ...).
    std::string backend;
};

}   // namespace proxy::linux
