#pragma once

#include <stdint.h>

#include <string>
#include <vector>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"

namespace WCAS_IMPL native_buf {

class NativeBuf;

/// Platform device that owns/produced a native buffer. Linux uses a DRM render
/// node; other platforms can map the same abstraction to IOSurface/Metal
/// devices or D3D adapters.
enum class NativeDeviceKind : uint8_t {
    Unknown = 0,
    DrmRenderNode,
    IOSurfaceDevice,
    D3DAdapter,
};

struct NativeDevice {
    NativeDeviceKind kind = NativeDeviceKind::Unknown;
    uint64_t id = 0;
    std::string path;
    std::string name;
    uint32_t vendor_id = 0;
    uint32_t device_id = 0;

    [[nodiscard]] bool valid() const noexcept { return kind != NativeDeviceKind::Unknown; }
};

/// Enumerates platform devices and resolves which device can import a buffer.
/// Implementations are platform-specific; callers only see NativeDevice.
class DeviceProvider {
public:
    virtual ~DeviceProvider() = default;

    [[nodiscard]] virtual std::vector<NativeDevice> enumerate() const = 0;
    [[nodiscard]] virtual optional<NativeDevice> device_for(const NativeBuf &buffer) const = 0;
};

}   // namespace WCAS_IMPL native_buf
