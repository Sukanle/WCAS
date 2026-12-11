#pragma once

#include <filesystem>
#include <string>

#include "SKL/WCAS/Private/Harness/POSIX/ProfileConfig.h"
#include "Options.h"

namespace wcasrun {

using skl::wcas::impl::harness::posix::LaunchProfile;
using skl::wcas::impl::harness::posix::ProfileConfig;

std::string expand_profile_path(const std::string &value, const std::filesystem::path &base);

bool apply_profile(Options &options, const ProfileConfig &config, const LaunchProfile &profile,
    const std::string &config_path, std::string &error);

}   // namespace wcasrun
