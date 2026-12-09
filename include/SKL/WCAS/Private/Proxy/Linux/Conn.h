#pragma once

#include <stdint.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"
#include "SKL/WCAS/Private/Proxy/Linux/CaptureSnapshot.h"

namespace WCAS_IMPL proxy::linux {

enum class Role : uint8_t {
    Generic = 0,
    Registry,
    Surface,
    Shm,
    ShmPool,
    Buffer,
    Callback,
    XdgWmBase,
    XdgSurface,
    XdgToplevel,
    XdgPopup,
    XdgPositioner,
    Seat,
    Pointer,
    Keyboard,
    Touch,
    Output,
    Compositor,
    Subcompositor,
    Subsurface,
    Region,
    DataDeviceManager,
    DataDevice,
    DataSource,
    DataOffer,
    DMABuf,
    DMABufParams,
    DMABufFeedback,
    Viewporter,
    Viewport,
    Presentation,
    PresentationFeedback,
    FractionalScale,
    FractionalScaleManager,
    CursorShapeManager,
    CursorShapeDevice,
    DecorationManager,
    ToplevelDecoration,
    XdgOutputManager,
    XdgOutput,
    TextInputManager,
    TextInput,
    SinglePixelBufferManager,
    Activation,
    ActivationToken,
    IdleInhibitManager,
    IdleInhibitor,
    PointerConstraints,
    LockedPointer,
    ConfinedPointer,
    RelativePointerManager,
    RelativePointer,
    PointerGestures,
    PointerGestureSwipe,
    PointerGesturePinch,
    PointerGestureHold,
    TabletManager,
    TabletSeat,
    TabletTool,
    Tablet,
    TabletPad,
    InputTimestampsManager,
    InputTimestamps,
};

Role role_from_interface(const std::string &name);

struct ShmPool {
    int fd = -1;
    int32_t size = 0;
};

struct ShmBuffer {
    uint32_t pool_id = 0;
    int32_t offset = 0, width = 0, height = 0, stride = 0;
    uint32_t format = 0;
};

struct RetainedShm {
    int fd = -1;
    int32_t pool_size = 0, offset = 0, width = 0, height = 0, stride = 0;
    uint32_t format = 0;
};

struct DMABufPlane {
    int fd = -1;
    uint32_t offset = 0;
    uint32_t stride = 0;
    uint64_t modifier = 0;
};

struct DMABufParams {
    std::array<optional<DMABufPlane>, 4> planes{};
    /// Arguments of the asynchronous `create` request. The buffer id is only
    /// delivered later in the `created` event, so the metadata has to be kept
    /// here until then.
    int32_t width = 0, height = 0;
    uint32_t format = 0, flags = 0;
    bool create_requested = false;
};

struct DMABufBuffer {
    uint32_t params_id = 0;
    int32_t width = 0;
    int32_t height = 0;
    uint32_t format = 0;
    uint32_t flags = 0;
    std::array<optional<DMABufPlane>, 4> planes{};
};

struct ToplevelState {
    uint32_t surface_id = 0;
    optional<std::string> app_id;
    optional<std::string> title;
};

/// A surface's app_id/title, either from a live toplevel or inherited from an
/// ancestor. Empty optionals mean "no name known".
struct SurfaceMetadata {
    optional<std::string> app_id;
    optional<std::string> title;
};

/// Colour representation a client declared for one surface through
/// `wp_color_representation_surface_v1` (Wayland staging). Unknown values mean
/// the client did not set that field; the environment-variable fallback may
/// then fill the gap. Values are kept in `NativeBuf` enums so the DMA-BUF
/// snapshot can consume them directly.
struct SurfaceColorRepresentation {
    native_buf::NativeBufColorSpace color_space = native_buf::NativeBufColorSpace::Unknown;
    native_buf::NativeBufColorRange color_range = native_buf::NativeBufColorRange::Unknown;
    native_buf::NativeBufChromaSiting chroma_siting = native_buf::NativeBufChromaSiting::Unknown;
};

/// How a listed window was discovered, so callers can tell a real toplevel
/// from a surface that only renders content.
enum class WindowOrigin : uint8_t {
    Toplevel = 0,
    /// A wl_subsurface whose metadata was inherited from an ancestor toplevel.
    Subsurface,
    /// Renders frames but has neither a toplevel nor a known parent.
    Bare,
};

/// One capturable window of a session (a toplevel, or a bare committed
/// surface). Used by the CLI `list` command and window selection.
struct WindowInfo {
    uint32_t surface_id = 0;
    optional<std::string> app_id;
    optional<std::string> title;
    int32_t width = 0;
    int32_t height = 0;
    WindowOrigin origin = WindowOrigin::Bare;
};

struct SurfaceState {
    optional<uint32_t> pending_buffer;
    optional<uint32_t> committed_buffer;
    optional<uint32_t> pending_dmabuf;
    optional<uint32_t> committed_dmabuf;
    optional<RetainedShm> committed_frame;
    /// A committed DMA-BUF snapshot. The buffer owns duplicated plane fds and
    /// outlives the wl_buffer/params objects, so capture remains valid after
    /// the client destroys or reuses the protocol buffer.
    std::shared_ptr<const native_buf::NativeBuf> committed_dmabuf_frame;
    uint64_t commit_count = 0;
    /// Global commit counter value of this surface's most recent commit. Used
    /// to tell which of several rendering surfaces is the one the app is
    /// actively drawing to (the others may be stale leftovers).
    uint64_t last_commit_seq = 0;
};

struct ConnState {
    int64_t owner_pid = -1;
    int client_fd = -1;
    std::atomic<uint64_t> commit_count{0};
    std::atomic<bool> connected{false};
    /// Set on shutdown so `Connection::run()` stops promptly and its thread can
    /// be joined. Without it the detached connection threads outlive static
    /// state and crash during process exit.
    std::atomic<bool> stop{false};
    std::atomic<bool> capturable_surface{false};
    /// Set when the public API was asked for a capture backend this build
    /// cannot serve. Capture must then fail instead of silently falling back
    /// to a different backend.
    std::atomic<bool> backend_unsupported{false};
    /// When true, forward this connection's `xdg_activation_v1.activate`
    /// requests to the compositor (so its window can be activated and will then
    /// accept synthetic keyboard input). Dropped otherwise to avoid stealing
    /// the user's focus. Set on the session the caller explicitly selected.
    std::atomic<bool> allow_activation{false};
    /// The selected capture backend, mirroring the public `CaptureKind`
    /// enum order: 0=client_buffer, 1=kms, 2=shm, 3=dmabuf.
    std::atomic<int> capture_backend{0};
    /// When true the capture worker may serve DMA-BUF frames asynchronously.
    /// It stays parked until a caller sets `capture_requested`; there is no
    /// periodic capture timer, so an idle session performs no pixel work.
    std::atomic<bool> async_capture{false};
    /// One pending asynchronous capture request. `capture()` sets it, the
    /// worker clears it after publishing a snapshot (or deciding there is no
    /// DMA-BUF frame to capture).
    std::atomic<bool> capture_requested{false};
    /// The worker reactor's eventfd, or -1 before the worker starts. Writing
    /// to it wakes the idle worker; a closed fd simply falls back to the
    /// synchronous path.
    std::atomic<int> capture_wake_fd{-1};
    /// Serializes request+wait pairs so at most one asynchronous capture is in
    /// flight per session.
    std::mutex capture_request_mutex;
    /// Guards `pre_captured_frame` and backs `capture_cv`.
    std::mutex capture_mutex;
    /// Wakes `capture()` when the worker publishes or abandons a request.
    std::condition_variable capture_cv;

    std::unordered_map<uint32_t, std::string> object_roles;
    std::unordered_map<uint32_t, Role> object_role_enum;
    std::unordered_map<uint32_t, ShmPool> shm_pools;
    std::unordered_map<uint32_t, ShmBuffer> shm_buffers;
    std::unordered_map<uint32_t, DMABufParams> dmabuf_params;
    std::unordered_map<uint32_t, DMABufBuffer> dmabuf_buffers;
    std::unordered_map<uint32_t, SurfaceState> surfaces;
    /// Input coordinate mapping. A surface's buffer (what capture returns) is
    /// often larger than its surface-local (logical) size under buffer scale or
    /// wp_viewport fractional scaling; wl_pointer coordinates are logical, so
    /// frame pixels must be divided by this scale before injection.
    std::unordered_map<uint32_t, uint32_t> viewport_to_surface;
    std::unordered_map<uint32_t, uint32_t> fractional_scale_to_surface;
    std::unordered_map<uint32_t, std::pair<int32_t, int32_t>> surface_logical_size;
    std::unordered_map<uint32_t, uint32_t> surface_buffer_scale;
    std::unordered_map<uint32_t, uint32_t> surface_preferred_scale_120;
    std::unordered_map<uint32_t, uint32_t> xdg_surface_to_surface;
    std::unordered_map<uint32_t, uint32_t> surface_to_toplevel;
    std::unordered_map<uint32_t, ToplevelState> toplevels;
    /// Last known app_id/title per surface (recorded on set_title/set_app_id,
    /// cleared on wl_surface.destroy). Used only to keep the *currently active*
    /// rendering surface named after its toplevel is destroyed, so a briefly
    /// toplevel-less window stays selectable without letting superseded stale
    /// surfaces keep masquerading.
    std::unordered_map<uint32_t, SurfaceMetadata> surface_metadata;
    /// `wp_color_representation_surface_v1` object -> the wl_surface it
    /// describes, and the last coefficients/range/chroma location the client
    /// set per wl_surface. The values are snapshotted into the NativeBuf on
    /// wl_surface.commit, matching the protocol's double-buffered semantics.
    std::unordered_map<uint32_t, uint32_t> color_representation_to_surface;
    std::unordered_map<uint32_t, SurfaceColorRepresentation> surface_color_representation;
    /// `wl_subsurface` object -> the wl_surface it decorates, and the wl_surface
    /// of the `wl_subcompositor.get_subsurface` call. A rendering surface often
    /// never becomes a toplevel itself (games put their window content in a
    /// subsurface), so the parent chain is what links a capturable surface back
    /// to the toplevel that carries app_id/title.
    std::unordered_map<uint32_t, uint32_t> subsurface_to_surface;
    std::unordered_map<uint32_t, uint32_t> surface_to_parent_surface;
    optional<std::string> capture_app_id;
    optional<std::string> capture_title;
    /// Optional identity overrides for the Xwayland root toplevel. Xwayland
    /// hard-codes "org.freedesktop.Xwayland" / "Xwayland on :N"; the proxy
    /// rewrites those requests so compositor rules can target one session.
    optional<std::string> xwayland_app_id_override;
    optional<std::string> xwayland_title_override;
    /// Explicitly selected window surface (app ID). When set, both capture and
    /// input target it instead of the focus/commit heuristics. Used to bring a
    /// later-started child window (e.g. an in-game overlay) under control.
    uint32_t preferred_surface = 0;
    /// Latest frame produced by the background capture scheduler, if any.
    optional<CaptureSnapshot> pre_captured_frame;

    // Input tracking
    uint32_t pointer_obj = 0;       // App-side wl_pointer object ID
    uint32_t keyboard_obj = 0;      // App-side wl_keyboard object ID
    uint32_t touch_obj = 0;         // App-side wl_touch object ID
    uint32_t focused_surface = 0;   // Last pointer-entered surface (app ID space)
    uint32_t pointer_focus = 0;     // Surface with injected pointer focus
    uint32_t keyboard_focus = 0;    // Surface with injected keyboard focus
    std::atomic<uint32_t> next_serial{1};
    /// Number of frames the app presented, counted from `wl_callback.done` for
    /// the `wl_surface.frame` callbacks it requested. This is the strongest
    /// "a new frame is on screen" signal a Wayland client can observe, so
    /// capture can wait for it to advance after injecting input.
    std::atomic<uint64_t> presented_frames{0};
    std::unordered_map<uint32_t, uint32_t> callback_to_surface;
    /// Last pointer position the compositor reported for the app (surface-local
    /// wl_fixed raw bits), tracked from `wl_pointer.enter`/`motion`. This is the
    /// real device position, independent of coordinates wcas injects.
    std::atomic<uint32_t> pointer_sx{0};
    std::atomic<uint32_t> pointer_sy{0};
    std::atomic<bool> pointer_position_known{false};

    // text-input-v3 tracking (app-side object ID in app ID space)
    uint32_t text_input_obj = 0;
    bool text_input_pending_enabled = false;
    bool text_input_enabled = false;
    uint32_t text_input_commit_serial = 0;

    // Keymap tracking
    int keymap_fd = -1;
    uint32_t keymap_size = 0;

    /// Guards every mutable map below. Recursive so `rewrite` can hold it for a
    /// whole message while its sub-blocks take it again; a single writer thread
    /// (the proxy loop) then cannot race external readers (`list`/`surfaces`).
    mutable std::recursive_mutex data_mutex;

    ~ConnState();
};

class Connection {
public:
    Connection(int app_fd, int upstream_fd, std::shared_ptr<ConnState> state);
    ~Connection();
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;

    void run();

private:
    int _app_fd;
    int _upstream_fd;
    std::shared_ptr<ConnState> _state;
};

bool capture_shm(const std::shared_ptr<ConnState> &state, cv::Mat &image);
bool capture_dmabuf(const std::shared_ptr<ConnState> &state, cv::Mat &image,
    std::shared_ptr<const native_buf::NativeBuf> *surface = nullptr, std::string *backend = nullptr);
/// Queue one asynchronous capture. Returns false when the capture worker is
/// unavailable, in which case the caller must use the synchronous path.
bool request_async_capture(const std::shared_ptr<ConnState> &state);
/// Wait for the one-shot asynchronous snapshot. A timeout clears the request
/// and returns nullopt so the caller can fall back without blocking forever.
optional<CaptureSnapshot> wait_for_async_capture(
    const std::shared_ptr<ConnState> &state, std::chrono::milliseconds timeout);
/// Ratio between a surface's buffer pixels (what capture returns) and its
/// surface-local (logical) pixels used by wl_pointer. 1.0 when unknown.
double input_scale(const std::shared_ptr<ConnState> &state, uint32_t surface_id);
void set_capture_target(
    const std::shared_ptr<ConnState> &state, optional<std::string> app_id, optional<std::string> title);
/// Enumerate the session's capturable windows (toplevels plus bare committed
/// surfaces), newest metadata included. Used by `list` / window selection.
std::vector<WindowInfo> list_windows(const std::shared_ptr<ConnState> &state);

/// One tracked surface, for diagnostics. Includes surfaces that never became
/// toplevels and never rendered, which `list_windows` deliberately omits.
struct SurfaceDebug {
    uint32_t surface_id = 0;
    std::string role;
    uint32_t parent_surface_id = 0;
    uint32_t toplevel_id = 0;
    optional<std::string> app_id;
    optional<std::string> title;
    int32_t width = 0;
    int32_t height = 0;
    bool has_frame = false;
    uint64_t last_commit_seq = 0;
};
std::vector<SurfaceDebug> dump_surfaces(const std::shared_ptr<ConnState> &state);

/// Cheap diagnostic counters for one session: how many wl_surface and
/// xdg_toplevel objects are tracked at all, regardless of whether they have a
/// committed frame. Lets `sessions` distinguish "no window exists" from
/// "a window exists but has not rendered yet".
struct SessionCounters {
    size_t surfaces = 0;
    size_t toplevels = 0;
    bool has_keyboard = false;
    bool has_pointer = false;
    bool has_keymap = false;
};
SessionCounters session_counters(const std::shared_ptr<ConnState> &state);

}   // namespace proxy::linux
