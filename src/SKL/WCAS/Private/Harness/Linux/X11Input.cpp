#include <stdlib.h>
#include <stdint.h>

#include <string>
#include <thread>
#include <vector>
#include <algorithm>
#include <iterator>
#include <string_view>

#ifdef WCAS_HAVE_XTEST
#  include <X11/Xlib.h>
#  include <X11/extensions/XTest.h>
#  include <X11/keysym.h>
// XInput.h defines COUNT, which collides with cv::TermCriteria::COUNT.
#  undef COUNT
// Xlib.h maps Status to int, which collides with skl::abix::Status.
#  undef Status
#endif

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Proxy/Linux/Input.h"
#include "SKL/WCAS/Private/Proxy/Linux/Keymap.h"
#include "SKL/WCAS/Private/Proxy/Linux/Keysym.h"
#include "SKL/WCAS/Private/Harness/Linux/X11Input.h"

namespace WCAS_IMPL harness::linux {
namespace {

skl::epcd::ErrorCode code(errc value) { return make_error_code(value); }

#ifdef WCAS_HAVE_XTEST
using DisplayHandle = Display;

std::vector<uint32_t> decode_utf8(std::string_view text) {
    std::vector<uint32_t> codepoints;
    for (size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i]);
        if (first < 0x80) {
            codepoints.push_back(first);
            ++i;
        } else if ((first & 0xE0) == 0xC0 && i + 1 < text.size()) {
            codepoints.push_back(
                (static_cast<uint32_t>(first & 0x1F) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3F));
            i += 2;
        } else if ((first & 0xF0) == 0xE0 && i + 2 < text.size()) {
            codepoints.push_back((static_cast<uint32_t>(first & 0x0F) << 12)
                                 | (static_cast<uint32_t>(static_cast<unsigned char>(text[i + 1]) & 0x3F) << 6)
                                 | (static_cast<unsigned char>(text[i + 2]) & 0x3F));
            i += 3;
        } else if ((first & 0xF8) == 0xF0 && i + 3 < text.size()) {
            codepoints.push_back((static_cast<uint32_t>(first & 0x07) << 18)
                                 | (static_cast<uint32_t>(static_cast<unsigned char>(text[i + 1]) & 0x3F) << 12)
                                 | (static_cast<uint32_t>(static_cast<unsigned char>(text[i + 2]) & 0x3F) << 6)
                                 | (static_cast<unsigned char>(text[i + 3]) & 0x3F));
            i += 4;
        } else {
            ++i;
        }
    }
    return codepoints;
}
#endif

}   // namespace

X11InputDevice::X11InputDevice(SessionContext *state)
    : _state(state) {}
X11InputDevice::~X11InputDevice() {
#ifdef WCAS_HAVE_XTEST
    if (_display != nullptr) XCloseDisplay(static_cast<DisplayHandle *>(_display));
#endif
    _display = nullptr;
}

DeviceKind X11InputDevice::kind() { return DeviceKind::KeyboardMouse; }
uint64_t X11InputDevice::id() { return 1; }
std::string X11InputDevice::name() { return "x11-xtest"; }
DeviceCapability X11InputDevice::capabilities() {
    return DeviceCapability::Pointer | DeviceCapability::Keyboard | DeviceCapability::Text;
}

bool X11InputDevice::connected() const { return _state && _state->bridge && _state->bridge->running(); }

bool X11InputDevice::ensure_display() const {
#ifdef WCAS_HAVE_XTEST
    if (_display != nullptr) return true;
    if (!_state || !_state->bridge || !_state->bridge->running()) return false;

    const std::string &xauthority = _state->bridge->xauthority();
    const char *previous = getenv("XAUTHORITY");
    const std::string saved = previous != nullptr ? previous : "";
    if (!xauthority.empty()) ::setenv("XAUTHORITY", xauthority.c_str(), 1);
    auto *display = XOpenDisplay(_state->bridge->display().c_str());
    if (!xauthority.empty()) {
        if (previous != nullptr)
            ::setenv("XAUTHORITY", saved.c_str(), 1);
        else
            ::unsetenv("XAUTHORITY");
    }
    if (display == nullptr) return false;
    _display = display;
    _screen = DefaultScreen(display);
    _root = RootWindow(display, _screen);
    return true;
#else
    return false;
#endif
}

bool X11InputDevice::target_origin(int &x, int &y) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return false;
    auto *display = static_cast<DisplayHandle *>(_display);
    Window root = 0;
    Window parent = 0;
    Window *children = nullptr;
    unsigned int count = 0;

    // Input coordinates are frame-local. The selected X11 target defines that
    // frame; fall back to the largest window only when no target is selected.
    if (_state && _state->selected_target.kind == TargetKind::X11Window && _state->selected_target.value != 0) {
        int dest_x = 0;
        int dest_y = 0;
        Window child = 0;
        if (XTranslateCoordinates(
                display, static_cast<Window>(_state->selected_target.value), _root, 0, 0, &dest_x, &dest_y, &child)) {
            x = dest_x;
            y = dest_y;
            return true;
        }
    }

    if (!XQueryTree(display, _root, &root, &parent, &children, &count)) return false;

    Window best = 0;
    unsigned long best_area = 0;
    for (unsigned int i = 0; i < count; ++i) {
        XWindowAttributes attributes{};
        if (!XGetWindowAttributes(display, children[i], &attributes)) continue;
        if (attributes.map_state != IsViewable) continue;
        XWindowAttributes ignored{};
        (void)ignored;
        Window child = 0;
        unsigned int width = 0;
        unsigned int height = 0;
        int window_x = 0;
        int window_y = 0;
        unsigned int border = 0;
        unsigned int depth = 0;
        if (!XGetGeometry(display, children[i], &root, &window_x, &window_y, &width, &height, &border, &depth))
            continue;
        const auto area = static_cast<unsigned long>(width) * static_cast<unsigned long>(height);
        if (area > best_area) {
            best_area = area;
            best = children[i];
        }
        (void)child;
    }
    if (children != nullptr) XFree(children);
    if (best == 0) return false;

    int dest_x = 0;
    int dest_y = 0;
    Window child = 0;
    if (!XTranslateCoordinates(display, best, _root, 0, 0, &dest_x, &dest_y, &child)) return false;
    x = dest_x;
    y = dest_y;
    return true;
#else
    (void)x;
    (void)y;
    return false;
#endif
}

bool X11InputDevice::send_key(uint32_t keycode, bool down) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return false;
    auto *display = static_cast<DisplayHandle *>(_display);
    XTestFakeKeyEvent(display, keycode, down ? True : False, CurrentTime);
    XFlush(display);
    return true;
#else
    (void)keycode;
    (void)down;
    return false;
#endif
}

result<void> X11InputDevice::move(cv::Point2d pos) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return code(errc::input_injection_failed);
    auto *display = static_cast<DisplayHandle *>(_display);
    int origin_x = 0;
    int origin_y = 0;
    if (!target_origin(origin_x, origin_y)) return code(errc::input_injection_failed);
    XTestFakeMotionEvent(
        display, _screen, origin_x + static_cast<int>(pos.x), origin_y + static_cast<int>(pos.y), CurrentTime);
    XFlush(display);
    return boost::outcome_v2::success();
#else
    (void)pos;
    return code(errc::feature_not_implemented);
#endif
}

uint64_t X11InputDevice::native_button(PointerButton button) const {
    return button == PointerButton::right ? 3u : button == PointerButton::middle ? 2u : 1u;
}

result<void> X11InputDevice::click(cv::Point2d pos, PointerButton button, uint64_t count) const {
#ifdef WCAS_HAVE_XTEST
    auto moved = move(pos);
    if (!moved) return moved;
    auto *display = static_cast<DisplayHandle *>(_display);
    const unsigned int native = native_button(button);
    for (uint64_t i = 0; i < count; ++i) {
        XTestFakeButtonEvent(display, native, True, CurrentTime);
        XTestFakeButtonEvent(display, native, False, CurrentTime);
        XFlush(display);
    }
    return boost::outcome_v2::success();
#else
    (void)pos;
    (void)button;
    (void)count;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::scroll(cv::Point2d pos, cv::Point2i dpos) const {
#ifdef WCAS_HAVE_XTEST
    auto moved = move(pos);
    if (!moved) return moved;
    auto *display = static_cast<DisplayHandle *>(_display);
    const auto press = [&](unsigned int button, int count) {
        for (int i = 0; i < count; ++i) {
            XTestFakeButtonEvent(display, button, True, CurrentTime);
            XTestFakeButtonEvent(display, button, False, CurrentTime);
        }
    };
    if (dpos.y != 0) press(dpos.y > 0 ? 5u : 4u, abs(dpos.y));
    if (dpos.x != 0) press(dpos.x > 0 ? 7u : 6u, abs(dpos.x));
    XFlush(display);
    return boost::outcome_v2::success();
#else
    (void)pos;
    (void)dpos;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::abs_drag(cv::Point2d from, cv::Point2d to) const {
#ifdef WCAS_HAVE_XTEST
    auto moved = move(from);
    if (!moved) return moved;
    auto *display = static_cast<DisplayHandle *>(_display);
    XTestFakeButtonEvent(display, 1, True, CurrentTime);
    XFlush(display);
    auto target = move(to);
    XTestFakeButtonEvent(display, 1, False, CurrentTime);
    XFlush(display);
    return target;
#else
    (void)from;
    (void)to;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::rel_drag(cv::Point2d from, cv::Point2d to) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return code(errc::input_injection_failed);
    auto *display = static_cast<DisplayHandle *>(_display);
    XTestFakeRelativeMotionEvent(
        display, static_cast<int>(to.x - from.x), static_cast<int>(to.y - from.y), CurrentTime);
    XFlush(display);
    return boost::outcome_v2::success();
#else
    (void)from;
    (void)to;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::relative_move(cv::Point2d delta) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return code(errc::input_injection_failed);
    auto *display = static_cast<DisplayHandle *>(_display);
    XTestFakeRelativeMotionEvent(display, static_cast<int>(delta.x), static_cast<int>(delta.y), CurrentTime);
    XFlush(display);
    return boost::outcome_v2::success();
#else
    (void)delta;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::press_drag(cv::Point2d from, cv::Point2d to, std::chrono::milliseconds hold) const {
#ifdef WCAS_HAVE_XTEST
    auto moved = move(from);
    if (!moved) return moved;
    auto *display = static_cast<DisplayHandle *>(_display);
    XTestFakeButtonEvent(display, 1, True, CurrentTime);
    XFlush(display);

    // Slide across the hold with the button still pressed; a single jump after
    // a stationary hold is seen as a click followed by a pointer move.
    const auto total = hold.count();
    const auto steps = total > 0 ? std::max<long long>(1, total / 50) : 1;
    const auto step_delay = std::chrono::milliseconds(total > 0 ? total / steps : 0);
    for (long long step = 1; step <= steps; ++step) {
        const double ratio = static_cast<double>(step) / static_cast<double>(steps);
        const cv::Point2d point{from.x + (to.x - from.x) * ratio, from.y + (to.y - from.y) * ratio};
        auto target = move(point);
        if (!target) {
            XTestFakeButtonEvent(display, 1, False, CurrentTime);
            XFlush(display);
            return target;
        }
        if (step_delay.count() > 0) std::this_thread::sleep_for(step_delay);
    }

    XTestFakeButtonEvent(display, 1, False, CurrentTime);
    XFlush(display);
    return boost::outcome_v2::success();
#else
    (void)from;
    (void)to;
    (void)hold;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::pointer_down(cv::Point2d pos, PointerButton button) const {
#ifdef WCAS_HAVE_XTEST
    auto moved = move(pos);
    if (!moved) return moved;
    auto *display = static_cast<DisplayHandle *>(_display);
    XTestFakeButtonEvent(display, native_button(button), True, CurrentTime);
    XFlush(display);
    return boost::outcome_v2::success();
#else
    (void)pos;
    (void)button;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::pointer_up(PointerButton button) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return code(errc::input_injection_failed);
    auto *display = static_cast<DisplayHandle *>(_display);
    XTestFakeButtonEvent(display, native_button(button), False, CurrentTime);
    XFlush(display);
    return boost::outcome_v2::success();
#else
    (void)button;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::key(std::string combination, std::chrono::milliseconds hold) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return code(errc::input_injection_failed);
    auto *display = static_cast<DisplayHandle *>(_display);
    const auto parsed = proxy::linux::parse_key_combination(combination);
    if (parsed.keys.empty()) return code(errc::input_injection_failed);

    std::vector<KeyCode> held_modifiers;
    for (const auto &modifier : parsed.modifiers) {
        const auto keysym = proxy::linux::keysym_for_key(modifier);
        if (!keysym) return code(errc::input_injection_failed);
        const auto keycode = XKeysymToKeycode(display, *keysym);
        if (keycode == 0) return code(errc::input_injection_failed);
        if (!send_key(keycode, true)) return code(errc::input_injection_failed);
        held_modifiers.push_back(keycode);
    }

    std::vector<KeyCode> keys;
    for (const auto &name : parsed.keys) {
        const auto keysym = proxy::linux::keysym_for_key(name);
        if (!keysym) return code(errc::input_injection_failed);
        const auto keycode = XKeysymToKeycode(display, *keysym);
        if (keycode == 0) return code(errc::input_injection_failed);
        if (!send_key(keycode, true)) return code(errc::input_injection_failed);
        keys.push_back(keycode);
    }
    if (hold.count() > 0) std::this_thread::sleep_for(hold);
    for (auto it = keys.rbegin(); it != keys.rend(); ++it) {
        if (!send_key(*it, false)) return code(errc::input_injection_failed);
    }
    for (auto it = held_modifiers.rbegin(); it != held_modifiers.rend(); ++it) {
        if (!send_key(*it, false)) return code(errc::input_injection_failed);
    }
    return boost::outcome_v2::success();
#else
    (void)combination;
    (void)hold;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::key_down(std::string combination) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return code(errc::input_injection_failed);
    auto *display = static_cast<DisplayHandle *>(_display);
    const auto parsed = proxy::linux::parse_key_combination(combination);
    if (parsed.keys.empty()) return code(errc::input_injection_failed);

    HeldChord chord;
    for (const auto &modifier : parsed.modifiers) {
        const auto keysym = proxy::linux::keysym_for_key(modifier);
        if (!keysym) return code(errc::input_injection_failed);
        const auto keycode = static_cast<uint32_t>(XKeysymToKeycode(display, *keysym));
        if (keycode == 0 || !send_key(keycode, true)) return code(errc::input_injection_failed);
        chord.modifiers.push_back(keycode);
    }

    for (const auto &name : parsed.keys) {
        const auto keysym = proxy::linux::keysym_for_key(name);
        if (!keysym) return code(errc::input_injection_failed);
        const auto keycode = static_cast<uint32_t>(XKeysymToKeycode(display, *keysym));
        if (keycode == 0 || !send_key(keycode, true)) return code(errc::input_injection_failed);
        chord.keys.push_back(keycode);
    }

    _held_chords.push_back(std::move(chord));
    return boost::outcome_v2::success();
#else
    (void)combination;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::key_up(std::string combination) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return code(errc::input_injection_failed);
    auto *display = static_cast<DisplayHandle *>(_display);
    const auto parsed = proxy::linux::parse_key_combination(combination);
    if (parsed.keys.empty()) return code(errc::input_injection_failed);

    std::vector<uint32_t> released;
    for (const auto &name : parsed.keys) {
        const auto keysym = proxy::linux::keysym_for_key(name);
        if (!keysym) return code(errc::input_injection_failed);
        const auto keycode = static_cast<uint32_t>(XKeysymToKeycode(display, *keysym));
        if (keycode == 0 || !send_key(keycode, false)) return code(errc::input_injection_failed);
        released.push_back(keycode);
    }

    const auto is_released = [&released](uint32_t keycode) {
        return std::find(released.begin(), released.end(), keycode) != released.end();
    };
    for (auto it = _held_chords.begin(); it != _held_chords.end();) {
        const bool owns = std::any_of(
            it->keys.begin(), it->keys.end(), [&is_released](uint32_t keycode) { return is_released(keycode); });
        if (!owns) {
            ++it;
            continue;
        }
        it->keys.erase(std::remove_if(it->keys.begin(), it->keys.end(), is_released), it->keys.end());
        if (it->keys.empty()) {
            for (auto modifier = it->modifiers.rbegin(); modifier != it->modifiers.rend(); ++modifier) {
                if (!send_key(*modifier, false)) return code(errc::input_injection_failed);
            }
            it = _held_chords.erase(it);
        } else {
            ++it;
        }
    }
    return boost::outcome_v2::success();
#else
    (void)combination;
    return code(errc::feature_not_implemented);
#endif
}

result<void> X11InputDevice::type_text(std::string text) const {
#ifdef WCAS_HAVE_XTEST
    if (!ensure_display()) return code(errc::input_injection_failed);
    auto *display = static_cast<DisplayHandle *>(_display);
    for (const auto codepoint : decode_utf8(text)) {
        bool shift = false;
        uint32_t keysym = proxy::linux::keysym_for_codepoint(codepoint);
        if (codepoint >= 'A' && codepoint <= 'Z') {
            keysym = codepoint + ('a' - 'A');
            shift = true;
        }
        const auto keycode = XKeysymToKeycode(display, keysym);
        if (keycode == 0) return code(errc::input_injection_failed);
        const auto shift_keycode = XKeysymToKeycode(display, XK_Shift_L);
        if (shift && shift_keycode == 0) return code(errc::input_injection_failed);
        if (shift && !send_key(shift_keycode, true)) return code(errc::input_injection_failed);
        if (!send_key(keycode, true) || !send_key(keycode, false)) return code(errc::input_injection_failed);
        if (shift && !send_key(shift_keycode, false)) return code(errc::input_injection_failed);
    }
    XFlush(display);
    return boost::outcome_v2::success();
#else
    (void)text;
    return code(errc::feature_not_implemented);
#endif
}

}   // namespace harness::linux
