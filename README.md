# raw2dng

Convert camera RAW files to Digital Negative (DNG), transcode existing DNGs,
or inspect their compression and capture metadata from the command line on Linux and Windows x64.

> This product includes DNG technology under license by Adobe.

raw2dng 0.2.0 uses libdngio 1.1.1 and patched LibRaw for DNG conversion.
Run `raw2dng --version` to see which library version your build uses.
[Select source dependencies](BUILD.md#select-source-dependencies)

## Windows x64

Extract the entire Windows ZIP into a new directory. Keep `raw2dng.exe`
and the DLLs together. Open PowerShell in that directory and run the following commands with your own input file.

```powershell
.\raw2dng.exe --version
.\raw2dng.exe -o converted "C:\Photos\photo.ARW"
.\raw2dng.exe --analyze converted\photo.dng
```

See [Cross-compile for Windows x64](BUILD.md#cross-compile-for-windows-x64)
to build the portable ZIP on Linux.

## Portable Linux x86-64 build

Extract the Linux archive and run the executable from the extracted directory.

```sh
./raw2dng --help
./raw2dng -o converted photo.ARW
./raw2dng --analyze converted/photo.dng
```

The executable requires glibc 2.36 or newer. The RAW, image codec and metadata
libraries are linked into the executable.
[Build the portable Linux archive](BUILD.md#portable-linux-x86-64-archive).

## Linux quick start

From the repository root on Debian or Ubuntu, install the build tools, then build as your regular user.

```sh
sudo ./install-deps.sh
./build.sh
./build-raw2dng/raw2dng --version
```

Use `-h` or `--help` for build information and all command-line options.
`--version` prints only the build information. It includes the program
version, Git revision, working tree status at build time, origin URL,
platform, compiler, libdngio, LibRaw, Exiv2, and libjxl. A modified build
includes staged, unstaged or untracked changes in the source checkout.
Builds without Git metadata report an unknown revision and status.

See [Build from source](BUILD.md) for the pinned LibRaw revision, offline
builds and dependency versions.

Replace `photo.ARW` with your own file. These commands create a lossless DNG
in a separate directory and inspect it.

```sh
./build-raw2dng/raw2dng -o converted photo.ARW
./build-raw2dng/raw2dng --analyze converted/photo.dng
```

The default target is DNG 1.7.1 with lossless JPEG XL. For readers without
JPEG XL support, try `--dng-version 1.4 --compression lossless`.
Keep your originals until you have checked the results in your RAW editor.

## Inspect a DNG

`--analyze` and `--analyse` read metadata without writing files. You can pass
multiple files or scan a directory for DNG files.

```sh
./build-raw2dng/raw2dng --analyse first.dng second.dng
./build-raw2dng/raw2dng --analyze --recursive converted/
```

The report identifies the main image, including the mosaic pattern size or
linear layout, dimensions, bit depth, compression, strips or tiles, and DNG
version. It also shows the original RAW filename, capture time, camera, lens,
aperture, exposure time and ISO when available.

**Conversion history** lists recorded saves by raw2dng and Adobe DNG
Converter. A save can reuse compressed data, so its timestamp may differ
from the time the image was compressed. raw2dng records the encoding
settings it can identify in XMP history. JPEG XL distance zero indicates
lossless compression. A positive distance indicates lossy compression.
If a file lacks distance or quality information, the report cannot reliably
reconstruct it from file size or preview quality.

## Convert files

By default, output goes beside the input with the same base name and a
`.dng` extension. Use a separate output directory when transcoding an
existing DNG.

| Option | Effect |
| --- | --- |
| `-o DIR`, `--output DIR` | Write all results to `DIR` using each input's base name. |
| `-r`, `--recursive` | Accept directory inputs and scan their subdirectories. |
| `-f`, `--overwrite` | Replace existing output files. Transcoding a file still requires a different destination. |
| `-v`, `--verbose` | Report the image layout being written for each conversion. |

Recursive conversion tries every regular file and places all results in
one output directory when you use `-o`. Choose a destination outside the
input tree and check for duplicate base names before enabling overwrite.

```sh
./build-raw2dng/raw2dng photo.CR3
./build-raw2dng/raw2dng --compression lossless-jxl -o converted *.NEF
./build-raw2dng/raw2dng --recursive --compression lossy_mosaic_tile \
  --distance 1.0 --effort 7 -o converted camera-card/
```

## Compression and compatibility

| Compression | DNG 1.1 | DNG 1.4 | DNG 1.7.1 |
| --- | --- | --- | --- |
| `uncompressed` | Yes | Yes | Yes |
| `lossless` | Lossless JPEG | Lossless JPEG | Lossless JPEG XL |
| `lossy_mosaic_tile` | No | No | Tiled JPEG XL, retains Bayer mosaic |
| `lossy_mosaic_single` | No | No | One JPEG XL strip, retains Bayer mosaic |
| `lossy-linear` | No | Lossy JPEG | Lossy JPEG XL |

| Option | Effect |
| --- | --- |
| `--dng-version VERSION`, `--target-version VERSION` | Select compatibility level `1.1`, `1.4`, or `1.7.1` (default). The writer sets the version tags for the selected mode. |
| `-c TYPE`, `--compression TYPE` | Select the compression mode. The default is `lossless`. Lossy linear output is demosaiced. |
| `--quality N` | Set lossy quality from 1 to 100 (default 90). For lossy JPEG XL, raw2dng maps this value to a distance. |
| `--distance N` | Set the lossy JPEG XL distance from 0.01 to 25, overriding the quality mapping. Smaller values preserve more detail. |
| `--effort N` | Set JPEG XL encoding effort from 1 to 9 (default 7). Higher values spend more time on encoding. |

Builds with libdngio 1.1.1 use fixed 512×512 tiles for tiled JPEG XL output,
including lossless and lossy exports. With OpenMP enabled, tiled JPEG XL
decoding and encoding can each use up to eight CPU threads.

```sh
./build-raw2dng/raw2dng --dng-version 1.1 --compression lossless photo.ARW
./build-raw2dng/raw2dng --dng-version 1.4 --compression lossy-linear --quality 90 photo.ARW
./build-raw2dng/raw2dng --dng-version 1.7.1 --compression lossy_mosaic_tile --quality 90 photo.ARW
./build-raw2dng/raw2dng --compression lossy_mosaic_single --distance 0.71 -o converted photo.ARW
```

Use `lossy_mosaic_single` for a single-strip DNG from a 2×2 Bayer mosaic.
It uses the same range encoding as `lossy_mosaic_tile` and stores a grayscale
JPEG XL frame with a linear transfer function.

The `lossless-jpeg` (`jpeg`) and `lossless-jxl` (`jxl`) options select the
lossless codec directly. Explicit JPEG XL modes require target 1.7.1.

## Previews and cropping

`--preview-size` scales both preview dimensions relative to the visible raw
image. `100` uses full visible resolution, `50` (the default) uses half
the width and height, and `0` disables both the preview and thumbnail.
Positive values embed a thumbnail with a longest edge of up to 256 pixels.
Larger previews are stored separately. `--preview-quality` sets the JPEG
quality of both images from 1 to 100 (default 90).

Crop options without the `--physical-` prefix change DNG crop metadata but
retain all raw pixels. Physical crop options remove pixels first. One physical
and one metadata crop may be combined. Within either group, select at most one
of these forms.

| Crop form | Metadata crop | Physical crop |
| --- | --- | --- |
| Symmetric margins `X,Y` in pixels | `--crop-margin-px` | `--physical-crop-margin-px` |
| Symmetric margins `X,Y` in percent | `--crop-margin-pct` | `--physical-crop-margin-pct` |
| Independent margins `L,T,R,B` in pixels | `--crop-margins-px` | `--physical-crop-margins-px` |
| Independent margins `L,T,R,B` in percent | `--crop-margins-pct` | `--physical-crop-margins-pct` |
| Rectangle `X1,Y1,X2,Y2` in pixels | `--crop-rect-px` | `--physical-crop-rect-px` |
| Rectangle `X1,Y1,X2,Y2` in percent | `--crop-rect-pct` | `--physical-crop-rect-pct` |

Write percentages without a `%` sign. Margins must be non-negative.
Rectangle coordinates may be negative to count
from the right or bottom edge. Zero for `X2` or `Y2` means the full width or
height. Invalid, empty, and out-of-bounds rectangles are rejected and never
clamped.

Physical Bayer and X-Trans crops are expanded outward to the 2x2 or 6x6 CFA
grid while the requested area remains the visible metadata crop. With a
physical crop, add `--crop-extension N` to restore 0 to 99 percent of each
excluded active-sensor margin before alignment (default 0). A DNG
that contains opcode lists cannot be physically cropped safely because those
operations use coordinates in the original raw image. Use metadata crop for
such an input. Embedded previews always show the full image after physical
cropping and deliberately ignore the additional metadata crop.

Run `./build-raw2dng/raw2dng --help` for all options. Output files are written atomically and
existing files are not replaced unless `--overwrite` is supplied.

## Camera and lens profiles

The profile helpers require Python 3. Use the index builder to scan a directory
of DCP and LCP files.
The SQLite database stores references to the original files. Keep those files
available to raw2dng.

```sh
./helpers/build_profile_index.sh /path/to/profiles -o profiles.sqlite
./helpers/build_profile_index.sh /path/to/more-profiles --append -o profiles.sqlite
raw2dng --profiles profiles.sqlite photo.ARW
```

To extract profiles from a local Adobe DNG Converter Windows installer, put
`innoextract` on your `PATH` and run the extractor. It also builds the index.

```sh
./helpers/extract-adobe-profiles.sh /path/to/installer.exe ./profiles
```

Paths are relative to the database by default. Use `--absolute-paths` to store
absolute paths. Rebuild an older JSON index from the profile directories.

`--profiles` overrides `DNGRAW_PROFILES`. If an indexed profile type has no
match or multiple matches, raw2dng stops with an error. Use
`-cp` or `--camera_profile` and `-lp` or `--lens-profile` with a profile path
to bypass automatic matching. An exact index name also works when it identifies
a single profile.

raw2dng embeds the selected DCP in the DNG and records the selected LCP as
a Camera Raw XMP reference. Adobe Camera Raw requires the referenced LCP to
be installed.

## RAW data and metadata

LibRaw supplies the camera model, sensor data and calibration for camera
RAW inputs. Use `--list-cameras` to check the linked LibRaw version's camera
list. Conventional Bayer and 6×6 X-Trans inputs retain their sensor mosaic
in lossless mode. Reduced-resolution three-component RAW files, including
Sony M/S RAW, and other layouts without a supported mosaic go through
LibRaw's 16-bit linear RGB conversion. This step changes the image data
even if the output codec is lossless.

Patched LibRaw and libdngio read supported existing DNGs. If a DNG needs
corrections or a layout that libdngio cannot decode, the converter reports
an error. A lossless rewrite of a lossy input preserves the samples available
after decoding. Use `--analyze` to check the output compression.

raw2dng uses statically linked Exiv2 to copy capture EXIF, GPS, XMP and
MakerNotes it can decode and write. For Sony
ARW files it can store MakerNotes and encrypted SR2 data in DNGPrivateData.
Use `--embed-original` to include the complete input file for later recovery.
This increases file size and can preserve private metadata. Check GPS,
camera identifiers and embedded originals before sharing a DNG.

See [Third-party licenses and attribution](LICENSING.md).

## AI assistance

OpenAI Codex assisted with development of raw2dng, including its build
scripts, testing and documentation.
