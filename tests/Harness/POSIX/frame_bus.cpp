// FrameBus fan-out/backpressure test. Uses the internal bus header so the
// threading and queue policy are exercised, not just the ABIX contract.
#include <assert.h>
#include <stdio.h>
#include <stdint.h>

#include <chrono>
#include <condition_variable>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <opencv2/core.hpp>

#include "SKL/WCAS/Private/Harness/POSIX/FrameBus.h"
#include "SKL/WCAS/Private/Harness/POSIX/NativeFrame.h"
#include "SKL/WCAS/Private/NativeBuf/Linux/DMABuf.h"

using namespace skl::wcas::impl::harness::posix;

namespace {

using namespace skl::wcas;
using skl::abix::model::TypeId;
using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

class FakeSink {
public:
    explicit FakeSink(int sleep_ms = 0, bool retain = false)
        : _sleep_ms(sleep_ms)
        , _retain(retain) {}

    SinkStatus on_frame(const FrameView *view) {
        {
            std::lock_guard lock(_mutex);
            ++_frames;
            _last_sequence = view->sequence;
            _last_width = view->width;
            _last_height = view->height;
            _last_stride = view->stride;
            _last_format = view->format;
        }
        if (_retain && view->owner != nullptr && view->retain != nullptr) {
            view->retain(view->owner);
            _retained = *view;
        }
        _cv.notify_all();
        if (_sleep_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(_sleep_ms));
        return SinkStatus::Accepted;
    }

    SinkStatus on_state(const FrameState *state) {
        {
            std::lock_guard lock(_mutex);
            ++_states;
            _last_state = *state;
        }
        _cv.notify_all();
        return SinkStatus::Accepted;
    }

    SinkStatus on_error(int32_t code, std::string) {
        {
            std::lock_guard lock(_mutex);
            ++_errors;
            _last_error = code;
        }
        _cv.notify_all();
        return SinkStatus::Accepted;
    }

    bool wait_for_frames(int count, std::chrono::milliseconds timeout) {
        std::unique_lock lock(_mutex);
        return _cv.wait_for(lock, timeout, [this, count] { return _frames >= count; });
    }

    int frames() const {
        std::lock_guard lock(_mutex);
        return _frames;
    }
    uint64_t last_sequence() const {
        std::lock_guard lock(_mutex);
        return _last_sequence;
    }

    FrameView retained() const {
        std::lock_guard lock(_mutex);
        return _retained;
    }

    int states() const {
        std::lock_guard lock(_mutex);
        return _states;
    }
    int errors() const {
        std::lock_guard lock(_mutex);
        return _errors;
    }
    int last_error() const {
        std::lock_guard lock(_mutex);
        return _last_error;
    }

private:
    int _sleep_ms = 0;
    bool _retain = false;
    FrameView _retained;
    mutable std::mutex _mutex;
    std::condition_variable _cv;
    int _frames = 0;
    int _states = 0;
    int _errors = 0;
    int _last_error = 0;
    FrameState _last_state;
    uint64_t _last_sequence = 0;
    int32_t _last_width = 0;
    int32_t _last_height = 0;
    int32_t _last_stride = 0;
    uint32_t _last_format = 0;
};

const InterfaceMethod kSinkMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(FrameSinkTraits, on_frame, &FakeSink::on_frame),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(FrameSinkTraits, on_state, &FakeSink::on_state),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(FrameSinkTraits, on_error, &FakeSink::on_error),
};

constexpr TypeId kFakeSinkType = skl::abix::model::canonical_type_id("test::FakeFrameSink");

FrameSink make_sink(InterfaceCatalog<2> &registry, FakeSink &provider) {
    const auto status = registry.add({FrameSinkTraits::id, kFakeSinkType, kSinkMethods,
        static_cast<uint32_t>(std::size(kSinkMethods)), FrameSinkTraits::version, 0});
    assert(status == InterfaceStatus::ok);
    FrameSink sink(registry, &provider, kFakeSinkType);
    assert(sink.valid());
    return sink;
}

cv::Mat make_frame(int value) { return cv::Mat(4, 5, CV_8UC3, cv::Scalar(value, value, value)); }

std::shared_ptr<const skl::wcas::impl::native_buf::NativeBuf> make_native_surface() {
    using namespace skl::wcas::impl::native_buf;
    const int fd = ::memfd_create("wcas-frame-bus-native", MFD_CLOEXEC);
    assert(fd >= 0);
    assert(::ftruncate(fd, 4'096) == 0);

    NativeBufDesc desc;
    desc.width = 5;
    desc.height = 4;
    desc.plane_count = 1;
    desc.planes[0].stride = 20;
    auto surface = skl::wcas::impl::native_buf::linux::DMABuf::adopt(desc, {fd, -1, -1, -1});
    assert(surface);
    return surface.value();
}

}   // namespace

int main() {
    // LatestOnly coalesces a burst while the sink is busy.
    {
        InterfaceCatalog<2> registry;
        FakeSink provider(30);
        auto sink = make_sink(registry, provider);
        FrameBus bus;
        SinkPolicy policy;
        policy.overflow = SinkOverflow::LatestOnly;
        auto id = bus.attach(std::move(sink), policy);
        assert(id.has_value());
        for (int i = 0; i < 4; ++i)
            bus.publish(make_frame(i));
        assert(provider.wait_for_frames(1, std::chrono::milliseconds(500)));
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        const auto stats = bus.stats(id.value());
        assert(stats.has_value());
        assert(stats->received == 4);
        assert(stats->delivered >= 1);
        assert(stats->dropped >= 1);
        assert(provider.last_sequence() == 4);
        bus.detach(id.value());
        bus.close();
    }

    // DropOldest keeps the newest frames in a bounded queue.
    {
        InterfaceCatalog<2> registry;
        FakeSink provider(20);
        auto sink = make_sink(registry, provider);
        FrameBus bus;
        SinkPolicy policy;
        policy.overflow = SinkOverflow::DropOldest;
        policy.capacity = 1;
        auto id = bus.attach(std::move(sink), policy);
        assert(id.has_value());
        for (int i = 0; i < 4; ++i)
            bus.publish(make_frame(i));
        assert(provider.wait_for_frames(1, std::chrono::milliseconds(500)));
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        const auto stats = bus.stats(id.value());
        assert(stats.has_value());
        assert(stats->received == 4);
        assert(stats->dropped >= 1);
        bus.close();
    }

    // A sink may retain a frame beyond the callback and release it later.
    {
        InterfaceCatalog<2> registry;
        FakeSink provider(0, true);
        auto sink = make_sink(registry, provider);
        FrameBus bus;
        SinkPolicy policy;
        policy.overflow = SinkOverflow::LatestOnly;
        auto id = bus.attach(std::move(sink), policy);
        assert(id.has_value());
        bus.publish(make_frame(7));
        assert(provider.wait_for_frames(1, std::chrono::milliseconds(500)));
        const auto retained = provider.retained();
        assert(retained.data != nullptr);
        assert(retained.owner != nullptr);
        bus.close();
        // The retained handle keeps the frame alive after the bus is closed.
        assert(retained.data[0] == 7);
        assert(native_buffer(retained) == nullptr);
        retained.release(retained.owner);
    }

    // A native surface travels with the frame and stays valid for the retained
    // handle, so a GPU consumer can read the same buffer after the callback.
    {
        InterfaceCatalog<2> registry;
        FakeSink provider(0, true);
        auto sink = make_sink(registry, provider);
        FrameBus bus;
        SinkPolicy policy;
        policy.overflow = SinkOverflow::LatestOnly;
        auto id = bus.attach(std::move(sink), policy);
        assert(id.has_value());

        const auto surface = make_native_surface();
        const auto *expected = surface.get();
        bus.publish(make_frame(9), surface);
        assert(provider.wait_for_frames(1, std::chrono::milliseconds(500)));
        const auto retained = provider.retained();
        assert(retained.native_buffer == expected);
        assert(native_buffer(retained) == expected);
        assert(native_buffer(retained)->desc().width == 5);
        assert(native_buffer(retained)->desc().height == 4);

        bus.close();
        // The retained native buffer is still owned by the frame handle.
        assert(native_buffer(retained) == expected);
        assert(native_buffer(retained)->valid());
        retained.release(retained.owner);
    }

    // Control events are delivered on the sink worker, preserving the same
    // thread model as frames.
    {
        InterfaceCatalog<2> registry;
        FakeSink provider;
        auto sink = make_sink(registry, provider);
        FrameBus bus;
        auto id = bus.attach(std::move(sink), {});
        assert(id.has_value());
        bus.publish_state(640, 480);
        bus.publish_error(9, "capture failed");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        assert(provider.states() == 1);
        assert(provider.errors() == 1);
        assert(provider.last_error() == 9);
        bus.close();
    }

    // Two fast sinks can share one dispatcher; both still receive the frame.
    {
        InterfaceCatalog<2> registry_a;
        InterfaceCatalog<2> registry_b;
        FakeSink provider_a;
        FakeSink provider_b;
        auto sink_a = make_sink(registry_a, provider_a);
        auto sink_b = make_sink(registry_b, provider_b);
        FrameBus bus;
        SinkPolicy policy;
        policy.execution = SinkExecution::SharedDispatcher;
        auto id_a = bus.attach(std::move(sink_a), policy);
        auto id_b = bus.attach(std::move(sink_b), policy);
        assert(id_a.has_value() && id_b.has_value());
        bus.publish(make_frame(3));
        assert(provider_a.wait_for_frames(1, std::chrono::milliseconds(500)));
        assert(provider_b.wait_for_frames(1, std::chrono::milliseconds(500)));
        assert(provider_a.frames() == 1);
        assert(provider_b.frames() == 1);
        bus.detach(id_a.value());
        bus.detach(id_b.value());
        bus.close();
    }

    // A sink that did not register the contract fails attach explicitly.
    {
        InterfaceCatalog<2> registry;
        FakeSink provider;
        const auto status = registry.add({FrameSinkTraits::id, kFakeSinkType, kSinkMethods,
            static_cast<uint32_t>(std::size(kSinkMethods)), FrameSinkTraits::version, 0});
        assert(status == InterfaceStatus::ok);
        constexpr TypeId unknown_type = skl::abix::model::canonical_type_id("test::UnknownFrameSink");
        FrameSink missing(registry, &provider, unknown_type);
        assert(!missing.valid());
        FrameBus bus;
        assert(!bus.attach(std::move(missing), {}).has_value());
    }

    puts("frame bus: ok");
    return 0;
}
