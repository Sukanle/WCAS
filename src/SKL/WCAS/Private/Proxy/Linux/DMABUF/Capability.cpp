#include <stdint.h>

#include <map>
#include <mutex>
#include <tuple>

#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Capability.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/EGL.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Vulkan.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Yuv.h"

namespace WCAS_IMPL proxy::linux {
namespace {

using CapabilityKey =
    std::tuple<uint64_t, uint32_t, uint32_t, uint64_t, uint64_t, uint64_t, uint64_t, uint32_t, uint32_t, uint32_t>;

CapabilityKey capability_key(const native_buf::NativeBufDesc &desc) {
    const auto modifier = [&desc](
                              uint32_t plane) { return plane < desc.plane_count ? desc.planes[plane].modifier : 0; };
    return std::make_tuple(desc.device.id, desc.native_format, desc.plane_count, modifier(0), modifier(1), modifier(2),
        modifier(3), static_cast<uint32_t>(desc.color_space), static_cast<uint32_t>(desc.color_range),
        static_cast<uint32_t>(desc.chroma_siting));
}

std::mutex g_capability_mutex;
std::map<CapabilityKey, SurfaceCapability> g_capability_cache;

}   // namespace

SurfaceCapability query_surface_capability(const native_buf::NativeBufDesc &desc) {
    SurfaceCapability capability;
    if (desc.plane_count == 0 || desc.plane_count > desc.planes.size()) return capability;

    const CapabilityKey key = capability_key(desc);
    {
        std::lock_guard<std::mutex> lock(g_capability_mutex);
        if (const auto it = g_capability_cache.find(key); it != g_capability_cache.end()) return it->second;
    }

    const EglSurfaceCapability egl = egl_dmabuf_surface_capability(desc);
    capability.egl_import = egl.import;
    capability.egl_sample = egl.sample;
    capability.egl_convert = egl.convert;

    const VulkanSurfaceCapability vulkan = vulkan_dmabuf_surface_capability(desc);
    capability.vulkan_import = vulkan.import;
    capability.vulkan_sample = vulkan.sample;
    capability.cpu_convert = can_decode_yuv_native(desc);

    const bool vulkan_convert =
        desc.plane_count > 1 ? (capability.vulkan_import && capability.cpu_convert) : capability.vulkan_import;
    capability.conversion_supported = capability.egl_ready() || vulkan_convert || capability.cpu_convert;

    {
        std::lock_guard<std::mutex> lock(g_capability_mutex);
        g_capability_cache.emplace(key, capability);
    }
    return capability;
}

}   // namespace proxy::linux
