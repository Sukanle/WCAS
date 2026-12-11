#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <filesystem>
#include <optional>
#include <string>

#include <unistd.h>

#include <fmt/std.h>

#include "SKL/WCAS/Private/Harness/POSIX/ProfileConfig.h"
#include "SKL/WCAS/Private/SDM/POSIX/Channel.h"
#include "ExitCode.h"
#include "Launch.h"
#include "Options.h"
#include "Profile.h"
#include "Shell.h"
#include "Support.h"

using namespace wcasrun;
using skl::wcas::impl::harness::posix::find_profile;
using skl::wcas::impl::harness::posix::load_profile_config;
using skl::wcas::impl::harness::posix::ProfileConfig;

namespace sdm = skl::wcas::impl::sdm::posix;

int main(int argc, char **argv) {
    // cmdly writes the prompt, the echoed line and completion output straight to
    // fd 1 with write(2), bypassing stdio. Keep stdout unbuffered so fmt output
    // cannot sit in the FILE buffer and be flushed after later prompt/echo
    // writes (visible as "wcas> ..." appearing before startup/command output
    // when stdout is a pipe or a file). Must run before any stdout I/O.
    setvbuf(stdout, nullptr, _IONBF, 0);

    Options options;
    if (const auto exit_code = parse_arguments(argc, argv, options)) return exit_status(*exit_code);

    std::optional<ProfileConfig> profile_config;
    if (!options.config_path.empty() || !options.profile_id.empty() || options.list_profiles) {
        if (options.config_path.empty()) {
            fmt::println(stderr, "error: --profile/--list-profiles requires --config FILE");
            return exit_status(ExitCode::usage_error);
        }
        const auto config_path = expand_profile_path(options.config_path, std::filesystem::current_path());
        std::string config_error;
        profile_config = load_profile_config(config_path, config_error);
        if (!profile_config) {
            fmt::println(stderr, "error: {}", config_error);
            return exit_status(ExitCode::usage_error);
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
            return exit_status(ExitCode::success);
        }
        const auto &profile_id = options.profile_id.empty() ? profile_config->default_profile : options.profile_id;
        const auto *profile = find_profile(*profile_config, profile_id);
        if (profile == nullptr) {
            fmt::println(stderr, "error: profile not found: {}", profile_id);
            return exit_status(ExitCode::usage_error);
        }
        std::string profile_error;
        if (!apply_profile(options, *profile_config, *profile, config_path, profile_error)) {
            fmt::println(stderr, "error: {}", profile_error);
            return exit_status(ExitCode::usage_error);
        }
    }

    // --test-dmabuf <FD>: probe a specific DMA-BUF fd and exit.
    if (options.test_dmabuf_fd) {
        run_dmabuf_probe(*options.test_dmabuf_fd);
        return exit_status(ExitCode::success);
    }

    if (options.program.empty()) {
        print_help(argv[0], stderr);
        return exit_status(ExitCode::usage_error);
    }

    const auto stale_sdm = sdm::Channel::cleanup_stale();
    if (stale_sdm > 0) fmt::println("cleaned {} stale SDM segment(s)", stale_sdm);

    if (options.detach && ::setsid() < 0) fmt::println(stderr, "warning: setsid failed: {}", strerror(errno));

    auto session = launch_session(options);
    if (!session) return exit_status(ExitCode::failure);

    const bool serve = options.serve;
    Shell shell(std::move(*session), std::move(options));
    if (serve)
        shell.serve();
    else
        shell.run();

    return exit_status(ExitCode::success);
}
