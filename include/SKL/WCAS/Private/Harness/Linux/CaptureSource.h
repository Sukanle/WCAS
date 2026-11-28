#pragma once

#include "SKL/WCAS/Private/Config.h"

#include <memory>

#include "SKL/WCAS/Capture.h"

#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"
#include "SKL/WCAS/Private/Harness/Linux/SessionContext.h"

namespace WCAS_IMPL harness::linux {

/// Internal capture runtime: owns the `CaptureInfo` / `CaptureSource` proxies
/// and the provider that implements them for one ControlledApp.
class CaptureRuntime {
public:
    explicit CaptureRuntime(SessionContext *state);
    ~CaptureRuntime();
    CaptureRuntime(const CaptureRuntime &) = delete;
    CaptureRuntime &operator=(const CaptureRuntime &) = delete;
    CaptureRuntime(CaptureRuntime &&) = delete;
    CaptureRuntime &operator=(CaptureRuntime &&) = delete;

    [[nodiscard]] result<cv::Mat> capture() const;
    /// Native buffer backing the latest capture, or null for CPU-only paths.
    [[nodiscard]] std::shared_ptr<const native_buf::NativeBuf> last_native() const;
    /// Decoder/source behind the latest successful capture.
    [[nodiscard]] std::string last_backend() const;
    [[nodiscard]] optional<cv::Size> frame_size() const;
    void set_target(const CaptureTarget &target);

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

}   // namespace harness::linux