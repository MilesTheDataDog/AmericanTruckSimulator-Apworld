#!/usr/bin/env python3
"""
Build american_truck_simulator.apworld from worlds/american_truck_simulator/.

Used by both CI (.github/workflows/build-apworld.yml) and local builds so the
two can never drift apart.

Why this exists instead of a plain zip: Archipelago reads the packaged
archipelago.json through APWorldContainer, which requires the container keys
"version" and "compatible_version".  Archipelago's own "Build APWorlds"
launcher component adds them; a hand-rolled zip that omits them makes
Archipelago 0.6.4-0.6.x log "Invalid or missing manifest file ... will stop
working with Archipelago 0.7.0", and 0.7.0+ refuses to load the world at all.
The source archipelago.json keeps only the author-owned fields (game,
authors, minimum_ap_version, world_version), as the AP docs recommend.

The zip is deterministic (sorted entries, fixed timestamps) so rebuilding an
unchanged world produces a byte-identical file.

Usage:
    python tools/build_apworld.py [output_path]
"""

import json
import sys
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
WORLD_NAME = "american_truck_simulator"
SRC_DIR = REPO_ROOT / "worlds" / WORLD_NAME

# Values match Archipelago's APWorldContainer.get_manifest() (worlds/Files.py,
# container_version = 7 since AP 0.6.4).  compatible_version is checked as
# "compatible_version <= reader's container version", so 7 stays loadable by
# any later container version.
CONTAINER_VERSION = 7
COMPATIBLE_VERSION = 7

EXCLUDE_DIRS = {"__pycache__", "__MACOSX"}
EXCLUDE_FILES = {".DS_Store"}
EXCLUDE_SUFFIXES = {".pyc"}
FIXED_DATE = (1980, 1, 1, 0, 0, 0)


def build(out_path: Path) -> None:
    manifest_src = SRC_DIR / "archipelago.json"
    manifest = json.loads(manifest_src.read_text(encoding="utf-8"))
    for key in ("game", "world_version"):
        if key not in manifest:
            sys.exit(f"ERROR: {manifest_src} is missing required key {key!r}")
    manifest["version"] = CONTAINER_VERSION
    manifest["compatible_version"] = COMPATIBLE_VERSION

    files = []
    for path in sorted(SRC_DIR.rglob("*")):
        if path.is_dir():
            continue
        rel = path.relative_to(SRC_DIR)
        if any(part in EXCLUDE_DIRS for part in rel.parts):
            continue
        if path.name in EXCLUDE_FILES or path.suffix in EXCLUDE_SUFFIXES:
            continue
        files.append(path)

    with zipfile.ZipFile(out_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for path in files:
            arcname = f"{WORLD_NAME}/{path.relative_to(SRC_DIR).as_posix()}"
            info = zipfile.ZipInfo(arcname, date_time=FIXED_DATE)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            if path == manifest_src:
                data = (json.dumps(manifest, indent=4) + "\n").encode("utf-8")
            else:
                data = path.read_bytes()
            zf.writestr(info, data)

    # Validate the result the same way Archipelago reads it.
    with zipfile.ZipFile(out_path) as zf:
        names = zf.namelist()
        bad = [n for n in names if not n.startswith(f"{WORLD_NAME}/")
               or "__pycache__" in n or n.endswith(".pyc")]
        if bad:
            sys.exit(f"ERROR: unexpected archive entries: {bad}")
        packed = json.loads(zf.read(f"{WORLD_NAME}/archipelago.json"))
        if packed.get("compatible_version") != COMPATIBLE_VERSION or "version" not in packed:
            sys.exit("ERROR: packaged manifest is missing container version keys")

    print(f"Built {out_path} ({out_path.stat().st_size:,} bytes, {len(names)} entries)")
    print(f"  manifest: {json.dumps(packed)}")
    for n in names:
        print(f"  {n}")


if __name__ == "__main__":
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else REPO_ROOT / f"{WORLD_NAME}.apworld"
    build(out.resolve())
