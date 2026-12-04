#include <string>

#include "SKL/WCAS/Private/Geometry/Linux/Parsers.h"

namespace WCAS_IMPL geometry::linux {

optional<cv::Rect::value_type> extract(std::string_view str, std::string_view key) {
    const std::string pattern = "\"" + std::string(key) + "\": ";
    const auto start = str.find(pattern);
    if (start == std::string_view::npos) return std::nullopt;
    auto rest = str.substr(start + pattern.size());
    const auto end = rest.find_first_of(",}");
    if (end != std::string_view::npos) rest = rest.substr(0, end);
    try {
        return static_cast<cv::Rect::value_type>(std::stoi(std::string(rest)));
    } catch (...) {
        return std::nullopt;
    }
}

optional<cv::Rect> parse(std::string_view str) {
    const auto x = extract(str, "x");
    const auto y = extract(str, "y");
    const auto width = extract(str, "width");
    const auto height = extract(str, "height");
    if (!x || !y || !width || !height) return std::nullopt;
    return cv::Rect(*x, *y, *width, *height);
}

optional<cv::Rect> parse_xdotool(std::string_view str) {
    auto read = [&str](std::string_view key) -> optional<int> {
        const auto at = str.find(key);
        if (at == std::string_view::npos) return std::nullopt;
        auto rest = str.substr(at + key.size());
        const auto end = rest.find_first_of("\n\r");
        if (end != std::string_view::npos) rest = rest.substr(0, end);
        try {
            return std::stoi(std::string(rest));
        } catch (...) {
            return std::nullopt;
        }
    };
    const auto x = read("X=");
    const auto y = read("Y=");
    const auto width = read("WIDTH=");
    const auto height = read("HEIGHT=");
    if (!x || !y || !width || !height) return std::nullopt;
    return cv::Rect(*x, *y, *width, *height);
}

optional<cv::Rect> from_swaytree(std::string_view json, cv::Size size, optional<std::string_view> title) {
    size_t search_from = 0;
    while (true) {
        const auto rect_at = json.find("\"rect\"", search_from);
        if (rect_at == std::string_view::npos) return std::nullopt;
        const auto open = json.find('{', rect_at);
        if (open == std::string_view::npos) return std::nullopt;
        int depth = 1;
        size_t close = open + 1;
        for (size_t i = open + 1; i < json.size(); ++i) {
            if (json[i] == '{')
                ++depth;
            else if (json[i] == '}') {
                if (--depth == 0) {
                    close = i;
                    break;
                }
            }
        }
        const auto rect = parse(json.substr(open, close - open + 1));
        if (rect && rect->width == size.width && rect->height == size.height) {
            if (!title.has_value()) return rect;
            const auto name_at = json.rfind("\"name\": \"", rect_at);
            if (name_at != std::string_view::npos) {
                auto rest = json.substr(name_at + 9);
                const auto end = rest.find('"');
                if (end != std::string_view::npos && rest.substr(0, end).find(*title) != std::string_view::npos) {
                    return rect;
                }
            }
        }
        search_from = rect_at + 1;
    }
}

}   // namespace geometry::linux
