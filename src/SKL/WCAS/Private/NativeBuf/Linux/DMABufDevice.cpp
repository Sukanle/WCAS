#include <stdint.h>

#include <algorithm>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <drm.h>
#include <xf86drm.h>

#include "SKL/WCAS/Private/NativeBuf/Linux/DMABufDevice.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

namespace WCAS_IMPL native_buf::linux {
namespace {

std::vector<drmDevicePtr> render_devices() {
    const int count = drmGetDevices2(0, nullptr, 0);
    if (count <= 0) return {};

    std::vector<drmDevicePtr> devices(static_cast<size_t>(count), nullptr);
    const int filled = drmGetDevices2(0, devices.data(), count);
    if (filled <= 0) return {};
    devices.resize(static_cast<size_t>(filled));
    return devices;
}

void free_devices(std::vector<drmDevicePtr> &devices) {
    if (!devices.empty()) drmFreeDevices(devices.data(), static_cast<int>(devices.size()));
    devices.clear();
}

}   // namespace

std::vector<NativeDevice> DMABufDeviceProvider::enumerate() const {
    std::vector<drmDevicePtr> devices = render_devices();
    std::vector<NativeDevice> result;

    for (drmDevicePtr device : devices) {
        if (device == nullptr || (device->available_nodes & (1 << DRM_NODE_RENDER)) == 0) continue;
        const char *path = device->nodes[DRM_NODE_RENDER];
        if (path == nullptr || *path == '\0') continue;

        NativeDevice native;
        native.kind = NativeDeviceKind::DrmRenderNode;
        native.path = path;
        native.name = path;

        struct stat info{};
        if (::stat(path, &info) == 0) native.id = static_cast<uint64_t>(info.st_rdev);

        if (device->bustype == DRM_BUS_PCI && device->deviceinfo.pci != nullptr) {
            native.vendor_id = device->deviceinfo.pci->vendor_id;
            native.device_id = device->deviceinfo.pci->device_id;
        }
        result.push_back(std::move(native));
    }

    free_devices(devices);
    return result;
}

optional<NativeDevice> DMABufDeviceProvider::device_for_fd(int fd) const {
    if (fd < 0) return std::nullopt;

    for (const NativeDevice &device : enumerate()) {
        if (device.kind != NativeDeviceKind::DrmRenderNode || device.path.empty()) continue;
        const int device_fd = ::open(device.path.c_str(), O_RDWR | O_CLOEXEC);
        if (device_fd < 0) continue;

        drm_prime_handle prime{};
        prime.fd = fd;
        prime.flags = DRM_CLOEXEC;
        if (drmIoctl(device_fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &prime) == 0) {
            drm_gem_close close_handle{};
            close_handle.handle = prime.handle;
            (void)drmIoctl(device_fd, DRM_IOCTL_GEM_CLOSE, &close_handle);
            ::close(device_fd);
            return device;
        }
        ::close(device_fd);
    }
    return std::nullopt;
}

optional<NativeDevice> DMABufDeviceProvider::device_for(const NativeBuf &buffer) const {
    if (buffer.desc().device.valid()) return buffer.desc().device;
    const NativeBufHandle handle = buffer.handle(0);
    if (handle.kind != NativeBufKind::DMABuf || handle.value > INT32_MAX) return std::nullopt;
    return device_for_fd(static_cast<int>(handle.value));
}

const DMABufDeviceProvider &dma_buf_device_provider() {
    static const DMABufDeviceProvider provider;
    return provider;
}

optional<NativeDevice> resolve_dma_buf_device(const NativeBuf &buffer) {
    return dma_buf_device_provider().device_for(buffer);
}

}   // namespace native_buf::linux
