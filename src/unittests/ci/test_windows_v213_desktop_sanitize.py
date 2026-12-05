"""Contract tests for the public v2.1.13 desktop-DPI snapshot summary."""

import importlib.util
import json
from pathlib import Path
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
SCRIPT = ROOT / "scripts/ci/sanitize-v213-desktop-dpi.py"


def sanitizer_module():
    if not SCRIPT.is_file():
        raise AssertionError("sanitizer script missing")
    spec = importlib.util.spec_from_file_location("sanitize_v213_desktop_dpi", SCRIPT)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class V213DesktopDpiSanitizerTests(unittest.TestCase):
    def write_evidence(self, directory, observation):
        (directory / "desktop-observation.json").write_text(json.dumps(observation), encoding="utf-8")
        (directory / "install-exit-code.txt").write_text("0\n", encoding="ascii")
        (directory / "uninstall-exit-code.txt").write_text("0\n", encoding="ascii")
        (directory / "scenario-result.txt").write_text("pass\n", encoding="ascii")

    def test_sanitizes_only_allowlisted_fields_and_fixed_phase(self):
        sanitizer = sanitizer_module()
        observation = {
            "passed": True,
            "core_sha256": "78bd720063909742622c2c57468a6a2fbf357b63eba4511ec13b81ef5a0fe54b",
            "listener_ready": True,
            "listener_unexpected": False,
            "process_identity": True,
            "process_unique": True,
            "dpi_query_available": True,
            "dpi_context": "PerMonitor",
            "dpi_warning": True,
            "stdout_bytes": 12,
            "stderr_bytes": 34,
            "output_truncated": False,
            "capture_read_failed": False,
            "graceful_stop": True,
            "forced_cleanup": False,
            "exit_code": 0,
            "listener_removed": True,
        }
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            self.write_evidence(directory, observation)
            result = sanitizer.sanitize(directory)
        self.assertEqual(result["phase"], "v213-desktop-direct-core")
        self.assertEqual(result["scenario"], "pass")
        self.assertEqual(result["msi_exit_codes"], {"install": 0, "uninstall": 0})
        self.assertEqual(set(result), {"phase", "scenario", "msi_exit_codes", "observation"})
        self.assertEqual(result["observation"], observation)

    def test_sanitizes_an_exact_preflight_rejection_without_raw_paths(self):
        sanitizer = sanitizer_module()
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            (directory / "desktop-observation.json").write_text(
                "unexpected partial evidence", encoding="ascii"
            )
            (directory / "scenario-result.txt").write_text(
                "failure preflight\n", encoding="ascii"
            )
            (directory / "preflight-result.txt").write_text(
                "fail service_query_exit_1060\n", encoding="ascii"
            )
            result = sanitizer.sanitize(directory)
        self.assertEqual(
            result,
            {
                "phase": "v213-desktop-direct-core",
                "scenario": "failure preflight",
                "preflight_failure": "service_query_exit_1060",
            },
        )

    def test_rejects_an_unallowlisted_preflight_reason(self):
        sanitizer = sanitizer_module()
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            (directory / "scenario-result.txt").write_text(
                "failure preflight\n", encoding="ascii"
            )
            (directory / "preflight-result.txt").write_text(
                "fail C:\\\\Users\\\\runneradmin\\\\raw-path\n", encoding="ascii"
            )
            with self.assertRaises(ValueError):
                sanitizer.sanitize(directory)

    def test_rejects_unallowlisted_or_unbounded_evidence(self):
        sanitizer = sanitizer_module()
        observation = {
            "passed": False,
            "core_sha256": "78bd720063909742622c2c57468a6a2fbf357b63eba4511ec13b81ef5a0fe54b",
            "listener_ready": False,
            "listener_unexpected": False,
            "process_identity": False,
            "process_unique": False,
            "dpi_query_available": False,
            "dpi_context": "unavailable",
            "dpi_warning": False,
            "stdout_bytes": 65537,
            "stderr_bytes": 0,
            "output_truncated": True,
            "capture_read_failed": False,
            "graceful_stop": False,
            "forced_cleanup": True,
            "exit_code": 1,
            "listener_removed": True,
            "raw_output": "must never leave the host",
        }
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            self.write_evidence(directory, observation)
            with self.assertRaises(ValueError):
                sanitizer.sanitize(directory)


if __name__ == "__main__":
    unittest.main()
