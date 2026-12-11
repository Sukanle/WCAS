#pragma once

#include <memory>
#include <vector>

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/Capture/Backend.h"

namespace WCAS_IMPL capture::linux {

/// Window-scoped fallback order used by `AutoCaptureSource`: grim first, then
/// KMS. Both accept the compositor/layout rectangle in their own coordinate
/// space, so the caller keeps the ordering.
auto window_backends() -> const std::vector<std::unique_ptr<ScreenBackend>> &;

}   // namespace capture::linux
