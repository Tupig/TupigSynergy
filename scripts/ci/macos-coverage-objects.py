#!/usr/bin/env python3
"""Create a self-contained, per-object macOS native coverage evidence set."""
# SPDX-License-Identifier: MIT
import argparse
import gzip
import hashlib
import json
from collections import defaultdict
from pathlib import Path
import subprocess
import sys
from xml.etree import ElementTree


def run(*command, text=True, **kwargs):
    return subprocess.run(command, check=True, capture_output=True, text=text, timeout=120, **kwargs)


def digest(path):
    sha = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            sha.update(chunk)
    return sha.hexdigest()


def parse_lcov(body, root, sources):
    lines = {}
    source = None
    for row in body.splitlines():
        if row.startswith("SF:"):
            candidate = Path(row[3:]).resolve()
            try:
                relative = candidate.relative_to(root).as_posix()
            except ValueError:
                source = None
            else:
                source = relative if relative in sources else None
        elif source and row.startswith("DA:"):
            number, count, *_ = row[3:].split(",")
            lines[(source, int(number))] = int(count)
        elif row == "end_of_record":
            source = None
    return lines


def write_lcov(path, records):
    by_source = defaultdict(list)
    for (source, line), count in records.items():
        by_source[source].append((line, count))
    with path.open("w", encoding="utf-8") as stream:
        for source in sorted(by_source):
            stream.write(f"SF:{source}\n")
            for line, count in sorted(by_source[source]):
                stream.write(f"DA:{line},{count}\n")
            stream.write("end_of_record\n")


def zero_profile(profdata, raw, output):
    dense = output / "dense.profdata"
    run(profdata, "merge", "-o", str(dense), *(str(path) for path in raw))
    records = run(profdata, "merge", "--text", "-o", "-", str(dense)).stdout.strip().split("\n\n")
    zero = []
    for record in records:
        rows = record.splitlines()
        if len(rows) < 7 or rows[1::2][:3] != ["# Func Hash:", "# Num Counters:", "# Counter Values:"]:
            raise ValueError("unsupported LLVM instrumentation record")
        count = int(rows[4])
        if len(rows) != 6 + count:
            raise ValueError("unexpected LLVM instrumentation counter shape")
        zero.append("\n".join(rows[:6] + ["0"] * count))
    text = output / "zero.proftext"
    text.write_text("\n\n".join(zero) + "\n", encoding="utf-8")
    profile = output / "zero.profdata"
    run(profdata, "merge", "-o", str(profile), str(text))
    return profile, len(zero)


def empty_profile_sentinel(profdata, output):
    symbol = "__tupig_coverage_empty_sentinel_not_a_product_symbol__"
    text = output / "empty-sentinel.proftext"
    text.write_text(f"{symbol}\n# Func Hash:\n0\n# Num Counters:\n1\n# Counter Values:\n0\n", encoding="ascii")
    profile = output / "empty-sentinel.profdata"
    run(profdata, "merge", "-o", str(profile), str(text))
    return profile, symbol


def source_by_object(root, build):
    commands = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    sources = {}
    for entry in commands:
        output = entry.get("output")
        if not output:
            continue
        object_path = Path(output)
        if not object_path.is_absolute():
            object_path = (Path(entry.get("directory", build)) / object_path).resolve()
        source = Path(entry["file"])
        if not source.is_absolute():
            source = Path(entry.get("directory", build)) / source
        source = source.resolve()
        try:
            label = source.relative_to(root).as_posix()
        except ValueError:
            try:
                label = "<generated>/" + source.relative_to(build).as_posix()
            except ValueError:
                label = "<external>"
        prior = sources.get(object_path)
        if prior and prior != label:
            raise ValueError(f"one object maps to multiple sources: {object_path}")
        sources[object_path] = label
    return sources


def objects_from_build_tree(build, source_labels):
    objects = {}
    for domain in ("src/apps", "src/lib"):
        directory = build / domain
        if not directory.is_dir():
            raise ValueError(f"missing production build directory: {directory}")
        for object_path in directory.rglob("*.o"):
            if object_path.is_file() and not object_path.is_symlink():
                resolved = object_path.resolve()
                objects[resolved] = source_labels.get(resolved, "<not-in-compile-commands>")
    if not objects:
        raise ValueError("no first-party production objects found")
    return objects


def has_mapping_section(objdump, object_path):
    sections = run(objdump, "--section-headers", str(object_path)).stdout
    return "__llvm_covmap" in sections, sections


def junit_counts(path):
    counts = defaultdict(int)
    for node in ElementTree.parse(path).iter("testcase"):
        if node.find("failure") is not None or node.find("error") is not None:
            state = "failed"
        else:
            state = node.get("status", "run")
        counts[state] += 1
    if counts.get("failed"):
        raise ValueError("CTest JUnit reports failures")
    return dict(sorted(counts.items()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "build", "coverage"):
        parser.add_argument("--" + name, type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--profdata", required=True)
    parser.add_argument("--cov", required=True)
    parser.add_argument("--objdump", required=True)
    args = parser.parse_args()
    root, build, coverage = args.root, args.build, args.coverage
    if not (root / ".git").exists() or not (coverage / "ctest.xml").is_file():
        raise ValueError("the checkout and successful CTest JUnit output are required")
    if run("git", "-C", str(root), "status", "--porcelain=v1", "--untracked-files=no").stdout:
        raise ValueError("coverage checkout has tracked modifications")
    head, tree = run("git", "-C", str(root), "rev-parse", "HEAD", "HEAD^{tree}").stdout.splitlines()
    sources = set(run("git", "-C", str(root), "ls-tree", "-r", "--name-only", head, "src/apps", "src/lib").stdout.splitlines())
    objects = objects_from_build_tree(build, source_by_object(root, build))
    raw = sorted((coverage / "profiles").glob("*.profraw"))
    if not raw or any(path.stat().st_size == 0 for path in raw):
        raise ValueError("nonempty raw profiles are required")
    merged = coverage / "merged.profdata"
    run(args.profdata, "merge", "-sparse", "-o", str(merged), *(str(path) for path in raw))
    zero, shapes = zero_profile(args.profdata, raw, coverage)
    empty, empty_symbol = empty_profile_sentinel(args.profdata, coverage)
    object_dir = coverage / "object-lcov"
    object_dir.mkdir(exist_ok=True)
    aggregate_empty, aggregate_zero, aggregate_executed, per_object = {}, {}, {}, []
    for index, (object_path, source) in enumerate(sorted(objects.items(), key=lambda value: str(value[0]))):
        name = f"{index:04d}-{hashlib.sha256(str(object_path).encode()).hexdigest()[:16]}"
        directory = object_dir / name
        directory.mkdir()
        mapped, section_headers = has_mapping_section(args.objdump, object_path)
        (directory / "section-headers.txt").write_text(section_headers, encoding="utf-8")
        result = {"source": source, "object": str(object_path.relative_to(build)), "sha256": digest(object_path),
                  "has_llvm_covmap": mapped}
        if not mapped:
            result["mapping_state"] = "no-executable-mapping-section"
            per_object.append(result)
            continue
        result["mapping_state"] = "mapped"
        for label, profile in (("empty", empty), ("zero", zero), ("executed", merged)):
            command = [args.cov, "export", "--format=lcov", f"-object={object_path}"]
            command.append(f"-instr-profile={profile}")
            completed = subprocess.run(command, capture_output=True, text=True, timeout=120)
            (directory / f"{label}.lcov").write_text(completed.stdout, encoding="utf-8")
            (directory / f"{label}.stderr.txt").write_text(completed.stderr, encoding="utf-8")
            if completed.returncode:
                raise ValueError(f"llvm-cov {label} failed for {object_path}: {completed.stderr}")
            mapped = parse_lcov(completed.stdout, root, sources)
            result[label + "_line_records"] = len(mapped)
            target = {"empty": aggregate_empty, "zero": aggregate_zero, "executed": aggregate_executed}[label]
            for key, count in mapped.items():
                target[key] = max(target.get(key, 0), count)
        per_object.append(result)
    denominator = set(aggregate_empty) | set(aggregate_zero) | set(aggregate_executed)
    if not denominator:
        raise ValueError("no mapped first-party executable source lines")
    hit = {key for key, count in aggregate_executed.items() if count > 0}
    uncovered = defaultdict(list)
    for source, line in sorted(denominator - hit):
        uncovered[source].append(line)
    zero_records = {key: 0 for key in denominator}
    executed_records = {key: aggregate_executed.get(key, 0) for key in denominator}
    write_lcov(coverage / "coverage-zero.lcov", zero_records)
    write_lcov(coverage / "coverage-executed.lcov", executed_records)
    (coverage / "uncovered-lines.json").write_text(json.dumps(uncovered, indent=2) + "\n", encoding="utf-8")
    (coverage / "objects.json").write_text(json.dumps(per_object, indent=2) + "\n", encoding="utf-8")
    raw_hashes = {path.name: digest(path) for path in raw}
    (coverage / "raw-sha256.json").write_text(json.dumps(raw_hashes, indent=2) + "\n", encoding="utf-8")
    mac = {key for key in denominator if key[0].startswith("src/lib/platform/macos/")}
    totals = lambda keys: {"covered": len(keys & hit), "total": len(keys), "percent": 100 * len(keys & hit) / len(keys), "additional_for_98pct": max(0, (98 * len(keys) + 99) // 100 - len(keys & hit))}
    unmapped = [item for item in per_object if not item["has_llvm_covmap"]]
    summary = {"source": head, "tree": tree, "ctest": junit_counts(coverage / "ctest.xml"),
               "objects": len(per_object), "objects_with_mapping": len(per_object) - len(unmapped),
               "objects_without_mapping": unmapped, "raw_profiles": len(raw), "profile_sha256": digest(merged),
               "zero_profile_sha256": digest(zero), "zero_profile_shapes": shapes,
               "empty_profile_sentinel": empty_symbol, "empty_profile_sha256": digest(empty),
               "lines_including_execution_only": totals(denominator), "macos_platform_lines": totals(mac),
               "execution_only_lines": len(set(aggregate_executed) - set(aggregate_empty) - set(aggregate_zero)),
               "scope": "Every .o below build/src/apps and build/src/lib is inspected with llvm-objdump. Objects without __llvm_covmap are listed explicitly. For mapped objects, the first-party denominator is the union of empty-profile, shaped-zero-profile and executed LLVM LCOV records; generated, third-party and test-only source locations are excluded only while interpreting LCOV source paths.",
               "artifacts": {name: digest(coverage / name) for name in ("coverage-zero.lcov", "coverage-executed.lcov", "objects.json", "uncovered-lines.json", "raw-sha256.json", "entry-tests.json")}}
    (coverage / "coverage-summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    with gzip.open(coverage / "object-maps.jsonl.gz", "wt", encoding="utf-8", compresslevel=9) as stream:
        for item in per_object:
            stream.write(json.dumps(item, sort_keys=True) + "\n")
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"coverage evidence failed: {error}", file=sys.stderr)
        raise SystemExit(1)
