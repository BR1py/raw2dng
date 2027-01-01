// SPDX-License-Identifier: GPL-2.0-or-later
#include "embedded-lens.h"

#include <exiv2/exiv2.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <utility>

namespace {

using Samples = std::vector<std::pair<double, double>>;
using Curve = std::array<double, 6>;

struct LensCurves {
  std::array<Samples, 3> warp;
  Samples gain;
};

std::vector<double> values(const Exiv2::ExifData &exif, const char *key) {
  const auto tag = exif.findKey(Exiv2::ExifKey(key));
  if(tag == exif.end() || tag->count() > 33) return {};
  std::vector<double> result;
  for(size_t i = 0; i < tag->count(); ++i) {
    const auto value = tag->toFloat(i);
    if(!std::isfinite(value)) return {};
    result.push_back(value);
  }
  return result;
}

// Maker-note layouts and radial conventions follow darktable's exif.cc and lens.cc.
LensCurves sony_curves(const Exiv2::ExifData &exif) {
  const auto d = values(exif, "Exif.SubImage1.DistortionCorrParams");
  const auto ca = values(exif, "Exif.SubImage1.ChromaticAberrationCorrParams");
  const auto v = values(exif, "Exif.SubImage1.VignettingCorrParams");
  LensCurves result;
  if(d.size() < 3 || d.front() < 2 || d.front() > 16 || std::floor(d.front()) != d.front()) return result;
  const auto n = static_cast<size_t>(d.front());
  if(d.size() <= n || ca.size() <= 2*n || v.size() <= n || ca.front() != 2*n || v.front() != n) return result;
  for(size_t i = 0; i < n; ++i) {
    const double r = (i + 0.5) / (n - 1);
    const double scale = 1 + std::ldexp(d[i+1], -14);
    result.warp[0].emplace_back(r, scale * (1 + std::ldexp(ca[i+1], -21)));
    result.warp[1].emplace_back(r, scale);
    result.warp[2].emplace_back(r, scale * (1 + std::ldexp(ca[n+i+1], -21)));
    result.gain.emplace_back(r, std::exp2(std::exp2(std::ldexp(v[i+1], -13) - 1) - 0.5));
  }
  return result;
}

LensCurves fuji_curves(const Exiv2::ExifData &exif) {
  const auto d = values(exif, "Exif.Fujifilm.GeometricDistortionParams");
  const auto ca = values(exif, "Exif.Fujifilm.ChromaticAberrationParams");
  const auto v = values(exif, "Exif.Fujifilm.VignettingParams");
  LensCurves result;
  const bool newer = d.size() == 19 && ca.size() == 29;
  if((!newer && (d.size() != 23 || ca.size() != 31)) || v.size() != d.size()) return result;
  const size_t n = newer ? 9 : 11;
  const auto crop = values(exif, "Exif.Fujifilm.CropMode");
  const double crop_factor = !crop.empty() && (crop[0] == 2 || crop[0] == 4) ? 1.25 : 1;
  for(size_t i = 0; i < n; ++i) {
    const double knot = d[i+1];
    const double ca_knot = newer ? ca[i+1] : (i ? ca[i] : 0);
    if(knot != ca_knot || knot != v[i+1] || v[n+i+1] <= 0) return {};
    const auto red = newer ? ca[i+10] : (i ? ca[i+10] : 0);
    const auto blue = newer ? ca[i+19] : (i ? ca[i+20] : 0);
    const double scale = 1 + d[n+i+1] / 100;
    if(scale <= 0) return {};
    const double source = knot * crop_factor;
    // Distortion samples are indexed by the input radius, so map them to output radii.
    result.warp[0].emplace_back(source / scale, scale * (1 + red));
    result.warp[1].emplace_back(source / scale, scale);
    result.warp[2].emplace_back(source / scale, scale * (1 + blue));
    result.gain.emplace_back(source, 100 / v[n+i+1]);
  }
  if(result.gain.front().first > 0) {
    for(auto &curve : result.warp) curve.insert(curve.begin(), {0, 1});
    result.gain.insert(result.gain.begin(), {0, 1});
  }
  return result;
}

LensCurves olympus_curves(const Exiv2::ExifData &exif) {
  auto d = values(exif, "Exif.OlympusIp.0x150a");
  auto ca = values(exif, "Exif.OlympusIp.0x150c");
  if(d.size() != 4 && ca.size() != 6) return {};
  if(d.size() != 4 || !(d[3] > 0)) d = {0, 0, 0, 1};
  if(ca.size() != 6) ca.assign(6, 0);
  LensCurves result;
  for(int i = 0; i <= 64; ++i) {
    const double r = i / 64.0;
    const double scaled = r * d[3];
    const double x = scaled * scaled;
    const double scale = d[3] * (1 + x * (d[0] + x * (d[1] + x * d[2])));
    const double src = (r * scale) * (r * scale);
    result.warp[0].emplace_back(r, scale * (1 + ca[0] + src * (ca[1] + src * ca[2])));
    result.warp[1].emplace_back(r, scale);
    result.warp[2].emplace_back(r, scale * (1 + ca[3] + src * (ca[4] + src * ca[5])));
  }
  return result;
}

double interpolate(const Samples &samples, double r) {
  const auto hi = std::lower_bound(samples.begin(), samples.end(), r,
                                    [](const auto &sample, double radius) { return sample.first < radius; });
  if(hi == samples.begin()) return hi->second;
  if(hi == samples.end()) return samples.back().second;
  const auto &lo = *(hi - 1);
  return lo.second + (hi->second - lo.second) * (r - lo.first) / (hi->first - lo.first);
}

std::optional<Curve> fit(const Samples &samples, size_t first, size_t terms) {
  if(samples.empty()) return {};
  double previous = -1;
  for(const auto &[r, scale] : samples) {
    if(!std::isfinite(r) || !std::isfinite(scale) || r < 0 || r <= previous || scale <= 0 || scale > 64) return {};
    previous = r;
  }
  // DNG opcodes use even radial polynomials. Fit over the full image radius.
  std::array<std::array<double, 7>, 6> matrix{};
  for(int i = 0; i <= 128; ++i) {
    const double r = i / 128.0;
    const double x = r * r;
    const double target = interpolate(samples, r) - double(first);
    for(size_t j = 0; j < terms; ++j) {
      for(size_t k = 0; k < terms; ++k) matrix[j][k] += std::pow(x, 2*first+j+k);
      matrix[j][terms] += std::pow(x, first+j) * target;
    }
  }
  for(size_t i = 0; i < terms; ++i) {
    const double pivot = matrix[i][i];
    for(size_t j = i; j <= terms; ++j) matrix[i][j] /= pivot;
    for(size_t row = 0; row < terms; ++row) {
      if(row == i) continue;
      const double scale = matrix[row][i];
      for(size_t j = i; j <= terms; ++j) matrix[row][j] -= scale * matrix[i][j];
    }
  }
  Curve result{};
  for(size_t i = 0; i < terms; ++i) result[i] = matrix[i][terms];
  for(int i = 0; i <= 256; ++i) {
    const double r = i / 256.0;
    double actual = double(first);
    for(size_t j = 0; j < terms; ++j) actual += result[j] * std::pow(r*r, first+j);
    const double target = interpolate(samples, r);
    // Skip malformed data and curves that the DNG polynomial cannot represent closely.
    const double tolerance = first ? 0.025 : 0.001;
    if(!std::isfinite(actual) || actual <= 0 || std::abs(actual - target) > tolerance * target) return {};
  }
  return result;
}

} // namespace

EmbeddedLens read_embedded_lens(const Exiv2::ExifData &exif) {
  const auto make = exif.findKey(Exiv2::ExifKey("Exif.Image.Make"));
  if(make == exif.end()) return {};
  auto name = make->toString();
  name.erase(name.find_last_not_of(' ') + 1);
  LensCurves curves;
  if(name == "SONY" || name == "Sony") curves = sony_curves(exif);
  else if(name == "FUJIFILM") curves = fuji_curves(exif);
  else if(name == "OLYMPUS CORPORATION" || name == "OM Digital Solutions") curves = olympus_curves(exif);
  else return {};

  const auto changed = [](const Samples &curve) {
    return std::any_of(curve.begin(), curve.end(), [](const auto &point) { return std::abs(point.second - 1) > 1e-8; });
  };
  std::array<std::optional<Curve>, 3> warp;
  if(std::any_of(curves.warp.begin(), curves.warp.end(), changed))
    for(size_t i = 0; i < warp.size(); ++i) warp[i] = fit(curves.warp[i], 0, 4);
  const bool has_warp = warp[0] && warp[1] && warp[2];
  const auto gain = changed(curves.gain) ? fit(curves.gain, 1, 5) : std::nullopt;
  if(!has_warp && !gain) return {};

  std::vector<uint8_t> bytes;
  const auto integer = [&](uint32_t value) {
    for(int shift = 24; shift >= 0; shift -= 8) bytes.push_back(uint8_t(value >> shift));
  };
  const auto real = [&](double value) {
    uint64_t bits;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    for(int shift = 56; shift >= 0; shift -= 8) bytes.push_back(uint8_t(bits >> shift));
  };
  const auto opcode = [&](uint32_t id, uint32_t size) {
    integer(id);
    integer(0x01030000); // DNG 1.3
    integer(0);
    integer(size);
  };
  integer(unsigned(has_warp) + unsigned(gain.has_value()));
  // Correct brightness in the source coordinates before warping the image.
  if(gain) {
    opcode(3, 56); // FixVignetteRadial
    for(size_t i = 0; i < 5; ++i) real((*gain)[i]);
    real(0.5);
    real(0.5);
  }
  if(has_warp) {
    opcode(1, 164); // WarpRectilinear
    integer(3);
    for(const auto &channel : warp)
      for(double coefficient : *channel) real(coefficient);
    real(0.5);
    real(0.5);
  }
  return {std::move(bytes), has_warp, gain.has_value()};
}
