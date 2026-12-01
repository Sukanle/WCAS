// Contract tests for the public ABIX interfaces.
//
// Every provider below is a plain fake registered through the public
// InterfaceCatalog. The point is to prove that Capture, Controller, Window and
// Transport can be implemented independently of the concrete backends, and
// that an unimplemented capability fails explicitly instead of caching an
// unsafe slot.

#include <assert.h>
#include <stdio.h>
#include <stdint.h>

#include <chrono>
#include <iterator>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "SKL/WCAS/Capture.h"
#include "SKL/WCAS/Controller.h"
#include "SKL/WCAS/Error.h"
#include "SKL/WCAS/Frame.h"
#include "SKL/WCAS/Transport.h"
#include "SKL/WCAS/Window.h"

namespace capture_contract {

using namespace skl::wcas;
using skl::abix::model::TypeId;
using skl::abix::poly::interface_entry;
using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

struct FakeCapture {
    std::string app_id;
    std::string title;
    int captures = 0;
};

uint64_t fake_id(const void *) { return 7; }
std::string fake_name(const void *) { return "fake-shm"; }
bool fake_connected(const void *) { return true; }
CaptureKind fake_kind(const void *) { return CaptureKind::SHM; }
CaptureCapability fake_capabilities(const void *) { return CaptureCapability::SHM | CaptureCapability::WINDOWGEO; }

result<void> fake_set_target(void *self, std::string app_id, std::string title) {
    auto *capture = static_cast<FakeCapture *>(self);
    capture->app_id = std::move(app_id);
    capture->title = std::move(title);
    return boost::outcome_v2::success();
}

result<cv::Mat> fake_capture(const void *self) {
    auto *capture = const_cast<FakeCapture *>(static_cast<const FakeCapture *>(self));
    ++capture->captures;
    return cv::Mat{cv::Mat::zeros(4, 5, CV_8UC3)};
}

optional<cv::Size> fake_frame_size(const void *) { return cv::Size{5, 4}; }

// The member-entry macro needs member functions; wrap the free fake adapters
// in a class so the test exercises the same binding style as capture_source.cpp.
class FakeCaptureDevice {
public:
    uint64_t id() const { return fake_id(nullptr); }
    std::string name() const { return fake_name(nullptr); }
    bool connected() const { return fake_connected(nullptr); }
    CaptureKind kind() const { return fake_kind(nullptr); }
    CaptureCapability capabilities() const { return fake_capabilities(nullptr); }

    result<void> set_target(std::string app_id, std::string title) {
        return fake_set_target(&state_, std::move(app_id), std::move(title));
    }
    result<cv::Mat> capture() const { return fake_capture(&state_); }
    optional<cv::Size> frame_size() const { return fake_frame_size(nullptr); }

    FakeCapture state_;
};

const InterfaceMethod kDeviceInfoMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(CaptureInfoTraits, id, &FakeCaptureDevice::id),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(CaptureInfoTraits, name, &FakeCaptureDevice::name),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(CaptureInfoTraits, connected, &FakeCaptureDevice::connected),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(CaptureInfoTraits, kind, &FakeCaptureDevice::kind),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(CaptureInfoTraits, capabilities, &FakeCaptureDevice::capabilities),
};

const InterfaceMethod kDeviceSourceMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(CaptureSourceTraits, set_target, &FakeCaptureDevice::set_target),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(CaptureSourceTraits, capture, &FakeCaptureDevice::capture),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(CaptureSourceTraits, frame_size, &FakeCaptureDevice::frame_size),
};

constexpr TypeId kFakeType = skl::abix::model::canonical_type_id("test::FakeCaptureDevice");

void run() {
    InterfaceCatalog<4> registry;
    assert(registry.add({CaptureInfoTraits::id, kFakeType, kDeviceInfoMethods,
               static_cast<uint32_t>(std::size(kDeviceInfoMethods)), CaptureInfoTraits::version, 0})
           == InterfaceStatus::ok);
    assert(registry.add({CaptureSourceTraits::id, kFakeType, kDeviceSourceMethods,
               static_cast<uint32_t>(std::size(kDeviceSourceMethods)), CaptureSourceTraits::version, 0})
           == InterfaceStatus::ok);

    FakeCaptureDevice device;
    CaptureInfo info(registry, &device, kFakeType);
    CaptureSource source(registry, &device, kFakeType);
    assert(info.valid());
    assert(source.valid());
    assert(info.id() == 7);
    assert(info.name() == "fake-shm");
    assert(info.connected());
    assert(info.kind() == CaptureKind::SHM);
    assert((info.capabilities() & CaptureCapability::SHM) != CaptureCapability::UNKNOWN);

    assert(source.set_target(std::string("app"), std::string("title")).has_value());
    assert(device.state_.app_id == "app");
    assert(device.state_.title == "title");

    auto frame = source.capture();
    assert(frame.has_value());
    assert(frame.value().cols == 5);
    assert(frame.value().rows == 4);
    assert(device.state_.captures == 1);

    const auto size = source.frame_size();
    assert(size.has_value());
    assert(size->width == 5);
    assert(size->height == 4);

    // A type that did not register the contract must fail explicitly.
    constexpr TypeId unknown_type = skl::abix::model::canonical_type_id("test::UnknownCapture");
    CaptureSource missing(registry, &device, unknown_type);
    assert(!missing.valid());
    assert(missing.status() == InterfaceStatus::interface_not_found);
}

}   // namespace capture_contract

namespace controller_contract {

using namespace skl::wcas;
using skl::abix::model::TypeId;
using skl::abix::poly::interface_entry;
using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

struct FakeDevice {
    bool connected = true;
    int moves = 0;
    int clicks = 0;
    int keys = 0;
    int buttons = 0;
    std::string last_text;
};

DeviceKind fake_kind(const void *) { return DeviceKind::Gamepad; }
uint64_t fake_id(const void *) { return 42; }
std::string fake_name(const void *) { return "fake-gamepad"; }
DeviceCapability fake_capabilities(const void *) { return DeviceCapability::Gamepad | DeviceCapability::Rumble; }
bool fake_connected(const void *self) { return static_cast<const FakeDevice *>(self)->connected; }

result<void> fake_move(const void *self, cv::Point2d) {
    ++static_cast<FakeDevice *>(const_cast<void *>(self))->moves;
    return boost::outcome_v2::success();
}
result<void> fake_click(const void *self, cv::Point2d, PointerButton, uint64_t) {
    ++static_cast<FakeDevice *>(const_cast<void *>(self))->clicks;
    return boost::outcome_v2::success();
}
result<void> fake_scroll(const void *, cv::Point2d, cv::Point2i) { return boost::outcome_v2::success(); }
result<void> fake_abs_drag(const void *, cv::Point2d, cv::Point2d) { return boost::outcome_v2::success(); }
result<void> fake_rel_drag(const void *, cv::Point2d, cv::Point2d) { return boost::outcome_v2::success(); }
result<void> fake_press_drag(const void *, cv::Point2d, cv::Point2d, std::chrono::milliseconds) {
    return boost::outcome_v2::success();
}
result<void> fake_key(const void *self, std::string, std::chrono::milliseconds) {
    ++static_cast<FakeDevice *>(const_cast<void *>(self))->keys;
    return boost::outcome_v2::success();
}
result<void> fake_type_text(const void *self, std::string text) {
    static_cast<FakeDevice *>(const_cast<void *>(self))->last_text = std::move(text);
    return boost::outcome_v2::success();
}
result<void> fake_button(const void *self, uint32_t, bool) {
    ++static_cast<FakeDevice *>(const_cast<void *>(self))->buttons;
    return boost::outcome_v2::success();
}
result<void> fake_axis(const void *, uint32_t, double) { return boost::outcome_v2::success(); }
result<void> fake_rumble(const void *, double, double, std::chrono::milliseconds) {
    return boost::outcome_v2::success();
}

const InterfaceMethod kInfoMethods[] = {
    {          DeviceInfoTraits::signatures[DeviceInfoTraits::slots.id],           interface_entry(&fake_id),DeviceInfoTraits::slots.id,
     0                                      },
    {        DeviceInfoTraits::signatures[DeviceInfoTraits::slots.kind],         interface_entry(&fake_kind),
     DeviceInfoTraits::slots.kind, 0        },
    {        DeviceInfoTraits::signatures[DeviceInfoTraits::slots.name],         interface_entry(&fake_name),
     DeviceInfoTraits::slots.name, 0        },
    {DeviceInfoTraits::signatures[DeviceInfoTraits::slots.capabilities], interface_entry(&fake_capabilities),
     DeviceInfoTraits::slots.capabilities, 0},
    {   DeviceInfoTraits::signatures[DeviceInfoTraits::slots.connected],    interface_entry(&fake_connected),
     DeviceInfoTraits::slots.connected, 0   },
};

const InterfaceMethod kPointerMethods[] = {
    {      PointerControllerTraits::signatures[PointerControllerTraits::slots.move],       interface_entry(&fake_move),
     PointerControllerTraits::slots.move, 0      },
    {     PointerControllerTraits::signatures[PointerControllerTraits::slots.click],      interface_entry(&fake_click),
     PointerControllerTraits::slots.click, 0     },
    {    PointerControllerTraits::signatures[PointerControllerTraits::slots.scroll],     interface_entry(&fake_scroll),
     PointerControllerTraits::slots.scroll, 0    },
    {  PointerControllerTraits::signatures[PointerControllerTraits::slots.abs_drag],   interface_entry(&fake_abs_drag),
     PointerControllerTraits::slots.abs_drag, 0  },
    {  PointerControllerTraits::signatures[PointerControllerTraits::slots.rel_drag],   interface_entry(&fake_rel_drag),
     PointerControllerTraits::slots.rel_drag, 0  },
    {PointerControllerTraits::signatures[PointerControllerTraits::slots.press_drag], interface_entry(&fake_press_drag),
     PointerControllerTraits::slots.press_drag, 0},
};

const InterfaceMethod kKeyboardMethods[] = {
    {      KeyboardControllerTraits::signatures[KeyboardControllerTraits::slots.key],       interface_entry(&fake_key),
     KeyboardControllerTraits::slots.key, 0      },
    {KeyboardControllerTraits::signatures[KeyboardControllerTraits::slots.type_text], interface_entry(&fake_type_text),
     KeyboardControllerTraits::slots.type_text, 0},
};

const InterfaceMethod kGamepadMethods[] = {
    {GamepadControllerTraits::signatures[GamepadControllerTraits::slots.button], interface_entry(&fake_button),
     GamepadControllerTraits::slots.button, 0},
    {  GamepadControllerTraits::signatures[GamepadControllerTraits::slots.axis],   interface_entry(&fake_axis),
     GamepadControllerTraits::slots.axis, 0  },
    {GamepadControllerTraits::signatures[GamepadControllerTraits::slots.rumble], interface_entry(&fake_rumble),
     GamepadControllerTraits::slots.rumble, 0},
};

constexpr TypeId kFakeType = skl::abix::model::canonical_type_id("test::FakeDevice");

template<size_t N>
void add(InterfaceCatalog<8> &registry, skl::abix::poly::InterfaceId id, uint32_t version,
    const InterfaceMethod (&methods)[N]) {
    const auto status = registry.add({id, kFakeType, methods, static_cast<uint32_t>(N), version, 0});
    assert(status == InterfaceStatus::ok);
}

void run() {
    InterfaceCatalog<8> registry;
    add(registry, DeviceInfoTraits::id, DeviceInfoTraits::version, kInfoMethods);
    add(registry, PointerControllerTraits::id, PointerControllerTraits::version, kPointerMethods);
    add(registry, KeyboardControllerTraits::id, KeyboardControllerTraits::version, kKeyboardMethods);
    add(registry, GamepadControllerTraits::id, GamepadControllerTraits::version, kGamepadMethods);

    FakeDevice device;

    DeviceInfo info(registry, &device, kFakeType);
    assert(info.valid());
    assert(info.id() == 42);
    assert(info.kind() == DeviceKind::Gamepad);
    assert(info.name() == "fake-gamepad");
    assert((info.capabilities() & DeviceCapability::Gamepad) != DeviceCapability::Unknown);
    assert(info.connected());

    PointerController pointer(registry, &device, kFakeType);
    assert(pointer.valid());
    (void)pointer.move(cv::Point2d{1.0, 2.0});
    (void)pointer.click(cv::Point2d{1.0, 2.0}, PointerButton::left, 2);
    (void)pointer.press_drag(cv::Point2d{1.0, 2.0}, cv::Point2d{3.0, 4.0}, std::chrono::milliseconds{5});
    assert(device.moves == 1);
    assert(device.clicks == 1);

    KeyboardController keyboard(registry, &device, kFakeType);
    assert(keyboard.valid());
    (void)keyboard.key(std::string("ctrl+s"), std::chrono::milliseconds{5});
    (void)keyboard.type_text(std::string("hello"));
    assert(device.keys == 1);
    assert(device.last_text == "hello");

    GamepadController gamepad(registry, &device, kFakeType);
    assert(gamepad.valid());
    (void)gamepad.button(0, true);
    (void)gamepad.axis(1, 0.5);
    (void)gamepad.rumble(0.25, 0.75, std::chrono::milliseconds{10});
    assert(device.buttons == 1);

    // A provider that does not implement a capability is not callable through
    // it: binding fails instead of caching an unsafe slot.
    constexpr TypeId unknown_type = skl::abix::model::canonical_type_id("test::UnknownDevice");
    GamepadController missing(registry, &device, unknown_type);
    assert(!missing.valid());
    assert(missing.status() == InterfaceStatus::interface_not_found);
}

}   // namespace controller_contract

namespace window_contract {

using namespace skl::wcas;
using skl::abix::model::TypeId;
using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

class FakeWindowProvider {
public:
    std::string name() const { return "fake-window"; }
    bool connected() const { return true; }

    result<std::vector<WindowInfo>> list() const {
        WindowInfo first;
        first.app_id = "demo";
        first.title = "Demo Window";
        first.width = 1'280;
        first.height = 720;
        first.pid = 42;
        first.selected = true;
        first.origin = WindowOrigin::Toplevel;
        first.surface_id = 7;
        return boost::outcome_v2::success(std::vector<WindowInfo>{std::move(first)});
    }

    result<cv::Rect> find_by_pid(int32_t pid) const {
        if (pid != 42) return skl::wcas::from_std_errc(std::errc::invalid_argument);
        return cv::Rect{10, 20, 1'280, 720};
    }

    result<cv::Rect> find_by_size_and_title(int32_t width, int32_t height, std::string title) const {
        if (width != 1'280 || height != 720 || title != "Demo Window")
            return skl::wcas::from_std_errc(std::errc::invalid_argument);
        return cv::Rect{10, 20, 1'280, 720};
    }
};

const InterfaceMethod kEnumeratorMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(WindowEnumeratorTraits, name, &FakeWindowProvider::name),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(WindowEnumeratorTraits, connected, &FakeWindowProvider::connected),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(WindowEnumeratorTraits, list, &FakeWindowProvider::list),
};

const InterfaceMethod kResolverMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(WindowResolverTraits, name, &FakeWindowProvider::name),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(WindowResolverTraits, connected, &FakeWindowProvider::connected),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(WindowResolverTraits, find_by_pid, &FakeWindowProvider::find_by_pid),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(
        WindowResolverTraits, find_by_size_and_title, &FakeWindowProvider::find_by_size_and_title),
};

constexpr TypeId kFakeType = skl::abix::model::canonical_type_id("test::FakeWindowProvider");

void run() {
    InterfaceCatalog<4> registry;
    assert(registry.add({WindowEnumeratorTraits::id, kFakeType, kEnumeratorMethods,
               static_cast<uint32_t>(std::size(kEnumeratorMethods)), WindowEnumeratorTraits::version, 0})
           == InterfaceStatus::ok);
    assert(registry.add({WindowResolverTraits::id, kFakeType, kResolverMethods,
               static_cast<uint32_t>(std::size(kResolverMethods)), WindowResolverTraits::version, 0})
           == InterfaceStatus::ok);

    FakeWindowProvider provider;
    WindowEnumerator enumerator(registry, &provider, kFakeType);
    WindowResolver resolver(registry, &provider, kFakeType);
    assert(enumerator.valid());
    assert(resolver.valid());
    assert(enumerator.connected());
    assert(resolver.connected());

    auto windows = enumerator.list();
    assert(windows.has_value());
    assert(windows.value().size() == 1);
    assert(windows.value()[0].app_id == "demo");
    assert(windows.value()[0].title == "Demo Window");
    assert(windows.value()[0].width == 1'280);
    assert(windows.value()[0].height == 720);
    assert(windows.value()[0].selected);

    const auto by_pid = resolver.find_by_pid(42);
    assert(by_pid.has_value());
    assert(by_pid.value() == cv::Rect(10, 20, 1'280, 720));

    const auto by_title = resolver.find_by_size_and_title(1'280, 720, std::string("Demo Window"));
    assert(by_title.has_value());
    assert(by_title.value() == cv::Rect(10, 20, 1'280, 720));

    constexpr TypeId unknown_type = skl::abix::model::canonical_type_id("test::UnknownWindowProvider");
    WindowEnumerator missing(registry, &provider, unknown_type);
    assert(!missing.valid());
    assert(missing.status() == InterfaceStatus::interface_not_found);
}

}   // namespace window_contract

namespace transport_contract {

using namespace skl::wcas;
using skl::abix::model::TypeId;
using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

// Pins the reserved TransportBackend descriptor shape; it does not implement
// an X11 or platform backend.
class FakeTransport {
public:
    static std::string name() noexcept { return "fake-transport"; }
    static TransportKind kind() noexcept { return TransportKind::Custom; }
    static bool available() noexcept { return true; }
    static TransportCapability capabilities() noexcept {
        return TransportCapability::Capture | TransportCapability::WindowEnumeration;
    }
};

const InterfaceMethod kMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TransportBackendTraits, name, &FakeTransport::name),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TransportBackendTraits, kind, &FakeTransport::kind),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TransportBackendTraits, available, &FakeTransport::available),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TransportBackendTraits, capabilities, &FakeTransport::capabilities),
};

constexpr TypeId kFakeType = skl::abix::model::canonical_type_id("test::FakeTransport");

void run() {
    InterfaceCatalog<2> registry;
    assert(registry.add({TransportBackendTraits::id, kFakeType, kMethods, static_cast<uint32_t>(std::size(kMethods)),
               TransportBackendTraits::version, 0})
           == InterfaceStatus::ok);

    FakeTransport provider;
    TransportBackend backend(registry, &provider, kFakeType);
    assert(backend.valid());
    assert(backend.name() == "fake-transport");
    assert(backend.kind() == TransportKind::Custom);
    assert(backend.available());
    const auto caps = backend.capabilities();
    assert((caps & TransportCapability::Capture) == TransportCapability::Capture);
    assert((caps & TransportCapability::WindowEnumeration) == TransportCapability::WindowEnumeration);
    assert(static_cast<uint64_t>(caps & TransportCapability::Pointer) == 0);

    TargetId target{7, TargetKind::WaylandSurface};
    assert(target == (TargetId{7, TargetKind::WaylandSurface}));
    assert(target != (TargetId{7, TargetKind::X11Window}));
    SessionHandle session{1, TransportKind::Custom};
    assert(session.value == 1);
    LaunchSpec launch;
    launch.program = "demo";
    launch.args = {"--flag"};
    assert(launch.program == "demo" && launch.args.size() == 1);
    FrameDescriptor descriptor{};
    descriptor.width = 4;
    assert(descriptor.width == 4);

    constexpr TypeId unknown_type = skl::abix::model::canonical_type_id("test::UnknownTransport");
    TransportBackend missing(registry, &provider, unknown_type);
    assert(!missing.valid());
    assert(missing.status() == InterfaceStatus::interface_not_found);
}

}   // namespace transport_contract

int main() {
    capture_contract::run();
    controller_contract::run();
    window_contract::run();
    transport_contract::run();
    puts("interface contracts: ok");
    return 0;
}
