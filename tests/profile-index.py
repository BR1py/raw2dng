#!/usr/bin/env python3
"""Smoke-test the standalone profile index with a manually organized directory."""

from contextlib import closing
from pathlib import Path
import sqlite3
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


def read_index(path):
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        profiles = db.execute("SELECT kind, path, name, version FROM profiles ORDER BY id").fetchall()
        lenses = db.execute("SELECT raw, lens, make, model FROM lens_matches ORDER BY profile").fetchall()
        return profiles, lenses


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
    index = root / "profiles.sqlite"
    for mode in ("--relative-paths", "--absolute-paths"):
        subprocess.run([sys.executable, builder, profiles, "-o", index, mode], check=True)
        data, aliases = read_index(index)
        cameras = {name: version for kind, _, name, version in data if kind == "camera"}
        assert cameras == {"Camera Standard": None, "Camera Standard v2": 2, "Camera Cinelike V2": None}
        lens, = [row for row in data if row[0] == "lens"]
        assert lens[2:] == ("Test lens", None)
        assert aliases == [(1, "50 mm", "Nikon", "")]
        for _, stored_path, _, _ in data:
            path = Path(stored_path)
            assert path.is_absolute() == (mode == "--absolute-paths")
            assert (index.parent / path).is_file()

    extras = root / "extra profiles"
    extras.mkdir()
    write_dcp(extras / "another.dcp", "Camera Standard")
    (extras / "another.lcp").write_bytes((profiles / "lens.LCP").read_bytes())
    append = [sys.executable, builder, extras, "-o", index, "--append"]
    subprocess.run(append, check=True)
    merged, merged_aliases = read_index(index)
    assert merged[:-2] == data
    assert merged[-2:] == [
        ("camera", "extra profiles/another.dcp", "Camera Standard", None),
        ("lens", "extra profiles/another.lcp", "Test lens", None),
    ]
    assert merged_aliases == aliases * 2

    subprocess.run([*append, "--absolute-paths"], check=True)
    assert read_index(index) == (merged, merged_aliases)

    lock = index.with_name(index.name + ".lock")
    lock.mkdir()
    result = subprocess.run(append, capture_output=True, text=True)
    assert result.returncode == 1 and "profile index is locked" in result.stderr
    assert read_index(index) == (merged, merged_aliases)
    lock.rmdir()

    with closing(sqlite3.connect(index)) as db:
        db.execute("PRAGMA user_version=2")
    before = index.read_bytes()
    result = subprocess.run(append, capture_output=True, text=True)
    assert result.returncode == 1 and "unsupported SQLite profile index" in result.stderr
    assert index.read_bytes() == before

    index.unlink()
    result = subprocess.run(append, capture_output=True, text=True)
    assert result.returncode == 1 and not index.exists()
