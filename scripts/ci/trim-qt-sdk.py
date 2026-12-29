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
  * the documentation, the module list and the phrase books

Everything a build and a run needs stays: the release import libraries, the
shared libraries that the runtime loads, the CMake packages that describe
them, the headers, the module specifications, the runtime plugins, the
translations, the QML modules and the metatypes.

Usage:
    trim-qt-sdk.py <source-sdk-dir> <destination-dir>
"""

from __future__ import annotations

import shutil
import sys
from pathlib import Path

# Directories that hold nothing a build or a run reads.
DROP_DIRECTORIES = (
    "doc",
    "modules",
    "phrasebooks",
)

# The debug variants of the import libraries and of the build tools.
DEBUG_SUFFIXES = ("d.lib", "d.prl", "d.exe")


def is_debug_artefact(path: Path) -> bool:
    """Whether the file is a debug variant of a release artefact."""
    name = path.name.lower()
    return any(name.endswith(suffix) for suffix in DEBUG_SUFFIXES)


def should_drop(path: Path, root: Path) -> bool:
    """Whether the file has no place in the trimmed tree."""
    relative = path.relative_to(root)
    parts = relative.parts
    if parts and parts[0] in DROP_DIRECTORIES:
        return True
    if parts and parts[0] == "lib":
        if is_debug_artefact(path):
            return True
        # The CMake packages ship one file per component and per build type.
        if len(parts) > 1 and parts[1] == "cmake":
            if "Debug" in path.name or "debug" in path.name:
                return True
    if len(parts) == 2 and parts[0] == "bin" and parts[1] == "Debug":
        return True
    return False


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    source = Path(sys.argv[1]).resolve()
    destination = Path(sys.argv[2]).resolve()
    if not source.is_dir():
        print(f"[ERROR] source is not a directory: {source}", file=sys.stderr)
        return 1
    if destination.exists():
        print(f"[ERROR] destination already exists: {destination}", file=sys.stderr)
        return 1

    kept = 0
    dropped = 0
    for path in sorted(source.rglob("*")):
        relative = path.relative_to(source)
        if path.is_dir():
            continue
        if should_drop(path, source):
            dropped += 1
            continue
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)
        kept += 1

    print(f"kept {kept} files, dropped {dropped}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
