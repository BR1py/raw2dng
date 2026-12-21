# Adobe DNG SDK in raw2dng

> This product includes DNG technology under license by Adobe.

raw2dng includes Adobe DNG SDK 1.7.1 build 2724. The upstream
[Adobe archive](https://download.adobe.com/pub/adobe/dng/dng_sdk_1_7_1_2724_20260908.zip)
has SHA-256 digest
`740fbe95c69e09e9cd17654a5e4fef2d7021254b06fd2b8c5557b79a1496b50c`.

- [source/](source/) contains 159 SDK files. Ten have local changes
  for JPEG proxy quality, chroma sampling, raw crop coordinates, JPEG XL builds
  with SDK XMP disabled, MinGW pthread support and portable floating-point checks.
- [LOCAL_CHANGES.patch](LOCAL_CHANGES.patch) records the differences.
  [SOURCE_MANIFEST.json](SOURCE_MANIFEST.json) lists SHA-256 hashes for
  the upstream and included versions of each SDK source file.
- [libjxl/](libjxl/) contains the matching JPEG XL source and dependencies
  from the archive's `libjxl/libjxl/` directory.
- [LICENSE.txt](LICENSE.txt) contains the original SDK agreement.
  Preserve the notices in individual files.

The import omits Adobe's SDK documentation, sample photos, XMP toolkit
and bundled libjpeg. raw2dng uses Exiv2 for metadata and an external
JPEG library.

To reproduce the local changes, start in this directory and point
`upstream` to a **freshly extracted** SDK. The patch modifies that copy.
The final comparison should print nothing.

```sh
upstream=/path/to/dng_sdk_1_7_1/dng_sdk
patch -d "$upstream" -p1 < LOCAL_CHANGES.patch
diff -qr source "$upstream/source"
```
