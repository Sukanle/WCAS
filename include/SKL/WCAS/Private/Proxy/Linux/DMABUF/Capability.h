#pragma once

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

namespace WCAS_IMPL proxy::linux {

/// Unified capability for one native surface layout. The EGL and Vulkan halves
/// are queried and cached independently; `conversion_supported` is true when at
/// least one backend can import, sample and produce pixels.
struct SurfaceCapability {
    bool egl_import = false;
    bool egl_sample = false;
    bool egl_convert = false;

    bool vulkan_import = false;
    bool vulkan_sample = false;

    bool cpu_convert = false;
    bool conversion_supported = false;

    [[nodiscard]] bool egl_ready() const noexcept { return egl_import && egl_sample && egl_convert; }
    [[nodiscard]] bool vulkan_ready() const noexcept { return vulkan_import && vulkan_sample; }
};

/// Query and cache capabilities by format, plane count and all plane modifiers.
/// A failed capability result is cached too, so repeated captures of an
/// unsupported layout do not re-run driver queries every frame.
[[nodiscard]] SurfaceCapability query_surface_capability(const native_buf::NativeBufDesc &desc);

}   // namespace proxy::linux
