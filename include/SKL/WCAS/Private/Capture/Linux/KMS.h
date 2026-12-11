#pragma once

#include <memory>

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/Capture/Backend.h"

namespace WCAS_IMPL capture::linux {

/// Kernel-level capture via libdrmtap, optionally cropped to a window region.
auto kms_screen(optional<Rect> crop) -> result<Image>;

auto make_kms_backend() -> std::unique_ptr<ScreenBackend>;

}   // namespace capture::linux
