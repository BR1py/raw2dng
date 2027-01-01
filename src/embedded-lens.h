// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace Exiv2 { class ExifData; }

std::vector<uint8_t> embedded_lens_opcodes(const Exiv2::ExifData &exif);
