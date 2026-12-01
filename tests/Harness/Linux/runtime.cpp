// Runtime and capability-binding tests for the Linux/POSIX harness.
//
// The fake providers pin the ABIX contract of the capability runtimes
// (focus/health/target); the production section constructs every runtime over
// an empty SessionContext so a wrong method table shows up as
// feature_not_implemented before any real capture/window/input path is reached.
// Launch-strategy ordering and the X11 input provider surface are covered here
// as well: they are part of the same harness wiring, not separate subsystems.

#include <assert.h>
#include <stdio.h>
#include <stdint.h>

#include <iterator>
#include <string>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Harness/Linux/CaptureSource.h"
#include "SKL/WCAS/Private/Harness/Linux/FocusBackend.h"
#include "SKL/WCAS/Private/Harness/Linux/HealthMonitor.h"
#include "SKL/WCAS/Private/Harness/Linux/LaunchStrategy.h"
#include "SKL/WCAS/Private/Harness/Linux/SessionContext.h"
#include "SKL/WCAS/Private/Harness/Linux/TargetSelector.h"
#include "SKL/WCAS/Private/Harness/Linux/WindowSource.h"
#include "SKL/WCAS/Private/Harness/Linux/X11Input.h"

namespace focus_contract {

using namespace skl::wcas::impl::harness::linux;
using namespace skl::wcas;
using skl::abix::model::TypeId;
using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

class FakeFocus {
public:
    std::string name() const { return "fake-focus"; }
    bool available() const { return true; }
    result<void> set_allowed(bool value) {
        _allowed = value;
        return boost::outcome_v2::success();
    }
    bool allowed() const { return _allowed; }
    result<void> apply() {
        ++_applied;
        return boost::outcome_v2::success();
    }
    int applied() const { return _applied; }

private:
    bool _allowed = false;
    int _applied = 0;
};

const InterfaceMethod kMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(FocusBackendTraits, name, &FakeFocus::name),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(FocusBackendTraits, available, &FakeFocus::available),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(FocusBackendTraits, set_allowed, &FakeFocus::set_allowed),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(FocusBackendTraits, allowed, &FakeFocus::allowed),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(FocusBackendTraits, apply, &FakeFocus::apply),
};

constexpr TypeId kFakeType = skl::abix::model::canonical_type_id("test::FakeFocus");

void run() {
    InterfaceCatalog<2> registry;
    assert(registry.add({FocusBackendTraits::id, kFakeType, kMethods, static_cast<uint32_t>(std::size(kMethods)),
               FocusBackendTraits::version, 0})
           == InterfaceStatus::ok);

    FakeFocus provider;
    FocusBackend backend(registry, &provider, kFakeType);
    assert(backend.valid());
    assert(backend.name() == "fake-focus");
    assert(backend.available());
    assert(!backend.allowed());
    assert(backend.set_allowed(true).has_value());
    assert(backend.allowed());
    assert(provider.allowed());
    assert(backend.apply().has_value());
    assert(provider.applied() == 1);

    constexpr TypeId unknown_type = skl::abix::model::canonical_type_id("test::UnknownFocus");
    FocusBackend missing(registry, &provider, unknown_type);
    assert(!missing.valid());
    assert(missing.status() == InterfaceStatus::interface_not_found);
}

}   // namespace focus_contract

namespace health_contract {

using namespace skl::wcas::impl::harness::linux;
using namespace skl::wcas;
using skl::abix::model::TypeId;
using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

class FakeHealth {
public:
    std::string name() const { return "fake-health"; }
    bool available() const { return true; }
    bool alive() const { return alive_; }
    bool connected() const { return connected_; }
    uint64_t commit_count() const { return commits_; }
    uint64_t presented_frames() const { return presented_; }

    bool alive_ = true;
    bool connected_ = true;
    uint64_t commits_ = 12;
    uint64_t presented_ = 7;
};

const InterfaceMethod kMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, name, &FakeHealth::name),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, available, &FakeHealth::available),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, alive, &FakeHealth::alive),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, connected, &FakeHealth::connected),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, commit_count, &FakeHealth::commit_count),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, presented_frames, &FakeHealth::presented_frames),
};

constexpr TypeId kFakeType = skl::abix::model::canonical_type_id("test::FakeHealth");

void run() {
    InterfaceCatalog<2> registry;
    assert(registry.add({HealthMonitorTraits::id, kFakeType, kMethods, static_cast<uint32_t>(std::size(kMethods)),
               HealthMonitorTraits::version, 0})
           == InterfaceStatus::ok);

    FakeHealth provider;
    HealthMonitor health(registry, &provider, kFakeType);
    assert(health.valid());
    assert(health.name() == "fake-health");
    assert(health.available());
    assert(health.alive());
    assert(health.connected());
    assert(health.commit_count() == 12);
    assert(health.presented_frames() == 7);

    provider.alive_ = false;
    provider.connected_ = false;
    assert(!health.alive());
    assert(!health.connected());

    constexpr TypeId unknown_type = skl::abix::model::canonical_type_id("test::UnknownHealth");
    HealthMonitor missing(registry, &provider, unknown_type);
    assert(!missing.valid());
    assert(missing.status() == InterfaceStatus::interface_not_found);
}

}   // namespace health_contract

namespace target_contract {

using namespace skl::wcas::impl::harness::linux;
using namespace skl::wcas;
using skl::abix::model::TypeId;
using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

class FakeTarget {
public:
    std::string name() const { return "fake-target"; }
    bool available() const { return true; }
    result<void> select(int32_t index) {
        if (index != 1) return skl::wcas::from_std_errc(std::errc::invalid_argument);
        _selected = 77;
        return boost::outcome_v2::success();
    }
    uint32_t selected() const { return _selected; }
    result<void> clear() {
        _selected = 0;
        _target = {};
        return boost::outcome_v2::success();
    }
    result<void> select_target(uint64_t value, uint32_t kind) {
        _target = TargetId{value, static_cast<TargetKind>(kind)};
        _selected = static_cast<uint32_t>(value);
        return boost::outcome_v2::success();
    }
    TargetId selected_target() const { return _target; }

private:
    uint32_t _selected = 0;
    TargetId _target{};
};

const InterfaceMethod kMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, name, &FakeTarget::name),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, available, &FakeTarget::available),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, select, &FakeTarget::select),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, selected, &FakeTarget::selected),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, clear, &FakeTarget::clear),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, select_target, &FakeTarget::select_target),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, selected_target, &FakeTarget::selected_target),
};

constexpr TypeId kFakeType = skl::abix::model::canonical_type_id("test::FakeTarget");

void run() {
    InterfaceCatalog<2> registry;
    assert(registry.add({TargetSelectorTraits::id, kFakeType, kMethods, static_cast<uint32_t>(std::size(kMethods)),
               TargetSelectorTraits::version, 0})
           == InterfaceStatus::ok);

    FakeTarget provider;
    TargetSelector target(registry, &provider, kFakeType);
    assert(target.valid());
    assert(target.name() == "fake-target");
    assert(target.available());
    assert(target.selected() == 0);
    assert(target.select(1).has_value());
    assert(target.selected() == 77);
    assert(target.select_target(7, static_cast<uint32_t>(TargetKind::WaylandSurface)).has_value());
    assert(target.selected() == 7);
    assert(target.selected_target() == (TargetId{7, TargetKind::WaylandSurface}));
    assert(target.clear().has_value());
    assert(target.selected() == 0);
    assert(target.selected_target() == TargetId{});

    constexpr TypeId unknown_type = skl::abix::model::canonical_type_id("test::UnknownTarget");
    TargetSelector missing(registry, &provider, unknown_type);
    assert(!missing.valid());
    assert(missing.status() == InterfaceStatus::interface_not_found);
}

}   // namespace target_contract

namespace launch_contract {

using namespace skl::wcas::impl::harness::linux;
using namespace skl::wcas;

void run() {
    auto strategies = launch_strategies();
    assert(strategies.size() >= 2);
    assert(strategies[0].valid());
    assert(strategies[0].kind() == LaunchKind::Wayland);
    assert(!strategies[0].requires_x11());
    assert(strategies[0].priority() > 0);
    assert(strategies[1].valid());
    assert(strategies[1].kind() == LaunchKind::XWayland);
    assert(strategies[1].requires_x11());
    assert(strategies[0].priority() >= strategies[1].priority());
    assert(!strategies[0].name().empty());
}

}   // namespace launch_contract

namespace runtime_contract {

using namespace skl::wcas::impl::harness::linux;
using namespace skl::wcas;

void run() {
    SessionContext context;

    CaptureRuntime capture(&context);
    auto frame = capture.capture();
    assert(!frame.has_value());
    assert(frame.error() == skl::wcas::make_error_code(errc::frame_capture_failed));
    assert(!capture.frame_size().has_value());

    WindowRuntime windows(&context);
    auto list = windows.list();
    assert(list.has_value());
    assert(list.value().empty());

    FocusRuntime focus(&context);
    assert(focus.available());
    assert(focus.set_allowed(true).has_value());
    assert(focus.apply().has_value());

    HealthRuntime health(&context);
    assert(health.available());
    assert(health.commit_count() == 0);
    assert(health.presented_frames() == 0);

    TargetRuntime target(&context);
    auto selected = target.select(0);
    assert(!selected.has_value());
    assert(selected.error() == skl::wcas::make_error_code(errc::unspecified));
    assert(target.selected_target() == TargetId{});
}

}   // namespace runtime_contract

namespace x11_input_contract {

using namespace skl::wcas::impl::harness::linux;
using namespace skl::wcas;

void run() {
    assert(X11InputDevice::kind() == DeviceKind::KeyboardMouse);
    assert(X11InputDevice::id() == 1);
    assert(!X11InputDevice::name().empty());
    const auto caps = X11InputDevice::capabilities();
    assert((caps & DeviceCapability::Pointer) == DeviceCapability::Pointer);
    assert((caps & DeviceCapability::Keyboard) == DeviceCapability::Keyboard);

    X11InputDevice device(nullptr);
    assert(!device.connected());
    assert(!device.move(cv::Point2d{1, 2}).has_value());
}

}   // namespace x11_input_contract

int main() {
    focus_contract::run();
    health_contract::run();
    target_contract::run();
    launch_contract::run();
    runtime_contract::run();
    x11_input_contract::run();
    puts("harness runtime: ok");
    return 0;
}
