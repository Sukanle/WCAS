#include <stdint.h>

#include <memory>
#include <string>
#include <iterator>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Harness/POSIX/ProcessHost.h"
#include "SKL/WCAS/Private/Harness/Linux/HealthMonitor.h"
#include "SKL/WCAS/Private/Harness/Linux/ControlledAppImpl.h"

namespace WCAS_IMPL harness::linux {
namespace {

using skl::abix::poly::InterfaceCatalog;
using skl::abix::poly::InterfaceMethod;
using skl::abix::poly::InterfaceStatus;

class HealthProvider {
public:
    explicit HealthProvider(SessionContext *state) noexcept
        : _state(state) {}

    [[nodiscard]] std::string name() const { return "auto-health"; }
    [[nodiscard]] bool available() const { return _state != nullptr; }

    [[nodiscard]] bool alive() const {
        if (!_state) return false;
        // A connected proxy session is the strongest liveness signal: with
        // Proton/umu the direct child (launcher) may exit while the game keeps
        // running under a descendant.
        if (_state->session && _state->session->connected.load()) return true;
        if (_state->transport == Transport::xwayland && _state->bridge && _state->bridge->running()) return true;
        if (_state->process_handle) return _state->process_handle->alive();
        return _state->child > 0;
    }

    [[nodiscard]] bool connected() const {
        if (!_state) return false;
        if (_state->transport == Transport::xwayland) return _state->bridge && _state->bridge->running();
        return _state->session && _state->session->connected.load();
    }

    [[nodiscard]] uint64_t commit_count() const {
        return _state && _state->session ? _state->session->commit_count.load() : 0;
    }

    [[nodiscard]] uint64_t presented_frames() const {
        return _state && _state->session ? _state->session->presented_frames.load() : 0;
    }

private:
    SessionContext *_state = nullptr;
};

const InterfaceMethod kMethods[] = {
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, name, &HealthProvider::name),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, available, &HealthProvider::available),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, alive, &HealthProvider::alive),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, connected, &HealthProvider::connected),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, commit_count, &HealthProvider::commit_count),
    SKL_ABIX_INTERFACE_MEMBER_ENTRY(HealthMonitorTraits, presented_frames, &HealthProvider::presented_frames),
};

static_assert(std::size(kMethods) == HealthMonitorTraits::signatures.size());

constexpr auto kProviderType = skl::abix::model::canonical_type_id("skl::wcas::AutoHealthProvider");

skl::abix::Status register_health_provider(InterfaceCatalog<4> &registry) {
    return registry.add({HealthMonitorTraits::id, kProviderType, kMethods, static_cast<uint32_t>(std::size(kMethods)),
        HealthMonitorTraits::version, 0});
}

struct HealthRegistry {
    HealthRegistry() {
        if (register_health_provider(registry) != InterfaceStatus::ok) return;
    }
    InterfaceCatalog<4> registry;
};

const InterfaceCatalog<4> &health_registry() {
    static const HealthRegistry holder;
    return holder.registry;
}

}   // namespace

struct HealthRuntime::Impl {
    explicit Impl(SessionContext *state)
        : device(state) {
        const auto &registry = health_registry();
        (void)monitor.bind(registry, &device, kProviderType);
    }

    HealthProvider device;
    HealthMonitor monitor;
};

HealthRuntime::HealthRuntime(SessionContext *state)
    : _impl(std::make_unique<Impl>(state)) {}
HealthRuntime::~HealthRuntime() = default;

bool HealthRuntime::available() const { return _impl && _impl->monitor.valid() && _impl->monitor.available(); }
bool HealthRuntime::alive() const { return _impl && _impl->monitor.valid() && _impl->monitor.alive(); }
bool HealthRuntime::connected() const { return _impl && _impl->monitor.valid() && _impl->monitor.connected(); }
uint64_t HealthRuntime::commit_count() const {
    return _impl && _impl->monitor.valid() ? _impl->monitor.commit_count() : 0;
}
uint64_t HealthRuntime::presented_frames() const {
    return _impl && _impl->monitor.valid() ? _impl->monitor.presented_frames() : 0;
}

}   // namespace harness::linux
