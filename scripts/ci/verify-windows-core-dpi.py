# SPDX-License-Identifier: MIT
"""Verify a redacted Windows core DPI evidence report from a disposable run."""
import argparse
import json
from pathlib import Path
import re
import sys


SERVICE_FILETAIL_FIELDS = {
    "managed_directory", "owned_tail_armed", "raw_scan_complete", "raw_launch_anchor_matched", "raw_startup_once",
    "tail_startup_once", "core_forward_startup_once", "same_startup_record", "stop_ack_matches_anchor",
    "authenticated_start", "native_listener_exact", "authenticated_stop", "process_exited_cleanly", "listener_removed",
}

SERVICE_RECOVERY_FIELDS = {
    "negative_authenticated_request", "negative_native_child_seen", "negative_native_child_exited",
    "negative_listener_absent", "negative_gui_stopped", "negative_gui_disconnected",
    "negative_failure_config_parse", "negative_no_auth_or_acl_failure", "recovery_acl_preserved",
    "recovery_authenticated_start", "recovery_gui_started", "recovery_gui_listening",
    "recovery_native_listener_exact", "recovery_filetail_delivery", "recovery_authenticated_stop",
    "recovery_core_exit_cleanly", "recovery_listener_removed", "service_running_before_after",
    "service_installed_image", "service_owner_local_system", "owned_inputs_removed",
}


def reject_duplicate_keys(items):
    record = dict(items)
    if len(record) != len(items):
        raise ValueError("duplicate diagnostic key")
    return record


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def verify(report, source, package, core, *, require_service_filetail=False, require_service_recovery=False):
    for identity, length in ((source, 40), (package, 64), (core, 64)):
        require(isinstance(identity, str) and re.fullmatch(f"[0-9a-f]{{{length}}}", identity), "invalid expected identity")
    fields = {"source", "package_sha256", "core_sha256", "modes"}
    if require_service_recovery:
        fields.add("service_recovery")
    require(isinstance(report, dict) and set(report) == fields,
            "unexpected report fields")
    require((report["source"], report["package_sha256"], report["core_sha256"]) == (source, package, core),
            "report identity mismatch")
    modes = report["modes"]
    require(isinstance(modes, dict) and set(modes) == {"desktop", "service"}, "both modes are required")
    for role, mode in modes.items():
        verify_mode(role, mode, core, require_service_filetail=require_service_filetail)
    if require_service_recovery:
        verify_service_recovery(report["service_recovery"])


def verify_service_recovery(evidence):
    require(isinstance(evidence, dict) and set(evidence) == SERVICE_RECOVERY_FIELDS,
            "service recovery: unexpected evidence fields")
    require(all(value is True for value in evidence.values()), "service recovery: incomplete evidence")


def verify_mode(role, mode, core, *, require_service_filetail=False):
    fields = {"probe", "authenticated_start", "authenticated_stop", "startup_seen", "dpi_warning"}
    if role == "service":
        fields.add("service_launch_id_matched")
        if require_service_filetail:
            fields.add("service_filetail")
    require(isinstance(mode, dict) and set(mode) == fields, f"{role}: unexpected evidence fields")
    require(mode["authenticated_start"] is True and mode["authenticated_stop"] is True,
            f"{role}: authenticated lifecycle is incomplete")
    require(mode["startup_seen"] is True and mode["dpi_warning"] is False,
            f"{role}: clean startup log is missing")
    if role == "service":
        require(mode["service_launch_id_matched"] is True, "service: launch correlation did not match")
        if require_service_filetail:
            facts = mode["service_filetail"]
            require(isinstance(facts, dict) and set(facts) == SERVICE_FILETAIL_FIELDS,
                    "service: unexpected installed FileTail evidence")
            require(all(value is True for value in facts.values()), "service: incomplete installed FileTail evidence")
    probe = mode["probe"]
    require(isinstance(probe, dict) and set(probe) == {
        "pid", "parent_pid", "port", "image_sha256", "dpi_context", "exit_code", "listener_removed"
    }, f"{role}: unexpected process probe fields")
    for field, maximum in (("pid", 4294967295), ("parent_pid", 4294967295), ("port", 65535)):
        require(type(probe[field]) is int and 0 < probe[field] <= maximum, f"{role}: invalid process/port identity")
    require(probe["pid"] != probe["parent_pid"] and probe["image_sha256"] == core,
            f"{role}: unexpected core process identity")
    require(probe["dpi_context"] == "PerMonitorV2", f"{role}: runtime context is not PerMonitorV2")
    require(type(probe["exit_code"]) is int and probe["exit_code"] == 0 and probe["listener_removed"] is True,
            f"{role}: clean process and listener exit was not observed")


def assemble(desktop, service, source, package, core, *, require_service_filetail=False, service_recovery=None):
    modes = {}
    for role, fragment in (("desktop", desktop), ("service", service)):
        require(isinstance(fragment, dict) and set(fragment) == {"role", "evidence"} and fragment["role"] == role,
                f"{role}: wrong role fragment")
        modes[role] = fragment["evidence"]
    report = {"source": source, "package_sha256": package, "core_sha256": core, "modes": modes}
    if service_recovery is not None:
        require(isinstance(service_recovery, dict) and set(service_recovery) == {"role", "evidence"}
                and service_recovery["role"] == "service-recovery", "service recovery: wrong fragment")
        report["service_recovery"] = service_recovery["evidence"]
    verify(report, source, package, core, require_service_filetail=require_service_filetail,
           require_service_recovery=service_recovery is not None)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("--service-fragment", type=Path, help="read report as the desktop fragment")
    parser.add_argument("--require-service-filetail", action="store_true")
    parser.add_argument("--require-service-recovery", action="store_true")
    parser.add_argument("--source", required=True)
    parser.add_argument("--package-sha256", required=True)
    parser.add_argument("--core-sha256", required=True)
    args = parser.parse_args()
    try:
        report = json.loads(args.report.read_text(encoding="utf-8"), object_pairs_hook=reject_duplicate_keys)
        service = None
        if args.service_fragment:
            service = json.loads(args.service_fragment.read_text(encoding="utf-8"),
                                 object_pairs_hook=reject_duplicate_keys)
    except (OSError, ValueError) as error:
        parser.exit(1, f"cannot read evidence ({type(error).__name__})\n")
    try:
        if args.service_fragment:
            report = assemble(report, service, args.source, args.package_sha256, args.core_sha256,
                              require_service_filetail=args.require_service_filetail)
            print(json.dumps(report, indent=2))
        else:
            verify(report, args.source, args.package_sha256, args.core_sha256,
                   require_service_filetail=args.require_service_filetail,
                   require_service_recovery=args.require_service_recovery)
    except ValueError as error:
        parser.exit(1, f"{error}\n")
    print("PASS: identity-bound desktop and service DPI evidence", file=sys.stderr)


if __name__ == "__main__":
    main()
