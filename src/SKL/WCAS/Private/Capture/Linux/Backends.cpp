#include "SKL/WCAS/Private/Capture/Linux/Backends.h"

#include "SKL/WCAS/Private/Capture/Linux/Compositor.h"
#include "SKL/WCAS/Private/Capture/Linux/KMS.h"

namespace WCAS_IMPL capture::linux {

auto window_backends() -> const std::vector<std::unique_ptr<ScreenBackend>> & {
    static const auto backends = [] {
        std::vector<std::unique_ptr<ScreenBackend>> list;
        list.push_back(std::make_unique<FunctionBackend>("grim", &via_grim));
        list.push_back(make_kms_backend());
        return list;
    }();
    return backends;
}

}   // namespace capture::linux
