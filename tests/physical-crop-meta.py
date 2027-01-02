#!/usr/bin/env python3
"""Check physical crops with a Leica Q3 DNG and an optional Sony 16:9 ARW."""

import argparse
import json
from mmap import ACCESS_READ, mmap
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory


def tags(path, *names):
    args = ['exiftool', '-q', '-q', '-j', '-n', *('-' + name for name in names), path]
    return json.loads(subprocess.check_output(args))[0]


def matches_crop(reference, cropped, x, y, width, height):
    fields = ('ImageWidth', 'ImageHeight', 'SamplesPerPixel', 'StripOffsets')
    source = tags(reference, *fields)
    target = tags(cropped, *fields, 'DefaultCropOrigin', 'DefaultCropSize', 'OpcodeList3',
                  'DefaultUserCrop', 'DigitalZoomRatio')
    assert (target['ImageWidth'], target['ImageHeight']) == (width, height), target
    assert target['DefaultCropOrigin'] == '0 0' and target['DefaultCropSize'] == f'{width} {height}', target
    assert not {'OpcodeList3', 'DefaultUserCrop', 'DigitalZoomRatio'} & target.keys(), target
    assert source['SamplesPerPixel'] == target['SamplesPerPixel'] == 3
    with reference.open('rb') as src, cropped.open('rb') as dst:
        with mmap(src.fileno(), 0, access=ACCESS_READ) as a, mmap(dst.fileno(), 0, access=ACCESS_READ) as b:
            for row in range(height):
                pos = source['StripOffsets'] + ((y + row) * source['ImageWidth'] + x) * 6
                output = target['StripOffsets'] + row * width * 6
                assert a[pos:pos + width*6] == b[output:output + width*6], row


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('raw2dng', type=Path)
    parser.add_argument('leica_q3_dng', type=Path)
    parser.add_argument('--sony-arw', type=Path, help='sanitized TEST16x9.ARW')
    args = parser.parse_args()
    original = args.leica_q3_dng.resolve()
    warp = subprocess.check_output(['exiftool', '-q', '-q', '-b', '-OpcodeList3', original])
    assert warp[:8] == b'\x00\x00\x00\x01\x00\x00\x00\x01', 'Expected one WarpRectilinear opcode'
    with TemporaryDirectory() as directory:
        root = Path(directory)
        user, zoom = root / 'user.dng', root / 'zoom.dng'
        for path, crop in ((user, '0.22 0.22 0.78 0.78'), (zoom, '0 0 1 1')):
            subprocess.run(['exiftool', '-q', '-q', '-o', path, '-ExifIFD:DigitalZoomRatio=2',
                            f'-SubIFD:DefaultUserCrop={crop}', original], check=True)
        cmd = [args.raw2dng.resolve(), '--preview-size', '0', '-c', 'uncompressed']
        subprocess.run([*cmd, '-o', root/'full', user], check=True)
        subprocess.run([*cmd, '-o', root/'cropped', '--physical-crop-meta', user, zoom], check=True)
        reference = root/'full'/'user.dng'
        crop_tags = tags(reference, 'DefaultCropOrigin', 'DefaultCropSize')
        x, y = map(int, crop_tags['DefaultCropOrigin'].split())
        w, h = map(int, crop_tags['DefaultCropSize'].split())
        left, top = round(w * .22), round(h * .22)
        matches_crop(reference, root/'cropped'/user.name, x + left, y + top,
                     round(w * .78) - left, round(h * .78) - top)
        matches_crop(reference, root/'cropped'/zoom.name, x + (w - w//2)//2, y + (h - h//2)//2, w//2, h//2)
        print('Leica Q3 metadata crops match the corresponding corrected pixels exactly.')

        subprocess.run([*cmd, '-o', root/'skipped', '--physical-crop-meta', '--skip-lens-corrections',
                        zoom], check=True)
        lens_tags = ('OpcodeList1', 'OpcodeList2', 'OpcodeList3', 'LensProfileName', 'LensProfileFilename')
        skipped = tags(root/'skipped'/zoom.name, 'PhotometricInterpretation', 'DefaultCropSize', *lens_tags)
        assert skipped['PhotometricInterpretation'] == 32803, skipped
        assert skipped['DefaultCropSize'] == f'{w//2} {h//2}', skipped
        assert not set(lens_tags) & skipped.keys(), skipped

        if args.sony_arw:
            sony = args.sony_arw.resolve()
            for name, mode, photometric in (('sony-corrected', [], 34892),
                                            ('sony-skipped', ['--skip-lens-corrections'], 32803)):
                subprocess.run([*cmd, '-o', root/name, '--physical-crop-meta', *mode, sony], check=True)
                cropped = tags(root/name/sony.with_suffix('.dng').name, 'PhotometricInterpretation',
                               'DefaultCropSize', *lens_tags)
                assert cropped['PhotometricInterpretation'] == photometric, cropped
                assert cropped['DefaultCropSize'] == '9504 5344', cropped
                assert not set(lens_tags) & cropped.keys(), cropped
            print('Sony 16:9 crops preserve the requested framing in both modes.')
