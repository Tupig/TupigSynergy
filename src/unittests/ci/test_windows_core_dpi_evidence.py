# SPDX-License-Identifier: MIT
import copy
import importlib.util
from pathlib import Path
import unittest


SCRIPT = Path(__file__).resolve().parents[3] / "scripts/ci/verify-windows-core-dpi.py"
SPEC = importlib.util.spec_from_file_location("verify_windows_core_dpi", SCRIPT)
PROBE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PROBE)


def make_evidence():
    core = "3" * 64
    report = {"source": "1" * 40, "package_sha256": "2" * 64, "core_sha256": core, "modes": {}}
    for pid, parent, mode in ((308, 100, "desktop"), (456, 202, "service")):
        report["modes"][mode] = {
            "probe": {"pid": pid, "parent_pid": parent, "port": 43879,
                      "image_sha256": core, "dpi_context": "PerMonitorV2",
                      "exit_code": 0, "listener_removed": True},
            "authenticated_start": True,
            "authenticated_stop": True,
            "startup_seen": True,
            "dpi_warning": False,
        }
    report["modes"]["service"]["service_launch_id_matched"] = True
    return report


class WindowsCoreDpiEvidenceTests(unittest.TestCase):
    def test_accepts_complete_correlated_modes(self):
        PROBE.verify(make_evidence(), "1" * 40, "2" * 64, "3" * 64)

    def test_rejects_missing_modes_unconfirmed_lifecycle_and_wrong_context(self):
        genuine = make_evidence()
        for target, field, bad in (
            ("desktop", "dpi_context", "PerMonitor"),
            ("desktop", "image_sha256", "a" * 64),
            ("desktop", "listener_removed", False),
            ("desktop", "exit_code", 1),
            ("service", "dpi_warning", True),
            ("service", "startup_seen", False),
            ("service", "authenticated_start", False),
            ("service", "authenticated_stop", False),
            ("service", "service_launch_id_matched", False),
        ):
            with self.subTest(mode=target, field=field):
                report = copy.deepcopy(genuine)
                mode = report["modes"][target]
                container = mode["probe"] if field in mode["probe"] else mode
                container[field] = bad
                with self.assertRaises(ValueError):
                    PROBE.verify(report, "1" * 40, "2" * 64, "3" * 64)
        del genuine["modes"]["service"]
        with self.assertRaises(ValueError):
            PROBE.verify(genuine, "1" * 40, "2" * 64, "3" * 64)

    def test_rejects_unexpected_fields_and_wrong_source(self):
        report = make_evidence()
        report["modes"]["service"]["token"] = "fixture-secret"
        with self.assertRaises(ValueError) as error:
            PROBE.verify(report, "1" * 40, "2" * 64, "3" * 64)
        self.assertNotIn("fixture-secret", str(error.exception))
        with self.assertRaises(ValueError):
            PROBE.verify(make_evidence(), "a" * 40, "2" * 64, "3" * 64)

    def test_assembles_only_distinct_matching_role_fragments(self):
        expected = make_evidence()
        desktop = {"role": "desktop", "evidence": expected["modes"]["desktop"]}
        service = {"role": "service", "evidence": expected["modes"]["service"]}
        self.assertEqual(PROBE.assemble(desktop, service, "1" * 40, "2" * 64, "3" * 64), expected)
        with self.assertRaises(ValueError):
            PROBE.assemble(desktop, desktop, "1" * 40, "2" * 64, "3" * 64)
        with self.assertRaises(ValueError):
            PROBE.assemble(service, desktop, "1" * 40, "2" * 64, "3" * 64)

    def test_rejects_invalid_observation_identity(self):
        for field, value in (("pid", True), ("parent_pid", 308), ("port", 0), ("port", 65536), ("exit_code", False)):
            with self.subTest(field=field, value=value):
                report = make_evidence()
                report["modes"]["desktop"]["probe"][field] = value
                with self.assertRaises(ValueError):
                    PROBE.verify(report, "1" * 40, "2" * 64, "3" * 64)

    def test_recovery_evidence_has_an_exact_boolean_allowlist(self):
        report = make_evidence()
        report["service_recovery"] = dict.fromkeys(PROBE.SERVICE_RECOVERY_FIELDS, True)
        PROBE.verify(report, "1" * 40, "2" * 64, "3" * 64, require_service_recovery=True)
        for field, value in (("service_owner_local_system", False), ("private_path", True)):
            with self.subTest(field=field):
                candidate = copy.deepcopy(report)
                candidate["service_recovery"][field] = value
                with self.assertRaises(ValueError):
                    PROBE.verify(candidate, "1" * 40, "2" * 64, "3" * 64, require_service_recovery=True)


if __name__ == "__main__":
    unittest.main()
