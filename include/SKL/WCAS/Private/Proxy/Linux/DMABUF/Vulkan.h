#pragma once

#include <stdint.h>

#include <string>
#include <vector>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

namespace WCAS_IMPL proxy::linux {

/// Vulkan capability for a native surface layout.
struct VulkanSurfaceCapability {
    bool import = false;   ///< TRANSFER_SRC import is advertised
    bool sample = false;   ///< SAMPLED usage is advertised
};

/// A frame read back through the GPU. `pixels` is tightly packed
/// (`width * height * 4`) in the source channel order of the imported format.
struct VulkanFrame {
    std::vector<uint8_t> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
    /// Whether the device advertised the source modifier as supported for
    /// `TRANSFER_SRC`. The import can succeed even when this is false (the
    /// driver accepts layouts it does not list), in which case the pixels are
    /// decoded on an unsupported layout and must not be trusted.
    bool modifier_supported = false;
};

/// True when a Vulkan device exposing the DMA-BUF import extensions is
/// available. False when the process has no usable Vulkan driver.
bool vulkan_dmabuf_available();

/// Import `fd` as a Vulkan image, GPU-copy it into a host-visible staging
/// buffer and read the pixels back. Returns `nullopt` on any failure (no
/// Vulkan, unsupported format, driver rejects the modifier) so callers can
/// fall back to a linear mmap. This is the only path that can read tiled or
/// otherwise non-mappable buffers.
optional<VulkanFrame> vulkan_import_dmabuf(int fd, uint32_t width, uint32_t height, uint32_t stride, uint64_t modifier,
    uint32_t fourcc, uint32_t plane_offset);

/// Query the Vulkan modifier/usage capability for a single-plane surface.
/// Multi-plane formats return false until the YCbCr path lands.
[[nodiscard]] VulkanSurfaceCapability vulkan_dmabuf_surface_capability(const native_buf::NativeBufDesc &desc);

/// Import a multi-plane YUV DMA-BUF, copy each plane to the host staging buffer
/// and run the explicit CPU colour conversion. Requires a single shared fd and
/// colour metadata in the descriptor; returns nullopt otherwise.
[[nodiscard]] optional<cv::Mat> vulkan_read_yuv(const native_buf::NativeBuf &surface);

/// Export the producer fence of a DMA-BUF as a sync fd. Returns -1 when the
/// driver does not support `DMA_BUF_IOCTL_EXPORT_SYNC_FILE`. When the returned
/// fd is >= 0, `*active` reports whether a real fence must be waited on.
int export_dmabuf_sync_file(int dmabuf_fd, bool *active);

/// Diagnostic trace for the capture path. Each distinct message is emitted at
/// most a few times per process, so a capture loop does not drown the log while
/// still showing which buffer layout was seen.
void trace_capture(std::string message);

/// Capture a single-plane DMA-BUF into a BGR `cv::Mat`. Tries the Vulkan
/// import path first (tiled/non-mappable buffers) and falls back to a linear
/// mmap. Returns false when the format is unsupported or neither path works.
/// When successful, `backend` receives the decoder name (`vulkan`/`egl`/`cpu`).
bool capture_dmabuf_plane(int fd, int32_t width, int32_t height, uint32_t stride, uint64_t modifier, uint32_t format,
    uint32_t offset, cv::Mat &out, std::string *backend = nullptr);

}   // namespace proxy::linux