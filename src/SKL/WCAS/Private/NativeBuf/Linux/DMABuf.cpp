#include <errno.h>
#include <stdint.h>

#include <utility>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/NativeBuf/Linux/DMABuf.h"

namespace WCAS_IMPL native_buf::linux {
namespace {

constexpr uint32_t k_max_planes = 4;

// From <linux/dma-buf.h>. Kept local so this file does not depend on the
// kernel's UAPI headers being installed.
constexpr uint64_t dma_buf_sync_read = 1U << 0;
constexpr uint64_t dma_buf_sync_write = 2U << 0;
constexpr uint64_t dma_buf_sync_end = 1U << 2;

struct DMABufSync {
    uint64_t flags;
};
struct DMABufExportSyncFile {
    uint32_t flags;
    int32_t fd;
};

constexpr unsigned long dma_buf_ioctl_sync =
    (1ul << 30) | (sizeof(DMABufSync) << 16) | (static_cast<unsigned long>('b') << 8) | 0ul;
constexpr unsigned long dma_buf_ioctl_export_sync_file =
    (3ul << 30) | (sizeof(DMABufExportSyncFile) << 16) | (static_cast<unsigned long>('b') << 8) | 2ul;

skl::epcd::ErrorCode invalid_argument_error() { return from_std_errc(std::errc::invalid_argument); }

skl::epcd::ErrorCode io_error() { return from_std_errc(std::errc::io_error); }

constexpr uint32_t drm_fourcc(char a, char b, char c, char d) {
    return static_cast<uint32_t>(static_cast<uint8_t>(a))
         | (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8)
         | (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16)
         | (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}

constexpr uint32_t drm_argb8888 = drm_fourcc('A', 'R', '2', '4');
constexpr uint32_t drm_xrgb8888 = drm_fourcc('X', 'R', '2', '4');
constexpr uint32_t drm_abgr8888 = drm_fourcc('A', 'B', '2', '4');
constexpr uint32_t drm_xbgr8888 = drm_fourcc('X', 'B', '2', '4');
constexpr uint32_t drm_nv12 = drm_fourcc('N', 'V', '1', '2');
constexpr uint32_t drm_nv21 = drm_fourcc('N', 'V', '2', '1');
constexpr uint32_t drm_yuv420 = drm_fourcc('Y', 'U', '1', '2');
constexpr uint32_t drm_p010 = drm_fourcc('P', '0', '1', '0');

bool has_valid_plane_range(const NativeBufDesc &desc) {
    return desc.plane_count > 0 && desc.plane_count <= k_max_planes;
}

bool has_usable_shape(const NativeBufDesc &desc) {
    return has_valid_plane_range(desc) && desc.width > 0 && desc.height > 0;
}

bool fds_cover_planes(const NativeBufDesc &desc, const std::array<int, 4> &fds) {
    for (uint32_t plane = 0; plane < desc.plane_count; ++plane)
        if (fds[plane] < 0) return false;
    return true;
}

bool fd_is_open(int fd) { return fd >= 0 && ::fcntl(fd, F_GETFD) != -1; }

/// Record the fd actually backing each plane in the descriptor. The static
/// factories take the fds explicitly, so this keeps `desc.planes[i].handle`
/// consistent with them instead of trusting the caller to duplicate metadata.
void normalize_plane_handles(NativeBufDesc &desc, const std::array<int, 4> &fds) {
    for (uint32_t plane = 0; plane < desc.plane_count; ++plane) {
        desc.planes[plane].handle.kind = NativeBufKind::DMABuf;
        desc.planes[plane].handle.value = static_cast<uint64_t>(fds[plane]);
        desc.planes[plane].handle.aux = plane;
    }
}

/// Close each fd at most once. Several planes may legitimately share one fd.
void close_unique(std::array<int, 4> &fds, uint32_t plane_count) {
    for (uint32_t plane = 0; plane < plane_count && plane < k_max_planes; ++plane) {
        if (fds[plane] < 0) continue;
        bool seen = false;
        for (uint32_t previous = 0; previous < plane; ++previous) {
            if (fds[previous] == fds[plane]) {
                seen = true;
                break;
            }
        }
        if (!seen) ::close(fds[plane]);
        fds[plane] = -1;
    }
}

uint64_t access_flags(NativeBufAccess access) {
    switch (access) {
        case NativeBufAccess::Read:      return dma_buf_sync_read;
        case NativeBufAccess::Write:     return dma_buf_sync_write;
        case NativeBufAccess::ReadWrite: break;
    }
    return dma_buf_sync_read | dma_buf_sync_write;
}

}   // namespace

NativeBufFormat format_from_drm_fourcc(uint32_t fourcc) noexcept {
    switch (fourcc) {
        case drm_argb8888: return NativeBufFormat::Bgra8;
        case drm_xrgb8888: return NativeBufFormat::Bgr8;
        case drm_abgr8888: return NativeBufFormat::Rgba8;
        case drm_xbgr8888: return NativeBufFormat::Rgb8;
        case drm_nv12:     return NativeBufFormat::Nv12;
        case drm_nv21:     return NativeBufFormat::Nv21;
        case drm_yuv420:   return NativeBufFormat::I420;
        case drm_p010:     return NativeBufFormat::P010;
        default:           return NativeBufFormat::Unknown;
    }
}

DMABuf::DMABuf(NativeBufDesc desc, std::array<int, 4> fds) noexcept
    : _fds(fds)
    , _desc(std::move(desc)) {
    normalize_plane_handles(_desc, _fds);
}

DMABuf::~DMABuf() { close_unique(_fds, _desc.plane_count); }

result<std::shared_ptr<DMABuf>> DMABuf::adopt(NativeBufDesc desc, std::array<int, 4> fds) {
    if (!has_usable_shape(desc) || !fds_cover_planes(desc, fds))
        return boost::outcome_v2::failure(invalid_argument_error());

    return std::shared_ptr<DMABuf>(new DMABuf(std::move(desc), fds));
}

result<std::shared_ptr<DMABuf>> DMABuf::duplicate(NativeBufDesc desc, std::array<int, 4> fds) {
    if (!has_usable_shape(desc) || !fds_cover_planes(desc, fds))
        return boost::outcome_v2::failure(invalid_argument_error());

    std::array<int, 4> copies{-1, -1, -1, -1};
    for (uint32_t plane = 0; plane < desc.plane_count; ++plane) {
        // Preserve a shared source fd as a shared duplicate, so the resulting
        // buffer also closes it exactly once.
        for (uint32_t previous = 0; previous < plane; ++previous) {
            if (fds[previous] == fds[plane]) {
                copies[plane] = copies[previous];
                break;
            }
        }
        if (copies[plane] >= 0) continue;

        copies[plane] = ::fcntl(fds[plane], F_DUPFD_CLOEXEC, 0);
        if (copies[plane] < 0) {
            close_unique(copies, desc.plane_count);
            return boost::outcome_v2::failure(io_error());
        }
    }

    return std::shared_ptr<DMABuf>(new DMABuf(std::move(desc), copies));
}

bool DMABuf::valid() const noexcept {
    if (!has_usable_shape(_desc)) return false;
    for (uint32_t plane = 0; plane < _desc.plane_count; ++plane)
        if (!fd_is_open(_fds[plane])) return false;
    return true;
}

NativeBufHandle DMABuf::handle(uint32_t plane) const noexcept {
    if (plane >= _desc.plane_count || plane >= k_max_planes || _fds[plane] < 0) return {};

    NativeBufHandle handle;
    handle.kind = NativeBufKind::DMABuf;
    handle.value = static_cast<uint64_t>(_fds[plane]);
    handle.aux = plane;
    return handle;
}

result<std::shared_ptr<NativeBuf>> DMABuf::share() const {
    auto copy = duplicate(_desc, _fds);
    if (!copy) return boost::outcome_v2::failure(copy.error());
    return std::static_pointer_cast<NativeBuf>(copy.value());
}

result<void> DMABuf::sync(NativeBufAccess access, bool end) const {
    if (!valid()) return boost::outcome_v2::failure(invalid_argument_error());

    DMABufSync request{access_flags(access) | (end ? dma_buf_sync_end : 0)};
    for (uint32_t plane = 0; plane < _desc.plane_count; ++plane) {
        // Shared fds only need one ioctl; syncing the same fd twice is at best
        // redundant and at worst unbalanced.
        bool seen = false;
        for (uint32_t previous = 0; previous < plane; ++previous) {
            if (_fds[previous] == _fds[plane]) {
                seen = true;
                break;
            }
        }
        if (seen) continue;

        if (::ioctl(_fds[plane], dma_buf_ioctl_sync, &request) < 0) return boost::outcome_v2::failure(io_error());
    }
    return boost::outcome_v2::success();
}

result<void> DMABuf::sync_begin(NativeBufAccess access) const { return sync(access, false); }

result<void> DMABuf::sync_end(NativeBufAccess access) const { return sync(access, true); }

result<int> DMABuf::export_sync_file(NativeBufAccess access) const {
    if (!valid()) return boost::outcome_v2::failure(invalid_argument_error());

    DMABufExportSyncFile request{static_cast<uint32_t>(access_flags(access)), -1};
    if (::ioctl(_fds[0], dma_buf_ioctl_export_sync_file, &request) < 0) return boost::outcome_v2::failure(io_error());
    if (request.fd < 0) return boost::outcome_v2::failure(io_error());

    return request.fd;
}

}   // namespace native_buf::linux
