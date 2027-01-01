#!/usr/bin/env python3
"""Index DCP and LCP files in a profile directory for raw2dng."""

import argparse
import json
import os
from pathlib import Path
import re
import struct
from tempfile import NamedTemporaryFile
import xml.etree.ElementTree as ET


LENS_NS = "{http://ns.adobe.com/photoshop/1.0/camera-profile}"
RDF = "{http://www.w3.org/1999/02/22-rdf-syntax-ns#}"


def camera_profile(path):
    with path.open("rb") as file:
        magic = file.read(4)
        if magic not in (b"IIRC", b"MMCR"):
            raise ValueError(f"invalid DCP header: {path}")
        order = "<" if magic == b"IIRC" else ">"
        file.seek(struct.unpack(order + "I", file.read(4))[0])
        count = struct.unpack(order + "H", file.read(2))[0]
        fields = {}
        directory = file.read(count * 12)
        if len(directory) != count * 12:
            raise ValueError(f"truncated DCP directory: {path}")
        for tag, kind, size, data in struct.iter_unpack(order + "HHI4s", directory):
            if tag not in (50708, 50936) or kind not in (1, 2, 7) or not 0 < size <= 65536:
                continue
            if size > 4:
                file.seek(struct.unpack(order + "I", data)[0])
                data = file.read(size)
                if len(data) != size:
                    raise ValueError(f"truncated DCP field: {path}")
            fields[tag] = data[:size].rstrip(b"\0").decode("utf-8").strip()
    return {"camera": fields.get(50708, ""), "name": fields.get(50936) or path.stem}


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
    if output.suffix.lower() in (".dcp", ".lcp"):
        raise ValueError(f"index output would replace a profile: {output}")
    cameras, lenses = [], []
    for path in sorted(profiles.rglob("*")):
        suffix = path.suffix.lower()
        if suffix not in (".dcp", ".lcp") or not path.is_file():
            continue
        try:
            entry = camera_profile(path) if suffix == ".dcp" else lens_profile(path)
        except (ValueError, struct.error, ET.ParseError) as error:
            raise ValueError(f"cannot index {path}: {error}") from error
        entry["path"] = path.as_posix() if absolute_paths else Path(
            os.path.relpath(path, output.parent)
        ).as_posix()
        (cameras if suffix == ".dcp" else lenses).append(entry)
    if not cameras and not lenses:
        raise ValueError(f"no DCP or LCP files found in {profiles}")

    lock = output.with_name(output.name + ".lock")
    try:
        lock.mkdir()
    except FileExistsError as error:
        raise ValueError(f"profile index is locked: {lock}") from error
    try:
        save_index(output, cameras, lenses, append)
    finally:
        lock.rmdir()


def save_index(output, cameras, lenses, append):
    index = {"schema": 1, "cameras": [], "lenses": []}
    if append:
        with output.open(encoding="utf-8") as file:
            index = json.load(file)
        if not isinstance(index, dict) or type(index.get("schema")) is not int or index["schema"] != 1:
            raise ValueError(f"unsupported profile index schema: {output}")

    for kind, additions, identity, identity_type in (
        ("cameras", cameras, "camera", str), ("lenses", lenses, "matches", list)
    ):
        entries = index.get(kind)
        if not isinstance(entries, list) or any(
            not isinstance(entry, dict)
            or not isinstance(entry.get("path"), str)
            or not entry["path"]
            or not isinstance(entry.get("name"), str)
            or not isinstance(entry.get(identity), identity_type)
            for entry in entries
        ):
            raise ValueError(f"invalid {kind} entries in profile index: {output}")

        def path_key(entry):
            return os.path.normcase(os.path.normpath(output.parent / entry["path"]))

        known_paths = {path_key(entry) for entry in entries}
        entries.extend(entry for entry in additions if path_key(entry) not in known_paths)
        # A version-like suffix is meaningful when a profile with the base name exists.
        names = {(json.dumps(entry[identity]), entry["name"]) for entry in entries}
        for entry in entries:
            version = re.fullmatch(r"(.+) [vV]([1-9][0-9]*)", entry["name"])
            if version and (json.dumps(entry[identity]), version[1]) in names:
                entry["version"] = int(version[2])

    file = NamedTemporaryFile(mode="w", encoding="utf-8", newline="\n", dir=output.parent,
                              delete=False)
    temporary = Path(file.name)
    try:
        with file:
            json.dump(index, file, ensure_ascii=False, indent=2)
            file.write("\n")
        temporary.replace(output)
    finally:
        temporary.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="directory containing the profiles")
    parser.add_argument("-o", "--output", type=Path, help="JSON file (default: DIRECTORY/profiles.json)")
    parser.add_argument("--append", action="store_true", help="add profiles to an existing JSON file")
    paths = parser.add_mutually_exclusive_group()
    paths.add_argument("--absolute-paths", action="store_true", help="store absolute profile paths")
    paths.add_argument("--relative-paths", action="store_false", dest="absolute_paths",
                       help="store paths relative to the JSON file (default)")
    parser.set_defaults(absolute_paths=False)
    args = parser.parse_args()
    output = args.output or args.directory / "profiles.json"
    try:
        write_index(args.directory, output, args.absolute_paths, args.append)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print(f"Profile index: {output}")


if __name__ == "__main__":
    main()
