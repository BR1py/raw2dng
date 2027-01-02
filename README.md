# raw2dng

Convert camera RAW files to Digital Negative (DNG), transcode existing DNGs,
or inspect their compression and capture metadata from the command line on Linux and Windows x64.

> This product includes DNG technology under license by Adobe.

raw2dng 0.3.0 uses libdngio 1.2.0 and patched LibRaw for DNG conversion.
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

libdngio uses fixed 512×512 tiles for tiled JPEG XL output,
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
| Crop recorded by the camera | — | `--physical-crop-meta` |

`--physical-crop-meta` crops the output DNG using the framing recorded in the
input RAW file's metadata. This can be an aspect ratio, such as 16:9 on a 3:2
sensor, or a digital crop, such as on a Leica Q-series camera that stores the
full sensor image.

By default, raw2dng applies supported built-in lens corrections before
cropping and removes the correction instructions from the output DNG. A
physical crop permanently discards pixels outside the stored crop. You can
combine this option with a metadata-only crop or `--crop-extension`.

```sh
raw2dng --physical-crop-meta -o converted photo.DNG
```

Write percentages without a `%` sign. Margins must be non-negative.
Rectangle coordinates may be negative to count
from the right or bottom edge. Zero for `X2` or `Y2` means the full width or
height. Invalid, empty, and out-of-bounds rectangles are rejected and never
clamped.

Physical Bayer and X-Trans crops are expanded outward to the 2x2 or 6x6 CFA
grid while the requested area remains the visible metadata crop. With a
physical crop, add `--crop-extension N` to restore 0 to 99 percent of each
excluded active-sensor margin before alignment (default 0).

Physical crops apply supported built-in lens corrections before cutting pixels.
This produces LinearRaw output when the corrections require demosaicing, as
with the Leica Q3's distortion correction. Add `--skip-lens-corrections` (or
`-lp none`) to crop without applying the lens corrections and keep the original
mosaic when possible. Sensor corrections such as bad-pixel repair still apply.
The output clears lens correction instructions in either mode.

Camera Raw lens profile references require an external renderer. If a
physical crop encounters an active reference, use `--skip-lens-corrections`
to discard it and proceed. Metadata-based physical crops also clear Leica
perspective coordinates for the original frame. Use `--embed-original` to
make the original frame recoverable. Embedded previews show the full image
after physical cropping and omit the additional metadata-only crop.

Run `./build-raw2dng/raw2dng --help` for all options. Output files are written atomically and
existing files are not replaced unless `--overwrite` is supplied.

## Using Adobe camera and lens profiles

The raw2dng author assumes no responsibility for licensing or copyright
consequences arising from your use of Adobe profiles. You are responsible
for checking the terms that apply to your files and confirming that you may
copy, use, embed, or redistribute them, including in DNGs you share.
[Adobe terms and product-specific terms](https://www.adobe.com/legal/terms.html)

### Prepare the profile files

raw2dng can read camera profiles (`.dcp`), camera templates (`.dng`), and lens
profiles (`.lcp`) from a local folder. The profile helpers require Python 3.

- If you already have the files from an Adobe installation, you can index those
  files directly. If your license permits copying them, use a separate working
  folder and copy the `CameraProfiles` and `LensProfiles` folders into it. Keep
  their subfolders. A separate copy keeps Adobe updates from changing the files
  your index references.
- If you have a local Adobe DNG Converter Windows installer, put
  `innoextract` on your `PATH` and run the extractor. It creates a new
  `./profiles` directory and builds `./profiles/profiles.sqlite`.

  ```sh
  ./helpers/extract-adobe-profiles.sh /path/to/installer.exe ./profiles
  ```

### Build the SQLite index

For profiles you copied yourself, run the index builder. Skip this step if
the extractor already created the index.

```sh
./helpers/build_profile_index.sh ./profiles
```

To use a DNG from Adobe DNG Converter as a camera template, place it in
`./profiles/DNGTemplates/` alongside the `CameraProfiles/` and `LensProfiles/`
folders, then rebuild the index. The indexer matches templates using the
camera make and model, or the DNG's unique camera model when those fields
are unavailable. Templates qualify for automatic selection when their
embedded primary profile is named `Adobe Standard`.

The builder reads profile metadata once and stores lookup keys and file paths
in `./profiles/profiles.sqlite`. During conversion, raw2dng queries SQLite for
matching camera and lens records and opens only the selected profile files.
The index avoids scanning folders and parsing every profile on each run.

Paths are relative to the database by default, so you can move the database
and its profile folders together. Use `--absolute-paths` to reference files at
fixed locations. Add another source folder with `--append`. Rebuild the index
after removing or replacing profile files.
Rebuild or append the profile folders if your existing index contains only
Adobe Standard. This adds file references for other styles so you can select
them explicitly.

```sh
./helpers/build_profile_index.sh ./more-profiles --append -o ./profiles/profiles.sqlite
```

### Select the index for conversion

Pass the database with `--profiles` or set the `DNGRAW_PROFILES` environment
variable. When both are set, `--profiles` takes precedence. Use
`--profiles none` to skip external profiles, including any explicit camera
or lens profile arguments. Camera-recorded lens corrections can still be used.

```sh
raw2dng --profiles ./profiles/profiles.sqlite photo.ARW
DNGRAW_PROFILES=./profiles/profiles.sqlite raw2dng photo.ARW
raw2dng --profiles none photo.ARW
```

For every camera make, raw2dng automatically uses the Adobe Standard DCP or
DNG template indexed for that model. The SQLite index marks these entries
with `is_adobe_standard`. If no Adobe Standard matches, conversion proceeds
without an external camera calibration. When applying a camera profile,
raw2dng embeds its calibration and clears inherited camera look references.
Lens correction uses the input file's correction data or an LCP.
Adobe Camera Raw needs the referenced LCP installed to apply the correction.

### Resolve profile conflicts

When automatic matching finds no profile, raw2dng continues without selecting
a profile of that type. If it finds multiple matches, it stops and lists the
candidates. For automatic camera selection, this happens when the same
camera has multiple indexed Adobe Standard entries.

Use `-cp` or `--camera_profile` to select a DCP or DNG template. Pass the
filename without its extension to look it up for the input camera. If there
is no filename match, raw2dng checks for an exact profile name for that
camera. When several files match, it lists their paths. Use a file path to
choose among them, to use a profile from another camera, or to use a file
outside the index.

Use `-lp` or `--lens-profile` to select an LCP by file path or exact index
name. The other profile type still uses automatic selection when an index is
configured. A selected camera profile must permit embedding and requires
DNG 1.4 or newer.

```sh
raw2dng --profiles ./profiles/profiles.sqlite -cp "Sony ILCE-7RM5 Camera PT" photo.ARW

raw2dng --profiles ./profiles/profiles.sqlite \
  --camera_profile "/path/to/Camera Standard.dcp" \
  --lens-profile "/path/to/Lens Profile.lcp" photo.ARW
```

Use `-cp none` to disable camera profile selection or `-lp none` to skip
both camera-recorded lens corrections and LCP selection for camera RAW inputs.

### Use lens corrections recorded by the camera

raw2dng uses lens corrections recorded in supported RAW files by default.
With DNG 1.4 or newer and an uncropped raw mosaic, it writes those corrections
as DNG opcodes. The supported formats are:

- **Sony ARW**, **Fujifilm RAF** and **Olympus or OM System ORF** with supported correction tags.
- **Panasonic RW2** with distortion or lateral chromatic aberration data.
- **Nikon NEF** with supported lens correction records and Auto Distortion Control enabled.
- **Canon EOS R5 Mark II and EOS R6 Mark III CR3** with timed lens correction data.

If the file yields no supported correction, raw2dng can look for an LCP in
the index. An input DNG with Stage 3 corrections also takes precedence over
automatic LCP matching.

When converting a camera RAW file, use `-lp` with an LCP path or exact index
name to override the camera-recorded correction.

The conversion preserves the raw mosaic and fits the manufacturer's
correction curves to the radial polynomials supported by DNG. These opcodes
apply by default in readers that support them. This includes supported Canon
timed lens data and Nikon optional corrections when Auto Distortion Control
is enabled. Adobe can store their distortion and vignetting as Camera
Settings profiles that the reader applies when profile corrections are
enabled. See [sample comparisons](lens-correction-samples.md).

```sh
raw2dng --profiles ./profiles/profiles.sqlite photo.ARW
```

After each conversion, raw2dng reports the camera calibration and whether
it embedded lens opcodes or wrote a Camera Raw LCP reference.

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

**The default is 16 bits per sample when `--bits-per-sample` is omitted.**
DNG 1.4 lossy JPEG LinearRaw always uses 8 bits.

Use `--bits-per-sample auto` to keep the recorded capture depth when the
mosaic samples and levels fit exactly at 10, 12, 14, or 16 bits. Auto uses
16 bits for LinearRaw or when a lower depth cannot preserve the values.
You can also select `10`, `12`, `14`, or `16` explicitly. A lower explicit
depth can round sample values even with lossless compression. The terminal
reports the depth written and whether the samples were rounded. DNG 1.4
lossy JPEG LinearRaw accepts `auto`. The option requires a libdngio build
with sample depth selection.

For supported camera DNGs with a Bayer mosaic and Stage 3 corrections, such
as the 14-bit Leica Q3 DNG, raw2dng applies the corrections after demosaicing
and writes corrected LinearRaw RGB. Use a lossless compression mode or
`lossy-linear` for these files.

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
