#pragma once

#include <stdint.h>

#include <chrono>
#include <memory>
#include <utility>

#include <unistd.h>

#include <opencv2/core.hpp>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/Proxy/Linux/CaptureSnapshot.h"
#include "SKL/WCAS/Private/Proxy/Linux/Reactor.h"

namespace WCAS_IMPL proxy::linux {

/// State of a single capture slot.
enum class CaptureState {
    /// Ready for a new capture.
    Free,
    /// DMA-BUF acquired, waiting for the producer sync_file to signal.
    WaitingProducer,
    /// Vulkan copy submitted, waiting for the GPU.
    Submitted,
    /// GPU copy complete, ready for CPU readback.
    GpuComplete,
    /// Snapshot ready for consumption.
    CpuProcessing,
};

/// A capture job: one committed DMA-BUF plane plus its geometry. Owns its
/// duplicated plane fd for as long as it exists.
struct CaptureJob {
    int fd = -1;
    int32_t width = 0;
    int32_t height = 0;
    uint32_t format = 0;
    uint64_t modifier = 0;
    uint32_t stride = 0;
    uint32_t offset = 0;
    uint64_t generation = 0;
    /// When set, the slot captures from this native surface instead of the
    /// legacy single-plane fields above. The job keeps the buffer alive.
    std::shared_ptr<const native_buf::NativeBuf> surface;

    CaptureJob() = default;
    CaptureJob(CaptureJob &&other) noexcept
        : fd(other.fd)
        , width(other.width)
        , height(other.height)
        , format(other.format)
        , modifier(other.modifier)
        , stride(other.stride)
        , offset(other.offset)
        , generation(other.generation)
        , surface(std::move(other.surface)) {
        other.fd = -1;
    }
    CaptureJob &operator=(CaptureJob &&other) noexcept {
        if (this != &other) {
            if (fd >= 0) ::close(fd);
            fd = other.fd;
            width = other.width;
            height = other.height;
            format = other.format;
            modifier = other.modifier;
            stride = other.stride;
            offset = other.offset;
            generation = other.generation;
            surface = std::move(other.surface);
            other.fd = -1;
        }
        return *this;
    }
    CaptureJob(const CaptureJob &) = delete;
    CaptureJob &operator=(const CaptureJob &) = delete;
    ~CaptureJob() {
        if (fd >= 0) ::close(fd);
    }
};

/// One of the three capture pipeline slots. The GPU copy runs synchronously inside `submit()` because
/// the C++ readback path shares a single Vulkan device; the slot still owns its
/// lifecycle so several captures can be in flight across the event loop.
class CaptureSlot {
public:
    explicit CaptureSlot(int index);
    ~CaptureSlot();
    CaptureSlot(const CaptureSlot &) = delete;
    CaptureSlot &operator=(const CaptureSlot &) = delete;
    CaptureSlot(CaptureSlot &&other) noexcept
        : _index(other._index)
        , state_(other.state_)
        , _job(std::move(other._job))
        , _sync_fd(other._sync_fd)
        , _result(std::move(other._result))
        , _tick_start(other._tick_start) {
        other._sync_fd = -1;
        other.state_ = CaptureState::Free;
    }
    CaptureSlot &operator=(CaptureSlot &&other) noexcept {
        if (this != &other) {
            cleanup();
            _index = other._index;
            state_ = other.state_;
            _job = std::move(other._job);
            _sync_fd = other._sync_fd;
            _result = std::move(other._result);
            _tick_start = other._tick_start;
            other._sync_fd = -1;
            other.state_ = CaptureState::Free;
        }
        return *this;
    }

    [[nodiscard]] int index() const { return _index; }
    [[nodiscard]] CaptureState state() const { return state_; }
    [[nodiscard]] bool is_free() const { return state_ == CaptureState::Free; }
    [[nodiscard]] uint64_t sync_key() const { return key_sync_file_base + static_cast<uint64_t>(_index); }
    [[nodiscard]] int sync_fd() const { return _sync_fd; }

    /// Take ownership of `job` and export its producer fence. Returns true when
    /// the caller must register `sync_fd()` with the reactor; false when the
    /// fence was already signaled and `submit()` can run immediately.
    bool start(CaptureJob job);
    /// Import + GPU copy + readback, leaving the slot in CpuProcessing.
    bool submit();
    /// Reset a slot stuck in WaitingProducer/Submitted for too long.
    bool check_timeout();
    optional<CaptureSnapshot> take_result();
    void reset();

private:
    void cleanup();

    int _index = 0;
    CaptureState state_ = CaptureState::Free;
    optional<CaptureJob> _job;
    int _sync_fd = -1;
    optional<CaptureSnapshot> _result;
    std::chrono::steady_clock::time_point _tick_start{};
};

}   // namespace proxy::linux
