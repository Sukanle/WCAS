#pragma once

#include <string>
#include <string_view>
#include <utility>

#include <boost/compat/move_only_function.hpp>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"

namespace WCAS_IMPL capture {
// Private screenshot strategy.
//
// The public contract is `CaptureSource` (include/SKL/WCAS/Capture.h). Platform
// implementations live behind this interface; the generic fallback in
// Private/Capture/Fallback.cpp drives an ordered list.
class ScreenBackend {
public:
    virtual ~ScreenBackend() = default;

    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual result<cv::Mat> capture(optional<cv::Rect> region) const = 0;
};

/// Adapter for small function-based backends. Linux screenshot tools are a
/// single call each, so a class per tool would add noise without state.
class FunctionBackend final : public ScreenBackend {
public:
    // The backend's capture() is const, so the stored callable must be
    // const-callable as well. move_only_function<R(Args...) const> provides
    // that without the copyability requirement of std::function.
    using Func = boost::compat::move_only_function<result<cv::Mat>(optional<cv::Rect>) const>;

    FunctionBackend(std::string name, Func function)
        : _name(std::move(name))
        , _func(std::move(function)) {}

    [[nodiscard]] std::string_view name() const noexcept override { return _name; }
    [[nodiscard]] result<cv::Mat> capture(optional<cv::Rect> region) const override { return _func(region); }

private:
    std::string _name;
    Func _func;
};

}   // namespace WCAS_IMPL capture