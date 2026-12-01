#pragma once

#include <poll.h>
#include <unistd.h>

#include <errno.h>
#include <stddef.h>

#include <boost/compat/function_ref.hpp>

namespace wcas::cli {

struct PolledKey {
    enum class Result {
        Key,
        EndOfFile,
        OwnerGone,
        Error
    };

    Result result = Result::Error;
    char bytes[16]{};
    size_t length = 0;
};

/// Wait for one key on `fd`. While no input is ready, call `alive` every
/// `poll_ms`; when it returns false (the supervised app exited), report
/// OwnerGone so the CLI can leave the prompt without user input.
inline PolledKey poll_key(int fd, boost::compat::function_ref<bool()> alive, int poll_ms) {
    for (;;) {
        struct pollfd descriptor = {fd, POLLIN, 0};
        const int ready = ::poll(&descriptor, 1, poll_ms);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return {PolledKey::Result::Error, {}, 0};
        }
        if (ready == 0) {
            if (!alive()) return {PolledKey::Result::OwnerGone, {}, 0};
            continue;
        }

        PolledKey key;
        const ssize_t length = ::read(fd, key.bytes, sizeof(key.bytes));
        if (length < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return {PolledKey::Result::Error, {}, 0};
        }
        if (length == 0) return {PolledKey::Result::EndOfFile, {}, 0};
        key.result = PolledKey::Result::Key;
        key.length = static_cast<size_t>(length);
        return key;
    }
}

}   // namespace wcas::cli
