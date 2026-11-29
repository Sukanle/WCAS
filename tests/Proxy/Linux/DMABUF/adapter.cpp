// Unit coverage for the legacy single-plane <-> NativeBuf adapter. Uses memfd
// for fd ownership; no GPU/DRM path is required.

#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Adapter.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Capability.h"
#include "SKL/WCAS/Private/NativeBuf/Linux/DMABuf.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <assert.h>
#include <stdio.h>

#include <cstdint>

using namespace skl::wcas;
using namespace skl::wcas::impl::native_buf;
using namespace skl::wcas::impl::native_buf::linux;
using namespace skl::wcas::impl::proxy::linux;

namespace {

constexpr uint32_t drm_argb8888 = 0x34325241U;
constexpr uint32_t drm_nv12 = 0x3231564eU;

int make_memfd(const char *name) {
    const int fd = ::memfd_create(name, MFD_CLOEXEC);
    assert(fd >= 0);
    assert(::ftruncate(fd, 16'384) == 0);
    return fd;
}

int make_linear_argb(int width, int height, uint32_t *stride) {
    const uint32_t row_bytes = static_cast<uint32_t>(width) * 4;
    const size_t size = static_cast<size_t>(row_bytes) * static_cast<size_t>(height);
    const int fd = ::memfd_create("wcas-adapter-capture", MFD_CLOEXEC);
    assert(fd >= 0);
    assert(::ftruncate(fd, static_cast<off_t>(size)) == 0);
    void *base = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(base != MAP_FAILED);
    for (int y = 0; y < height; ++y) {
        auto *row = static_cast<unsigned char *>(base) + static_cast<size_t>(y) * row_bytes;
        for (int x = 0; x < width; ++x) {
            const int i = y * width + x;
            row[x * 4 + 0] = static_cast<unsigned char>(i);
            row[x * 4 + 1] = static_cast<unsigned char>(i + 10);
            row[x * 4 + 2] = static_cast<unsigned char>(i + 20);
            row[x * 4 + 3] = 255;
        }
    }
    ::munmap(base, size);
    *stride = row_bytes;
    return fd;
}

DMABufDescriptor legacy_desc(int fd = 7) {
    DMABufDescriptor descriptor;
    descriptor.fd = fd;
    descriptor.width = 320;
    descriptor.height = 240;
    descriptor.stride = 1'280;
    descriptor.modifier = 0;
    descriptor.format = drm_argb8888;
    descriptor.offset = 64;
    return descriptor;
}

void test_legacy_to_native_preserves_fields() {
    const auto adapted = to_native_desc(legacy_desc());
    assert(adapted);

    const NativeBufDesc &desc = adapted.value();
    assert(desc.width == 320);
    assert(desc.height == 240);
    assert(desc.native_format == drm_argb8888);
    assert(desc.format == NativeBufFormat::Bgra8);
    assert(desc.plane_count == 1);
    assert(desc.planes[0].handle.kind == NativeBufKind::DMABuf);
    assert(desc.planes[0].handle.value == 7);
    assert(desc.planes[0].offset == 64);
    assert(desc.planes[0].stride == 1'280);
    assert(desc.planes[0].modifier == 0);

    // No colour metadata exists in the legacy contract; it must not be guessed.
    assert(desc.color_space == NativeBufColorSpace::Unknown);
    assert(desc.color_range == NativeBufColorRange::Unknown);
    assert(desc.chroma_siting == NativeBufChromaSiting::Unknown);
}

void test_legacy_format_mapping() {
    auto nv12_desc = legacy_desc();
    nv12_desc.format = drm_nv12;
    auto nv12 = to_native_desc(nv12_desc);
    assert(nv12);
    assert(nv12.value().format == NativeBufFormat::Nv12);

    auto unknown = legacy_desc();
    unknown.format = 0x12345678U;
    const auto adapted = to_native_desc(unknown);
    assert(adapted);
    assert(adapted.value().format == NativeBufFormat::Unknown);
    assert(adapted.value().native_format == 0x12345678U);
}

void test_legacy_rejects_invalid_input() {
    auto bad_fd = legacy_desc(-1);
    assert(!to_native_desc(bad_fd));

    auto bad_width = legacy_desc();
    bad_width.width = 0;
    assert(!to_native_desc(bad_width));

    auto bad_height = legacy_desc();
    bad_height.height = -1;
    assert(!to_native_desc(bad_height));
}

void test_native_to_legacy_roundtrip() {
    const auto adapted = to_native_desc(legacy_desc());
    assert(adapted);

    const auto legacy = to_legacy_desc(adapted.value());
    assert(legacy);
    assert(legacy.value().fd == 7);
    assert(legacy.value().width == 320);
    assert(legacy.value().height == 240);
    assert(legacy.value().stride == 1'280);
    assert(legacy.value().modifier == 0);
    assert(legacy.value().format == drm_argb8888);
    assert(legacy.value().offset == 64);
}

void test_native_rejects_multi_plane() {
    auto desc = to_native_desc(legacy_desc());
    assert(desc);
    desc.value().plane_count = 2;
    desc.value().planes[1] = desc.value().planes[0];
    desc.value().planes[1].offset = 4'096;

    const auto legacy = to_legacy_desc(desc.value());
    assert(!legacy);
}

void test_native_rejects_invalid_input() {
    auto desc = to_native_desc(legacy_desc());
    assert(desc);

    auto zero_planes = desc.value();
    zero_planes.plane_count = 0;
    assert(!to_legacy_desc(zero_planes));

    auto wrong_kind = desc.value();
    wrong_kind.planes[0].handle.kind = NativeBufKind::IOSurface;
    assert(!to_legacy_desc(wrong_kind));

    auto oversized_fd = desc.value();
    oversized_fd.planes[0].handle.value = static_cast<uint64_t>(INT32_MAX) + 1;
    assert(!to_legacy_desc(oversized_fd));

    auto zero_size = desc.value();
    zero_size.width = 0;
    assert(!to_legacy_desc(zero_size));
}

void test_surface_capability_cache() {
    NativeBufDesc rgb;
    rgb.width = 64;
    rgb.height = 48;
    rgb.native_format = drm_argb8888;
    rgb.format = NativeBufFormat::Bgra8;
    rgb.plane_count = 1;
    rgb.planes[0].handle = NativeBufHandle{NativeBufKind::DMABuf, 0, 0};
    rgb.planes[0].stride = 256;

    const SurfaceCapability first = query_surface_capability(rgb);
    const SurfaceCapability second = query_surface_capability(rgb);
    assert(first.egl_import == second.egl_import);
    assert(first.egl_sample == second.egl_sample);
    assert(first.egl_convert == second.egl_convert);
    assert(first.vulkan_import == second.vulkan_import);
    assert(first.vulkan_sample == second.vulkan_sample);
    assert(first.conversion_supported == second.conversion_supported);

    NativeBufDesc nv12 = rgb;
    nv12.native_format = drm_nv12;
    nv12.format = NativeBufFormat::Nv12;
    nv12.plane_count = 2;
    nv12.planes[0].stride = 64;
    nv12.planes[1].offset = 64 * 48;
    nv12.planes[1].stride = 64;
    nv12.planes[1].handle = NativeBufHandle{NativeBufKind::DMABuf, 0, 1};
    const SurfaceCapability multi = query_surface_capability(nv12);
    const SurfaceCapability multi_again = query_surface_capability(nv12);
    assert(multi.egl_import == multi_again.egl_import);
    assert(multi.vulkan_import == multi_again.vulkan_import);
    assert(multi.conversion_supported == multi_again.conversion_supported);
}

void test_capture_native_single_plane() {
    constexpr int width = 4;
    constexpr int height = 3;
    uint32_t stride = 0;
    const int fd = make_linear_argb(width, height, &stride);

    NativeBufDesc desc;
    desc.width = width;
    desc.height = height;
    desc.native_format = drm_argb8888;
    desc.format = NativeBufFormat::Bgra8;
    desc.plane_count = 1;
    desc.planes[0].handle = NativeBufHandle{NativeBufKind::DMABuf, static_cast<uint64_t>(fd), 0};
    desc.planes[0].stride = stride;

    auto surface = DMABuf::adopt(desc, {fd, -1, -1, -1});
    assert(surface);

    cv::Mat image;
    assert(capture_native(*surface.value(), image));
    assert(image.rows == height && image.cols == width);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int i = y * width + x;
            const auto pixel = image.at<cv::Vec3b>(y, x);
            assert(pixel[0] == static_cast<unsigned char>(i));
            assert(pixel[1] == static_cast<unsigned char>(i + 10));
            assert(pixel[2] == static_cast<unsigned char>(i + 20));
        }
    }
}

void test_decode_native_rejects_before_backend() {
    const int first = make_memfd("wcas-adapter-decode-a");
    const int second = make_memfd("wcas-adapter-decode-b");

    NativeBufDesc desc;
    desc.width = 64;
    desc.height = 48;
    desc.native_format = drm_nv12;
    desc.format = NativeBufFormat::Nv12;
    desc.plane_count = 2;
    desc.planes[0].handle = NativeBufHandle{NativeBufKind::DMABuf, static_cast<uint64_t>(first), 0};
    desc.planes[1].handle = NativeBufHandle{NativeBufKind::DMABuf, static_cast<uint64_t>(second), 1};
    desc.planes[1].offset = 1'024;

    auto surface = DMABuf::adopt(desc, {first, second, -1, -1});
    assert(surface);

    // Multi-plane is not representable by the current single-plane ABIX
    // contract, so decode must fail explicitly and keep the buffer valid.
    const auto decoded = decode_native(*surface.value());
    assert(!decoded);
    assert(surface.value()->valid());
}

}   // namespace

int main() {
    test_legacy_to_native_preserves_fields();
    test_legacy_format_mapping();
    test_legacy_rejects_invalid_input();
    test_native_to_legacy_roundtrip();
    test_native_rejects_multi_plane();
    test_native_rejects_invalid_input();
    test_surface_capability_cache();
    test_capture_native_single_plane();
    test_decode_native_rejects_before_backend();

    std::printf("dmabuf adapter unit: ok\n");
    return 0;
}
