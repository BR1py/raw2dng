// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace Exiv2 { class ExifData; }

struct EmbeddedLens {
  std::vector<uint8_t> opcodes;
  bool warp = false;
  bool vignetting = false;
};

struct LensGeometry {
  double width, height;
  double crop_x, crop_y, crop_width, crop_height;
};

EmbeddedLens read_embedded_lens(const std::filesystem::path &input, const Exiv2::ExifData &exif,
                                 bool little_endian, const LensGeometry &geometry);
