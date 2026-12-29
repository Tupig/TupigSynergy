#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 TuPig
# SPDX-License-Identifier: MIT
"""Check that trimming a Qt SDK keeps what a build and a run need.

The trim script drops the unused parts of the official SDK: the component
packages that a build never asks for, the debug build of the runtime and of
the tools, the documentation and the example sources. What it must not drop
is anything the build reads: the module definitions that the CMake packages
and the build tools load, the release import libraries, the component packages
that a kept component depends on, the plugin packages that live in the
directory of a kept component, and the symbolic links that give the macOS
frameworks their shape.

The test builds a small tree with the same shapes as the SDK and checks that
the trim keeps them. It also checks that every file the trim drops has a
declared reason, so a new rule cannot quietly remove something.

Usage:
    python -I -B scripts/ci/test-trim-qt-sdk.py
"""

from __future__ import annotations

import importlib.util
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TRIM = ROOT / "scripts/ci/trim-qt-sdk.py"
RELEASE = ROOT / "scripts/ci/add-release-variants.py"

spec = importlib.util.spec_from_file_location("trim_qt_sdk", TRIM)
trim = importlib.util.module_from_spec(spec)
spec.loader.exec_module(trim)


def write_pe(path: Path, imported: list[str]) -> None:
    """Write a minimal PE file that imports the named libraries.

    The trim tells a debug build from a release build by the debug build of
    the C runtime in the import table, so the fixture has to be able to carry
    an import table.
    """
    dos = bytearray(0x40)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, 0x40)

    coff = bytearray(20)
    struct.pack_into("<H", coff, 2, 1)          # one section
    struct.pack_into("<H", coff, 16, 0xF0)       # size of the optional header

    optional = bytearray(0xF0)
    struct.pack_into("<H", optional, 0, 0x20B)   # PE32+
    # The data directories of a PE32+ image start at the offset 112 of the
    # optional header. The import directory is the second of them.
    struct.pack_into("<I", optional, 120, 0x1100)

    section = bytearray(40)
    section[0:8] = b".rdata\0\0"
    struct.pack_into("<I", section, 8, 0x400)    # virtual size
    struct.pack_into("<I", section, 12, 0x1000)  # virtual address
    struct.pack_into("<I", section, 16, 0x400)   # raw size
    struct.pack_into("<I", section, 20, 0x200)   # raw pointer

    header = dos + b"PE\0\0" + coff + optional + section
    header += b"\0" * (0x200 - len(header))

    # The import directory: one descriptor per library, then the names.
    # The section starts at the raw pointer 0x200 and carries the virtual
    # address 0x1000, so the descriptors live at the relative address 0x100
    # and the names at the relative address 0x200.
    names = b""
    descriptors = b""
    offset = 0x200
    for name in imported:
        encoded = name.encode("ascii") + b"\0"
        descriptors += struct.pack("<IIIII", 0x100, 0, 0, 0x1000 + offset, 0)
        names += encoded
        offset += len(encoded)
    descriptors += b"\0" * 20

    body = bytearray(0x400)
    body[0x100:0x100 + len(descriptors)] = descriptors
    body[0x200:0x200 + len(names)] = names

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(header) + bytes(body))


def write_package(root: Path, name: str, dependencies: list[str],
                  libraries: list[str], runtime: str | None = None,
                  links: list[str] | None = None,
                  directory: str | None = None) -> None:
    """Write the CMake package of a component, shaped as Qt writes it.

    A plugin package lives in the directory of the component it belongs to,
    and the directory argument says where the files of the package go.
    """
    package = root / "lib/cmake" / (directory or name)
    package.mkdir(parents=True, exist_ok=True)
    (package / f"{name}Config.cmake").write_text("package", encoding="utf-8")
    (package / f"{name}VersionlessTargets.cmake").write_text("package", encoding="utf-8")
    (package / f"{name}VersionlessAliasTargets.cmake").write_text("package", encoding="utf-8")

    targets = [
        "# Generated CMake target import file.",
        f"add_library(Qt6::{name[3:]} SHARED IMPORTED)",
        "set_target_properties(Qt6::" + name[3:] + " PROPERTIES",
        '  INTERFACE_LINK_LIBRARIES "' + ";".join(f"Qt6::{link}" for link in (links or [])) + '")',
    ]
    for library in libraries:
        targets.append(
            f'  IMPORTED_IMPLIB_RELEASE "${{_IMPORT_PREFIX}}/lib/{library}"'
        )
    if runtime:
        targets.append(
            f'  IMPORTED_LOCATION_RELEASE "${{_IMPORT_PREFIX}}/{runtime}"'
        )
    (package / f"{name}Targets.cmake").write_text("\n".join(targets) + "\n", encoding="utf-8")
    (package / f"{name}Targets-relwithdebinfo.cmake").write_text(
        "#----------------------------------------------------------------\n"
        '# Generated CMake target import file for configuration "RelWithDebInfo".\n'
        "#----------------------------------------------------------------\n"
        "\n"
        "set(CMAKE_IMPORT_FILE_VERSION 1)\n"
        "\n"
        f'set_property(TARGET Qt6::{name[3:]} APPEND PROPERTY IMPORTED_CONFIGURATIONS RELWITHDEBINFO)\n'
        "set_target_properties(Qt6::" + name[3:] + " PROPERTIES\n"
        + "".join(
            f'  IMPORTED_IMPLIB_RELWITHDEBINFO "${{_IMPORT_PREFIX}}/lib/{library}"\n'
            for library in libraries
        )
        + "  )\n"
        "\n"
        "set(CMAKE_IMPORT_FILE_VERSION)\n",
        encoding="utf-8",
    )

    dependency_text = ""
    for dependency in dependencies:
        dependency_text += f'set(__qt_{name[3:]}_target_deps "Qt6{dependency}\\;6.10.3")\n'
    if dependency_text:
        (package / f"{name}Dependencies.cmake").write_text(
            dependency_text, encoding="utf-8"
        )


def build_source(root: Path) -> None:
    """Build an SDK-shaped fixture, requiring symbolic-link support."""
    framework = root / "lib/QtCore.framework/Versions/A"
    (framework / "Headers").mkdir(parents=True)
    (framework / "Headers/core.h").write_text("header", encoding="utf-8")
    (framework / "QtCore").write_text("binary", encoding="utf-8")

    # The release library and its debug twin, plus a name that ends in d
    # without being a debug variant.
    for name in (
        "Qt6Core.lib",
        "Qt6Cored.lib",
        "Qt6BundledFreetype.lib",
        "Qt6BundledFreetyped.lib",
        "Qt6Gui.lib",
        "Qt6Widgets.lib",
    ):
        (root / "lib" / name).write_text("library", encoding="utf-8")

    # The versioned library that the link below points at. The link has to
    # resolve, otherwise the check for a dangling link proves nothing.
    versioned = root / "lib/libQt6Core.6.11.3.dylib"
    versioned.write_text("dylib", encoding="utf-8")
    versioned.chmod(0o755)

    # The umbrella package holds the targets that the component packages link
    # against, such as Qt6::Platform.
    umbrella = root / "lib/cmake/Qt6"
    umbrella.mkdir(parents=True, exist_ok=True)
    (umbrella / "Qt6Targets.cmake").write_text(
        "add_library(Qt6::Platform INTERFACE IMPORTED)\n", encoding="utf-8"
    )
    (umbrella / "Qt6VersionlessAliasTargets.cmake").write_text("package", encoding="utf-8")
    (umbrella / "Qt6VersionlessTargets.cmake").write_text("package", encoding="utf-8")

    # The components a build asks for, and the private package that the core
    # component depends on.
    write_package(root, "Qt6Core", ["EntryPointPrivate"], ["Qt6Core.lib"],
                  runtime="bin/Qt6Core.dll")
    write_package(root, "Qt6EntryPointPrivate", [], ["Qt6EntryPoint.lib"])
    (root / "lib/Qt6EntryPoint.lib").write_text("library", encoding="utf-8")
    write_package(root, "Qt6Widgets", ["Gui"], ["Qt6Widgets.lib"],
                  runtime="bin/Qt6Widgets.dll")
    write_package(root, "Qt6Gui", ["Core"], ["Qt6Gui.lib"], runtime="bin/Qt6Gui.dll")

    # A component package that a build never asks for. Its library is the
    # largest file of the SDK, and it has to leave with the package.
    write_package(root, "Qt6QmlLSPrivate", [], ["Qt6QmlLS.lib"])
    (root / "lib/Qt6QmlLS.lib").write_bytes(b"x" * 4096)
    # Descendants of a removed package directory must not recreate it.
    nested = root / "lib/cmake/Qt6QmlLSPrivate/nested"
    nested.mkdir()
    (nested / "metadata.json").write_text("{}", encoding="utf-8")

    # A plugin package of a component that stays. Qt loads the plugin
    # packages of a component through a glob over the files that name them,
    # so the package stays with the component and so does its library.
    write_package(root, "Qt6QSvgIconPlugin", [], [], runtime="plugins/iconengines/qsvgicon.dll",
                  directory="Qt6Gui")
    write_pe(root / "plugins/iconengines/qsvgicon.dll", ["Qt6Core.dll", "Qt6Gui.dll"])

    # The release packages of the umbrella, some of which merely carry the
    # word debug in their name.
    for name in (
        "QtSeparateDebugInfo.cmake",
        "Qt6QDebugMessageServiceFactoryPluginConfig.cmake",
    ):
        (umbrella / name).write_text("package", encoding="utf-8")

    # Pure QML modules may have no native library and must not be removed
    # solely because their directory lacks DLLs.
    pure_qml = root / "qml/PureExample"
    pure_qml.mkdir(parents=True)
    (pure_qml / "Example.qml").write_text("import QtQuick\nItem {}\n", encoding="utf-8")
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

    # The runtime: a release build and a debug build. The debug build links
    # against the debug build of the C runtime, and its name says so.
    write_pe(root / "bin/Qt6Core.dll", ["KERNEL32.dll", "MSVCP140.dll"])
    write_pe(root / "bin/Qt6Cored.dll", ["KERNEL32.dll", "MSVCP140D.dll"])
    write_pe(root / "bin/Qt6Gui.dll", ["KERNEL32.dll", "MSVCP140.dll"])
    write_pe(root / "bin/Qt6Widgets.dll", ["KERNEL32.dll", "MSVCP140.dll"])

    # The framework links: three directory links and one file link, all
    # relative, exactly as the SDK ships them.
    try:
        os.symlink("A", framework.parent / "Current", target_is_directory=True)
        os.symlink("Versions/Current/Headers", framework.parents[1] / "Headers", target_is_directory=True)
        os.symlink("Versions/Current/QtCore", framework.parents[1] / "QtCore")
        os.symlink("libQt6Core.6.11.3.dylib", root / "lib/libQt6Core.6.dylib")
    except OSError as error:
        raise RuntimeError(f"Cannot create the required symbolic-link fixture: {error}") from error


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    with tempfile.TemporaryDirectory() as temporary:
        base = Path(temporary)
        source = base / "source"
        source.mkdir()
        build_source(source)
        destination = base / "trimmed"

        subprocess.run(
            [sys.executable, "-I", str(TRIM), str(source), str(destination),
             "--platform", "macos-arm64", "--components", "Core", "Widgets"],
            check=True,
        )

        # The module definitions and the release packages stay.
        check((destination / "modules/Core.json").is_file(), "the module definitions were dropped")
        check((destination / "qml/PureExample/Example.qml").is_file(), "a pure QML module was dropped")
        check((destination / "lib/cmake/Qt6Core/Qt6CoreConfig.cmake").is_file(), "a release package was dropped")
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

        # A component package a build never asks for leaves as a whole, with
        # its library and its variant files.
        check(
            not (destination / "lib/cmake/Qt6QmlLSPrivate").exists(),
            "a component package that a build never asks for was kept",
        )
        check(
            not (destination / "lib/Qt6QmlLS.lib").exists(),
            "the library of an unused component package was kept",
        )

        # The packages a kept component depends on stay, with the variant
        # file that gives the location of their targets.
        check(
            (destination / "lib/cmake/Qt6EntryPointPrivate").is_dir(),
            "the package that a kept component depends on was dropped",
        )
        check(
            (destination / "lib/Qt6EntryPoint.lib").is_file(),
            "the library of a package that a kept component depends on was dropped",
        )

        # The release packages of the kept components stay, with the files
        # that name the targets under their versionless names.
        for component in ("Qt6Core", "Qt6Gui", "Qt6Widgets"):
            check(
                (destination / f"lib/cmake/{component}/{component}Targets.cmake").is_file(),
                f"the targets file of {component} was dropped",
            )
            check(
                (destination / f"lib/cmake/{component}/{component}VersionlessAliasTargets.cmake").is_file(),
                f"the versionless alias file of {component} was dropped",
            )
        check(
            (destination / "lib/cmake/Qt6/Qt6VersionlessAliasTargets.cmake").is_file(),
            "the versionless alias file of the umbrella package was dropped",
        )
        check(
            (destination / "lib/cmake/Qt6Core/Qt6CoreTargets-relwithdebinfo.cmake").is_file(),
            "a CMake variant file was dropped, which leaves the release configuration without an imported location",
        )

        # The plugin packages of a kept component stay, because Qt loads them
        # through a glob over the files that name them. The files of a plugin
        # package live in the directory of the component it belongs to.
        check(
            (destination / "lib/cmake/Qt6Gui/Qt6QSvgIconPluginConfig.cmake").is_file(),
            "a plugin package of a kept component was dropped",
        )
        check(
            (destination / "lib/cmake/Qt6Gui/Qt6QSvgIconPluginTargets.cmake").is_file(),
            "the targets file of a plugin package of a kept component was dropped",
        )
        check(
            (destination / "plugins/iconengines/qsvgicon.dll").is_file(),
            "the library of a plugin package of a kept component was dropped",
        )

        # The runtime keeps its release build and loses its debug build. The
        # name of a file does not decide this: the import table does.
        check((destination / "bin/Qt6Core.dll").is_file(), "a release runtime library was dropped")
        check((destination / "bin/Qt6Gui.dll").is_file(), "a release runtime library was dropped")
        check(not (destination / "bin/Qt6Cored.dll").exists(), "a debug runtime library was kept")

        # The framework links keep their shape and their targets.
        links = {
            "lib/QtCore.framework/Versions/Current": "A",
            "lib/QtCore.framework/Headers": "Versions/Current/Headers",
            "lib/QtCore.framework/QtCore": "Versions/Current/QtCore",
            "lib/libQt6Core.6.dylib": "libQt6Core.6.11.3.dylib",
        }
        for relative, target in links.items():
            copied = destination / relative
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
        required = trim.required_packages(source, ["Core", "Widgets"])
        dropped = trim.dropped_packages(source, required)
        debug_variants = trim.debug_variant_files(source)
        debug_only = trim.debug_artefacts(source)
        dropped_paths: set[Path] = set()
        for name in dropped:
            for path in trim.package_files(source, name):
                dropped_paths.add(path)
            directory = trim.cmake_package_dir(source) / name
            if directory.is_dir():
                dropped_paths.add(directory)
        dropped_paths |= trim.dropped_libraries(source, dropped)
        runtime_libraries = trim.dropped_runtime_libraries(source, dropped)
        dropped_paths |= runtime_libraries
        dropped_paths |= trim.dropped_plugins(source, dropped, runtime_libraries)
        dropped_paths |= trim.dropped_qml_modules(source, runtime_libraries)
        dropped_paths |= trim.dropped_tools(source, runtime_libraries)
        for variant, files in trim.variant_files(source).items():
            if trim.variant_owner(variant) in dropped:
                dropped_paths.add(variant)
                dropped_paths |= files
        debug_runtime = trim.debug_runtime_libraries(source)
        debug_tool_set = trim.debug_tools(source)

        source_files = {p for p in source.rglob("*") if p.is_file()}
        for path in source_files:
            relative = path.relative_to(source)
            if (destination / relative).exists():
                continue
            check(
                path in debug_variants
                or path in debug_runtime
                or path in debug_tool_set
                or path in dropped_paths
                or any(parent in dropped_paths for parent in path.parents if parent != source)
                or trim.should_drop(path, source, debug_only, dropped_paths),
                f"{relative} was dropped without a reason",
            )

        # The release variant files are written for the configuration that the
        # SDK ships, because a build of the release configuration finds no
        # imported location without them.
        release_tree = base / "release"
        subprocess.run(
            [sys.executable, "-I", str(RELEASE), str(source)], check=True
        )
        release_tree = source
        variant = release_tree / "lib/cmake/Qt6Core/Qt6CoreTargets-relwithdebinfo.cmake"
        written = variant.with_name("Qt6CoreTargets-release.cmake")
        check(written.is_file(), "the release variant file was not written")
        text = written.read_text(encoding="utf-8")
        check('configuration "Release"' in text, "the release variant file names another configuration")
        check(
            "IMPORTED_LOCATION_RELEASE" in text or "IMPORTED_IMPLIB_RELEASE" in text,
            "the release variant file gives no location",
        )

    print("PASS: the trim keeps the module definitions, the release libraries and the framework links")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
