// Unit coverage for NativeBuf's Linux DMA-BUF implementation. memfd stands in
// for a DMA-BUF: it is a real fd with the same ownership semantics, but the
// DMA-BUF ioctls fail cleanly so no GPU/DRM device is required.

#include "SKL/WCAS/Private/NativeBuf/Linux/DMABuf.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <assert.h>
#include <stdio.h>

#include <cstdint>
#include <memory>

using namespace skl::wcas;
using namespace skl::wcas::impl::native_buf;
using namespace skl::wcas::impl::native_buf::linux;

namespace {

int make_memfd(const char *name) {
    const int fd = ::memfd_create(name, MFD_CLOEXEC);
    assert(fd >= 0);
    assert(::ftruncate(fd, 16'384) == 0);
    return fd;
}

bool is_open(int fd) { return fd >= 0 && ::fcntl(fd, F_GETFD) != -1; }

NativeBufDesc make_desc(uint32_t width = 64, uint32_t height = 48, uint32_t plane_count = 1) {
    NativeBufDesc desc;
    desc.width = width;
    desc.height = height;
    desc.plane_count = plane_count;
    return desc;
}

void test_adopt_takes_ownership() {
    const int fd = make_memfd("wcas-nativebuf-adopt");
    const int raw = fd;
    {
        auto adopted = DMABuf::adopt(make_desc(), {fd, -1, -1, -1});
        assert(adopted);
        assert(adopted.value()->valid());
        assert(adopted.value()->kind() == NativeBufKind::DmaBuf);
        assert(adopted.value()->desc().width == 64);
        assert(adopted.value()->desc().height == 48);
        assert(adopted.value()->desc().plane_count == 1);

        const NativeBufHandle handle = adopted.value()->handle();
        assert(handle.kind == NativeBufKind::DmaBuf);
        assert(handle.value == static_cast<uint64_t>(fd));
        assert(handle.aux == 0);
        assert(adopted.value()->handle(1).kind == NativeBufKind::Unknown);
    }
    assert(!is_open(raw));
}

void test_duplicate_keeps_caller_fd() {
    const int fd = make_memfd("wcas-nativebuf-duplicate");
    int duplicated = -1;
    {
        auto copy = DMABuf::duplicate(make_desc(), {fd, -1, -1, -1});
        assert(copy);
        assert(copy.value()->valid());
        assert(is_open(fd));

        duplicated = static_cast<int>(copy.value()->handle().value);
        assert(duplicated >= 0);
        assert(duplicated != fd);
    }
    // The copy owned by the buffer is closed, the caller's fd is untouched.
    assert(is_open(fd));
    assert(!is_open(duplicated));
    ::close(fd);
}

void test_share_outlives_original() {
    const int fd = make_memfd("wcas-nativebuf-share");
    const int raw = fd;
    std::shared_ptr<NativeBuf> shared;
    {
        auto adopted = DMABuf::adopt(make_desc(), {fd, -1, -1, -1});
        assert(adopted);

        auto retained = adopted.value()->share();
        assert(retained);
        shared = retained.value();
        assert(shared->valid());
        assert(shared->kind() == NativeBufKind::DmaBuf);
        assert(shared->handle().value != static_cast<uint64_t>(raw));
    }
    assert(!is_open(raw));
    assert(shared->valid());

    const int shared_fd = static_cast<int>(shared->handle().value);
    shared.reset();
    assert(!is_open(shared_fd));
}

void test_independent_plane_fds() {
    const int y = make_memfd("wcas-nativebuf-plane-y");
    const int uv = make_memfd("wcas-nativebuf-plane-uv");

    NativeBufDesc desc = make_desc(320, 240, 2);
    desc.native_format = 0x3231564eU;   // DRM_FORMAT_NV12
    desc.format = NativeBufFormat::Nv12;
    desc.planes[0].offset = 0;
    desc.planes[0].stride = 320;
    desc.planes[1].offset = 0;
    desc.planes[1].stride = 320;

    {
        auto surface = DMABuf::adopt(desc, {y, uv, -1, -1});
        assert(surface);
        assert(surface.value()->valid());
        assert(surface.value()->desc().plane_count == 2);
        assert(surface.value()->desc().planes[0].stride == 320);
        assert(surface.value()->desc().planes[1].stride == 320);
        assert(surface.value()->handle(0).value == static_cast<uint64_t>(y));
        assert(surface.value()->handle(1).value == static_cast<uint64_t>(uv));
        assert(surface.value()->handle(2).kind == NativeBufKind::Unknown);
    }
    assert(!is_open(y));
    assert(!is_open(uv));
}

void test_shared_fd_plane_offsets() {
    const int fd = make_memfd("wcas-nativebuf-shared-fd");
    const int raw = fd;

    NativeBufDesc desc = make_desc(128, 128, 2);
    desc.native_format = 0x3231564eU;   // DRM_FORMAT_NV12
    desc.format = NativeBufFormat::Nv12;
    desc.planes[0].offset = 0;
    desc.planes[0].stride = 128;
    desc.planes[1].offset = 128 * 128;
    desc.planes[1].stride = 128;

    {
        auto surface = DMABuf::adopt(desc, {fd, fd, -1, -1});
        assert(surface);
        assert(surface.value()->desc().planes[0].offset == 0);
        assert(surface.value()->desc().planes[1].offset == 128 * 128);
        assert(surface.value()->handle(0).value == static_cast<uint64_t>(fd));
        assert(surface.value()->handle(1).value == static_cast<uint64_t>(fd));
    }
    // Shared fds must be closed exactly once; a second close would be EBADF.
    assert(!is_open(raw));
}

void test_invalid_inputs_do_not_consume_fds() {
    auto no_planes = DMABuf::adopt(make_desc(64, 48, 0), {-1, -1, -1, -1});
    assert(!no_planes);

    auto too_many = DMABuf::adopt(make_desc(64, 48, 5), {-1, -1, -1, -1});
    assert(!too_many);

    auto zero_size = DMABuf::adopt(make_desc(0, 48, 1), {-1, -1, -1, -1});
    assert(!zero_size);

    const int fd = make_memfd("wcas-nativebuf-invalid");
    auto missing_plane = DMABuf::adopt(make_desc(64, 48, 2), {fd, -1, -1, -1});
    assert(!missing_plane);
    // A failed adopt must not take ownership.
    assert(is_open(fd));
    ::close(fd);

    auto duplicate_invalid = DMABuf::duplicate(make_desc(), {-1, -1, -1, -1});
    assert(!duplicate_invalid);
}

void test_sync_and_export_fail_safely_on_memfd() {
    const int fd = make_memfd("wcas-nativebuf-sync");
    {
        auto surface = DMABuf::adopt(make_desc(), {fd, -1, -1, -1});
        assert(surface);

        // A memfd is not a DMA-BUF, so the ioctl may legitimately fail; the
        // contract only requires a clean error instead of a crash, and a
        // successful begin must have a matching end.
        const auto begin = surface.value()->sync_begin(NativeBufAccess::ReadWrite);
        if (begin) assert(surface.value()->sync_end(NativeBufAccess::ReadWrite));

        const auto sync_file = surface.value()->export_sync_file(NativeBufAccess::Read);
        assert(!sync_file);
    }
    assert(!is_open(fd));
}

}   // namespace

int main() {
    test_adopt_takes_ownership();
    test_duplicate_keeps_caller_fd();
    test_share_outlives_original();
    test_independent_plane_fds();
    test_shared_fd_plane_offsets();
    test_invalid_inputs_do_not_consume_fds();
    test_sync_and_export_fail_safely_on_memfd();

    std::printf("native_buf unit: ok\n");
    return 0;
}
