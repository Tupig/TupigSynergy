#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 TuPig
# SPDX-License-Identifier: MIT
"""Trim an installed Qt SDK down to the parts a build and a run need.

The official Qt SDK carries more than this project uses: the debug import
libraries, the debug variants of the build tools, the documentation and the
example sources. Keeping them would put about a gigabyte of unused bytes into
the repository.

The script copies the tree it is given into a destination and drops:

  * the debug import libraries, their .prl files and their CMake packages
  * the debug variants of the build tools in bin/
  * the documentation and the phrase books

Everything a build and a run needs stays: the release import libraries, the
shared libraries that the runtime loads, the CMake packages that describe
them, the headers, the module specifications, the module definitions that the
CMake packages and the build tools read, the runtime plugins, the
translations, the QML modules and the metatypes.

Usage:
    trim-qt-sdk.py <source-sdk-dir> <destination-dir> [--platform <name>]

The platform names the target the tree is prepared for. It only selects the
sub-directories that differ between the platforms:

    windows-amd64   the Windows SDK keeps its tools under bin/ and its
                    libraries under lib/
    macos-arm64     the macOS SDK keeps its tools under bin/ as well, but
                    its libraries live under lib/ with a framework layout
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import sys
from pathlib import Path

# Directories that hold nothing a build or a run reads.
#
#   doc          the documentation
#   phrasebooks  the input method phrase books
#
# The modules directory stays: it carries the Qt6 module definitions that
# the CMake packages read, and the build tools read it through qmake.
DROP_DIRECTORIES = (
    "doc",
    "phrasebooks",
)

# The suffixes of the artefacts that come in a debug and a release variant.
VARIANT_SUFFIXES = (".lib", ".prl", ".exe")

# The CMake package that names the debug variant of a component. It loads
# every variant file of the component through a glob, so the variant file and
# the libraries it names have to be removed together.
DEBUG_VARIANT_FILE = "-debug.cmake"

# The properties that name the files of the debug configuration. A debug
# variant file also names the files of the release configuration, and those
# have to stay.
DEBUG_LOCATION_PATTERN = re.compile(
    r"(?:IMPORTED_LOCATION_DEBUG|IMPORTED_IMPLIB_DEBUG)\s+\"\$\{_IMPORT_PREFIX\}/(lib/[^\"'\s]+)\""
)


def debug_variant_files(root: Path) -> set[Path]:
    """Return the CMake files that describe the debug variant of a component."""
    cmake_root = root / "lib/cmake"
    if not cmake_root.is_dir():
        return set()
    return {path for path in cmake_root.rglob(f"*{DEBUG_VARIANT_FILE}") if path.is_file()}


def debug_artefacts(root: Path) -> set[Path]:
    """Return the libraries that only the debug CMake variants name.

    A debug variant file describes the debug configuration of one component
    and names the libraries of that configuration. The CMake package checks
    that every file it names exists, even when only the release configuration
    is built, so the variant file and the libraries it names have to go
    together.
    """
    artefacts: set[Path] = set()
    for variant in debug_variant_files(root):
        text = variant.read_text(encoding="utf-8", errors="replace")
        for match in DEBUG_LOCATION_PATTERN.finditer(text):
            artefacts.add(root / match.group(1))
    return {path for path in artefacts if path.is_file()}


def is_debug_artefact(path: Path) -> bool:
    """Whether the file is the debug variant of a release artefact.

    Qt names the debug variant after the component with a trailing d, so
    Qt6Core.lib and Qt6Cored.lib are the same library in two builds. The
    trailing d alone is not enough to tell them apart: Qt6BundledFreetype.lib
    ends in d.lib without being a debug variant, and so does Qt6Guid.lib. The
    release twin has to exist for the name to count as a debug variant.
    """
    name = path.name
    for suffix in VARIANT_SUFFIXES:
        if not name.lower().endswith(suffix):
            continue
        stem = name[: -len(suffix)]
        if not stem or stem[-1] not in "dD":
            continue
        if path.with_name(stem[:-1] + suffix).exists():
            return True
    return False


def should_drop(path: Path, root: Path, debug_only: set[Path] | None = None) -> bool:
    """Whether the file has no place in the trimmed tree.

    The debug_only set holds the libraries that only the debug CMake variants
    name. They leave together with those variants, because the CMake package
    checks that every file it names exists.
    """
    relative = path.relative_to(root)
    parts = relative.parts
    if parts and parts[0] in DROP_DIRECTORIES:
        return True
    if debug_only and path in debug_only:
        return True
    if parts and parts[0] == "lib":
        if is_debug_artefact(path):
            return True
        # The CMake packages are left whole. Each one loads every variant file
        # of its component through a glob, so removing the debug variant would
        # leave the release configuration without an imported location. The
        # packages are a few hundred kilobytes in total.
    if len(parts) == 2 and parts[0] == "bin" and parts[1] == "Debug":
        return True
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source")
    parser.add_argument("destination")
    parser.add_argument("--platform", default="windows-amd64")
    args = parser.parse_args()

    source = Path(args.source).resolve()
    destination = Path(args.destination).resolve()
    if not source.is_dir():
        print(f"[ERROR] source is not a directory: {source}", file=sys.stderr)
        return 1
    if destination.exists():
        print(f"[ERROR] destination already exists: {destination}", file=sys.stderr)
        return 1
    if destination == source or source in destination.parents:
        print("[ERROR] destination must be outside the source tree", file=sys.stderr)
        return 1
    if args.platform not in ("windows-amd64", "macos-arm64"):
        print(f"[ERROR] unsupported platform: {args.platform}", file=sys.stderr)
        return 1

    # The debug CMake variants and the libraries only they name leave together.
    debug_variants = debug_variant_files(source)
    debug_only = debug_artefacts(source)

    kept = 0
    dropped = 0
    for path in sorted(source.rglob("*")):
        relative = path.relative_to(source)
        if path in debug_variants or should_drop(path, source, debug_only):
            dropped += 1
            continue
        target = destination / relative
        if path.is_symlink():
            target.parent.mkdir(parents=True, exist_ok=True)
            os.symlink(os.readlink(path), target, target_is_directory=path.is_dir())
        elif path.is_dir():
            target.mkdir(parents=True, exist_ok=True)
            shutil.copystat(path, target)
            continue
        else:
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)
        kept += 1

    print(f"kept {kept} files, dropped {dropped}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
