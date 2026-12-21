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

## Adobe DNG

Adobe publishes the [DNG Specification patent license](https://www.adobe.com/support/downloads/dng/dng_sdk.html)
separately from the [DNG SDK License Agreement](external/adobe-dng-sdk/LICENSE.txt).
The SDK agreement covers the included SDK code and its modifications.
The [SDK source record](external/adobe-dng-sdk/README.md) identifies the
version, archive digest and local changes.

Preserve Adobe's copyright and other notices. Review the agreement before
redistributing the SDK or a compiled product, including the separate
provisions for documentation, commercial distribution and trademarks.
The SDK agreement does not grant permission to imply Adobe endorsement.

## LibRaw

The build can link an installed LibRaw or build the pinned fork as a shared
library. The fork's [copyright record](https://github.com/BR1py/LibRaw/blob/68cc79e105be64e80f9a98cb1e5493e5525cc15f/COPYRIGHT)
offers [LGPL 2.1](https://github.com/BR1py/LibRaw/blob/68cc79e105be64e80f9a98cb1e5493e5525cc15f/LICENSE.LGPL)
or [CDDL 1.0](https://github.com/BR1py/LibRaw/blob/68cc79e105be64e80f9a98cb1e5493e5525cc15f/LICENSE.CDDL)
and lists additional component notices. The local build installs these
records under `.tool-deps/prefix/share/licenses/libraw/` by default.

## JPEG XL and other dependencies

The included JPEG XL tree carries its own license files.

- [JPEG XL](external/adobe-dng-sdk/libjxl/LICENSE)
- [Highway](external/adobe-dng-sdk/libjxl/third_party/highway/LICENSE)
  and [Highway BSD terms](external/adobe-dng-sdk/libjxl/third_party/highway/LICENSE-BSD3)
- [skcms](external/adobe-dng-sdk/libjxl/third_party/skcms/LICENSE)
- [Brotli](external/adobe-dng-sdk/libjxl/third_party/brotli/LICENSE)

For binary releases, check the actual libraries and tools you distribute,
including system replacements for bundled sources. Include the relevant
license texts, notices and any required source materials. The Windows ZIP includes third-party notices and the pinned
[UCRT64 package list](scripts/ucrt64.sha256). Review the Adobe SDK terms and
GPL compatibility for the combined binary before redistributing it.
