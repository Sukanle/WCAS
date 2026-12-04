#include <chrono>
#include <string>
#include <utility>

#include <fmt/base.h>

#include "SKL/WCAS/Private/Proxy/Linux/CaptureSlot.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Adapter.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Vulkan.h"

namespace WCAS_IMPL proxy::linux {
namespace {

constexpr auto waiting_producer_timeout = std::chrono::seconds(2);
constexpr auto submitted_timeout = std::chrono::seconds(5);

}   // namespace

CaptureSlot::CaptureSlot(int index)
    : _index(index) {}

CaptureSlot::~CaptureSlot() { cleanup(); }

bool CaptureSlot::start(CaptureJob job) {
    if (state_ != CaptureState::Free) return false;

    int fd = job.fd;
    if (fd < 0 && job.surface) {
        const native_buf::NativeBufHandle handle = job.surface->handle(0);
        if (handle.kind == native_buf::NativeBufKind::DMABuf && handle.value <= INT32_MAX)
            fd = static_cast<int>(handle.value);
    }

    bool active = false;
    const int sync_fd = export_dmabuf_sync_file(fd, &active);
    _job = std::move(job);
    _tick_start = std::chrono::steady_clock::now();

    if (sync_fd >= 0 && active) {
        _sync_fd = sync_fd;
        state_ = CaptureState::WaitingProducer;
        return true;
    }
    // No producer fence to wait on: the caller submits immediately.
    if (sync_fd >= 0) ::close(sync_fd);
    return false;
}

bool CaptureSlot::submit() {
    if (!_job.has_value()) return false;
    state_ = CaptureState::Submitted;

    cv::Mat image;
    std::string backend;
    bool ok = false;
    if (_job->surface)
        ok = capture_native(*_job->surface, image, &backend);
    else
        ok = capture_dmabuf_plane(_job->fd, _job->width, _job->height, _job->stride, _job->modifier, _job->format,
            _job->offset, image, &backend);
    state_ = CaptureState::GpuComplete;
    if (!ok) {
        reset();
        return false;
    }
    _result = CaptureSnapshot{std::move(image), _job->surface, std::move(backend)};
    state_ = CaptureState::CpuProcessing;
    return true;
}

bool CaptureSlot::check_timeout() {
    if (state_ != CaptureState::WaitingProducer && state_ != CaptureState::Submitted) return false;
    const auto timeout = state_ == CaptureState::WaitingProducer ? waiting_producer_timeout : submitted_timeout;
    if (std::chrono::steady_clock::now() - _tick_start < timeout) return false;
    reset();
    return true;
}

optional<CaptureSnapshot> CaptureSlot::take_result() {
    if (state_ != CaptureState::CpuProcessing) return std::nullopt;
    auto result = std::move(_result);
    _result.reset();
    cleanup();
    state_ = CaptureState::Free;
    return result;
}

void CaptureSlot::reset() {
    cleanup();
    state_ = CaptureState::Free;
}

void CaptureSlot::cleanup() {
    _job.reset();
    if (_sync_fd >= 0) {
        ::close(_sync_fd);
        _sync_fd = -1;
    }
}

}   // namespace proxy::linux
