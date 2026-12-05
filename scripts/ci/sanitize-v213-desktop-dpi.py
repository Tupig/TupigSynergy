"""Publish only a fixed, validated summary of the v2.1.13 desktop probe."""

import json
from pathlib import Path
import re
import sys


CORE_SHA256 = "78bd720063909742622c2c57468a6a2fbf357b63eba4511ec13b81ef5a0fe54b"
CAPTURE_LIMIT = 64 * 1024
OBSERVATION_FIELDS = {
    "passed": bool,
    "core_sha256": str,
    "listener_ready": bool,
    "listener_unexpected": bool,
    "process_identity": bool,
    "process_unique": bool,
    "dpi_query_available": bool,
    "dpi_context": str,
    "dpi_warning": bool,
    "stdout_bytes": int,
    "stderr_bytes": int,
    "output_truncated": bool,
    "capture_read_failed": bool,
    "graceful_stop": bool,
    "forced_cleanup": bool,
    "exit_code": int,
    "listener_removed": bool,
}
DPI_CONTEXTS = {"unavailable", "unknown", "Unaware", "System", "PerMonitor", "PerMonitorV2"}
SCENARIOS = {
    "pass",
    "failure preflight",
    "failure install",
    "failure payload",
    "failure desktop_preflight",
    "failure desktop_probe",
    "failure uninstall",
    "failure uninstall_verify",
}
PREFLIGHT_FAILURES = {
    "os_not_windows_nt",
    "system_root_missing",
    "processor_architecture_not_amd64",
    "appdata_missing",
    "local_appdata_missing",
    "programdata_missing",
    "appdata_directory_present",
    "local_appdata_directory_present",
    "programdata_directory_present",
    "arp_entries_present",
    "synergy_core_process_present",
}
PREFLIGHT_EXIT_REASONS = re.compile(
    r"(?:elevation|service_query|arp_query|tasklist|process_match)_exit_[0-9]{1,10}"
)


def read_text(path: Path) -> str:
    if not path.is_file() or path.is_symlink():
        raise ValueError("unsafe evidence input")
    return path.read_text(encoding="utf-8")


def exit_code(path: Path) -> int:
    text = read_text(path).strip()
    if not re.fullmatch(r"(?:0|[1-9][0-9]{0,9})", text):
        raise ValueError("invalid installer exit code")
    value = int(text)
    if value > 0xFFFFFFFF:
        raise ValueError("installer exit code out of range")
    return value


def sanitize(evidence: Path) -> dict:
    if not evidence.is_dir() or evidence.is_symlink():
        raise ValueError("unsafe evidence directory")
    scenario = read_text(evidence / "scenario-result.txt").strip()
    if scenario not in SCENARIOS:
        raise ValueError("unexpected fixture stage")
    if scenario == "failure preflight":
        result = read_text(evidence / "preflight-result.txt").strip()
        prefix = "fail "
        if not result.startswith(prefix):
            raise ValueError("invalid preflight result")
        reason = result[len(prefix):]
        if reason not in PREFLIGHT_FAILURES and not PREFLIGHT_EXIT_REASONS.fullmatch(reason):
            raise ValueError("unexpected preflight reason")
        return {
            "phase": "v213-desktop-direct-core",
            "scenario": scenario,
            "preflight_failure": reason,
        }
    try:
        observation = json.loads(read_text(evidence / "desktop-observation.json"))
    except (json.JSONDecodeError, UnicodeDecodeError) as error:
        raise ValueError("invalid observation") from error
    if not isinstance(observation, dict) or set(observation) != set(OBSERVATION_FIELDS):
        raise ValueError("unexpected observation fields")
    if any(type(observation[key]) is not expected for key, expected in OBSERVATION_FIELDS.items()):
        raise ValueError("invalid observation types")
    if observation["core_sha256"] != CORE_SHA256:
        raise ValueError("unexpected core identity")
    if observation["dpi_context"] not in DPI_CONTEXTS:
        raise ValueError("unexpected dpi context")
    if any(not 0 <= observation[key] <= CAPTURE_LIMIT for key in ("stdout_bytes", "stderr_bytes")):
        raise ValueError("capture size out of range")
    if not 0 <= observation["exit_code"] <= 0xFFFFFFFF:
        raise ValueError("process exit code out of range")
    return {
        "phase": "v213-desktop-direct-core",
        "scenario": scenario,
        "msi_exit_codes": {
            "install": exit_code(evidence / "install-exit-code.txt"),
            "uninstall": exit_code(evidence / "uninstall-exit-code.txt"),
        },
        "observation": observation,
    }


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print("Usage: sanitize-v213-desktop-dpi.py <evidence-dir> <output-json>", file=sys.stderr)
        return 2
    evidence = Path(argv[1])
    output = Path(argv[2])
    try:
        result = sanitize(evidence)
        output.write_text(json.dumps(result, sort_keys=True) + "\n", encoding="ascii")
    except (OSError, ValueError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
