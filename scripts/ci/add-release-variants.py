#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 TuPig
# SPDX-License-Identifier: MIT
"""Give the in-repository Qt SDK the release variant files it lacks.

The inspected Windows Qt SDK tree provides CMake variant files named
"relwithdebinfo". Some inspected runtime libraries link against the release
C runtime; this alone does not establish the upstream build configuration
or prove that every component has only one configuration.

A build that asks for the release configuration therefore finds no imported
location for the targets of Qt, and CMake stops in the generate step:

    IMPORTED_LOCATION not set for imported target
    "Qt6::EntryPointImplementation" configuration "Release".

This script writes the missing release variant file next to the one that is
there. The generated files refer to the same libraries as their source
variants; this does not establish that the SDK holds only one build of each
component. Verify the resulting tree against the actual build and deployment
before distributing it.

Usage:
    python -I -B scripts/ci/add-release-variants.py <sdk-dir>
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

# The name of the configuration the SDK ships, as it appears in the name of
# the variant file and in the header of that file.
SHIPPED_CONFIGURATION = "relwithdebinfo"

# The header of a variant file names the configuration it describes.
HEADER_PATTERN = re.compile(r'Generated CMake target import file for configuration "([^"]+)"')


def release_variant(text: str) -> str:
    """Return the release variant of a variant file.

    The generated file uses the same targets and library paths as the source
    variant, with the configuration name changed.

    The name of the configuration appears in three places in such a file: in
    the header, in the property that records the configuration of the target,
    and in the suffix of the properties that name its files. The first two
    are spelled in a readable case and the last one in upper case.
    """
    header = HEADER_PATTERN.search(text)
    if header is None:
        raise ValueError("the variant file has no header")
    shipped = header.group(1)
    if shipped.lower() != SHIPPED_CONFIGURATION:
        raise ValueError(f"unexpected configuration: {shipped}")

    result = text.replace(f'configuration "{shipped}"', 'configuration "Release"')
    result = result.replace(
        f"IMPORTED_CONFIGURATIONS {shipped.upper()}",
        "IMPORTED_CONFIGURATIONS RELEASE",
    )
    result = result.replace(f"_{shipped.upper()}", "_RELEASE")
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk")
    args = parser.parse_args()

    sdk = Path(args.sdk).resolve()
    cmake_root = sdk / "lib/cmake"
    if not cmake_root.is_dir():
        print(f"[ERROR] the tree has no CMake packages: {cmake_root}", file=sys.stderr)
        return 1

    written = 0
    for variant in sorted(cmake_root.rglob(f"*Targets-{SHIPPED_CONFIGURATION}.cmake")):
        if not variant.is_file():
            continue
        text = variant.read_text(encoding="utf-8", errors="replace")
        target = variant.with_name(
            variant.name.replace(f"Targets-{SHIPPED_CONFIGURATION}.cmake", "Targets-release.cmake")
        )
        if target.exists():
            continue
        try:
            content = release_variant(text)
        except ValueError as error:
            print(f"[ERROR] {variant}: {error}", file=sys.stderr)
            return 1
        target.write_text(content, encoding="utf-8")
        written += 1

    print(f"wrote {written} release variant files")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
