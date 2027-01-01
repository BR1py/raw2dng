#!/usr/bin/env python3
"""Extract Camera Raw profiles from a local Adobe DNG Converter installer."""

import argparse
from pathlib import Path
import shutil
import struct
import subprocess
from tempfile import TemporaryDirectory
from xml.etree.ElementTree import ParseError

from build_profile_index import write_index


PROFILES = {"CameraProfiles": ".dcp", "LensProfiles": ".lcp"}
CAMERA_RAW = Path("commonappdata/Adobe/CameraRaw")


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        epilog="Requires innoextract on PATH. Pass the Windows setup EXE.",
    )
    parser.add_argument("installer", type=Path, help="Adobe DNG Converter setup EXE")
    parser.add_argument("output", type=Path, help="new directory for the profile folders")
    args = parser.parse_args()

    installer = args.installer.resolve()
    output = args.output.absolute()
    if not installer.is_file():
        parser.error(f"installer does not exist: {installer}")
    if output.exists() or output.is_symlink():
        parser.error(f"output directory already exists: {output}")
    extractor = shutil.which("innoextract")
    if not extractor:
        parser.error("install innoextract and make it available on PATH")

    try:
        with TemporaryDirectory(prefix=".adobe-profiles-", dir=output.parent) as temp:
            command = [extractor, "--extract", "--silent", "--output-dir", temp]
            for folder in PROFILES:
                command.extend(("--include", "/" + (CAMERA_RAW / folder).as_posix()))
            subprocess.run([*command, str(installer)], check=True)

            profiles = Path(temp) / CAMERA_RAW
            counts = {}
            for folder, suffix in PROFILES.items():
                count = 0
                for path in (profiles / folder).rglob("*"):
                    if path.is_file():
                        if path.suffix.lower() == suffix:
                            count += 1
                        else:
                            path.unlink()
                if not count:
                    parser.exit(1, f"No {suffix} profiles found in {folder}. Check that this is the full Adobe installer.\n")
                counts[suffix] = count
            if output.exists() or output.is_symlink():
                parser.exit(1, f"Output directory already exists: {output}\n")
            write_index(profiles, profiles / "profiles.json")
            profiles.rename(output)
    except subprocess.CalledProcessError:
        parser.exit(1, "Could not extract the profiles. Pass the full Adobe DNG Converter setup EXE.\n")
    except (OSError, ValueError, struct.error, ParseError) as error:
        parser.exit(1, f"{error}\n")

    print(f"Extracted {counts['.dcp']:,} DCP and {counts['.lcp']:,} LCP profiles to {output}")
    print(f"Profile index: {output / 'profiles.json'}")


if __name__ == "__main__":
    main()
