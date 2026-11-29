#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Yuv.h"

#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace WCAS_IMPL proxy::linux {
namespace {

using native_buf::NativeBufChromaSiting;
using native_buf::NativeBufColorRange;
using native_buf::NativeBufColorSpace;
using native_buf::NativeBufKind;

enum class YuvKind {
    Nv12,
    Nv21,
    I420,
    Yuv422,
    Yuv444,
};

constexpr uint32_t drm_fourcc(char a, char b, char c, char d) {
    return static_cast<uint32_t>(static_cast<uint8_t>(a))
         | (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8)
         | (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16)
         | (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}

constexpr uint32_t drm_nv12 = drm_fourcc('N', 'V', '1', '2');
constexpr uint32_t drm_nv21 = drm_fourcc('N', 'V', '2', '1');
constexpr uint32_t drm_yuv420 = drm_fourcc('Y', 'U', '1', '2');
constexpr uint32_t drm_yuv422 = drm_fourcc('Y', 'U', '1', '6');
constexpr uint32_t drm_yuv444 = drm_fourcc('Y', 'U', '2', '4');

optional<YuvKind> yuv_kind(uint32_t fourcc) {
    switch (fourcc) {
        case drm_nv12:   return YuvKind::Nv12;
        case drm_nv21:   return YuvKind::Nv21;
        case drm_yuv420: return YuvKind::I420;
        case drm_yuv422: return YuvKind::Yuv422;
        case drm_yuv444: return YuvKind::Yuv444;
        default:         return std::nullopt;
    }
}

struct Coefficients {
    double rv;
    double gu;
    double gv;
    double bu;
};

optional<Coefficients> coefficients(NativeBufColorSpace space) {
    switch (space) {
        case NativeBufColorSpace::Bt601:   return Coefficients{1.402, -0.344136, -0.714136, 1.772};
        case NativeBufColorSpace::Bt709:   return Coefficients{1.5748, -0.187324, -0.468124, 1.8556};
        case NativeBufColorSpace::Bt2020:  return Coefficients{1.4746, -0.164553, -0.571353, 1.8814};
        case NativeBufColorSpace::Unknown: break;
    }
    return std::nullopt;
}

struct MappedPlane {
    void *mapping = MAP_FAILED;
    size_t mapping_size = 0;
    const uint8_t *data = nullptr;
    uint32_t stride = 0;
};

void unmap(std::array<MappedPlane, 4> &planes, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        if (planes[i].mapping != MAP_FAILED) ::munmap(planes[i].mapping, planes[i].mapping_size);
        planes[i] = {};
    }
}

uint8_t clamp_byte(double value) { return static_cast<uint8_t>(std::clamp(std::lround(value), 0L, 255L)); }

}   // namespace

bool can_decode_yuv_native(const native_buf::NativeBufDesc &desc) {
    const auto kind = yuv_kind(desc.native_format);
    const auto matrix = coefficients(desc.color_space);
    if (!kind.has_value() || !matrix.has_value() || desc.color_range == NativeBufColorRange::Unknown) return false;
    if (desc.width == 0 || desc.height == 0) return false;

    const bool subsampled =
        kind == YuvKind::Nv12 || kind == YuvKind::Nv21 || kind == YuvKind::I420 || kind == YuvKind::Yuv422;
    if (subsampled && desc.chroma_siting == NativeBufChromaSiting::Unknown) return false;

    const uint32_t expected_planes = (kind == YuvKind::Nv12 || kind == YuvKind::Nv21) ? 2 : 3;
    if (desc.plane_count != expected_planes) return false;
    for (uint32_t plane = 0; plane < desc.plane_count; ++plane) {
        if (desc.planes[plane].modifier != 0) return false;
    }
    return true;
}

optional<cv::Mat> decode_yuv_planes(const native_buf::NativeBufDesc &desc,
    const std::array<const uint8_t *, 4> &plane_data, const std::array<uint32_t, 4> &plane_stride) {
    if (!can_decode_yuv_native(desc)) return std::nullopt;
    const auto kind = *yuv_kind(desc.native_format);
    const auto matrix = *coefficients(desc.color_space);

    for (uint32_t plane = 0; plane < desc.plane_count; ++plane) {
        if (plane_data[plane] == nullptr || plane_stride[plane] == 0) return std::nullopt;
    }

    const uint32_t chroma_width = (kind == YuvKind::Yuv444) ? desc.width : (desc.width + 1U) / 2U;
    const uint32_t chroma_height =
        (kind == YuvKind::Yuv444 || kind == YuvKind::Yuv422) ? desc.height : (desc.height + 1U) / 2U;

    cv::Mat image(static_cast<int>(desc.height), static_cast<int>(desc.width), CV_8UC3);
    const bool midpoint = desc.chroma_siting == NativeBufChromaSiting::Midpoint;
    const bool limited = desc.color_range == NativeBufColorRange::Limited;

    const auto chroma_x = [&](uint32_t x) {
        if (kind == YuvKind::Yuv444) return x;
        if (midpoint) return x > 0 ? (x - 1U) / 2U : 0U;
        return x / 2U;
    };
    const auto chroma_y = [&](uint32_t y) {
        if (kind == YuvKind::Yuv444 || kind == YuvKind::Yuv422) return y;
        if (midpoint) return y > 0 ? (y - 1U) / 2U : 0U;
        return y / 2U;
    };

    for (uint32_t y = 0; y < desc.height; ++y) {
        for (uint32_t x = 0; x < desc.width; ++x) {
            const double luma = plane_data[0][static_cast<size_t>(y) * plane_stride[0] + x];
            const uint32_t cx = std::min(chroma_x(x), chroma_width - 1U);
            const uint32_t cy = std::min(chroma_y(y), chroma_height - 1U);

            uint8_t u = 128;
            uint8_t v = 128;
            if (kind == YuvKind::Nv12 || kind == YuvKind::Nv21) {
                const size_t at = static_cast<size_t>(cy) * plane_stride[1] + static_cast<size_t>(cx) * 2U;
                const uint8_t first = plane_data[1][at];
                const uint8_t second = plane_data[1][at + 1U];
                u = kind == YuvKind::Nv12 ? first : second;
                v = kind == YuvKind::Nv12 ? second : first;
            } else {
                u = plane_data[1][static_cast<size_t>(cy) * plane_stride[1] + cx];
                v = plane_data[2][static_cast<size_t>(cy) * plane_stride[2] + cx];
            }

            const double yy = limited ? (luma - 16.0) * 255.0 / 219.0 : luma;
            const double uu =
                limited ? (static_cast<double>(u) - 128.0) * 255.0 / 224.0 : static_cast<double>(u) - 128.0;
            const double vv =
                limited ? (static_cast<double>(v) - 128.0) * 255.0 / 224.0 : static_cast<double>(v) - 128.0;

            const double r = yy + matrix.rv * vv;
            const double g = yy + matrix.gu * uu + matrix.gv * vv;
            const double b = yy + matrix.bu * uu;
            image.at<cv::Vec3b>(static_cast<int>(y), static_cast<int>(x)) =
                cv::Vec3b(clamp_byte(b), clamp_byte(g), clamp_byte(r));
        }
    }
    return image;
}

optional<cv::Mat> decode_yuv_native(const native_buf::NativeBuf &surface) {
    if (!surface.valid()) return std::nullopt;

    const native_buf::NativeBufDesc &desc = surface.desc();
    if (!can_decode_yuv_native(desc)) return std::nullopt;

    const uint32_t chroma_height =
        (*yuv_kind(desc.native_format) == YuvKind::Yuv422 || *yuv_kind(desc.native_format) == YuvKind::Yuv444)
            ? desc.height
            : (desc.height + 1U) / 2U;

    std::array<MappedPlane, 4> planes{};
    auto cleanup = [&] { unmap(planes, desc.plane_count); };

    for (uint32_t index = 0; index < desc.plane_count; ++index) {
        const native_buf::NativeBufHandle handle = surface.handle(index);
        if (handle.kind != NativeBufKind::DMABuf || handle.value > INT32_MAX) {
            cleanup();
            return std::nullopt;
        }
        const uint32_t plane_height = index == 0 ? desc.height : chroma_height;
        const uint64_t end = static_cast<uint64_t>(desc.planes[index].offset)
                           + static_cast<uint64_t>(desc.planes[index].stride) * plane_height;
        if (end == 0 || end > SIZE_MAX) {
            cleanup();
            return std::nullopt;
        }
        const size_t size = static_cast<size_t>(end);
        void *mapping = ::mmap(nullptr, size, PROT_READ, MAP_SHARED, static_cast<int>(handle.value), 0);
        if (mapping == MAP_FAILED) {
            cleanup();
            return std::nullopt;
        }
        planes[index].mapping = mapping;
        planes[index].mapping_size = size;
        planes[index].data = static_cast<const uint8_t *>(mapping) + desc.planes[index].offset;
        planes[index].stride = desc.planes[index].stride;
    }

    std::array<const uint8_t *, 4> data{};
    std::array<uint32_t, 4> strides{};
    for (uint32_t index = 0; index < desc.plane_count; ++index) {
        data[index] = planes[index].data;
        strides[index] = planes[index].stride;
    }

    auto image = decode_yuv_planes(desc, data, strides);
    cleanup();
    return image;
}

}   // namespace proxy::linux
