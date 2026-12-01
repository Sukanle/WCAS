#pragma once

#include <stdint.h>

#include <array>

#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"

namespace WCAS_IMPL native_buf::linux {

/// Map a DRM fourcc to the generic semantic format when the layout is known.
/// Unrecognised fourccs return `NativeBufFormat::Unknown`; the caller keeps the
/// original value in `NativeBufDesc::native_format`.
[[nodiscard]] NativeBufFormat format_from_drm_fourcc(uint32_t fourcc) noexcept;

/// A Linux DMA-BUF with 1-4 planes.
///
/// Each plane may have its own fd, or several planes may share one fd and be
/// distinguished by `offset`. The descriptor keeps the original offsets,
/// strides and modifiers; `handle(plane)` returns the borrowed fd.
///
/// Ownership:
/// - `adopt` takes ownership of the passed fds on success;
/// - `duplicate` dups the passed fds and leaves the originals with the caller;
/// - `share()` duplicates all planes and returns an independent buffer.
/// A failed factory call never closes the caller's fds.
class DMABuf final : public NativeBuf {
public:
    ~DMABuf() override;

    /// Take ownership of `fds` on success.
    [[nodiscard]] static result<std::shared_ptr<DMABuf>> adopt(NativeBufDesc desc, std::array<int, 4> fds);

    /// `dup()` every distinct fd, then take ownership of the copies.
    [[nodiscard]] static result<std::shared_ptr<DMABuf>> duplicate(NativeBufDesc desc, std::array<int, 4> fds);

    [[nodiscard]] NativeBufKind kind() const noexcept override { return NativeBufKind::DMABuf; }
    [[nodiscard]] const NativeBufDesc &desc() const noexcept override { return _desc; }
    [[nodiscard]] bool valid() const noexcept override;
    [[nodiscard]] NativeBufHandle handle(uint32_t plane = 0) const noexcept override;
    [[nodiscard]] result<std::shared_ptr<NativeBuf>> share() const override;

    [[nodiscard]] result<void> sync_begin(NativeBufAccess access) const override;
    [[nodiscard]] result<void> sync_end(NativeBufAccess access) const override;

    /// Export a sync_file for the requested access direction. The returned fd
    /// is owned by the caller. Fails cleanly on buffers that do not support it
    /// (for example a plain memfd).
    [[nodiscard]] result<int> export_sync_file(NativeBufAccess access) const;

private:
    DMABuf(NativeBufDesc desc, std::array<int, 4> fds) noexcept;

    result<void> sync(NativeBufAccess access, bool end) const;

    std::array<int, 4> _fds{-1, -1, -1, -1};
    NativeBufDesc _desc{};
};

}   // namespace native_buf::linux
