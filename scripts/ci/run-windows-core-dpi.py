"""Run packaged DPI probes inside the disposable fresh MSI lifecycle."""

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import stat
import subprocess


TOOLS = ("WindowsCoreDpiDriver.exe", "WindowsCoreDpiProbe.exe")
DRIVER_FAILURES = {
    "arguments-or-platform", "authenticated-core-start", "authenticated-desktop-stop-client",
    "authenticated-service-log", "core-endpoint-preflight", "correlated-core-stop", "fixture-settings",
    "loopback-fixture", "native-observer-ready", "package-hash", "package-layout", "preexisting-service-input",
    "installed-filetail-arming", "installed-filetail-evidence",
    "runtime-evidence", "service-baseline-idle", "service-fixture-cleanup", "service-input-cleanup-unconfirmed",
    "service-input-digest", "service-input-root", "service-layout-stage", "service-stop-unconfirmed-inputs-retained",
    "service-recovery-negative", "service-recovery-repair", "service-recovery-runtime",
}
SERVICE_DIAGNOSTIC_KEYS = {
    "daemon_connection_failed", "process_starting_seen", "process_started_seen",
    "connection_listening_seen", "started_and_listening_seen", "process_started_current",
    "connection_listening_current", "core_error_seen", "filetail_any_line", "filetail_start",
    "log_scan_complete", "log_command_dispatched", "log_process_start_failed",
    "log_environment_failed", "log_core_ipc_failed", "log_core_start",
    "log_core_screen_bind_failed", "log_config_failed", "log_dpi_warning",
    "log_watchdog_request_rejected", "log_core_config_failed", "log_token_lookup_failed",
    "log_core_config_path_missing", "log_core_config_open_failed", "log_core_config_parse_failed",
    "log_token_duplicate_failed", "log_create_process_as_user_failed",
    "log_watchdog_outer_exception", "log_watchdog_child_exit",
    "native_sample_seen", "native_sample_failed", "native_child_seen",
    "native_listener_seen", "native_unexpected_listener_seen",
}

VERIFY = runpy.run_path(str(Path(__file__).with_name("verify-windows-core-dpi.py")))
REJECT_DUPLICATE_KEYS = VERIFY["reject_duplicate_keys"]


class FixtureFailure(ValueError):
    pass


def checked_path(path, kind):
    """Reject redirected components and require the expected file type."""
    for parent in reversed(path.parents):
        check_stat(parent, stat.S_ISDIR)
    return check_stat(path, kind)


def check_stat(path, kind):
    info = path.lstat()
    if not kind(info.st_mode) or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise FixtureFailure("unsafe-path")
    return info


def sha256(path):
    checked_path(path, stat.S_ISREG)
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def package_identity(build, package, install):
    if package.parent != build or package.suffix.lower() != ".msi":
        raise FixtureFailure("wrong-package-location")
    package_hash = sha256(package)
    audit = build / "package-verification" / package.name
    checked_path(audit / "dpi-runtime-inputs.txt", stat.S_ISREG)
    receipt = (audit / "dpi-runtime-inputs.txt").read_text(encoding="ascii").splitlines()
    payload = audit / "payload"
    checked_path(payload, stat.S_ISDIR)
    cores = list(payload.rglob("synergy-core.exe"))
    if len(cores) != 1 or cores[0].parent.name.lower() != "bin":
        raise FixtureFailure("unexpected-extracted-core")
    core_hash = sha256(cores[0])
    if receipt != [package_hash, core_hash]:
        raise FixtureFailure("package-audit-identity")
    if sha256(install / "bin/synergy-core.exe") != core_hash:
        raise FixtureFailure("installed-core-identity")
    checked_path(install / "bin/synergy.install", stat.S_ISREG)
    return package_hash, core_hash


def active_console_session():
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    active_session = kernel.WTSGetActiveConsoleSessionId
    active_session.restype = wintypes.DWORD
    process_session = kernel.ProcessIdToSessionId
    process_session.argtypes = [wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)]
    process_session.restype = wintypes.BOOL
    current = wintypes.DWORD()
    return bool(process_session(os.getpid(), ctypes.byref(current))
                and current.value not in (0, 0xFFFFFFFF) and current.value == active_session())


def source_revision():
    result = subprocess.run(["git", "rev-parse", "HEAD"], cwd=Path(__file__).resolve().parents[2],
                            capture_output=True, check=True, timeout=10)
    revision = result.stdout.decode("ascii").strip()
    if not re.fullmatch(r"[0-9a-f]{40}", revision):
        raise FixtureFailure("source-identity")
    return revision


def isolated_environment():
    system = Path(os.environ.get("SystemRoot", ""))
    if not system.is_absolute():
        raise FixtureFailure("system-root")
    checked_path(system / "System32", stat.S_ISDIR)
    windows_profile = {
        "ALLUSERSPROFILE", "APPDATA", "COMMONPROGRAMFILES", "COMPUTERNAME", "HOMEDRIVE", "HOMEPATH",
        "LOCALAPPDATA", "PROGRAMDATA", "PROGRAMFILES", "SYSTEMDRIVE", "SYSTEMROOT", "TEMP", "TMP",
        "USERDOMAIN", "USERNAME", "USERPROFILE", "WINDIR",
    }
    env = {name: value for name, value in os.environ.items() if name.upper() in windows_profile}
    env["PATH"] = f"{system / 'System32'};{system}"
    return env


def write_record(path, value):
    with path.open("x", encoding="ascii") as output:
        json.dump(value, output, indent=2, ensure_ascii=True)
        output.write("\n")


def stage_tool(source, destination, owned, expected):
    with source.open("rb") as original, destination.open("xb") as copy:
        identity = os.fstat(copy.fileno())
        owned.append((destination, identity))
        shutil.copyfileobj(original, copy)
    if sha256(destination) != expected:
        raise FixtureFailure("staged-tool-identity")


def remove_staged_tools(owned):
    removed = True
    for path, identity in reversed(owned):
        try:
            current = checked_path(path, stat.S_ISREG)
            if current.st_nlink != 1 or not os.path.samestat(current, identity):
                removed = False
                continue
            path.unlink()
        except (OSError, FixtureFailure):
            removed = False
    return removed


def observe(driver, role, core_hash, env, *, require_service_filetail=False):
    args = [driver, "--disposable", role, core_hash]
    if require_service_filetail and role in ("service", "service-recovery"):
        args.append("--require-service-filetail")
    result = subprocess.run(
        args, cwd=driver.parent, env=env,
        capture_output=True, timeout=120, check=False,
    )
    stages = sorted({
        line[7:].decode("ascii")
        for line in result.stderr.splitlines()
        if line.startswith(b"FAILED ") and line[7:].decode("ascii", errors="replace") in DRIVER_FAILURES
    })
    return result, stages


def parse_filetail_diagnostics(data):
    if len(data) > 4096:
        return None
    try:
        facts = json.loads(data.decode("ascii"), object_pairs_hook=REJECT_DUPLICATE_KEYS)
    except (ValueError, RecursionError):
        return None
    if (isinstance(facts, dict) and set(facts) == VERIFY["SERVICE_FILETAIL_FIELDS"]
            and all(type(value) is bool for value in facts.values())):
        return facts
    return None


def parse_service_diagnostics(data):
    if len(data) > 4096:
        return None
    try:
        record = json.loads(data.decode("ascii"), object_pairs_hook=REJECT_DUPLICATE_KEYS)
    except (ValueError, RecursionError):
        return None
    code_key = "create_process_as_user_error"
    if not isinstance(record, dict) or set(record) - {code_key} != SERVICE_DIAGNOSTIC_KEYS:
        return None
    if not all(type(record[key]) is bool for key in SERVICE_DIAGNOSTIC_KEYS):
        return None
    if code_key in record:
        code = record[code_key]
        if type(code) is not int or not 0 <= code <= 0xFFFFFFFF or not record["log_create_process_as_user_failed"]:
            return None
    return record


def parse_service_recovery_evidence(data):
    if len(data) > 4096:
        return None
    try:
        evidence = json.loads(data.decode("ascii"), object_pairs_hook=REJECT_DUPLICATE_KEYS)
    except (ValueError, RecursionError):
        return None
    if (isinstance(evidence, dict) and set(evidence) == VERIFY["SERVICE_RECOVERY_FIELDS"]
            and all(type(value) is bool for value in evidence.values())):
        return evidence
    return None


def run_fixture(build, package, install, evidence, *, require_service_filetail=False, service_recovery=False):
    checked_path(evidence.parent, stat.S_ISDIR)
    evidence.mkdir()
    owned = []
    stage = "preflight"
    diagnostics = {"stage": stage, "roles": {}}
    report = None
    try:
        if not active_console_session():
            raise FixtureFailure("active-console-required")
        env = isolated_environment()
        source = source_revision()
        msi_hash, core_hash = package_identity(build, package, install)
        bin_dir = install / "bin"
        tools = build / "src/unittests/platform"
        hashes = {name: sha256(tools / name) for name in TOOLS}
        if any(os.path.lexists(bin_dir / name) for name in TOOLS):
            raise FixtureFailure("staged-destination-occupied")
        write_record(evidence / "identities.json", {
            "source": source, "package_sha256": msi_hash, "core_sha256": core_hash, "tools_sha256": hashes,
        })
        stage = "stage-tools"
        for name in TOOLS:
            stage_tool(tools / name, bin_dir / name, owned, hashes[name])
        fragments = {}
        for role in ("desktop", "service") + (("service-recovery",) if service_recovery else ()):
            stage = role
            result, stages = observe(bin_dir / TOOLS[0], role, core_hash, env,
                                     require_service_filetail=require_service_filetail or role == "service-recovery")
            diagnostics["roles"][role] = {"exit_code": result.returncode, "driver_stages": stages}
            if result.returncode:
                if role == "service" and require_service_filetail:
                    facts = parse_filetail_diagnostics(result.stdout)
                    if facts is not None:
                        diagnostics["roles"][role]["filetail_diagnostics"] = facts
                elif role == "service" and "authenticated-core-start" in stages:
                    facts = parse_service_diagnostics(result.stdout)
                    if facts is not None:
                        diagnostics["roles"][role]["start_diagnostics"] = facts
                elif role == "service-recovery":
                    facts = parse_service_recovery_evidence(result.stdout)
                    if facts is not None:
                        diagnostics["roles"][role]["recovery_diagnostics"] = facts
                raise FixtureFailure("driver-exit")
            fragment = json.loads(result.stdout, object_pairs_hook=REJECT_DUPLICATE_KEYS)
            if not isinstance(fragment, dict) or set(fragment) != {"role", "evidence"} or fragment["role"] != role:
                raise FixtureFailure("wrong-role-fragment")
            if role == "service-recovery":
                VERIFY["verify_service_recovery"](fragment["evidence"])
            else:
                VERIFY["verify_mode"](role, fragment["evidence"], core_hash,
                                      require_service_filetail=require_service_filetail)
            if role != "service-recovery":
                write_record(evidence / f"{role}.json", fragment)
            fragments[role] = fragment
        stage = "assemble"
        report = VERIFY["assemble"](fragments["desktop"], fragments["service"], source, msi_hash, core_hash,
                                    require_service_filetail=require_service_filetail,
                                    service_recovery=fragments.get("service-recovery"))
    except FixtureFailure as error:
        diagnostics["failure"] = str(error)
    except subprocess.TimeoutExpired:
        diagnostics["failure"] = "timeout"
    except (OSError, subprocess.SubprocessError, ValueError):
        diagnostics["failure"] = "invalid-or-unavailable-evidence"
    finally:
        diagnostics["stage"] = stage
        diagnostics["tools_removed"] = remove_staged_tools(owned)
        if not diagnostics["tools_removed"]:
            diagnostics["failure"] = "staged-tool-cleanup"
        write_record(evidence / "status.json", diagnostics)
    if report is None or "failure" in diagnostics:
        return False
    write_record(evidence / "report.json", report)
    if require_service_filetail:
        write_record(evidence / "service-filetail.json", report["modes"]["service"]["service_filetail"])
    if service_recovery:
        write_record(evidence / "service-recovery.json", report["service_recovery"])
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("build", "package", "install", "evidence"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--require-service-filetail", action="store_true")
    parser.add_argument("--service-recovery", action="store_true")
    args = parser.parse_args()
    if os.name != "nt" or not all(path.is_absolute() for path in (args.build, args.package, args.install, args.evidence)):
        parser.exit(1, "ERROR: Windows absolute paths required for DPI fixture.\n")
    try:
        passed = run_fixture(args.build, args.package, args.install, args.evidence,
                             require_service_filetail=args.require_service_filetail,
                             service_recovery=args.service_recovery)
    except (OSError, ValueError):
        passed = False
    if not passed:
        parser.exit(1, "ERROR: Packaged DPI runtime verification failed. See the sanitized fixture status.\n")
    print("PASS: identity-bound desktop and service packaged DPI runtime")


if __name__ == "__main__":
    main()
