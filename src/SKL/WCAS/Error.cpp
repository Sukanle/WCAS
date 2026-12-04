#include <stddef.h>
#include <stdio.h>

#include <string>

#include "SKL/EPCD/Interface/CategoryRegistry.h"

#include "SKL/WCAS/Error.h"

namespace skl::wcas {
namespace {

constexpr size_t epcd_registry_capacity = 8;
using epcd_registry_type = ::skl::epcd::iface::CategoryRegistry<epcd_registry_capacity>;

epcd_registry_type &registry() noexcept {
    static epcd_registry_type instance;
    return instance;
}

::skl::epcd::iface::CategoryStatus registration_status() noexcept {
    static const auto status = registry().add_static(errc_domain);
    return status;
}

bool registration_available(::skl::epcd::iface::CategoryStatus status) noexcept {
    return status == ::skl::epcd::iface::CategoryStatus::ok
        || status == ::skl::epcd::iface::CategoryStatus::duplicate_domain;
}

}   // namespace

std::string error_message(const ::skl::epcd::Error &error) {
    if (!error.is_valid()) return "uninitialized failure";

    if (error.domain == errc_domain.descriptor.domain) {
        if (const char *text = ::skl::epcd::message(errc_domain, error.value); text != nullptr) return text;
    }

    char buffer[96] = {};
    snprintf(buffer, sizeof(buffer), "error domain 0x%016llx code %d", static_cast<unsigned long long>(error.domain),
        static_cast<int>(error.value));
    return buffer;
}

bool register_errors() noexcept { return registration_available(registration_status()); }

bool errors_registered() noexcept { return registration_available(registration_status()); }

[[maybe_unused]] const bool wcas_epcd_registration = register_errors();

}   // namespace skl::wcas
