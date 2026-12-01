#include <stdio.h>
#include <stdint.h>

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "SKL/WCAS/Private/Geometry/Linux/Parsers.h"
#include "SKL/WCAS/Private/Geometry/Resolver.h"

namespace WCAS_IMPL geometry::linux {
namespace {

/// Run a command and capture its stdout. Returns nullopt when the tool is
/// missing or exits non-zero, so the resolver chain can fall through.
optional<std::string> run(const std::string &command) {
    std::array<char, 4'096> buffer{};
    std::string output;
    FILE *pipe = ::popen(command.c_str(), "r");
    if (pipe == nullptr) return std::nullopt;
    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        output += buffer.data();
    }
    const int status = ::pclose(pipe);
    if (status != 0) return std::nullopt;
    return output;
}

/// Parse the integer list Hyprland emits as `[...]`. The opening bracket is
/// ignored, so callers can pass the substring starting at `[`.
std::vector<int> parse_list(std::string_view text) {
    std::vector<int> values;
    std::string token;
    const auto flush = [&] {
        if (token.empty()) return;
        try {
            values.push_back(std::stoi(token));
        } catch (...) {}
        token.clear();
    };
    for (const char c : text) {
        if (c == ']') break;
        if (c == '[' || c == ',' || c == ' ' || c == '\t' || c == '\r' || c == '\n')
            flush();
        else
            token += c;
    }
    flush();
    return values;
}

class SwayResolver final : public Resolver {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "sway"; }

    [[nodiscard]] optional<cv::Rect> by_pid(int32_t pid) const override {
        const auto output = run("swaymsg -t get_tree 2>/dev/null");
        if (!output) return std::nullopt;
        const std::string marker = "\"pid\": " + std::to_string(pid);
        auto search_from = output->find(marker);
        while (search_from != std::string::npos) {
            const auto rect_at = output->rfind("\"rect\"", search_from);
            if (rect_at == std::string::npos) break;
            if (auto rect = parse(std::string_view(*output).substr(rect_at, 256))) {
                if (rect->width > 50 && rect->height > 50) return rect;
            }
            search_from = output->find(marker, search_from + marker.size());
        }
        return std::nullopt;
    }

    [[nodiscard]] optional<cv::Rect> by_size_and_title(cv::Size size, optional<std::string_view> title) const override {
        const auto output = run("swaymsg -t get_tree 2>/dev/null");
        if (!output) return std::nullopt;
        return from_swaytree(*output, size, title);
    }
};

class HyprlandResolver final : public Resolver {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "hyprland"; }

    [[nodiscard]] optional<cv::Rect> by_pid(int32_t pid) const override {
        const auto output = run("hyprctl clients -j 2>/dev/null");
        if (!output) return std::nullopt;
        const std::string marker = "\"pid\": " + std::to_string(pid);
        auto search_from = output->find(marker);
        while (search_from != std::string::npos) {
            const auto at = output->find("\"at\": [", search_from);
            const auto size = output->find("\"size\": [", search_from);
            if (at != std::string::npos && size != std::string::npos) {
                const auto at_values = parse_list(std::string_view(*output).substr(at + 7));
                const auto size_values = parse_list(std::string_view(*output).substr(size + 9));
                if (at_values.size() >= 2 && size_values.size() >= 2 && size_values[0] > 50 && size_values[1] > 50) {
                    return cv::Rect(at_values[0], at_values[1], size_values[0], size_values[1]);
                }
            }
            search_from = output->find(marker, search_from + marker.size());
        }
        return std::nullopt;
    }

    [[nodiscard]] optional<cv::Rect> by_size_and_title(cv::Size size, optional<std::string_view> title) const override {
        (void)title;
        const auto output = run("hyprctl clients -j 2>/dev/null");
        if (!output) return std::nullopt;
        std::string_view json(*output);
        size_t search_from = 0;
        while (true) {
            const auto size_at = json.find("\"size\": [", search_from);
            if (size_at == std::string_view::npos) return std::nullopt;
            const auto values = parse_list(json.substr(size_at + 9));
            if (values.size() >= 2 && values[0] == size.width && values[1] == size.height) {
                const auto at = json.rfind("\"at\": [", size_at);
                if (at != std::string_view::npos) {
                    const auto at_values = parse_list(json.substr(at + 7));
                    if (at_values.size() >= 2) return cv::Rect(at_values[0], at_values[1], size.width, size.height);
                }
            }
            search_from = size_at + 1;
        }
    }
};

class XdotoolResolver final : public Resolver {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "xdotool"; }

    [[nodiscard]] optional<cv::Rect> by_pid(int32_t pid) const override {
        const auto windows = run("xdotool search --pid " + std::to_string(pid) + " 2>/dev/null");
        if (!windows) return std::nullopt;
        std::string current;
        for (const char c : *windows) {
            if (c == '\n' || c == '\r') {
                if (!current.empty()) {
                    if (auto geometry = run("xdotool getwindowgeometry --shell " + current + " 2>/dev/null")) {
                        if (auto rect = parse_xdotool(*geometry)) {
                            if (rect->width > 50 && rect->height > 50) return rect;
                        }
                    }
                    current.clear();
                }
            } else {
                current += c;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] optional<cv::Rect> by_size_and_title(cv::Size size, optional<std::string_view> title) const override {
        const auto output = run("xdotool getactivewindow getwindowgeometry --shell 2>/dev/null");
        if (!output) return std::nullopt;
        std::string_view view(*output);
        auto rect = parse_xdotool(view);
        if (!rect || rect->width != size.width || rect->height != size.height) return std::nullopt;
        if (title.has_value()) {
            const auto window_at = view.find("WINDOW=");
            if (window_at == std::string_view::npos) return std::nullopt;
            auto window_id = view.substr(window_at + 7);
            const auto end = window_id.find_first_of("\n\r");
            if (end != std::string_view::npos) window_id = window_id.substr(0, end);
            const auto name = run("xdotool getwindowname " + std::string(window_id) + " 2>/dev/null");
            if (!name || name->find(*title) == std::string::npos) return std::nullopt;
        }
        return rect;
    }
};

}   // namespace

auto window_resolvers() -> const std::vector<std::unique_ptr<Resolver>> & {
    static const auto resolvers = [] {
        std::vector<std::unique_ptr<Resolver>> list;
        list.push_back(std::make_unique<SwayResolver>());
        list.push_back(std::make_unique<HyprlandResolver>());
        list.push_back(std::make_unique<XdotoolResolver>());
        return list;
    }();
    return resolvers;
}

}   // namespace geometry::linux

namespace WCAS_IMPL geometry {

// Platform hook: the common Lookup.cpp calls this.
auto window_resolvers() -> const std::vector<std::unique_ptr<Resolver>> & { return linux::window_resolvers(); }

}   // namespace WCAS_IMPL geometry
