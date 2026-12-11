#pragma once

#include "SKL/WCAS/WCAS.h"

#include "Options.h"

namespace wcasrun {

using skl::wcas::ComputerUse;
using skl::wcas::ControlledApp;
using skl::wcas::LaunchConfig;

/// A launched app plus the handles bound to it. Declaration order matters: the
/// Controller points into the app and must be destroyed before it.
struct Session {
    ComputerUse harness;
    ControlledApp app;
};

LaunchConfig make_launch_config(const Options &options);

optional<Session> launch_session(const Options &options);

}   // namespace wcasrun
