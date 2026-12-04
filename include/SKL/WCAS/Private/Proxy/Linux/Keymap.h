#pragma once

#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

#ifdef __linux__
// #ifdef SKL_WCAS_PLATFORM_WAYLND
#  include <xkbcommon/xkbcommon.h>
// #endif
#endif

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"
#include "SKL/WCAS/Private/Proxy/Linux/Conn.h"

namespace WCAS_IMPL proxy::linux {

/// Keysym a character is injected with. Control characters map to their
/// dedicated keysyms (`\n` -> Return, `\t` -> Tab, `\b` -> BackSpace,
/// `\x1b` -> Escape); everything else goes through `xkb_utf32_to_keysym`.
uint32_t keysym_for_codepoint(uint32_t codepoint);

/// RAII wrapper around an xkbcommon keymap compiled from the app's own
/// `wl_keyboard.keymap` text. The app's layout is authoritative: resolving
/// keysyms through it is what makes non-US layouts and Unicode input work,
/// instead of a hand-written evdev table.
class Keymap {
public:
    Keymap() = default;
    ~Keymap();
    Keymap(const Keymap &) = delete;
    Keymap &operator=(const Keymap &) = delete;
    Keymap(Keymap &&other) noexcept;
    Keymap &operator=(Keymap &&other) noexcept;

    [[nodiscard]] bool valid() const noexcept { return _keymap != nullptr; }

    /// Parse `text` (the keymap memfd contents, NUL-terminated region) into a
    /// compiled keymap. Returns an invalid Keymap when parsing fails.
    static Keymap parse(const std::string &text);

    [[nodiscard]] uint32_t min_keycode() const noexcept;
    [[nodiscard]] uint32_t max_keycode() const noexcept;

    /// Keysyms produced by `keycode` at `layout`/`level`.
    [[nodiscard]] std::vector<uint32_t> key_syms(uint32_t keycode, uint32_t layout, uint32_t level) const;

    /// Resolve a literal character to a keycode, preferring the unshifted
    /// level and falling back to Shift.
    struct CharResolution {
        uint32_t keycode = 0;
        bool needs_shift = false;
    };
    [[nodiscard]] optional<CharResolution> resolve_char(uint32_t codepoint) const;

    /// Keycode for the left Shift key, if the layout defines one.
    [[nodiscard]] optional<uint32_t> shift_keycode() const;

    /// Mask to OR into `wl_keyboard.modifiers.depressed` while Shift is held.
    [[nodiscard]] uint32_t shift_mask() const;

    /// Keycode producing `keysym` at either level, if any.
    [[nodiscard]] optional<uint32_t> find_keysym(uint32_t keysym) const;

    /// Modifier mask for an xkb modifier name ("Shift", "Control", "Mod1",
    /// "Mod4"). Returns std::nullopt when the layout does not define it.
    [[nodiscard]] optional<uint32_t> modifier_mask(const char *name) const;

private:
    struct ContextDeleter {
        void operator()(xkb_context *value) const noexcept;
    };
    struct KeymapDeleter {
        void operator()(xkb_keymap *value) const noexcept;
    };
    struct StateDeleter {
        void operator()(xkb_state *value) const noexcept;
    };

    using ContextPtr = std::unique_ptr<xkb_context, ContextDeleter>;
    using KeymapPtr = std::unique_ptr<xkb_keymap, KeymapDeleter>;
    using StatePtr = std::unique_ptr<xkb_state, StateDeleter>;

    ContextPtr _context;
    KeymapPtr _keymap;
    /// Per-query scratch state; only used from the injection thread.
    mutable StatePtr _state;
};

/// Read the keymap text captured from `wl_keyboard.keymap`. Returns
/// std::nullopt when no keymap has been captured yet or when the mapping
/// cannot be established.
optional<std::string> read_keymap_text(const ConnState &state);

}   // namespace proxy::linux
