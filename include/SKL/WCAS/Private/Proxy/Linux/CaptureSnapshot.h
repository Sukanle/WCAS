#pragma once

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Types.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

#include <memory>

namespace WCAS_IMPL proxy::linux {

/// One decoded frame plus the native buffer it came from. `surface` is null
/// for CPU-only paths (shm, KMS, compositor, X11).
struct CaptureSnapshot {
    cv::Mat image;
    std::shared_ptr<const native_buf::NativeBuf> surface;
};

}   // namespace proxy::linux
