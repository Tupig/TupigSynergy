#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 TuPig
# SPDX-License-Identifier: MIT
"""Trim an installed Qt SDK down to the parts a build and a run need.

The official Qt SDK carries more than this project uses: the whole QML and
Quick stack, the Designer, the test utilities, the documentation and the
example sources. Keeping them would put about a gigabyte of unused bytes into
the repository, and two of the unused import libraries are larger than the
repository host accepts for a single file.

The script copies the tree it is given into a destination and drops:

  * the component packages a build never asks for, together with the
    import libraries and the CMake files that describe them;
  * the debug import libraries, their .prl files and the debug variants of
    the build tools in bin/;
  * the documentation and the phrase books;
  * the runtime libraries and the plugins of the dropped components.

Everything a build and a run needs stays: the release import libraries, the
shared libraries that the runtime loads, the CMake packages that describe
them, the headers, the module specifications, the module definitions that the
CMake packages and the build tools read, the runtime plugins of the kept
components, the translations and the metatypes.

Why the components go as a whole
--------------------------------

A component package describes one component of Qt. Its CMake file names the
import library of that component, and the package checks that every file it
names exists. The library of a component is also named by the variant file
of that component, and the variant file is the only place where the location
of some targets is given: the main targets file creates the target but leaves
its location to the variant files it loads through a glob.

Dropping a single library therefore breaks the package that describes it,
unless the variant files that name it go as well. Dropping the variant files
alone breaks the target that they place. The only shape that never breaks is
to drop a component package together with its libraries and its variant
files, so the script works at the level of component packages and keeps the
dependency closure of the components a build asks for.

Usage:
    trim-qt-sdk.py <source-sdk-dir> <destination-dir> [--platform <name>]
        [--components <name> ...]

The platform names the target the tree is prepared for:

    windows-amd64   the Windows SDK keeps its tools under bin/ and its
                    libraries under lib/
    macos-arm64     the macOS SDK keeps its tools under bin/ as well, but
                    its libraries live under lib/ with a framework layout

The components are the Qt components a build asks for. They default to the
ones this project uses: Core, Gui, Widgets, Network, DBus, Xml and
LinguistTools.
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

# The properties that name the file of an imported target, whatever the
# configuration is.
IMPORTED_LOCATION_PATTERN = re.compile(
    r"IMPORTED_(?:LOCATION|IMPLIB)(?:_[A-Z]+)?\s+\"\$\{_IMPORT_PREFIX\}/(lib/[^\"'\s]+)\""
)

# The properties that name the runtime library of an imported target. The
# runtime library of a shared component lives in the bin directory, and the
# runtime library of a plugin lives in the plugins directory.
RUNTIME_LOCATION_PATTERN = re.compile(
    r"IMPORTED_LOCATION(?:_[A-Z]+)?\s+\"\$\{_IMPORT_PREFIX\}/((?:bin|plugins)/[^\"'\s]+)\""
)

# The components this project asks Qt for.
DEFAULT_COMPONENTS = (
    "Core",
    "Gui",
    "Widgets",
    "Network",
    "DBus",
    "Xml",
    "LinguistTools",
)

# The name of the umbrella package. It creates the targets that the component
# packages link against, such as Qt6::Platform, so it always stays.
UMBRELLA_PACKAGE = "Qt6"

# The variable that holds the component packages a package depends on.
TARGET_DEPS_PATTERN = re.compile(r'set\(__qt_\w+_target_deps\s+"([^"]*)"\)')

# The variable that holds the tool packages a package depends on.
TOOL_DEPS_PATTERN = re.compile(r'set\(__qt_\w+_tool_deps\s+"([^"]*)"\)')

# The targets a package links against. A package that links against a target
# of another package needs that package.
LINKED_TARGET_PATTERN = re.compile(r"INTERFACE_LINK_LIBRARIES\s+\"([^\"]*)\"")

# The targets a package creates.
ADDED_TARGET_PATTERN = re.compile(r"add_library\(Qt6::([A-Za-z0-9_]+)")

# The debug build of the C runtime. A library that links against it is a
# debug build, whatever its name says.
DEBUG_CRT_LIBRARIES = frozenset(
    {
        "MSVCP140D.dll",
        "MSVCP140_1D.dll",
        "MSVCP140_2D.dll",
        "VCRUNTIME140D.dll",
        "VCRUNTIME140_1D.dll",
        "VCRUNTIME140_2D.dll",
        "ucrtbased.dll",
    }
)


def pe_imported_libraries(path: Path) -> set[str]:
    """Return the shared libraries that a PE file imports.

    The import table of a Windows executable or library names the shared
    libraries it links against. Reading it tells a debug build from a
    release build without guessing from the file name: the debug build of the
    C runtime has a D in its name.

    For example, Qt6Guid.dll is the debug variant of Qt6Gui.dll in the
    inspected SDK. Import evidence helps identify debug builds but does not
    prove the configuration of every possible PE file.
    """
    try:
        data = path.read_bytes()
    except OSError:
        return set()
    if len(data) < 64 or data[:2] != b"MZ":
        return set()
    try:
        pe_offset = int.from_bytes(data[0x3C:0x40], "little")
        if data[pe_offset : pe_offset + 4] != b"PE\0\0":
            return set()
        coff = pe_offset + 4
        section_count = int.from_bytes(data[coff + 2 : coff + 4], "little")
        optional_size = int.from_bytes(data[coff + 16 : coff + 18], "little")
        optional = coff + 20
        magic = int.from_bytes(data[optional : optional + 2], "little")
        # The data directories start after the fixed part of the optional
        # header, whose size depends on the kind of image.
        directories = optional + (112 if magic == 0x20B else 96)
        # The import directory is the second entry of the data directories.
        import_rva = int.from_bytes(data[directories + 8 : directories + 12], "little")
        if not import_rva:
            return set()
        section_table = optional + optional_size
        sections = []
        for index in range(section_count):
            entry = section_table + index * 40
            virtual_size = int.from_bytes(data[entry + 8 : entry + 12], "little")
            virtual_address = int.from_bytes(data[entry + 12 : entry + 16], "little")
            raw_size = int.from_bytes(data[entry + 16 : entry + 20], "little")
            raw_pointer = int.from_bytes(data[entry + 20 : entry + 24], "little")
            sections.append((virtual_address, virtual_size, raw_pointer, raw_size))

        def to_offset(rva: int) -> int | None:
            for virtual_address, virtual_size, raw_pointer, raw_size in sections:
                if virtual_address <= rva < virtual_address + max(virtual_size, raw_size):
                    return raw_pointer + (rva - virtual_address)
            return None

        offset = to_offset(import_rva)
        if offset is None:
            return set()
        imported: set[str] = set()
        while True:
            name_rva = int.from_bytes(data[offset + 12 : offset + 16], "little")
            if not name_rva:
                break
            name_offset = to_offset(name_rva)
            if name_offset is None:
                break
            end = data.find(b"\0", name_offset)
            if end < 0:
                break
            imported.add(data[name_offset:end].decode("ascii", errors="replace"))
            offset += 20
        return imported
    except (IndexError, ValueError):
        return set()


def links_debug_crt(path: Path) -> bool:
    """Whether a PE file links against the debug build of the C runtime."""
    return bool(pe_imported_libraries(path) & DEBUG_CRT_LIBRARIES)


def cmake_package_dir(root: Path) -> Path:
    """Return the directory that holds the CMake packages of the tree."""
    return root / "lib/cmake"


def runtime_library_owners(root: Path) -> dict[str, str]:
    """Map every runtime library of the tree to the package that owns it.

    The runtime library of a component is named by the CMake package of that
    component, in the property that gives the location of the target. The
    file name of the library does not tell which package owns it: the SDK
    ships Qt6OpenGLWidgets.dll next to Qt6OpenGLWidgetsPrivate.

    The owner is the package whose targets file names the library, and the
    name of that file carries the name of the package. A plugin package lives
    in the directory of the component it belongs to, so the directory alone
    does not say who owns it: the file Qt6QSvgIconPluginTargets.cmake names
    the icon engine plugin, and it sits in the directory of the GUI module.
    """
    cmake_root = cmake_package_dir(root)
    if not cmake_root.is_dir():
        return {}
    owners: dict[str, str] = {}
    for path in cmake_root.rglob("Qt6*Targets*.cmake"):
        text = path.read_text(encoding="utf-8", errors="replace")
        matches = RUNTIME_LOCATION_PATTERN.findall(text)
        if not matches:
            continue
        owner = path.name[: -len("Targets.cmake")]
        if path.name.endswith("-relwithdebinfo.cmake"):
            owner = path.name[: -len("Targets-relwithdebinfo.cmake")]
        elif path.name.endswith("-debug.cmake"):
            owner = path.name[: -len("Targets-debug.cmake")]
        for relative in matches:
            owners.setdefault(Path(relative).name, owner)
    return owners


def package_index(root: Path) -> dict[str, list[Path]]:
    """Map every component package of the tree to the files that describe it.

    A package is described by its targets file and the variant files that go
    with it, and the name of those files carries the name of the package. A
    package does not always have a directory of its own: the plugin packages
    live in the directory of the component they belong to, so the icon engine
    plugin of the GUI module sits next to the files of the GUI module.
    """
    cmake_root = cmake_package_dir(root)
    index: dict[str, list[Path]] = {}
    if not cmake_root.is_dir():
        return index
    for path in sorted(cmake_root.rglob("Qt6*.cmake")):
        name = package_name_of(path)
        if name is None:
            continue
        index.setdefault(name, []).append(path)
    return index


def package_name_of(path: Path) -> str | None:
    """Return the name of the component package that a file belongs to.

    The name of the file carries the name of the package, and the suffix of
    the name tells what the file is: the targets file of the package, the
    variant file of one configuration, or the dependencies file.

    The versionless files belong to the package they name without the
    versionless part: Qt6VersionlessAliasTargets.cmake describes the targets
    of the umbrella package under their versionless names.
    """
    name = path.name
    if not name.startswith("Qt6"):
        return None
    # The versionless files are matched first, because their names end with
    # the name of the targets file as well.
    for prefix in ("VersionlessAliasTargets.cmake", "VersionlessTargets.cmake"):
        if name.endswith(prefix):
            return name[: -len(prefix)]
    for suffix in (
        "Targets.cmake",
        "Targets-debug.cmake",
        "Targets-relwithdebinfo.cmake",
        "Targets-release.cmake",
        "Config.cmake",
        "ConfigVersion.cmake",
        "ConfigVersionImpl.cmake",
        "AdditionalTargetInfo.cmake",
        "Dependencies.cmake",
        "Macros.cmake",
    ):
        if name.endswith(suffix):
            return name[: -len(suffix)]
    return None


def package_files(root: Path, name: str) -> list[Path]:
    """Return every file that describes a component package.

    The name of the file has to match the name of the package exactly, and
    not only as a prefix: the files of the package of the translation tools
    start with the name of the package of the translation library, and a
    prefix would take them along.

    A file that carries no name of a package belongs to the package of the
    directory it sits in, such as the script that generates the project file
    of the translation tools.
    """
    cmake_root = cmake_package_dir(root)
    files: list[Path] = []
    for path in cmake_root.rglob("*.cmake"):
        if not path.is_file():
            continue
        if package_name_of(path) == name:
            files.append(path)
            continue
        if package_name_of(path) is None and path.parent.name == name:
            files.append(path)
    return files


def package_targets_of(files: list[Path]) -> set[str]:
    """Return the targets that a component package creates."""
    targets: set[str] = set()
    for path in files:
        if not is_targets_file(path):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        targets.update(ADDED_TARGET_PATTERN.findall(text))
    return targets


def is_targets_file(path: Path) -> bool:
    """Whether a file describes the targets of a component package."""
    return path.name.startswith("Qt6") and "Targets" in path.name and path.name.endswith(".cmake")


def package_libraries_of(files: list[Path]) -> set[str]:
    """Return the import libraries that a component package names."""
    libraries: set[str] = set()
    for path in files:
        if not is_targets_file(path):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for match in IMPORTED_LOCATION_PATTERN.finditer(text):
            libraries.add(match.group(1))
    return libraries


def package_runtime_of(files: list[Path]) -> set[str]:
    """Return the runtime libraries that a component package names."""
    libraries: set[str] = set()
    for path in files:
        if not is_targets_file(path):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for match in RUNTIME_LOCATION_PATTERN.finditer(text):
            libraries.add(match.group(1))
    return libraries


def package_dependencies_of(files: list[Path]) -> set[str]:
    """Return the component packages that a package depends on."""
    dependencies: set[str] = set()
    for path in files:
        if "Dependencies" not in path.name:
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for pattern in (TARGET_DEPS_PATTERN, TOOL_DEPS_PATTERN):
            for match in pattern.finditer(text):
                for item in match.group(1).split(";"):
                    item = item.strip().replace("\\", "")
                    if item and not item[0].isdigit():
                        dependencies.add(item)
    return dependencies


def package_linked_targets_of(files: list[Path]) -> set[str]:
    """Return the targets that a package links against."""
    targets: set[str] = set()
    for path in files:
        if not is_targets_file(path):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for match in LINKED_TARGET_PATTERN.finditer(text):
            targets.update(re.findall(r"Qt6::([A-Za-z0-9_]+)", match.group(1)))
    return targets


def required_packages(root: Path, components: list[str]) -> set[str]:
    """Return the component packages that a build of these components needs.

    The closure starts at the packages of the requested components and follows
    five kinds of edge:

      * the component packages a package depends on, which its dependencies
        file names;
      * the tool packages a package depends on, which the same file names;
      * the packages whose targets a package links against, which the targets
        file names;
      * the plugin packages that live in the directory of a package, because
        Qt loads every one of them through a glob;
      * the packages whose runtime library a package loads, which the import
        table of that library names.

    The third edge matters because the umbrella package holds targets that no
    component package depends on. Qt6::Platform is one of them, and Qt6Core
    links against it.

    The fourth edge matters because the plugins of a component are not
    optional. Qt loads the plugin packages of a component through a glob
    over the files that name them, so a plugin package that goes away takes
    the configuration of the build with it, whatever the build asks of it.

    The fifth edge matters because a plugin package does not declare what it
    loads. The icon engine plugin of the GUI module loads the SVG library,
    and the plugin package names no dependency at all, so only the import
    table of the plugin tells that the SVG module has to stay.
    """
    index = package_index(root)
    if not index:
        return set()

    # The owner of every target, so that a link can be followed.
    owner_of: dict[str, str] = {}
    for name, files in index.items():
        for target in package_targets_of(files):
            owner_of.setdefault(target, name)

    # The owner of every runtime library, so that a load can be followed. The
    # import table of a library names the file, not the path of the file, so
    # the key of the map is the name.
    library_owner: dict[str, str] = {}
    for name, files in index.items():
        for relative in package_runtime_of(files):
            library_owner.setdefault(Path(relative).name, name)

    required = {UMBRELLA_PACKAGE}
    pending = [UMBRELLA_PACKAGE]
    for component in components:
        name = f"Qt6{component}"
        if name in index:
            if name not in required:
                required.add(name)
                pending.append(name)
        else:
            print(f"[WARN] the tree has no component package for {component}", file=sys.stderr)

    while pending:
        name = pending.pop()
        files = index.get(name, [])
        for dependency in package_dependencies_of(files):
            if dependency in index and dependency not in required:
                required.add(dependency)
                pending.append(dependency)
        for target in package_linked_targets_of(files):
            owner = owner_of.get(target)
            if owner is None or owner in required:
                continue
            required.add(owner)
            pending.append(owner)
        # The plugin packages of the component. They live in the directory of
        # the component, and Qt loads every one of them.
        for plugin in plugin_packages_of(root, name):
            if plugin in required:
                continue
            required.add(plugin)
            pending.append(plugin)
        # The runtime library of the package loads the libraries of the
        # components it is built on. Those have to stay as well.
        for relative in package_runtime_of(files):
            path = root / relative
            if not path.is_file():
                continue
            for loaded in pe_imported_libraries(path):
                owner = library_owner.get(loaded)
                if owner is None or owner in required:
                    continue
                required.add(owner)
                pending.append(owner)
    return required


def plugin_packages_of(root: Path, component: str) -> set[str]:
    """Return the plugin packages that live in the directory of a component.

    Qt loads the plugin packages of a component through a glob over the
    files that name them, so every one of them has to stay: a plugin package
    that goes away stops the configuration of the build.
    """
    cmake_root = cmake_package_dir(root)
    directory = cmake_root / component
    if not directory.is_dir():
        return set()
    plugins: set[str] = set()
    for path in directory.glob("Qt6*PluginConfig.cmake"):
        name = path.name[: -len("Config.cmake")]
        if name:
            plugins.add(name)
    return plugins


def dropped_packages(root: Path, required: set[str]) -> set[str]:
    """Return the component packages that a build never asks for."""
    index = package_index(root)
    return {name for name in index if name not in required}


def dropped_libraries(root: Path, dropped: set[str]) -> set[Path]:
    """Return the import libraries of the dropped component packages."""
    index = package_index(root)
    libraries: set[Path] = set()
    for name in dropped:
        for relative in package_libraries_of(index.get(name, [])):
            path = root / relative
            if path.is_file():
                libraries.add(path)
    return libraries


def dropped_runtime_libraries(root: Path, dropped: set[str]) -> set[Path]:
    """Return the runtime libraries of the dropped component packages.

    The runtime library of a component is named by the CMake package of that
    component, in the property that gives the location of the target. The
    file name of the library does not tell which package owns it: the SDK
    ships Qt6OpenGLWidgets.dll next to Qt6OpenGLWidgetsPrivate, and the
    package names both.
    """
    index = package_index(root)
    libraries: set[Path] = set()
    for name in dropped:
        for relative in package_runtime_of(index.get(name, [])):
            path = root / relative
            if path.is_file():
                libraries.add(path)
    return libraries


def dropped_plugins(root: Path, dropped: set[str],
                    runtime_libraries: set[Path]) -> set[Path]:
    """Return the runtime plugins that the dropped components take with them.

    A plugin is a shared library of its own, and it loads the library of its
    component at run time. A plugin of a component that a build never asks for
    is of no use, and a plugin that loads a library that the trimmed tree does
    not hold cannot work at all: the runtime of the build would fail to load
    it.

    The dependency is read from the import table of the plugin, because the
    name of a plugin says nothing about what it loads: qsvgicon.dll is a
    plugin of the icon engine directory, and it loads the SVG library.
    """
    plugins = root / "plugins"
    if not plugins.is_dir():
        return set()
    gone = {path.name for path in runtime_libraries}
    paths: set[Path] = set()
    for path in plugins.rglob("*.dll"):
        imported = pe_imported_libraries(path)
        if imported & gone:
            paths.add(path)
    return paths


def dropped_qml_modules(root: Path, runtime_libraries: set[Path]) -> set[Path]:
    """Conservatively keep QML modules until their full closure is verified.

    A directory without DLLs can still contain QML-only modules. Likewise,
    a single DLL depending on a removed library does not prove that its
    sibling modules are unused. PE inspection also cannot establish the
    dependencies of macOS frameworks or static plugins.
    """
    return set()


def dropped_tools(root: Path, runtime_libraries: set[Path]) -> set[Path]:
    """Return the build tools of the dropped component packages.

    A build tool of a component that a build never asks for is of no use. The
    tool loads the library of its component, and the trimmed tree does not
    hold that library, so the tool cannot run.

    The dependency is read from the import table of the tool, because the
    name of a tool says nothing about what it loads: qmlls.exe loads the QML
    language server library, and the name of neither mentions the other.
    """
    bin = root / "bin"
    if not bin.is_dir():
        return set()
    gone = {path.name for path in runtime_libraries}
    paths: set[Path] = set()
    for path in bin.iterdir():
        if not path.is_file():
            continue
        if pe_imported_libraries(path) & gone:
            paths.add(path)
    return paths


def variant_owner(variant: Path) -> str:
    """Return the name of the component package that a variant file belongs to.

    The name of the file carries the name of the package. A plugin package
    lives in the directory of the component it belongs to, so the directory
    alone does not say who owns it.
    """
    name = variant.name
    for suffix in ("-debug.cmake", "-relwithdebinfo.cmake", "-release.cmake"):
        if name.endswith(suffix):
            return name[: -len(suffix)][: -len("Targets")]
    if name.endswith("Targets.cmake"):
        return name[: -len("Targets.cmake")]
    return name


def variant_files(root: Path) -> dict[Path, set[Path]]:
    """Map every CMake variant file to the files it names.

    A variant file describes one configuration of one component and names the
    libraries of that configuration. The CMake package checks that every file
    it names exists, even when only the release configuration is built.
    """
    cmake_root = cmake_package_dir(root)
    if not cmake_root.is_dir():
        return {}
    named: dict[Path, set[Path]] = {}
    for variant in cmake_root.rglob("*Targets-*.cmake"):
        if not variant.is_file():
            continue
        text = variant.read_text(encoding="utf-8", errors="replace")
        files: set[Path] = set()
        for match in IMPORTED_LOCATION_PATTERN.finditer(text):
            files.add(root / match.group(1))
        named[variant] = files
    return named


def debug_variant_files(root: Path) -> set[Path]:
    """Return the CMake files that describe the debug variant of a component."""
    cmake_root = cmake_package_dir(root)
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


def debug_runtime_libraries(root: Path) -> set[Path]:
    """Return the runtime libraries that are debug builds.

    This identifies files importing a known debug C runtime; it does not
    establish whether every other file is a release build. For example,
    Qt6Guid.dll is the debug variant of Qt6Gui.dll in the inspected SDK.

    Runtime plugins can also import the debug runtime and live outside bin.
    """
    libraries: set[Path] = set()
    for directory in (root / "bin", root / "plugins", root / "qml"):
        if not directory.is_dir():
            continue
        for path in directory.rglob("*.dll"):
            if links_debug_crt(path):
                libraries.add(path)
    return libraries


def debug_tools(root: Path) -> set[Path]:
    """Return the build tools that are debug builds.

    A debug build of a build tool links against the debug build of the C
    runtime as well, and the tools are programs rather than libraries, so
    the import table of the program answers the same question.
    """
    runtime = root / "bin"
    if not runtime.is_dir():
        return set()
    tools: set[Path] = set()
    for path in runtime.glob("*.exe"):
        if links_debug_crt(path):
            tools.add(path)
    return tools


def should_drop(path: Path, root: Path, debug_only: set[Path],
                dropped_paths: set[Path]) -> bool:
    """Whether the file has no place in the trimmed tree.

    The debug_only set holds the libraries that only the debug CMake variants
    name. They leave together with those variants, because the CMake package
    checks that every file it names exists.

    The dropped_paths set holds the files of the component packages that a
    build never asks for.
    """
    relative = path.relative_to(root)
    parts = relative.parts
    if parts and parts[0] in DROP_DIRECTORIES:
        return True
    if path in debug_only:
        return True
    if path in dropped_paths:
        return True
    if parts and parts[0] == "lib":
        if is_debug_artefact(path):
            return True
    if len(parts) == 2 and parts[0] == "bin" and parts[1] == "Debug":
        return True
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source")
    parser.add_argument("destination")
    parser.add_argument("--platform", default="windows-amd64")
    parser.add_argument(
        "--components",
        nargs="+",
        default=list(DEFAULT_COMPONENTS),
        help="the Qt components a build asks for",
    )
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

    # The component packages a build never asks for leave as a whole.
    required = required_packages(source, args.components)
    dropped = dropped_packages(source, required)
    print(f"keeping {len(required)} component packages, dropping {len(dropped)}")

    # The files of the dropped packages leave with them.
    dropped_paths: set[Path] = set()
    for name in dropped:
        # A plugin package lives in the directory of the component it belongs
        # to, so the files are found by their name and not by their place.
        for path in package_files(source, name):
            dropped_paths.add(path)
        # A package that has a directory of its own leaves the directory as
        # well, so that no empty shell is left behind.
        directory = cmake_package_dir(source) / name
        if directory.is_dir():
            dropped_paths.add(directory)
    dropped_paths |= dropped_libraries(source, dropped)
    runtime_libraries = dropped_runtime_libraries(source, dropped)
    dropped_paths |= runtime_libraries
    dropped_paths |= dropped_plugins(source, dropped, runtime_libraries)
    dropped_paths |= dropped_qml_modules(source, runtime_libraries)
    dropped_paths |= dropped_tools(source, runtime_libraries)

    # The variant files of the dropped packages leave with them as well: they
    # name the libraries of the dropped components.
    for variant, files in variant_files(source).items():
        if variant_owner(variant) in dropped:
            dropped_paths.add(variant)
            dropped_paths |= files

    # The debug CMake variants and the libraries only they name leave together.
    debug_variants = debug_variant_files(source)
    debug_only = debug_artefacts(source)

    # The debug build of the C runtime tells a debug build from a release
    # build, whatever the file is called.
    debug_runtime = debug_runtime_libraries(source)
    debug_tool_set = debug_tools(source)

    kept = 0
    dropped_count = 0
    for path in sorted(source.rglob("*")):
        relative = path.relative_to(source)
        if path in debug_variants or path in debug_runtime or path in debug_tool_set:
            dropped_count += 1
            continue
        # A directory that goes takes its content with it. The content is not
        # named one by one, because a module directory holds the style files
        # and the type descriptions of a component as well as its library.
        if any(parent in dropped_paths for parent in path.parents if parent != source):
            dropped_count += 1
            continue
        if should_drop(path, source, debug_only, dropped_paths):
            dropped_count += 1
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

    print(f"kept {kept} files, dropped {dropped_count}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
