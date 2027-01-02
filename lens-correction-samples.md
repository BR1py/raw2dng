# RAW samples with embedded lens corrections

These original RAW files exercise camera-supplied optical corrections. The [raw.pixls.us catalog snapshot](https://github.com/pch/rawmakase-dataset/blob/2b2f830e69ad684d0e377c6a15f445bd6895f105/index/repository-2026-10-26.json) lists the samples in the table as CC0.

| Sample | Embedded correction | Reference |
| --- | --- | --- |
| [Canon EOS R5 Mark II C-RAW, RF135mm F1.8 L IS USM](https://raw.pixls.us/getfile.php/7882/nice/Canon%20-%20EOS%20R5%20Mark%20II%20-%20CRAW%20%283%3A2%29.CR3) | CR3 timed metadata (`CTMD`), record 14. Contains distortion, lateral chromatic aberration and vignetting tables. | [RAWmakase Canon comparison](https://github.com/pch/rawmakase/blob/main/docs/lens-corrections.md#canon) |
| [Canon EOS R6 Mark III C-RAW, RF50mm F1.4 L VCM](https://raw.pixls.us/getfile.php/8962/nice/Canon%20-%20EOS%20R6%20Mark%20III%20-%20CRAW%20%283%3A2%29.CR3) | Same record format as the R5 Mark II, with data from a different lens. | [RAWmakase Canon comparison](https://github.com/pch/rawmakase/blob/main/docs/lens-corrections.md#canon) |
| [Nikon Z6 III, NIKKOR Z 24–200mm f/4–6.3 VR](https://github.com/tellodaniel/revelraw-sample-raw-files/releases/download/v1/Nikon-Z6III.NEF) | Nikon Z stores distortion, vignetting, lateral chromatic aberration and optical centre in RAW SubIFD tag `0xC7D5`. This original is raw.pixls.us sample 7819. | [Mirror provenance](https://github.com/tellodaniel/revelraw-sample-raw-files) · [RAWmakase Nikon comparison](https://github.com/pch/rawmakase/blob/main/docs/lens-corrections.md#nikon) |
| [Panasonic Lumix DC-G9, 4:3 RW2](https://github.com/tellodaniel/revelraw-sample-raw-files/releases/download/v1/Panasonic-G9.RW2) | The RW2 format uses IFD0 tags `0x0119` for distortion and `0x011B` for lateral chromatic aberration. The mirror identifies this file as raw.pixls.us sample 3219. | [Mirror provenance](https://github.com/tellodaniel/revelraw-sample-raw-files) · [RAWmakase Panasonic comparison](https://github.com/pch/rawmakase/blob/main/docs/lens-corrections.md#olympus-om-system-and-panasonic) |

RAWmakase's Adobe DNG Converter 18.7 comparisons give different reference outputs for these formats. Panasonic distortion and lateral chromatic aberration use `WarpRectilinear`. Nikon mode 3 uses `WarpRectilinear` and `FixVignetteRadial`. Canon and optional Nikon mode 1 put distortion and vignetting in a Camera Settings XMP profile and lateral chromatic aberration in `WarpRectilinear`. Compare the numerical correction and active crop when validating the raw2dng DNG output. [RAWmakase comparisons](https://github.com/pch/rawmakase/blob/main/docs/lens-corrections.md)

## Local checks

- **Nikon Z6 III.** The mirror SHA-256 matched. ExifTool 13.50 reported `DistortionCorrection=3`, `RadialDistortionCoefficient1=0.02234363556` and `VignetteCoefficient1=0.8488988876`.
- **Panasonic DC-G9.** The mirror SHA-256 matched. ExifTool 13.50 reported `DistortionCorrection=1` and `DistortionParam04=-0.009246826171875`. The raw IFD contains `0x011B`.
- **Canon EOS R5 Mark II with RF400mm F2.8 L IS USM.** The archive downloads timed out, so I checked a separate editorial sample locally. Its `CTMD` record 14 contains 18 points in each correction table. The on-disk distortion values range from 16352 to 16501, and the vignetting values range from 1981 to 8191. Both lateral chromatic aberration tables vary across the frame. ExifTool reports `DistortionCorrectionSetting=Off` for the same file. [Photography Blog review](https://www.photographyblog.com/reviews/canon_eos_r5_mark_ii_review) · [Original CR3](https://img.photographyblog.com/reviews/canon_eos_r5_mark_ii/sample_images/canon_eos_r5_mark_ii_01.cr3)
- **Canon EOS R6 Mark III with RF45mm F1.2 STM.** This editorial sample has 23 points in each correction table. Its distortion, vignetting and lateral chromatic aberration tables use separate radius arrays. [Photography Blog review](https://www.photographyblog.com/reviews/canon_eos_r6_mark_iii_review) · [Original CR3](https://img.photographyblog.com/reviews/canon_eos_r6_mark_iii/sample_images/canon_eos_r6_mark_iii_01.cr3)

## Comparison with Adobe DNG Converter 18.3

Both converters processed the same four locally verified RAW files. The table shows the largest difference on a 41 × 41 grid over Adobe's default crop. Distortion compares the green-plane source position. Lateral chromatic aberration compares red and blue displacement relative to green. Vignetting compares the relative difference in gain.

| Fixture stem | Distortion | Lateral chromatic aberration | Vignetting gain |
| --- | ---: | ---: | ---: |
| `canon-r5ii-editorial` | 0.120 px | 0.005 px | 0.77% |
| `canon-r6iii-editorial` | 2.574 px | 0.048 px | 1.52% |
| `Nikon-Z6III` | 0.067 px | 0.017 px | 0.21% |
| `Panasonic-G9` | 0.001 px | 0.007 px | — |

Adobe wrote Canon distortion and vignetting to its Camera Settings XMP and lateral chromatic aberration to OpcodeList3. For Nikon, it wrote vignetting to OpcodeList2 and the warp to OpcodeList3. Both converters wrote only a warp for Panasonic. raw2dng uses OpcodeList3 for the corrections it writes. The comparison evaluates the metadata at the same sensor positions. Adobe's default crop is slightly smaller on all four files, and rendered images can differ with the reader's crop and profile settings.

To reproduce the comparison, convert the four originals with both tools and give the DNG files the fixture stems listed above. Run the following from the raw2dng directory with ExifTool installed.

```sh
python3 tests/compare-lens-corrections.py /path/to/raw2dng-output /path/to/adobe-output
```

## External Adobe lens profile

The Nikon D5600 sample `2018-01-20_01-14_0792.NEF` was shot at 29 mm with a Sigma 17–50mm F2.8 EX DC OS HSM. Its local SHA-256 matched the catalog. Adobe DNG Converter 18.3 was tested with the Nikon-mount `NIKON CORPORATION (SIGMA 17-50mm F2.8 EX DC OS HSM) - RAW.lcp` installed. [Original NEF, raw.pixls.us sample 2260](https://raw.pixls.us/getfile.php/2260/nice/Nikon%20-%20D5600%20-%2014bit%2014bit%20compressed%20%28Lossy%20%28type%202%29%29%20%283%3A2%29.NEF) · [Adobe lens profile documentation](https://helpx.adobe.com/x-productkb/multi/lens-profile-support.html)

| Conversion | Lens correction in the DNG |
| --- | --- |
| Adobe, no sidecar | No lens profile reference or correction opcodes. |
| Adobe, sidecar enabling automatic lens profiles | Adobe selected and opened the Sigma `.lcp` without a profile name in the sidecar. It wrote the external profile reference and digest. |
| Adobe, sidecar requesting the installed LCP | Adobe opened the `.lcp` and recorded the profile name, filename, digest, and distortion and vignetting amounts of 100. It reported `LensProfileIsEmbedded=False` and wrote no correction opcodes. |
| Adobe, same sidecar with the LCP directory unavailable | The DNG retained the requested filename and had no lens profile digest or correction opcodes. |
| raw2dng, automatic match through a SQLite index | The same profile name and filename, with `LensProfileEnable=1` and `LensProfileSetup=Custom`. No profile digest or correction opcodes. |
| Adobe, opening the raw2dng DNG | Adobe opened the same `.lcp` from the reference alone and wrote the same profile digest as in its conversion from NEF. |

Adobe's direct conversions of the NEF have the same `NewRawImageDigest`. Automatic and explicit profile selection produced byte-identical embedded JPEG previews. With the same explicit sidecar, making the profile unavailable changed the decoded 1024 × 683 JPEG preview by a mean absolute difference of 14.46 on an 8-bit channel scale. Adobe resolved the same external profile in all three profile-enabled paths that could access it. A full-size rendering comparison through Lightroom or Camera Raw was outside this test.

For automatic selection in Adobe DNG Converter, save the following as `2018-01-20_01-14_0792.xmp` beside the NEF and convert with the matching `.lcp` installed.

```xml
<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"
         xmlns:crs="http://ns.adobe.com/camera-raw-settings/1.0/">
  <rdf:Description rdf:about="" crs:HasSettings="True"
                   crs:LensProfileEnable="1" crs:LensProfileSetup="Auto"/>
</rdf:RDF>
```

## Optional and disabled corrections

| Original RAW | Source setting | raw2dng default | Adobe DNG Converter 18.3 default |
| --- | --- | --- | --- |
| [Nikon Zf with Tamron 35–150mm f/2–2.8](https://img.photographyblog.com/reviews/nikon_zf/sample_images/nikon_zf_01.nef) | Optional correction, mode 1 | Warp and vignetting opcodes | Camera Settings profile for distortion and vignetting, plus a lateral chromatic aberration warp |
| [Nikon D780 with 35mm f/1.4G](https://img.photographyblog.com/reviews/nikon_d780/sample_images/nikon_d780_01.nef) | Auto Distortion Control Off, mode 2, with nonzero distortion coefficients | No lens correction opcodes | No lens correction opcodes or Camera Settings profile |
| Canon EOS R5 Mark II and EOS R6 Mark III editorial CR3s | Distortion setting Off and On, respectively, with correction tables in both originals | Warp and vignetting opcodes for both | Camera Settings profile for distortion and vignetting, plus a lateral chromatic aberration warp |

`-lp none` suppressed the opcodes on the optional Nikon sample and both Canon samples. To include the Nikon mode checks in the comparison command, convert the two NEFs with both converters, add `nikon_zf.dng` and `nikon_d780.dng` to both output directories, and pass `--check-nikon-modes`.

## Camera calibration profiles

On six camera bodies, automatic selection with one Adobe Standard DCP per camera embedded the same profile data as Adobe DNG Converter 18.3. The 12 matching fields per camera covered the profile name, illuminants, color and forward matrices, tone curve, and available lookup-table and profile rendering fields. Explicit `-cp` conversions also matched their selected source DCPs across those fields.

| Camera | Explicit `-cp` profile |
| --- | --- |
| Nikon D5600 | Camera Standard |
| Panasonic DC-G9 | Camera Standard |
| Canon EOS R5 Mark II | Camera Standard |
| Sony ILCE-7RM5 | Camera ST |
| Fujifilm X-Pro2 | Adobe Standard |
| Olympus E-M1 Mark II | Camera Natural |

Automatic selection considers only Adobe Standard profiles for the camera.
If several Adobe Standard entries match, raw2dng lists them and asks for an
explicit choice. Use `-cp` to choose a profile by filename without its
extension or by file path. [Profile selection and conflicts](README.md#resolve-profile-conflicts)

Adobe's DNGs embedded Adobe Standard as the primary profile and separately
named a camera-matching profile in their develop settings. The comparison
covered the primary embedded profile. Rendering with Adobe's develop settings
was outside its scope. The Fujifilm test used the same DCP for both selections.
The comparison included an Olympus E-M1 Mark II.

## Leica Q3 camera DNG

The 14-bit Leica Q3 sample contains `FixBadPixelsConstant` in OpcodeList1 and a three-plane `WarpRectilinear` in OpcodeList3. raw2dng applies the bad-pixel repair to the stored Bayer samples, demosaics the active area, and applies the warp to the camera RGB pixels. Lossless and lossy-linear conversions produced LinearRaw DNGs with the original 9520 × 6336 default crop and without opcode lists that would apply the corrections again. An identity-warp control confirmed that the original warp changes the output pixels. [Original Q3 DNG](https://img.photographyblog.com/reviews/leica_q3/sample_images/leica_q3_01.dng)

Adobe DNG 1.7.1 specifies MSB-first packing for uncompressed integer samples with a non-byte-aligned depth. The integer samples retain their stored values when unpacked. Stage 1 runs on those values. The default saturation value for 10-bit samples is 1023 when `WhiteLevel` is absent, and the declared white and black levels determine the later normalization. [Adobe DNG specification, pages 20, 29, 99 and 105](https://helpx.adobe.com/content/dam/help/en/camera-raw/digital-negative/jcr_content/root/content/flex/items/position/position-par/download_section_733958301/download-1/DNG_Spec_1_7_1_0.pdf)
