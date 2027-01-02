#!/usr/bin/env python3
"""Compare correction metadata for the samples in lens-correction-samples.md."""

import argparse
from bisect import bisect_right
import json
from math import hypot
from pathlib import Path
import struct
import subprocess
import xml.etree.ElementTree as ET


def exiftool(path, *args):
    return subprocess.check_output(['exiftool', '-q', '-q', *args, str(path)])


def polyn(coefficients, x):
    value = 0
    for coefficient in reversed(coefficients):
        value = value * x + coefficient
    return value


def geometry(path):
    tags = json.loads(exiftool(path, '-j', '-n', '-ActiveArea', '-DefaultCropOrigin', '-DefaultCropSize'))[0]
    top, left, bottom, right = map(float, tags['ActiveArea'].split())
    x, y = map(float, tags['DefaultCropOrigin'].split())
    width, height = map(float, tags['DefaultCropSize'].split())
    return (left, top, right, bottom), (left+x, top+y, width, height)


def opcodes(path):
    operations = {}
    for stage in (2, 3):
        data = exiftool(path, '-b', f'-OpcodeList{stage}')
        if not data:
            continue
        count, = struct.unpack_from('>I', data)
        offset = 4
        for _ in range(count):
            opcode, _, _, size = struct.unpack_from('>4I', data, offset)
            offset += 16
            if opcode == 1:
                planes, = struct.unpack_from('>I', data, offset)
                values = struct.unpack_from(f'>{planes * 6 + 2}d', data, offset+4)
                # The samples all use radial-only warps.
                assert all(values[p*6+4:p*6+6] == (0, 0) for p in range(planes))
                operations[opcode] = (values[-2:], tuple(values[p*6:p*6+4] for p in range(planes)))
            elif opcode == 3:
                values = struct.unpack_from('>7d', data, offset)
                operations[opcode] = (values[-2:], (1, *values[:5]))
            offset += size
        assert offset == len(data)
    return operations


def radius_model(bounds, centre):
    left, top, right, bottom = bounds
    x = left + centre[0] * (right-left)
    y = top + centre[1] * (bottom-top)
    radius = hypot(max(x-left, right-x), max(y-top, bottom-y))
    return x, y, radius


def warp(model, coefficients, point):
    x, y, radius = model
    dx, dy = point[0]-x, point[1]-y
    scale = polyn(coefficients, (dx*dx + dy*dy) / radius**2)
    return x+dx*scale, y+dy*scale


def gain(model, coefficients, point):
    x, y, radius = model
    return polyn(coefficients, ((point[0]-x)**2 + (point[1]-y)**2) / radius**2)


def adobe_canon(path, crop):
    packet = ET.fromstring(exiftool(path, '-b', '-XMP'))
    settings = json.loads(exiftool(path, '-j', '-CameraProfilesProfileName'))[0]
    assert settings['CameraProfilesProfileName'] == 'Camera Settings', path
    perspective = packet.find('.//{*}PerspectiveModel')[0]
    attrs = {key.split('}')[-1]: float(value) for key, value in perspective.attrib.items()}
    values = perspective.findall('.//{*}VignetteModelPiecewiseParam/{*}Seq/{*}li')
    knots, kept = zip(*(map(float, item.text.split(',')) for item in values))
    profile = next(element for element in packet.iter()
                   if any(key.endswith('}SensorFormatFactor') for key in element.attrib))
    model_values = {key.split('}')[-1]: value for key, value in profile.attrib.items()}
    x, y, width, height = crop
    radius = hypot(width, height) * float(model_values['FocalLength']) * float(model_values['SensorFormatFactor']) / 43.2666
    model = (x + attrs['ImageXCenter'] * width, y + attrs['ImageYCenter'] * height, radius)
    scale = attrs['ScaleFactor']
    coefficients = (scale, *(scale * attrs[f'RadialDistortParam{i}'] for i in range(1, 4)))

    def vignette(point):
        r = hypot(point[0]-model[0], point[1]-model[1]) / model[2]
        i = min(max(bisect_right(knots, r), 1), len(knots)-1)
        t = min(1, (r-knots[i-1]) / (knots[i]-knots[i-1]))
        return 1 / (kept[i-1] + t*(kept[i]-kept[i-1]))

    return model, coefficients, vignette


def compare(name, actual, reference):
    actual_bounds, _ = geometry(actual)
    reference_bounds, crop = geometry(reference)
    actual_ops, reference_ops = opcodes(actual), opcodes(reference)
    assert 1 in actual_ops and 1 in reference_ops
    assert (3 in actual_ops) == (name != 'Panasonic-G9')
    actual_warp = radius_model(actual_bounds, actual_ops[1][0])
    reference_warp = radius_model(reference_bounds, reference_ops[1][0])
    canon = name.startswith('canon')
    reference_gain = None
    if canon:
        canon_model, canon_coeffs, reference_gain = adobe_canon(reference, crop)
    elif 3 in reference_ops:
        gain_model = radius_model(reference_bounds, reference_ops[3][0])
        reference_gain = lambda point: gain(gain_model, reference_ops[3][1], point)
    x, y, w, h = crop
    warp_error = ca_error = gain_error = 0
    for row in range(41):
        for col in range(41):
            point = (x+w*col/40, y+h*row/40)
            actual_rgb = [warp(actual_warp, params, point) for params in actual_ops[1][1]]
            reference_point = warp(canon_model, canon_coeffs, point) if canon else point
            reference_rgb = [warp(reference_warp, params, reference_point) for params in reference_ops[1][1]]
            expected_green = reference_rgb[1]
            warp_error = max(warp_error, hypot(*(a-b for a, b in zip(actual_rgb[1], expected_green))))
            for plane in (0, 2):
                ca_error = max(ca_error, hypot(*(a-g-b+h for a, g, b, h in zip(
                    actual_rgb[plane], actual_rgb[1], reference_rgb[plane], reference_rgb[1]))))
            if reference_gain:
                actual_gain = gain(radius_model(actual_bounds, actual_ops[3][0]), actual_ops[3][1], point)
                gain_error = max(gain_error, abs(actual_gain / reference_gain(point) - 1))
    summary = f'{name}: distortion {warp_error:.3f} px, lateral CA {ca_error:.3f} px'
    print(summary + (f', vignetting {gain_error:.2%}' if reference_gain else ''))
    # Adobe's RF45mm fit has a different radial scale and framing from the CTMD fit.
    warp_limit = 3 if name == 'canon-r6iii-editorial' else 0.25
    assert warp_error < warp_limit and ca_error < 0.1 and gain_error < 0.02, summary


def check_nikon_modes(raw2dng_dir, adobe_dir):
    optional = 'nikon_zf.dng'
    adobe_optional = adobe_dir / optional
    assert set(opcodes(raw2dng_dir / optional)) == {1, 3}, optional
    assert set(opcodes(adobe_optional)) == {1}, optional
    tags = json.loads(exiftool(adobe_optional, '-j', '-CameraProfilesProfileName'))[0]
    assert tags['CameraProfilesProfileName'] == 'Camera Settings', optional

    disabled = 'nikon_d780.dng'
    for folder in (raw2dng_dir, adobe_dir):
        path = folder / disabled
        assert not any(exiftool(path, '-b', f'-OpcodeList{stage}') for stage in (1, 2, 3)), path
        tags = json.loads(exiftool(path, '-j', '-CameraProfilesProfileName'))[0]
        assert 'CameraProfilesProfileName' not in tags, path
    print('Nikon Zf optional correction and D780 Auto Distortion Control Off checks passed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('raw2dng_dir', type=Path)
    parser.add_argument('adobe_dir', type=Path)
    parser.add_argument('--check-nikon-modes', action='store_true', help='also check the Nikon Zf and D780 fixtures')
    args = parser.parse_args()
    for fixture in ('canon-r5ii-editorial', 'canon-r6iii-editorial', 'Nikon-Z6III', 'Panasonic-G9'):
        compare(fixture, args.raw2dng_dir / (fixture+'.dng'), args.adobe_dir / (fixture+'.dng'))
    if args.check_nikon_modes:
        check_nikon_modes(args.raw2dng_dir, args.adobe_dir)
