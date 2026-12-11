#include <errno.h>
#include <signal.h>
#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <unistd.h>

#include <boost/json.hpp>
#include <boost/program_options.hpp>
#include <fmt/std.h>

#include "SKL/WCAS/WCAS.h"
#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Image/Png.h"
#include "SKL/WCAS/Private/NativeBuf/Linux/DMABufProbe.h"
#include "SKL/WCAS/Private/IPC/POSIX/Protocol.h"
#include "SKL/WCAS/Private/IPC/POSIX/Server.h"
#include "SKL/WCAS/Private/SDM/POSIX/Channel.h"
#include "SKL/WCAS/Private/Harness/POSIX/ProfileConfig.h"
#include "cmdly/terminal.h"
#include "keypoll.h"

namespace ipc = skl::wcas::impl::ipc::posix;
namespace sdm = skl::wcas::impl::sdm::posix;
using namespace skl::wcas::impl::harness::posix;
using namespace skl::wcas::impl::native_buf::linux;

namespace {

using namespace skl::wcas;

volatile sig_atomic_t g_ipc_stop = 0;

void handle_ipc_stop(int) { g_ipc_stop = 1; }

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

    [[nodiscard]] std::string describe() const {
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

optional<LaunchTransport> parse_transport(const std::string &value) {
    if (value == "auto") return LaunchTransport::Auto;
    if (value == "wayland" || value == "native") return LaunchTransport::Wayland;
    if (value == "xwayland" || value == "x11") return LaunchTransport::XWayland;
    return std::nullopt;
}

void print_usage() {
    fmt::println(
        "usage: wcasrun --program EXEC [--arg ARG] "
        "[--proton|--wine|--umu] [--cli] [--serve [--socket PATH] [--detach]] "
        "[--capture-backend B] [--graphics-api A] [--transport auto|wayland|xwayland] [--debug-all] "
        "[--native-timeout SEC] [--output-dir DIR] [--test-dmabuf FD]\n"
        "       wcasrun --config FILE [--profile ID] [--list-profiles] ...");
}

/// Parse a trailing hold duration such as `3s`, `500ms`, `1.5s`.
optional<std::chrono::milliseconds> parse_hold(const std::string &token) {
    std::string number;
    std::string unit;
    for (const char c : token) {
        if (isdigit(static_cast<unsigned char>(c)) || c == '.')
            number += c;
        else
            unit += c;
    }
    if (number.empty() || unit.empty()) return std::nullopt;
    double value = 0.0;
    try {
        value = std::stod(number);
    } catch (...) {
        return std::nullopt;
    }

    if (unit == "ms") return std::chrono::milliseconds(static_cast<long long>(value));

    return std::chrono::milliseconds(static_cast<long long>(value * 1000.0));
}

/// Split an optional trailing hold duration off a key combination, so
/// `key Enter 3s` becomes combination `Enter` + hold 3s.
void split_hold(std::string &combination, std::chrono::milliseconds &hold) {
    const auto last = combination.find_last_of(" \t");
    if (last == std::string::npos) return;
    const std::string tail = combination.substr(last + 1);
    if (tail == combination) return;
    const auto parsed = parse_hold(tail);
    if (!parsed) return;
    hold = *parsed;
    combination = combination.substr(0, last);
}

/// Move the window whose app_id is `cls` to monitor `monitor` using Hyprland's
/// IPC. Wayland gives a client no way to place its own window, so this is
/// compositor-specific (Hyprland only); it fails quietly elsewhere.
int hyprctl_move_to_monitor(const std::string &cls, const std::string &monitor) {
    if (cls.empty() || monitor.empty()) return -1;
    const std::string focus = "hyprctl dispatch focuswindow class:^(" + cls + ")$ >/dev/null 2>&1";
    const std::string move = "hyprctl dispatch movewindow mon:" + monitor + " >/dev/null 2>&1";
    return system((focus + "; " + move).c_str());
}

void run_dmabuf_probe(int fd) {
    fmt::print("\n═══ DMA-BUF 同步能力测试 (FD={}) ═══\n", fd);
    DMABufSyncProbe probe(fd);
    fmt::print("{}", probe.run_all().report());
}

/// Compact label for the capture path: Vulkan -> VK, EGL -> EGL, and every
/// other source uppercased (`cpu` -> `CPU`, `shm` -> `SHM`, ...).
std::string capture_backend_label(std::string backend) {
    if (backend == "vulkan") return "VK";
    if (backend == "egl") return "EGL";
    for (char &ch : backend)
        ch = static_cast<char>(::toupper(static_cast<unsigned char>(ch)));
    return backend;
}

// ── option parsing ──────────────────────────────────────────────────────────

optional<int> resolve_graphics_api(const boost::program_options::variables_map &vm, Options &options) {
    if (vm.count("graphics-api") == 0) return std::nullopt;
    const auto value = vm["graphics-api"].as<std::string>();
    const auto parsed = parse_graphics_api(value);
    if (!parsed) {
        fmt::println(stderr, "error: 未知图形 API: {}，可选值: dxvk, vulkan (vk, 原生), opengl (gl/wined3d)", value);
        return 2;
    }
    options.graphics_api = *parsed;
    return std::nullopt;
}

optional<int> resolve_transport(const boost::program_options::variables_map &vm, Options &options) {
    if (vm.count("transport") == 0) return std::nullopt;
    const auto value = vm["transport"].as<std::string>();
    const auto parsed = parse_transport(value);
    if (!parsed) {
        fmt::println(stderr, "error: 未知传输模式: {}，可选值: auto, wayland (native), xwayland (x11)", value);
        return 2;
    }
    options.transport = *parsed;
    return std::nullopt;
}

optional<int> resolve_capture_backend(const boost::program_options::variables_map &vm, Options &options) {
    if (vm.count("capture-backend") == 0) return std::nullopt;
    const auto value = vm["capture-backend"].as<std::string>();
    const auto parsed = parse_backend(value);
    if (!parsed) {
        fmt::println(stderr, "error: 未知截图后端: {}，可选值: client (默认), kms, shm, dmabuf", value);
        return 2;
    }
    options.capture_backend = *parsed;
    return std::nullopt;
}

optional<int> resolve_environment(const std::vector<std::string> &entries, Options &options) {
    for (const auto &entry : entries) {
        const auto separator = entry.find('=');
        if (separator == std::string::npos || separator == 0) {
            fmt::println(stderr, "error: --env expects KEY=VALUE");
            return 2;
        }
        options.environment.emplace_back(entry.substr(0, separator), entry.substr(separator + 1));
    }
    return std::nullopt;
}

optional<int> validate_timeouts(const Options &options) {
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
        return 2;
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
optional<int> parse_arguments(int argc, char **argv, Options &options) {
    namespace po = boost::program_options;

    std::vector<std::string> env_entries;
    bool debug_rawdump = false;
    bool no_gpu = false;
    bool proton = false;
    bool wine = false;
    bool umu = false;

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
        ("debug-rawdump", po::bool_switch(&debug_rawdump), "dump raw frames to disk")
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
        ("no-gpu", po::bool_switch(&no_gpu), "disable GPU acceleration")
        ("proton", po::bool_switch(&proton), "launch through Proton")
        ("wine", po::bool_switch(&wine), "launch through Wine")
        ("umu", po::bool_switch(&umu), "launch through umu");
    // clang-format on

    po::variables_map vm;
    try {
        po::store(po::command_line_parser(argc, argv).options(description).run(), vm);
        po::notify(vm);
    } catch (const po::error &error) {
        fmt::println(stderr, "error: [{}] {}", error, error.what());
        return 2;
    }

    if (vm.count("help") != 0) {
        fmt::print("Usage: {} [options]\n\n", argv[0]);
        fmt::print("{}", fmt::streamed(description));
        return 0;
    }

    if (const auto exit_code = resolve_graphics_api(vm, options)) return exit_code;
    if (const auto exit_code = resolve_transport(vm, options)) return exit_code;
    if (const auto exit_code = resolve_capture_backend(vm, options)) return exit_code;
    if (const auto exit_code = resolve_environment(env_entries, options)) return exit_code;

    if (debug_rawdump) setenv("WCAS_DUMP_RAW_DEBUG", "1", 1);
    if (vm.count("test-dmabuf") != 0) options.test_dmabuf_fd = vm["test-dmabuf"].as<int>();
    if (no_gpu) options.gpu_accelerated = false;
    if (proton)
        options.mode = "proton";
    else if (wine)
        options.mode = "wine";
    else if (umu)
        options.mode = "umu";

    if (const auto exit_code = validate_timeouts(options)) return exit_code;

    export_debug_environment(options);
    return std::nullopt;
}

// ── launching ───────────────────────────────────────────────────────────────

/// A launched app plus the handles bound to it. Declaration order matters: the
/// Controller points into the app and must be destroyed before it.
struct Session {
    ComputerUse harness;
    ControlledApp app;
};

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


// ── launch profiles ─────────────────────────────────────────────────────────

std::string home_directory() {
    if (const char *home = getenv("HOME"); home != nullptr) return home;
    return {};
}

std::string expand_home_value(const std::string &value) {
    if (value == "~" || value.rfind("~/", 0) == 0) {
        return (std::filesystem::path(home_directory()) / value.substr(value == "~" ? 1 : 2)).string();
    }
    if (value.rfind("$HOME/", 0) == 0) {
        return (std::filesystem::path(home_directory()) / value.substr(6)).string();
    }
    return value;
}

std::string expand_profile_path(const std::string &value, const std::filesystem::path &base) {
    if (value.empty()) return value;
    std::filesystem::path path = expand_home_value(value);
    if (path.is_relative()) path = base / path;
    return path.lexically_normal().string();
}

std::vector<long long> version_parts(const std::string &name) {
    std::vector<long long> result;
    std::string current;
    for (const char c : name) {
        if (c == '.') {
            if (current.empty()) return {};
            try {
                result.push_back(std::stoll(current));
            } catch (...) {
                return {};
            }
            current.clear();
        } else if (isdigit(static_cast<unsigned char>(c))) {
            current.push_back(c);
        } else {
            return {};
        }
    }
    if (current.empty()) return {};
    try {
        result.push_back(std::stoll(current));
    } catch (...) {
        return {};
    }
    return result;
}

std::string latest_games_exe(const std::string &launcher_command) {
    const auto root = std::filesystem::path(launcher_command).parent_path();
    if (!std::filesystem::is_directory(root)) return {};
    std::string best;
    std::vector<long long> best_version;
    for (const auto &entry : std::filesystem::directory_iterator(root)) {
        if (!entry.is_directory()) continue;
        const auto version = version_parts(entry.path().filename().string());
        if (version.empty()) continue;
        const auto candidate = entry.path() / "Games.exe";
        if (!std::filesystem::is_regular_file(candidate)) continue;
        if (best.empty()
            || std::lexicographical_compare(best_version.begin(), best_version.end(), version.begin(), version.end())) {
            best = candidate.string();
            best_version = version;
        }
    }
    return best;
}

const LaunchProfile *launcher_dependency(const ProfileConfig &config, const LaunchProfile &profile) {
    for (const auto &dependency : profile.dependencies) {
        const auto *candidate = find_profile(config, dependency);
        if (candidate != nullptr && candidate->type == "launcher") return candidate;
    }
    return nullptr;
}

std::string windows_path(const std::string &host_path) {
    if (host_path.size() >= 2 && host_path[1] == ':') return host_path;
    std::string result = "Z:";
    for (const char c : host_path)
        result.push_back(c == '/' ? '\\' : c);
    return result;
}

bool apply_profile(Options &options, const ProfileConfig &config, const LaunchProfile &profile,
    const std::string &config_path, std::string &error) {
    const auto base = std::filesystem::path(config_path).parent_path();
    const std::string command = expand_profile_path(profile.command, base);
    if (command.empty()) {
        error = "profile '" + profile.id + "' has an empty command";
        return false;
    }
    const std::string dmabuf_backend = !profile.dmabuf_backend.empty() ? profile.dmabuf_backend : config.dmabuf_backend;

    std::string mode = profile.mode;
    if (mode.empty()) {
        const auto description = profile.description;
        if (description.find("proton") != std::string::npos || description.find("Proton") != std::string::npos)
            mode = "umu";
        else if (description.find("wine") != std::string::npos || description.find("Wine") != std::string::npos)
            mode = "wine";
        else if (description.find("native") != std::string::npos || description.find("Native") != std::string::npos)
            mode = "native";
    }
    if (mode.empty()) mode = std::filesystem::path(command).extension() == ".exe" ? "umu" : "native";
    options.mode = mode;
    options.program = command;
    options.args = profile.args;
    options.match_regex = profile.match;
    options.allow_activation = profile.allow_activation;
    options.environment.clear();
    for (const auto &entry : config.global_env) {
        options.environment.emplace_back(entry.key, expand_home_value(entry.value.value_or("")));
    }
    for (const auto &entry : profile.env) {
        const auto value = expand_home_value(entry.value.value_or(""));
        const auto existing = std::find_if(options.environment.begin(), options.environment.end(),
            [&](const auto &item) { return item.first == entry.key; });
        if (existing != options.environment.end())
            existing->second = value;
        else
            options.environment.emplace_back(entry.key, value);
    }

    if (!profile.transport.empty()) {
        const auto transport = parse_transport(profile.transport);
        if (!transport) {
            error = "profile '" + profile.id + "' has invalid transport: " + profile.transport;
            return false;
        }
        options.transport = *transport;
    }
    if (!profile.graphics.empty() && profile.graphics != "auto") {
        const auto graphics = parse_graphics_api(profile.graphics);
        if (!graphics) {
            error = "profile '" + profile.id + "' has invalid graphics: " + profile.graphics;
            return false;
        }
        options.graphics_api = *graphics;
    }
    if (!profile.capture_backend.empty()) {
        const auto backend = parse_backend(profile.capture_backend);
        if (!backend) {
            error = "profile '" + profile.id + "' has invalid capture_backend: " + profile.capture_backend;
            return false;
        }
        options.capture_backend = *backend;
    }

    if (profile.launch == "parent-spoof") {
        std::string parent = profile.parent;
        if (parent.empty()) {
            const auto *launcher = launcher_dependency(config, profile);
            if (launcher == nullptr) {
                error = "profile '" + profile.id + "' has an incomplete launch configuration";
                return false;
            }
            const auto launcher_command = expand_profile_path(launcher->command, base);
            parent = launcher->games_exe;
            if (parent.empty() || parent == "auto")
                parent = latest_games_exe(launcher_command);
            else
                parent = expand_profile_path(parent, base);
        } else {
            parent = expand_profile_path(parent, base);
        }
        if (parent.empty()) {
            error = "profile '" + profile.id + "' could not resolve the launch target";
            return false;
        }
        if (!std::filesystem::is_regular_file(parent)) {
            error = "profile '" + profile.id + "' parent does not exist: " + parent;
            return false;
        }

        std::string helper = profile.helper;
        if (helper.empty()) {
            if (const char *env_helper = getenv("WCAS_LAUNCH_HELPER"); env_helper != nullptr) helper = env_helper;
        }
        if (helper.empty()) helper = "wcas-launch-helper.exe";
        helper = expand_profile_path(helper, base);
        if (!std::filesystem::is_regular_file(helper)) {
            error = "profile '" + profile.id + "' helper does not exist: " + helper;
            return false;
        }

        options.program = helper;
        options.args.clear();
        options.args.push_back(windows_path(parent));
        options.args.push_back(windows_path(command));
        for (const auto &arg : profile.args)
            options.args.push_back(arg);
        if (options.match_regex.empty()) options.match_regex = std::filesystem::path(command).filename().string();
        options.mode = "umu";
    }
    if (!dmabuf_backend.empty()) ::setenv("WCAS_DMABUF_BACKEND", dmabuf_backend.c_str(), 1);
    return true;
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

// ── interactive shell ───────────────────────────────────────────────────────

struct FrameBarrier {
    uint64_t commits = 0;
    uint64_t frames = 0;
};

double clamp_axis(double value, int extent) {
    if (extent <= 0) return value;
    return std::clamp(value, 0.0, static_cast<double>(extent - 1));
}

bool is_quit_command(const std::string &command) { return command == "quit" || command == "exit" || command == "q"; }

/// cmdly's `readLine()` blocks inside `getKey()` until the user presses a key.
/// That keeps the shell alive at the prompt after the supervised app exits,
/// because `Shell::run()` only re-checks `is_alive()` after a line is entered.
/// Poll stdin with a short timeout so the loop can notice the exit and inject
/// Ctrl-D, which cmdly turns into the same "exit" path as an explicit quit.
class SessionAwareIO final : public cmdly::StandardIO {
public:
    explicit SessionAwareIO(boost::compat::move_only_function<bool()> alive, int poll_ms = 100)
        : _alive(std::move(alive))
        , _poll_ms(poll_ms) {}

    cmdly::Key getKey() override {
        enterRawMode();
        cmdly::Key key = cmdly::Key::Ctrl('d');
        const auto polled = wcas::cli::poll_key(STDIN_FILENO, _alive, _poll_ms);
        if (polled.result == wcas::cli::PolledKey::Result::Key) {
            key = polled.length == 1 ? cmdly::Key(polled.bytes[0])
                                     : cmdly::Key(std::string(polled.bytes, static_cast<size_t>(polled.length)));
        }
        exitRawMode();
        return key;
    }

private:
    boost::compat::move_only_function<bool()> _alive;
    int _poll_ms;
};

/// Reads one command line at a time and runs it against a launched app.
class Shell {
public:
    Shell(Session session, Options options);
    ~Shell();

    void run();
    void serve();

private:
    using Handler = void (Shell::*)(std::istringstream &);

    struct CommandSpec {
        std::string_view name;
        Handler handler;
    };

    // dispatch / setup
    bool dispatch(const std::string &command, std::istringstream &input);
    void create_terminal();
    void print_startup() const;
    boost::json::object handle_ipc(const boost::json::object &request);
    bool ensure_sdm_channel(size_t bytes, std::string &error);
    bool write_sdm_frame(const Image &image, std::string &error);
    boost::json::object sdm_metadata();
    void stop_sdm_pump();

    // cursor and frame bookkeeping
    void refresh_frame_size();
    void clamp_cursor();
    void sync_cursor_from_device();
    [[nodiscard]] FrameBarrier frame_barrier() const;
    bool wait_for_new_frame(const FrameBarrier &before, int timeout_ms) const;

    // input helpers
    void report_error(const skl::epcd::Error &error) const;
    void sleep_for_key_delay() const;
    void move_cursor();
    void move_to(double x, double y);
    void click_at(const std::string &arguments);
    void nudge(bool vertical, bool positive);
    void inject_key(const std::string &combination, std::chrono::milliseconds hold);
    [[nodiscard]] bool direction_delta(std::string direction, double distance, double &dx, double &dy) const;
    [[nodiscard]] bool try_click_hold(const std::string &token, std::istringstream &args);
    [[nodiscard]] std::string target_app_id() const;
    void select_index(int index);
    void select_by_name(const std::string &name);
    void capture_screenshot(bool wait_fresh);

    // commands
    void cmd_help(std::istringstream &input);
    void cmd_status(std::istringstream &input);
    void cmd_cursor(std::istringstream &input);
    void cmd_list(std::istringstream &input);
    void cmd_surfaces(std::istringstream &input);
    void cmd_activation(std::istringstream &input);
    void cmd_monitor(std::istringstream &input);
    void cmd_sessions(std::istringstream &input);
    void cmd_target(std::istringstream &input);
    void cmd_screenshot(std::istringstream &input);
    void cmd_drag(std::istringstream &input);
    void cmd_move(std::istringstream &input);
    void cmd_click(std::istringstream &input);
    void cmd_up(std::istringstream &input);
    void cmd_down(std::istringstream &input);
    void cmd_left(std::istringstream &input);
    void cmd_right(std::istringstream &input);
    void cmd_center(std::istringstream &input);
    void cmd_key(std::istringstream &input);
    void cmd_hold(std::istringstream &input);
    void cmd_release(std::istringstream &input);
    void cmd_escape(std::istringstream &input);
    void cmd_type(std::istringstream &input);
    void cmd_testdmabuf(std::istringstream &input);

    static const CommandSpec _commands[];

    Session _session;
    Options _options;
    Controller _controller;
    std::unique_ptr<sdm::Channel> _sdm_channel;
    sdm::FrameInfo _sdm_info{};
    std::mutex _sdm_mutex;
    std::thread _sdm_pump_thread;
    std::atomic<bool> _sdm_pump_stop{false};
    std::atomic<uint64_t> _sdm_pump_attempts{0};
    std::atomic<uint64_t> _sdm_pump_writes{0};
    std::atomic<uint64_t> _sdm_pump_errors{0};
    std::string _ipc_path;
    Size _frame;
    uint32_t _screenshot = 0;
    double _mouse_x = -1;
    double _mouse_y = -1;
    // Last compositor-reported position we saw, and whether the CLI cursor was
    // last set by the physical device (true) or by our own injection (false).
    double _device_x = -1.0;
    double _device_y = -1.0;
    bool _cursor_is_device = false;
    std::unique_ptr<cmdly::Terminal> _terminal;
};

// clang-format off
const Shell::CommandSpec Shell::_commands[] = {
    {"help", &Shell::cmd_help},
    {"?", &Shell::cmd_help},
    {"status", &Shell::cmd_status},
    {"cursor", &Shell::cmd_cursor},
    {"pxy", &Shell::cmd_cursor},
    {"list", &Shell::cmd_list},
    {"windows", &Shell::cmd_list},
    {"ls", &Shell::cmd_list},
    {"surfaces", &Shell::cmd_surfaces},
    {"activation", &Shell::cmd_activation},
    {"monitor", &Shell::cmd_monitor},
    {"output", &Shell::cmd_monitor},
    {"sessions", &Shell::cmd_sessions},
    {"target", &Shell::cmd_target},
    {"select", &Shell::cmd_target},
    {"screenshot", &Shell::cmd_screenshot},
    {"ss", &Shell::cmd_screenshot},
    {"drag", &Shell::cmd_drag},
    {"move", &Shell::cmd_move},
    {"click", &Shell::cmd_click},
    {"up", &Shell::cmd_up},
    {"w", &Shell::cmd_up},
    {"down", &Shell::cmd_down},
    {"s", &Shell::cmd_down},
    {"left", &Shell::cmd_left},
    {"a", &Shell::cmd_left},
    {"right", &Shell::cmd_right},
    {"d", &Shell::cmd_right},
    {"center", &Shell::cmd_center},
    {"c", &Shell::cmd_center},
    {"key", &Shell::cmd_key},
    {"press", &Shell::cmd_key},
    {"k", &Shell::cmd_key},
    {"hold", &Shell::cmd_hold},
    {"release", &Shell::cmd_release},
    {"escape", &Shell::cmd_escape},
    {"esc", &Shell::cmd_escape},
    {"type", &Shell::cmd_type},
    {"testdmabuf", &Shell::cmd_testdmabuf},
};
// clang-format on

Shell::Shell(Session session, Options options)
    : _session(std::move(session))
    , _options(std::move(options)) {
    auto result = _session.app.controller();
    if (result) {
        _controller = std::move(result.value());
    } else {
        fmt::println(stderr, "controller: {}", error_message(result.error()));
    }
}

Shell::~Shell() { stop_sdm_pump(); }

void Shell::stop_sdm_pump() {
    _sdm_pump_stop.store(true, std::memory_order_release);
    if (_sdm_pump_thread.joinable()) _sdm_pump_thread.join();
    _sdm_pump_stop.store(false, std::memory_order_release);
}

bool Shell::write_sdm_frame(const Image &image, std::string &error) {
    error.clear();
    if (image.empty() || image.depth() != Image::Depth8U || (image.channels() != 3 && image.channels() != 4)) {
        error = "unsupported capture format for SDM";
        return false;
    }
    const size_t bytes = image.step[0] * image.rows;
    if (bytes > std::numeric_limits<uint32_t>::max()) {
        error = "frame too large for SDM channel";
        return false;
    }

    std::lock_guard lock(_sdm_mutex);
    if (!ensure_sdm_channel(bytes, error)) return false;

    sdm::FrameInfo info;
    info.width = static_cast<uint32_t>(image.cols);
    info.height = static_cast<uint32_t>(image.rows);
    info.stride = static_cast<uint32_t>(image.step[0]);
    info.format = image.channels() == 3 ? sdm::PixelFormat::Bgr8 : sdm::PixelFormat::Bgra8;
    info.timestamp_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    if (!_sdm_channel->write(image.data(), bytes, info, error)) return false;
    _sdm_info = info;
    return true;
}

boost::json::object Shell::sdm_metadata() {
    std::lock_guard lock(_sdm_mutex);
    boost::json::object result;
    result["running"] = _sdm_pump_thread.joinable() && !_sdm_pump_stop.load(std::memory_order_acquire);
    result["attempts"] = _sdm_pump_attempts.load(std::memory_order_acquire);
    result["writes"] = _sdm_pump_writes.load(std::memory_order_acquire);
    result["errors"] = _sdm_pump_errors.load(std::memory_order_acquire);
    const std::string backend = capture_backend_label(_session.app.last_capture_backend());
    if (!backend.empty()) result["backend"] = backend;
    if (!_sdm_channel) return result;
    result["channel"] = _sdm_channel->name();
    result["seq"] = _sdm_channel->latest_seq();
    result["slot_count"] = _sdm_channel->slot_count();
    result["slot_bytes"] = _sdm_channel->slot_bytes();
    if (_sdm_info.width > 0 && _sdm_info.height > 0) {
        result["width"] = _sdm_info.width;
        result["height"] = _sdm_info.height;
        result["stride"] = _sdm_info.stride;
        result["format"] = _sdm_info.format == sdm::PixelFormat::Bgr8 ? "bgr8" : "bgra8";
    }
    return result;
}

void Shell::run() {
    print_startup();
    create_terminal();

    std::string line;
    while (_session.app.is_alive()) {
        if (_terminal)
            line = _terminal->readLine("wcas> ");
        else if (!std::getline(std::cin, line)) {
            // A desktop shortcut has no terminal and stdin is usually /dev/null.
            // Do not interpret EOF as "quit" unless the caller explicitly asked
            // for CLI mode; otherwise keep supervising the game until it exits.
            if (!_options.cli) {
                while (_session.app.is_alive())
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            break;
        }

        std::istringstream input(line);
        std::string command;
        input >> command;
        if (command.empty()) continue;
        if (is_quit_command(command)) break;
        if (!dispatch(command, input)) fmt::println("unknown command");
    }

    _session.app.stop();
}

void Shell::serve() {
    std::string path = _options.socket_path.empty() ? ipc::default_socket_path() : _options.socket_path;
    if (path.empty()) {
        fmt::println(stderr, "ipc: XDG_RUNTIME_DIR is not set and no --socket was provided");
        _session.app.stop();
        return;
    }
    _ipc_path = path;
    ipc::Server server(std::move(path), [this](const boost::json::object &request) { return handle_ipc(request); });
    std::string error;
    if (!server.start(error)) {
        fmt::println(stderr, "ipc: {}", error);
        _session.app.stop();
        return;
    }
    _ipc_path = server.path();
    fmt::println("IPC listening on {}", _ipc_path);
    g_ipc_stop = 0;
    signal(SIGINT, handle_ipc_stop);
    signal(SIGTERM, handle_ipc_stop);
    while (_session.app.is_alive() && g_ipc_stop == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    stop_sdm_pump();
    server.stop();
    if (_session.app.is_alive()) _session.app.stop();
}

boost::json::object Shell::handle_ipc(const boost::json::object &request) {
    using boost::json::array;
    using boost::json::object;

    const auto *method_it = request.find("method");
    if (method_it == request.end() || !method_it->value().is_string()) return ipc::error(-32'600, "missing method");

    const std::string method(method_it->value().as_string());
    object params;
    if (const auto *params_it = request.find("params"); params_it != request.end() && params_it->value().is_object())
        params = params_it->value().as_object();

    const auto number = [&params](std::string_view key, double fallback) {
        const auto *it = params.find(key);
        return it == params.end() ? fallback : it->value().to_number<double>();
    };
    const auto text = [&params](std::string_view key) -> std::string {
        const auto *it = params.find(key);
        return it == params.end() ? std::string{} : std::string(it->value().as_string());
    };
    const auto ok = [](boost::json::value result = boost::json::object{}) { return ipc::success(std::move(result)); };
    const auto fail = [](int code, std::string message) { return ipc::error(code, std::move(message)); };

    if (method == "hello") {
        object result;
        result["protocol"] = ipc::kProtocolVersion;
        result["pid"] = _session.app.pid();
        result["transport"] = _session.app.transport() == Transport::xwayland ? "xwayland" : "native_wayland";
        result["socket"] = _ipc_path;
        array capabilities;
        for (const char *capability : {"capture", "input", "pointer", "keyboard", "windows", "stop", "sdm", "frames"}) {
            capabilities.emplace_back(capability);
        }
        if (_controller.has_relative_pointer()) capabilities.emplace_back("relative_pointer");
        if (_controller.has_touch()) capabilities.emplace_back("touch");
        result["capabilities"] = std::move(capabilities);
        result["relative_pointer"] = _controller.has_relative_pointer();
        result["touch"] = _controller.has_touch();
        refresh_frame_size();
        if (_frame.width > 0 && _frame.height > 0) {
            result["frame"] = object{
                { "width",  _frame.width},
                {"height", _frame.height}
            };
        }
        const auto windows = _session.app.windows();
        if (!windows.empty()) result["app_id"] = windows.front().app_id;
        return ok(std::move(result));
    }

    if (method == "status") {
        refresh_frame_size();
        const auto windows = _session.app.windows();
        object result;
        result["pid"] = _session.app.pid();
        result["alive"] = _session.app.is_alive();
        result["transport"] = _session.app.transport() == Transport::xwayland ? "xwayland" : "native_wayland";
        result["commit"] = _session.app.total_commit_count();
        result["frames"] = _session.app.presented_frames();
        result["windows"] = static_cast<uint64_t>(windows.size());
        result["socket"] = _ipc_path;
        result["relative_pointer"] = _controller.has_relative_pointer();
        result["touch"] = _controller.has_touch();
        if (_frame.width > 0 && _frame.height > 0) {
            result["frame"] = object{
                { "width",  _frame.width},
                {"height", _frame.height}
            };
        }
        return ok(std::move(result));
    }

    if (method == "capture") {
        auto captured = _session.app.capture();
        if (!captured) return fail(-32'001, error_message(captured.error()));
        auto png = skl::wcas::impl::image::encode_png(captured.value());
        if (!png) return fail(-32'002, "PNG encoding failed");
        std::vector<unsigned char> encoded(png.value().begin(), png.value().end());
        _frame = Size(captured.value().cols, captured.value().rows);
        object result;
        result["format"] = "png";
        result["width"] = _frame.width;
        result["height"] = _frame.height;
        const std::string backend = capture_backend_label(_session.app.last_capture_backend());
        if (!backend.empty()) result["backend"] = backend;
        result["data"] =
            ipc::base64_encode(std::string_view(reinterpret_cast<const char *>(encoded.data()), encoded.size()));
        return ok(std::move(result));
    }

    if (method == "capture_sdm") {
        auto captured = _session.app.capture();
        if (!captured) return fail(-32'001, error_message(captured.error()));
        std::string error;
        if (!write_sdm_frame(captured.value(), error)) return fail(-32'006, std::move(error));
        _frame = Size(captured.value().cols, captured.value().rows);
        return ok(sdm_metadata());
    }

    if (method == "frames.subscribe") {
        stop_sdm_pump();
        auto captured = _session.app.capture();
        if (!captured) return fail(-32'001, error_message(captured.error()));
        std::string error;
        if (!write_sdm_frame(captured.value(), error)) return fail(-32'006, std::move(error));

        const double fps = std::clamp(number("fps", 30.0), 1.0, 240.0);
        const auto interval = std::chrono::milliseconds(std::max(1, static_cast<int>(1000.0 / fps)));
        _sdm_pump_stop.store(false, std::memory_order_release);
        _sdm_pump_attempts.store(0, std::memory_order_release);
        _sdm_pump_writes.store(0, std::memory_order_release);
        _sdm_pump_errors.store(0, std::memory_order_release);
        _sdm_pump_thread = std::thread([this, interval] {
            while (!_sdm_pump_stop.load(std::memory_order_acquire)) {
                _sdm_pump_attempts.fetch_add(1, std::memory_order_acq_rel);
                auto frame = _session.app.capture();
                if (frame) {
                    std::string error;
                    if (write_sdm_frame(frame.value(), error)) {
                        _sdm_pump_writes.fetch_add(1, std::memory_order_acq_rel);
                    } else {
                        _sdm_pump_errors.fetch_add(1, std::memory_order_acq_rel);
                    }
                } else {
                    _sdm_pump_errors.fetch_add(1, std::memory_order_acq_rel);
                }
                const auto deadline = std::chrono::steady_clock::now() + interval;
                while (!_sdm_pump_stop.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
        });

        auto metadata = sdm_metadata();
        metadata["fps"] = fps;
        metadata["running"] = true;
        return ok(std::move(metadata));
    }

    if (method == "frames.unsubscribe") {
        stop_sdm_pump();
        auto metadata = sdm_metadata();
        metadata["running"] = false;
        return ok(std::move(metadata));
    }

    if (method == "frames.status") return ok(sdm_metadata());

    if (method == "pointer.move" || method == "pointer.click") {
        refresh_frame_size();
        const double x = clamp_axis(number("x", _frame.width / 2.0), _frame.width);
        const double y = clamp_axis(number("y", _frame.height / 2.0), _frame.height);
        auto result = method == "pointer.click" ? _controller.click({x, y}) : _controller.move({x, y});
        if (!result) return fail(-32'003, error_message(result.error()));
        _mouse_x = x;
        _mouse_y = y;
        _cursor_is_device = false;
        return ok();
    }

    if (method == "pointer.scroll") {
        refresh_frame_size();
        const double x = clamp_axis(number("x", _frame.width / 2.0), _frame.width);
        const double y = clamp_axis(number("y", _frame.height / 2.0), _frame.height);
        const int dx = static_cast<int>(number("dx", 0.0));
        const int dy = static_cast<int>(number("dy", 0.0));
        auto result = _controller.scroll({x, y}, {dx, dy});
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "pointer.relative") {
        const double dx = number("dx", 0.0);
        const double dy = number("dy", 0.0);
        const bool native_relative = _controller.has_relative_pointer();
        auto result = _controller.relative_move({dx, dy});
        if (!result) return fail(-32'003, error_message(result.error()));
        object metadata;
        metadata["mode"] = _session.app.transport() == Transport::xwayland
                             ? "x11"
                             : (native_relative ? "relative" : "absolute_fallback");
        metadata["relative_pointer"] = native_relative;
        return ok(std::move(metadata));
    }

    if (method == "touch.down" || method == "touch.move" || method == "touch.up") {
        refresh_frame_size();
        const int contact = static_cast<int>(number("contact", 0.0));
        if (method == "touch.up") {
            auto result = _controller.touch_up(contact);
            if (!result) return fail(-32'003, error_message(result.error()));
            return ok();
        }
        const double x = clamp_axis(number("x", _frame.width / 2.0), _frame.width);
        const double y = clamp_axis(number("y", _frame.height / 2.0), _frame.height);
        auto result =
            method == "touch.down" ? _controller.touch_down(contact, {x, y}) : _controller.touch_move(contact, {x, y});
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "pointer.down" || method == "pointer.up" || method == "pointer.drag") {
        refresh_frame_size();
        const auto button = [&]() {
            const std::string value = text("button");
            if (value == "right") return PointerButton::right;
            if (value == "middle") return PointerButton::middle;
            return PointerButton::left;
        }();
        if (method == "pointer.up") {
            auto result = _controller.pointer_up(button);
            if (!result) return fail(-32'003, error_message(result.error()));
            return ok();
        }
        if (method == "pointer.drag") {
            const double from_x = clamp_axis(number("from_x", _frame.width / 2.0), _frame.width);
            const double from_y = clamp_axis(number("from_y", _frame.height / 2.0), _frame.height);
            const double to_x = clamp_axis(number("to_x", from_x), _frame.width);
            const double to_y = clamp_axis(number("to_y", from_y), _frame.height);
            const auto hold =
                std::chrono::milliseconds(std::clamp(static_cast<int>(number("hold_ms", 0.0)), 0, 60'000));
            auto result = _controller.press_drag({from_x, from_y}, {to_x, to_y}, hold);
            if (!result) return fail(-32'003, error_message(result.error()));
            _mouse_x = to_x;
            _mouse_y = to_y;
            _cursor_is_device = false;
            return ok();
        }
        const double x = clamp_axis(number("x", _frame.width / 2.0), _frame.width);
        const double y = clamp_axis(number("y", _frame.height / 2.0), _frame.height);
        auto result = _controller.pointer_down({x, y}, button);
        if (!result) return fail(-32'003, error_message(result.error()));
        _mouse_x = x;
        _mouse_y = y;
        _cursor_is_device = false;
        return ok();
    }

    if (method == "key.down" || method == "key.up") {
        const std::string combination = text("combo");
        if (combination.empty()) return fail(-32'602, "missing combo");
        auto result = method == "key.down" ? _controller.key_down(combination) : _controller.key_up(combination);
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "key") {
        const std::string combination = text("combo");
        if (combination.empty()) return fail(-32'602, "missing combo");
        const auto hold = std::chrono::milliseconds(static_cast<int>(number("hold_ms", 50.0)));
        auto result = _controller.key(combination, hold);
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "type") {
        const std::string value = text("text");
        if (value.empty()) return fail(-32'602, "missing text");
        auto result = _controller.type_text(value);
        if (!result) return fail(-32'003, error_message(result.error()));
        return ok();
    }

    if (method == "window.list") {
        const auto windows = _session.app.windows();
        array result;
        for (size_t index = 0; index < windows.size(); ++index) {
            const auto &window = windows[index];
            object item;
            item["index"] = static_cast<uint64_t>(index);
            item["app_id"] = window.app_id;
            item["title"] = window.title;
            item["width"] = window.width;
            item["height"] = window.height;
            item["pid"] = window.pid;
            item["selected"] = window.selected;
            result.emplace_back(std::move(item));
        }
        return ok(boost::json::value(std::move(result)));
    }

    if (method == "window.select") {
        const int index = static_cast<int>(number("index", -1.0));
        if (index < 0) return fail(-32'602, "missing index");
        auto result = _session.app.select_window(index);
        if (!result) return fail(-32'004, error_message(result.error()));
        return ok();
    }

    if (method == "stop") {
        stop_sdm_pump();
        _session.app.stop();
        return ok();
    }

    if (method == "ping") return ok();

    return fail(-32'601, "method not found: " + method);
}

bool Shell::ensure_sdm_channel(size_t bytes, std::string &error) {
    if (_sdm_channel && _sdm_channel->slot_bytes() >= bytes) return true;
    _sdm_channel.reset();
    if (bytes == 0 || bytes > std::numeric_limits<uint32_t>::max()) {
        error = "invalid SDM slot size";
        return false;
    }
    sdm::Config config;
    config.slot_count = 4;
    config.slot_bytes = static_cast<uint32_t>(bytes);
    auto channel = sdm::Channel::create(sdm::Channel::unique_name("wcas-sdm"), config, error);
    if (!channel) return false;
    _sdm_channel = std::move(channel);
    return true;
}

bool Shell::dispatch(const std::string &command, std::istringstream &input) {
    for (const auto &spec : _commands) {
        if (spec.name != command) continue;
        (this->*spec.handler)(input);
        return true;
    }
    return false;
}

void Shell::create_terminal() {
    if (::isatty(STDIN_FILENO) == 0) return;

    auto io = std::make_shared<SessionAwareIO>([this] { return _session.app.is_alive(); });
    auto history = std::make_shared<cmdly::MemoryHistory>();
    auto completion = std::make_shared<cmdly::Completion>();
    for (const auto &spec : _commands)
        completion->insert(std::string(spec.name));

    _terminal = std::make_unique<cmdly::Terminal>(io, history, completion);
    _terminal->setPromptStyle(cmdly::TextStyle(cmdly::Color::Cyan));
}

void Shell::print_startup() const {
    fmt::println("started pid= {} socket= {} transport= {}", _session.app.pid(), _session.harness.socket_name(),
        (_session.app.transport() == Transport::xwayland ? "xwayland" : "native"));
    fmt::println("capture-backend set, debug={}, output-dir={}, stale-timeout={}s", _options.debug.describe(),
        _options.output_dir, _options.stale_timeout);
    fmt::println("type `help` for the command list, `quit` to stop");
}

// ── frame / cursor bookkeeping ──────────────────────────────────────────────

/// Live size of the app's current frame. Updated from the session whenever input
/// happens, so movement tracks a window that was resized after launch instead of
/// staying bounded by its startup size.
void Shell::refresh_frame_size() {
    if (const auto size = _session.app.frame_size()) _frame = *size;
}

void Shell::clamp_cursor() {
    _mouse_x = clamp_axis(_mouse_x, _frame.width);
    _mouse_y = clamp_axis(_mouse_y, _frame.height);
}

void Shell::sync_cursor_from_device() {
    auto device = _session.app.cursor_position();
    if (!device) return;
    if (_device_x < 0) {
        // First observation: adopt it only if the CLI has no position yet.
        _device_x = device->x;
        _device_y = device->y;
        if (_mouse_x < 0 || _mouse_y < 0) {
            _mouse_x = device->x;
            _mouse_y = device->y;
            _cursor_is_device = true;
        }
        return;
    }
    // Only a *change* in the device position re-seeds the cursor, so a move we
    // just injected (which does not move the physical pointer) is not clobbered
    // by the stale device position.
    if (device->x == _device_x && device->y == _device_y) return;
    // The physical mouse moved: adopt where the user actually is.
    _device_x = device->x;
    _device_y = device->y;
    _mouse_x = device->x;
    _mouse_y = device->y;
    _cursor_is_device = true;
}

FrameBarrier Shell::frame_barrier() const {
    return FrameBarrier{_session.app.total_commit_count(), _session.app.presented_frames()};
}

/// After injecting input the app redraws asynchronously; block until a new
/// frame is on screen so the next capture reflects the input instead of a frame
/// that was already in flight. Prefer `presented_frames` (the app's
/// `wl_surface.frame` -> `wl_callback.done`), which is the strongest "new frame
/// presented" signal; fall back to commits for apps that never request frame
/// callbacks. No-op for XWayland (both counters are Wayland-only).
bool Shell::wait_for_new_frame(const FrameBarrier &before, int timeout_ms) const {
    if (_session.app.transport() != Transport::wayland) return false;
    const bool use_frames = before.frames > 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (_session.app.presented_frames() > before.frames) return true;
        if (!use_frames && _session.app.total_commit_count() > before.commits) {
            // Give the commit handler a beat to publish the frame metadata.
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

// ── input helpers ───────────────────────────────────────────────────────────

void Shell::report_error(const skl::epcd::Error &error) const {
    fmt::println(stderr, "[{}:{}] {}", error.domain, error.value, error_message(error));
}

void Shell::sleep_for_key_delay() const {
    if (_options.key_delay <= 0.0) return;
    fmt::println("key-delay: waiting {:.1f}s — focus the target window now", _options.key_delay);
    std::this_thread::sleep_for(std::chrono::duration<double>(_options.key_delay));
}

void Shell::move_cursor() {
    const auto barrier = frame_barrier();
    auto result = _controller.move({_mouse_x, _mouse_y});
    if (!result) {
        report_error(result.error());
        return;
    }
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::move_to(double x, double y) {
    const auto barrier = frame_barrier();
    auto result = _controller.move({x, y});
    if (!result) {
        report_error(result.error());
        return;
    }
    _mouse_x = x;
    _mouse_y = y;
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::click_at(const std::string &arguments) {
    double x = _mouse_x;
    double y = _mouse_y;
    std::istringstream nums(arguments);
    if (!(nums >> x >> y)) {
        if (_mouse_x < 0 || _mouse_y < 0) {
            fmt::println(stderr, "no known cursor position yet; run screenshot or move X Y");
            return;
        }
        x = _mouse_x;
        y = _mouse_y;
    }
    x = clamp_axis(x, _frame.width);
    y = clamp_axis(y, _frame.height);
    const auto barrier = frame_barrier();
    auto result = _controller.click({x, y});
    if (!result) {
        report_error(result.error());
        return;
    }
    _mouse_x = x;
    _mouse_y = y;
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::nudge(bool vertical, bool positive) {
    refresh_frame_size();
    sync_cursor_from_device();
    if (_mouse_x < 0 || _mouse_y < 0) {
        fmt::println(stderr, "no known cursor position yet; run screenshot first");
        return;
    }
    // Scale the step with the current window so a full traversal takes a similar
    // number of key presses at any window size (8% of the axis, matching the old
    // 100px step on a 1280px window).
    const double step = vertical ? (_frame.height > 0 ? _frame.height * 0.08 : 100.0)
                                 : (_frame.width > 0 ? _frame.width * 0.08 : 100.0);
    const double delta = positive ? step : -step;
    if (vertical)
        _mouse_y += delta;
    else
        _mouse_x += delta;
    clamp_cursor();
    move_cursor();
}

void Shell::inject_key(const std::string &combination, std::chrono::milliseconds hold) {
    const auto barrier = frame_barrier();
    sleep_for_key_delay();
    auto result = _controller.key(combination, hold);
    if (!result) {
        report_error(result.error());
        return;
    }
    wait_for_new_frame(barrier, 1'000);
}

bool Shell::direction_delta(std::string direction, double distance, double &dx, double &dy) const {
    for (char &c : direction)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    if (direction == "r" || direction == "right")
        dx = distance;
    else if (direction == "l" || direction == "left")
        dx = -distance;
    else if (direction == "d" || direction == "down")
        dy = distance;
    else if (direction == "t" || direction == "top" || direction == "up")
        dy = -distance;
    else if (direction == "c" || direction == "center")
        dx = dy = 0.0;
    else
        return false;
    return true;
}

/// Handles `click <hold> <direction> [distance]`; returns false when `token` is
/// not a hold duration, so the caller can treat the line as `click [x y]`.
bool Shell::try_click_hold(const std::string &token, std::istringstream &args) {
    const auto hold = parse_hold(token);
    if (!hold) return false;

    std::string direction;
    double distance = 0.0;
    args >> direction;
    args >> distance;
    double dx = 0.0;
    double dy = 0.0;
    if (!direction_delta(direction, distance, dx, dy)) {
        fmt::println(stderr,
            "usage: click <hold> <Top|Down|Left|Right|Center> [distance]  "
            "e.g. `click 4s R 300`");
        return true;
    }

    double x = _mouse_x;
    double y = _mouse_y;
    if (x < 0 || y < 0) {
        x = _frame.width > 0 ? _frame.width / 2.0 : 0.0;
        y = _frame.height > 0 ? _frame.height / 2.0 : 0.0;
    }
    const auto barrier = frame_barrier();
    auto result = _controller.press_drag({x, y}, {x + dx, y + dy}, *hold);
    if (!result) {
        report_error(result.error());
        return true;
    }
    _mouse_x = x + dx;
    _mouse_y = y + dy;
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
    return true;
}

std::string Shell::target_app_id() const {
    for (const auto &w : _session.app.windows()) {
        if (w.selected && !w.app_id.empty()) return w.app_id;
    }
    for (const auto &w : _session.app.windows()) {
        if (!w.app_id.empty()) return w.app_id;
    }
    return {};
}

void Shell::select_index(int index) {
    auto result = _session.app.select_window(index);
    if (!result) {
        report_error(result.error());
        return;
    }
    fmt::println("target = [{}]", index);
}

void Shell::select_by_name(const std::string &name) {
    const auto wins = _session.app.windows();
    int found = -1;
    for (size_t i = 0; i < wins.size(); ++i) {
        if (wins[i].app_id == name || wins[i].title == name) {
            found = static_cast<int>(i);
            break;
        }
    }
    if (found < 0) {
        fmt::println(stderr, "no window matches '{}' (run `list`)", name);
        return;
    }
    auto result = _session.app.select_window(found);
    if (!result) {
        report_error(result.error());
        return;
    }
    fmt::println("target = [{}] app_id='{}' title='{}'", found, wins[found].app_id, wins[found].title);
}

void Shell::capture_screenshot(bool wait_fresh) {
    bool attempted = false;
    bool fresh = false;
    // Hard real-time: wait until a frame newer than this command exists.
    // wait_for_new_frame uses `presented_frames` (wl_surface.frame ->
    // wl_callback.done) when the app requests those, otherwise it falls back to
    // the commit counter (apps that only use wl_display.sync).
    if (wait_fresh && _session.app.transport() == Transport::wayland) {
        attempted = true;
        fresh = wait_for_new_frame(frame_barrier(), 1'000);
    }

    auto captured = _session.app.capture();
    if (!captured) {
        fmt::println(stderr, "capture failed: [{}:{}] {}", captured.error().domain, captured.error().value,
            error_message(captured.error()));
        return;
    }
    auto name = fmt::format("screenshot-{:02}.png", ++_screenshot);
    const auto path = std::filesystem::path(_options.output_dir) / name;
    if (!skl::wcas::impl::image::write_png(path.string(), captured.value())) {
        fmt::println(stderr, "capture: failed to write {}", path.string());
        return;
    }
    auto log = std::format("saved {} ({}x{})", path.string(), captured.value().cols, captured.value().rows);
    const std::string backend = capture_backend_label(_session.app.last_capture_backend());
    if (!backend.empty()) log += fmt::format(" [{}]", backend);
    if (attempted) log += fmt::format("{}", fresh ? " fresh" : " stale");
    fmt::println("{}", log);
    _frame = Size(captured.value().cols, captured.value().rows);
    if (_mouse_x < 0 || _mouse_y < 0) {
        _mouse_x = _frame.width / 2.0;
        _mouse_y = _frame.height / 2.0;
    }
}

// ── commands ────────────────────────────────────────────────────────────────

void Shell::cmd_help(std::istringstream &) {
    struct Entry {
        const char *usage;
        const char *description;
    };
    static constexpr Entry entries[] = {
        {                              "status",    "show pid, frame size, counters and the selected target"},
        {                         "cursor, pxy",               "show the CLI cursor position and its source"},
        {                   "list, windows, ls",                    "list windows and mark the selected one"},
        {                            "surfaces",                             "list tracked Wayland surfaces"},
        {                            "sessions",                           "list connected Wayland sessions"},
        {         "target, select <index|name>",          "select a target window by index, app_id or title"},
        {                 "activation <on|off>",           "allow or block activation requests from the app"},
        {              "monitor, output <name>",              "move the target window to a Hyprland monitor"},
        {            "screenshot, ss [now|raw]",        "save a PNG; waits for a fresh frame unless now/raw"},
        {                          "move [x y]",      "move the pointer, defaulting to the current position"},
        {                      "drag <dx> <dy>",         "relative pointer motion without pressing a button"},
        {                         "click [x y]",                    "click at the current or given position"},
        {       "click <hold> <dir> [distance]", "press, drag and release; dir = Top/Down/Left/Right/Center"},
        {"up, w / down, s / left, a / right, d",                "nudge the pointer by 8% of the window size"},
        {                           "center, c",                     "move the pointer to the window center"},
        {  "key, press, k <combination> [hold]",        "press a key or chord, e.g. `key ctrl+s`, `key w+a`"},
        {                  "hold <combination>",                      "press and hold keys, e.g. `hold w+a`"},
        {               "release <combination>",                          "release keys pressed with `hold`"},
        {                         "escape, esc",                                              "press Escape"},
        {                         "type <text>",                          "type text into the target window"},
        {                     "testdmabuf [fd]",        "probe tracked or explicit DMA-BUF file descriptors"},
        {                             "help, ?",                                            "show this help"},
        {                       "quit, exit, q",                   "stop the target app and leave the shell"},
    };

    fmt::println("commands:");
    for (const auto &entry : entries)
        fmt::println("  {:<42} {}", entry.usage, entry.description);
    fmt::println("type `quit`, `exit` or `q` to leave the shell");
}

void Shell::cmd_status(std::istringstream &) {
    refresh_frame_size();
    fmt::print("pid={} alive={} commit={} frames={}", _session.app.pid(), _session.app.is_alive(),
        _session.app.total_commit_count(), _session.app.presented_frames());
    if (_frame.width > 0 && _frame.height > 0) fmt::print(" window={}x{}", _frame.width, _frame.height);
    for (const auto &w : _session.app.windows()) {
        if (!w.selected) continue;
        fmt::print(" target_pid={} target='{}'", w.pid, w.title.empty() ? w.app_id : w.title);
    }
    fmt::println("");
}

void Shell::cmd_cursor(std::istringstream &) {
    refresh_frame_size();
    optional<double> cx;
    optional<double> cy;
    const char *source = "?";
    // Adopt the physical position only if the mouse actually moved since we last
    // looked; otherwise report where we last injected.
    sync_cursor_from_device();
    if (_mouse_x >= 0 && _mouse_y >= 0) {
        cx = _mouse_x;
        cy = _mouse_y;
        source = _cursor_is_device ? "device" : "injected";
    }
    if (!cx || !cy) {
        fmt::println(
            "cursor: unknown (move the physical mouse over the app, "
            "or run screenshot/move/center first)");
        return;
    }
    fmt::print("cursor={},{} source={}", static_cast<ssize_t>(*cx), static_cast<ssize_t>(*cy), source);
    if (_frame.width > 0 && _frame.height > 0) fmt::print(" window={}x{}", _frame.width, _frame.height);
    fmt::println("");
}

void Shell::cmd_list(std::istringstream &) {
    const auto wins = _session.app.windows();
    if (wins.empty()) {
        fmt::println("no windows ({} sessions, none rendered) — try `sessions`", _session.app.sessions().size());
        return;
    }
    for (size_t i = 0; i < wins.size(); ++i) {
        const auto &w = wins[i];
        const char *origin = w.origin == WindowOrigin::Toplevel   ? "toplevel"
                           : w.origin == WindowOrigin::Subsurface ? "subsurface"
                                                                  : "bare";
        fmt::println("[{}]{} pid={} sid={} {}x{} [{}] app_id='{}' title='{}'", i, w.selected ? "*" : " ", w.pid,
            w.surface_id, w.width, w.height, origin, w.app_id, w.title);
    }
}

void Shell::cmd_surfaces(std::istringstream &) {
    const auto surfaces = _session.app.surfaces();
    if (surfaces.empty()) {
        fmt::println("no tracked surfaces");
        return;
    }
    for (const auto &s : surfaces) {
        fmt::println("pid={} sid={} role='{}' parent={} toplevel={} {}x{} frame={} seq={} app_id='{}' title='{}'",
            s.pid, s.surface_id, s.role, s.parent_surface_id, s.toplevel_id, s.width, s.height, s.has_frame ? 1 : 0,
            s.last_commit_seq, s.app_id, s.title);
    }
}

void Shell::cmd_activation(std::istringstream &input) {
    std::string value;
    input >> value;
    if (value == "on")
        _options.allow_activation = true;
    else if (value == "off")
        _options.allow_activation = false;
    _session.app.set_allow_activation(_options.allow_activation);
    fmt::println("activation = {}", _options.allow_activation ? "on" : "off");
}

void Shell::cmd_monitor(std::istringstream &input) {
    std::string name;
    input >> name;
    if (name.empty()) {
        fmt::println(stderr, "usage: monitor <DP-1|DP-2|HDMI-A-1|...>");
        return;
    }
    const auto cls = target_app_id();
    if (cls.empty()) {
        fmt::println("monitor: no window with an app_id (run `list`)");
        return;
    }
    const int rc = hyprctl_move_to_monitor(cls, name);
    fmt::println("monitor: '{}' -> {} ({})", cls, name, rc == 0 ? "ok" : "failed");
}

void Shell::cmd_sessions(std::istringstream &) {
    const auto sessions = _session.app.sessions();
    if (sessions.empty()) {
        fmt::println("no sessions");
        return;
    }
    for (const auto &s : sessions) {
        fmt::println(
            "pid={} connected={} matched={} windows={} surfaces={} toplevels={} kbd={} ptr={} keymap={} "
            "cmd='{}'",
            s.pid, s.connected, s.matched, s.windows, s.surfaces, s.toplevels, s.has_keyboard ? 1 : 0,
            s.has_pointer ? 1 : 0, s.has_keymap ? 1 : 0, s.command);
    }
}

void Shell::cmd_target(std::istringstream &input) {
    int index = -1;
    if (input >> index) {
        select_index(index);
        return;
    }
    std::string name;
    std::getline(input >> std::ws, name);
    select_by_name(name);
}

void Shell::cmd_screenshot(std::istringstream &input) {
    // Hard real-time by default: wait until the app presents a frame that is at
    // least as new as this command, so `ss` never returns a frame that predates
    // the interaction. `ss now` skips the wait.
    std::string mode;
    input >> mode;
    capture_screenshot(mode != "now" && mode != "raw");
}

void Shell::cmd_drag(std::istringstream &input) {
    // `drag <dx> <dy>`: move the view/cursor by a 2D delta **without** pressing
    // any button, so a pointer-locked camera follows the motion and the game
    // never sees a click.
    refresh_frame_size();
    sync_cursor_from_device();
    std::string arguments;
    std::getline(input >> std::ws, arguments);
    std::istringstream args(arguments);
    double dx = 0.0;
    double dy = 0.0;
    if (!(args >> dx >> dy)) {
        fmt::println(stderr, "usage: drag <dx> <dy>  e.g. `drag 300 -120`");
        return;
    }
    double x = _mouse_x;
    double y = _mouse_y;
    if (x < 0 || y < 0) {
        x = _frame.width > 0 ? _frame.width / 2.0 : 0.0;
        y = _frame.height > 0 ? _frame.height / 2.0 : 0.0;
    }
    const auto barrier = frame_barrier();
    auto result = _controller.rel_drag({x, y}, {x + dx, y + dy});
    if (!result) {
        report_error(result.error());
        return;
    }
    _mouse_x = x + dx;
    _mouse_y = y + dy;
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_move(std::istringstream &input) {
    refresh_frame_size();
    sync_cursor_from_device();
    double x = _mouse_x;
    double y = _mouse_y;
    if (!(input >> x >> y)) {
        if (_mouse_x < 0 || _mouse_y < 0) {
            fmt::println(stderr, "no known cursor position yet; run screenshot or move X Y");
            return;
        }
        x = _mouse_x;
        y = _mouse_y;
    }
    move_to(clamp_axis(x, _frame.width), clamp_axis(y, _frame.height));
}

void Shell::cmd_click(std::istringstream &input) {
    refresh_frame_size();
    sync_cursor_from_device();
    std::string arguments;
    std::getline(input >> std::ws, arguments);
    std::istringstream args(arguments);
    std::string first;
    if ((args >> first) && try_click_hold(first, args)) return;
    click_at(arguments);
}

void Shell::cmd_up(std::istringstream &) { nudge(true, false); }

void Shell::cmd_down(std::istringstream &) { nudge(true, true); }

void Shell::cmd_left(std::istringstream &) { nudge(false, false); }

void Shell::cmd_right(std::istringstream &) { nudge(false, true); }

void Shell::cmd_center(std::istringstream &) {
    auto captured = _session.app.capture();
    if (!captured) {
        fmt::println("capture failed: {}", error_message(captured.error()));
        return;
    }
    _frame = Size(captured.value().cols, captured.value().rows);
    _mouse_x = _frame.width / 2.0;
    _mouse_y = _frame.height / 2.0;
    const auto barrier = frame_barrier();
    auto result = _controller.move({_mouse_x, _mouse_y});
    if (!result) {
        report_error(result.error());
        return;
    }
    _cursor_is_device = false;
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_key(std::istringstream &input) {
    std::string combination;
    std::getline(input >> std::ws, combination);
    if (combination.empty()) {
        fmt::println(stderr,
            "usage: key <combination> [hold]  e.g. `key Enter`, `key Alt-C`, "
            "`key ctrl+s`, `key w+a`, `key Space 3s`, `key Enter 500ms`");
        return;
    }
    // An optional trailing duration makes it a long press.
    std::chrono::milliseconds hold{0};
    split_hold(combination, hold);
    inject_key(combination, hold);
}

void Shell::cmd_hold(std::istringstream &input) {
    std::string combination;
    std::getline(input >> std::ws, combination);
    if (combination.empty()) {
        fmt::println(stderr, "usage: hold <combination>  e.g. `hold w+a`, `hold ctrl`");
        return;
    }
    const auto barrier = frame_barrier();
    sleep_for_key_delay();
    auto result = _controller.key_down(combination);
    if (!result) {
        report_error(result.error());
        return;
    }
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_release(std::istringstream &input) {
    std::string combination;
    std::getline(input >> std::ws, combination);
    if (combination.empty()) {
        fmt::println(stderr, "usage: release <combination>  e.g. `release w+a`, `release ctrl`");
        return;
    }
    const auto barrier = frame_barrier();
    auto result = _controller.key_up(combination);
    if (!result) {
        report_error(result.error());
        return;
    }
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_escape(std::istringstream &) { inject_key("Escape", std::chrono::milliseconds{0}); }

void Shell::cmd_type(std::istringstream &input) {
    std::string text;
    std::getline(input >> std::ws, text);
    const auto barrier = frame_barrier();
    sleep_for_key_delay();
    auto result = _controller.type_text(text);
    if (!result) {
        report_error(result.error());
        return;
    }
    wait_for_new_frame(barrier, 1'000);
}

void Shell::cmd_testdmabuf(std::istringstream &input) {
    int fd = _options.test_dmabuf_fd.value_or(-1);
    input >> fd;
    if (fd >= 0) {
        run_dmabuf_probe(fd);
        return;
    }
    const auto tracked = tracked_dmabuf_fds();
    if (tracked.empty()) {
        fmt::println("no tracked DMA-BUF fds (use --probe-dmabuf)");
        return;
    }
    for (const int candidate : tracked)
        run_dmabuf_probe(candidate);
}

}   // namespace

int main(int argc, char **argv) {
    // cmdly writes the prompt, the echoed line and completion output straight to
    // fd 1 with write(2), bypassing stdio. Keep stdout unbuffered so fmt output
    // cannot sit in the FILE buffer and be flushed after later prompt/echo
    // writes (visible as "wcas> ..." appearing before startup/command output
    // when stdout is a pipe or a file). Must run before any stdout I/O.
    setvbuf(stdout, nullptr, _IONBF, 0);

    Options options;
    if (const auto exit_code = parse_arguments(argc, argv, options)) return *exit_code;

    std::optional<ProfileConfig> profile_config;
    if (!options.config_path.empty() || !options.profile_id.empty() || options.list_profiles) {
        if (options.config_path.empty()) {
            fmt::println(stderr, "error: --profile/--list-profiles requires --config FILE");
            return 2;
        }
        const auto config_path = expand_profile_path(options.config_path, std::filesystem::current_path());
        std::string config_error;
        profile_config = load_profile_config(config_path, config_error);
        if (!profile_config) {
            fmt::println(stderr, "error: {}", config_error);
            return 2;
        }
        if (options.list_profiles) {
            for (const auto &profile : profile_config->profiles) {
                fmt::print("{}\t{}\t{}", profile.id, profile.type, profile.target);
                if (!profile.dependencies.empty()) {
                    fmt::print("\tdepends=");
                    for (size_t i = 0; i < profile.dependencies.size(); ++i) {
                        if (i != 0) fmt::print(",");
                        fmt::print("{}", profile.dependencies[i]);
                    }
                }
                fmt::println("");
            }
            return 0;
        }
        const auto &profile_id = options.profile_id.empty() ? profile_config->default_profile : options.profile_id;
        const auto *profile = find_profile(*profile_config, profile_id);
        if (profile == nullptr) {
            fmt::println(stderr, "error: profile not found: {}", profile_id);
            return 2;
        }
        std::string profile_error;
        if (!apply_profile(options, *profile_config, *profile, config_path, profile_error)) {
            fmt::println(stderr, "error: {}", profile_error);
            return 2;
        }
    }

    // --test-dmabuf <FD>: probe a specific DMA-BUF fd and exit.
    if (options.test_dmabuf_fd) {
        run_dmabuf_probe(*options.test_dmabuf_fd);
        return 0;
    }

    if (options.program.empty()) {
        print_usage();
        return 2;
    }

    const auto stale_sdm = sdm::Channel::cleanup_stale();
    if (stale_sdm > 0) {
        fmt::println("cleaned {} stale SDM segment(s)", stale_sdm);
    }

    if (options.detach && ::setsid() < 0) {
        fmt::println(stderr, "warning: setsid failed: {}", strerror(errno));
    }

    auto session = launch_session(options);
    if (!session) return 1;

    const bool serve = options.serve;
    Shell shell(std::move(*session), std::move(options));
    if (serve) {
        shell.serve();
    } else {
        shell.run();
    }
    return 0;
}
