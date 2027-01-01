#!/usr/bin/env python3
"""Smoke-test the standalone profile index with a manually organized directory."""

import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory


def write_dcp(path, name):
    model = b"Nikon D600\0"
    profile = name.encode() + b"\0"
    path.write_bytes(
        struct.pack("<4sIH", b"IIRC", 8, 2)
        + struct.pack("<HHII", 50708, 2, len(model), 38)
        + struct.pack("<HHII", 50936, 1, len(profile), 38 + len(model))
        + struct.pack("<I", 0)
        + model
        + profile
    )


builder = Path(__file__).resolve().parents[1] / "scripts/build_profile_index.py"
with TemporaryDirectory() as directory:
    root = Path(directory)
    profiles = root / "manual profiles"
    profiles.mkdir()
    write_dcp(profiles / "standard.dcp", "Camera Standard")
    write_dcp(profiles / "revision.dcp", "Camera Standard v2")
    write_dcp(profiles / "style.dcp", "Camera Cinelike V2")
    (profiles / "lens.LCP").write_text(
        """<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"
          xmlns:stCamera="http://ns.adobe.com/photoshop/1.0/camera-profile">
          <rdf:li rdf:parseType="Resource">
            <stCamera:ProfileName>Test lens</stCamera:ProfileName>
            <stCamera:Make>Nikon</stCamera:Make>
            <stCamera:Lens>50 mm</stCamera:Lens>
            <stCamera:CameraRawProfile>True</stCamera:CameraRawProfile>
            <stCamera:PerspectiveModel><stCamera:Version>2</stCamera:Version></stCamera:PerspectiveModel>
          </rdf:li></rdf:RDF>""",
        encoding="utf-8",
    )
    index = root / "index.json"
    for mode in ("--relative-paths", "--absolute-paths"):
        subprocess.run([sys.executable, builder, profiles, "-o", index, mode], check=True)
        data = json.loads(index.read_text(encoding="utf-8"))
        cameras = {entry["name"]: entry for entry in data["cameras"]}
        assert len(cameras) == 3
        assert cameras["Camera Standard v2"]["version"] == 2
        assert "version" not in cameras["Camera Cinelike V2"]
        lens, = data["lenses"]
        assert "version" not in lens
        assert lens["matches"] == [{"make": "Nikon", "model": "", "lens": "50 mm", "raw": True}]
        for record in [*cameras.values(), lens]:
            path = Path(record["path"])
            assert path.is_absolute() == (mode == "--absolute-paths")
            assert (index.parent / path).is_file()

    extras = root / "extra profiles"
    extras.mkdir()
    write_dcp(extras / "another.dcp", "Camera Standard")
    (extras / "another.lcp").write_bytes((profiles / "lens.LCP").read_bytes())
    append = [sys.executable, builder, extras, "-o", index, "--append"]
    subprocess.run(append, check=True)
    merged = json.loads(index.read_text(encoding="utf-8"))
    assert merged["cameras"][:-1] == data["cameras"]
    assert merged["lenses"][:-1] == data["lenses"]
    assert merged["cameras"][-1]["path"] == "extra profiles/another.dcp"
    assert merged["lenses"][-1]["path"] == "extra profiles/another.lcp"

    subprocess.run([*append, "--absolute-paths"], check=True)
    assert json.loads(index.read_text(encoding="utf-8")) == merged

    lock = index.with_name(index.name + ".lock")
    lock.mkdir()
    result = subprocess.run(append, capture_output=True, text=True)
    assert result.returncode == 1 and "profile index is locked" in result.stderr
    assert json.loads(index.read_text(encoding="utf-8")) == merged
    lock.rmdir()

    index.write_text('{"schema": 2}', encoding="utf-8")
    result = subprocess.run(append, capture_output=True, text=True)
    assert result.returncode == 1 and "unsupported profile index schema" in result.stderr
    assert index.read_text(encoding="utf-8") == '{"schema": 2}'

    index.unlink()
    result = subprocess.run(append, capture_output=True, text=True)
    assert result.returncode == 1 and not index.exists()
