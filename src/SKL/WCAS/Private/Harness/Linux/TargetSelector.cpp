#include <stdint.h>

#include <iterator>
#include <memory>
#include <string>
#include <utility>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Proxy/Linux/Conn.h"
#include "SKL/WCAS/Private/Harness/Linux/Session.h"
#include "SKL/WCAS/Private/Harness/Linux/FocusBackend.h"
#include "SKL/WCAS/Private/Harness/Linux/ControlledAppImpl.h"
#include "SKL/WCAS/Private/Compositor/Linux/X11.h"
#include "SKL/WCAS/Private/Harness/Linux/TargetSelector.h"


namespace WCAS_IMPL harness::linux {

using namespace compositor::linux;

namespace {

using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceRegistry;
using skl::abix::poly::InterfaceStatus;

skl::epcd::ErrorCode code(errc value) { return make_error_code(value); }

class TargetProvider {
public:
    explicit TargetProvider(SessionContext *state) noexcept
        : _state(state) {}

    [[nodiscard]] std::string name() const { return "auto-target"; }
    [[nodiscard]] bool available() const {
        if (!_state) return false;
        if (_state->transport == Transport::xwayland) return _state->bridge && _state->bridge->running();
        return _state->child > 0;
    }

    result<void> select(int32_t index) {
        if (!_state) return code(errc::unspecified);
        if (_state->transport == Transport::xwayland) return select_x11(index);
        if (_state->child <= 0) return code(errc::unspecified);
        int32_t current = 0;
        for (const auto &session : detail::sessions_for(_state->child, _state->match_regex)) {
            const auto windows = proxy::linux::list_windows(session);
            for (size_t i = 0; i < windows.size(); ++i) {
                if (current++ != index) continue;
                uint32_t surface = windows[i].surface_id;
                // Shell toplevels often carry no committed frame of their own;
                // resolve to the largest frameful surface in the same session.
                if (windows[i].width <= 0 || windows[i].height <= 0) {
                    const std::string want_app_id = windows[i].app_id.value_or("");
                    const std::string want_title = windows[i].title.value_or("");
                    int64_t best_area = -1;
                    int64_t fallback_area = -1;
                    uint32_t best = 0;
                    uint32_t fallback = 0;
                    for (const auto &candidate : windows) {
                        const int64_t area = static_cast<int64_t>(candidate.width) * candidate.height;
                        if (area <= 0) continue;
                        if (area > fallback_area) {
                            fallback_area = area;
                            fallback = candidate.surface_id;
                        }
                        const bool same = (want_app_id.empty() || candidate.app_id.value_or("") == want_app_id)
                                       && (want_title.empty() || candidate.title.value_or("") == want_title);
                        if (same && area > best_area) {
                            best_area = area;
                            best = candidate.surface_id;
                        }
                    }
                    if (best)
                        surface = best;
                    else if (fallback)
                        surface = fallback;
                }
                _state->session = session;
                _state->selected_target = TargetId{surface, TargetKind::WaylandSurface};
                {
                    std::lock_guard lock(session->data_mutex);
                    session->preferred_surface = surface;
                }
                if (_state->focus_runtime) (void)_state->focus_runtime->apply();
                // Re-apply the requested backend to the newly selected session.
                const bool supported = _state->backend == CaptureKind::SHM
                                    || _state->backend == CaptureKind::CLIENTBUF
                                    || _state->backend == CaptureKind::DMABUF
                                    || _state->backend == CaptureKind::KMS;
                session->backend_unsupported = !supported;
                session->capture_backend = static_cast<int32_t>(_state->backend);
                session->background_capture = supported && _state->backend == CaptureKind::DMABUF;
                return boost::outcome_v2::success();
            }
        }
        return code(errc::unspecified);
    }

    [[nodiscard]] uint32_t selected() const {
        if (!_state) return 0;
        if (_state->selected_target.kind == TargetKind::X11Window)
            return static_cast<uint32_t>(_state->selected_target.value);
        if (!_state->session) return 0;
        return _state->session->preferred_surface;
    }

    result<void> clear() {
        if (!_state) return code(errc::unspecified);
        _state->selected_target = TargetId{};
        if (!_state->session) return boost::outcome_v2::success();
        std::lock_guard lock(_state->session->data_mutex);
        _state->session->preferred_surface = 0;
        return boost::outcome_v2::success();
    }

    result<void> select_target(uint64_t value, uint32_t kind) {
        if (!_state || value == 0) return code(errc::unspecified);
        if (kind == static_cast<uint32_t>(TargetKind::X11Window)) return select_x11_target(value);
        if (kind != static_cast<uint32_t>(TargetKind::WaylandSurface)) return code(errc::feature_not_implemented);

        for (const auto &session : detail::sessions_for(_state->child, _state->match_regex)) {
            for (const auto &window : proxy::linux::list_windows(session)) {
                if (window.surface_id != value) continue;
                _state->session = session;
                _state->selected_target = TargetId{value, TargetKind::WaylandSurface};
                {
                    std::lock_guard lock(session->data_mutex);
                    session->preferred_surface = static_cast<uint32_t>(value);
                }
                if (_state->focus_runtime) (void)_state->focus_runtime->apply();
                const bool supported = _state->backend == CaptureKind::SHM
                                    || _state->backend == CaptureKind::CLIENTBUF
                                    || _state->backend == CaptureKind::DMABUF
                                    || _state->backend == CaptureKind::KMS;
                session->backend_unsupported = !supported;
                session->capture_backend = static_cast<int32_t>(_state->backend);
                session->background_capture = supported && _state->backend == CaptureKind::DMABUF;
                return boost::outcome_v2::success();
            }
        }
        return code(errc::unspecified);
    }

    [[nodiscard]] TargetId selected_target() const {
        if (!_state) return {};
        if (_state->selected_target.value != 0) return _state->selected_target;
        if (_state->session && _state->session->preferred_surface != 0)
            return TargetId{_state->session->preferred_surface, TargetKind::WaylandSurface};
        return {};
    }

private:
    result<void> select_x11(int32_t index) {
        if (!_state->bridge || !_state->bridge->running()) return code(errc::xwayland_bridge_failed);
        if (index < 0) {
            auto selected = x11_default_target(_state->bridge->display(), _state->bridge->xauthority());
            if (!selected) return code(errc::unspecified);
            return select_x11_target(selected.value().value);
        }
        const auto windows = list_x11_windows(_state->bridge->display(), _state->bridge->xauthority());
        if (!windows) return code(errc::unspecified);
        if (static_cast<size_t>(index) >= windows.value().size()) return code(errc::unspecified);
        return select_x11_target(windows.value()[static_cast<size_t>(index)].target.value);
    }

    result<void> select_x11_target(uint64_t value) {
        if (!_state->bridge || !_state->bridge->running()) return code(errc::xwayland_bridge_failed);
        const auto windows = list_x11_windows(_state->bridge->display(), _state->bridge->xauthority());
        if (!windows) return code(errc::unspecified);
        for (const auto &window : windows.value()) {
            if (window.target.value != value) continue;
            _state->selected_target = window.target;
            if (_state->focus_runtime) (void)_state->focus_runtime->apply();
            return boost::outcome_v2::success();
        }
        return code(errc::unspecified);
    }

    SessionContext *_state = nullptr;
};

const InterfaceMethod kMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, name, &TargetProvider::name),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, available, &TargetProvider::available),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, select, &TargetProvider::select),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, selected, &TargetProvider::selected),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, clear, &TargetProvider::clear),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, select_target, &TargetProvider::select_target),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(TargetSelectorTraits, selected_target, &TargetProvider::selected_target),
};

static_assert(std::size(kMethods) == TargetSelectorTraits::signatures.size());

constexpr auto kProviderType = skl::abix::model::canonical_type_id("skl::wcas::AutoTargetProvider");

InterfaceStatus register_target_provider(InterfaceRegistry<4> &registry) {
    return registry.add({TargetSelectorTraits::id, kProviderType, kMethods, static_cast<uint32_t>(std::size(kMethods)),
        TargetSelectorTraits::version, 0});
}

struct TargetRegistry {
    TargetRegistry() {
        if (register_target_provider(registry) != InterfaceStatus::ok) return;
    }
    InterfaceRegistry<4> registry;
};

const InterfaceRegistry<4> &target_registry() {
    static const TargetRegistry holder;
    return holder.registry;
}

}   // namespace

struct TargetRuntime::Impl {
    explicit Impl(SessionContext *state)
        : device(state) {
        const auto &registry = target_registry();
        (void)selector.bind(registry, &device, kProviderType);
    }

    TargetProvider device;
    TargetSelector selector;
};

TargetRuntime::TargetRuntime(SessionContext *state)
    : _impl(std::make_unique<Impl>(state)) {}
TargetRuntime::~TargetRuntime() = default;

result<void> TargetRuntime::select(int32_t index) {
    if (!_impl || !_impl->selector.valid()) return code(errc::feature_not_implemented);
    return _impl->selector.select(index);
}
uint32_t TargetRuntime::selected() const { return _impl && _impl->selector.valid() ? _impl->selector.selected() : 0; }
result<void> TargetRuntime::clear() {
    if (!_impl || !_impl->selector.valid()) return code(errc::feature_not_implemented);
    return _impl->selector.clear();
}
result<void> TargetRuntime::select_target(TargetId target) {
    if (!_impl || !_impl->selector.valid()) return code(errc::feature_not_implemented);
    return _impl->selector.select_target(target.value, static_cast<uint32_t>(target.kind));
}
TargetId TargetRuntime::selected_target() const {
    return _impl && _impl->selector.valid() ? _impl->selector.selected_target() : TargetId{};
}

}   // namespace harness::linux
