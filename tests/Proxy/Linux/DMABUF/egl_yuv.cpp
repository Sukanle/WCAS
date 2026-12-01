// GPU-backed coverage for the explicit EGL colour-matrix path.
//
// The explicit path imports every plane as a single-plane external texture and
// runs range/matrix/chroma-siting conversion in the fragment shader. It can only
// be exercised with a real DMA-BUF, so the test skips cleanly when EGL, GBM, a
// render node, an allocatable NV12/YUV422 buffer, or the driver's single-plane
// import support is unavailable. When it does run, the pixels must match the
// CPU converter.

#include "SKL/WCAS/Private/NativeBuf/Linux/DMABuf.h"
#include "SKL/WCAS/Private/NativeBuf/Linux/DMABufDevice.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/EGL.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Yuv.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <array>
#include <string>

#include <opencv2/core.hpp>

#ifdef WCAS_HAVE_GBM
#  include <gbm.h>
#endif

using namespace skl::wcas::impl;
using namespace skl::wcas::impl::proxy::linux;

namespace {

constexpr uint32_t drm_fourcc(char a, char b, char c, char d) {
    return static_cast<uint32_t>(static_cast<uint8_t>(a))
         | (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8)
         | (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16)
         | (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}

constexpr uint32_t drm_nv12 = drm_fourcc('N', 'V', '1', '2');
constexpr uint32_t drm_yuv422 = drm_fourcc('Y', 'U', '1', '6');

constexpr int kWidth = 64;
constexpr int kHeight = 48;

struct GbmContext {
    int node_fd = -1;
    gbm_device *device = nullptr;

    ~GbmContext() {
        if (device != nullptr) gbm_device_destroy(device);
        if (node_fd >= 0) ::close(node_fd);
    }
};

#ifdef WCAS_HAVE_GBM
bool open_gbm(GbmContext &context) {
    const char *original = ::getenv("GBM_BACKEND");
    const bool had_original = original != nullptr;
    const std::string saved = had_original ? original : "";

    const auto restore = [&] {
        if (had_original)
            ::setenv("GBM_BACKEND", saved.c_str(), 1);
        else
            ::unsetenv("GBM_BACKEND");
    };

    for (int index = 0; index < 4; ++index) {
        char path[32]{};
        std::snprintf(path, sizeof(path), "/dev/dri/renderD%d", 128 + index);
        const int fd = ::open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;

        gbm_device *device = gbm_create_device(fd);
        if (device == nullptr) {
            // NVIDIA's GBM backend is selected by an environment variable.
            ::setenv("GBM_BACKEND", "nvidia-drm", 1);
            device = gbm_create_device(fd);
            restore();
        }
        if (device == nullptr) {
            ::close(fd);
            continue;
        }
        context.node_fd = fd;
        context.device = device;
        return true;
    }
    restore();
    return false;
}

struct Surface {
    gbm_bo *bo = nullptr;
    int fd = -1;
    uint32_t fourcc = 0;
    uint32_t plane_count = 0;
    bool interleaved_chroma = false;
    std::array<uint32_t, 4> offset{};
    std::array<uint32_t, 4> stride{};

    ~Surface() {
        if (bo != nullptr) gbm_bo_destroy(bo);
    }
};

bool allocate_surface(gbm_device *device, uint32_t fourcc, Surface &surface) {
    uint64_t modifier = 0;
    gbm_bo *bo = gbm_bo_create_with_modifiers(device, kWidth, kHeight, fourcc, &modifier, 1);
    if (bo == nullptr) bo = gbm_bo_create(device, kWidth, kHeight, fourcc, GBM_BO_USE_LINEAR | GBM_BO_USE_RENDERING);
    if (bo == nullptr) return false;

    const int plane_count = gbm_bo_get_plane_count(bo);
    const int fd = gbm_bo_get_fd(bo);
    if (fd < 0 || plane_count <= 0 || plane_count > 4 || gbm_bo_get_modifier(bo) != 0) {
        gbm_bo_destroy(bo);
        return false;
    }

    surface.bo = bo;
    surface.fd = fd;
    surface.fourcc = fourcc;
    surface.plane_count = static_cast<uint32_t>(plane_count);
    surface.interleaved_chroma = plane_count == 2;
    size_t map_size = 0;
    for (int plane = 0; plane < plane_count; ++plane) {
        surface.offset[plane] = gbm_bo_get_offset(bo, plane);
        surface.stride[plane] = gbm_bo_get_stride_for_plane(bo, plane);
        const uint32_t plane_height = plane == 0 ? kHeight : (fourcc == drm_yuv422 ? kHeight : (kHeight + 1U) / 2U);
        map_size = std::max(map_size,
            static_cast<size_t>(surface.offset[plane]) + static_cast<size_t>(surface.stride[plane]) * plane_height);
    }

    void *base = ::mmap(nullptr, map_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) {
        gbm_bo_destroy(bo);
        surface.bo = nullptr;
        return false;
    }

    auto *luma = static_cast<uint8_t *>(base) + surface.offset[0];
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x)
            luma[static_cast<size_t>(y) * surface.stride[0] + x] = static_cast<uint8_t>(16 + ((x * 3 + y * 5) % 220));

    if (surface.interleaved_chroma) {
        const uint32_t chroma_width = (kWidth + 1U) / 2U;
        const uint32_t chroma_height = (kHeight + 1U) / 2U;
        auto *chroma = static_cast<uint8_t *>(base) + surface.offset[1];
        for (uint32_t y = 0; y < chroma_height; ++y) {
            for (uint32_t x = 0; x < chroma_width; ++x) {
                const uint8_t u = static_cast<uint8_t>(64 + ((x * 7 + y * 3) % 128));
                const uint8_t v = static_cast<uint8_t>(192 - ((x * 5 + y * 11) % 128));
                chroma[static_cast<size_t>(y) * surface.stride[1] + x * 2U + 0U] = u;
                chroma[static_cast<size_t>(y) * surface.stride[1] + x * 2U + 1U] = v;
            }
        }
    } else {
        const uint32_t chroma_width = (kWidth + 1U) / 2U;
        std::array<uint8_t *, 3> planes{};
        planes[1] = static_cast<uint8_t *>(base) + surface.offset[1];
        planes[2] = static_cast<uint8_t *>(base) + surface.offset[2];
        for (uint32_t y = 0; y < kHeight; ++y) {
            for (uint32_t x = 0; x < chroma_width; ++x) {
                planes[1][static_cast<size_t>(y) * surface.stride[1] + x] =
                    static_cast<uint8_t>(64 + ((x * 7 + y * 3) % 128));
                planes[2][static_cast<size_t>(y) * surface.stride[2] + x] =
                    static_cast<uint8_t>(192 - ((x * 5 + y * 11) % 128));
            }
        }
    }

    ::munmap(base, map_size);
    return true;
}

/// Returns true when the case ran; false when the driver or allocator cannot
/// provide the required DMA-BUF layout, which is a skip rather than a failure.
bool run_case(const Surface &layout, native_buf::NativeBufChromaSiting siting) {
    native_buf::NativeBufDesc desc;
    desc.width = kWidth;
    desc.height = kHeight;
    desc.native_format = layout.fourcc;
    desc.format = native_buf::linux::format_from_drm_fourcc(layout.fourcc);
    desc.plane_count = layout.plane_count;
    for (uint32_t plane = 0; plane < layout.plane_count; ++plane) {
        desc.planes[plane].offset = layout.offset[plane];
        desc.planes[plane].stride = layout.stride[plane];
        desc.planes[plane].modifier = 0;
    }
    desc.color_space = native_buf::NativeBufColorSpace::Bt709;
    desc.color_range = native_buf::NativeBufColorRange::Limited;
    desc.chroma_siting = siting;

    if (const auto device = native_buf::linux::dma_buf_device_provider().device_for_fd(layout.fd); device)
        desc.device = *device;
    if (!egl_dmabuf_explicit_supported(desc)) return false;

    std::array<int, 4> fds{-1, -1, -1, -1};
    for (uint32_t plane = 0; plane < layout.plane_count; ++plane)
        fds[plane] = ::dup(layout.fd);
    auto surface = native_buf::linux::DMABuf::adopt(desc, fds);
    assert(surface);

    const auto rgba = egl_read_dmabuf(*surface.value());
    assert(rgba.has_value());
    const auto cpu = decode_yuv_native(*surface.value());
    assert(cpu.has_value());

    int max_difference = 0;
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const auto &bgr = cpu->at<cv::Vec3b>(y, x);
            const size_t at = (static_cast<size_t>(y) * kWidth + x) * 4U;
            const int dr = std::abs(static_cast<int>((*rgba)[at + 0U]) - bgr[2]);
            const int dg = std::abs(static_cast<int>((*rgba)[at + 1U]) - bgr[1]);
            const int db = std::abs(static_cast<int>((*rgba)[at + 2U]) - bgr[0]);
            max_difference = std::max({max_difference, dr, dg, db});
        }
    }
    assert(max_difference <= 2);
    std::printf("  fourcc=0x%08x planes=%u siting=%s max_diff=%d\n", layout.fourcc, layout.plane_count,
        siting == native_buf::NativeBufChromaSiting::Midpoint ? "midpoint" : "cosited", max_difference);
    return true;
}
#else
bool open_gbm(GbmContext &) { return false; }
#endif

}   // namespace

int main() {
    if (!egl_dmabuf_available()) {
        std::printf("egl yuv explicit: skip (EGL/GBM import unavailable)\n");
        return 0;
    }

    GbmContext gbm;
    if (!open_gbm(gbm)) {
        std::printf("egl yuv explicit: skip (no render node with GBM)\n");
        return 0;
    }

    bool ran = false;
#ifdef WCAS_HAVE_GBM
    Surface nv12;
    if (allocate_surface(gbm.device, drm_nv12, nv12)) {
        ran = run_case(nv12, native_buf::NativeBufChromaSiting::Cosited) || ran;
        ran = run_case(nv12, native_buf::NativeBufChromaSiting::Midpoint) || ran;
    }

    Surface yuv422;
    if (allocate_surface(gbm.device, drm_yuv422, yuv422))
        ran = run_case(yuv422, native_buf::NativeBufChromaSiting::Cosited) || ran;
#endif

    if (!ran) {
        std::printf("egl yuv explicit: skip (no allocatable YUV source or explicit path unavailable)\n");
        return 0;
    }
    std::printf("egl yuv explicit: ok\n");
    return 0;
}
