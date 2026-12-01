#include <stdint.h>

#include <memory>
#include <string>
#include <vector>
#include <utility>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Geometry/Lookup.h"
#include "SKL/WCAS/Private/Proxy/Linux/Conn.h"
#include "SKL/WCAS/Private/Proxy/Linux/Input.h"
#include "SKL/WCAS/Private/Compositor/Linux/X11.h"
#include "SKL/WCAS/Private/Harness/Linux/Session.h"
#include "SKL/WCAS/Private/Harness/Linux/WindowSource.h"

namespace WCAS_IMPL harness::linux {

using namespace geometry;
using namespace compositor::linux;

namespace {

using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

skl::epcd::ErrorCode code(errc value) { return make_error_code(value); }

result<std::vector<WindowInfo>> native_windows(SessionContext *state) {
    std::vector<WindowInfo> out;
    if (!state || state->child <= 0) return boost::outcome_v2::success(std::move(out));
    for (const auto &session : detail::sessions_for(state->child, state->match_regex)) {
        const bool active = session == state->session;
        const uint32_t active_surface =
            active ? (session->preferred_surface ? session->preferred_surface : proxy::linux::target_surface(session))
                   : 0;
        for (const auto &window : proxy::linux::list_windows(session)) {
            WindowInfo info;
            info.app_id = window.app_id.value_or("");
            info.title = window.title.value_or("");
            info.width = window.width;
            info.height = window.height;
            info.pid = static_cast<int32_t>(session->owner_pid);
            info.origin = static_cast<WindowOrigin>(window.origin);
            info.surface_id = window.surface_id;
            info.target = TargetId{window.surface_id, TargetKind::WaylandSurface};
            info.selected = active && active_surface == window.surface_id;
            out.push_back(std::move(info));
        }
    }
    return boost::outcome_v2::success(std::move(out));
}

// The only provider registered for the window contracts in this phase. It
// selects the native proxy or X11 enumeration from the app's transport; future
// providers can replace either capability independently.
class AutoWindowProvider {
public:
    explicit AutoWindowProvider(SessionContext *state) noexcept
        : _state(state) {}

    // WindowEnumerator
    [[nodiscard]] std::string name() const { return "auto-window"; }
    [[nodiscard]] bool connected() const;
    [[nodiscard]] result<std::vector<WindowInfo>> list() const;

    // WindowResolver
    [[nodiscard]] result<cv::Rect> find_by_pid(int32_t pid) const;
    [[nodiscard]] result<cv::Rect> find_by_size_and_title(int32_t width, int32_t height, std::string title) const;

private:
    SessionContext *_state = nullptr;
};

bool AutoWindowProvider::connected() const {
    if (!_state) return false;
    if (_state->transport == Transport::xwayland) return _state->bridge && _state->bridge->running();
    return _state->child > 0;
}

result<std::vector<WindowInfo>> AutoWindowProvider::list() const {
    if (!_state) return code(errc::unspecified);
    if (_state->transport != Transport::xwayland) return native_windows(_state);
    if (!_state->bridge || !_state->bridge->running()) return code(errc::xwayland_bridge_failed);
    auto windows = list_x11_windows(_state->bridge->display(), _state->bridge->xauthority());
    if (!windows) return windows.error();
    for (auto &window : windows.value())
        window.selected = window.target == _state->selected_target;
    return windows;
}

result<cv::Rect> AutoWindowProvider::find_by_pid(int32_t pid) const {
    if (pid <= 0) return code(errc::unspecified);
    const auto rect = find_window(pid);
    if (!rect.has_value()) return code(errc::unspecified);
    return *rect;
}

result<cv::Rect> AutoWindowProvider::find_by_size_and_title(int32_t width, int32_t height, std::string title) const {
    if (width <= 0 || height <= 0) return code(errc::unspecified);
    const optional<std::string_view> title_view = title.empty() ? std::nullopt : optional<std::string_view>(title);
    const auto rect = find_window(cv::Size{width, height}, title_view);
    if (!rect.has_value()) return code(errc::unspecified);
    return *rect;
}

#define SKL_WCAS_AWP_BIND_WINDOW_ENUMERATOR_LIST(X)            \
    X(WindowEnumeratorTraits, name, &AutoWindowProvider::name) \
    X(WindowEnumeratorTraits, list, &AutoWindowProvider::list) \
    X(WindowEnumeratorTraits, connected, &AutoWindowProvider::connected)

SKL_ABIX_INTERFACE_MEMBER_TABLE(WindowEnumerator, SKL_WCAS_AWP_BIND_WINDOW_ENUMERATOR_LIST)

#define SKL_WCAS_AWP_BIND_WINDOW_RESOLVER(X)                               \
    X(WindowResolverTraits, name, &AutoWindowProvider::name)               \
    X(WindowResolverTraits, connected, &AutoWindowProvider::connected)     \
    X(WindowResolverTraits, find_by_pid, &AutoWindowProvider::find_by_pid) \
    X(WindowResolverTraits, find_by_size_and_title, &AutoWindowProvider::find_by_size_and_title)

SKL_ABIX_INTERFACE_MEMBER_TABLE(WindowResolver, SKL_WCAS_AWP_BIND_WINDOW_RESOLVER)

static_assert(std::size(WindowEnumeratorMethods) == WindowEnumeratorTraits::signatures.size());
static_assert(std::size(WindowResolverMethods) == WindowResolverTraits::signatures.size());

constexpr auto kAutoWindowType = skl::abix::model::canonical_type_id("skl::wcas::AutoWindowProvider");

skl::abix::Status register_window_provider(InterfaceCatalog<4> &registry) {
    skl::abix::Status status = registry.add(SKL_ABIX_INTERFACE_IMPLEMENTATION(WindowEnumerator, kAutoWindowType, 0));
    if (status != InterfaceStatus::ok) return status;
    return registry.add(SKL_ABIX_INTERFACE_IMPLEMENTATION(WindowResolver, kAutoWindowType, 0));
}

struct WindowRegistry {
    WindowRegistry() {
        if (register_window_provider(registry) != InterfaceStatus::ok) return;
    }
    InterfaceCatalog<4> registry;
};

const InterfaceCatalog<4> &window_registry() {
    static const WindowRegistry holder;
    return holder.registry;
}

}   // namespace

struct WindowRuntime::Impl {
    explicit Impl(SessionContext *state)
        : device(state) {
        const auto &registry = window_registry();
        (void)enumerator.bind(registry, &device, kAutoWindowType);
        (void)resolver.bind(registry, &device, kAutoWindowType);
    }

    AutoWindowProvider device;
    WindowEnumerator enumerator;
    WindowResolver resolver;
};

WindowRuntime::WindowRuntime(SessionContext *state)
    : _impl(std::make_unique<Impl>(state)) {}
WindowRuntime::~WindowRuntime() = default;

result<std::vector<WindowInfo>> WindowRuntime::list() const {
    if (!_impl || !_impl->enumerator.valid()) return code(errc::feature_not_implemented);
    return _impl->enumerator.list();
}

result<cv::Rect> WindowRuntime::find_by_pid(int32_t pid) const {
    if (!_impl || !_impl->resolver.valid()) return code(errc::feature_not_implemented);
    return _impl->resolver.find_by_pid(pid);
}

result<cv::Rect> WindowRuntime::find_by_size_and_title(int32_t width, int32_t height, std::string title) const {
    if (!_impl || !_impl->resolver.valid()) return code(errc::feature_not_implemented);
    return _impl->resolver.find_by_size_and_title(width, height, std::move(title));
}

}   // namespace harness::linux
