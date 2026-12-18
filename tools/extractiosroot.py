#!/usr/bin/env python3
"""
Extract BuildManifest.plist and the OS, SystemOS, and AppOS images from an IPSW.

Usage:
    python3 extractiosroot.py ipsw out
"""

import argparse
import plistlib
import sys
import zipfile
from pathlib import Path, PurePosixPath


COMPONENTS = ("OS", "SystemOS", "AppOS")


def component_paths(manifest, component_name):
    """Return unique archive paths for a component across build identities."""
    paths = []
    for identity in manifest.get("BuildIdentities", []):
        component, component2 = identity.get("Manifest", {}).get(component_name), identity.get("Manifest", {}).get("Cryptex1," + component_name)
        if not component and not component2:
            continue
        if not component and component2:
            component = component2
        info = component.get("Info", {})
        archive_path = info.get("Path")
        if archive_path and archive_path not in paths:
            paths.append(archive_path)
    return paths


def copy_zip_entry(archive, archive_path, destination):
    """Stream an entry to disk without loading the entire image into memory."""
    with archive.open(archive_path, "r") as source, destination.open("wb") as target:
        while True:
            chunk = source.read(1024 * 1024)
            if not chunk:
                break
            target.write(chunk)


def main():
    parser = argparse.ArgumentParser(
        description="Extract the IPSW manifest and OS/SystemOS/AppOS disk images."
    )
    parser.add_argument(
        "ipsw", type=Path,
        help="Path to the downloaded IPSW file (for example: ipsw)"
    )
    parser.add_argument(
        "out", type=Path,
        help="Directory to write BuildManifest.plist and the disk images (for example: out)"
    )
    args = parser.parse_args()

    if not args.ipsw.is_file():
        parser.error(f"IPSW file does not exist: {args.ipsw}")

    args.out.mkdir(parents=True, exist_ok=True)

    try:
        with zipfile.ZipFile(args.ipsw, "r") as archive:
            names = set(archive.namelist())
            if "BuildManifest.plist" not in names:
                raise RuntimeError("BuildManifest.plist was not found in the IPSW.")

            print("Reading BuildManifest.plist...")
            with archive.open("BuildManifest.plist", "r") as manifest_file:
                manifest_bytes = manifest_file.read()
            manifest = plistlib.loads(manifest_bytes)

            manifest_destination = args.out / "BuildManifest.plist"
            manifest_destination.write_bytes(manifest_bytes)
            print(f"Saved: {manifest_destination}")

            extracted = set()
            missing = []

            for component_name in COMPONENTS:
                paths = component_paths(manifest, component_name)

                if not paths:
                    missing.append(component_name)
                    print(f"[not present] {component_name}")
                    continue

                # Different build identities should normally point to the same
                # component image. If they do not, extract each distinct image.
                for archive_path in paths:
                    if archive_path not in names:
                        print(f"[missing ZIP entry] {component_name}: {archive_path}")
                        continue
                    if archive_path in extracted:
                        continue

                    output_name = component_name + ".dmg"
                    destination = args.out / output_name

                    # Avoid silently overwriting a different component/file.
                    if destination.exists():
                        print(
                            f"Output already exists: {destination}. "
                            "Choose an empty output directory."
                        )
                        continue

                    print(f"Extracting {component_name}: {archive_path}")
                    copy_zip_entry(archive, archive_path, destination)
                    extracted.add(archive_path)
                    print(f"  -> {destination}")

            if missing:
                print(
                    "\nWarning: these components were not listed in the manifest: "
                    + ", ".join(missing),
                    file=sys.stderr,
                )

            if len(extracted) == 0:
                raise RuntimeError(
                    "No OS/SystemOS/AppOS images were extracted. "
                    "Check that this IPSW contains the expected BuildManifest."
                )

    except (zipfile.BadZipFile, KeyError, plistlib.InvalidFileException, OSError, RuntimeError, ValueError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1

    print(f"\nDone. Output directory: {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
