# Build raw2dng on Linux

Run the commands from the raw2dng repository root. The build uses libdngio,
matching LibRaw source, and system or bundled libjxl. It runs independently
of darktable.

## Cross-compile for Windows x64

Build on an x86-64 Linux host. The helper uses MinGW-w64 with the Universal
C Runtime (UCRT), libdngio with the pinned LibRaw revision, and MSYS2
UCRT64 libraries. The result is a portable ZIP including the runtime DLLs. You can build it without Wine or a Windows
installation. Unicode paths use the UTF-8 application code page, available
from Windows 10 version 1903.

On a recent Debian or Ubuntu host with glibc 2.38 or newer, install the host
tools and compiler runtime libraries. Use CMake 3.22 or newer for pkgconf
argument support.

```sh
sudo apt-get install cmake ninja-build pkgconf git curl ca-certificates \
  python3 dpkg util-linux tar zstd libgmp10 libisl23 libmpc3 libmpfr6 libzstd1
./build-windows.sh --jobs 4
```

Extract `build-windows/raw2dng-<version>-windows-x86_64.zip` on Windows and
follow the [PowerShell example](README.md#windows-x64). The executable in
the build directory alone lacks the packaged runtime dependencies.

The script uses `x86_64-w64-mingw32ucrt-g++` and matching binutils from
`PATH` if available. Otherwise it extracts the pinned Debian packages
locally. It checks SHA-256 digests for the default compiler packages,
MSYS2 packages and Exiv2 source archive. Downloaded dependencies
stay under `.tool-deps/windows/`. Use `./build-windows.sh --offline` to
rebuild from the cache.

For an existing toolchain, set any of these environment variables before
the first build. Use a fresh build directory after switching toolchains.

| Variable | Expected input |
| --- | --- |
| `UCRT64_ROOT` | MSYS2 UCRT64 prefix with `bin`, `include`, `lib/pkgconfig` and `share/licenses` |
| `LIBRAW_SOURCE_ROOT` | LibRaw at revision `c000f42` |
| `LIBDNGIO_SOURCE_DIR` | Local libdngio source checkout |

For the Wine smoke test, see [Run the regression tests](#run-the-regression-tests).

## Portable Linux x86-64 archive

Build on Debian 12 (Bookworm) x86-64 to target glibc 2.36 or compatible
newer versions. Ubuntu 22.04 ships glibc 2.35 and requires a separate build.
Use a Debian 12 container or virtual machine if your build host has a newer glibc.

```sh
sudo apt-get update
sudo apt-get install build-essential cmake ninja-build pkg-config binutils \
  git curl ca-certificates util-linux libjpeg-dev zlib1g-dev \
  libexpat1-dev libbrotli-dev liblcms2-dev libsqlite3-dev
./build-linux.sh --jobs 4
```

The script statically links the codec and metadata libraries, LibRaw and
the C++ runtime. The portable LibRaw build omits its optional ICC profile
transforms, which raw2dng does not request, and OpenMP. It checks the resulting ELF for dependencies and glibc
symbol versions before creating
`build-linux/raw2dng-<version>-linux-x86_64.tar.gz`.
The archive contains a single executable, documentation and license notices.

The script caches Exiv2, libdngio, LibRaw and the JPEG XL build under
`.tool-deps/linux/`. Run `./build-linux.sh --offline` to rebuild from
the cache. Use `LIBRAW_SOURCE_ROOT` to supply a local LibRaw checkout.

## Debian and Ubuntu

```sh
sudo ./install-deps.sh
./build.sh --jobs 4
./build-raw2dng/raw2dng --version
```

The installer uses APT to install system packages. Run the build itself
as a regular user. The version command should print the raw2dng and LibRaw versions.

The build script uses compatible installed libraries when available. It
can extract missing Debian development packages into `.tool-deps/`.
Keep this directory while using the executable because it can contain
shared libraries loaded at runtime.

## Select source dependencies

The build helpers use `LIBDNGIO_SOURCE_DIR` when set, then a sibling
`../libdngio` checkout if available. The download fallback is libdngio
[v1.2.0](https://github.com/BR1py/libdngio/tree/v1.2.0). Verify the linked
version with `raw2dng --version`.

The default LibRaw source is [revision c000f42](https://github.com/LibRaw/LibRaw/tree/c000f42d1fb1bd13d67481f2d79839593e94a4b2).
CMake applies the libdngio patch to a build-local copy of unpatched LibRaw.

For an offline build, pre-cache the dependencies and pass local paths.

```sh
LIBRAW_SOURCE_ROOT=/path/to/LibRaw LIBDNGIO_SOURCE_DIR=/path/to/libdngio \
  ./build.sh --offline
```

Use `./build.sh --help` for the cache and build directory options. Use fresh
directories when switching toolchains or dependency versions.

## Build directly with CMake

This build requires C and C++17 compilers, CMake 3.18 or newer, Git, pkg-config,
JPEG, zlib, Expat, SQLite, and libjxl and libjxl_threads 0.11 or newer. Building
the bundled libjxl also requires Brotli.

```sh
pkg-config --exists 'libjxl >= 0.11' 'libjxl_threads >= 0.11'
cmake -S . -B build-raw2dng -DCMAKE_BUILD_TYPE=Release
cmake --build build-raw2dng --parallel 4
./build-raw2dng/raw2dng --version
```

Set `-DLIBDNGIO_SOURCE_DIR=/path/to/libdngio` and
`-DLIBRAW_SOURCE_ROOT=/path/to/LibRaw` to use local sources.

## Check a conversion

Use a camera RAW file you own. Replace the filename in both commands.

```sh
./build-raw2dng/raw2dng -o converted photo.ARW
./build-raw2dng/raw2dng --analyze converted/photo.dng
```

Check the image dimensions, compression and original filename. Open the
result in your intended DNG reader to check rendering and compatibility.

## Run the regression tests

Install Git LFS, then download the pinned fixtures once. The test scripts
check SHA-256 digests before touching the files and write their outputs to
temporary directories. [Public fixture repository](https://github.com/BR1py/darktable-dngio-fixtures)

```sh
bash tests/fetch-fixtures.sh
bash tests/analyze.sh
```

The analysis test checks Adobe lossy DNG metadata, a lossy Bayer transcode
with compression history, and lossless conversions from Olympus ORF and
Sony ARW. The Sony test uses a physical crop to keep the run short. When
ExifTool is available, the test also checks compression history and reads
the Sony model and shutter count from the output MakerNotes.

The public fixture repository hosts sanitized copies of these three
raw.pixls.us samples. The tests check image layout, lossless JPEG XL
compression, camera model and original filename.
[Source URLs, dates and checksums](https://github.com/BR1py/darktable-dngio-fixtures/tree/fa50903bb60a17dea342cd32dabdd4d513d399e8/raw-pixls-us)

| Camera | Input fixture | Target file | Expected image layout |
| --- | --- | --- | --- |
| Fujifilm X-Pro2 | `_DSF3051.RAF` | `_DSF3051.dng` | 6×6 X-Trans mosaic |
| Nikon D5600 | `2018-01-20_01-14_0792.NEF` | `2018-01-20_01-14_0792.dng` | 2×2 Bayer mosaic |
| Canon EOS 5D Mark II | `09.canon.sraw1.cr2` | `09.canon.sraw1.dng` | Linear Raw from Canon sRAW |

To test a different Linux binary, pass its path as the first argument to
`tests/analyze.sh`. On Linux, install Wine with the `wine64` command and
`unzip` to test the Windows ZIP.

```sh
bash tests/analyze.sh ./build-linux/raw2dng
bash tests/windows.sh build-windows/raw2dng-0.3.0-windows-x86_64.zip
```

Both scripts take a fixture directory as an optional second argument.
This allows offline testing with an existing checkout of the same fixtures.
The build-information and portable ELF tests run without image fixtures.

## GitHub Actions

The workflow runs on pushes, pull requests and manual dispatch. For a
standalone checkout under the BR1py account, put this directory at the
repository root so GitHub finds `.github/workflows/ci.yml`. The workflow
uses read-only repository permissions.

| Job | Build and test coverage |
| --- | --- |
| Ubuntu 24.04 | Standard Linux build, regression suite and Cppcheck |
| Debian 12 | Portable archive, ELF dependency check and regression suite against the extracted executable |
| Fedora 43 | Standard Linux build with Fedora's codec packages and the regression suite |
| Windows x64 | Native MSYS2 UCRT64 build and the regression suite |
| Quality | Codespell, ShellCheck and actionlint |

Each platform downloads the fixtures from the pinned GitHub revision and
verifies their SHA-256 checksums before testing. ExifTool provides
independent metadata checks in the Ubuntu job.
The Windows job tests the executable with MSYS2 libraries. For the portable
ZIP smoke test, use the Wine command above.
[Workflow configuration](https://github.com/BR1py/raw2dng/blob/main/.github/workflows/ci.yml)

## Metadata library and verification

The builds compile Exiv2 0.28.9 as a static library with XMP enabled.
The scripts cache the source archive under their respective dependency
directories. Direct CMake builds fetch it by default. For offline CMake
configuration, pass `-DEXIV2_ARCHIVE=/path/to/exiv2-0.28.9.tar.gz`.

ExifTool is optional for testing. Run `exiftool -G1 -a -s -EXIF:all -XMP:all photo.dng`
to inspect the result independently of raw2dng.
