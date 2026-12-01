#pragma once

#include "SKL/WCAS/Frame.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

namespace WCAS_IMPL harness::posix {

/// Borrow the native buffer attached to `view`, or nullptr for a CPU-only
/// frame. The pointer is valid for the same lifetime as `view->data`, including
/// after `FrameView::retain()`.
[[nodiscard]] inline const native_buf::NativeBuf *native_buffer(const FrameView &view) noexcept {
    return static_cast<const native_buf::NativeBuf *>(view.native_buffer);
}

}   // namespace harness::posix
