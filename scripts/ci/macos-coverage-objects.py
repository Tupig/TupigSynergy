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


def objects_from_commands(root, build, sources):
    commands = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    objects = {}
    extensions = {".c", ".cc", ".cpp", ".cxx", ".m", ".mm"}
    for entry in commands:
        source = Path(entry["file"]).resolve()
        if source.suffix.lower() not in extensions:
            continue
        try:
            relative = source.relative_to(root).as_posix()
        except ValueError:
            continue
        if relative not in sources:
            continue
        output = entry.get("output")
        if not output:
            raise ValueError(f"compile command has no object output: {relative}")
        object_path = Path(output)
        if not object_path.is_absolute():
            object_path = (Path(entry.get("directory", build)) / object_path).resolve()
        if not object_path.is_file():
            raise ValueError(f"compiled product object is missing: {object_path}")
        prior = objects.get(object_path)
        if prior and prior != relative:
            raise ValueError(f"one object maps to multiple sources: {object_path}")
        objects[object_path] = relative
    if not objects:
        raise ValueError("no first-party production objects found")
    return objects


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
    args = parser.parse_args()
    root, build, coverage = args.root, args.build, args.coverage
    if not (root / ".git").exists() or not (coverage / "ctest.xml").is_file():
        raise ValueError("the checkout and successful CTest JUnit output are required")
    if run("git", "-C", str(root), "status", "--porcelain=v1", "--untracked-files=no").stdout:
        raise ValueError("coverage checkout has tracked modifications")
    head, tree = run("git", "-C", str(root), "rev-parse", "HEAD", "HEAD^{tree}").stdout.splitlines()
    sources = set(run("git", "-C", str(root), "ls-tree", "-r", "--name-only", head, "src/apps", "src/lib").stdout.splitlines())
    objects = objects_from_commands(root, build, sources)
    raw = sorted((coverage / "profiles").glob("*.profraw"))
    if not raw or any(path.stat().st_size == 0 for path in raw):
        raise ValueError("nonempty raw profiles are required")
    merged = coverage / "merged.profdata"
    run(args.profdata, "merge", "-sparse", "-o", str(merged), *(str(path) for path in raw))
    zero, shapes = zero_profile(args.profdata, raw, coverage)
    object_dir = coverage / "object-lcov"
    object_dir.mkdir(exist_ok=True)
    aggregate_zero, aggregate_executed, per_object = {}, {}, []
    for index, (object_path, source) in enumerate(sorted(objects.items(), key=lambda value: str(value[0]))):
        name = f"{index:04d}-{hashlib.sha256(str(object_path).encode()).hexdigest()[:16]}"
        directory = object_dir / name
        directory.mkdir()
        result = {"source": source, "object": str(object_path.relative_to(build)), "sha256": digest(object_path)}
        for label, profile in (("zero", zero), ("executed", merged)):
            command = [args.cov, "export", "--format=lcov", f"-object={object_path}", f"-instr-profile={profile}"]
            completed = subprocess.run(command, capture_output=True, text=True, timeout=120)
            (directory / f"{label}.lcov").write_text(completed.stdout, encoding="utf-8")
            (directory / f"{label}.stderr.txt").write_text(completed.stderr, encoding="utf-8")
            if completed.returncode:
                raise ValueError(f"llvm-cov {label} failed for {object_path}: {completed.stderr}")
            mapped = parse_lcov(completed.stdout, root, sources)
            result[label + "_line_records"] = len(mapped)
            target = aggregate_zero if label == "zero" else aggregate_executed
            for key, count in mapped.items():
                target[key] = max(target.get(key, 0), count)
        per_object.append(result)
    denominator = set(aggregate_zero) | set(aggregate_executed)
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
    summary = {"source": head, "tree": tree, "ctest": junit_counts(coverage / "ctest.xml"),
               "objects": len(per_object), "raw_profiles": len(raw), "profile_sha256": digest(merged),
               "zero_profile_sha256": digest(zero), "zero_profile_shapes": shapes,
               "lines_including_execution_only": totals(denominator), "macos_platform_lines": totals(mac),
               "execution_only_lines": len(set(aggregate_executed) - set(aggregate_zero)),
               "scope": "All native mapped first-party src/lib and src/apps lines in production C/C++/Objective-C/Objective-C++ compile commands. Generated code, third-party paths and test-only source are excluded by source identity; missing profiles remain zero.",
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
