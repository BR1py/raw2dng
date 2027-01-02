#!/usr/bin/env python3
"""Index DCP, LCP, and DNG camera template files for raw2dng."""

import argparse
from contextlib import closing
import os
from pathlib import Path
import re
import sqlite3
import struct
from tempfile import NamedTemporaryFile
import xml.etree.ElementTree as ET


LENS_NS = "{http://ns.adobe.com/photoshop/1.0/camera-profile}"
RDF = "{http://www.w3.org/1999/02/22-rdf-syntax-ns#}"
INDEX_NAME = "profiles.sqlite"
TEMPLATE_DIRECTORY = "dngtemplates"
APPLICATION_ID = 0x52325049
SCHEMA_VERSION = 4
STANDARD_COLUMN = "is_adobe_standard INTEGER NOT NULL DEFAULT 0 CHECK (is_adobe_standard IN (0, 1))"
SCHEMA = f"""
CREATE TABLE profiles (
    id INTEGER PRIMARY KEY,
    kind TEXT NOT NULL CHECK (kind IN ('camera', 'lens')),
    path TEXT NOT NULL,
    name TEXT NOT NULL,
    camera TEXT COLLATE NOCASE NOT NULL DEFAULT '',
    version INTEGER,
    {STANDARD_COLUMN}
);
CREATE INDEX camera_match ON profiles(kind, camera);
CREATE INDEX profile_name ON profiles(kind, name);
CREATE UNIQUE INDEX profile_path ON profiles(kind, path);
CREATE TABLE lens_matches (
    profile INTEGER NOT NULL REFERENCES profiles(id),
    raw INTEGER NOT NULL CHECK (raw IN (0, 1)),
    lens TEXT COLLATE NOCASE NOT NULL,
    make TEXT COLLATE NOCASE NOT NULL,
    model TEXT COLLATE NOCASE NOT NULL
);
CREATE INDEX lens_match ON lens_matches(raw, lens, make, model, profile);
"""


def camera_profile(path):
    template = path.suffix.lower() == ".dng"
    formats = (b"II*\0", b"MM\0*") if template else (b"IIRC", b"MMCR")
    label = "DNG template" if template else "DCP"
    with path.open("rb") as file:
        magic = file.read(4)
        if magic not in formats:
            raise ValueError(f"invalid {label} header")
        order = "<" if magic.startswith(b"II") else ">"
        file.seek(struct.unpack(order + "I", file.read(4))[0])
        count = struct.unpack(order + "H", file.read(2))[0]
        fields = {}
        directory = file.read(count * 12)
        if len(directory) != count * 12:
            raise ValueError(f"truncated {label} directory")
        version = matrix = False
        for tag, kind, size, data in struct.iter_unpack(order + "HHI4s", directory):
            if template and tag == 50706:
                version = kind == 1 and size == 4 and data[0] == 1
            if template and tag == 50721 and kind == 10 and size == 9:
                offset, = struct.unpack(order + "I", data)
                matrix = 8 <= offset <= os.fstat(file.fileno()).st_size - 72
            if tag not in ((271, 272, 50708, 50936) if template else (50708, 50936)):
                continue
            if kind not in (1, 2, 7) or not 0 < size <= 65536:
                continue
            if size > 4:
                file.seek(struct.unpack(order + "I", data)[0])
                data = file.read(size)
                if len(data) != size:
                    raise ValueError(f"truncated {label} field")
            fields[tag] = data[:size].rstrip(b"\0").decode("utf-8").strip()
    profile_name = fields.get(50936, "")
    standard = profile_name.lower() == "adobe standard"
    if template:
        make, model = fields.get(271), fields.get(272)
        camera = f"{make} {model}" if make and model else fields.get(50708)
        if not (version and matrix and camera):
            raise ValueError("DNG template requires a camera identity and a three-channel color matrix")
        return {"camera": camera, "name": path.stem, "standard": standard}
    return {"camera": fields.get(50708, ""), "name": profile_name or path.stem, "standard": standard}


def lens_profile(path):
    root = ET.parse(path).getroot()
    matches = set()
    names = set()
    for desc in root.iter():
        if desc.tag not in (RDF + "Description", RDF + "li"):
            continue
        def field(name):
            key = LENS_NS + name
            return (desc.get(key) or desc.findtext(key) or "").strip()

        if field("ProfileName"):
            names.add(field("ProfileName"))
        raw = field("CameraRawProfile").lower() in ("true", "1")
        for lens in (field("Lens"), field("LensPrettyName")):
            if lens:
                matches.add((field("Make"), field("Model"), lens, raw))
    return {
        "name": min(names) if names else path.stem,
        "matches": [
            {"make": make, "model": model, "lens": lens, "raw": raw}
            for make, model, lens, raw in sorted(matches)
        ],
    }


def write_index(profiles, output, absolute_paths=False, append=False):
    profiles = profiles.absolute()
    if not profiles.is_dir():
        raise ValueError(f"profile directory does not exist: {profiles}")
    output = output.absolute()
    if output.suffix.lower() in (".dcp", ".lcp", ".dng"):
        raise ValueError(f"index output would replace a profile: {output}")
    cameras, lenses = [], []
    for path in sorted(profiles.rglob("*")):
        suffix = path.suffix.lower()
        template = suffix == ".dng" and any(
            part.lower() == TEMPLATE_DIRECTORY for part in (profiles.name, *path.relative_to(profiles).parts[:-1])
        )
        if (suffix not in (".dcp", ".lcp") and not template) or not path.is_file():
            continue
        try:
            entry = lens_profile(path) if suffix == ".lcp" else camera_profile(path)
        except (ValueError, struct.error, ET.ParseError) as error:
            raise ValueError(f"cannot index {path}: {error}") from error
        entry["path"] = path.as_posix() if absolute_paths else Path(
            os.path.relpath(path, output.parent)
        ).as_posix()
        (lenses if suffix == ".lcp" else cameras).append(entry)
    if not cameras and not lenses:
        raise ValueError(f"no DCP, LCP, or DNG template files found in {profiles}")

    lock = output.with_name(output.name + ".lock")
    try:
        lock.mkdir()
    except FileExistsError as error:
        raise ValueError(f"profile index is locked: {lock}") from error
    try:
        if append:
            with closing(sqlite3.connect(output.as_uri() + "?mode=rw", uri=True)) as db:
                save_profiles(db, output, cameras, lenses)
        else:
            with NamedTemporaryFile(dir=output.parent, delete=False) as file:
                temporary = Path(file.name)
            try:
                with closing(sqlite3.connect(temporary)) as db:
                    db.executescript(SCHEMA)
                    db.execute(f"PRAGMA application_id={APPLICATION_ID}")
                    db.execute(f"PRAGMA user_version={SCHEMA_VERSION}")
                    save_profiles(db, output, cameras, lenses)
                temporary.replace(output)
            finally:
                temporary.unlink(missing_ok=True)
    finally:
        lock.rmdir()


def save_profiles(db, output, cameras, lenses):
    with db:
        db.execute("BEGIN IMMEDIATE")
        version = db.execute("PRAGMA user_version").fetchone()[0]
        if (db.execute("PRAGMA application_id").fetchone()[0] != APPLICATION_ID
                or version not in (1, 2, 3, SCHEMA_VERSION)):
            raise ValueError(f"unsupported SQLite profile index: {output}")
        if version < 3:
            db.execute(f"ALTER TABLE profiles ADD COLUMN {STANDARD_COLUMN}")
            db.execute("""UPDATE profiles SET is_adobe_standard=1
                          WHERE kind='camera' AND lower(name)='adobe standard' AND lower(substr(path, -4))='.dcp'""")
            for profile, path in db.execute("""SELECT id, path FROM profiles
                                              WHERE kind='camera' AND lower(substr(path, -4))='.dng'"""):
                try:
                    entry = camera_profile(output.parent / path)
                except (OSError, ValueError, struct.error):
                    continue
                if entry["standard"]:
                    db.execute("UPDATE profiles SET is_adobe_standard=1 WHERE id=?", (profile,))
        if version < SCHEMA_VERSION:
            db.execute("DROP TABLE IF EXISTS camera_matches")
            db.execute(f"PRAGMA user_version={SCHEMA_VERSION}")

        def path_key(path):
            return os.path.normcase(os.path.normpath(output.parent / path))

        known_paths = {(kind, path_key(path)): id_
                       for kind, path, id_ in db.execute("SELECT kind, path, id FROM profiles")}
        for kind, additions in (("camera", cameras), ("lens", lenses)):
            for entry in additions:
                key = (kind, path_key(entry["path"]))
                profile = known_paths.get(key)
                if profile is None:
                    profile = db.execute(
                        "INSERT INTO profiles(kind, path, name, camera, is_adobe_standard) VALUES (?, ?, ?, ?, ?)",
                        (kind, entry["path"], entry["name"], entry.get("camera", ""), entry.get("standard", False))
                    ).lastrowid
                    known_paths[key] = profile
                    db.executemany("INSERT INTO lens_matches VALUES (?, ?, ?, ?, ?)", [
                        (profile, match["raw"], match["lens"], match["make"], match["model"])
                        for match in entry.get("matches", [])
                    ])

        aliases = {}
        for profile, *match in db.execute("SELECT profile, raw, lens, make, model FROM lens_matches"):
            aliases.setdefault(profile, []).append(tuple(match))
        records = [(id_, name, (kind, camera, tuple(sorted(aliases.get(id_, [])))))
                   for id_, kind, name, camera in db.execute("SELECT id, kind, name, camera FROM profiles")]
        # A version-like suffix is meaningful when a profile with the base name exists.
        names = {(identity, name) for _, name, identity in records}
        for id_, name, identity in records:
            version = re.fullmatch(r"(.+) [vV]([1-9][0-9]*)", name)
            if version and (identity, version[1]) in names:
                db.execute("UPDATE profiles SET version=? WHERE id=?", (int(version[2]), id_))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="directory containing the profiles")
    parser.add_argument("-o", "--output", type=Path, help=f"SQLite file (default: DIRECTORY/{INDEX_NAME})")
    parser.add_argument("--append", action="store_true", help="add profiles to an existing SQLite index")
    paths = parser.add_mutually_exclusive_group()
    paths.add_argument("--absolute-paths", action="store_true", help="store absolute profile paths")
    paths.add_argument("--relative-paths", action="store_false", dest="absolute_paths",
                       help="store paths relative to the database (default)")
    parser.set_defaults(absolute_paths=False)
    args = parser.parse_args()
    output = args.output or args.directory / INDEX_NAME
    try:
        write_index(args.directory, output, args.absolute_paths, args.append)
    except (OSError, ValueError, OverflowError, sqlite3.Error) as error:
        parser.exit(1, f"{error}\n")
    print(f"Profile index: {output}")


if __name__ == "__main__":
    main()
