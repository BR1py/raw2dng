// SPDX-License-Identifier: GPL-2.0-or-later
#include "embedded-lens.h"

#include <exiv2/exiv2.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace {

using Samples = std::vector<std::pair<double, double>>;
using Curve = std::array<double, 6>;

struct LensCurves {
  std::array<Samples, 3> warp;
  Samples gain;
  double cx = 0.5, cy = 0.5;
  bool fit_displacement = false;
};

using Bytes = std::vector<uint8_t>;

uint64_t number(const Bytes &bytes, size_t offset, size_t size, bool little = true) {
  uint64_t value = 0;
  for(size_t i = 0; i < size; ++i)
    value = (value << 8) | bytes[offset + (little ? size - i - 1 : i)];
  return value;
}

Bytes tag_bytes(const Exiv2::Exifdatum &tag) {
  if(tag.typeId() != Exiv2::undefined || tag.size() > 65536) return {};
  Bytes bytes(tag.size());
  tag.copy(bytes.data(), Exiv2::invalidByteOrder);
  return bytes;
}

double farthest_corner(double width, double height, double x, double y) {
  return std::hypot(std::max(x, width - x), std::max(y, height - y));
}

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

LensCurves panasonic_curves(const Exiv2::ExifData &exif, bool little, const LensGeometry &g) {
  // Panasonic, Nikon and Canon record layouts are documented in RAWmakase's lens-corrections.md.
  const auto shorts = [&](const char *key, size_t count) {
    std::vector<double> result;
    const auto tag = exif.findKey(Exiv2::ExifKey(key));
    if(tag == exif.end()) return result;
    const auto bytes = tag_bytes(*tag);
    if(bytes.size() != count * 2) return result;
    for(size_t i = 0; i < count; ++i) result.push_back(int16_t(number(bytes, i * 2, 2, little)));
    return result;
  };
  auto d = shorts("Exif.PanasonicRaw.0x0119", 16);
  const auto ca = shorts("Exif.PanasonicRaw.0x011b", 32);
  if(d.empty() || (int(d[7]) & 15) != 1 || d[12] <= 0) {
    d.assign(16, 0);
    d[12] = 1;
  }
  const double a = d[8] / 32768, b = d[4] / 32768, c = d[11] / 32768;
  const double scale = 1 + d[5] / 32768;
  if(scale <= 0) return {};
  std::array<Samples, 2> displacement;
  if(!ca.empty() && ca[14] == 256 && 0 < ca[17] && ca[17] < ca[16] && ca[16] < ca[4] && ca[4] < ca[11]) {
    const size_t radius[] = {17, 16, 4, 11};
    const size_t value[2][4] = {{12, 23, 8, 26}, {27, 10, 20, 29}};
    for(size_t channel = 0; channel < 2; ++channel) {
      displacement[channel].emplace_back(0, 0);
      for(size_t i = 0; i < 4; ++i) displacement[channel].emplace_back(ca[radius[i]], -ca[value[channel][i]] / 1000);
    }
  }
  LensCurves result;
  result.cx = (g.crop_x + g.crop_width / 2) / g.width;
  result.cy = (g.crop_y + g.crop_height / 2) / g.height;
  result.fit_displacement = true;
  const double reach = farthest_corner(g.width, g.height, result.cx * g.width, result.cy * g.height);
  for(int i = 0; i <= 256; ++i) {
    const double r = i / 256.0, out = r * reach / d[12];
    const double target = out * scale;
    double in = target;
    // The RW2 polynomial maps sensor pixels to corrected pixels. DNG needs its inverse.
    for(int step = 0; step < 20; ++step) {
      const double x = in * in;
      const double slope = 1 + x * (3*a + x * (5*b + x * 7*c));
      if(!(slope > 0) || in < 0) return {};
      const double delta = (in * (1 + x * (a + x * (b + x*c))) - target) / slope;
      in -= delta;
      if(std::abs(delta) < 1e-10) break;
      if(step == 19) return {};
    }
    const double green = i ? in / out : scale;
    const double px = in * d[12];
    result.warp[1].emplace_back(r, green);
    for(size_t j = 0; j < 2; ++j) {
      const auto &curve = displacement[j];
      const double correction = curve.empty() ? 0 : (px > 0 ? interpolate(curve, px) / px : curve[1].second / curve[1].first);
      result.warp[j*2].emplace_back(r, green * (1 + correction));
    }
  }
  return result;
}

LensCurves nikon_curves(const Exiv2::ExifData &exif, const LensGeometry &g) {
  Bytes info;
  for(const auto &tag : exif) {
    if(tag.tag() == 0xc7d5 && tag.groupName().compare(0, 8, "SubImage") == 0) {
      info = tag_bytes(tag);
      break;
    }
  }
  constexpr size_t base = 10;
  if(info.size() < base + 8 || std::memcmp(info.data(), "Nikon\0", 6)) return {};
  const bool little = info[base] == 'I' && info[base+1] == 'I';
  if(!little && (info[base] != 'M' || info[base+1] != 'M')) return {};
  const auto read = [&](size_t at, size_t size) { return number(info, at, size, little); };
  if(read(base+2, 2) != 42) return {};
  const size_t ifd_offset = read(base+4, 4);
  if(ifd_offset > info.size() - base - 2) return {};
  const size_t ifd = base + ifd_offset;
  const size_t count = read(ifd, 2);
  if(count > (info.size() - ifd - 2) / 12) return {};
  const auto record = [&](uint16_t id, size_t minimum) -> size_t {
    for(size_t i = 0; i < count; ++i) {
      const size_t entry = ifd + 2 + i*12;
      if(read(entry, 2) != id || read(entry+2, 2) != 7) continue;
      const size_t length = read(entry+4, 4), offset = read(entry+8, 4);
      if(offset <= info.size() - base && length <= info.size() - base - offset && length >= minimum &&
         !std::memcmp(info.data() + base + offset, "0100", 4)) return base + offset;
    }
    return 0;
  };
  const auto ratio = [&](size_t at) {
    const auto den = int32_t(read(at+4, 4));
    return den ? double(int32_t(read(at, 4))) / den : std::numeric_limits<double>::quiet_NaN();
  };
  const auto polynomial = [&](size_t at, size_t n, double r) {
    double sum = 0;
    for(size_t i = 0; i < n; ++i) sum = (sum + ratio(at+4+i*8)) * r;
    return sum;
  };
  const auto d = record(5, 0x48), v = record(6, 0x68), ca = record(7, 0x58), centre = record(8, 0x14);
  if(!d || !(info[d+4] & 1) || read(d+0x10, 4) != 4) return {};
  const double scale = 1 / (1 + ratio(d+0x40));
  const double x = g.width/2 + (centre ? ratio(centre+4) : 0);
  const double y = g.height/2 + (centre ? ratio(centre+12) : 0);
  if(!(scale > 0) || !(x > 0 && x < g.width && y > 0 && y < g.height)) return {};
  const double unit = farthest_corner(g.crop_width, g.crop_height, x-g.crop_x, y-g.crop_y);
  const double reach = farthest_corner(g.width, g.height, x, y);
  LensCurves result;
  result.cx = x / g.width;
  result.cy = y / g.height;
  result.fit_displacement = true;
  for(int i = 0; i <= 128; ++i) {
    const double r = i / 128.0, q = r * reach / unit;
    const double green = scale * (1 + polynomial(d+0x10, 4, q));
    result.warp[1].emplace_back(r, green);
    for(size_t channel = 0; channel < 2; ++channel) {
      const size_t at = ca + (channel ? 0x34 : 0x10);
      const double chromatic = ca && read(at, 4) == 3 ? ratio(at+28) + polynomial(at, 3, q) : 0;
      result.warp[channel*2].emplace_back(r, green * (1 + chromatic));
    }
    if(v && read(v+0x10, 4) == 8)
      result.gain.emplace_back(r, 1 + ratio(v+0x60) * polynomial(v+0x10, 8, q));
  }
  return result;
}

std::optional<Curve> fit(const Samples &samples, size_t first, size_t terms,
                         bool displacement = false, bool knots_only = false) {
  if(samples.empty()) return {};
  double previous = -1;
  for(const auto &[r, scale] : samples) {
    if(!std::isfinite(r) || !std::isfinite(scale) || r < 0 || r <= previous || scale <= 0 || scale > 64) return {};
    previous = r;
  }
  // DNG opcodes use even radial polynomials. Fit over the full image radius.
  std::array<std::array<double, 7>, 6> matrix{};
  const size_t count = knots_only ? samples.size() : (displacement ? 257 : 129);
  for(size_t i = 0; i < count; ++i) {
    const double r = knots_only ? samples[i].first : double(i) / (count - 1);
    const double x = r * r;
    const double target = (knots_only ? samples[i].second : interpolate(samples, r)) - double(first);
    const double weight = displacement ? x : 1;
    for(size_t j = 0; j < terms; ++j) {
      for(size_t k = 0; k < terms; ++k) matrix[j][k] += weight * std::pow(x, 2*first+j+k);
      matrix[j][terms] += weight * std::pow(x, first+j) * target;
    }
  }
  for(size_t i = 0; i < terms; ++i) {
    const double pivot = matrix[i][i];
    if(!(std::abs(pivot) > 1e-14)) return {};
    for(size_t j = i; j <= terms; ++j) matrix[i][j] /= pivot;
    for(size_t row = 0; row < terms; ++row) {
      if(row == i) continue;
      const double scale = matrix[row][i];
      for(size_t j = i; j <= terms; ++j) matrix[row][j] -= scale * matrix[i][j];
    }
  }
  Curve result{};
  for(size_t i = 0; i < terms; ++i) result[i] = matrix[i][terms];
  if(knots_only) return result;
  for(int i = 0; i <= 256; ++i) {
    const double r = i / 256.0;
    double actual = double(first);
    for(size_t j = 0; j < terms; ++j) actual += result[j] * std::pow(r*r, first+j);
    const double target = interpolate(samples, r);
    // Skip malformed data and curves that the DNG polynomial cannot represent closely.
    const double tolerance = first ? 0.025 : 0.001;
    if(!std::isfinite(actual) || actual <= 0 || std::abs(actual - target) * (displacement ? r : 1) > tolerance * target) return {};
  }
  return result;
}

Bytes canon_tables(const std::filesystem::path &input) {
  std::ifstream file(input, std::ios::binary | std::ios::ate);
  if(!file || file.tellg() < 0) return {};
  const uint64_t end = file.tellg();
  const auto read = [&](uint64_t offset, uint64_t size) -> Bytes {
    if(offset > end || size > end - offset || size > (1u << 20)) return {};
    Bytes bytes(size);
    file.seekg(offset);
    if(!file.read(reinterpret_cast<char *>(bytes.data()), size)) return {};
    return bytes;
  };
  struct Box { uint64_t begin = 0, end = 0; };
  const auto find = [&](Box within, std::string_view type, uint64_t &offset) -> Box {
    while(offset <= within.end && within.end - offset >= 8) {
      const auto bytes = read(offset, std::min<uint64_t>(16, within.end - offset));
      if(bytes.size() < 8) break;
      const auto short_size = number(bytes, 0, 4, false);
      const uint64_t header = short_size == 1 ? 16 : 8;
      if(bytes.size() < header) break;
      const uint64_t size = short_size == 1 ? number(bytes, 8, 8, false) :
                            short_size ? short_size : within.end - offset;
      if(size < header || size > within.end - offset) break;
      const Box box{offset + header, offset + size};
      offset += size;
      if(!std::memcmp(bytes.data()+4, type.data(), 4)) return box;
    }
    return {};
  };
  const auto child = [&](Box parent, std::string_view type) { return find(parent, type, parent.begin); };
  const auto moov = child({0, end}, "moov");
  for(auto offset = moov.begin; offset < moov.end;) {
    const auto track = find(moov, "trak", offset);
    if(!track.begin) break;
    const auto table = child(child(child(track, "mdia"), "minf"), "stbl");
    const auto read_box = [&](std::string_view type, size_t size) {
      const auto box = child(table, type);
      return box.end - box.begin >= size ? read(box.begin, size) : Bytes{};
    };
    const auto description = read_box("stsd", 16);
    if(description.empty() || std::memcmp(description.data()+12, "CTMD", 4)) continue;
    auto sizes = read_box("stsz", 12);
    if(sizes.empty() || number(sizes, 8, 4, false) != 1) return {};
    auto size = number(sizes, 4, 4, false);
    if(!size) {
      sizes = read_box("stsz", 16);
      if(sizes.empty()) return {};
      size = number(sizes, 12, 4, false);
    }
    auto chunks = read_box("co64", 16);
    size_t width = 8;
    if(chunks.empty()) {
      chunks = read_box("stco", 12);
      width = 4;
    }
    if(chunks.empty() || number(chunks, 4, 4, false) != 1) return {};
    const auto sample = read(number(chunks, 8, width, false), size);
    for(size_t at = 0; sample.size() - at >= 12;) {
      const size_t length = number(sample, at, 4);
      if(length < 12 || length > sample.size() - at) break;
      if(number(sample, at+4, 2) == 14) return Bytes(sample.begin()+at+12, sample.begin()+at+length);
      at += length;
    }
  }
  return {};
}

LensCurves canon_curves(const std::filesystem::path &input, const Exiv2::ExifData &exif, const LensGeometry &g) {
  const auto model = exif.findKey(Exiv2::ExifKey("Exif.Image.Model"));
  if(model == exif.end()) return {};
  const auto name = model->toString();
  const double sensor_width = name == "Canon EOS R5m2" ? 8192 : name == "Canon EOS R6 Mark III" ? 6960 : 0;
  if(!sensor_width) return {};
  const auto tables = canon_tables(input);
  if(tables.size() < 34 || (tables.size()-6) % 14) return {};
  const size_t slots = (tables.size()-6) / 14;
  constexpr double knot_mm = 0.005314;
  const double unit = sensor_width * knot_mm / 36;
  const double reach = std::hypot(g.width, g.height) / 2;
  const auto curve = [&](size_t group, size_t plane, size_t knots) -> Samples {
    const size_t count = number(tables, group*2, 2);
    if(count < 2 || count > slots) return {};
    Samples out;
    double previous = -1;
    for(size_t i = 0; i < count; ++i) {
      const double r = number(tables, 6 + 2*(knots*slots + i), 2) * unit / reach;
      if((!i && r != 0) || r <= previous) return {};
      previous = r;
      out.emplace_back(r, number(tables, 6 + 2*(plane*slots + i), 2));
    }
    return out;
  };
  const auto light = curve(0, 0, 1);
  const auto red = curve(1, 2, 4), blue = curve(1, 3, 4);
  auto distortion = curve(2, 5, 6);
  Curve warp{1, 0, 0, 0, 0, 0};
  if(distortion.size() >= 5) {
    const double last = distortion.back().first;
    distortion.erase(distortion.begin());
    for(auto &[r, ratio] : distortion) {
      r /= last;
      ratio = std::min(ratio / 16384, 1.0275);
    }
    // Adobe fits the stored ratios and applies 80% of the fitted distortion.
    if(const auto c = fit(distortion, 0, 4, true, true); c && (*c)[0] > 0) {
      for(size_t i = 1; i < 4; ++i) warp[i] = 0.8 * (*c)[i] / ((*c)[0] * std::pow(last, 2*i));
      const double corner = std::hypot(g.crop_width, g.crop_height) / (2 * reach);
      const double x = corner * corner;
      const double scale = 1 + x * (warp[1] + x * (warp[2] + x * warp[3]));
      if(!(scale > 0)) return {};
      // Only zoom when the corrected corner would sample beyond the default crop.
      for(auto &value : warp) value /= std::max(1., scale);
    }
  }
  LensCurves result;
  result.fit_displacement = true;
  for(int i = 0; i <= 256; ++i) {
    const double r = i / 256.0, x = r * r;
    const double green = warp[0] + x * (warp[1] + x * (warp[2] + x * warp[3]));
    const auto chromatic = [&](const Samples &plane) {
      return plane.empty() ? 1 : 1 + (interpolate(plane, r * green) - 16384) / 8388608;
    };
    result.warp[0].emplace_back(r, green * chromatic(red));
    result.warp[1].emplace_back(r, green);
    result.warp[2].emplace_back(r, green * chromatic(blue));
    if(!light.empty()) result.gain.emplace_back(r, 8192 / interpolate(light, r));
  }
  return result;
}

} // namespace

EmbeddedLens read_embedded_lens(const std::filesystem::path &input, const Exiv2::ExifData &exif,
                                 bool little_endian, const LensGeometry &geometry) {
  const auto make = exif.findKey(Exiv2::ExifKey("Exif.Image.Make"));
  if(make == exif.end()) return {};
  auto name = make->toString();
  name.erase(name.find_last_not_of(' ') + 1);
  LensCurves curves;
  if(name == "SONY" || name == "Sony") curves = sony_curves(exif);
  else if(name == "FUJIFILM") curves = fuji_curves(exif);
  else if(name == "OLYMPUS CORPORATION" || name == "OM Digital Solutions") curves = olympus_curves(exif);
  else if(geometry.width <= 0 || geometry.height <= 0) return {};
  else if(name == "Panasonic") curves = panasonic_curves(exif, little_endian, geometry);
  else if(name == "NIKON CORPORATION") curves = nikon_curves(exif, geometry);
  else if(name == "Canon") curves = canon_curves(input, exif, geometry);
  else return {};

  const auto changed = [](const Samples &curve) {
    return std::any_of(curve.begin(), curve.end(), [](const auto &point) { return std::abs(point.second - 1) > 1e-8; });
  };
  std::array<std::optional<Curve>, 3> warp;
  if(std::any_of(curves.warp.begin(), curves.warp.end(), changed))
    for(size_t i = 0; i < warp.size(); ++i) warp[i] = fit(curves.warp[i], 0, 4, curves.fit_displacement);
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
    real(curves.cx);
    real(curves.cy);
  }
  if(has_warp) {
    opcode(1, 164); // WarpRectilinear
    integer(3);
    for(const auto &channel : warp)
      for(double coefficient : *channel) real(coefficient);
    real(curves.cx);
    real(curves.cy);
  }
  return {std::move(bytes), has_warp, gain.has_value()};
}
