#pragma once

#include <stdint.h>

#include <memory>

#include "SKL/WCAS/WCAS.h"
#include "SKL/WCAS/Window.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/Harness/Linux/SessionContext.h"

namespace WCAS_IMPL harness::linux {

/// Internal window runtime: owns the WindowEnumerator / WindowResolver proxies
/// and the provider that implements them for one ControlledApp.
class WindowRuntime {
public:
    explicit WindowRuntime(SessionContext *state);
    ~WindowRuntime();
    WindowRuntime(const WindowRuntime &) = delete;
    WindowRuntime &operator=(const WindowRuntime &) = delete;
    WindowRuntime(WindowRuntime &&) = delete;
    WindowRuntime &operator=(WindowRuntime &&) = delete;

    [[nodiscard]] result<std::vector<WindowInfo>> list() const;
    [[nodiscard]] result<cv::Rect> find_by_pid(int32_t pid) const;
    [[nodiscard]] result<cv::Rect> find_by_size_and_title(int32_t width, int32_t height, std::string title) const;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

}   // namespace harness::linux