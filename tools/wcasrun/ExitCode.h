#pragma once

namespace wcasrun {

/// Process exit status for the wcasrun launcher. The numeric values are kept
/// stable because shell scripts and desktop shortcuts match on them.
enum class ExitCode : int {
    success = 0,
    failure = 1,
    usage_error = 2,
};

constexpr int exit_status(ExitCode code) { return static_cast<int>(code); }

}   // namespace wcasrun
