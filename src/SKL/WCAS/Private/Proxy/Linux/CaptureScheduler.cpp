#include <utility>
#include <algorithm>

#include <fmt/std.h>

#include "SKL/WCAS/Private/Debug.h"
#include "SKL/WCAS/Private/Proxy/Linux/Reactor.h"
#include "SKL/WCAS/Private/Proxy/Linux/CaptureScheduler.h"

namespace WCAS_IMPL proxy::linux {

CaptureScheduler::CaptureScheduler() {
    _slots.reserve(kSlotCount);
    for (int i = 0; i < kSlotCount; ++i)
        _slots.emplace_back(i);
}

CaptureScheduler::~CaptureScheduler() = default;

std::vector<CaptureState> CaptureScheduler::slot_states() const {
    std::vector<CaptureState> states;
    states.reserve(_slots.size());
    for (const auto &slot : _slots)
        states.push_back(slot.state());
    return states;
}

bool CaptureScheduler::has_free_slot() const {
    // for (const auto &slot : slots_)
    //     if (slot.is_free()) return true;
    // return false;
    return std::ranges::any_of(_slots, [](decltype(_slots)::const_reference e) { return e.is_free(); });
}

bool CaptureScheduler::has_submitted() const {
    // for (const auto &slot : slots_) {
    //     if (slot.state() == CaptureState::Submitted) return true;
    // }
    // return false;
    return std::ranges::any_of(
        _slots, [](decltype(_slots)::const_reference e) { return e.state() == CaptureState::Submitted; });
}

bool CaptureScheduler::on_timer_tick(CaptureJob job, Reactor &reactor) {
    for (auto &slot : _slots) {
        if (!slot.is_free()) continue;
        const int index = slot.index();
        const bool pending = slot.start(std::move(job));
        if (pending) {
            if (!reactor.add_fd_oneshot(slot.sync_key(), slot.sync_fd())) {
                slot.reset();
                return false;
            }
        } else {
            // Fence already signaled: submit and complete immediately.
            if (slot.submit()) {
                _latest_completed = index;
                ++_total_completed;
            }
        }
        ++_total_captures;
        return true;
    }
    // All slots busy: drop this tick (latest-frame policy).
    debug_trace(DebugCategory::Capture, "capture: all slots busy, tick dropped");
    return false;
}

bool CaptureScheduler::on_sync_ready(int slot_index) {
    if (slot_index < 0 || slot_index >= static_cast<int>(_slots.size())) return false;
    auto &slot = _slots[slot_index];
    if (slot.state() != CaptureState::WaitingProducer) return true;
    if (!slot.submit()) return false;
    _latest_completed = slot_index;
    ++_total_completed;
    return true;
}

int CaptureScheduler::check_timeouts() {
    int reset_count = 0;
    for (int i = 0; i < static_cast<int>(_slots.size()); ++i) {
        if (_slots[i].check_timeout()) {
            if (_latest_completed == i) _latest_completed.reset();
            ++reset_count;
            debug_trace(DebugCategory::Capture, fmt::format("capture: slot {} timed out and was reset", i));
        }
    }
    return reset_count;
}

optional<CaptureSnapshot> CaptureScheduler::take_latest_snapshot() {
    if (!_latest_completed.has_value()) return std::nullopt;
    auto result = _slots[*_latest_completed].take_result();
    if (result.has_value()) _latest_completed.reset();
    return result;
}

}   // namespace proxy::linux
