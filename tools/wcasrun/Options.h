#pragma once

#include <stdio.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "SKL/WCAS/Types.h"
#include "SKL/WCAS/WCAS.h"

#include "ExitCode.h"

namespace wcasrun {

using skl::wcas::CaptureKind;
using skl::wcas::GraphicsApi;
using skl::wcas::LaunchTransport;
using skl::wcas::optional;

/// Debug log categories.
struct DebugFlags {
    bool capture = false;
    bool dmabuf = false;
    bool harness = false;
    bool proxy = false;
    bool input = false;
    bool xwayland = false;
    bool wire = false;
    bool all = false;

    [[nodiscard]] std::string describe() const;
};

/// Everything the command line can configure.
struct Options {
    std::string program;
    std::string mode = "native";
    bool cli = false;
    bool serve = false;
    bool detach = false;
    std::string socket_path;
    bool allow_activation = false;
    double key_delay = 0.0;
    std::string output_monitor;
    bool inherit_output = false;
    bool gpu_accelerated = false;
    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> environment;
    GraphicsApi graphics_api = GraphicsApi::dxvk;
    LaunchTransport transport = LaunchTransport::Auto;
    CaptureKind capture_backend = CaptureKind::CLIENTBUF;
    int native_timeout = 8;
    int fallback_timeout = 30;
    int content_timeout = 30;
    int stale_timeout = 60;
    int bridge_width = 1'980;
    int bridge_height = 1'080;
    std::string output_dir = "/tmp/wcas-logs";
    std::string match_regex;
    std::string config_path;
    std::string profile_id;
    bool list_profiles = false;
    DebugFlags debug;
    bool probe_dmabuf = false;
    optional<int> test_dmabuf_fd;
};

optional<CaptureKind> parse_backend(const std::string &value);
optional<GraphicsApi> parse_graphics_api(const std::string &value);
std::string_view graphics_api_name(GraphicsApi value);
optional<LaunchTransport> parse_transport(const std::string &value);

/// Print the two supported invocation forms followed by the full option table.
void print_help(std::string_view program, FILE *stream);

/// Fills `options` from argv. Returns an exit code when the caller must stop
/// (0 for --help, 2 for invalid input), otherwise nullopt.
optional<ExitCode> parse_arguments(int argc, char **argv, Options &options);

}   // namespace wcasrun
