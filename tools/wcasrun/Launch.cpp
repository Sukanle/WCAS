#include <filesystem>
#include <string>
#include <utility>

#include <fmt/std.h>

#include "SKL/WCAS/Error.h"
#include "SKL/WCAS/WCAS.h"

#include "Launch.h"

namespace wcasrun {

using namespace skl::wcas;

LaunchConfig make_launch_config(const Options &options) {
    LaunchConfig config = options.mode == "proton" ? LaunchConfig::proton(options.program)
                        : options.mode == "wine"   ? LaunchConfig::wine(options.program)
                        : options.mode == "umu"    ? LaunchConfig::umu(options.program)
                                                   : LaunchConfig(options.program);
    for (const auto &arg : options.args)
        config.arg(arg);
    config.graphics_api(options.graphics_api);
    config.transport(options.transport);
    config.gpu_accelerated(options.gpu_accelerated);
    config.inherit_diagnostics(options.inherit_output);
    if (!options.match_regex.empty()) config.match_regex(options.match_regex);
    for (const auto &entry : options.environment)
        config.env(entry.first, entry.second);
    return config;
}

optional<Session> launch_session(const Options &options) {
    std::error_code error;
    std::filesystem::create_directories(options.output_dir, error);

    auto harness_result = ComputerUse::builder()
                              .native_timeout(std::chrono::seconds(options.native_timeout))
                              .fallback_timeout(std::chrono::seconds(options.fallback_timeout))
                              .content_timeout(std::chrono::seconds(options.content_timeout))
                              .bridge_geometry(options.bridge_width, options.bridge_height)
                              .build();
    if (!harness_result) {
        fmt::println("{}", error_message(harness_result.error()));
        return std::nullopt;
    }
    // std::move is required: `result` is move-only.
    auto harness = std::move(harness_result);

    auto launched = harness.value().launch(make_launch_config(options));
    if (!launched) {
        fmt::println("{}", error_message(launched.error()));
        return std::nullopt;
    }
    auto app = std::move(launched.value());
    app.set_capture_backend(options.capture_backend);
    app.set_allow_activation(options.allow_activation);

    // Build the Session first; the Controller is created by Shell after the
    // final move, because it stores a pointer to ControlledApp. Creating it
    // before moving the app (or the Session) leaves a dangling pointer.
    return Session{std::move(harness.value()), std::move(app)};
}

}   // namespace wcasrun
