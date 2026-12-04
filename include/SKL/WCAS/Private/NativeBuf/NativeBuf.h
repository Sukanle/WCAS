#pragma once

#include <stdint.h>

#include <array>
#include <memory>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeDevice.h"

namespace WCAS_IMPL native_buf {

/// The platform family a native buffer handle belongs to.
enum class NativeBufKind : uint8_t {
    Unknown = 0,
    DMABuf,          // Linux
    IOSurface,       // macOS
    SharedTexture,   // Windows / D3D
};

/// Cross-platform semantic format. The platform's exact format is kept in
/// `NativeBufDesc::native_format`; this enum is only for code that needs to
/// reason about the layout (plane count, chroma subsampling) generically.
enum class NativeBufFormat : uint32_t {
    Unknown = 0,
    Bgra8,
    Rgba8,
    Bgr8,
    Rgb8,
    Nv12,
    Nv21,
    I420,
    P010,
};

enum class NativeBufAccess : uint8_t {
    Read,
    Write,
    ReadWrite,
};

enum class NativeBufColorSpace : uint8_t {
    Unknown = 0,
    Bt601,
    Bt709,
    Bt2020,
};

enum class NativeBufColorRange : uint8_t {
    Unknown = 0,
    Limited,
    Full,
};

enum class NativeBufChromaSiting : uint8_t {
    Unknown = 0,
    Cosited,
    Midpoint,
};

/// A borrowed platform handle. `value` is an fd on Linux and a handle/id on
/// other platforms; `aux` carries platform-specific context (for example the
/// plane index of a Linux fd). Never close or release a borrowed handle.
struct NativeBufHandle {
    NativeBufKind kind = NativeBufKind::Unknown;
    uint64_t value = 0;
    uint64_t aux = 0;
};

struct NativeBufPlane {
    NativeBufHandle handle{};
    uint32_t offset = 0;
    uint32_t stride = 0;
    uint64_t modifier = 0;   // Linux DMA-BUF; 0 on other platforms
};

struct NativeBufDesc {
    uint32_t width = 0;
    uint32_t height = 0;

    /// Platform-native format. Linux: DRM fourcc; macOS: pixel format;
    /// Windows: DXGI format.
    uint32_t native_format = 0;

    /// Device that produced/owns the buffer. Unknown when it cannot be
    /// resolved; importers then fall back to their default device.
    NativeDevice device;

    /// Semantic format when it can be recognised; `Unknown` otherwise. Unknown
    /// must never be guessed from `native_format`.
    NativeBufFormat format = NativeBufFormat::Unknown;

    uint32_t plane_count = 0;
    std::array<NativeBufPlane, 4> planes{};

    NativeBufColorSpace color_space = NativeBufColorSpace::Unknown;
    NativeBufColorRange color_range = NativeBufColorRange::Unknown;
    NativeBufChromaSiting chroma_siting = NativeBufChromaSiting::Unknown;
};

/// A platform-native, hardware-accessible buffer.
///
/// `handle()` only borrows; call `share()` when a consumer needs a lifetime
/// independent of this object. Implementations own their native resources and
/// must not close a handle twice when several planes share one fd.
class NativeBuf {
public:
    virtual ~NativeBuf() = default;

protected:
    NativeBuf() = default;

public:
    NativeBuf(const NativeBuf &) = delete;
    NativeBuf &operator=(const NativeBuf &) = delete;

    [[nodiscard]] virtual NativeBufKind kind() const noexcept = 0;
    [[nodiscard]] virtual const NativeBufDesc &desc() const noexcept = 0;
    [[nodiscard]] virtual bool valid() const noexcept = 0;

    /// Borrow the handle of `plane`; the lifetime never exceeds this object.
    [[nodiscard]] virtual NativeBufHandle handle(uint32_t plane = 0) const noexcept = 0;

    /// Retain the native resource and return an independently owned buffer.
    [[nodiscard]] virtual result<std::shared_ptr<NativeBuf>> share() const = 0;

    /// Optional access synchronisation. Platforms that need none succeed.
    [[nodiscard]] virtual result<void> sync_begin(NativeBufAccess access) const {
        (void)access;
        return skl::epcd::Status::success();
    }

    [[nodiscard]] virtual result<void> sync_end(NativeBufAccess access) const {
        (void)access;
        return skl::epcd::Status::success();
    }
};

}   // namespace WCAS_IMPL native_buf
