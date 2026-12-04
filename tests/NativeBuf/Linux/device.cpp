// Unit coverage for the platform device abstraction. A memfd is deliberately
// not a DMA-BUF, so it must not resolve to a DRM device.

#include <assert.h>
#include <stdio.h>
#include <stdint.h>

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "SKL/WCAS/Private/NativeBuf/Linux/DMABuf.h"
#include "SKL/WCAS/Private/NativeBuf/Linux/DMABufDevice.h"

using namespace skl::wcas;
using namespace skl::wcas::impl::native_buf;

int main() {
    const int fd = ::memfd_create("wcas-device-test", MFD_CLOEXEC);
    assert(fd >= 0);
    assert(::ftruncate(fd, 4'096) == 0);

    const auto devices = linux::dma_buf_device_provider().enumerate();
    for (const auto &device : devices) {
        assert(device.kind == NativeDeviceKind::DrmRenderNode);
        assert(!device.path.empty());
    }

    // A memfd has no DRM producer; it must fail cleanly, not pick a random GPU.
    assert(!linux::dma_buf_device_provider().device_for_fd(fd));

    NativeBufDesc desc;
    desc.width = 4;
    desc.height = 4;
    desc.plane_count = 1;
    desc.planes[0].handle = NativeBufHandle{NativeBufKind::DMABuf, static_cast<uint64_t>(fd), 0};
    desc.planes[0].stride = 16;
    auto buffer = linux::DMABuf::adopt(desc, {fd, -1, -1, -1});
    assert(buffer);
    assert(!linux::resolve_dma_buf_device(*buffer.value()));

    printf("native_buf device unit: ok\n");
    return 0;
}
