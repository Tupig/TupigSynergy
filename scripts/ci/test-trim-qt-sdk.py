#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 TuPig
# SPDX-License-Identifier: MIT
"""Check that trimming a Qt SDK keeps what a build and a run need.

The trim script drops a gigabyte of unused bytes from the official SDK. What
it must not drop is anything the build reads: the module definitions that the
CMake packages and the build tools load, the release import libraries, and the
symbolic links that give the macOS frameworks their shape.

The test builds a small tree with the same shapes as the SDK and checks that
the trim keeps them. It also checks that every file the trim drops has a
declared reason, so a new rule cannot quietly remove something.

Usage:
    python -I -B scripts/ci/test-trim-qt-sdk.py
"""

from __future__ import annotations

import importlib.util
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TRIM = ROOT / "scripts/ci/trim-qt-sdk.py"

spec = importlib.util.spec_from_file_location("trim_qt_sdk", TRIM)
trim = importlib.util.module_from_spec(spec)
spec.loader.exec_module(trim)


def build_source(root: Path) -> bool:
    """Build a tree with the shapes the official SDK has.

    Returns whether the symbolic links could be created. Windows only lets an
    unprivileged process create a link in developer mode, so the link checks
    are skipped there and the macOS job runs them.
    """
    framework = root / "lib/QtCore.framework/Versions/A"
    (framework / "Headers").mkdir(parents=True)
    (framework / "Headers/core.h").write_text("header", encoding="utf-8")
    (framework / "QtCore").write_text("binary", encoding="utf-8")

    # The release library and its debug twin, plus a name that ends in d
    # without being a debug variant.
    for name in ("Qt6Core.lib", "Qt6Cored.lib", "Qt6BundledFreetype.lib", "Qt6BundledFreetyped.lib"):
        (root / "lib" / name).write_text("library", encoding="utf-8")

    # The versioned library that the link below points at. The link has to
    # resolve, otherwise the check for a dangling link proves nothing.
    versioned = root / "lib/libQt6Core.6.11.3.dylib"
    versioned.write_text("dylib", encoding="utf-8")
    versioned.chmod(0o755)

    # The CMake packages name the variant explicitly, and some release
    # components merely carry the word debug in their name.
    for name in (
        "Qt6CoreTargets-debug.cmake",
        "Qt6CoreTargets-relwithdebinfo.cmake",
        "Qt6CoreConfig.cmake",
        "QtSeparateDebugInfo.cmake",
        "Qt6QDebugMessageServiceFactoryPluginConfig.cmake",
    ):
        (root / "lib/cmake/Qt6" / name).parent.mkdir(parents=True, exist_ok=True)
        (root / "lib/cmake/Qt6" / name).write_text("package", encoding="utf-8")

    # The debug variant of a component names the libraries of that
    # configuration. The package checks that every file it names exists, so
    # the variant file and the libraries have to leave together.
    (root / "lib/cmake/Qt6EntryPointPrivate").mkdir(parents=True)
    (root / "lib/cmake/Qt6EntryPointPrivate/Qt6EntryPointPrivateTargets-debug.cmake").write_text(
        'set_target_properties(Qt6::EntryPointImplementation PROPERTIES\n'
        '  IMPORTED_LOCATION_DEBUG "${_IMPORT_PREFIX}/lib/Qt6EntryPointd.lib"\n'
        '  IMPORTED_LOCATION_RELEASE "${_IMPORT_PREFIX}/lib/Qt6EntryPoint.lib")\n',
        encoding="utf-8",
    )
    (root / "lib/Qt6EntryPoint.lib").write_text("library", encoding="utf-8")
    (root / "lib/Qt6EntryPointd.lib").write_text("library", encoding="utf-8")

    (root / "modules").mkdir()
    (root / "modules/Core.json").write_text("{}", encoding="utf-8")
    (root / "doc").mkdir()
    (root / "doc/index.html").write_text("doc", encoding="utf-8")
    (root / "phrasebooks").mkdir()
    (root / "phrasebooks/french.qph").write_text("phrases", encoding="utf-8")
    (root / "bin").mkdir()
    tool = root / "bin/qmake"
    tool.write_text("tool", encoding="utf-8")
    tool.chmod(0o755)

    # The framework links: three directory links and one file link, all
    # relative, exactly as the SDK ships them.
    try:
        os.symlink("A", framework.parent / "Current", target_is_directory=True)
        os.symlink("Versions/Current/Headers", framework.parents[1] / "Headers", target_is_directory=True)
        os.symlink("Versions/Current/QtCore", framework.parents[1] / "QtCore")
        os.symlink("libQt6Core.6.11.3.dylib", root / "lib/libQt6Core.6.dylib")
    except OSError as error:
        print(f"[SKIP] symbolic links are not available here: {error}")
        return False
    return True


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    with tempfile.TemporaryDirectory() as temporary:
        base = Path(temporary)
        source = base / "source"
        source.mkdir()
        links_available = build_source(source)
        destination = base / "trimmed"

        subprocess.run(
            [sys.executable, "-I", str(TRIM), str(source), str(destination), "--platform", "macos-arm64"],
            check=True,
        )

        # The module definitions and the release packages stay.
        check((destination / "modules/Core.json").is_file(), "the module definitions were dropped")
        check((destination / "lib/cmake/Qt6/Qt6CoreConfig.cmake").is_file(), "a release package was dropped")
        check(
            (destination / "lib/cmake/Qt6/QtSeparateDebugInfo.cmake").is_file(),
            "a package whose name carries the word debug was dropped",
        )
        check(
            (destination / "lib/cmake/Qt6/Qt6QDebugMessageServiceFactoryPluginConfig.cmake").is_file(),
            "a release component whose name carries the word debug was dropped",
        )
        check((destination / "lib/Qt6Core.lib").is_file(), "the release library was dropped")
        check((destination / "lib/Qt6BundledFreetype.lib").is_file(), "a library was dropped")

        # The debug variants and the unused directories go.
        check(not (destination / "lib/Qt6Cored.lib").exists(), "a debug library was kept")
        check(not (destination / "lib/Qt6BundledFreetyped.lib").exists(), "a debug library was kept")
        check(not (destination / "doc").exists(), "the documentation was kept")
        check(not (destination / "phrasebooks").exists(), "the phrase books were kept")

        # A debug variant file and the libraries only it names leave together:
        # the package checks that every file it names exists.
        check(
            not (destination / "lib/cmake/Qt6EntryPointPrivate/Qt6EntryPointPrivateTargets-debug.cmake").exists(),
            "a debug variant file was kept",
        )
        check(not (destination / "lib/Qt6EntryPointd.lib").exists(), "a debug library was kept")
        check((destination / "lib/Qt6EntryPoint.lib").is_file(), "the release library of a component was dropped")

        # The CMake packages load every variant file of their component
        # through a glob, so the release variant files stay.
        check(
            (destination / "lib/cmake/Qt6/Qt6CoreTargets-relwithdebinfo.cmake").is_file(),
            "a CMake variant file was dropped, which leaves the release configuration without an imported location",
        )

        # The framework links keep their shape and their targets.
        links = {
            "lib/QtCore.framework/Versions/Current": "A",
            "lib/QtCore.framework/Headers": "Versions/Current/Headers",
            "lib/QtCore.framework/QtCore": "Versions/Current/QtCore",
            "lib/libQt6Core.6.dylib": "libQt6Core.6.11.3.dylib",
        }
        for relative, target in links.items():
            copied = destination / relative
            if not links_available:
                check(not copied.exists(), f"the link {relative} was created without a source link")
                continue
            check(copied.is_symlink(), f"the link {relative} was not kept as a link")
            check(os.readlink(copied) == target, f"the link {relative} points somewhere else")
            check(copied.exists(), f"the link {relative} dangles")

        if os.name != "nt":
            mode = (destination / "bin/qmake").stat().st_mode
            check(mode & 0o111, "the executable bit was not kept")
            mode = (destination / "lib/libQt6Core.6.11.3.dylib").stat().st_mode
            check(mode & 0o111, "the executable bit of a library was not kept")

        # A destination inside the source would be copied into itself.
        nested = subprocess.run(
            [sys.executable, "-I", str(TRIM), str(source), str(source / "nested")],
            capture_output=True,
            text=True,
        )
        check(nested.returncode != 0, "a destination inside the source was accepted")
        check(not (source / "nested").exists(), "a destination inside the source was created")

        # Every file the trim drops has a declared reason.
        debug_variants = trim.debug_variant_files(source)
        debug_only = trim.debug_artefacts(source)
        source_files = {p for p in source.rglob("*") if p.is_file()}
        for path in source_files:
            relative = path.relative_to(source)
            if (destination / relative).exists():
                continue
            check(
                path in debug_variants or trim.should_drop(path, source, debug_only),
                f"{relative} was dropped without a reason",
            )

    print("PASS: the trim keeps the module definitions, the release libraries and the framework links")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
