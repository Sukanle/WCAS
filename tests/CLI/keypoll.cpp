// Unit coverage for the CLI key poll that lets the shell notice a dead
// supervised app without waiting for user input.

#include "keypoll.h"

#include <assert.h>
#include <stdio.h>

#include <chrono>
#include <unistd.h>

using namespace wcas::cli;

int main() {
    int fds[2]{};
    assert(::pipe(fds) == 0);

    // Owner gone: no input is pending, so the poll must return promptly instead
    // of blocking forever. This is the regression that kept `wcas>` alive after
    // the launched app exited.
    const auto start = std::chrono::steady_clock::now();
    const auto gone = poll_key(fds[0], [] { return false; }, 10);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    assert(gone.result == PolledKey::Result::OwnerGone);
    assert(elapsed < std::chrono::seconds(1));

    // Pending input is returned as soon as it is available.
    assert(::write(fds[1], "x", 1) == 1);
    const auto key = poll_key(fds[0], [] { return true; }, 10);
    assert(key.result == PolledKey::Result::Key);
    assert(key.length == 1);
    assert(key.bytes[0] == 'x');

    // EOF stays distinct from owner-gone so the caller can keep its existing
    // quit behaviour.
    ::close(fds[1]);
    const auto eof = poll_key(fds[0], [] { return true; }, 10);
    assert(eof.result == PolledKey::Result::EndOfFile);
    ::close(fds[0]);

    std::printf("cli key poll unit: ok\n");
    return 0;
}
