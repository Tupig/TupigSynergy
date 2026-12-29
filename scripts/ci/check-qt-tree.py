#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 TuPig
# SPDX-License-Identifier: MIT
"""Perform limited static checks on an in-repository Qt tree.

Checks requested package names, selected Windows-style imported library paths,
and release variants. This is not a dependency
closure, plugin, macOS framework, runtime, or build verification. A successful
result must not be interpreted as proof that the tree can serve a build.

Usage:
    python -I -B scripts/ci/check-qt-tree.py <sdk-dir> [--components <name> ...]
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TRIM = ROOT / "scripts/ci/trim-qt-sdk.py"

import importlib.util

spec = importlib.util.spec_from_file_location("trim_qt_sdk", TRIM)
trim = importlib.util.module_from_spec(spec)
spec.loader.exec_module(trim)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk")
    parser.add_argument(
        "--components",
        nargs="+",
        default=list(trim.DEFAULT_COMPONENTS),
        help="the Qt components the build asks for",
    )
    args = parser.parse_args()

    sdk = Path(args.sdk).resolve()
    if not sdk.is_dir():
        print(f"[ERROR] the tree is missing: {sdk}", file=sys.stderr)
        return 1

    index = trim.package_index(sdk)
    if not index:
        print(f"[ERROR] the tree has no CMake packages: {sdk}", file=sys.stderr)
        return 1

    problems: list[str] = []

    # Plugin packages may share a component's directory; inspect the actual
    # indexed variant path instead of assuming the directory matches its name.
    for name, files in sorted(index.items()):
        for variant in files:
            if variant.name != f"{name}Targets-relwithdebinfo.cmake":
                continue
            release = variant.with_name(f"{name}Targets-release.cmake")
            if not release.is_file():
                problems.append(f"the release variant file is missing: {release}")
                continue
            text = release.read_text(encoding="utf-8", errors="replace")
            if "IMPORTED_LOCATION_RELEASE" not in text and "IMPORTED_IMPLIB_RELEASE" not in text:
                problems.append(f"the release variant file gives no location: {release}")

    # Every file that a kept package names has to be in the tree. The CMake
    # package checks this itself at configure time, and the check here says
    # which file is missing before a build starts.
    for name in sorted(index):
        files = index[name]
        for relative in trim.package_libraries_of(files) | trim.package_runtime_of(files):
            path = sdk / relative
            if not path.is_file():
                problems.append(f"{name} names a file that is not in the tree: {relative}")

    # The components the build asks for have to be there.
    for component in args.components:
        name = f"Qt6{component}"
        if name not in index:
            problems.append(f"the tree has no component package for {component}")

    if problems:
        for problem in problems:
            print(f"[ERROR] {problem}", file=sys.stderr)
        return 1

    print(f"OK: limited Qt package and imported-path checks passed for {len(index)} indexed packages; build and runtime remain unverified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
