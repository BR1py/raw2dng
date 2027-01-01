// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace Exiv2 { class ExifData; }

struct EmbeddedLens {
  std::vector<uint8_t> opcodes;
  bool warp = false;
  bool vignetting = false;
};

EmbeddedLens read_embedded_lens(const Exiv2::ExifData &exif);
