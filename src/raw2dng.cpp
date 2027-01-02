// SPDX-License-Identifier: GPL-2.0-or-later
#include <exiv2/exiv2.hpp>
// This product includes DNG technology under license by Adobe.
#include <libraw/libraw.h>
#include <jxl/encode.h>
#include <zlib.h>

#include "build-info.h"
#include "embedded-lens.h"
#include "libdngio_export.h"
#include "libdngio_libraw.h"
#include <jpeglib.h>
#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <csetjmp>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr uint32_t dngVersion_1_1_0_0 = 0x01010000;
constexpr uint32_t dngVersion_1_4_0_0 = 0x01040000;
constexpr uint32_t dngVersion_1_7_1_0 = 0x01070100;
constexpr char software_agent[] = "raw2dng " RAW2DNG_VERSION;

enum class Compression {
  uncompressed, lossless, lossless_jpeg, lossless_jxl, lossy_jxl, lossy_jxl_fullframe, lossy_linear
};

bool is_lossy_mosaic(Compression compression) {
  return compression == Compression::lossy_jxl || compression == Compression::lossy_jxl_fullframe;
}
enum class CropKind { margin, margins, rect };

struct CropSpec {
  CropKind kind;
  bool percent;
  std::vector<double> values;
  std::string option;
};

struct Options {
  Compression compression = Compression::lossless;
  std::uint32_t dng_version = dngVersion_1_7_1_0;
  int bits_per_sample = -1; // Unspecified retains the encoder default. Zero requests auto.
  int quality = 90;
  bool distance_set = false;
  fs::path output_dir;
  float distance = 1.0f;
  int effort = 7;
  int preview_size = 50;
  int preview_quality = 90;
  int crop_extension = 0;
  std::optional<CropSpec> metadata_crop;
  std::optional<CropSpec> physical_crop;
  bool physical_crop_meta = false;
  bool skip_lens_corrections = false;
  bool overwrite = false;
  bool recursive = false;
  bool verbose = false;
  bool analyze = false;
  bool list_cameras = false;
  bool embed_original = false;
  std::optional<fs::path> profiles;
  std::string camera_profile, lens_profile;
  std::vector<fs::path> inputs;

  bool profiles_disabled() const { return profiles == fs::path("none"); }
};

std::string lower(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

void build_info(std::ostream &out) {
  const auto jxl = JxlEncoderVersion();
  out << software_agent << '\n'
      << "Git revision: " RAW2DNG_REVISION "\n"
      << "Working tree at build: " RAW2DNG_STATE "\n"
      << "Git origin: " RAW2DNG_ORIGIN "\n"
      << "Build: " RAW2DNG_BUILD "\n"
      << "Compiler: " RAW2DNG_COMPILER "\n"
      << "libdngio: " << dngio_version() << '\n'
      << "LibRaw: " << LibRaw::version() << '\n'
      << "Exiv2: " << Exiv2::versionString() << " (static)\n"
      << "libjxl: " << jxl / 1000000 << '.' << jxl / 1000 % 1000 << '.' << jxl % 1000 << '\n';
}

void usage(std::ostream &out) {
  build_info(out);
  out << '\n';
  out <<
    "Usage: raw2dng [options] INPUT...\n"
    "Convert any LibRaw-supported camera raw file to DNG.\n\n"
    "      --analyze, --analyse  report DNG image and capture metadata without writing\n"
    "  -o, --output DIR          output directory (default: beside input)\n"
    "      --dng-version VERSION 1.1, 1.4, or 1.7.1 (default)\n"
    "  -c, --compression TYPE    uncompressed, lossless (default),\n"
    "                            lossy_mosaic_tile, lossy_mosaic_single (both 1.7.1),\n"
    "                            lossy-linear (1.4+)\n"
    "                            also: lossless-jpeg, lossless-jxl\n"
    "      --quality N           lossy quality, 1..100 (default: 90)\n"
    "      --bits-per-sample N   auto, 10, 12, 14, or 16\n"
    "      --distance N          override lossy JXL quality with distance, 0.01..25\n"
    "      --effort N            JXL effort, 1..9 (default: 7)\n"
    "      --preview-size N      preview edge scale, 0..100 percent (default: 50)\n"
    "      --preview-quality N   preview JPEG quality, 1..100 (default: 90)\n"
    "      --crop-margin-px X,Y            metadata crop, symmetric margins\n"
    "      --crop-margin-pct X,Y           same, in percent (without % sign)\n"
    "      --crop-margins-px L,T,R,B       metadata crop, four margins\n"
    "      --crop-margins-pct L,T,R,B      same, in percent\n"
    "      --crop-rect-px X1,Y1,X2,Y2      metadata crop rectangle\n"
    "      --crop-rect-pct X1,Y1,X2,Y2     same, in percent\n"
    "      --physical-crop-margin-{px,pct} X,Y\n"
    "      --physical-crop-margins-{px,pct} L,T,R,B\n"
    "      --physical-crop-rect-{px,pct} X1,Y1,X2,Y2\n"
    "                                      physically remove pixels first\n"
    "      --physical-crop-meta            physically apply the crop recorded by the camera\n"
    "      --skip-lens-corrections        skip lens corrections when physically cropping\n"
    "      --crop-extension N    restore 0..99 percent of excluded physical margins\n"
    "      --embed-original      embed the complete source file for exact recovery\n"
    "      --profiles FILE       SQLite profile index (default: DNGRAW_PROFILES)\n"
    "                            use none to disable profile selection\n"
    "  -cp, --camera_profile PROFILE  DCP or DNG template path, indexed filename stem or name, or none\n"
    "  -lp, --lens-profile PROFILE    LCP override, exact index name, or none to disable lens correction\n"
    "                                 writes a Camera Raw reference to an installed profile\n"
    "  -r, --recursive           recursively scan directory inputs\n"
    "  -f, --overwrite           replace existing outputs\n"
    "  -v, --verbose             report conversion details\n"
    "      --list-cameras        list cameras supported by linked LibRaw\n"
    "      --version             print build information\n"
    "  -h, --help                show this help\n";
}

[[noreturn]] void fail(const std::string &message) { throw std::runtime_error(message); }

std::string require_value(int &i, int argc, char **argv, const std::string &option) {
  if(++i >= argc) fail("missing value for " + option);
  return argv[i];
}

std::vector<double> parse_csv(const std::string &text, size_t count,
                              const std::string &option) {
  std::vector<double> result;
  size_t begin = 0;
  while(begin <= text.size()) {
    const size_t end = text.find(',', begin);
    const std::string field = text.substr(begin, end == std::string::npos
                                                  ? std::string::npos : end - begin);
    if(field.empty()) fail(option + " requires exactly " + std::to_string(count) + " values");
    size_t used = 0;
    double value;
    try { value = std::stod(field, &used); }
    catch(...) { fail("invalid number in " + option + ": " + field); }
    if(used != field.size() || !std::isfinite(value))
      fail("invalid number in " + option + ": " + field);
    result.push_back(value);
    if(end == std::string::npos) break;
    begin = end + 1;
  }
  if(result.size() != count)
    fail(option + " requires exactly " + std::to_string(count) + " comma-separated values");
  return result;
}

void set_crop(std::optional<CropSpec> &target, CropKind kind, bool percent,
              const std::string &option, const std::string &value) {
  if(target) fail("crop options in the same group cannot be combined: " +
                  target->option + " and " + option);
  const size_t count = kind == CropKind::margin ? 2 : 4;
  target = CropSpec{kind, percent, parse_csv(value, count, option), option};
}

Options parse_options(int argc, char **argv) {
  Options o;
  for(int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if(arg == "-h" || arg == "--help") { usage(std::cout); std::exit(0); }
    if(arg == "--version") {
      build_info(std::cout);
      std::exit(0);
    }
    if(arg == "--analyze" || arg == "--analyse") { o.analyze = true; continue; }
    if(arg == "--list-cameras") { o.list_cameras = true; continue; }
    if(arg == "--embed-original") { o.embed_original = true; continue; }
    if(arg == "--physical-crop-meta") { o.physical_crop_meta = true; continue; }
    if(arg == "--skip-lens-corrections") { o.skip_lens_corrections = true; continue; }
    if(arg == "--profiles") {
      const auto path = require_value(i, argc, argv, arg);
      if(path.empty()) fail("--profiles requires a SQLite file path");
      o.profiles = fs::u8path(path);
      continue;
    }
    if(arg == "-cp" || arg == "--camera_profile" || arg == "--camera-profile" ||
       arg == "-lp" || arg == "--lens-profile") {
      const auto value = require_value(i, argc, argv, arg);
      if(value.empty()) fail(arg + " requires a profile path or name");
      (arg == "-lp" || arg == "--lens-profile" ? o.lens_profile : o.camera_profile) = value;
      continue;
    }
    if(arg == "-f" || arg == "--overwrite") { o.overwrite = true; continue; }
    if(arg == "-r" || arg == "--recursive") { o.recursive = true; continue; }
    if(arg == "-v" || arg == "--verbose") { o.verbose = true; continue; }
    if(arg == "-o" || arg == "--output") {
      o.output_dir = fs::u8path(require_value(i, argc, argv, arg)); continue;
    }
    if(arg == "--dng-version" || arg == "--target-version") {
      const std::string value = require_value(i, argc, argv, arg);
      if(value == "1.1") o.dng_version = dngVersion_1_1_0_0;
      else if(value == "1.4") o.dng_version = dngVersion_1_4_0_0;
      else if(value == "1.7.1") o.dng_version = dngVersion_1_7_1_0;
      else fail("DNG version must be 1.1, 1.4, or 1.7.1");
      continue;
    }
    if(arg == "--bits-per-sample") {
#ifndef DNGIO_EXPORT_SAMPLE_DEPTH
      fail("--bits-per-sample requires a libdngio build with sample depth selection");
#endif
      const auto value = lower(require_value(i, argc, argv, arg));
      if(value == "auto") o.bits_per_sample = 0;
      else if(value == "10" || value == "12" || value == "14" || value == "16") o.bits_per_sample = std::stoi(value);
      else fail("bits per sample must be auto, 10, 12, 14, or 16");
      continue;
    }
    if(arg == "--quality") {
      const std::string value = require_value(i, argc, argv, arg);
      size_t used = 0;
      o.quality = std::stoi(value, &used);
      if(used != value.size() || o.quality < 1 || o.quality > 100)
        fail("quality must be an integer from 1 to 100");
      continue;
    }
    if(arg == "-c" || arg == "--compression") {
      const std::string value = lower(require_value(i, argc, argv, arg));
      if(value == "uncompressed") o.compression = Compression::uncompressed;
      else if(value == "lossless") o.compression = Compression::lossless;
      else if(value == "lossy-linear") o.compression = Compression::lossy_linear;
      else if(value == "lossless-jpeg" || value == "jpeg") o.compression = Compression::lossless_jpeg;
      else if(value == "lossless-jxl" || value == "jxl") o.compression = Compression::lossless_jxl;
      else if(value == "lossy_mosaic_tile") o.compression = Compression::lossy_jxl;
      else if(value == "lossy_mosaic_single") o.compression = Compression::lossy_jxl_fullframe;
      else fail("unknown compression: " + value);
      continue;
    }
    if(arg == "--distance") {
      o.distance_set = true;
      o.distance = std::stof(require_value(i, argc, argv, arg));
      if(!(o.distance >= 0.01f && o.distance <= 25.0f)) fail("distance must be 0.01..25");
      continue;
    }
    if(arg == "--effort") {
      o.effort = std::stoi(require_value(i, argc, argv, arg));
      if(o.effort < 1 || o.effort > 9) fail("effort must be 1..9");
      continue;
    }
    if(arg == "--preview-size") {
      o.preview_size = std::stoi(require_value(i, argc, argv, arg));
      if(o.preview_size < 0 || o.preview_size > 100)
        fail("preview size must be 0..100");
      continue;
    }
    if(arg == "--preview-quality") {
      o.preview_quality = std::stoi(require_value(i, argc, argv, arg));
      if(o.preview_quality < 1 || o.preview_quality > 100)
        fail("preview quality must be 1..100");
      continue;
    }
    if(arg == "--crop-extension") {
      const auto value = require_value(i, argc, argv, arg);
      size_t used = 0;
      o.crop_extension = std::stoi(value, &used);
      if(used != value.size() || o.crop_extension < 0 || o.crop_extension > 99)
        fail("crop extension must be an integer from 0 to 99");
      continue;
    }
    struct CropOption { const char *name; CropKind kind; bool percent; bool physical; };
    static const CropOption crop_options[] = {
      {"--crop-margin-px", CropKind::margin, false, false},
      {"--crop-margin-pct", CropKind::margin, true, false},
      {"--crop-margins-px", CropKind::margins, false, false},
      {"--crop-margins-pct", CropKind::margins, true, false},
      {"--crop-rect-px", CropKind::rect, false, false},
      {"--crop-rect-pct", CropKind::rect, true, false},
      {"--physical-crop-margin-px", CropKind::margin, false, true},
      {"--physical-crop-margin-pct", CropKind::margin, true, true},
      {"--physical-crop-margins-px", CropKind::margins, false, true},
      {"--physical-crop-margins-pct", CropKind::margins, true, true},
      {"--physical-crop-rect-px", CropKind::rect, false, true},
      {"--physical-crop-rect-pct", CropKind::rect, true, true}
    };
    bool crop_option = false;
    for(const auto &candidate : crop_options) if(arg == candidate.name) {
      auto &target = candidate.physical ? o.physical_crop : o.metadata_crop;
      set_crop(target, candidate.kind, candidate.percent, arg,
               require_value(i, argc, argv, arg));
      crop_option = true;
      break;
    }
    if(crop_option) continue;
    if(!arg.empty() && arg[0] == '-') fail("unknown option: " + arg);
    o.inputs.emplace_back(fs::u8path(arg));
  }
  if(o.dng_version < dngVersion_1_7_1_0 &&
     (o.compression == Compression::lossless_jxl || is_lossy_mosaic(o.compression)))
    fail("JPEG XL compression requires DNG 1.7.1");
  if(o.dng_version < dngVersion_1_4_0_0 && o.compression == Compression::lossy_linear)
    fail("lossy-linear compression requires DNG 1.4 or newer");
  if(o.physical_crop_meta && o.physical_crop)
    fail("--physical-crop-meta cannot be combined with another physical crop option");
  if(o.crop_extension && !o.physical_crop && !o.physical_crop_meta)
    fail("crop extension requires a physical crop");
  if(o.skip_lens_corrections && !o.physical_crop && !o.physical_crop_meta)
    fail("--skip-lens-corrections requires a physical crop");
  return o;
}

struct Rect {
  int32_t top, left, bottom, right;
  int32_t width() const { return right - left; }
  int32_t height() const { return bottom - top; }
};

bool same_rect(const Rect &a, const Rect &b) {
  return a.top == b.top && a.left == b.left && a.bottom == b.bottom && a.right == b.right;
}

int32_t crop_value(double value, int32_t extent, bool percent) {
  const double pixels = percent ? value * static_cast<double>(extent) / 100.0 : value;
  if(pixels < static_cast<double>(std::numeric_limits<int32_t>::min()) ||
     pixels > static_cast<double>(std::numeric_limits<int32_t>::max()))
    fail("crop value is outside the supported range");
  return static_cast<int32_t>(std::llround(pixels));
}

Rect resolve_crop(const CropSpec &spec, int32_t width, int32_t height) {
  int32_t left, top, right, bottom;
  if(spec.kind == CropKind::margin) {
    const int32_t x = crop_value(spec.values[0], width, spec.percent);
    const int32_t y = crop_value(spec.values[1], height, spec.percent);
    if(x < 0 || y < 0) fail(spec.option + " does not accept negative margins");
    left = x; top = y; right = width - x; bottom = height - y;
  } else if(spec.kind == CropKind::margins) {
    left = crop_value(spec.values[0], width, spec.percent);
    top = crop_value(spec.values[1], height, spec.percent);
    const int32_t rmargin = crop_value(spec.values[2], width, spec.percent);
    const int32_t bmargin = crop_value(spec.values[3], height, spec.percent);
    if(left < 0 || top < 0 || rmargin < 0 || bmargin < 0)
      fail(spec.option + " does not accept negative margins");
    right = width - rmargin; bottom = height - bmargin;
  } else {
    auto coordinate = [&](double value, int32_t extent, bool end) {
      const int32_t v = crop_value(value, extent, spec.percent);
      if(v < 0) return extent + v;
      if(end && v == 0) return extent;
      return v;
    };
    left = coordinate(spec.values[0], width, false);
    top = coordinate(spec.values[1], height, false);
    right = coordinate(spec.values[2], width, true);
    bottom = coordinate(spec.values[3], height, true);
  }
  if(left < 0 || top < 0 || right > width || bottom > height ||
     left >= right || top >= bottom)
    fail(spec.option + " resolves outside the image or to an empty area (" +
         std::to_string(width) + "x" + std::to_string(height) + ")");
  return {top, left, bottom, right};
}

int32_t align_down(int32_t value, int32_t step) { return value - value % step; }
int32_t align_up(int32_t value, int32_t step) {
  return ((value + step - 1) / step) * step;
}

struct MemImageRecycle {
  void operator()(libraw_processed_image_t *p) const { if(p) LibRaw::dcraw_clear_mem(p); }
};

void check_raw(int code, const std::string &operation) {
  if(code != LIBRAW_SUCCESS) fail(operation + ": " + libraw_strerror(code));
}

Exiv2::Image::UniquePtr read_metadata(const fs::path &path) {
  auto image = Exiv2::ImageFactory::open(path.u8string());
  image->readMetadata();
  return image;
}

std::string xmp_value(const Exiv2::XmpData &data, const std::string &key) {
  const auto tag = data.findKey(Exiv2::XmpKey(key));
  return tag == data.end() ? "" : tag->toString();
}

constexpr char history_key[] = "Xmp.xmpMM.History";
std::string history_entry(size_t index) {
  return history_key + std::string("[") + std::to_string(index) + "]/stEvt:";
}

auto find_tag(const Exiv2::ExifData &data, const std::string &group, uint16_t tag) {
  return data.findKey(Exiv2::ExifKey(tag, group));
}

uint32_t tag_number(const Exiv2::ExifData &data, const std::string &group, uint16_t tag,
                    size_t index = 0) {
  const auto item = find_tag(data, group, tag);
  return item != data.end() && index < item->count() ? item->toUint32(index) : 0;
}

std::string raw_group(const Exiv2::ExifData &data) {
  std::string best = "Image";
  uint64_t area = 0;
  for(const auto &item : data) {
    if(item.tag() != 262 || !item.count()) continue;
    const auto kind = item.toUint32();
    if(kind != 32803 && kind != 34892) continue;
    const auto group = item.groupName();
    if(tag_number(data, group, 254) & 1) continue;
    const auto size = uint64_t(tag_number(data, group, 256)) * tag_number(data, group, 257);
    if(size > area) { area = size; best = group; }
  }
  return best;
}

void analyze_one(const fs::path &input) {
  const auto image = read_metadata(input);
  const auto &exif = image->exifData();
  const auto group = raw_group(exif);
  const auto numeric = [&](uint16_t tag, size_t index = 0) {
    return tag_number(exif, group, tag, index);
  };
  if(!tag_number(exif, "Image", 50706, 0) && !numeric(50706))
    fail("input has no DNG version");
  const auto photometric = numeric(262);
  std::cout << std::quoted(input.u8string()) << "\nImage: ";
  if(photometric == 32803)
    std::cout << "CFA mosaic " << numeric(33421) << 'x' << numeric(33421, 1);
  else if(photometric == 34892) std::cout << "Linear Raw";
  else std::cout << "photometric " << photometric;
  std::cout << ", " << numeric(256) << 'x' << numeric(257)
            << ", " << numeric(258) << " bits\nCompression: ";
  switch(numeric(259)) {
    case 1: std::cout << "uncompressed"; break;
    case 7: std::cout << "lossless JPEG"; break;
    case 34892: std::cout << "lossy JPEG"; break;
    case 8: case 32946: std::cout << "lossless Deflate"; break;
    case 52546: {
      std::cout << "JPEG XL";
      const auto distance = find_tag(exif, group, 52553);
      if(distance == exif.end() || !distance->count()) std::cout << " (distance unknown)";
      else {
        const auto value = distance->toFloat();
        std::cout << (value == 0 ? " lossless" : " lossy") << ", distance=" << value;
      }
      break;
    }
    default: std::cout << "TIFF code " << numeric(259);
  }
  std::cout << (numeric(322) ? " (tiles)" : " (strips)") << '\n';
  const auto &xmp = image->xmpData();
  const auto value = [&](const char *key) {
    const auto tag = exif.findKey(Exiv2::ExifKey(key));
    return tag == exif.end() || !tag->count() ? std::string() : tag->toString();
  };
  const auto display = [&](const char *key) {
    const auto tag = exif.findKey(Exiv2::ExifKey(key));
    return tag == exif.end() ? std::string() : tag->print(&exif);
  };
  const auto known = [](const std::string &text) { return text.empty() ? "unknown" : text; };
  const std::string version_group = tag_number(exif, "Image", 50706, 0) ? "Image" : group;
  std::cout << "DNG version: ";
  for(size_t i = 0; i < 4; ++i)
    std::cout << (i ? "." : "") << tag_number(exif, version_group, 50706, i);
  std::cout << '\n';
  auto original = value("Exif.Image.OriginalRawFileName");
  if(original.empty()) original = xmp_value(xmp, "Xmp.aux.RawFileName");
  if(original.empty()) original = xmp_value(xmp, "Xmp.xmpMM.PreservedFileName");
  original.erase(0, original.find_last_of("/\\") + 1);
  auto shot = value("Exif.Photo.DateTimeOriginal");
  if(!shot.empty()) {
    const auto subseconds = value("Exif.Photo.SubSecTimeOriginal");
    if(!subseconds.empty()) shot += '.' + subseconds;
    shot += value("Exif.Photo.OffsetTimeOriginal");
  }
  auto lens = value("Exif.Photo.LensModel");
  if(lens.find_first_not_of('-') == std::string::npos) {
    const auto tag = Exiv2::lensName(exif);
    lens = tag == exif.end() ? "" : tag->print(&exif);
    if(lens.find_first_not_of('-') == std::string::npos) lens.clear();
  }
  auto aperture = display("Exif.Photo.FNumber");
  if(aperture.empty()) aperture = display("Exif.Photo.ApertureValue");
  if(aperture.size() > 1 && aperture.front() == 'F') {
    aperture.replace(0, 1, "f/");
    if(aperture.find('.') == std::string::npos) aperture += ".0";
  }
  auto exposure = display("Exif.Photo.ExposureTime");
  if(exposure.empty()) exposure = display("Exif.Photo.ShutterSpeedValue");
  if(exposure.size() >= 2 && exposure.substr(exposure.size() - 2) == " s")
    exposure.resize(exposure.size() - 2);
  const auto iso = Exiv2::isoSpeed(exif);
  std::cout << "Original RAW filename: " << known(original) << "\nShot: " << known(shot)
            << "\nCamera: " << known(value("Exif.Image.Make")) << ' ' << known(value("Exif.Image.Model"))
            << "\nLens: " << known(lens) << "\nAperture: " << known(aperture)
            << "\nExposure time (s): " << known(exposure)
            << "\nISO: " << (iso == exif.end() ? "unknown" : iso->toString())
            << "\nConversion history:";
  bool found = false;
  for(size_t i = 1;; ++i) {
    const auto entry = history_entry(i);
    const auto action = xmp_value(xmp, entry + "action");
    if(action.empty()) break;
    const auto agent = xmp_value(xmp, entry + "softwareAgent");
    if(action != "saved" || (agent.rfind("raw2dng", 0) != 0 &&
                             agent.rfind("Adobe DNG Converter", 0) != 0)) continue;
    std::cout << (found ? "\n  " : " ") << xmp_value(xmp, entry + "when") << ' ' << agent;
    const auto parameters = xmp_value(xmp, entry + "parameters");
    if(!parameters.empty()) std::cout << ' ' << parameters;
    found = true;
  }
  std::cout << (found ? "\n" : " unknown\n");
}

std::string make_uuid() {
#ifdef _WIN32
  GUID guid;
  wchar_t text[39];
  if(FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, text, 39))
    fail("cannot generate a conversion history identifier");
  return std::string(text + 1, text + 37);
#else
  std::string uuid;
  if(!(std::ifstream("/proc/sys/kernel/random/uuid") >> uuid))
    fail("cannot generate a conversion history identifier");
  return uuid;
#endif
}

std::vector<uint8_t> embed_original(const fs::path &input) {
  constexpr size_t block_size = 65536;
  const auto size = fs::file_size(input);
  if(size > UINT32_MAX) fail("original file exceeds the DNG embedding size limit");
  const auto blocks = (size + block_size - 1) / block_size;
  std::vector<uint8_t> payload(4 * (blocks + 2));
  const auto put32 = [&](size_t offset, uint32_t value) {
    for(int i = 0; i < 4; ++i) payload[offset + i] = uint8_t(value >> (24 - 8 * i));
  };
  put32(0, size);
  std::ifstream source(input, std::ios::binary);
  std::array<uint8_t, block_size> bytes;
  std::vector<uint8_t> compressed(compressBound(block_size));
  for(size_t block = 0; block < blocks; ++block) {
    const auto count = std::min<uint64_t>(block_size, size - uint64_t(block) * block_size);
    if(!source.read(reinterpret_cast<char *>(bytes.data()), count)) fail("cannot read original file for embedding");
    uLongf length = compressed.size();
    if(compress2(compressed.data(), &length, bytes.data(), count, Z_DEFAULT_COMPRESSION) != Z_OK ||
       payload.size() + length + 28 > UINT32_MAX)
      fail("cannot compress original file for embedding");
    put32(4 * (block + 1), payload.size());
    payload.insert(payload.end(), compressed.begin(), compressed.begin() + length);
  }
  put32(4 * (blocks + 1), payload.size());
  payload.resize(payload.size() + 28);
  return payload;
}

uint32_t tiff32(const uint8_t *bytes) {
  return uint32_t(bytes[0]) | uint32_t(bytes[1]) << 8 |
         uint32_t(bytes[2]) << 16 | uint32_t(bytes[3]) << 24;
}

std::streamoff output_tag(std::istream &file, uint16_t tag, uint8_t (&entry)[12], uint32_t directory = 0) {
  file.seekg(0);
  if(!file.read(reinterpret_cast<char *>(entry), 8) || std::memcmp(entry, "II*\0", 4))
    fail("invalid generated DNG header");
  file.seekg(directory ? directory : tiff32(entry + 4));
  if(!file.read(reinterpret_cast<char *>(entry), 2)) fail("invalid generated DNG directory");
  const auto entries = unsigned(entry[0]) | unsigned(entry[1]) << 8;
  for(unsigned i = 0; i < entries; ++i) {
    const auto offset = file.tellg();
    if(!file.read(reinterpret_cast<char *>(entry), 12)) fail("truncated generated DNG directory");
    if((unsigned(entry[0]) | unsigned(entry[1]) << 8) == tag) return offset;
  }
  return -1;
}

std::vector<uint8_t> read_private_block(const fs::path &path) {
  std::ifstream file(path, std::ios::binary);
  uint8_t entry[12];
  if(output_tag(file, 50740, entry) < 0) return {};
  const auto count = tiff32(entry + 4);
  if(count <= 4) return {entry + 8, entry + 8 + count};
  if(count > 64 * 1024 * 1024) fail("generated DNG private metadata is too large");
  file.seekg(tiff32(entry + 8));
  std::vector<uint8_t> data(count);
  if(!file.read(reinterpret_cast<char *>(data.data()), data.size()))
    fail("truncated generated DNG private metadata");
  return data;
}

void set_tiff32(uint8_t *bytes, uint32_t value) {
  for(unsigned i = 0; i < 4; ++i) bytes[i] = uint8_t(value >> (8 * i));
}

void update_tag(std::fstream &file, uint32_t directory, uint16_t tag, uint16_t type,
                uint32_t count, const uint8_t *data, size_t size) {
  uint8_t entry[12];
  const auto location = output_tag(file, tag, entry, directory);
  if(location < 0) fail("generated DNG lost metadata tag " + std::to_string(tag));
  entry[2] = uint8_t(type);
  entry[3] = uint8_t(type >> 8);
  set_tiff32(entry + 4, count);
  if(size <= 4) {
    std::fill_n(entry + 8, 4, 0);
    std::copy_n(data, size, entry + 8);
  } else {
    file.seekp(0, std::ios::end);
    const auto end = file.tellp();
    if(end < 0 || uint64_t(end) + 1 + size > UINT32_MAX)
      fail("DNG metadata exceeds the classic TIFF size limit");
    const auto offset = uint32_t(end) + (uint32_t(end) & 1);
    if(uint32_t(end) != offset) file.put(0);
    file.write(reinterpret_cast<const char *>(data), size);
    set_tiff32(entry + 8, offset);
  }
  file.seekp(location);
  file.write(reinterpret_cast<const char *>(entry), sizeof(entry));
  if(!file) fail("cannot update generated DNG metadata");
}

void finalize_dng_tags(const fs::path &path, const Rect &crop, const std::vector<uint8_t> &opaque,
                       const std::vector<uint8_t> &lens_opcodes) {
  std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
  uint8_t entry[12];
  uint32_t raw_directory = 0;
  std::streamoff raw_pointer = 4;
  // With previews, libdngio puts the raw image in the first SubIFD.
  const auto subifd = output_tag(file, 330, entry);
  if(subifd >= 0) {
    raw_directory = tiff32(entry + 8);
    raw_pointer = subifd + 8;
    if(tiff32(entry + 4) > 1) {
      raw_pointer = raw_directory;
      file.seekg(raw_directory);
      if(!file.read(reinterpret_cast<char *>(entry), 4)) fail("invalid generated raw SubIFD");
      raw_directory = tiff32(entry);
    }
    if(!raw_directory) fail("missing generated raw SubIFD");
  }
  const auto crop_tag = [&](uint16_t tag, uint32_t first, uint32_t second) {
    uint8_t bytes[8];
    set_tiff32(bytes, first);
    set_tiff32(bytes + 4, second);
    update_tag(file, raw_directory, tag, 4, 2, bytes, sizeof(bytes));
  };
  crop_tag(50719, crop.left, crop.top);
  crop_tag(50720, crop.width(), crop.height());
  if(!opaque.empty())
    update_tag(file, 0, 50740, 1, opaque.size(), opaque.data(), opaque.size());
  if(!lens_opcodes.empty()) {
    constexpr uint16_t tag = 51022;
    if(output_tag(file, tag, entry, raw_directory) < 0) {
      // libdngio does not reserve opcode entries. Relocate the IFD to add one
      // without changing pixel offsets or moving the other TIFF directories.
      file.seekg(raw_pointer);
      if(!file.read(reinterpret_cast<char *>(entry), 4)) fail("missing generated raw IFD pointer");
      file.seekg(tiff32(entry));
      if(!file.read(reinterpret_cast<char *>(entry), 2)) fail("invalid generated raw IFD");
      const auto count = unsigned(entry[0]) | unsigned(entry[1]) << 8;
      if(count == UINT16_MAX) fail("generated raw IFD is full");
      std::vector<uint8_t> directory(2 + count * 12 + 4);
      if(!file.read(reinterpret_cast<char *>(directory.data() + 2), count * 12 + 4))
        fail("truncated generated raw IFD");
      size_t position = 2;
      while(position < 2 + count * 12 &&
            (unsigned(directory[position]) | unsigned(directory[position + 1]) << 8) < tag)
        position += 12;
      directory.insert(directory.begin() + position, 12, 0);
      directory[position] = uint8_t(tag);
      directory[position + 1] = uint8_t(tag >> 8);
      directory[0] = uint8_t(count + 1);
      directory[1] = uint8_t((count + 1) >> 8);
      file.seekp(0, std::ios::end);
      const auto end = file.tellp();
      if(end < 0 || uint64_t(end) + 1 + directory.size() + lens_opcodes.size() > UINT32_MAX)
        fail("DNG metadata exceeds the classic TIFF size limit");
      raw_directory = uint32_t(end) + (uint32_t(end) & 1);
      if(uint32_t(end) != raw_directory) file.put(0);
      file.write(reinterpret_cast<const char *>(directory.data()), directory.size());
      set_tiff32(entry, raw_directory);
      file.seekp(raw_pointer);
      file.write(reinterpret_cast<const char *>(entry), 4);
      if(!file) fail("cannot relocate generated raw IFD");
    }
    update_tag(file, raw_directory, tag, 7, lens_opcodes.size(), lens_opcodes.data(), lens_opcodes.size());
  }
  file.close();
  if(!file) fail("cannot close generated DNG metadata");
}

struct ProfileError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

using ProfileDatabase = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using ProfileQuery = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

struct ProfileIndex {
  fs::path directory;
  ProfileDatabase database;
  bool cameras, lenses;
  int schema_version;
};

ProfileQuery profile_query(sqlite3 *db, const char *sql) {
  sqlite3_stmt *statement = nullptr;
  if(sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
    throw ProfileError(std::string("invalid SQLite profile index: ") + sqlite3_errmsg(db));
  return ProfileQuery(statement, sqlite3_finalize);
}

std::optional<ProfileIndex> read_profiles(const Options &options) {
  if(options.profiles_disabled() || (options.camera_profile == "none" && options.lens_profile == "none")) return {};
  auto path = options.profiles;
  if(!path) {
#ifdef _WIN32
    if(const auto *env = _wgetenv(L"DNGRAW_PROFILES"); env && *env) path = fs::path(env);
#else
    if(const auto *env = std::getenv("DNGRAW_PROFILES"); env && *env) path = fs::u8path(env);
#endif
  }
  if(!path) return {};
  const auto absolute = fs::absolute(*path);
  sqlite3 *db = nullptr;
  const int status = sqlite3_open_v2(absolute.u8string().c_str(), &db, SQLITE_OPEN_READONLY, nullptr);
  ProfileDatabase database(db, sqlite3_close);
  if(status != SQLITE_OK)
    fail("cannot open SQLite profile index: " + path->u8string());
  // Hold a consistent index snapshot throughout a batch.
  if(sqlite3_exec(db, "PRAGMA trusted_schema=OFF; BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK)
    fail("cannot read SQLite profile index: " + path->u8string());
  const auto query = profile_query(db,
      "SELECT EXISTS(SELECT 1 FROM profiles WHERE kind='camera'), "
      "EXISTS(SELECT 1 FROM profiles WHERE kind='lens'), user_version "
      "FROM pragma_application_id(), pragma_user_version() "
      "WHERE application_id=0x52325049 AND user_version IN (1,2,3,4)");
  if(sqlite3_step(query.get()) != SQLITE_ROW)
    fail("unsupported SQLite profile index: " + path->u8string());
  return ProfileIndex{absolute.parent_path(), std::move(database),
                      sqlite3_column_int(query.get(), 0) != 0, sqlite3_column_int(query.get(), 1) != 0,
                      sqlite3_column_int(query.get(), 2)};
}

struct SelectedProfile {
  fs::path path;
  std::string name;
};

SelectedProfile select_profile(const std::optional<ProfileIndex> &index, bool lens,
                               const std::string &override_value, const std::string &description,
                               const char *sql, std::initializer_list<std::string> keys) {
  if(override_value == "none") return {};
  const auto option = lens ? "--lens-profile" : "--camera_profile";
  const auto valid_file = [lens](const fs::path &path) {
    const auto suffix = lower(path.extension().u8string());
    return lens ? suffix == ".lcp" : suffix == ".dcp" || suffix == ".dng";
  };
  const bool automatic = override_value.empty();
  const auto selector = fs::u8path(override_value);
  const bool camera_name = !automatic && !lens && !selector.has_parent_path() && !selector.has_root_path();
  if(!automatic) {
    if(fs::is_regular_file(selector)) {
      if(!valid_file(selector))
        throw ProfileError(std::string(option) + (lens ? " requires an LCP file" : " requires a DCP or DNG template"));
      return {selector, {}};
    }
  }
  if(automatic && (!index || !(lens ? index->lenses : index->cameras))) return {};

  std::vector<SelectedProfile> candidates;
  if(index) {
    auto *db = index->database.get();
    const auto query = profile_query(db, automatic ? sql : camera_name ?
        "SELECT path, name FROM profiles WHERE kind='camera' AND camera<>'' AND camera IN (?,?,?) ORDER BY id" :
        "SELECT path, name FROM profiles WHERE kind=? AND (name=?2 OR path=?2) ORDER BY id");
    int parameter = 0;
    const auto bind = [&](const std::string &key) {
      if(sqlite3_bind_text(query.get(), ++parameter, key.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK)
        throw ProfileError(std::string("cannot query SQLite profile index: ") + sqlite3_errmsg(db));
    };
    if(automatic || camera_name) {
      for(const auto &key : keys) bind(key);
    } else {
      bind(lens ? "lens" : "camera");
      bind(override_value);
    }
    std::vector<SelectedProfile> display_names;
    int result;
    while((result = sqlite3_step(query.get())) == SQLITE_ROW) {
      const auto path = reinterpret_cast<const char *>(sqlite3_column_text(query.get(), 0));
      const auto name = reinterpret_cast<const char *>(sqlite3_column_text(query.get(), 1));
      if(!path || !*path || !name) throw ProfileError("invalid SQLite profile index record");
      const auto profile_path = fs::u8path(path);
      if(camera_name && profile_path.stem() != selector && profile_path.filename() != selector) {
        if(override_value == name) display_names.push_back({index->directory / profile_path, name});
      } else {
        candidates.push_back({index->directory / profile_path, name});
      }
    }
    if(result != SQLITE_DONE)
      throw ProfileError(std::string("cannot query SQLite profile index: ") + sqlite3_errmsg(db));
    if(candidates.empty()) candidates = std::move(display_names);
  }
  if(candidates.empty() && automatic) return {};
  const auto subject = automatic ? description : camera_name ? override_value + " on " + description : override_value;
  if(candidates.size() == 1) {
    if(!fs::is_regular_file(candidates.front().path) || !valid_file(candidates.front().path))
      throw ProfileError("missing or invalid profile file: " + candidates.front().path.u8string());
    return candidates.front();
  }
  std::ostringstream message;
  message << (candidates.empty() ? "no " : "multiple ") << (lens ? "lens" : "camera")
          << " profile matches for " << subject << "; choose a profile file with " << option;
  for(const auto &candidate : candidates)
    message << "\n  " << candidate.name << "\n    " << option << ' '
            << std::quoted(candidate.path.generic_u8string());
  throw ProfileError(message.str());
}

std::string read_profile_file(const fs::path &path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  const auto size = file.tellg();
  if(size <= 0 || size > 64 * 1024 * 1024)
    throw ProfileError("cannot read profile file: " + path.u8string());
  std::string content(static_cast<size_t>(size), '\0');
  file.seekg(0);
  if(!file.read(content.data(), size))
    throw ProfileError("cannot read profile file: " + path.u8string());
  return content;
}

void set_camera_profile(Exiv2::ExifData &exif, Exiv2::XmpData &xmp, const SelectedProfile &profile,
                        uint32_t target_version) {
  Exiv2::Image::UniquePtr template_image;
  Exiv2::ExifData dcp;
  if(lower(profile.path.extension().u8string()) == ".dng") {
    template_image = read_metadata(profile.path);
    if(tag_number(template_image->exifData(), "Image", 50706) != 1)
      throw ProfileError("invalid DNG camera template: " + profile.path.u8string());
  } else {
    auto content = read_profile_file(profile.path);
    if(content.compare(0, 4, "IIRC") == 0) content.replace(2, 2, "*\0", 2);
    else if(content.compare(0, 4, "MMCR") == 0) content.replace(2, 2, "\0*", 2);
    else throw ProfileError("invalid DCP header: " + profile.path.u8string());
    Exiv2::IptcData iptc;
    Exiv2::XmpData unused;
    Exiv2::TiffParser::decode(dcp, iptc, unused,
                            reinterpret_cast<const Exiv2::byte *>(content.data()), content.size());
  }
  const auto &calibration = template_image ? template_image->exifData() : dcp;
  const auto matrix = find_tag(calibration, "Image", 50721);
  if(matrix == calibration.end() || matrix->count() != 9 ||
     (template_image && matrix->typeId() != Exiv2::signedRational))
    throw ProfileError("camera profile requires a three-channel color matrix: " + profile.path.u8string());
  if(tag_number(calibration, "Image", 50941) == 2)
    throw ProfileError("camera profile embedding policy does not allow embedding: " + profile.path.u8string());

  uint32_t required = dngVersion_1_4_0_0;
  // Keep the output camera identity and replace only the primary profile fields.
  for(const uint16_t tag : {50721, 50722, 50725, 50726, 50778, 50779, 50932, 50936, 50937, 50938, 50939, 50940,
                            50941, 50942, 50964, 50965, 50981, 50982, 51107, 51108, 51109, 51110,
                            52529, 52531, 52532, 52533, 52534, 52535, 52537, 52538, 52549, 52551, 52552}) {
    const auto existing = exif.findKey(Exiv2::ExifKey(tag, "Image"));
    if(existing != exif.end()) exif.erase(existing);
    const auto source = find_tag(calibration, "Image", tag);
    if(source != calibration.end()) {
      exif.add(*source);
      if(tag >= 52529) required = std::max(required, tag >= 52549 ? 0x01070000u : 0x01060000u);
    }
  }
  if(required > target_version)
    throw ProfileError("camera profile requires a newer --dng-version: " + profile.path.u8string());
  const auto current = (tag_number(exif, "Image", 50706, 0) << 24) |
                       (tag_number(exif, "Image", 50706, 1) << 16) |
                       (tag_number(exif, "Image", 50706, 2) << 8);
  if(current < required) {
    const uint8_t bytes[] = {1, uint8_t(required >> 16), 0, 0};
    const Exiv2::DataValue version(bytes, sizeof(bytes), Exiv2::invalidByteOrder, Exiv2::unsignedByte);
    exif["Exif.Image.DNGVersion"].setValue(&version);
  }
  for(const uint16_t tag : {50933, 50934}) {
    const auto previous = exif.findKey(Exiv2::ExifKey(tag, "Image"));
    if(previous != exif.end()) exif.erase(previous);
  }
  for(auto it = xmp.begin(); it != xmp.end();) {
    const auto key = it->key();
    if(key == "Xmp.crs.CameraProfile" || key == "Xmp.crs.CameraProfileDigest" ||
       key == "Xmp.crd.CameraProfile" || key == "Xmp.crd.CameraProfileDigest" ||
       key == "Xmp.crd.LookName") it = xmp.erase(it);
    else ++it;
  }
}

void set_lens_profile(Exiv2::XmpData &xmp, const SelectedProfile &profile) {
  Exiv2::XmpData lcp;
  if(Exiv2::XmpParser::decode(lcp, read_profile_file(profile.path)) != 0 || lcp.empty())
    throw ProfileError("invalid LCP metadata: " + profile.path.u8string());
  std::string name = profile.name;
  if(name.empty()) {
    for(const auto &entry : lcp) {
      if(entry.tagName() == "ProfileName" || entry.key().find(":ProfileName") != std::string::npos) {
        name = entry.toString();
        if(!name.empty()) break;
      }
    }
  }
  if(name.empty()) throw ProfileError("missing lens profile name: " + profile.path.u8string());
  const auto digest = xmp.findKey(Exiv2::XmpKey("Xmp.crs.LensProfileDigest"));
  if(digest != xmp.end()) xmp.erase(digest);
  xmp["Xmp.crs.LensProfileEnable"] = "1";
  xmp["Xmp.crs.LensProfileSetup"] = "Custom";
  xmp["Xmp.crs.LensProfileName"] = name;
  xmp["Xmp.crs.LensProfileFilename"] = profile.path.filename().u8string();
  xmp["Xmp.crs.HasSettings"] = "True";
}

bool lens_xmp(const Exiv2::Xmpdatum &entry) {
  const auto tag = entry.tagName();
  return entry.key().find("crlcp:") != std::string::npos ||
      (entry.groupName() == "crs" &&
       (tag.rfind("LensProfile", 0) == 0 || tag.rfind("LensManual", 0) == 0 ||
        tag.rfind("Defringe", 0) == 0 || tag == "AutoLateralCA" || tag == "RemoveChromaticAberration"));
}

std::string write_metadata(const fs::path &input, const fs::path &output, const Rect &crop,
                           const Options &options, const std::string &settings, const SelectedProfile &camera,
                           const SelectedProfile &lens, const EmbeddedLens &embedded, bool applied_stage3,
                           bool cropped_from_metadata) {
  const std::string uuid = make_uuid();
  const std::string instance = "xmp.iid:" + uuid;
  const auto now = std::time(nullptr);
  std::tm utc{};
  char timestamp[32];
#ifdef _WIN32
  if(gmtime_s(&utc, &now)) fail("cannot get UTC conversion time");
#else
  if(!gmtime_r(&now, &utc)) fail("cannot get UTC conversion time");
#endif
  if(!std::strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%SZ", &utc))
    fail("cannot format the conversion time");
  const std::string extension = lower(input.extension().u8string());
  const std::string source_format = extension == ".arw" ? "image/x-sony-arw"
      : extension == ".dng" ? "image/dng" : "camera RAW";
  auto source = read_metadata(input);
  auto destination = read_metadata(output);
  auto &exif = destination->exifData();
  const auto private_data = read_private_block(output);
  if(options.embed_original) {
    const auto payload = embed_original(input);
    const Exiv2::DataValue data(payload.data(), payload.size());
    exif["Exif.Image.OriginalRawFileName"] = input.filename().u8string();
    exif["Exif.Image.OriginalRawFileData"].setValue(&data);
  } else if(tag_number(source->exifData(), "Image", 50706, 0)) {
    for(const uint16_t tag : {50828, 50973}) {
      const auto original = find_tag(source->exifData(), "Image", tag);
      if(original != source->exifData().end())
        exif[Exiv2::ExifKey(tag, "Image").key()].setValue(&original->value());
    }
  }
  auto xmp = source->xmpData();
  const bool physical = options.physical_crop || options.physical_crop_meta;
  const bool skip_lens = physical && (options.skip_lens_corrections || options.lens_profile == "none");
  if(physical) {
    for(auto it = xmp.begin(); it != xmp.end();) {
      if(lens_xmp(*it)) it = xmp.erase(it);
      else ++it;
    }
    xmp["Xmp.crs.LensProfileEnable"] = "0";
  }
  if(cropped_from_metadata) {
    for(auto it = exif.begin(); it != exif.end();) {
      if(it->tagName() == "DefaultUserCrop" || it->key() == "Exif.Photo.DigitalZoomRatio") it = exif.erase(it);
      else ++it;
    }
    // Leica perspective coordinates refer to the full input frame.
    for(auto it = xmp.begin(); it != xmp.end();) {
      if(it->groupName() == "xmpDSA") it = xmp.erase(it);
      else ++it;
    }
  }
  if(!camera.path.empty()) set_camera_profile(exif, xmp, camera, options.dng_version);
  if(!lens.path.empty()) set_lens_profile(xmp, lens);
  if(!embedded.opcodes.empty()) {
    for(const char *field : {"Exif.Image.DNGVersion", "Exif.Image.DNGBackwardVersion"}) {
      auto &version = exif[field];
      if(version.count() == 4 && version.toUint32(0) == 1 && version.toUint32(1) < 3) {
        const uint8_t bytes[] = {1, 3, 0, 0};
        const Exiv2::DataValue value(bytes, sizeof(bytes), Exiv2::invalidByteOrder, Exiv2::unsignedByte);
        version.setValue(&value);
      }
    }
    xmp["Xmp.crs.LensProfileEnable"] = "0";
  }
  if(options.lens_profile == "none") xmp["Xmp.crs.LensProfileEnable"] = "0";
  xmp["Xmp.dc.format"] = "image/dng";
  xmp["Xmp.xmp.CreatorTool"] = software_agent;
  const auto document = xmp_value(xmp, "Xmp.xmpMM.DocumentID");
  const auto previous_instance = xmp_value(xmp, "Xmp.xmpMM.InstanceID");
  auto original_document = xmp_value(xmp, "Xmp.xmpMM.OriginalDocumentID");
  if(original_document.empty()) original_document = document;
  if(!document.empty()) xmp["Xmp.xmpMM.DerivedFrom/stRef:documentID"] = document;
  if(!previous_instance.empty()) xmp["Xmp.xmpMM.DerivedFrom/stRef:instanceID"] = previous_instance;
  if(!original_document.empty()) {
    xmp["Xmp.xmpMM.OriginalDocumentID"] = original_document;
    xmp["Xmp.xmpMM.DerivedFrom/stRef:originalDocumentID"] = original_document;
  }
  xmp["Xmp.xmpMM.DocumentID"] = "xmp.did:" + uuid;
  xmp["Xmp.xmpMM.InstanceID"] = instance;
  if(xmp.findKey(Exiv2::XmpKey(history_key)) == xmp.end()) {
    Exiv2::XmpTextValue sequence;
    sequence.setXmpArrayType(Exiv2::XmpValue::xaSeq);
    xmp.add(Exiv2::XmpKey(history_key), &sequence);
  }
  size_t index = 1;
  while(!xmp_value(xmp, history_entry(index) + "action").empty()) ++index;
  const auto derived = history_entry(index++);
  xmp[derived + "action"] = "derived";
  xmp[derived + "parameters"] = "converted from " + source_format + " to image/dng, saved to new location";
  const auto saved = history_entry(index);
  xmp[saved + "action"] = "saved";
  xmp[saved + "changed"] = "/";
  xmp[saved + "instanceID"] = instance;
  xmp[saved + "softwareAgent"] = software_agent;
  xmp[saved + "when"] = timestamp;
  if(!settings.empty()) xmp[saved + "parameters"] = settings;
  destination->setXmpData(xmp);
  destination->writeMetadata();
  // Exiv2 can rewrite known TIFF fields but clears opaque private blocks.
  // Set the raw SubIFD crop and restore that opaque payload after its rewrite.
  finalize_dng_tags(output, crop, private_data, embedded.opcodes);

  std::string camera_name;
  const auto profile_name = find_tag(exif, "Image", 50936);
  if(profile_name != exif.end() && profile_name->size()) {
    std::string bytes(profile_name->size(), '\0');
    profile_name->copy(reinterpret_cast<Exiv2::byte *>(bytes.data()), Exiv2::invalidByteOrder);
    camera_name = bytes.substr(0, bytes.find('\0'));
  }
  if(camera_name.empty() && !camera.path.empty()) camera_name = camera.path.filename().u8string();
  std::ostringstream report;
  report << "  Camera: ";
  if(camera_name.empty()) report << "default calibration";
  else report << "embedded profile " << std::quoted(camera_name);
  report << "\n  Lens: ";
  if(!embedded.opcodes.empty()) {
    report << "embedded camera corrections (";
    if(embedded.warp) report << "warp";
    if(embedded.warp && embedded.vignetting) report << ", ";
    if(embedded.vignetting) report << "vignetting";
    report << ')';
  } else {
    auto lcp = xmp_value(xmp, "Xmp.crs.LensProfileName");
    if(lcp.empty()) lcp = xmp_value(xmp, "Xmp.crs.LensProfileFilename");
    if(skip_lens) report << "corrections skipped before physical crop";
    else if(applied_stage3) report << (physical ? "corrections applied before physical crop"
                                              : "source DNG Stage 3 corrections applied to the image");
    if(!lcp.empty() && xmp_value(xmp, "Xmp.crs.LensProfileEnable") != "0")
      report << (applied_stage3 ? ", Camera Raw LCP reference " : "Camera Raw LCP reference ") << std::quoted(lcp);
    else if(!applied_stage3 && !skip_lens)
      report << "no correction embedded";
  }
  return report.str();
}

dngio_dng_compression export_compression(const Options &o) {
  const bool jxl = o.dng_version == dngVersion_1_7_1_0;
  switch(o.compression) {
    case Compression::uncompressed: return DNGIO_DNG_UNCOMPRESSED;
    case Compression::lossless: return jxl ? DNGIO_DNG_JXL_LOSSLESS : DNGIO_DNG_JPEG_LOSSLESS;
    case Compression::lossless_jpeg: return DNGIO_DNG_JPEG_LOSSLESS;
    case Compression::lossless_jxl: return DNGIO_DNG_JXL_LOSSLESS;
    case Compression::lossy_jxl: return DNGIO_DNG_JXL_LOSSY_TILED;
    case Compression::lossy_jxl_fullframe: return DNGIO_DNG_JXL_LOSSY_SINGLE;
    case Compression::lossy_linear: return jxl ? DNGIO_DNG_JXL_LOSSY_LINEAR : DNGIO_DNG_JPEG_LOSSY_LINEAR;
  }
  fail("unsupported compression");
}

struct Pixels {
  std::vector<uint16_t> data;
  int width = 0, height = 0, channels = 1, repeat = 1;
  Rect active{}, visible{};
  std::array<uint8_t, 36> pattern{};
  dngio_bayer_metadata metadata{};
};

void set_camera_color(Pixels &pixels, const libraw_data_t &d, bool srgb) {
  auto &m = pixels.metadata;
  constexpr double xyz_to_srgb[]{3.2404542,-1.5371385,-0.4985314,
                                 -0.9692660,1.8760108,0.0415560,
                                 0.0556434,-0.2040259,1.0572252};
  m.illuminant = 21;
  std::fill_n(m.as_shot_neutral, 3, 1.0);
  if(srgb) { std::copy_n(xyz_to_srgb, 9, m.color_matrix); return; }
  const auto &color = d.color;
  const auto copy_matrix = [&](const float (*matrix)[3]) {
    for(int row = 0; row < 3; ++row)
      for(int column = 0; column < 3; ++column)
        m.color_matrix[3 * row + column] = matrix[row][column];
  };
  copy_matrix(color.cam_xyz);
  if(d.idata.dng_version) {
    for(const int illuminant : {21, 17, 0}) {
      bool found = false;
      for(const auto &dng : color.dng_color)
        if((!illuminant || dng.illuminant == illuminant) && dng.colormatrix[1][1]) {
          copy_matrix(dng.colormatrix);
          m.illuminant = dng.illuminant ? dng.illuminant : 21;
          found = true;
          break;
        }
      if(found) break;
    }
  }
  if(color.cam_mul[0] > 0 && color.cam_mul[1] > 0 && color.cam_mul[2] > 0)
    for(int i = 0; i < 3; ++i) m.as_shot_neutral[i] = color.cam_mul[1] / color.cam_mul[i];
}

void copy_samples(Pixels &p, const uint16_t *base, size_t stride, unsigned input_channels) {
  if(!base || p.width <= 0 || p.height <= 0 ||
     static_cast<size_t>(p.width) > stride / input_channels ||
     size_t(p.height) > p.data.max_size() / p.channels / p.width)
    fail("invalid raw sample dimensions");
  p.data.resize(size_t(p.width) * p.height * p.channels);
  for(int row = 0; row < p.height; ++row) {
    const auto *source = base + size_t(row) * stride;
    auto *output = p.data.data() + size_t(row) * p.width * p.channels;
    if(input_channels == unsigned(p.channels)) std::copy_n(source, size_t(p.width) * p.channels, output);
    else for(int col = 0; col < p.width; ++col)
      std::copy_n(source + size_t(col) * input_channels, p.channels, output + size_t(col) * p.channels);
  }
}

Pixels read_pixels(LibRaw &raw, dngio_opcode_plan *stage3) {
  const auto &d = raw.imgdata;
  Pixels p;
  const auto &s = d.sizes;
  p.width = s.raw_width; p.height = s.raw_height;
  p.active = {s.top_margin, s.left_margin, s.top_margin + s.height, s.left_margin + s.width};
  constexpr uint16_t orientations[] = {1, 2, 4, 3, 5, 8, 6, 7};
  p.metadata.orientation = s.flip >= 0 && s.flip < 8 ? orientations[s.flip] : 1;
  p.metadata.white_level = static_cast<uint16_t>(std::min(d.color.maximum ? d.color.maximum : 65535U, 65535U));
  const size_t stride = s.raw_pitch / sizeof(uint16_t);
  const bool xtrans = d.idata.filters == 9;
  const bool bayer = d.idata.filters >= 1000;
  bool srgb = false;
  if(stage3) {
    const auto status = dngio_libraw_render_mosaic_stage3(&raw.imgdata, stage3);
    if(status != DNGIO_OK) fail("cannot render DNG Stage 3 corrections");
    uint32_t width = 0, height = 0;
    dngio_opcode_output_bounds(stage3, nullptr, nullptr, &width, &height);
    p.width = width; p.height = height; p.channels = 3;
    p.active = {0, 0, p.height, p.width};
    copy_samples(p, &d.image[0][0], size_t(s.iwidth) * 4, 4);
  } else if(d.rawdata.raw_image && d.idata.colors == 3 && (xtrans || bayer)) {
    p.repeat = xtrans ? 6 : 2;
    for(int y = 0; y < p.repeat; ++y)
      for(int x = 0; x < p.repeat; ++x) {
        const int row = (y + p.repeat - p.active.top % p.repeat) % p.repeat;
        const int col = (x + p.repeat - p.active.left % p.repeat) % p.repeat;
        const int color = xtrans ? d.idata.xtrans[row][col] : raw.COLOR(row, col);
        if(color < 0 || color > 3) fail("unsupported CFA channel");
        const int index = y * p.repeat + x;
        p.pattern[index] = color == 3 ? 1 : color;
        if(!xtrans || index == 0)
          p.metadata.black_level[index] = std::min(d.color.black + d.color.cblack[color], 65535U);
      }
    copy_samples(p, d.rawdata.raw_image, stride, 1);
  } else if(d.idata.dng_version && (d.rawdata.color3_image || d.rawdata.color4_image)) {
    p.channels = 3;
    if(d.rawdata.color3_image) copy_samples(p, &d.rawdata.color3_image[0][0], stride, 3);
    else copy_samples(p, &d.rawdata.color4_image[0][0], stride, 4);
    if(!(d.process_warnings & LIBRAW_WARN_DNG_STAGE2_APPLIED)) {
      const auto black = d.color.black;
      const auto white = p.metadata.white_level;
      if(white <= black) fail("invalid LinearRaw black and white levels");
      for(auto &value : p.data)
        value = static_cast<uint16_t>(std::lround(65535.0 * (std::clamp(unsigned(value), black, unsigned(white)) - black) / (white - black)));
    }
  } else {
    auto &params = raw.imgdata.params;
    params.output_bps = 16; params.output_color = 1;
    params.gamm[0] = params.gamm[1] = 1.;
    params.no_auto_bright = 1; params.use_camera_wb = 1;
    check_raw(raw.dcraw_process(), "developing non-mosaic raw");
    int error = LIBRAW_SUCCESS;
    std::unique_ptr<libraw_processed_image_t, MemImageRecycle> image(raw.dcraw_make_mem_image(&error));
    check_raw(error, "creating linear RGB image");
    if(!image || image->type != LIBRAW_IMAGE_BITMAP || image->bits != 16 || image->colors < 3)
      fail("LibRaw did not return a 16-bit RGB bitmap");
    p.width = image->width; p.height = image->height; p.channels = 3;
    p.active = {0, 0, p.height, p.width};
    const auto &inset = s.raw_inset_crops[0];
    if(inset.cwidth && inset.cheight && inset.cleft + inset.cwidth <= p.width &&
       inset.ctop + inset.cheight <= p.height)
      p.active = {inset.ctop, inset.cleft, inset.ctop + inset.cheight, inset.cleft + inset.cwidth};
    p.metadata.orientation = 1;
    srgb = true;
    copy_samples(p, reinterpret_cast<const uint16_t *>(image->data),
                 size_t(p.width) * image->colors, image->colors);
  }
  if(p.active.top >= p.active.bottom || p.active.left >= p.active.right ||
     p.active.bottom > p.height || p.active.right > p.width)
    fail("raw active area exceeds the sample dimensions");
  set_camera_color(p, d, srgb);
  p.visible = p.active;
  return p;
}

struct MetadataCrop {
  Rect rect;
  const char *description;
};

std::optional<MetadataCrop> camera_crop(const Pixels &p, const libraw_data_t &raw,
                                        const Exiv2::ExifData &exif, const std::string &group,
                                        bool has_default_crop, bool rendered_mosaic) {
  const auto &frame = p.visible;
  const auto centered = [&](int width, int height) {
    const int top = frame.top + (frame.height() - height) / 2;
    const int left = frame.left + (frame.width() - width) / 2;
    return Rect{top, left, top + height, left + width};
  };
  if(raw.idata.dng_version) {
    // DNG DefaultUserCrop is relative to the default crop, not to the stored sensor edges.
    auto user = find_tag(exif, group, 51125);
    if(user == exif.end() && group != "Image") user = find_tag(exif, "Image", 51125);
    if(user != exif.end()) {
      if(user->count() != 4) fail("invalid DNG DefaultUserCrop");
      const double top = user->toFloat(0), left = user->toFloat(1);
      const double bottom = user->toFloat(2), right = user->toFloat(3);
      if(!(0 <= top && top < bottom && bottom <= 1 && 0 <= left && left < right && right <= 1))
        fail("invalid DNG DefaultUserCrop");
      const Rect crop{frame.top + int(std::lround(top * frame.height())),
                      frame.left + int(std::lround(left * frame.width())),
                      frame.top + int(std::lround(bottom * frame.height())),
                      frame.left + int(std::lround(right * frame.width()))};
      if(crop.width() < 1 || crop.height() < 1) fail("DNG DefaultUserCrop is smaller than one pixel");
      if(!same_rect(crop, frame)) return MetadataCrop{crop, "DNG DefaultUserCrop"};
    }
    const auto model = lower(raw.idata.normalized_model);
    if(raw.idata.maker_index == LIBRAW_CAMERAMAKER_Leica &&
       (model.compare(0, 2, "q2") == 0 || model.compare(0, 2, "q3") == 0 ||
        model.compare(0, 8, "leica q2") == 0 || model.compare(0, 8, "leica q3") == 0)) {
      const auto zoom_tag = exif.findKey(Exiv2::ExifKey("Exif.Photo.DigitalZoomRatio"));
      const double zoom = zoom_tag != exif.end() && zoom_tag->count() ? zoom_tag->toFloat() : 1;
      if(std::isfinite(zoom) && zoom > 1 && zoom <= 10) {
        // A camera may already express its zoom through DefaultCropSize.
        if(!has_default_crop || std::abs(double(frame.width()) * zoom / p.active.width() - 1) > 0.02 ||
           std::abs(double(frame.height()) * zoom / p.active.height() - 1) > 0.02)
          return MetadataCrop{centered(int(std::lround(frame.width()/zoom)), int(std::lround(frame.height()/zoom))),
                              "Leica digital zoom"};
      }
    }
  } else {
    const int top = rendered_mosaic ? raw.rawdata.sizes.top_margin : 0;
    const int left = rendered_mosaic ? raw.rawdata.sizes.left_margin : 0;
    for(int i : {1, 0}) {
      const auto &inset = raw.sizes.raw_inset_crops[i];
      const Rect crop{inset.ctop - top, inset.cleft - left, inset.ctop - top + inset.cheight,
                      inset.cleft - left + inset.cwidth};
      if(crop.width() > 0 && crop.height() > 0 && crop.top >= frame.top && crop.left >= frame.left &&
         crop.bottom <= frame.bottom && crop.right <= frame.right && !same_rect(crop, frame))
        return MetadataCrop{crop, "camera inset crop"};
    }
  }

  unsigned aspect = raw.sizes.raw_aspect;
  if(!aspect && raw.idata.maker_index == LIBRAW_CAMERAMAKER_Sony) {
    const auto sony = raw.makernotes.sony.AspectRatio;
    if(std::isfinite(sony) && sony >= 0 && sony <= LIBRAW_IMAGE_ASPECT_MAXIMAL_REAL_ASPECT_VALUE)
      aspect = unsigned(sony);
  }
  double ratio;
  switch(aspect) {
    case LIBRAW_IMAGE_ASPECT_4to3: ratio = 4./3; break;
    case LIBRAW_IMAGE_ASPECT_16to9: ratio = 16./9; break;
    case LIBRAW_IMAGE_ASPECT_7to6: ratio = 7./6; break;
    default:
      if(aspect < LIBRAW_IMAGE_ASPECT_MINIMAL_REAL_ASPECT_VALUE || aspect > LIBRAW_IMAGE_ASPECT_MAXIMAL_REAL_ASPECT_VALUE) {
        if(has_default_crop) return MetadataCrop{frame, "DNG default crop"};
        return {};
      }
      ratio = aspect / 1000.;
  }
  const auto &scale = raw.sizes.pixel_aspect;
  if(std::isfinite(scale) && scale > 0) ratio /= scale;
  const int width = int(std::lround(std::min(double(frame.width()), frame.height() * ratio)));
  const int height = int(std::lround(std::min(double(frame.height()), frame.width() / ratio)));
  if(has_default_crop && width == frame.width() && height == frame.height()) return MetadataCrop{frame, "DNG default crop"};
  return MetadataCrop{centered(width, height), "camera aspect ratio"};
}

void crop_pixels(Pixels &p, const Options &o, std::optional<Rect> physical) {
  if(o.physical_crop) {
    auto wanted = resolve_crop(*o.physical_crop, p.visible.width(), p.visible.height());
    wanted.top += p.visible.top; wanted.bottom += p.visible.top;
    wanted.left += p.visible.left; wanted.right += p.visible.left;
    physical = wanted;
  }
  if(physical) {
    auto wanted = *physical;
    if(wanted.width() < 1 || wanted.height() < 1) fail("metadata crop is smaller than one pixel");
    wanted.top -= (int64_t(wanted.top - p.active.top) * o.crop_extension + 99) / 100;
    wanted.left -= (int64_t(wanted.left - p.active.left) * o.crop_extension + 99) / 100;
    wanted.bottom += (int64_t(p.active.bottom - wanted.bottom) * o.crop_extension + 99) / 100;
    wanted.right += (int64_t(p.active.right - wanted.right) * o.crop_extension + 99) / 100;
    const Rect stored{
      p.active.top + align_down(wanted.top - p.active.top, p.repeat),
      p.active.left + align_down(wanted.left - p.active.left, p.repeat),
      std::min(p.active.bottom, p.active.top + align_up(wanted.bottom - p.active.top, p.repeat)),
      std::min(p.active.right, p.active.left + align_up(wanted.right - p.active.left, p.repeat))};
    const size_t row_samples = size_t(stored.width()) * p.channels;
    for(int row = 0; row < stored.height(); ++row)
      std::memmove(p.data.data() + size_t(row) * row_samples,
                   p.data.data() + (size_t(stored.top + row) * p.width + stored.left) * p.channels,
                   row_samples * sizeof(uint16_t));
    if(p.repeat > 1) {
      auto old = p.pattern;
      uint16_t black[4];
      std::copy_n(p.metadata.black_level, 4, black);
      for(int y = 0; y < p.repeat; ++y)
        for(int x = 0; x < p.repeat; ++x) {
          const int index = (y + stored.top) % p.repeat * p.repeat + (x + stored.left) % p.repeat;
          p.pattern[y * p.repeat + x] = old[index];
          if(p.repeat == 2) p.metadata.black_level[y * p.repeat + x] = black[index];
        }
    }
    p.width = stored.width(); p.height = stored.height();
    p.data.resize(row_samples * p.height);
    p.active = {0, 0, p.height, p.width};
    p.visible = {wanted.top - stored.top, wanted.left - stored.left,
                 wanted.bottom - stored.top, wanted.right - stored.left};
  }
  if(o.metadata_crop) {
    const auto crop = resolve_crop(*o.metadata_crop, p.visible.width(), p.visible.height());
    p.visible = {p.visible.top + crop.top, p.visible.left + crop.left,
                 p.visible.top + crop.bottom, p.visible.left + crop.right};
  }
}

struct Preview {
  std::vector<uint8_t> jpeg;
  dngio_jpeg_preview tag{};
};

Preview make_preview(const Pixels &p, int edge, int quality) {
  const auto &a = p.active;
  const int width = std::max<int64_t>(1, int64_t(a.width()) * edge / std::max(a.width(), a.height()));
  const int height = std::max<int64_t>(1, int64_t(a.height()) * edge / std::max(a.width(), a.height()));
  std::vector<uint8_t> row(size_t(width) * 3);
  struct JpegState {
    jpeg_compress_struct jpeg{};
    jpeg_error_mgr errors{};
    std::jmp_buf failure;
    unsigned char *data = nullptr;
    unsigned long size = 0;
    ~JpegState() { jpeg_destroy_compress(&jpeg); std::free(data); }
  };
  auto state = std::make_unique<JpegState>();
  state->jpeg.err = jpeg_std_error(&state->errors);
  state->jpeg.client_data = state.get();
  state->errors.error_exit = [](j_common_ptr jpeg) {
    auto *state = static_cast<JpegState *>(jpeg->client_data);
    std::longjmp(state->failure, 1);
  };
  if(setjmp(state->failure)) fail("cannot encode JPEG preview");
  jpeg_create_compress(&state->jpeg);
  jpeg_mem_dest(&state->jpeg, &state->data, &state->size);
  state->jpeg.image_width = width; state->jpeg.image_height = height;
  state->jpeg.input_components = 3; state->jpeg.in_color_space = JCS_RGB;
  jpeg_set_defaults(&state->jpeg);
  jpeg_set_quality(&state->jpeg, quality, TRUE);
  jpeg_start_compress(&state->jpeg, TRUE);
  // Sample a full CFA period for the preview. The DNG retains the original samples.
  for(int y = 0; y < height; ++y) {
    for(int x = 0; x < width; ++x) {
      const int origin_x = a.left + int64_t(x) * (a.width() - p.repeat) / width;
      const int origin_y = a.top + int64_t(y) * (a.height() - p.repeat) / height;
      double sum[3]{};
      int count[3]{};
      for(int dy = 0; dy < p.repeat; ++dy)
        for(int dx = 0; dx < p.repeat; ++dx) {
          const int px = std::clamp(origin_x + dx, a.left, a.right - 1);
          const int py = std::clamp(origin_y + dy, a.top, a.bottom - 1);
          const auto *value = p.data.data() + (size_t(py) * p.width + px) * p.channels;
          if(p.channels == 3) {
            for(int c = 0; c < 3; ++c) { sum[c] = value[c] / 65535.; count[c] = 1; }
          } else {
            const int c = p.pattern[py % p.repeat * p.repeat + px % p.repeat];
            const auto black = p.metadata.black_level[p.repeat == 2 ? py % 2 * 2 + px % 2 : 0];
            sum[c] += (double(*value) - black) / std::max(1, int(p.metadata.white_level) - black);
            ++count[c];
          }
        }
      for(int c = 0; c < 3; ++c) {
        const double value = std::clamp(sum[c] / std::max(count[c], 1) / p.metadata.as_shot_neutral[c], 0., 1.);
        const double gamma = value < 0.0031308 ? 12.92 * value : 1.055 * std::pow(value, 1./2.4) - 0.055;
        row[size_t(x) * 3 + c] = static_cast<uint8_t>(std::lround(255 * gamma));
      }
    }
    JSAMPROW scanline = row.data();
    jpeg_write_scanlines(&state->jpeg, &scanline, 1);
  }
  jpeg_finish_compress(&state->jpeg);
  Preview result;
  result.jpeg.assign(state->data, state->data + state->size);
  result.tag = {result.jpeg.data(), result.jpeg.size(), uint32_t(width), uint32_t(height)};
  return result;
}

Rect transcode(const fs::path &input, const fs::path &output, const Options &o, std::string &settings,
               const std::optional<ProfileIndex> &profiles, SelectedProfile &camera, SelectedProfile &lens,
               EmbeddedLens &embedded, bool &applied_stage3, bool &cropped_from_metadata,
               std::string &output_report) {
  LibRaw raw;
  check_raw(raw.open_file(input.c_str()), "opening input");
  auto source = read_metadata(input);
  const auto &exif = source->exifData();
  const auto &d = raw.imgdata;
  const bool dng = d.idata.dng_version != 0;
  const bool physical = o.physical_crop || o.physical_crop_meta;
  const bool skip_lens = physical && (o.skip_lens_corrections || o.lens_profile == "none");
  const auto group = dng ? raw_group(exif) : "Image";
  const auto has_opcode = [&](uint16_t tag) {
    const auto found = find_tag(exif, group, tag);
    return found != exif.end() && found->size() > 4;
  };
  const bool source_stage3 = dng && has_opcode(51022);
  if(!dng && !skip_lens && (o.lens_profile.empty() || (o.profiles_disabled() && o.lens_profile != "none"))) {
    const bool compatible = (physical || o.dng_version >= dngVersion_1_4_0_0) &&
                            d.idata.colors == 3 && (d.idata.filters == 9 || d.idata.filters >= 1000);
    if(compatible) {
      const auto &s = d.sizes;
      const auto &crop = s.raw_inset_crops[0];
      LensGeometry geometry{double(s.width), double(s.height), 0, 0, double(s.width), double(s.height)};
      if(crop.cwidth && crop.cheight && crop.cleft >= s.left_margin && crop.ctop >= s.top_margin &&
         crop.cleft + crop.cwidth <= s.left_margin + s.width && crop.ctop + crop.cheight <= s.top_margin + s.height) {
        geometry.crop_x = crop.cleft - s.left_margin;
        geometry.crop_y = crop.ctop - s.top_margin;
        geometry.crop_width = crop.cwidth;
        geometry.crop_height = crop.cheight;
      }
      embedded = read_embedded_lens(input, exif, source->byteOrder() == Exiv2::littleEndian, geometry);
    }
    if(embedded.opcodes.empty() && compatible && o.verbose) {
      std::cerr << std::quoted(input.u8string()) << ": no supported embedded lens corrections\n";
    }
  }
  const auto camera_name = [&](uint16_t tag, const char *fallback) {
    const auto value = find_tag(exif, "Image", tag);
    return value != exif.end() && value->count() ? value->toString() : std::string(fallback);
  };
  const auto make = camera_name(271, d.idata.make);
  const auto camera_model = camera_name(272, d.idata.model);
  const std::string model = make.empty() && camera_model.empty() ? "Unknown camera" : make + " " + camera_model;
  if(!o.profiles_disabled() && (profiles || !o.camera_profile.empty() || !o.lens_profile.empty())) {
    const auto embedded_model = camera_name(50708, "");
    const auto normalized_model = std::string(d.idata.normalized_make) + " " + d.idata.normalized_model;
    const std::string camera_sql = std::string(
        "SELECT path, name FROM profiles WHERE kind='camera' AND camera<>'' AND camera IN (?,?,?) AND ")
        + (profiles && profiles->schema_version >= 3 ? "is_adobe_standard=1"
           : "lower(name)='adobe standard' AND lower(substr(path, -4))='.dcp'")
        + " ORDER BY id";
    camera = select_profile(profiles, false, o.camera_profile, model, camera_sql.c_str(),
        {model, embedded_model, normalized_model});
    if(!camera.path.empty() && o.dng_version < dngVersion_1_4_0_0)
      throw ProfileError("camera profiles require --dng-version 1.4 or newer");
    const auto lens_tag = exif.findKey(Exiv2::ExifKey("Exif.Photo.LensModel"));
    std::string lens_name = lens_tag == exif.end() ? "" : lens_tag->toString();
    if(lens_name.empty()) lens_name = d.lens.Lens;
    if(lens_name.empty()) {
      const auto tag = Exiv2::lensName(exif);
      if(tag != exif.end()) lens_name = tag->print(&exif);
    }
    const bool skip_lcp = skip_lens || (o.lens_profile.empty() && (!embedded.opcodes.empty() || source_stage3));
    lens = select_profile(profiles, true, skip_lcp ? "none" : o.lens_profile,
        lens_name.empty() ? model + " (unknown lens)" : model + " / " + lens_name,
        "SELECT p.path, p.name FROM profiles p JOIN "
        "(SELECT DISTINCT profile FROM lens_matches WHERE raw=1 AND lens=? "
        "AND make IN ('',?,?) AND model IN ('',?,?)) m ON p.id=m.profile "
        "WHERE p.kind='lens' ORDER BY p.id",
        {lens_name, make, d.idata.normalized_make, camera_model, d.idata.normalized_model});
  }
  const bool opcodes = dng && (has_opcode(51008) || has_opcode(51009) || source_stage3);
  if(physical && !skip_lens) {
    const auto &xmp = source->xmpData();
    const auto enabled = xmp_value(xmp, "Xmp.crs.LensProfileEnable");
    const bool referenced = enabled == "1" || lower(enabled) == "true" ||
        (enabled.empty() && std::any_of(xmp.begin(), xmp.end(), lens_xmp));
    if(!lens.path.empty() || referenced)
      fail("physical crop cannot apply Camera Raw lens profile references; use --skip-lens-corrections");
  }
  if(skip_lens && source_stage3) {
#ifdef DNGIO_LIBRAW_SKIP_LENS_CORRECTIONS
    if(dngio_libraw_skip_lens_corrections(&raw.imgdata) != DNGIO_OK)
      fail("cannot skip DNG lens corrections");
#else
    fail("skipping DNG lens corrections requires an updated libdngio");
#endif
  }

  dngio_opcode_plan *plan = nullptr;
  if(source_stage3 && raw.imgdata.idata.filters) {
    if(dngio_libraw_prepare_mosaic_stage3(&raw.imgdata, &plan) != DNGIO_OK)
      fail("unsupported DNG Stage 3 corrections");
  }
  std::unique_ptr<dngio_opcode_plan, decltype(&dngio_free_opcodes)> stage3(plan, dngio_free_opcodes);
  if(opcodes && !dngio_libraw_supports_dng(&raw.imgdata))
    fail("unsupported DNG layout or corrections");
  check_raw(raw.unpack(), "decoding raw data");
  if(physical && !embedded.opcodes.empty()) {
    const auto &s = d.sizes;
    if(dngio_prepare_opcodes_u16(embedded.opcodes.data(), embedded.opcodes.size(), 3,
                                s.width, s.height, 3, s.pixel_aspect, &plan) != DNGIO_OK)
      fail("cannot prepare embedded lens corrections");
    stage3.reset(plan);
    embedded = {};
  }
  if(stage3 && is_lossy_mosaic(o.compression))
    fail("Stage 3 corrections require linear output");
  auto pixels = read_pixels(raw, stage3.get());
  applied_stage3 = d.process_warnings & LIBRAW_WARN_DNG_STAGE3_APPLIED;
  if(!embedded.opcodes.empty() && pixels.channels != 1)
    fail("embedded lens corrections require a camera RAW mosaic");
  if(is_lossy_mosaic(o.compression) && pixels.repeat != 2)
    fail("lossy mosaic compression requires a 2x2 Bayer mosaic");

  const auto crop_width = tag_number(exif, group, 50720);
  const auto crop_height = tag_number(exif, group, 50720, 1);
  const auto x = tag_number(exif, group, 50719);
  const auto y = tag_number(exif, group, 50719, 1);
  const bool has_default_crop = dng && crop_width && crop_height &&
      uint64_t(x) + crop_width <= unsigned(pixels.active.width()) &&
      uint64_t(y) + crop_height <= unsigned(pixels.active.height());
  if(has_default_crop) {
    const int left = pixels.active.left + x, top = pixels.active.top + y;
    pixels.visible = {top, left, top + int(crop_height), left + int(crop_width)};
  }

  const auto recorded = o.physical_crop_meta
      ? camera_crop(pixels, d, exif, group, has_default_crop, stage3 != nullptr) : std::nullopt;
  const Rect full{0, 0, pixels.height, pixels.width};
  cropped_from_metadata = recorded && !same_rect(recorded->rect, full);
  crop_pixels(pixels, o, cropped_from_metadata ? std::optional<Rect>{recorded->rect} : std::nullopt);
  if(o.physical_crop_meta) {
    if(cropped_from_metadata)
      output_report += "\n  Physical crop: " + std::to_string(pixels.width) + "x" + std::to_string(pixels.height) +
                       " stored pixels from " + recorded->description;
    else output_report += recorded ? "\n  Physical crop: recorded crop already covers the stored image"
                                  : "\n  Physical crop: no supported camera crop found";
  }
  auto &m = pixels.metadata;
  auto original = input.filename().u8string();
  const auto original_tag = find_tag(exif, "Image", 50827);
  if(dng && !o.embed_original && original_tag != exif.end()) original = original_tag->toString();
  m.unique_camera_model = model.c_str();
  m.camera_make = make.empty() ? nullptr : make.c_str();
  m.camera_model = camera_model.empty() ? nullptr : camera_model.c_str();
  m.original_raw_filename = original.c_str();
  m.active_area[0] = pixels.active.top; m.active_area[1] = pixels.active.left;
  m.active_area[2] = pixels.active.bottom; m.active_area[3] = pixels.active.right;
  if(pixels.repeat == 6) m.xtrans = pixels.pattern.data();
  if(pixels.repeat == 2) std::copy_n(pixels.pattern.data(), 4, m.cfa);
  auto exposure = find_tag(exif, "Image", 50730);
  if(group != "Image" && (exposure == exif.end() || !exposure->count()))
    exposure = find_tag(exif, group, 50730);
  if(exposure != exif.end() && exposure->count()) m.baseline_exposure = exposure->toFloat();

  dngio_dng_metadata *metadata = nullptr;
  dngio_read_camera_metadata(input.u8string().c_str(), &metadata);
  std::unique_ptr<dngio_dng_metadata, decltype(&dngio_free_camera_metadata)> owner(metadata, dngio_free_camera_metadata);
  dngio_dng_export_options options{};
  options.compression = export_compression(o);
  options.jxl_effort = o.effort;
  options.jxl_distance = o.distance_set ? o.distance : std::max(0.01f, dngio_jxl_distance_from_quality(o.quality));
  options.jpeg_quality = o.quality;
  options.source_metadata = metadata;
  options.preserve_raw_layout = dng && !o.physical_crop && !cropped_from_metadata && !opcodes && pixels.channels == 1;
#ifdef DNGIO_EXPORT_SAMPLE_DEPTH
  if(o.bits_per_sample >= 0) {
    const unsigned source_bits = dng ? tag_number(exif, group, 258) : d.color.raw_bps;
    const bool linear = pixels.channels == 3 || o.compression == Compression::lossy_linear;
    const bool baseline_jpeg = options.compression == DNGIO_DNG_JPEG_LOSSY_LINEAR;
    const bool automatic = o.bits_per_sample == 0;
    if(baseline_jpeg && !automatic) fail("lossy JPEG LinearRaw requires 8 bits per sample; use auto or DNG 1.7.1");
    unsigned max_code = 65535;
    if(!linear) max_code = std::max<unsigned>(m.white_level, *std::max_element(pixels.data.begin(), pixels.data.end()));
    unsigned depth = automatic ? 16 : o.bits_per_sample;
    std::string reason;
    if(baseline_jpeg) {
      depth = 8;
      reason = "lossy JPEG LinearRaw requires 8 bits";
    } else if(automatic && linear) {
      reason = "auto kept full LinearRaw precision";
    } else if(automatic) {
      if(source_bits == 10 || source_bits == 12 || source_bits == 14 || source_bits == 16) {
        if(max_code < (1u << source_bits)) {
          depth = source_bits;
          reason = "auto kept source depth without bit-depth rounding";
        } else reason = "auto kept 16 bits to preserve the sample values and levels";
      } else reason = "auto kept 16 bits because the source depth is unavailable or unsupported";
    } else reason = linear && depth < 16 ? "requested reduction, LinearRaw samples rounded" :
                    "requested depth without bit-depth rounding";

    const auto target_max = (1u << depth) - 1;
    if(!linear && max_code > target_max) {
      const auto reduce = [&](uint16_t value) { return uint16_t((uint32_t(value) * target_max + max_code/2) / max_code); };
      std::transform(pixels.data.begin(), pixels.data.end(), pixels.data.begin(), reduce);
      std::transform(std::begin(m.black_level), std::end(m.black_level), std::begin(m.black_level), reduce);
      m.white_level = reduce(m.white_level);
      options.preserve_raw_layout = false;
      reason = "requested reduction, mosaic samples and levels rounded";
    }
    options.bits_per_sample = depth;
    output_report += "\n  Bit depth: " + std::to_string(depth) + " bits per sample (" + reason + ')';
    if(source_bits >= 8 && source_bits <= 32)
      output_report += ", source " + std::to_string(source_bits) + " bits";
  }
#endif
  Preview thumbnail, preview;
  if(o.preview_size) {
    const int edge = std::max(1, (std::max(pixels.active.width(), pixels.active.height()) * o.preview_size + 50) / 100);
    thumbnail = make_preview(pixels, std::min(edge, 256), o.preview_quality);
    if(edge > 256) preview = make_preview(pixels, edge, o.preview_quality);
    options.thumbnail = thumbnail.tag;
    options.preview = preview.tag;
  }
  if(o.verbose)
    std::cerr << std::quoted(input.u8string()) << ": writing "
              << (pixels.repeat == 6 ? "X-Trans 6x6" : pixels.repeat == 2 ? "Bayer" : "LinearRaw") << '\n';
#ifdef _WIN32
  FILE *stream = _wfopen(output.c_str(), L"wb");
#else
  FILE *stream = std::fopen(output.c_str(), "wb");
#endif
  if(!stream) fail("cannot open temporary DNG for writing");
  const auto status = pixels.channels == 1
      ? dngio_write_bayer_dng_with_options(stream, pixels.data.data(), pixels.data.size(),
          pixels.width, pixels.height, pixels.width, &m, &options)
      : dngio_write_linear_dng(stream, pixels.data.data(), pixels.data.size(),
          pixels.width, pixels.height, size_t(pixels.width) * 3, &m, &options);
  const int close_status = std::fclose(stream);
  if(status != DNGIO_OK || close_status)
    fail("libdngio could not write the DNG (status " + std::to_string(status) + ")");
  if(is_lossy_mosaic(o.compression) || o.compression == Compression::lossy_linear) {
    std::ostringstream params;
    if(options.compression == DNGIO_DNG_JPEG_LOSSY_LINEAR) params << "JPEG quality=" << o.quality;
    else {
      params << "JXL distance=" << options.jxl_distance;
      if(!o.distance_set) params << " quality=" << o.quality;
    }
    settings = params.str();
  }
  return {pixels.visible.top - pixels.active.top, pixels.visible.left - pixels.active.left,
          pixels.visible.bottom - pixels.active.top, pixels.visible.right - pixels.active.left};
}

std::string convert_one(const fs::path &input, const fs::path &output, const Options &o,
                        const std::optional<ProfileIndex> &profiles) {
  if(fs::exists(output) && !o.overwrite) fail("output exists (use --overwrite): " + output.u8string());
  const fs::path parent = fs::absolute(output).parent_path();
  fs::create_directories(parent);
#ifdef _WIN32
  const auto directory = parent / (".raw2dng-" + make_uuid());
  if(!fs::create_directory(directory)) fail("temporary output directory already exists");
#else
  std::string directory = (parent / ".raw2dng-XXXXXX").string();
  if(!mkdtemp(directory.data()))
    fail("cannot create temporary output directory: " + std::string(std::strerror(errno)));
#endif
  std::error_code ignored;
  std::string report;
  try {
    const fs::path partial = fs::path(directory) / "output.dng";
    std::string settings, output_report;
    SelectedProfile camera, lens;
    EmbeddedLens embedded;
    bool applied_stage3 = false, cropped_from_metadata = false;
    const Rect crop = transcode(input, partial, o, settings, profiles, camera, lens, embedded,
                                applied_stage3, cropped_from_metadata, output_report);
    report = write_metadata(input, partial, crop, o, settings, camera, lens, embedded,
                            applied_stage3, cropped_from_metadata) + output_report;
    if(fs::exists(output) && !o.overwrite) fail("output exists (use --overwrite): " + output.u8string());
    fs::rename(partial, output);
  } catch(...) {
    fs::remove_all(directory, ignored);
    throw;
  }
  fs::remove_all(directory, ignored);
  return report;
}

std::vector<fs::path> collect_inputs(const Options &o) {
  std::vector<fs::path> result;
  for(const auto &input : o.inputs) {
    if(fs::is_regular_file(input)) result.push_back(input);
    else if(fs::is_directory(input)) {
      if(!o.recursive) fail("directory input requires --recursive: " + input.u8string());
      for(const auto &entry : fs::recursive_directory_iterator(input))
        if(entry.is_regular_file() && (!o.analyze || lower(entry.path().extension().u8string()) == ".dng"))
          result.push_back(entry.path());
    } else fail("input does not exist: " + input.u8string());
  }
  std::sort(result.begin(), result.end());
  return result;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t **wide) {
  try {
    std::vector<std::string> args;
    for(int i = 0; i < argc; ++i) args.push_back(fs::path(wide[i]).u8string());
    std::vector<char *> pointers;
    for(auto &arg : args) pointers.push_back(arg.data());
    auto argv = pointers.data();
#else
int main(int argc, char **argv) {
  try {
#endif
    Options options = parse_options(argc, argv);
    if(options.list_cameras) {
      for(const char **camera = LibRaw::cameraList(); *camera; ++camera) std::cout << *camera << '\n';
      return 0;
    }
    if(options.inputs.empty()) { usage(std::cerr); return 2; }
    const auto inputs = collect_inputs(options);
    const auto profiles = options.analyze ? std::optional<ProfileIndex>{} : read_profiles(options);
    int failures = 0;
    for(const auto &input : inputs) {
      try {
        if(options.analyze) {
          analyze_one(input);
          continue;
        }
        fs::path output = options.output_dir.empty() ? input.parent_path() : options.output_dir;
        output /= input.stem();
        output += ".dng";
        if(fs::exists(output) && fs::equivalent(input, output))
          fail("input and output are the same file; use -o");
        const auto report = convert_one(input, output, options, profiles);
        std::cout << std::quoted(input.u8string()) << " -> " << std::quoted(output.u8string()) << '\n'
                  << report << '\n';
      } catch(const ProfileError &e) {
        std::cerr << "raw2dng: " << std::quoted(input.u8string()) << ": " << e.what() << '\n';
        return 1;
      } catch(const std::exception &e) {
        std::cerr << "raw2dng: " << std::quoted(input.u8string()) << ": " << e.what() << '\n';
        ++failures;
      }
    }
    return failures ? 1 : 0;
  } catch(const std::exception &e) {
    std::cerr << "raw2dng: " << e.what() << '\n';
    return 2;
  }
}
