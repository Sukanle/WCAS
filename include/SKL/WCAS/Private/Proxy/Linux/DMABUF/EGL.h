#pragma once

#include <stdint.h>

#include <vector>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

namespace WCAS_IMPL proxy::linux {

/// EGL capability for one native surface layout.
struct EglSurfaceCapability {
    bool import = false;    ///< format + per-plane modifiers are advertised
    bool sample = false;    ///< an EGLImage can be bound as a sampleable texture
    bool convert = false;   ///< the shader/readback path can produce RGBA
};

/// Capability query for a single-plane RGB or multi-plane YUV surface.
[[nodiscard]] EglSurfaceCapability egl_dmabuf_surface_capability(const native_buf::NativeBufDesc &desc);

/// True when the full import + sample + convert path is available.
[[nodiscard]] bool egl_dmabuf_supported(const native_buf::NativeBufDesc &desc);

/// True when the explicit per-plane shader path can run: known colour
/// metadata, supported single-plane imports, and the colour program. The
/// regular `egl_dmabuf_supported` path may still be available through the
/// driver's external texture even when this is false.
[[nodiscard]] bool egl_dmabuf_explicit_supported(const native_buf::NativeBufDesc &desc);

/// True when an EGL/GBM stack able to import DMA-BUFs is available.
///
/// This is the same decoding route the compositor uses (EGL + GL), which is the
/// only one that handles NVIDIA framebuffer-compressed surfaces (modifier
/// `c != 0`). The Vulkan import path accepts those modifiers but does not list
/// them as supported, so it decodes them wrong.
bool egl_dmabuf_available();

/// Whether the EGL display advertises `fourcc`+`modifier` for import (via
/// `eglQueryDmaBufFormatsEXT`/`eglQueryDmaBufModifiersEXT`). Lets `auto` pick a
/// backend by real capability instead of attempting an import that cannot work.
/// Returns true when the query is unavailable and the import must be tried.
bool egl_dmabuf_import_supported(uint32_t fourcc, uint64_t modifier);

/// Import all planes of `surface` through EGL and convert them to tightly
/// packed logical RGBA (`width * height * 4`, R, G, B, A order, top-left
/// origin). Supports single-plane RGB and multi-plane YUV through GLES2;
/// unsupported formats return `nullopt`.
optional<std::vector<uint8_t>> egl_read_dmabuf(const native_buf::NativeBuf &surface);

/// Import `fd` through EGL/GBM and read it back as tightly packed *logical*
/// RGBA bytes (`width * height * 4`, R, G, B, A order, top-left origin).
///
/// Returns `nullopt` when EGL is unavailable, rejects the modifier, or the
/// framebuffer read fails. A successful return only means EGL produced bytes;
/// callers must still interpret them with the source format's channel order.
optional<std::vector<uint8_t>> egl_read_dmabuf(
    int fd, uint32_t width, uint32_t height, uint32_t stride, uint64_t modifier, uint32_t fourcc, uint32_t offset);

}   // namespace proxy::linux