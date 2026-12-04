"""Contracts for the optional disposable Windows MSI DPI acceptance check."""

import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[3]
HELPER = ROOT / "scripts/ci/run-windows-core-dpi.py"
SHA = "c" * 40


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class WindowsDpiLifecycleContracts(unittest.TestCase):
    def test_fresh_opt_in_retains_native_recovery_and_is_reachable_from_ci(self):
        batch = (ROOT / "scripts/ci/verify-msi-install-layout.bat").read_text(encoding="ascii")
        self.assertIn('if /i "%~5"=="--dpi-runtime" set "dpi_runtime=1"', batch)
        self.assertIn('if not "%~6"=="" goto :usage', batch[:batch.index("\n:upgrade_arguments\n")])
        self.assertIn('if not defined dpi_runtime goto :removal', batch)
        registry = batch.index('set "stage=registry"')
        run = batch.index("run-windows-core-dpi.py")
        removal = batch.index("\n:removal\n")
        self.assertLess(registry, run)
        self.assertLess(run, removal)
        self.assertIn("|| goto :failed", batch[run:removal])
        workflow = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        for command in (
            "Verify Windows MSI installation and removal",
            "Verify Windows MSI upgrade with the old service running",
            "Verify Windows MSI no-argument upgrade with the old service running",
        ):
            step = workflow.split(f"- name: {command}\n", 1)[1].split("\n      - name:", 1)[0]
            self.assertEqual("--dpi-runtime" in step, "installation and removal" in command)

    def test_strict_service_tail_is_opt_in_and_publishes_only_fixed_files(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        manual = workflow.split("      verify-service-filetail:\n", 1)[1].split("      verify-msi-occupancy:", 1)[0]
        self.assertIn("default: false", manual)
        self.assertIn("type: boolean", manual)
        step = workflow.split("- name: Verify Windows MSI installation and removal\n", 1)[1].split(
            "- name: Preserve installed Windows service FileTail evidence", 1
        )[0]
        self.assertIn("!cancelled() && steps.windows_package_smoke.outcome == 'success'", step)
        for clause in (
            "github.event_name == 'workflow_dispatch'", "inputs['package-type'] == 'snapshot'",
            "inputs.platform == 'windows'", "runner.environment == 'github-hosted'",
            "inputs['verify-service-filetail']", "!inputs['verify-msi-occupancy']",
        ):
            self.assertIn(clause, step)
        self.assertIn("--dpi-runtime", step)
        self.assertIn("--service-filetail-runtime", step)
        self.assertIn("os.environ['GITHUB_SHA']", step)
        upload = workflow.split("- name: Preserve installed Windows service FileTail evidence", 1)[1].split(
            "\n      - name:", 1
        )[0]
        self.assertIn("always() && steps.windows_msi_lifecycle.outputs.filetail == 'true'", upload)
        public = upload.split("path: |", 1)[1].split("if-no-files-found:", 1)[0]
        self.assertEqual(
            sorted(line.strip().rsplit("/", 1)[-1] for line in public.splitlines() if line.strip()),
            ["identities.json", "service-filetail.json", "status.json"],
        )
        self.assertNotIn("*", public)

    def test_service_recovery_is_a_manual_hosted_snapshot_opt_in_with_only_public_booleans(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        manual = workflow.split("      verify-service-recovery:\n", 1)[1].split(
            "      verify-msi-occupancy:", 1
        )[0]
        self.assertIn("default: false", manual)
        self.assertIn("type: boolean", manual)

        lifecycle = workflow.split("- name: Verify Windows MSI installation and removal\n", 1)[1].split(
            "- name: Preserve installed Windows service recovery evidence", 1
        )[0]
        for clause in (
            "github.event_name == 'workflow_dispatch'", "inputs['package-type'] == 'snapshot'",
            "inputs.platform == 'windows'", "runner.environment == 'github-hosted'",
            "inputs['verify-service-recovery']", "!inputs['verify-service-filetail']",
            "!inputs['verify-msi-occupancy']",
        ):
            self.assertIn(clause, lifecycle)
        self.assertIn("VERIFY_SERVICE_RECOVERY", lifecycle)
        self.assertIn("os.environ['GITHUB_SHA']", lifecycle)
        self.assertIn("--service-recovery-runtime", lifecycle)
        self.assertIn("!inputs['verify-service-recovery']", lifecycle)

        upload = workflow.split("- name: Preserve installed Windows service recovery evidence", 1)[1].split(
            "\n      - name:", 1
        )[0]
        self.assertIn("always() && steps.windows_msi_lifecycle.outputs.recovery == 'true'", upload)
        public = upload.split("path: |", 1)[1].split("if-no-files-found:", 1)[0]
        self.assertEqual(
            sorted(line.strip().rsplit("/", 1)[-1] for line in public.splitlines() if line.strip()),
            ["identities.json", "service-recovery.json", "status.json"],
        )
        self.assertNotIn("*", public)

        occupancy = workflow.split("- name: Verify the Chinese Windows MSI occupancy list\n", 1)[1].split(
            "\n      - name:", 1
        )[0]
        self.assertIn("!inputs['verify-service-recovery']", occupancy)

    def test_legacy_service_layout_is_created_under_service_root_and_owned_by_cleanup(self):
        driver = (ROOT / "src/unittests/platform/WindowsCoreDpiDriver.cpp").read_text()
        self.assertIn('serviceLayoutPath = shared.filePath(fixtureStem + QStringLiteral("-server.conf"))', driver)
        self.assertIn("serviceLayoutPath.isEmpty() ? layoutPath : serviceLayoutPath", driver)
        guarded = driver.split("const auto cleanup = synergy::finally", 1)[1].split("core.start(mode);", 1)[0]
        copy = guarded.index("QFile::copy(layoutPath, serviceLayoutPath)")
        track = guarded.index("staged.append({serviceLayoutPath, layoutPath, digest})")
        protect = guarded.index("restrictSecretFilePermissions(serviceLayoutPath)")
        self.assertLess(copy, track)
        self.assertLess(track, protect)
        runner = HELPER.read_text()
        self.assertIn('"service-layout-stage"', runner)

    def test_service_start_requires_native_listener_and_uses_bounded_dpi_log_after_stop(self):
        driver = (ROOT / "src/unittests/platform/WindowsCoreDpiDriver.cpp").read_text()
        readiness = driver.split("core.start(mode);", 1)[1].split("sampleTimer.stop()", 1)[0]
        self.assertIn("core.processState() == ProcessState::Started", readiness)
        self.assertIn("core.connectionState() == ConnectionState::Listening", readiness)
        self.assertIn("service ? nativeChildSeen && nativeListenerSeen && !nativeUnexpectedListenerSeen : coreLog.started", readiness)
        runtime = driver.split('return fail("correlated-core-stop");', 1)[1]
        self.assertIn("const auto serviceLogEvidence = logScan ? logScan->read()", runtime)
        for field in ("log_scan_complete", "log_core_start", "log_dpi_warning"):
            self.assertIn('serviceLogEvidence.value("' + field + '")', runtime)

    def test_service_recovery_is_explicit_redacted_and_uses_only_the_owned_parse_fixture(self):
        self.set_up_fixture()
        runner = HELPER.read_text(encoding="utf-8")
        driver = (ROOT / "src/unittests/platform/WindowsCoreDpiDriver.cpp").read_text(encoding="utf-8")
        verifier = (ROOT / "scripts/ci/verify-windows-core-dpi.py").read_text(encoding="utf-8")

        self.assertIn('parser.add_argument("--service-recovery", action="store_true")', runner)
        self.assertIn('role == "service-recovery"', runner)
        self.assertIn('SERVICE_RECOVERY_FIELDS', runner)
        self.assertIn('SERVICE_RECOVERY_FIELDS = {', verifier)
        self.assertIn('verify_service_recovery', verifier)
        self.assertIn('QStringLiteral("service-recovery")', driver)
        self.assertIn('QStringLiteral("--require-service-filetail")', driver)
        self.assertIn('clipboardSharing = maybe', driver)
        self.assertIn('const bool recovery = args.size() == 5', driver)
        self.assertIn('rewriteOwnedFixture', driver)
        self.assertIn('restrictSecretFilePermissions', driver)
        self.assertIn('removeStagedInput', driver)
        self.assertIn('idleDaemon(observer, port, image)', driver)
        batch = (ROOT / "scripts/ci/verify-msi-install-layout.bat").read_text(encoding="ascii")
        self.assertIn('if /i "%~5"=="--service-recovery-runtime"', batch)
        self.assertIn('set "service_recovery=--service-recovery"', batch)
        self.assertIn('%service_recovery% || goto :failed', batch)
        recovery = driver[driver.index('QStringLiteral("service-recovery")'):]
        for unsafe in ('TerminateProcess', 'taskkill', 'sc stop', 'icacls'):
            self.assertNotIn(unsafe, recovery)

        expected_fields = {
            "negative_authenticated_request", "negative_native_child_seen", "negative_native_child_exited",
            "negative_listener_absent", "negative_gui_stopped", "negative_gui_disconnected",
            "negative_failure_config_parse", "negative_no_auth_or_acl_failure", "recovery_acl_preserved",
            "recovery_authenticated_start", "recovery_gui_started", "recovery_gui_listening",
            "recovery_native_listener_exact", "recovery_filetail_delivery", "recovery_authenticated_stop",
            "recovery_core_exit_cleanly", "recovery_listener_removed", "service_running_before_after",
            "service_installed_image", "service_owner_local_system", "owned_inputs_removed",
        }
        self.assertEqual(self.runner.VERIFY["SERVICE_RECOVERY_FIELDS"], expected_fields)

    def test_package_audit_binds_reconstructed_core_and_msi(self):
        script = (ROOT / "scripts/ci/verify-package-windows.cmake").read_text(encoding="utf-8")
        extraction = script.index('_msi64_payload("${_extract}/payload")')
        self.assertIn("dpi-runtime-inputs.txt", script)
        receipt = script.index("dpi-runtime-inputs.txt")
        self.assertLess(extraction, receipt)
        self.assertIn('file(SHA256 "${_package}" _dpi_msi_before)', script[:extraction])
        self.assertIn('file(SHA256 "${_package}" _dpi_msi_after)', script[extraction:receipt])
        self.assertIn('file(SHA256 "${_core}" _dpi_core_sha256)', script[extraction:receipt])

    def set_up_fixture(self):
        self.assertTrue(HELPER.is_file(), "phase runner missing")
        spec = importlib.util.spec_from_file_location("windows_dpi_lifecycle", HELPER)
        self.runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.runner)
        cleanup = tempfile.TemporaryDirectory()
        self.addCleanup(cleanup.cleanup)
        work = Path(cleanup.name).resolve()
        self.build = work / "build"
        self.package = self.build / "synergy_fixture.msi"
        self.package.parent.mkdir()
        self.package.write_bytes(b"fixture msi")
        audit = self.build / "package-verification" / self.package.name
        core = audit / "payload/install/bin/synergy-core.exe"
        core.parent.mkdir(parents=True)
        core.write_bytes(b"fixture core")
        self.msi_hash, self.core_hash = digest(self.package), digest(core)
        (audit / "dpi-runtime-inputs.txt").write_text(f"{self.msi_hash}\n{self.core_hash}\n", encoding="ascii")
        self.core = core
        self.install = work / "install"
        self.bin = self.install / "bin"
        self.bin.mkdir(parents=True)
        (self.bin / "synergy-core.exe").write_bytes(core.read_bytes())
        (self.bin / "synergy.install").touch()
        self.tools = self.build / "src/unittests/platform"
        self.tools.mkdir(parents=True)
        for name in ("WindowsCoreDpiDriver.exe", "WindowsCoreDpiProbe.exe"):
            (self.tools / name).write_bytes(name.encode("ascii"))
        self.evidence = work / "results"
        self.system = work / "Windows"
        (self.system / "System32").mkdir(parents=True)
        self.enterContext(patch.dict("os.environ", {
            "SystemRoot": str(self.system), "QT_QPA_PLATFORM": "offscreen",
            "QT_PLUGIN_PATH": "foreign", "QML2_IMPORT_PATH": "foreign", "GH_TOKEN": "private",
        }))
        self.enterContext(patch.object(self.runner, "active_console_session", return_value=True))
        self.enterContext(patch.object(self.runner, "source_revision", return_value=SHA))

    def run_fixture(self):
        return self.runner.run_fixture(self.build, self.package, self.install, self.evidence)

    def fragment(self, role):
        evidence = {
            "authenticated_start": True, "authenticated_stop": True,
            "startup_seen": True, "dpi_warning": False,
            "probe": {"pid": 123, "parent_pid": 234, "port": 34567, "image_sha256": self.core_hash,
                      "dpi_context": "PerMonitorV2", "exit_code": 0, "listener_removed": True},
        }
        if role == "service":
            evidence["service_launch_id_matched"] = True
        return json.dumps({"role": role, "evidence": evidence}).encode("ascii")

    def test_success_runs_both_roles_on_isolated_loader_and_removes_only_tools(self):
        self.set_up_fixture()
        calls = []

        def invoke(args, **options):
            name, disposable, role, core_hash = args
            calls.append(role)
            self.assertEqual(name, self.bin / "WindowsCoreDpiDriver.exe")
            self.assertEqual((disposable, core_hash), ("--disposable", self.core_hash))
            self.assertEqual(options["cwd"], self.bin)
            self.assertEqual(options["env"]["PATH"], f"{self.system / 'System32'};{self.system}")
            self.assertFalse({"QT_QPA_PLATFORM", "QT_PLUGIN_PATH", "QML2_IMPORT_PATH", "GH_TOKEN"}
                             & options["env"].keys())
            self.assertTrue((self.bin / "WindowsCoreDpiProbe.exe").is_file())
            return subprocess.CompletedProcess(args, 0, self.fragment(role), b"private unrelated raw output")

        with patch.object(self.runner.subprocess, "run", side_effect=invoke):
            self.assertTrue(self.run_fixture())
        self.assertEqual(calls, ["desktop", "service"])
        self.assertEqual({p.name for p in self.bin.iterdir()}, {"synergy-core.exe", "synergy.install"})
        report = json.loads((self.evidence / "report.json").read_text(encoding="ascii"))
        self.assertEqual((report["source"], report["package_sha256"], report["core_sha256"]),
                         (SHA, self.msi_hash, self.core_hash))
        self.assertNotIn("private unrelated", "".join(p.read_text(encoding="ascii") for p in self.evidence.iterdir()))

    def test_strict_success_emits_only_boolean_delivery_facts_in_public_record(self):
        self.set_up_fixture()
        facts = dict.fromkeys(self.runner.VERIFY["SERVICE_FILETAIL_FIELDS"], True)
        calls = []

        def invoke(args, **options):
            role = args[2]
            calls.append(role)
            fragment = json.loads(self.fragment(role))
            if role == "service":
                self.assertEqual(args[4:], ["--require-service-filetail"])
                fragment["evidence"]["service_filetail"] = facts
            else:
                self.assertEqual(args[4:], [])
            return subprocess.CompletedProcess(args, 0, json.dumps(fragment).encode("ascii"), b"private log")

        with patch.object(self.runner.subprocess, "run", side_effect=invoke):
            self.assertTrue(self.runner.run_fixture(
                self.build, self.package, self.install, self.evidence, require_service_filetail=True,
            ))
        self.assertEqual(calls, ["desktop", "service"])
        document = (self.evidence / "service-filetail.json").read_text(encoding="ascii")
        self.assertEqual(json.loads(document), facts)
        self.assertNotIn("private log", document)

    def test_strict_rejects_old_dpi_only_service_success_without_publishing(self):
        self.set_up_fixture()
        results = [subprocess.CompletedProcess([], 0, self.fragment(role), b"") for role in ("desktop", "service")]
        with patch.object(self.runner.subprocess, "run", side_effect=results):
            self.assertFalse(self.runner.run_fixture(
                self.build, self.package, self.install, self.evidence, require_service_filetail=True,
            ))
        self.assertFalse((self.evidence / "service-filetail.json").exists())

    def test_recovery_opt_in_requires_the_fixed_boolean_fragment_and_publishes_no_raw_output(self):
        self.set_up_fixture()
        recovery = dict.fromkeys(self.runner.VERIFY["SERVICE_RECOVERY_FIELDS"], True)
        calls = []

        def invoke(args, **options):
            role = args[2]
            calls.append(role)
            if role == "service-recovery":
                self.assertEqual(args[4:], ["--require-service-filetail"])
                payload = {"role": role, "evidence": recovery}
            else:
                self.assertEqual(args[4:], [])
                payload = json.loads(self.fragment(role))
            return subprocess.CompletedProcess(args, 0, json.dumps(payload).encode("ascii"), b"private recovery log")

        with patch.object(self.runner.subprocess, "run", side_effect=invoke):
            self.assertTrue(self.runner.run_fixture(
                self.build, self.package, self.install, self.evidence, service_recovery=True,
            ))
        self.assertEqual(calls, ["desktop", "service", "service-recovery"])
        report = json.loads((self.evidence / "report.json").read_text(encoding="ascii"))
        self.assertEqual(report["service_recovery"], recovery)
        published = (self.evidence / "service-recovery.json").read_text(encoding="ascii")
        self.assertEqual(json.loads(published), recovery)
        self.assertNotIn("private recovery log", published)

    def test_msi_or_core_mismatch_stops_before_staging(self):
        for changed in ("msi", "core"):
            with self.subTest(changed=changed):
                self.set_up_fixture()
                target = self.package if changed == "msi" else self.core
                target.write_bytes(b"unexpected bytes")
                with patch.object(self.runner.subprocess, "run") as invoke:
                    self.assertFalse(self.run_fixture())
                invoke.assert_not_called()
                self.assertEqual({p.name for p in self.bin.iterdir()}, {"synergy-core.exe", "synergy.install"})

    def test_rejects_existing_tools_without_touching_them(self):
        self.set_up_fixture()
        occupied = self.bin / "WindowsCoreDpiProbe.exe"
        occupied.write_bytes(b"pre-existing")
        with patch.object(self.runner.subprocess, "run") as invoke:
            self.assertFalse(self.run_fixture())
        invoke.assert_not_called()
        self.assertEqual(occupied.read_bytes(), b"pre-existing")
        self.assertFalse((self.bin / "WindowsCoreDpiDriver.exe").exists())

    def test_service_failure_cleans_owned_tools_and_preserves_only_safe_stages(self):
        self.set_up_fixture()
        calls = [
            subprocess.CompletedProcess([], 0, self.fragment("desktop"), b""),
            subprocess.CompletedProcess([], 1, b"secret stdout",
                                        b"FAILED authenticated-core-start\nprivate token or path\n"),
        ]
        with patch.object(self.runner.subprocess, "run", side_effect=calls):
            self.assertFalse(self.run_fixture())
        self.assertEqual({p.name for p in self.bin.iterdir()}, {"synergy-core.exe", "synergy.install"})
        self.assertTrue((self.evidence / "desktop.json").is_file())
        self.assertFalse((self.evidence / "report.json").exists())
        evidence = "".join(p.read_text(encoding="ascii") for p in self.evidence.iterdir())
        self.assertIn("authenticated-core-start", evidence)
        self.assertIn('"tools_removed": true', evidence)
        self.assertNotIn("private token", evidence)
        self.assertNotIn("secret stdout", evidence)

    def service_diagnostics(self):
        return dict.fromkeys((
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
        ), False)

    def test_service_failure_preserves_only_validated_booleans(self):
        self.set_up_fixture()
        facts = self.service_diagnostics()
        facts["native_child_seen"] = True
        facts["log_command_dispatched"] = True
        facts["log_core_config_open_failed"] = True
        calls = [
            subprocess.CompletedProcess([], 0, self.fragment("desktop"), b""),
            subprocess.CompletedProcess([], 1, json.dumps(facts).encode("ascii"),
                                        b"FAILED authenticated-core-start\nraw private data\n"),
        ]
        with patch.object(self.runner.subprocess, "run", side_effect=calls):
            self.assertFalse(self.run_fixture())
        status = json.loads((self.evidence / "status.json").read_text(encoding="ascii"))
        self.assertEqual(status["roles"]["service"]["start_diagnostics"], facts)
        self.assertTrue(status["tools_removed"])
        self.assertNotIn("raw private data", json.dumps(status))
        self.assertFalse((self.evidence / "report.json").exists())

    def test_service_diagnostics_reject_malformed_duplicate_or_sensitive_fields(self):
        self.set_up_fixture()
        valid = self.service_diagnostics()
        raw = json.dumps(valid).encode("ascii")
        cases = (
            b"raw private data",
            raw + b'\n{"private": true}',
            b" " * 4096 + raw,
            raw[:-1] + b', "native_child_seen": true}',
            json.dumps(dict(valid, native_child_seen=1)).encode("ascii"),
            json.dumps(dict(valid, native_child_seen=r"C:\private\path")).encode("ascii"),
            json.dumps(dict(valid, token="private")).encode("ascii"),
            json.dumps({key: value for key, value in valid.items() if key != "native_child_seen"}).encode("ascii"),
        )
        self.assertEqual(self.runner.parse_service_diagnostics(raw), valid)
        for invalid in cases:
            with self.subTest(invalid=invalid):
                self.assertIsNone(self.runner.parse_service_diagnostics(invalid))

    def test_optional_create_process_error_requires_exact_unsigned_dword(self):
        self.set_up_fixture()
        facts = self.service_diagnostics()
        facts["log_create_process_as_user_failed"] = True

        def encode(record):
            return json.dumps(record).encode("ascii")

        for code in (0, 5, 87, 4294967295):
            with self.subTest(code=code):
                expected = dict(facts, create_process_as_user_error=code)
                self.assertEqual(self.runner.parse_service_diagnostics(encode(expected)), expected)
        self.assertEqual(self.runner.parse_service_diagnostics(encode(facts)), facts)
        for code in (-1, 4294967296, True, False, 87.0, "87", "[87] private", None):
            with self.subTest(code=code):
                self.assertIsNone(self.runner.parse_service_diagnostics(encode(
                    dict(facts, create_process_as_user_error=code))))
        self.assertIsNone(self.runner.parse_service_diagnostics(encode(dict(
            facts, create_process_as_user_error=87, error_message="private details"))))
        self.assertIsNone(self.runner.parse_service_diagnostics(encode(dict(
            facts, create_process_as_user_error=87, log_create_process_as_user_failed=False))))
        encoded = encode(dict(facts, create_process_as_user_error=87))
        self.assertIsNone(self.runner.parse_service_diagnostics(encoded[:-1] + b', "create_process_as_user_error": 5}'))

    def test_driver_timeout_keeps_safe_status_and_cleans_owned_tools(self):
        self.set_up_fixture()
        timeout = subprocess.TimeoutExpired(["private argument"], 120, output=b"private output")
        with patch.object(self.runner.subprocess, "run", side_effect=timeout):
            self.assertFalse(self.run_fixture())
        status = (self.evidence / "status.json").read_text(encoding="ascii")
        self.assertIn('"failure": "timeout"', status)
        self.assertIn('"tools_removed": true', status)
        self.assertNotIn("private", status)
        self.assertEqual({p.name for p in self.bin.iterdir()}, {"synergy-core.exe", "synergy.install"})

    def test_replaced_tool_is_retained_and_cleanup_fails_closed(self):
        self.set_up_fixture()
        staged = self.bin / "WindowsCoreDpiDriver.exe"
        foreign = self.install / "foreign.exe"
        foreign.write_bytes(b"foreign bytes")

        def invoke(args, **options):
            if args[2] == "service":
                foreign.replace(staged)
            return subprocess.CompletedProcess(args, 0, self.fragment(args[2]), b"")

        with patch.object(self.runner.subprocess, "run", side_effect=invoke):
            self.assertFalse(self.run_fixture())
        self.assertEqual(staged.read_bytes(), b"foreign bytes")
        self.assertFalse((self.bin / "WindowsCoreDpiProbe.exe").exists())
        self.assertFalse((self.evidence / "report.json").exists())
        self.assertIn('"tools_removed": false', (self.evidence / "status.json").read_text(encoding="ascii"))

    def test_inactive_console_fails_before_staging(self):
        self.set_up_fixture()
        with patch.object(self.runner, "active_console_session", return_value=False), \
                patch.object(self.runner.subprocess, "run") as invoke:
            self.assertFalse(self.run_fixture())
        invoke.assert_not_called()
        self.assertEqual({p.name for p in self.bin.iterdir()}, {"synergy-core.exe", "synergy.install"})


if __name__ == "__main__":
    unittest.main()
