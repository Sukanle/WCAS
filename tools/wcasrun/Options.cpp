#include <stdio.h>
#include <stdlib.h>

#include <string>
#include <utility>
#include <vector>

#include <boost/program_options.hpp>
#include <fmt/std.h>

#include "ExitCode.h"
#include "Options.h"

namespace wcasrun {

std::string DebugFlags::describe() const {
    // clang-format off
    const std::pair<bool, const char *> categories[] = {
        {capture, "capture"},
        {dmabuf, "dmabuf"},
        {harness, "harness"},
        {proxy, "proxy"},
        {input, "input"},
        {xwayland, "xwayland"},
        {wire, "wire"},
    };
    // clang-format on
    std::string joined;
    for (const auto &[enabled, name] : categories) {
        if (!(all || enabled)) continue;
        if (!joined.empty()) joined += ", ";
        joined += name;
    }
    return joined.empty() ? "none" : joined;
}

optional<CaptureKind> parse_backend(const std::string &value) {
    if (value == "client" || value == "client-buffer" || value == "cache") return CaptureKind::CLIENTBUF;
    if (value == "kms" || value == "drm") return CaptureKind::KMS;
    if (value == "shm" || value == "wlshm") return CaptureKind::SHM;
    if (value == "dmabuf") return CaptureKind::DMABUF;
    return std::nullopt;
}

optional<GraphicsApi> parse_graphics_api(const std::string &value) {
    if (value == "dxvk") return GraphicsApi::dxvk;
    if (value == "vulkan" || value == "vk") return GraphicsApi::vulkan;
    if (value == "opengl" || value == "gl" || value == "wined3d") return GraphicsApi::opengl;
    return std::nullopt;
}

std::string_view graphics_api_name(GraphicsApi value) {
    switch (value) {
        case GraphicsApi::dxvk:   return "dxvk";
        case GraphicsApi::vulkan: return "vulkan";
        case GraphicsApi::opengl: return "opengl";
    }
    return "unknown";
}

optional<LaunchTransport> parse_transport(const std::string &value) {
    if (value == "auto") return LaunchTransport::Auto;
    if (value == "wayland" || value == "native") return LaunchTransport::Wayland;
    if (value == "xwayland" || value == "x11") return LaunchTransport::XWayland;
    return std::nullopt;
}

namespace {

struct OptionBindings {
    bool debug_rawdump = false;
    bool no_gpu = false;
    bool proton = false;
    bool wine = false;
    bool umu = false;
};

boost::program_options::options_description make_options_description(
    Options &options, std::vector<std::string> &env_entries, OptionBindings &bindings) {
    namespace po = boost::program_options;
    po::options_description description("wcasrun options");

    // clang-format off
    description.add_options()
        ("help,h", "help message")
        ("program,p", po::value<std::string>(&options.program), "executable to launch")
        ("arg,s", po::value<std::vector<std::string>>(&options.args), "argument passed to the program (repeatable)")
        ("env,e", po::value<std::vector<std::string>>(&env_entries), "environment variable KEY=VALUE (repeatable)")
        ("cli,c", po::bool_switch(&options.cli), "use CLI mode")
        ("serve", po::bool_switch(&options.serve), "run as an IPC session host (does not read stdin)")
        ("detach", po::bool_switch(&options.detach), "detach from the controlling terminal (setsid)")
        ("socket", po::value<std::string>(&options.socket_path),
            "IPC socket path (default: $XDG_RUNTIME_DIR/wcas/<pid>.sock)")
        ("allow-activation", po::bool_switch(&options.allow_activation),
            "forward the selected window's activation so it accepts keyboard input (steals focus)")
        ("key-delay", po::value<double>(&options.key_delay)->default_value(0.0),
            "seconds to wait before injecting a key, to focus the window manually first")
        ("output", po::value<std::string>(&options.output_monitor),
            "move the game's windows to this Hyprland monitor (e.g. DP-2, HDMI-A-1)")
        ("output-dir,o", po::value<std::string>(&options.output_dir)->default_value(options.output_dir),
            "output directory")
        ("bridge-width,x", po::value<int>(&options.bridge_width)->default_value(options.bridge_width), "bridge width")
        ("bridge-height,y", po::value<int>(&options.bridge_height)->default_value(options.bridge_height),
            "bridge height")
        ("graphics-api,g", po::value<std::string>(), "dxvk (default), vulkan (vk, native), opengl (gl/wined3d)")
        ("transport", po::value<std::string>(), "auto (default), wayland (native), xwayland (x11)")
        ("capture-backend,b", po::value<std::string>(), "client (default), kms, shm, dmabuf")
        ("match-regex,r", po::value<std::string>(&options.match_regex),
            "extra regex for child-window processes (default: program dir)")
        ("config", po::value<std::string>(&options.config_path), "TOML launch profile file")
        ("profile", po::value<std::string>(&options.profile_id), "profile id from --config")
        ("list-profiles", po::bool_switch(&options.list_profiles), "list profiles from --config and exit")
        ("debug-all", po::bool_switch(&options.debug.all), "enable all debug categories")
        ("debug-capture", po::bool_switch(&options.debug.capture), "enable capture debug logs")
        ("debug-dmabuf", po::bool_switch(&options.debug.dmabuf), "enable dmabuf debug logs")
        ("debug-harness", po::bool_switch(&options.debug.harness), "enable harness (launch/fallback) debug logs")
        ("debug-proxy", po::bool_switch(&options.debug.proxy), "enable proxy lifecycle debug logs")
        ("debug-input", po::bool_switch(&options.debug.input), "enable input injection debug logs")
        ("debug-xwayland", po::bool_switch(&options.debug.xwayland), "enable XWayland bridge debug logs")
        ("debug-wire", po::bool_switch(&options.debug.wire), "enable per-message Wayland tracing")
        ("debug-rawdump", po::bool_switch(&bindings.debug_rawdump), "dump raw frames to disk")
        ("test-dmabuf", po::value<int>(), "probe a specific DMA-BUF fd and exit")
        ("probe-dmabuf", po::bool_switch(&options.probe_dmabuf), "probe DMA-BUF sync capability")
        ("stale-timeout", po::value<int>(&options.stale_timeout)->default_value(options.stale_timeout),
            "stale frame timeout in seconds")
        ("native-timeout", po::value<int>(&options.native_timeout)->default_value(options.native_timeout),
            "native startup timeout in seconds")
        ("fallback-timeout", po::value<int>(&options.fallback_timeout)->default_value(options.fallback_timeout),
            "fallback timeout in seconds")
        ("content-timeout", po::value<int>(&options.content_timeout)->default_value(options.content_timeout),
            "content timeout in seconds")
        ("inherit-output", po::bool_switch(&options.inherit_output), "inherit child diagnostics output")
        ("gpu-accelerated", po::bool_switch(&options.gpu_accelerated), "enable GPU acceleration")
        ("no-gpu", po::bool_switch(&bindings.no_gpu), "disable GPU acceleration")
        ("proton", po::bool_switch(&bindings.proton), "launch through Proton")
        ("wine", po::bool_switch(&bindings.wine), "launch through Wine")
        ("umu", po::bool_switch(&bindings.umu), "launch through umu");
    // clang-format on

    return description;
}

}   // namespace

void print_help(std::string_view program, FILE *stream) {
    fmt::print(stream,
        "usage: {} --program EXEC [--arg ARG] "
        "[--proton|--wine|--umu] [--cli] [--serve [--socket PATH] [--detach]] "
        "[--capture-backend B] [--graphics-api A] [--transport auto|wayland|xwayland] [--debug-all] "
        "[--native-timeout SEC] [--output-dir DIR] [--test-dmabuf FD]\n"
        "       {} --config FILE [--profile ID] [--list-profiles] ...\n\n",
        program, program);

    Options defaults;
    std::vector<std::string> env_entries;
    OptionBindings bindings;
    fmt::print(stream, "{}", fmt::streamed(make_options_description(defaults, env_entries, bindings)));
}

// ── option parsing ──────────────────────────────────────────────────────────

optional<ExitCode> resolve_graphics_api(const boost::program_options::variables_map &vm, Options &options) {
    if (vm.count("graphics-api") == 0) return std::nullopt;
    const auto value = vm["graphics-api"].as<std::string>();
    const auto parsed = parse_graphics_api(value);
    if (!parsed) {
        fmt::println(stderr, "error: 未知图形 API: {}，可选值: dxvk, vulkan (vk, 原生), opengl (gl/wined3d)", value);
        return ExitCode::usage_error;
    }
    options.graphics_api = *parsed;
    return std::nullopt;
}

optional<ExitCode> resolve_transport(const boost::program_options::variables_map &vm, Options &options) {
    if (vm.count("transport") == 0) return std::nullopt;
    const auto value = vm["transport"].as<std::string>();
    const auto parsed = parse_transport(value);
    if (!parsed) {
        fmt::println(stderr, "error: 未知传输模式: {}，可选值: auto, wayland (native), xwayland (x11)", value);
        return ExitCode::usage_error;
    }
    options.transport = *parsed;
    return std::nullopt;
}

optional<ExitCode> resolve_capture_backend(const boost::program_options::variables_map &vm, Options &options) {
    if (vm.count("capture-backend") == 0) return std::nullopt;
    const auto value = vm["capture-backend"].as<std::string>();
    const auto parsed = parse_backend(value);
    if (!parsed) {
        fmt::println(stderr, "error: 未知截图后端: {}，可选值: client (默认), kms, shm, dmabuf", value);
        return ExitCode::usage_error;
    }
    options.capture_backend = *parsed;
    return std::nullopt;
}

optional<ExitCode> resolve_environment(const std::vector<std::string> &entries, Options &options) {
    for (const auto &entry : entries) {
        const auto separator = entry.find('=');
        if (separator == std::string::npos || separator == 0) {
            fmt::println(stderr, "error: --env expects KEY=VALUE");
            return ExitCode::usage_error;
        }
        options.environment.emplace_back(entry.substr(0, separator), entry.substr(separator + 1));
    }
    return std::nullopt;
}

optional<ExitCode> validate_timeouts(const Options &options) {
    struct Timeout {
        const char *flag;
        int value;
    };
    // clang-format off
    const Timeout timeouts[] = {
        {"--stale-timeout", options.stale_timeout},
        {"--native-timeout", options.native_timeout},
        {"--fallback-timeout", options.fallback_timeout},
        {"--content-timeout", options.content_timeout},
    };
    // clang-format on
    for (const auto &timeout : timeouts) {
        if (timeout.value > 0) continue;
        fmt::println("error: {} requires a positive value", timeout.flag);
        return ExitCode::usage_error;
    }
    return std::nullopt;
}

/// Debug categories are surfaced through WCAS_DEBUG (the C++ umbrella gate);
/// the remaining flags set their own WCAS_DEBUG_<CATEGORY> so a single
/// category can be traced without pulling in the rest.
void export_debug_environment(const Options &options) {
    if (options.debug.all || options.debug.capture) setenv("WCAS_DEBUG", "1", 1);
    if (options.debug.dmabuf) setenv("WCAS_DEBUG_DMABUF", "1", 1);
    if (options.debug.harness) setenv("WCAS_DEBUG_HARNESS", "1", 1);
    if (options.debug.proxy) setenv("WCAS_DEBUG_PROXY", "1", 1);
    if (options.debug.input) setenv("WCAS_DEBUG_INPUT", "1", 1);
    if (options.debug.xwayland) setenv("WCAS_DEBUG_XWAYLAND", "1", 1);
    if (options.debug.wire) setenv("WCAS_DEBUG_WIRE", "1", 1);
    if (options.probe_dmabuf) setenv("WCAS_DMABUF_PROBE", "1", 1);
}

/// Fills `options` from argv. Returns an exit code when the caller must stop
/// (0 for --help, 2 for invalid input), otherwise nullopt.
optional<ExitCode> parse_arguments(int argc, char **argv, Options &options) {
    namespace po = boost::program_options;

    std::vector<std::string> env_entries;
    OptionBindings bindings;
    auto description = make_options_description(options, env_entries, bindings);

    po::variables_map vm;
    try {
        po::store(po::command_line_parser(argc, argv).options(description).run(), vm);
        po::notify(vm);
    } catch (const po::error &error) {
        fmt::println(stderr, "error: [{}] {}", error, error.what());
        return ExitCode::usage_error;
    }

    if (vm.count("help") != 0) {
        print_help(argv[0], stdout);
        return ExitCode::success;
    }

    if (const auto exit_code = resolve_graphics_api(vm, options)) return exit_code;
    if (const auto exit_code = resolve_transport(vm, options)) return exit_code;
    if (const auto exit_code = resolve_capture_backend(vm, options)) return exit_code;
    if (const auto exit_code = resolve_environment(env_entries, options)) return exit_code;

    if (bindings.debug_rawdump) setenv("WCAS_DUMP_RAW_DEBUG", "1", 1);
    if (vm.count("test-dmabuf") != 0) options.test_dmabuf_fd = vm["test-dmabuf"].as<int>();
    if (bindings.no_gpu) options.gpu_accelerated = false;
    if (bindings.proton)
        options.mode = "proton";
    else if (bindings.wine)
        options.mode = "wine";
    else if (bindings.umu)
        options.mode = "umu";

    if (const auto exit_code = validate_timeouts(options)) return exit_code;

    export_debug_environment(options);
    return std::nullopt;
}

}   // namespace wcasrun
