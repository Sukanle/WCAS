// CPU YUV conversion coverage with synthetic linear NV12/I420 buffers. This
// exercises the explicit colour-space/range path without requiring a GPU
// producer; the EGL path remains preferred and is tested separately.

#include "SKL/WCAS/Private/NativeBuf/Linux/DMABuf.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Adapter.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Yuv.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <assert.h>
#include <stdio.h>

#include <array>
#include <cstdint>
#include <cstring>

using namespace skl::wcas;
using namespace skl::wcas::impl;
using namespace skl::wcas::impl::native_buf;

namespace {

constexpr uint32_t drm_nv12 = 0x3231564eU;
constexpr uint32_t drm_i420 = 0x32315559U;

int make_buffer() {
    const int fd = ::memfd_create("wcas-yuv-test", MFD_CLOEXEC);
    assert(fd >= 0);
    assert(::ftruncate(fd, 16'384) == 0);
    return fd;
}

void fill_memfd(int fd, const uint8_t *data, size_t size) {
    void *mapping = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(mapping != MAP_FAILED);
    std::memcpy(mapping, data, size);
    ::munmap(mapping, size);
}

NativeBufDesc make_desc(uint32_t fourcc, uint32_t plane_count) {
    NativeBufDesc desc;
    desc.width = 4;
    desc.height = 4;
    desc.native_format = fourcc;
    desc.plane_count = plane_count;
    desc.color_space = NativeBufColorSpace::Bt709;
    desc.color_range = NativeBufColorRange::Full;
    desc.chroma_siting = NativeBufChromaSiting::Cosited;
    return desc;
}

void check_gray(const cv::Mat &image) {
    assert(image.cols == 4 && image.rows == 4);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const auto pixel = image.at<cv::Vec3b>(y, x);
            assert(pixel[0] >= 126 && pixel[0] <= 130);
            assert(pixel[1] >= 126 && pixel[1] <= 130);
            assert(pixel[2] >= 126 && pixel[2] <= 130);
        }
    }
}

void test_nv12() {
    const int fd = make_buffer();
    std::array<uint8_t, 16> y{};
    y.fill(128);
    std::array<uint8_t, 16> uv{};
    uv.fill(128);
    fill_memfd(fd, y.data(), y.size());

    void *mapping = ::mmap(nullptr, 64, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(mapping != MAP_FAILED);
    std::memcpy(static_cast<uint8_t *>(mapping) + 16, uv.data(), uv.size());
    ::munmap(mapping, 64);

    auto desc = make_desc(drm_nv12, 2);
    desc.planes[0].stride = 4;
    desc.planes[1].offset = 16;
    desc.planes[1].stride = 4;
    auto surface = linux::DMABuf::adopt(desc, {fd, fd, -1, -1});
    assert(surface);

    const auto image = proxy::linux::decode_yuv_native(*surface.value());
    assert(image);
    check_gray(*image);

    const auto decoded = proxy::linux::decode_native(*surface.value());
    assert(decoded);
    assert(decoded.value().decoder == proxy::linux::DMABufDecoderKind::Mmap);
    check_gray(decoded.value().image);
}

void test_i420_color_matrix() {
    const int fd = make_buffer();
    // BT.601 limited red: Y=81, U=90, V=240.
    std::array<uint8_t, 16> y{};
    y.fill(81);
    void *mapping = ::mmap(nullptr, 64, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(mapping != MAP_FAILED);
    std::memcpy(mapping, y.data(), y.size());
    auto *base = static_cast<uint8_t *>(mapping);
    for (int row = 0; row < 2; ++row) {
        base[16 + row * 2 + 0] = 90;
        base[16 + row * 2 + 1] = 90;
        base[20 + row * 2 + 0] = 240;
        base[20 + row * 2 + 1] = 240;
    }
    ::munmap(mapping, 64);

    auto desc = make_desc(drm_i420, 3);
    desc.color_space = NativeBufColorSpace::Bt601;
    desc.color_range = NativeBufColorRange::Limited;
    desc.planes[0].stride = 4;
    desc.planes[1].offset = 16;
    desc.planes[1].stride = 2;
    desc.planes[2].offset = 20;
    desc.planes[2].stride = 2;
    auto surface = linux::DMABuf::adopt(desc, {fd, fd, fd, -1});
    assert(surface);

    const auto image = proxy::linux::decode_yuv_native(*surface.value());
    assert(image);
    const auto pixel = image->at<cv::Vec3b>(0, 0);
    assert(pixel[2] > 180);   // red channel
    assert(pixel[0] < 100);   // blue channel
    assert(pixel[1] < 120);   // green channel
}

}   // namespace

int main() {
    test_nv12();
    test_i420_color_matrix();
    std::printf("dmabuf yuv unit: ok\n");
    return 0;
}
