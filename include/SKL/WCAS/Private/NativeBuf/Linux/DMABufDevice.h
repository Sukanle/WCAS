#pragma once

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeDevice.h"

namespace WCAS_IMPL native_buf::linux {

/// Linux DRM render-node provider. A device is considered the owner of a
/// DMA-BUF when `DRM_IOCTL_PRIME_FD_TO_HANDLE` succeeds on that node.
class DMABufDeviceProvider final : public DeviceProvider {
public:
    [[nodiscard]] std::vector<NativeDevice> enumerate() const override;
    [[nodiscard]] optional<NativeDevice> device_for(const NativeBuf &buffer) const override;

    /// Resolve the device for one DMA-BUF fd. Returns nullopt for non-DMA-BUF
    /// fds (for example a memfd) or when no DRM node can import it.
    [[nodiscard]] optional<NativeDevice> device_for_fd(int fd) const;
};

[[nodiscard]] const DMABufDeviceProvider &dma_buf_device_provider();

/// Convenience wrapper: prefer `buffer.desc().device`, otherwise probe the
/// first plane fd.
[[nodiscard]] optional<NativeDevice> resolve_dma_buf_device(const NativeBuf &buffer);

}   // namespace native_buf::linux
