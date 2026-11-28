#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Adapter.h"

#include <stdint.h>

#include "SKL/WCAS/Error.h"
#include "SKL/WCAS/Private/NativeBuf/Linux/DMABuf.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Vulkan.h"

namespace WCAS_IMPL proxy::linux {
namespace {

namespace nb = native_buf;

skl::epcd::ErrorCode invalid_argument_error() { return from_std_errc(std::errc::invalid_argument); }

skl::epcd::ErrorCode not_implemented_error() { return make_error_code(errc::feature_not_implemented); }

}   // namespace

result<nb::NativeBufDesc> to_native_desc(const DmaBufDescriptor &descriptor) {
    if (descriptor.fd < 0 || descriptor.width <= 0 || descriptor.height <= 0)
        return boost::outcome_v2::failure(invalid_argument_error());

    nb::NativeBufDesc desc;
    desc.width = static_cast<uint32_t>(descriptor.width);
    desc.height = static_cast<uint32_t>(descriptor.height);
    desc.native_format = descriptor.format;
    desc.format = nb::linux::format_from_drm_fourcc(descriptor.format);
    desc.plane_count = 1;
    desc.planes[0].handle = nb::NativeBufHandle{nb::NativeBufKind::DmaBuf, static_cast<uint64_t>(descriptor.fd), 0};
    desc.planes[0].offset = descriptor.offset;
    desc.planes[0].stride = descriptor.stride;
    desc.planes[0].modifier = descriptor.modifier;
    // The legacy descriptor has no colour metadata; leave it Unknown rather
    // than assuming BT.709 Limited Range.
    return desc;
}

result<DmaBufDescriptor> to_legacy_desc(const nb::NativeBufDesc &desc) {
    if (desc.width == 0 || desc.height == 0 || desc.plane_count == 0 || desc.plane_count > desc.planes.size())
        return boost::outcome_v2::failure(invalid_argument_error());
    if (desc.plane_count != 1) return boost::outcome_v2::failure(not_implemented_error());

    const nb::NativeBufPlane &plane = desc.planes[0];
    if (plane.handle.kind != nb::NativeBufKind::DmaBuf || plane.handle.value > INT32_MAX)
        return boost::outcome_v2::failure(invalid_argument_error());

    DmaBufDescriptor legacy;
    legacy.fd = static_cast<int32_t>(plane.handle.value);
    legacy.width = static_cast<int32_t>(desc.width);
    legacy.height = static_cast<int32_t>(desc.height);
    legacy.stride = plane.stride;
    legacy.modifier = plane.modifier;
    legacy.format = desc.native_format;
    legacy.offset = plane.offset;
    return legacy;
}

bool capture_native(const nb::NativeBuf &surface, cv::Mat &out) {
    if (!surface.valid()) return false;

    auto descriptor = to_legacy_desc(surface.desc());
    if (!descriptor) return false;

    const DmaBufDescriptor &legacy = descriptor.value();
    return capture_dmabuf_plane(
        legacy.fd, legacy.width, legacy.height, legacy.stride, legacy.modifier, legacy.format, legacy.offset, out);
}

}   // namespace proxy::linux
