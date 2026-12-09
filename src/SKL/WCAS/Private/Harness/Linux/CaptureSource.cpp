#include <stdint.h>

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include <fmt/base.h>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Capture/Fallback.h"
#include "SKL/WCAS/Private/Capture/Linux/Backends.h"
#include "SKL/WCAS/Private/Capture/Linux/KMS.h"
#include "SKL/WCAS/Private/Geometry/Lookup.h"
#include "SKL/WCAS/Private/Compositor/Linux/X11.h"
#include "SKL/WCAS/Private/Proxy/Linux/Conn.h"
#include "SKL/WCAS/Private/Proxy/Linux/Input.h"
#include "SKL/WCAS/Private/Harness/Linux/CaptureSource.h"
#include "SKL/WCAS/Private/Harness/Linux/ControlledAppImpl.h"

namespace WCAS_IMPL harness::linux {

using namespace capture;
using namespace capture::linux;
using namespace geometry;
using namespace compositor::linux;

namespace {

using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

skl::epcd::Error code(errc value) { return make_error(value); }

optional<cv::Size> session_frame_size(const std::shared_ptr<proxy::linux::ConnState> &state) {
    if (!state) return std::nullopt;
    std::scoped_lock lock(state->data_mutex);
    const auto size_of = [&state](uint32_t surface_id) -> optional<cv::Size> {
        const auto it = state->surfaces.find(surface_id);
        if (it == state->surfaces.end()) return std::nullopt;
        if (it->second.committed_dmabuf_frame) {
            const auto &desc = it->second.committed_dmabuf_frame->desc();
            if (desc.width > 0 && desc.height > 0)
                return cv::Size{static_cast<int32_t>(desc.width), static_cast<int32_t>(desc.height)};
        }
        if (it->second.committed_frame.has_value()) {
            const auto &frame = *it->second.committed_frame;
            if (frame.width > 0 && frame.height > 0) return cv::Size{frame.width, frame.height};
        }
        return std::nullopt;
    };
    // Prefer the surface input is routed to, then any other committed surface.
    if (const auto size = size_of(proxy::linux::target_surface(state))) return size;
    for (const auto &[id, _] : state->surfaces)
        if (const auto size = size_of(id)) return size;
    return std::nullopt;
}

// The only provider registered for CaptureSource in this phase. The individual
// strategies remain small, testable helpers inside it; the interface boundary
// lets a future provider replace the whole selection policy.
class AutoCaptureSource {
public:
    explicit AutoCaptureSource(SessionContext *state) noexcept
        : _state(state) {}

    // CaptureInfo
    // Keep these non-noexcept: Clang sees the const and const-noexcept
    // member_adapter partial specializations as ambiguous (the same limitation
    // documented in docs/CONTROLLER.md).
    [[nodiscard]] static uint64_t id() { return 0; }
    [[nodiscard]] static std::string name() { return "auto-capture"; }
    [[nodiscard]] bool connected() const;
    [[nodiscard]] CaptureKind kind() const;
    [[nodiscard]] static CaptureCapability capabilities() {
        return CaptureCapability::CLIENTBUF
             | CaptureCapability::SHM
             | CaptureCapability::DMABUF
             | CaptureCapability::KMS
             | CaptureCapability::X11
             | CaptureCapability::BACKGROUND
             | CaptureCapability::WINDOWGEO;
    }

    // CaptureSource
    result<void> set_target(std::string app_id, std::string title);
    result<cv::Mat> capture() const;
    [[nodiscard]] optional<cv::Size> frame_size() const;

    /// Native buffer backing the most recent successful `capture()`, or null
    /// for CPU-only paths (shm / KMS / compositor / X11).
    [[nodiscard]] std::shared_ptr<const native_buf::NativeBuf> last_native() const { return _last_native; }

    /// Decoder/source that produced the most recent successful capture.
    [[nodiscard]] std::string last_backend() const { return _last_backend; }

private:
    SessionContext *_state = nullptr;
    mutable std::shared_ptr<const native_buf::NativeBuf> _last_native;
    mutable std::string _last_backend;

    [[nodiscard]] result<cv::Mat> capture_native() const;
    [[nodiscard]] result<cv::Mat> capture_x11() const;
};

bool AutoCaptureSource::connected() const {
    if (!_state) return false;
    if (_state->transport == Transport::xwayland) return _state->bridge && _state->bridge->running();
    return _state->session && _state->session->connected.load();
}

CaptureKind AutoCaptureSource::kind() const {
    if (!_state) return CaptureKind::UNKNOWN;
    if (_state->transport == Transport::xwayland) return CaptureKind::X11;
    return _state->backend;
}

result<void> AutoCaptureSource::set_target(std::string app_id, std::string title) {
    if (!_state) return code(errc::feature_not_implemented);
    _state->capture_target.app_id = app_id.empty() ? std::nullopt : optional<std::string>(std::move(app_id));
    _state->capture_target.title = title.empty() ? std::nullopt : optional<std::string>(std::move(title));
    if (_state->session)
        proxy::linux::set_capture_target(_state->session, _state->capture_target.app_id, _state->capture_target.title);
    return skl::epcd::Status::success();
}

result<cv::Mat> AutoCaptureSource::capture_x11() const {
    if (!_state || !_state->bridge || !_state->bridge->running()) return code(errc::frame_capture_failed);
    if (_state->selected_target.kind == TargetKind::X11Window && _state->selected_target.value != 0) {
        auto frame =
            capture_x11_window(_state->bridge->display(), _state->bridge->xauthority(), _state->selected_target.value);
        if (frame.has_value()) return cv::Mat{std::move(frame.value())};
    }
    auto frame = capture_x11_window(_state->bridge->display(), _state->bridge->xauthority());
    if (!frame.has_value()) return code(errc::frame_capture_failed);
    return cv::Mat{std::move(frame.value())};
}

result<cv::Mat> AutoCaptureSource::capture_native() const {
    if (!_state || !_state->session) return code(errc::frame_capture_failed);
    const auto session = _state->session;
    if (session->backend_unsupported.load()) return code(errc::feature_not_implemented);

    cv::Mat image;
    const auto backend = _state->backend;
    if (backend == CaptureKind::DMABUF && session->async_capture.load(std::memory_order_acquire)) {
        // MaaFramework-style consumers are screenshot-driven, not video-driven:
        // queue exactly one frame for this request. The worker is parked while
        // no request is pending, so an idle session has no capture cost.
        std::lock_guard request_lock(session->capture_request_mutex);
        if (proxy::linux::request_async_capture(session)) {
            if (auto snapshot = proxy::linux::wait_for_async_capture(session, std::chrono::milliseconds(500))) {
                image = std::move(snapshot->image);
                if (!image.empty()) {
                    _last_native = std::move(snapshot->surface);
                    _last_backend = std::move(snapshot->backend);
                    return cv::Mat{std::move(image)};
                }
            }
        }
    }

    if (backend == CaptureKind::KMS) {
        auto frame = kms_screen(std::nullopt);
        if (!frame.has_value()) return code(errc::frame_capture_failed);
        _last_backend = "kms";
        return cv::Mat{std::move(frame.value())};
    }

    // Prefer the requested backend, but a selected window may use the other
    // buffer type (the game renders through DMA-BUF while a child overlay uses
    // wl_shm). Try both so switching windows keeps working.
    std::shared_ptr<const native_buf::NativeBuf> captured;
    std::string decoder;
    bool ok = false;
    if (backend == CaptureKind::DMABUF) {
        ok = proxy::linux::capture_dmabuf(session, image, &captured, &decoder);
        if (!ok) {
            ok = proxy::linux::capture_shm(session, image);
            if (ok) decoder = "shm";
        }
    } else {
        ok = proxy::linux::capture_shm(session, image);
        if (ok) {
            decoder = "shm";
        } else {
            ok = proxy::linux::capture_dmabuf(session, image, &captured, &decoder);
        }
    }
    if (ok) {
        _last_native = std::move(captured);
        _last_backend = std::move(decoder);
        return cv::Mat{std::move(image)};
    }

    // Last resort: the window's own buffer could not be decoded (e.g. a
    // framebuffer-compressed modifier that no import path accepts here).
    // Fall back to the composited output, scoped to the window so a
    // multi-monitor scanout is never returned whole.
    fmt::print(stderr, "[wcas] capture: window buffer undecodable, falling back to compositor capture\n");
    optional<cv::Rect> geometry;
    if (const auto size = frame_size()) {
        optional<std::string> title = _state->capture_target.title;
        if (!title.has_value()) {
            std::scoped_lock lock(session->data_mutex);
            title = session->capture_title;
        }
        if (_state->window_runtime) {
            if (auto rect =
                    _state->window_runtime->find_by_size_and_title(size->width, size->height, title.value_or(""));
                rect)
                geometry = rect.value();
        } else {
            const optional<std::string_view> title_view =
                title.has_value() ? optional<std::string_view>(*title) : std::nullopt;
            geometry = find_window(cv::Size(size->width, size->height), title_view);
        }
    }
    // grim takes compositor layout coordinates, so it stays aligned under
    // output scaling; KMS is the in-process fallback (its crop is in raw
    // framebuffer pixels). Both are window-scoped when `geometry` is known.
    if (auto frame = capture_first(window_backends(), geometry); frame.has_value()) {
        _last_backend = "compositor";
        return cv::Mat{std::move(frame.value())};
    }
    return code(errc::frame_capture_failed);
}

result<cv::Mat> AutoCaptureSource::capture() const {
    if (!_state) return code(errc::frame_capture_failed);
    _last_native.reset();
    _last_backend.clear();
    if (_state->transport == Transport::xwayland) {
        auto frame = capture_x11();
        if (frame) _last_backend = "x11";
        return frame;
    }
    return capture_native();
}

optional<cv::Size> AutoCaptureSource::frame_size() const {
    if (!_state) return std::nullopt;
    if (_state->transport == Transport::xwayland) {
        if (!_state->bridge || !_state->bridge->running()) return std::nullopt;
        uint64_t target = _state->selected_target.kind == TargetKind::X11Window ? _state->selected_target.value : 0;
        if (target == 0) {
            auto selected = x11_default_target(_state->bridge->display(), _state->bridge->xauthority());
            if (!selected) return std::nullopt;
            target = selected.value().value;
        }
        auto rect = x11_window_rect(_state->bridge->display(), _state->bridge->xauthority(), target);
        if (!rect) return std::nullopt;
        return cv::Size{rect.value().width, rect.value().height};
    }
    return session_frame_size(_state->session);
}

#define SKL_WCAS_ACS_BIND_CAPTURE_INFO_LIST(X)                     \
    X(CaptureInfoTraits, id, &AutoCaptureSource::id)               \
    X(CaptureInfoTraits, name, &AutoCaptureSource::name)           \
    X(CaptureInfoTraits, kind, &AutoCaptureSource::kind)           \
    X(CaptureInfoTraits, connected, &AutoCaptureSource::connected) \
    X(CaptureInfoTraits, capabilities, &AutoCaptureSource::capabilities)

SKL_ABIX_INTERFACE_MEMBER_TABLE(CaptureInfo, SKL_WCAS_ACS_BIND_CAPTURE_INFO_LIST)

#define SKL_WCAS_ACS_BIND_CAPTURE_SOURCE_LIST(X)                       \
    X(CaptureSourceTraits, capture, &AutoCaptureSource::capture)       \
    X(CaptureSourceTraits, set_target, &AutoCaptureSource::set_target) \
    X(CaptureSourceTraits, frame_size, &AutoCaptureSource::frame_size)

SKL_ABIX_INTERFACE_MEMBER_TABLE(CaptureSource, SKL_WCAS_ACS_BIND_CAPTURE_SOURCE_LIST)

static_assert(std::size(CaptureInfoMethods) == CaptureInfoTraits::signatures.size());
static_assert(std::size(CaptureSourceMethods) == CaptureSourceTraits::signatures.size());

constexpr auto kAutoCaptureType = skl::abix::model::canonical_type_id("skl::wcas::AutoCaptureSource");

skl::abix::Status register_capture_source(InterfaceCatalog<4> &registry) {
    skl::abix::Status status = registry.add(SKL_ABIX_INTERFACE_IMPLEMENTATION(CaptureInfo, kAutoCaptureType, 0));
    if (status != InterfaceStatus::ok) return status;
    return registry.add(SKL_ABIX_INTERFACE_IMPLEMENTATION(CaptureSource, kAutoCaptureType, 0));
}

struct CaptureRegistry {
    CaptureRegistry() {
        if (register_capture_source(registry) != InterfaceStatus::ok) return;
    }
    InterfaceCatalog<4> registry;
};

const InterfaceCatalog<4> &capture_registry() {
    static const CaptureRegistry holder;
    return holder.registry;
}

}   // namespace

struct CaptureRuntime::Impl {
    explicit Impl(SessionContext *state)
        : device(state) {
        const auto &registry = capture_registry();
        info.bind(registry, &device, kAutoCaptureType);
        source.bind(registry, &device, kAutoCaptureType);
    }

    AutoCaptureSource device;
    CaptureInfo info;
    CaptureSource source;
};

CaptureRuntime::CaptureRuntime(SessionContext *state)
    : _impl(std::make_unique<Impl>(state)) {}
CaptureRuntime::~CaptureRuntime() = default;

result<cv::Mat> CaptureRuntime::capture() const {
    if (!_impl || !_impl->source.valid()) return code(errc::feature_not_implemented);
    return _impl->source.capture();
}

std::shared_ptr<const native_buf::NativeBuf> CaptureRuntime::last_native() const {
    if (!_impl) return {};
    return _impl->device.last_native();
}

std::string CaptureRuntime::last_backend() const {
    if (!_impl) return {};
    return _impl->device.last_backend();
}

optional<cv::Size> CaptureRuntime::frame_size() const {
    if (!_impl || !_impl->source.valid()) return std::nullopt;
    return _impl->source.frame_size();
}

void CaptureRuntime::set_target(const CaptureTarget &target) {
    if (!_impl || !_impl->source.valid()) return;
    (void)_impl->source.set_target(target.app_id.value_or(""), target.title.value_or(""));
}

}   // namespace harness::linux
