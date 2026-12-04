# SPDX-License-Identifier: MIT
"""Verify a redacted Windows core-role DPI evidence report from a disposable run."""
import argparse
import json
from pathlib import Path
import re
import sys


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def verify(report, source, package, image):
    for identity, length in ((source, 40), (package, 64), (image, 64)):
        require(isinstance(identity, str) and re.fullmatch(f"[0-9a-f]{{{length}}}", identity), "invalid expected identity")
    require(isinstance(report, dict) and set(report) == {"source", "package_sha256", "image_sha256", "modes"},
            "unexpected report fields")
    require((report["source"], report["package_sha256"], report["image_sha256"]) == (source, package, image),
            "report identity mismatch")
    modes = report["modes"]
    require(isinstance(modes, dict) and set(modes) == {"desktop", "service"}, "both modes are required")
    for role, mode in modes.items():
        verify_mode(role, mode, image)


def verify_mode(role, mode, image):
    fields = {"probe", "authenticated_start", "authenticated_stop", "startup_seen", "dpi_warning"}
    if role == "service":
        fields.add("service_launch_id_matched")
    require(isinstance(mode, dict) and set(mode) == fields, f"{role}: unexpected evidence fields")
    require(mode["authenticated_start"] is True and mode["authenticated_stop"] is True,
            f"{role}: authenticated lifecycle is incomplete")
    require(mode["startup_seen"] is True and mode["dpi_warning"] is False,
            f"{role}: clean startup log is missing")
    if role == "service":
        require(mode["service_launch_id_matched"] is True, "service: launch correlation did not match")
    probe = mode["probe"]
    require(isinstance(probe, dict) and set(probe) == {
        "pid", "parent_pid", "port", "image_sha256", "dpi_context", "exit_code", "listener_removed"
    }, f"{role}: unexpected process probe fields")
    for field, maximum in (("pid", 4294967295), ("parent_pid", 4294967295), ("port", 65535)):
        require(type(probe[field]) is int and 0 < probe[field] <= maximum, f"{role}: invalid process/port identity")
    require(probe["pid"] != probe["parent_pid"] and probe["image_sha256"] == image,
            f"{role}: unexpected core-role image identity")
    require(probe["dpi_context"] == "PerMonitorV2", f"{role}: runtime context is not PerMonitorV2")
    require(type(probe["exit_code"]) is int and probe["exit_code"] == 0 and probe["listener_removed"] is True,
            f"{role}: clean process and listener exit was not observed")


def assemble(desktop, service, source, package, image):
    modes = {}
    for role, fragment in (("desktop", desktop), ("service", service)):
        require(isinstance(fragment, dict) and set(fragment) == {"role", "evidence"} and fragment["role"] == role,
                f"{role}: wrong role fragment")
        modes[role] = fragment["evidence"]
    report = {"source": source, "package_sha256": package, "image_sha256": image, "modes": modes}
    verify(report, source, package, image)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("--service-fragment", type=Path, help="read report as the desktop fragment")
    parser.add_argument("--source", required=True)
    parser.add_argument("--package-sha256", required=True)
    parser.add_argument("--image-sha256", required=True)
    args = parser.parse_args()
    try:
        report = json.loads(args.report.read_text(encoding="utf-8"))
        service = json.loads(args.service_fragment.read_text(encoding="utf-8")) if args.service_fragment else None
    except (OSError, ValueError) as error:
        parser.exit(1, f"cannot read evidence ({type(error).__name__})\n")
    try:
        if args.service_fragment:
            report = assemble(report, service, args.source, args.package_sha256, args.image_sha256)
            print(json.dumps(report, indent=2))
        else:
            verify(report, args.source, args.package_sha256, args.image_sha256)
    except ValueError as error:
        parser.exit(1, f"{error}\n")
    print("PASS: identity-bound desktop and service DPI evidence", file=sys.stderr)


if __name__ == "__main__":
    main()
