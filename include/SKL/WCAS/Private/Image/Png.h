#pragma once

#include <stdint.h>

#include <string>
#include <vector>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"

namespace WCAS_IMPL image {

/// Read a PNG file into a tightly packed BGR8 image.
[[nodiscard]] skl::wcas::result<skl::wcas::Image> read_png(const std::string &path);

/// Encode a BGR8 image as a PNG file.
[[nodiscard]] skl::wcas::result<void> write_png(const std::string &path, const skl::wcas::Image &image);

/// Encode a BGR8 image as an in-memory PNG byte stream.
[[nodiscard]] skl::wcas::result<std::vector<uint8_t>> encode_png(const skl::wcas::Image &image);

}   // namespace WCAS_IMPL image
