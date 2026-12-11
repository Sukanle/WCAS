#include <stdint.h>
#include <string.h>

#include <string>
#include <vector>

#include <png.h>

#include "SKL/WCAS/Error.h"

#include "SKL/WCAS/Private/Image/Png.h"

namespace WCAS_IMPL image {
namespace {

skl::epcd::Error png_error(const png_image &image) {
    (void)image;
    return skl::wcas::from_std_errc(std::errc::io_error);
}

void fill_header(png_image &image, const skl::wcas::Image &source) {
    memset(&image, 0, sizeof(image));
    image.version = PNG_IMAGE_VERSION;
    image.width = static_cast<png_uint_32>(source.cols);
    image.height = static_cast<png_uint_32>(source.rows);
    image.format = PNG_FORMAT_BGR;
}

}   // namespace

skl::wcas::result<skl::wcas::Image> read_png(const std::string &path) {
    png_image header{};
    memset(&header, 0, sizeof(header));
    header.version = PNG_IMAGE_VERSION;
    if (png_image_begin_read_from_file(&header, path.c_str()) == 0) return png_error(header);

    header.format = PNG_FORMAT_BGR;
    skl::wcas::Image image(static_cast<int>(header.height), static_cast<int>(header.width), skl::wcas::Image::Bgr8);
    if (image.empty() || png_image_finish_read(&header, nullptr, image.data(), 0, nullptr) == 0) {
        png_image_free(&header);
        return png_error(header);
    }
    png_image_free(&header);
    return image;
}

skl::wcas::result<void> write_png(const std::string &path, const skl::wcas::Image &image) {
    if (image.empty()) return skl::wcas::from_std_errc(std::errc::invalid_argument);
    png_image header{};
    fill_header(header, image);
    if (png_image_write_to_file(&header, path.c_str(), 0, image.data(), 0, nullptr) == 0) return png_error(header);
    return skl::epcd::Status::success();
}

skl::wcas::result<std::vector<uint8_t>> encode_png(const skl::wcas::Image &image) {
    if (image.empty()) return skl::wcas::from_std_errc(std::errc::invalid_argument);
    png_image header{};
    fill_header(header, image);

    png_alloc_size_t size = 0;
    if (png_image_write_to_memory(&header, nullptr, &size, 0, image.data(), 0, nullptr) == 0) return png_error(header);
    if (size == 0) return skl::wcas::from_std_errc(std::errc::io_error);

    std::vector<uint8_t> encoded(size);
    if (png_image_write_to_memory(&header, encoded.data(), &size, 0, image.data(), 0, nullptr) == 0)
        return png_error(header);
    encoded.resize(size);
    return encoded;
}

}   // namespace WCAS_IMPL image
