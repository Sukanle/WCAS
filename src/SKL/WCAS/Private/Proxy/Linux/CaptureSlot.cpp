#include <chrono>
#include <utility>

#include "SKL/WCAS/Private/Proxy/Linux/CaptureSlot.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Vulkan.h"

#include <fmt/base.h>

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

    bool active = false;
    const int sync_fd = export_dmabuf_sync_file(job.fd, &active);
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
    const bool ok = capture_dmabuf_plane(
        _job->fd, _job->width, _job->height, _job->stride, _job->modifier, _job->format, _job->offset, image);
    state_ = CaptureState::GpuComplete;
    if (!ok) {
        reset();
        return false;
    }
    _result = std::move(image);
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

optional<cv::Mat> CaptureSlot::take_result() {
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
