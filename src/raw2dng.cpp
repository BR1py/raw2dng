// SPDX-License-Identifier: GPL-2.0-or-later
#include <exiv2/exiv2.hpp>
// This product includes DNG technology under license by Adobe.
#include <libraw/libraw.h>
#include <tiffio.h>
#include <jxl/encode.h>
#include <zlib.h>

#include "build-info.h"
#include "dng_file_stream.h"
#include "dng_host.h"
#include "dng_ifd.h"
#include "dng_image_writer.h"
#include "dng_info.h"
#include "dng_jpeg_image.h"
#include "dng_jxl.h"
#include "dng_linearization_info.h"
#include "dng_memory_stream.h"
#include "dng_mosaic_info.h"
#include "dng_negative.h"
#include "dng_opcode_list.h"
#include "dng_preview.h"
#include "dng_read_image.h"
#include "dng_render.h"
#include "dng_shared.h"
#include "dng_color_space.h"
#include "dng_tag_codes.h"
#include "dng_tag_values.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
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
  bool overwrite = false;
  bool recursive = false;
  bool verbose = false;
  bool analyze = false;
  bool list_cameras = false;
  bool embed_original = false;
  std::vector<fs::path> inputs;
};

class JxlHost final : public dng_host {
 public:
  JxlHost(float distance, int effort, int quality)
      : distance_(distance), effort_(effort), quality_(quality) {}
  std::int32_t LossyJPEGQuality() const override { return quality_; }
  dng_jxl_encode_settings *MakeJXLEncodeSettings(
      use_case_enum use_case, const dng_image &, const dng_negative * = nullptr) const override {
    const bool lossless = use_case == use_case_LosslessMosaic
                       || use_case == use_case_LosslessMainImage
                       || use_case == use_case_LosslessEnhancedImage
                       || use_case == use_case_LosslessTransparency
                       || use_case == use_case_LosslessDepth
                       || use_case == use_case_LosslessSemanticMask
                       || use_case == use_case_LosslessGainMap;
    auto *settings = new dng_jxl_encode_settings;
    settings->SetDistance(lossless ? 0.f : distance_);
    if(lossless) settings->SetFastest();
    settings->SetEffort(static_cast<std::uint32_t>(effort_));
    settings->SetUseOriginalColorEncoding(true);
    return settings;
  }
 private:
  real32 distance_;
  int effort_;
  int quality_;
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
      << "Adobe DNG SDK: " RAW2DNG_SDK "\n"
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
    "      --crop-extension N    restore 0..99 percent of excluded physical margins\n"
    "      --embed-original      embed the complete source file for exact recovery\n"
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
  if(o.crop_extension && !o.physical_crop)
    fail("crop extension requires a physical crop");
  return o;
}

void register_dng_tags(TIFF *tif) {
  static const TIFFFieldInfo fields[] = {
    {50706, 4, 4, TIFF_BYTE, FIELD_CUSTOM, 1, 0, const_cast<char *>("DNGVersion")},
    {50707, 4, 4, TIFF_BYTE, FIELD_CUSTOM, 1, 0, const_cast<char *>("DNGBackwardVersion")},
    {50708, -1, -1, TIFF_ASCII, FIELD_CUSTOM, 1, 0, const_cast<char *>("UniqueCameraModel")},
    {50710, -1, -1, TIFF_BYTE, FIELD_CUSTOM, 1, 1, const_cast<char *>("CFAPlaneColor")},
    {50711, 1, 1, TIFF_SHORT, FIELD_CUSTOM, 1, 0, const_cast<char *>("CFALayout")},
    {50713, 2, 2, TIFF_SHORT, FIELD_CUSTOM, 1, 0, const_cast<char *>("BlackLevelRepeatDim")},
    {50714, -1, -1, TIFF_RATIONAL, FIELD_CUSTOM, 1, 1, const_cast<char *>("BlackLevel")},
    {50717, -1, -1, TIFF_LONG, FIELD_CUSTOM, 1, 1, const_cast<char *>("WhiteLevel")},
    {50719, 2, 2, TIFF_RATIONAL, FIELD_CUSTOM, 1, 0, const_cast<char *>("DefaultCropOrigin")},
    {50720, 2, 2, TIFF_RATIONAL, FIELD_CUSTOM, 1, 0, const_cast<char *>("DefaultCropSize")},
    {50721, -1, -1, TIFF_SRATIONAL, FIELD_CUSTOM, 1, 1, const_cast<char *>("ColorMatrix1")},
    {50728, -1, -1, TIFF_RATIONAL, FIELD_CUSTOM, 1, 1, const_cast<char *>("AsShotNeutral")},
    {50778, 1, 1, TIFF_SHORT, FIELD_CUSTOM, 1, 0, const_cast<char *>("CalibrationIlluminant1")},
    {50827, -1, -1, TIFF_BYTE, FIELD_CUSTOM, 1, 1, const_cast<char *>("OriginalRawFileName")},
    {33421, 2, 2, TIFF_SHORT, FIELD_CUSTOM, 1, 0, const_cast<char *>("CFARepeatPatternDim")},
    {33422, -1, -1, TIFF_BYTE, FIELD_CUSTOM, 1, 1, const_cast<char *>("CFAPattern")}
  };
  TIFFMergeFieldInfo(tif, fields, sizeof(fields) / sizeof(fields[0]));
}

struct TiffCloser { void operator()(TIFF *p) const { if(p) TIFFClose(p); } };
using TiffPtr = std::unique_ptr<TIFF, TiffCloser>;

TiffPtr open_memory_tiff(dng_memory_stream &stream) {
  // Both writers use classic TIFF offsets.
  constexpr auto limit = std::numeric_limits<uint32_t>::max();
  stream.SetLengthLimit(limit);
  TiffPtr tif(TIFFClientOpen("in-memory DNG", "w", &stream,
    [](thandle_t handle, void *data, tmsize_t size) -> tmsize_t {
      auto &stream = *static_cast<dng_memory_stream *>(handle);
      if(size < 0) return -1;
      if(stream.Position() >= stream.Length()) return 0;
      const auto count = std::min<uint64_t>(size, stream.Length() - stream.Position());
      try {
        stream.Get(data, count);
        return count;
      } catch(...) {
        return -1;
      }
    },
    [](thandle_t handle, void *data, tmsize_t size) -> tmsize_t {
      auto &stream = *static_cast<dng_memory_stream *>(handle);
      if(size < 0 || uint64_t(size) > limit - stream.Position()) return -1;
      try {
        stream.Put(data, size);
        return size;
      } catch(...) {
        return -1;
      }
    },
    [](thandle_t handle, toff_t offset, int whence) -> toff_t {
      auto &stream = *static_cast<dng_memory_stream *>(handle);
      // libtiff passes relative negative offsets as unsigned values.
      if(whence == SEEK_CUR) offset += stream.Position();
      else if(whence == SEEK_END) offset += stream.Length();
      else if(whence != SEEK_SET) return toff_t(-1);
      if(offset > limit) return toff_t(-1);
      stream.SetWritePosition(offset);
      return offset;
    },
    [](thandle_t) { return 0; },
    [](thandle_t handle) -> toff_t { return static_cast<dng_memory_stream *>(handle)->Length(); },
    [](thandle_t, void **, toff_t *) { return 0; },
    [](thandle_t, void *, toff_t) {}));
  if(!tif) fail("cannot create in-memory DNG");
  return tif;
}

void set_common_tags(TIFF *tif, const libraw_data_t &d, bool linear) {
  const uint8_t version[4] = {1, 4, 0, 0};
  const uint8_t backward[4] = {1, 2, 0, 0};
  const std::string model = std::string(d.idata.make) + " " + d.idata.model;
  TIFFSetField(tif, 50706, version);
  TIFFSetField(tif, 50707, backward);
  TIFFSetField(tif, 50708, model.c_str());
  TIFFSetField(tif, TIFFTAG_MAKE, d.idata.make);
  TIFFSetField(tif, TIFFTAG_MODEL, d.idata.model);
  TIFFSetField(tif, TIFFTAG_SOFTWARE, software_agent);
  static const uint16_t orientations[] = {1, 2, 4, 3, 5, 8, 6, 7};
  if(!linear && d.sizes.flip >= 0 && d.sizes.flip < 8)
    TIFFSetField(tif, TIFFTAG_ORIENTATION, orientations[d.sizes.flip]);
  TIFFSetField(tif, 50778, static_cast<uint16_t>(21));

  float matrix[9];
  const float xyz_to_srgb[9] = {3.2404542f,-1.5371385f,-0.4985314f,
                                -0.9692660f,1.8760108f,0.0415560f,
                                0.0556434f,-0.2040259f,1.0572252f};
  if(linear) std::copy(std::begin(xyz_to_srgb), std::end(xyz_to_srgb), matrix);
  else for(int r = 0; r < 3; ++r) for(int c = 0; c < 3; ++c)
    matrix[r * 3 + c] = d.color.cam_xyz[r][c];
  TIFFSetField(tif, 50721, 9, matrix);

  float neutral[3] = {1.f, 1.f, 1.f};
  if(!linear && d.color.cam_mul[0] > 0 && d.color.cam_mul[1] > 0 && d.color.cam_mul[2] > 0) {
    for(int i = 0; i < 3; ++i) neutral[i] = 1.f / d.color.cam_mul[i];
    const float maximum = std::max({neutral[0], neutral[1], neutral[2]});
    for(float &v : neutral) v /= maximum;
  }
  TIFFSetField(tif, 50728, 3, neutral);
}

void write_cfa_dng(dng_memory_stream &stream, const fs::path &source,
                   const libraw_data_t &d, bool xtrans) {
  auto tif = open_memory_tiff(stream);
  register_dng_tags(tif.get());
  const uint32_t width = d.sizes.raw_width, height = d.sizes.raw_height;
  TIFFSetField(tif.get(), TIFFTAG_SUBFILETYPE, static_cast<uint32_t>(0));
  TIFFSetField(tif.get(), TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif.get(), TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif.get(), TIFFTAG_BITSPERSAMPLE, 16);
  TIFFSetField(tif.get(), TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tif.get(), TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_CFA);
  TIFFSetField(tif.get(), TIFFTAG_COMPRESSION, COMPRESSION_NONE);
  TIFFSetField(tif.get(), TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif.get(), TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
  TIFFSetField(tif.get(), TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tif.get(), width * 2));
  set_common_tags(tif.get(), d, false);

  const uint16_t repeat = xtrans ? 6 : 2;
  const uint16_t dims[2] = {repeat, repeat};
  uint8_t pattern[36];
  float blacks[36];
  // DNG indexes the CFA and black pattern from the start of ActiveArea.
  for(int y = 0; y < repeat; ++y) for(int x = 0; x < repeat; ++x) {
    const int color = xtrans ? d.idata.xtrans[y][x]
                            : (d.idata.filters >> ((y * 2 + x) * 2)) & 3;
    const int index = y * repeat + x;
    pattern[index] = color == 3 ? 1 : color;
    blacks[index] = static_cast<float>(d.color.black + d.color.cblack[color]);
  }
  const uint8_t colors[3] = {0, 1, 2};
  TIFFSetField(tif.get(), 33421, dims);
  TIFFSetField(tif.get(), 33422, repeat * repeat, pattern);
  TIFFSetField(tif.get(), 50710, 3, colors);
  TIFFSetField(tif.get(), 50711, static_cast<uint16_t>(1));
  TIFFSetField(tif.get(), 50713, dims);
  TIFFSetField(tif.get(), 50714, repeat * repeat, blacks);
  uint32_t white = d.color.maximum ? d.color.maximum : 65535;
  TIFFSetField(tif.get(), 50717, 1, &white);
  const uint32_t active_area[4] = {d.sizes.top_margin, d.sizes.left_margin,
                                 uint32_t(d.sizes.top_margin) + d.sizes.height,
                                 uint32_t(d.sizes.left_margin) + d.sizes.width};
  if(active_area[2] > height || active_area[3] > width)
    fail("LibRaw active area exceeds the sensor dimensions");
  const float origin[2] = {0.f, 0.f};
  float crop[2] = {static_cast<float>(d.sizes.width), static_cast<float>(d.sizes.height)};
  TIFFSetField(tif.get(), TIFFTAG_ACTIVEAREA, active_area);
  TIFFSetField(tif.get(), 50719, origin);
  TIFFSetField(tif.get(), 50720, crop);
  const std::string filename = source.filename().u8string();
  TIFFSetField(tif.get(), 50827, static_cast<uint32_t>(filename.size()), filename.data());

  const auto *base = reinterpret_cast<const uint8_t *>(d.rawdata.raw_image);
  for(uint32_t row = 0; row < height; ++row)
    if(TIFFWriteScanline(tif.get(), const_cast<uint8_t *>(base + static_cast<size_t>(row) * d.sizes.raw_pitch), row) < 0)
      fail("error writing CFA pixels");
  if(!TIFFWriteDirectory(tif.get())) fail("error writing CFA DNG directory");
}

void write_linear_dng(dng_memory_stream &stream, const libraw_data_t &d,
                      const libraw_processed_image_t &image) {
  if(image.type != LIBRAW_IMAGE_BITMAP || image.colors < 3 || image.bits != 16)
    fail("LibRaw did not return a 16-bit RGB bitmap");
  uint32_t left = 0, top = 0, width = image.width, height = image.height;
  const auto &inset = d.sizes.raw_inset_crops[0];
  if(inset.cwidth > 0 && inset.cheight > 0
     && inset.cleft + inset.cwidth <= image.width
     && inset.ctop + inset.cheight <= image.height) {
    left = inset.cleft;
    top = inset.ctop;
    width = inset.cwidth;
    height = inset.cheight;
  }
  auto tif = open_memory_tiff(stream);
  register_dng_tags(tif.get());
  TIFFSetField(tif.get(), TIFFTAG_SUBFILETYPE, static_cast<uint32_t>(0));
  TIFFSetField(tif.get(), TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif.get(), TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif.get(), TIFFTAG_BITSPERSAMPLE, 16);
  TIFFSetField(tif.get(), TIFFTAG_SAMPLESPERPIXEL, 3);
  // DNG LinearRaw. Older libtiff headers do not expose the symbolic name.
  TIFFSetField(tif.get(), TIFFTAG_PHOTOMETRIC, static_cast<uint16_t>(34892));
  TIFFSetField(tif.get(), TIFFTAG_COMPRESSION, COMPRESSION_NONE);
  TIFFSetField(tif.get(), TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif.get(), TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
  TIFFSetField(tif.get(), TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tif.get(), width * 6));
  set_common_tags(tif.get(), d, true);
  uint32_t white[3] = {65535, 65535, 65535};
  TIFFSetField(tif.get(), 50717, 3, white);
  const size_t source_stride = static_cast<size_t>(image.width) * image.colors * 2;
  std::vector<uint16_t> row(static_cast<size_t>(width) * 3);
  for(uint32_t y = 0; y < height; ++y) {
    const auto *src = reinterpret_cast<const uint16_t *>(image.data + (y + top) * source_stride);
    for(uint32_t x = 0; x < width; ++x) for(int c = 0; c < 3; ++c)
      row[static_cast<size_t>(x) * 3 + c] = src[static_cast<size_t>(x + left) * image.colors + c];
    if(TIFFWriteScanline(tif.get(), row.data(), y) < 0) fail("error writing linear pixels");
  }
  if(!TIFFWriteDirectory(tif.get())) fail("error writing linear DNG directory");
}

int32_t crop_value(double value, int32_t extent, bool percent) {
  const double pixels = percent ? value * static_cast<double>(extent) / 100.0 : value;
  if(pixels < static_cast<double>(std::numeric_limits<int32_t>::min()) ||
     pixels > static_cast<double>(std::numeric_limits<int32_t>::max()))
    fail("crop value is outside the supported range");
  return static_cast<int32_t>(std::llround(pixels));
}

dng_rect resolve_crop(const CropSpec &spec, int32_t width, int32_t height) {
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
  return dng_rect(top, left, bottom, right);
}

int32_t align_down(int32_t value, int32_t step) { return value - value % step; }
int32_t align_up(int32_t value, int32_t step) {
  return ((value + step - 1) / step) * step;
}

void apply_physical_crop(dng_negative &negative, const CropSpec &spec, int extension) {
  if(negative.OpcodeList1().Count() || negative.OpcodeList2().Count() ||
     negative.OpcodeList3().Count())
    fail("physical crop is not supported for DNG input containing opcode lists; "
         "use a metadata crop instead");
  const dng_image *stage1 = negative.Stage1Image();
  if(!stage1) fail("physical crop requires a readable raw image");
  const auto *levels = negative.GetLinearizationInfo();
  const dng_rect active = levels ? levels->fActiveArea : stage1->Bounds();
  const dng_rect bounds(0, 0, active.H(), active.W());
  const dng_rect visible = negative.DefaultCropArea();
  const dng_rect relative = resolve_crop(spec, visible.W(), visible.H());
  dng_rect wanted = (relative + visible.TL()) & bounds;
  if(wanted.IsEmpty()) fail(spec.option + " lies outside the active sensor area");
  wanted.t -= (wanted.t * int64_t(extension) + 99) / 100;
  wanted.l -= (wanted.l * int64_t(extension) + 99) / 100;
  wanted.b += ((bounds.b - wanted.b) * int64_t(extension) + 99) / 100;
  wanted.r += ((bounds.r - wanted.r) * int64_t(extension) + 99) / 100;

  int32_t align_h = 1, align_v = 1;
  if(const dng_mosaic_info *mosaic = negative.GetMosaicInfo()) {
    if(mosaic->fCFAPatternSize.h > 0) align_h = mosaic->fCFAPatternSize.h;
    if(mosaic->fCFAPatternSize.v > 0) align_v = mosaic->fCFAPatternSize.v;
  }
  if(levels) {
    align_h = std::lcm(align_h, static_cast<int32_t>(levels->fBlackLevelRepeatCols));
    align_v = std::lcm(align_v, static_cast<int32_t>(levels->fBlackLevelRepeatRows));
  }
  const dng_rect stored(std::max(bounds.t, align_down(wanted.t, align_v)),
                        std::max(bounds.l, align_down(wanted.l, align_h)),
                        std::min(bounds.b, align_up(wanted.b, align_v)),
                        std::min(bounds.r, align_up(wanted.r, align_h)));
  if(stored.t > wanted.t || stored.l > wanted.l ||
     stored.b < wanted.b || stored.r < wanted.r || stored.IsEmpty())
    fail(spec.option + " cannot be CFA-aligned within the raw image");

  const dng_rect sensor = stored + active.TL();
  AutoPtr<dng_image> cropped(stage1->Clone());
  cropped->Trim(sensor);
  negative.SetStage1Image(cropped);
  negative.ClearRawImage();
  negative.ClearRawImageDigest();
  negative.SetActiveArea(dng_rect(0, 0, stored.H(), stored.W()));
  negative.SetMaskedAreas(0, nullptr);
  if(levels && levels->RowBlackCount()) {
    const auto *rows = levels->fBlackDeltaV->Buffer_real64();
    const std::vector<double> cropped_rows(rows + stored.t, rows + stored.b);
    negative.SetRowBlacks(cropped_rows.data(), cropped_rows.size());
  }
  if(levels && levels->ColumnBlackCount()) {
    const auto *columns = levels->fBlackDeltaH->Buffer_real64();
    const std::vector<double> cropped_columns(columns + stored.l, columns + stored.r);
    negative.SetColumnBlacks(cropped_columns.data(), cropped_columns.size());
  }
  negative.SetDefaultCropOrigin(static_cast<std::uint32_t>(wanted.l - stored.l),
                                static_cast<std::uint32_t>(wanted.t - stored.t));
  negative.SetDefaultCropSize(static_cast<std::uint32_t>(wanted.W()),
                              static_cast<std::uint32_t>(wanted.H()));
  negative.SetRawDefaultCrop(static_cast<std::uint32_t>(wanted.l - stored.l),
                             static_cast<std::uint32_t>(wanted.t - stored.t),
                             static_cast<std::uint32_t>(wanted.W()),
                             static_cast<std::uint32_t>(wanted.H()));
}

void apply_metadata_crop(dng_negative &negative, const CropSpec &spec) {
  const dng_rect visible = negative.DefaultCropArea();
  const dng_rect relative = resolve_crop(spec, visible.W(), visible.H());
  negative.SetDefaultCropOrigin(static_cast<std::uint32_t>(visible.l + relative.l),
                                static_cast<std::uint32_t>(visible.t + relative.t));
  negative.SetDefaultCropSize(static_cast<std::uint32_t>(relative.W()),
                              static_cast<std::uint32_t>(relative.H()));
  negative.SetRawDefaultCrop(static_cast<std::uint32_t>(visible.l + relative.l),
                             static_cast<std::uint32_t>(visible.t + relative.t),
                             static_cast<std::uint32_t>(relative.W()),
                             static_cast<std::uint32_t>(relative.H()));
}

void embed_original(dng_host &host, dng_negative &negative, const fs::path &original) {
  dng_file_stream source(original.c_str());
  const uint64_t size = source.Length();
  constexpr uint32_t block_size = 65536;
  const uint64_t maximum = std::numeric_limits<uint32_t>::max();
  if(size > maximum) fail("original file exceeds the DNG embedding size limit");
  const uint32_t blocks = (size + block_size - 1) / block_size;
  dng_memory_stream payload(host.Allocator());
  payload.SetLengthLimit(maximum);
  payload.SetBigEndian();
  payload.Put_uint32(size);
  // OriginalRawFileData stores a table of block boundaries before the zlib blocks.
  std::vector<uint32_t> offsets;
  offsets.reserve(size_t(blocks) + 1);
  payload.PutZeros((uint64_t(blocks) + 1) * sizeof(uint32_t));
  std::array<uint8_t, block_size> input;
  std::vector<uint8_t> compressed(compressBound(block_size));
  uint64_t remaining = size;
  while(remaining) {
    offsets.push_back(payload.Position());
    const uint32_t count = std::min<uint64_t>(remaining, block_size);
    source.Get(input.data(), count);
    uLongf length = compressed.size();
    if(compress2(compressed.data(), &length, input.data(), count, Z_DEFAULT_COMPRESSION) != Z_OK)
      fail("cannot compress original file for embedding");
    payload.Put(compressed.data(), length);
    remaining -= count;
  }
  offsets.push_back(payload.Position());
  payload.PutZeros(7 * sizeof(uint32_t)); // No resource fork or file metadata.
  payload.SetWritePosition(sizeof(uint32_t));
  for(uint32_t offset : offsets) payload.Put_uint32(offset);
  AutoPtr<dng_memory_block> block(payload.AsMemoryBlock(host.Allocator()));
  negative.SetOriginalRawFileName(original.filename().u8string().c_str());
  negative.SetOriginalRawFileData(block);
  negative.SetHasOriginalRawFileData(true);
  negative.SetOriginalRawFileDigest(dng_fingerprint());
}

void copy_sony_private_data(dng_host &host, dng_negative &negative, const fs::path &original) {
  dng_file_stream source(original.c_str());
  const uint32_t byte_order = source.Get_uint16();
  if(byte_order != 0x4949 && byte_order != 0x4d4d) return;
  source.SetBigEndian(byte_order == 0x4d4d);
  if(source.Get_uint16() != 42) return;
  source.SetReadPosition(0);
  dng_info info;
  info.Parse(host, source);
  const auto &tags = *info.fShared.Get();
  const auto fits = [&](uint64_t offset, uint64_t count) {
    return offset <= source.Length() && count <= source.Length() - offset;
  };

  dng_memory_stream data(host.Allocator());
  data.SetBigEndian();
  data.Put("Adobe", 6);
  const auto record = [&](const char *name, uint64_t offset, uint64_t count, bool trailing_byte) {
    const uint64_t length = 6 + count + trailing_byte;
    if(offset > UINT32_MAX || length > UINT32_MAX || !fits(offset, count))
      fail("Sony private metadata points outside the source file");
    data.Put(name, 4);
    data.Put_uint32(length);
    data.Put_uint16(byte_order);
    data.Put_uint32(offset);
    source.SetReadPosition(offset);
    source.CopyToStream(data, count);
    data.PutZeros(trailing_byte + (length % 2));
  };

  if(tags.fMakerNoteCount)
    record("MakN", tags.fMakerNoteOffset, tags.fMakerNoteCount, false);

  if(tags.fDNGPrivateDataCount == 4) {
    source.SetBigEndian(byte_order == 0x4d4d);
    source.SetReadPosition(tags.fDNGPrivateDataOffset);
    const uint32_t directory = source.Get_uint32();
    if(directory) {
      source.SetReadPosition(directory);
      const uint16_t entries = source.Get_uint16();
      if(!fits(uint64_t(directory) + 2, uint64_t(entries) * 12 + 4))
        fail("Sony SR2 directory extends past the source file");
      uint32_t encrypted_offset = 0, encrypted_length = 0;
      for(uint16_t i = 0; i < entries; ++i) {
        const uint16_t tag = source.Get_uint16();
        const uint16_t type = source.Get_uint16();
        const uint32_t count = source.Get_uint32();
        const uint32_t value = source.Get_uint32();
        if(type == ttLong && count && (tag == 0x7200 || tag == 0x7201)) {
          auto &field = tag == 0x7200 ? encrypted_offset : encrypted_length;
          field = value;
          if(count > 1) {
            const uint64_t next_entry = source.Position();
            source.SetReadPosition(value);
            field = source.Get_uint32();
            source.SetReadPosition(next_entry);
          }
        }
      }
      if(encrypted_offset >= uint64_t(directory) + 2 + uint64_t(entries) * 12 + 4
         && encrypted_length) {
        // ExifTool needs a byte after the encrypted data when it ends the last record.
        record("SR2 ", directory, uint64_t(encrypted_offset) - directory + encrypted_length, true);
      }
    }
  }
  if(data.Position() == 6) return;
  AutoPtr<dng_memory_block> block(data.AsMemoryBlock(host.Allocator()));
  negative.SetPrivateData(block);
}

void compress_fullframe_mosaic(JxlHost &host, dng_image_writer &writer, dng_negative &negative) {
  const dng_image &raw = negative.RawImage();
  if(negative.RawImageStage() != dng_negative::rawImageStagePostOpcode2 ||
     raw.Planes() != 1 || raw.PixelType() != ttShort || raw.Width() < 2 || raw.Height() < 2)
    fail("lossy_mosaic_single requires a 16-bit Bayer mosaic after DNG corrections");

  real64 black_level[kMaxColorPlanes];
  const dng_rect bounds = raw.Bounds();
  AutoPtr<dng_image> companded(EncodeImageForCompression(
      host, raw, bounds, true, true, negative.RawImageBlackLevel() / 65535.0,
      black_level, negative.OpcodeList2()));
  negative.SetActiveArea(bounds);
  negative.SetBlackLevel(std::round(black_level[0]));

  AutoPtr<dng_image> interleaved(host.Make_dng_image(bounds, 1, ttShort));
  Interleave2D(host, *companded, *interleaved, 2, 2, true);
  companded.Reset();

  dng_ifd strip;
  strip.fCompression = ccJXL;
  strip.fPhotometricInterpretation = piCFA;
  strip.fSamplesPerPixel = 1;
  strip.fBitsPerSample[0] = 16;
  strip.fImageWidth = strip.fTileWidth = bounds.W();
  strip.fImageLength = strip.fTileLength = bounds.H();
  strip.fUsesStrips = true;
  strip.fRowInterleaveFactor = strip.fColumnInterleaveFactor = 2;
  std::unique_ptr<dng_jxl_encode_settings> settings(host.MakeJXLEncodeSettings(
      dng_host::use_case_LossyMosaic, *interleaved, &negative));
  // Linear grayscale with XYB encoding gives jxl-oxide one channel per sample.
  settings->SetUseOriginalColorEncoding(false);
  strip.fJXLEncodeSettings = std::move(settings);
  auto color = std::make_shared<JxlColorEncoding>();
  JxlColorEncodingSetToLinearSRGB(color.get(), JXL_TRUE);
  strip.fJXLColorEncoding = std::move(color);

  AutoPtr<dng_lossy_compressed_image> compressed(new dng_jxl_image);
  compressed->EncodeTiles(host, writer, *interleaved, strip);
  negative.SetRawLossyCompressedImage(compressed);
  negative.ClearRawLossyCompressedImageDigest();
  negative.ClearRawImageDigest();
}

bool transcode(std::unique_ptr<dng_stream> source, const fs::path &output, const Options &o,
               const fs::path &original, std::string &settings, bool sony_raw = false) {
  const bool lossless_jxl = o.compression == Compression::lossless_jxl
      || (o.compression == Compression::lossless && o.dng_version >= dngVersion_1_7_1_0);
  const bool fullframe = o.compression == Compression::lossy_jxl_fullframe;
  const bool lossy_jxl = is_lossy_mosaic(o.compression);
  const bool lossy_linear = o.compression == Compression::lossy_linear;
  const float distance = o.distance_set ? o.distance : JxlEncoderDistanceFromQuality(o.quality);
  JxlHost host((lossy_jxl || lossy_linear) ? distance : 0.f, o.effort, o.quality);
  host.SetSaveDNGVersion(o.dng_version);
  host.SetSaveLinearDNG(false);
  host.SetKeepOriginalFile(true);
  host.SetLosslessJXL(lossless_jxl);
  host.SetLossyMosaicJXL(lossy_jxl);
  dng_info info;
  info.Parse(host, *source); info.PostParse(host);
  if(!info.IsValidDNG()) fail("Adobe DNG SDK rejected the DNG");
  AutoPtr<dng_negative> negative;
  negative.Reset(host.Make_dng_negative());
  negative->Parse(host, *source, info);
  negative->PostParse(host, *source, info);
  negative->ReadStage1Image(host, *source, info);
  source.reset();
  negative->ValidateRawImageDigest(host);
  negative->SynchronizeMetadata();
  if(lossy_jxl && !negative->GetMosaicInfo())
    fail("lossy mosaic compression requires a CFA mosaic; use lossy-linear or lossless");
  if(fullframe) {
    const auto &mosaic = *negative->GetMosaicInfo();
    if(!mosaic.IsColorFilterArray() || mosaic.fCFAPatternSize != dng_point(2, 2))
      fail("lossy_mosaic_single requires a 2x2 Bayer mosaic");
    // Re-encode previously compressed inputs as a single strip as well.
    negative->ClearRawLossyCompressedImage();
  }
  if(o.physical_crop)
    apply_physical_crop(*negative.Get(), *o.physical_crop, o.crop_extension);
  if(negative->Stage1Image()) negative->BuildStage2Image(host);
  if(negative->Stage2Image() && (o.preview_size > 0 || lossy_linear
     || negative->RawImageStage() >= dng_negative::rawImageStagePreOpcode3))
    negative->BuildStage3Image(host);
  dng_image_writer writer;
  if(lossless_jxl) negative->LosslessCompressJXL(host, writer);
  else if(fullframe) compress_fullframe_mosaic(host, writer, *negative.Get());
  else if(lossy_jxl) negative->LossyCompressMosaicJXL(host, writer);
  else if(lossy_linear) negative->ConvertToProxy(host, writer, 0, 0);

  dng_preview_list previews;
  if(o.preview_size > 0 && negative->Stage3Image()) {
    const uint32_t long_edge = std::max(negative->DefaultFinalWidth(),
                                        negative->DefaultFinalHeight());
    const uint32_t requested_edge = std::max<uint32_t>(
        1, (long_edge * static_cast<uint32_t>(o.preview_size) + 50) / 100);
    const int jpeg_levels[13] = {5, 11, 23, 34, 46, 63, 76,
                                 77, 86, 90, 94, 97, 99};
    int quality_level = 0;
    for(int i = 1; i < 13; ++i)
      if(std::abs(jpeg_levels[i] - o.preview_quality)
         < std::abs(jpeg_levels[quality_level] - o.preview_quality))
        quality_level = i;

    auto append_preview = [&](uint32_t maximum_size) {
      dng_render render(host, *negative);
      render.SetFinalSpace(negative->IsMonochrome()
                           ? dng_space_GrayGamma22::Get()
                           : dng_space_sRGB::Get());
      render.SetFinalPixelType(ttByte);
      render.SetMaximumSize(maximum_size);
      AutoPtr<dng_image> image(render.Render());
      AutoPtr<dng_preview> preview(new dng_jpeg_preview);
      preview->fInfo.fApplicationName.Set("raw2dng");
      preview->fInfo.fApplicationVersion.Set(RAW2DNG_VERSION);
      preview->fInfo.fSettingsName.Set("Default");
      preview->fInfo.fColorSpace = image->Planes() == 1
                                  ? previewColorSpace_GrayGamma22
                                  : previewColorSpace_sRGB;
      auto *jpeg = dynamic_cast<dng_jpeg_preview *>(preview.Get());
      writer.EncodeJPEGPreview(host, *image, *jpeg, quality_level);
      previews.Append(preview);
    };

    const uint32_t thumbnail_edge = std::min<uint32_t>(256, requested_edge);
    append_preview(thumbnail_edge);
    if(requested_edge > thumbnail_edge) append_preview(requested_edge);
  }

  // Previews intentionally show the full image after physical cropping.
  // Metadata crop tags are applied only after preview rendering.
  if(o.metadata_crop) apply_metadata_crop(*negative.Get(), *o.metadata_crop);
  if(!negative->HasOriginalRawFileName() && lower(original.extension().u8string()) != ".dng")
    negative->SetOriginalRawFileName(original.filename().u8string().c_str());
  if(o.embed_original) embed_original(host, *negative.Get(), original);
  if(sony_raw) copy_sony_private_data(host, *negative.Get(), original);
  const bool private_maker_note = negative->PrivateLength() >= 10
      && std::memcmp(negative->PrivateData(), "Adobe\0MakN", 10) == 0;
  dng_file_stream destination(output.c_str(), true);
  writer.WriteDNG(host, destination, *negative.Get(),
                  previews.Count() ? &previews : nullptr,
                  o.dng_version, o.compression == Compression::uncompressed);
  destination.Flush();
  if(const auto *image = negative->RawLossyCompressedImage()) {
    std::ostringstream params;
    if(image->fCompressionCode == ccJXL && image->fJXLDistance >= 0) {
      params << "JXL distance=" << image->fJXLDistance;
      if((lossy_jxl || lossy_linear) && !o.distance_set && image->fJXLDistance == distance)
        params << " quality=" << o.quality;
    } else if(image->fCompressionCode == ccLossyJPEG && lossy_linear)
      params << "JPEG quality=" << o.quality;
    settings = params.str();
  }
  return private_maker_note;
}

struct LibRawRecycle { void operator()(LibRaw *p) const { delete p; } };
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

void analyze_one(const fs::path &input) {
  dng_host host;
  dng_file_stream stream(input.c_str());
  dng_info info;
  info.Parse(host, stream);
  info.PostParse(host);
  if(!info.IsValidDNG()) fail("Adobe DNG SDK rejected the DNG");
  const auto &raw = *info.fIFD.at(info.fMainIndex);
  std::cout << std::quoted(input.u8string()) << "\nImage: ";
  if(raw.fPhotometricInterpretation == piCFA)
    std::cout << "CFA mosaic " << raw.fCFARepeatPatternRows << 'x' << raw.fCFARepeatPatternCols;
  else if(raw.fPhotometricInterpretation == piLinearRaw)
    std::cout << "Linear Raw";
  else std::cout << "photometric " << raw.fPhotometricInterpretation;
  std::cout << ", " << raw.fImageWidth << 'x' << raw.fImageLength
            << ", " << raw.fBitsPerSample[0] << " bits\nCompression: ";
  switch(raw.fCompression) {
    case ccUncompressed: std::cout << "uncompressed"; break;
    case ccJPEG: std::cout << "lossless JPEG"; break;
    case ccLossyJPEG: std::cout << "lossy JPEG"; break;
    case ccDeflate: case ccOldDeflate: std::cout << "lossless Deflate"; break;
    case ccJXL:
      std::cout << "JPEG XL";
      if(raw.fJXLDistance < 0) std::cout << " (distance unknown)";
      else std::cout << (raw.fJXLDistance == 0 ? " lossless" : " lossy")
                     << ", distance=" << raw.fJXLDistance;
      break;
    default: std::cout << "TIFF code " << raw.fCompression;
  }
  std::cout << (raw.fUsesStrips ? " (strips)" : " (tiles)") << std::endl;
  const auto image = read_metadata(input);
  const auto &exif = image->exifData();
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
  const auto version = info.fShared->fDNGVersion;
  std::cout << "DNG version: " << (version >> 24) << '.' << (version >> 16 & 255)
            << '.' << (version >> 8 & 255) << '.' << (version & 255) << '\n';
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

void write_metadata(const fs::path &input, const fs::path &output, bool private_maker_note,
                    const std::string &settings) {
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
  // Preserve the generated TIFF layout and DNG calibration tags.
  static const std::string image_tags[] = {
    "Make", "Model", "Software", "ProcessingSoftware", "Artist", "Copyright",
    "ImageDescription", "DateTime", "DocumentName", "HostComputer", "CameraLabel",
    "XPTitle", "XPComment", "XPAuthor", "XPKeywords", "XPSubject",
    "XResolution", "YResolution", "ResolutionUnit", "WhitePoint",
    "PrimaryChromaticities", "Rating", "RatingPercent"
  };
  for(const auto &tag : source->exifData()) {
    const auto group = tag.groupName();
    if(group == "Image") {
      if(std::find(std::begin(image_tags), std::end(image_tags), tag.tagName()) ==
         std::end(image_tags)) continue;
    } else if(group != "Photo" && group != "GPSInfo" && group != "Iop"
              && (private_maker_note || !Exiv2::ExifTags::isMakerGroup(group))) {
      continue;
    }
    // Raw MakerNote offsets cannot be transplanted into a new TIFF.
    if(tag.key() == "Exif.Photo.MakerNote") continue;
    auto old = exif.findKey(Exiv2::ExifKey(tag.key()));
    if(old != exif.end()) exif.erase(old);
    exif.add(tag);
  }
  auto xmp = source->xmpData();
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
}

void convert_one(const fs::path &input, const fs::path &output, const Options &o) {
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
  try {
    const fs::path partial = fs::path(directory) / "output.dng";
    bool private_maker_note;
    std::string settings;
    if(lower(input.extension().u8string()) == ".dng") {
      private_maker_note = transcode(std::make_unique<dng_file_stream>(input.c_str()), partial, o, input, settings);
    } else {
      std::unique_ptr<LibRaw, LibRawRecycle> raw(new LibRaw);
      check_raw(raw->open_file(input.c_str()), "opening input");
      check_raw(raw->unpack(), "decoding raw data");
      const auto &d = raw->imgdata;
      const bool xtrans = d.rawdata.raw_image && d.idata.filters == 9 &&
                          d.idata.colors == 3;
      const bool bayer = d.rawdata.raw_image && d.idata.filters >= 1000 &&
                         d.idata.colors == 3;
      auto intermediate = std::make_unique<dng_memory_stream>(gDefaultDNGMemoryAllocator);
      if(bayer || xtrans) {
        write_cfa_dng(*intermediate, input, d, xtrans);
        if(o.verbose)
          std::cerr << std::quoted(input.u8string()) << ": preserving "
                    << (xtrans ? "X-Trans 6x6" : "Bayer") << " CFA\n";
      } else {
        if(is_lossy_mosaic(o.compression))
          fail("lossy JPEG XL is only supported for CFA mosaics; "
               "use lossless-jxl for Linear DNG output");
        auto &p = raw->imgdata.params;
        p.output_bps = 16; p.output_color = 1; p.gamm[0] = 1.0; p.gamm[1] = 1.0;
        p.no_auto_bright = 1; p.use_camera_wb = 1;
        check_raw(raw->dcraw_process(), "developing non-Bayer raw");
        int error = LIBRAW_SUCCESS;
        std::unique_ptr<libraw_processed_image_t, MemImageRecycle> image(raw->dcraw_make_mem_image(&error));
        check_raw(error, "creating linear RGB image");
        write_linear_dng(*intermediate, d, *image);
        if(o.verbose) std::cerr << std::quoted(input.u8string()) << ": writing linear RGB fallback\n";
      }
      const bool sony_raw = d.idata.maker_index == LIBRAW_CAMERAMAKER_Sony;
      raw.reset();
      intermediate->Flush();
      intermediate->SetReadPosition(0);
      private_maker_note = transcode(std::move(intermediate), partial, o, input, settings, sony_raw);
    }
    write_metadata(input, partial, private_maker_note, settings);
    if(fs::exists(output) && !o.overwrite) fail("output exists (use --overwrite): " + output.u8string());
    fs::rename(partial, output);
  } catch(...) {
    fs::remove_all(directory, ignored);
    throw;
  }
  fs::remove_all(directory, ignored);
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
        convert_one(input, output, options);
        std::cout << std::quoted(input.u8string()) << " -> " << std::quoted(output.u8string()) << '\n';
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
