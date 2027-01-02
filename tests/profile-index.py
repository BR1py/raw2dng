#!/usr/bin/env python3
"""Smoke-test the standalone profile index with a manually organized directory."""

from contextlib import closing
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory


def write_dcp(path, name, camera="Nikon D600"):
    model = camera.encode() + b"\0"
    profile = name.encode() + b"\0"
    path.write_bytes(
        struct.pack("<4sIH", b"IIRC", 8, 2)
        + struct.pack("<HHII", 50708, 2, len(model), 38)
        + struct.pack("<HHII", 50936, 1, len(profile), 38 + len(model))
        + struct.pack("<I", 0)
        + model
        + profile
    )


def write_template(path):
    fields = [
        (271, 2, 18, b"NIKON CORPORATION\0"),
        (272, 2, 10, b"NIKON Z70\0"),
        (50706, 1, 4, b"\x01\x04\x00\x00"),
        (50708, 2, 11, b"Nikon Z 70\0"),
        (50721, 10, 9, struct.pack("<18i", 1, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1)),
        (50936, 1, 15, b"Adobe Standard\0"),
    ]
    payload_start = 8 + 2 + len(fields) * 12 + 4
    directory, payload = bytearray(), bytearray()
    for tag, kind, count, value in fields:
        entry = value if len(value) <= 4 else struct.pack("<I", payload_start + len(payload))
        directory += struct.pack("<HHI4s", tag, kind, count, entry)
        if len(value) > 4:
            payload += value + b"\0" * (len(value) % 2)
    path.write_bytes(struct.pack("<4sIH", b"II*\0", 8, len(fields)) + directory + bytes(4) + payload)


def read_index(path):
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        profiles = db.execute("SELECT kind, path, name, version FROM profiles ORDER BY id").fetchall()
        lenses = db.execute("SELECT raw, lens, make, model FROM lens_matches ORDER BY profile").fetchall()
        return profiles, lenses


def adobe_standards(path):
    with closing(sqlite3.connect(path)) as db:
        return db.execute("SELECT name FROM profiles WHERE is_adobe_standard=1 ORDER BY name").fetchall()


builder = Path(__file__).resolve().parents[1] / "helpers/build_profile_index.py"
with TemporaryDirectory() as directory:
    root = Path(directory)
    profiles = root / "manual profiles"
    profiles.mkdir()
    write_dcp(profiles / "adobe.dcp", "Adobe Standard")
    write_dcp(profiles / "Adobe Standard.dcp", "Camera Standard")
    write_dcp(profiles / "sony.dcp", "Camera PT", "Sony ILCE-7RM5")
    (profiles / "adobe.dcp.match.json").write_text("ignored", encoding="utf-8")
    templates = profiles / "DNGTemplates"
    templates.mkdir()
    write_template(templates / "Z70.DNG")
    (profiles / "ordinary photo.dng").touch()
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
        assert cameras == {"Adobe Standard": None, "Camera Standard": None, "Camera PT": None, "Z70": None}
        assert adobe_standards(index) == [("Adobe Standard",), ("Z70",)]
        with closing(sqlite3.connect(index)) as db:
            assert db.execute("SELECT camera FROM profiles WHERE name='Z70'").fetchone() == (
                "NIKON CORPORATION NIKON Z70",)
        lens, = [row for row in data if row[0] == "lens"]
        assert lens[2:] == ("Test lens", None)
        assert aliases == [(1, "50 mm", "Nikon", "")]
        for _, stored_path, _, _ in data:
            path = Path(stored_path)
            assert path.is_absolute() == (mode == "--absolute-paths")
            assert (index.parent / path).is_file()

    extras = root / "extra profiles"
    extras.mkdir()
    write_dcp(extras / "another.dcp", "Adobe Standard", "Canon EOS R5")
    (extras / "another.lcp").write_bytes((profiles / "lens.LCP").read_bytes())
    append = [sys.executable, builder, extras, "-o", index, "--append"]
    subprocess.run(append, check=True)
    merged, merged_aliases = read_index(index)
    assert merged[:-2] == data
    assert merged[-2:] == [
        ("camera", "extra profiles/another.dcp", "Adobe Standard", None),
        ("lens", "extra profiles/another.lcp", "Test lens", None),
    ]
    assert merged_aliases == aliases * 2

    subprocess.run([*append, "--absolute-paths"], check=True)
    assert read_index(index) == (merged, merged_aliases)

    for old_version in (1, 2, 3):
        legacy = root / f"legacy-{old_version}.sqlite"
        legacy.write_bytes(index.read_bytes())
        with closing(sqlite3.connect(legacy)) as db, db:
            if old_version < 3:
                db.execute("ALTER TABLE profiles DROP COLUMN is_adobe_standard")
            if old_version >= 2:
                db.execute("CREATE TABLE camera_matches (profile INTEGER REFERENCES profiles(id), tag TEXT)")
            if old_version >= 2:
                db.execute("INSERT INTO camera_matches SELECT id, 'Exif.Sony2.CreativeStyle' "
                           "FROM profiles WHERE name='Camera PT'")
            db.execute(f"PRAGMA user_version={old_version}")
        subprocess.run([sys.executable, builder, extras, "-o", legacy, "--append"], check=True)
        assert adobe_standards(legacy) == [("Adobe Standard",), ("Adobe Standard",), ("Z70",)]
        migrated, migrated_aliases = read_index(legacy)
        assert migrated == merged and migrated_aliases == merged_aliases
        with closing(sqlite3.connect(legacy)) as db:
            assert db.execute("SELECT name FROM sqlite_master WHERE name='camera_matches'").fetchone() is None

    template = templates / "Z70.DNG"
    before = template.read_bytes()
    result = subprocess.run([sys.executable, builder, templates, "-o", template],
                            capture_output=True, text=True)
    assert result.returncode == 1 and template.read_bytes() == before

    lock = index.with_name(index.name + ".lock")
    lock.mkdir()
    result = subprocess.run(append, capture_output=True, text=True)
    assert result.returncode == 1 and "profile index is locked" in result.stderr
    assert read_index(index) == (merged, merged_aliases)
    lock.rmdir()

    with closing(sqlite3.connect(index)) as db:
        db.execute("PRAGMA user_version=5")
    before = index.read_bytes()
    result = subprocess.run(append, capture_output=True, text=True)
    assert result.returncode == 1 and "unsupported SQLite profile index" in result.stderr
    assert index.read_bytes() == before

    index.unlink()
    result = subprocess.run(append, capture_output=True, text=True)
    assert result.returncode == 1 and not index.exists()
