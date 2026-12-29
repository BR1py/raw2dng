# Licensing and attribution

> This product includes DNG technology under license by Adobe.

raw2dng's own code is licensed under GPL-2.0-or-later. See [COPYING](COPYING).
Third-party components retain their own terms.

## Metadata tools

Exiv2 is statically linked for EXIF, GPS, MakerNotes and XMP access. Its
license is GPL-2.0-or-later, with component-specific notices in its source.
[Exiv2 license](https://github.com/Exiv2/exiv2/blob/v0.28.9/LICENSE.txt)

ExifTool is an optional test dependency. Its upstream license offers
the Perl Artistic License or the GPL. [ExifTool license](https://github.com/ExifTool/exiftool/blob/master/README)

## DNG and LibRaw

Adobe publishes the DNG Specification patent license.
[Adobe DNG licensing](https://helpx.adobe.com/camera-raw/desktop/dng-and-file-formats/digital-negative.html#dng-specification-patent-license)

libdngio uses GPL-3.0-or-later. Builds linked with libdngio use
GPL-3.0-or-later for the combined program.
[libdngio license](https://github.com/BR1py/libdngio/blob/v1.1.1/LICENSE)

The converter builds LibRaw at the revision supported by libdngio.
LibRaw offers LGPL 2.1 or CDDL 1.0 and lists additional component notices.
[LibRaw copyright and licensing](https://github.com/LibRaw/LibRaw/blob/c000f42d1fb1bd13d67481f2d79839593e94a4b2/COPYRIGHT)

## JPEG XL and other dependencies

The included JPEG XL tree carries its own license files.

- [JPEG XL](external/libjxl/LICENSE)
- [Highway](external/libjxl/third_party/highway/LICENSE)
  and [Highway BSD terms](external/libjxl/third_party/highway/LICENSE-BSD3)
- [skcms](external/libjxl/third_party/skcms/LICENSE)
- [Brotli](external/libjxl/third_party/brotli/LICENSE)

For binary releases, check the actual libraries and tools you distribute,
including system replacements for bundled sources. Include the relevant
license texts, notices and any required source materials. The Windows ZIP includes third-party notices and the pinned
[UCRT64 package list](scripts/ucrt64.sha256).
