#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <opencv2/imgcodecs.hpp>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Capture/Linux/Compositor.h"
#include "SKL/WCAS/Private/Capture/Fallback.h"
#include "SKL/WCAS/Private/Geometry/Lookup.h"

namespace WCAS_IMPL capture::linux {
namespace {

/// Run a command and capture its stdout. Returns nullopt when the tool is
/// missing or exits non-zero, so the caller can fall through to the next tool.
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

/// Directory for temporary screenshots, preferring XDG_RUNTIME_DIR.
std::string temp_path() {
    if (const char *runtime = ::getenv("XDG_RUNTIME_DIR"); runtime != nullptr)
        return std::string(runtime) + "/wcas-capture.png";
    return "/tmp/wcas-capture.png";
}

cv::Mat decode_png_file(const std::string &path) {
    cv::Mat image = cv::imread(path, cv::IMREAD_COLOR);
    ::remove(path.c_str());
    return image;
}

}   // namespace

auto via_grim(optional<cv::Rect> rect) -> result<cv::Mat> {
    const auto path = temp_path();
    std::string command = "grim -t png";
    if (rect.has_value()) command += fmt::format("-g {},{} {}x{}", rect->x, rect->y, rect->width, rect->height);
    command += " \"" + path + "\" 2>/dev/null";
    if (!run(command).has_value()) {
        return boost::outcome_v2::failure(skl::wcas::from_std_errc(std::errc::io_error));
    }
    cv::Mat image = decode_png_file(path);
    if (image.empty()) return boost::outcome_v2::failure(skl::wcas::from_std_errc(std::errc::io_error));
    return image;
}

auto via_spectacle() -> result<cv::Mat> {
    const auto path = temp_path();
    if (!run("spectacle -b -n -o \"" + path + "\" 2>/dev/null").has_value()) {
        return boost::outcome_v2::failure(skl::wcas::from_std_errc(std::errc::io_error));
    }
    cv::Mat image = decode_png_file(path);
    if (image.empty()) return boost::outcome_v2::failure(skl::wcas::from_std_errc(std::errc::io_error));
    return image;
}

auto gnome_screenshot() -> result<cv::Mat> {
    const auto path = temp_path();
    if (!run("gnome-screenshot -f \"" + path + "\" 2>/dev/null").has_value()) {
        return boost::outcome_v2::failure(skl::wcas::from_std_errc(std::errc::io_error));
    }
    cv::Mat image = decode_png_file(path);
    if (image.empty()) return boost::outcome_v2::failure(skl::wcas::from_std_errc(std::errc::io_error));
    return image;
}

auto compositor_backends() -> const std::vector<std::unique_ptr<ScreenBackend>> & {
    static const auto backends = [] {
        std::vector<std::unique_ptr<ScreenBackend>> list;
        list.push_back(std::make_unique<FunctionBackend>("grim", &via_grim));
        list.push_back(
            std::make_unique<FunctionBackend>("spectacle", [](optional<cv::Rect>) { return via_spectacle(); }));
        list.push_back(std::make_unique<FunctionBackend>(
            "gnome-screenshot", [](optional<cv::Rect>) { return gnome_screenshot(); }));
        return list;
    }();
    return backends;
}

auto compositor_screen(uint32_t pid) -> result<cv::Mat> {
    optional<cv::Rect> geometry;
    if (pid != 0) geometry = geometry::find_window(static_cast<int32_t>(pid));
    return capture_first(compositor_backends(), geometry);
}

}   // namespace capture::linux
