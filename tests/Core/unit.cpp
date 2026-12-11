#include <assert.h>

#include <memory>
#include <string>

#ifdef _WIN32
#else
#  include <unistd.h>
#endif

#include "SKL/WCAS/WCAS.h"
#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Proxy/Linux/Conn.h"
#include "SKL/WCAS/Private/Proxy/Linux/WireMeta.h"
#include "SKL/WCAS/Private/Harness/Linux/Session.h"
#include "SKL/WCAS/Private/Proxy/Linux/Interfaces.h"

using namespace skl::wcas;
using namespace skl::wcas::impl::proxy::linux;
using namespace skl::wcas::impl::harness::linux::detail;


int main() {
    const auto *shm = skl::wcas::impl::proxy::linux::wire::find("wl_shm");
    assert(shm != nullptr);
    assert(shm->request_count > 0);
    assert(std::string(shm->requests[0].name) == "create_pool");
    assert(std::string(shm->requests[0].signature) == "nhi");
    const auto *keyboard = skl::wcas::impl::proxy::linux::wire::find("wl_keyboard");
    assert(keyboard != nullptr);
    assert(keyboard->event_count > 3);
    assert(std::string(keyboard->events[3].name) == "key");
    assert(std::string(keyboard->events[3].signature) == "uuuu");
    const auto *text_input = skl::wcas::impl::proxy::linux::wire::find("zwp_text_input_v3");
    assert(text_input != nullptr);
    assert(std::string(text_input->events[3].name) == "commit_string");
    assert(std::string(text_input->events[3].signature) == "?s");
    assert(std::string(text_input->events[5].name) == "done");
    assert(std::string(text_input->events[5].signature) == "u");
    assert(skl::wcas::impl::proxy::linux::wire::find("wl_not_a_real_interface") == nullptr);
    for (size_t i = 0; i < skl::wcas::impl::proxy::linux::wire::core_interface_count(); ++i) {
        const auto &iface = skl::wcas::impl::proxy::linux::wire::core_interfaces()[i];
        for (size_t opcode = 0; opcode < iface.request_count; ++opcode)
            assert(iface.requests[opcode].opcode == opcode);
        for (size_t opcode = 0; opcode < iface.event_count; ++opcode)
            assert(iface.events[opcode].opcode == opcode);
    }
    for (size_t i = 0; i < skl::wcas::impl::proxy::linux::wire::extension_interface_count(); ++i) {
        const auto &iface = skl::wcas::impl::proxy::linux::wire::extension_interfaces()[i];
        for (size_t opcode = 0; opcode < iface.request_count; ++opcode)
            assert(iface.requests[opcode].opcode == opcode);
        for (size_t opcode = 0; opcode < iface.event_count; ++opcode)
            assert(iface.events[opcode].opcode == opcode);
    }

    Image blank(128, 128, Image::Bgr8, Scalar(0, 0, 0));
    assert(!skl::wcas::frame_has_visible_content(blank));
    Image visible = blank.clone();
    visible.fill(Rect(0, 0, visible.cols / 2, visible.rows), Scalar(0, 255, 0));
    assert(skl::wcas::frame_has_visible_content(visible));
    auto proton = skl::wcas::LaunchConfig::proton("game.exe");
    assert(proton.program() == "game.exe");
    auto builder = skl::wcas::ComputerUse::builder().for_proton().bridge_geometry(1'280, 800);
    (void)builder;
    // Registry filtering is a lightweight name table (no protocol bindings).
    assert(skl::wcas::impl::proxy::linux::is_allowed_global("wl_compositor"));
    assert(skl::wcas::impl::proxy::linux::is_allowed_global("wl_shm"));
    assert(skl::wcas::impl::proxy::linux::is_allowed_global("xdg_wm_base"));
    assert(skl::wcas::impl::proxy::linux::is_allowed_global("zwp_linux_dmabuf_v1"));
    assert(!skl::wcas::impl::proxy::linux::is_allowed_global("zwlr_foreign_toplevel_manager_v1"));
    assert(!skl::wcas::impl::proxy::linux::is_allowed_global("unknown_private_interface"));
    assert(skl::wcas::impl::proxy::linux::is_denied_global("ext_session_lock_manager_v1"));
    assert(!skl::wcas::impl::proxy::linux::is_denied_global("wl_compositor"));

    assert(skl::wcas::error_message(skl::wcas::make_error(skl::wcas::errc::feature_not_implemented))
               .find("not implemented")
           != std::string::npos);

    // WCAS errors are an EPCD static domain and are registered with EPCD's
    // category registry. Public results carry EPCD Error values directly; the
    // value is always a failure, while success belongs to result<T>.
    assert(skl::wcas::errors_registered());
    assert(skl::wcas::register_errors());
    assert(skl::epcd::domain_owner(skl::wcas::errc_domain.descriptor.domain) == skl::epcd::owner_skl);
    assert(skl::wcas::make_error(skl::wcas::errc::feature_not_implemented)
           == skl::epcd::make_error(skl::wcas::errc_domain, 0x000C));
    assert(
        std::string(skl::epcd::message(skl::wcas::errc_domain, 0x000C)).find("not implemented") != std::string::npos);
    const auto os_error = skl::wcas::from_std_errc(std::errc::address_in_use);
    assert(os_error.domain == skl::epcd::domain::std_compat);
    assert(os_error.value == static_cast<skl::epcd::ErrorValue>(std::errc::address_in_use));

    // Success is explicit in EPCD's Result; a default-constructed result is an
    // uninitialized failure, never an accidental success.
    const skl::wcas::result<void> completed = skl::epcd::Status::success();
    assert(completed.has_value());
    const skl::wcas::result<void> uninitialized;
    assert(!uninitialized.has_value());
    const skl::wcas::result<int> value_result = 7;
    assert(value_result.value() == 7);
    const skl::wcas::result<int> error_result = skl::wcas::make_error(skl::wcas::errc::unspecified);
    assert(!error_result.has_value());
    assert(error_result.error() == skl::wcas::make_error(skl::wcas::errc::unspecified));

    // One process can open several Wayland connections (Wine). They must all be
    // tracked: keying sessions by pid used to hide every connection but the
    // last, which made a second window invisible to `list`/`target`.
    {
        auto first = std::make_shared<skl::wcas::impl::proxy::linux::ConnState>();
        first->owner_pid = 4'242;
        first->connected = true;
        auto second = std::make_shared<skl::wcas::impl::proxy::linux::ConnState>();
        second->owner_pid = 4'242;
        second->connected = true;
        skl::wcas::impl::harness::linux::detail::register_session(4'242, first);
        skl::wcas::impl::harness::linux::detail::register_session(4'242, second);
        size_t seen = 0;
        for (const auto &session : skl::wcas::impl::harness::linux::detail::sessions_for(4'242, "")) {
            if (session->owner_pid == 4'242) ++seen;
        }
        assert(seen == 2);
        skl::wcas::impl::harness::linux::detail::erase_sessions_for(4'242);
        assert(skl::wcas::impl::harness::linux::detail::sessions_for(4'242, "").empty());
    }

    // A detached `wineserver` is the normal case for umu/Proton: it connects to
    // the proxy but is not a descendant of the launched process once its
    // ancestors have exited. The pid chain alone must not be the only test, or
    // the native launch times out and kills the game even though a connected,
    // capturable session exists. Use this test process as a stand-in owner and
    // a pid it is provably not descended from.
    {
        const pid_t orphan_owner = ::getpid();
        const pid_t unrelated_root = 999'999'999;   // no process, not an ancestor
        char self_exe[4'096] = {};
        const auto exe_len = ::readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
        assert(exe_len > 0);

        auto state = std::make_shared<skl::wcas::impl::proxy::linux::ConnState>();
        state->owner_pid = orphan_owner;
        state->connected = true;
        state->capturable_surface = true;
        skl::wcas::impl::harness::linux::detail::register_session(orphan_owner, state);

        // pid-only lookup must miss it: the chain from `orphan_owner` never
        // contains `unrelated_root`.
        assert(!skl::wcas::impl::harness::linux::detail::session_for(unrelated_root));

        // The command line / executable fallback must find it.
        const std::string exe_pattern = std::string(self_exe, static_cast<size_t>(exe_len));
        assert(skl::wcas::impl::harness::linux::detail::session_for(unrelated_root, exe_pattern) == state);

        // An unrelated pattern must still miss it, so the fallback cannot match
        // every session in the process.
        assert(!skl::wcas::impl::harness::linux::detail::session_for(unrelated_root, "definitely-not-this-binary"));

        // An invalid regex must be ignored rather than throw.
        assert(!skl::wcas::impl::harness::linux::detail::session_for(unrelated_root, "([unclosed"));

        skl::wcas::impl::harness::linux::detail::erase_sessions_for(orphan_owner);
    }
    return 0;
}
