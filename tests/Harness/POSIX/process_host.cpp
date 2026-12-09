#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include <chrono>
#include <thread>

#include "SKL/WCAS/Private/Harness/POSIX/ProcessHost.h"

using namespace skl::wcas::impl::harness::posix;

using namespace skl::wcas;

int main() {
    {
        ProcessSpec spec;
        spec.program = "/bin/true";
        spec.inherit_diagnostics = false;
        ProcessHost host;
        auto spawned = host.spawn(spec);
        assert(spawned.has_value());
        assert(host.pid() > 0);

        bool exited = false;
        for (int i = 0; i < 100 && !exited; ++i) {
            exited = host.poll_exited();
            if (!exited) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        assert(exited);
        assert(!host.alive());
    }

    {
        // Native launches must not leak the host's DISPLAY into Wine/Proton:
        // otherwise Wine renders through Xwayland and never connects to the
        // WCAS proxy.
        assert(::setenv("DISPLAY", ":0", 1) == 0);
        ProcessSpec spec;
        spec.program = "/bin/sh";
        spec.args = {"-c", "test -z \"$DISPLAY\" && test \"$WAYLAND_DISPLAY\" = wcas-test"};
        spec.wayland_socket = "wcas-test";
        spec.inherit_diagnostics = false;
        ProcessHost host;
        assert(host.spawn(spec).has_value());
        bool exited = false;
        for (int i = 0; i < 100 && !exited; ++i) {
            exited = host.poll_exited();
            if (!exited) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        assert(exited);
        assert(host.exit_status() == 0);
        ::unsetenv("DISPLAY");
    }

    {
        ProcessSpec spec;
        spec.program = "/bin/sleep";
        spec.args = {"30"};
        spec.inherit_diagnostics = false;
        ProcessHost host;
        assert(host.spawn(spec).has_value());
        assert(host.alive());
        host.terminate();
        assert(!host.alive());
        assert(host.pid() == -1);
    }

    puts("process host: ok");
    return 0;
}
