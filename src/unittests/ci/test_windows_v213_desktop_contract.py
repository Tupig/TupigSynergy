"""Static contract for the optional disposable v2.1.13 desktop DPI probe."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[3]
RUNNER = ROOT / "scripts/ci/verify-windows-v213-desktop-dpi.bat"
PROBE = ROOT / "src/unittests/platform/WindowsV213DesktopDpiProbe.cpp"
WORKFLOW = ROOT / ".github/workflows/ci.yml"


class WindowsV213DesktopDpiContract(unittest.TestCase):
    def test_runner_binds_only_the_official_v213_artifact_and_cleans_with_that_msi(self):
        self.assertTrue(RUNNER.is_file(), "v2.1.13 desktop runner missing")
        batch = RUNNER.read_text(encoding="ascii")
        self.assertIn("302f4d45d0691de3cc60f7d63745e85afdee8c7f8bceced8d4d4a4a577b61b7b", batch)
        self.assertIn("78bd720063909742622c2c57468a6a2fbf357b63eba4511ec13b81ef5a0fe54b", batch)
        self.assertIn('if /i not "%~1"=="--disposable" goto :usage', batch)
        self.assertIn('"%system_bin%\\msiexec.exe" /i "%msi%"', batch)
        self.assertIn('"%system_bin%\\msiexec.exe" /x "%msi%"', batch)
        self.assertNotIn("powershell", batch.lower())
        self.assertNotIn(".ps1", batch.lower())

    def test_runner_uses_the_verified_legacy_file_table_and_never_uninstalls_before_install(self):
        batch = RUNNER.read_text(encoding="ascii")
        self.assertIn(
            "for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe synergy_2.1.13.exe)", batch,
        )
        self.assertNotIn("synergy-daemon.exe uninstall.exe", batch)
        self.assertIn('set "install_attempted="', batch)
        self.assertIn('set "install_attempted=1"', batch)
        self.assertIn('if not defined install_attempted goto :failed_after_cleanup', batch)
        self.assertLess(
            batch.index("302f4d45d0691de3cc60f7d63745e85afdee8c7f8bceced8d4d4a4a577b61b7b"),
            batch.index('set "install_attempted=1"'),
        )
        self.assertLess(batch.index('set "install_attempted=1"'), batch.index('"%system_bin%\\msiexec.exe" /x "%msi%"'))

    def test_runner_creates_evidence_before_preflight_and_reports_the_exact_rejection(self):
        batch = RUNNER.read_bytes()
        self.assertTrue(all(byte < 128 for byte in batch), "batch must be ASCII")
        self.assertNotIn(b"\n", batch.replace(b"\r\n", b""), "batch must use CRLF only")
        text = batch.decode("ascii")
        self.assertLess(
            text.index('mkdir "%evidence%" || goto :evidence_create_failed'),
            text.index("rem Capture the exact precondition"),
        )
        for reason in (
            "appdata_directory_present",
            "local_appdata_directory_present",
            "programdata_directory_present",
            "elevation_exit_",
            "service_query_exit_",
            "arp_entries_present",
            "arp_query_exit_",
            "synergy_core_process_present",
            "tasklist_exit_",
            "process_match_exit_",
        ):
            self.assertIn(reason, text)
        self.assertIn('echo ERROR: preflight failed: %preflight_reason%.', text)
        self.assertIn('>"%evidence%\\preflight-result.txt" echo fail %preflight_reason%', text)
        self.assertIn('>"%evidence%\\scenario-result.txt" echo failure preflight', text)
        for evidence_file in (
            "preflight-appdata.txt",
            "preflight-local-appdata.txt",
            "preflight-programdata.txt",
            "preflight-elevation.txt",
            "preflight-service.txt",
            "preflight-arp.txt",
            "preflight-process.txt",
        ):
            self.assertIn(evidence_file, text)
        self.assertNotIn(":unsafe_host", text)

    def test_snapshot_is_manual_x64_and_uploads_only_sanitized_allowlisted_evidence(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertRegex(
            workflow,
            r"verify-v213-desktop-dpi:\n(?:.*\n){0,5}\s+default: false\n\s+type: boolean",
        )
        self.assertIn(
            "https://github.com/Tupig/TupigSynergy/releases/download/v2.1.13/"
            "synergy_2.1.13_windows_x64.msi",
            workflow,
        )
        self.assertIn("WindowsV213DesktopDpiProbe", workflow)
        self.assertIn("v213-desktop-dpi-sanitized.json", workflow)
        self.assertNotIn("core-stdout.raw", workflow)
        self.assertNotIn("core-stderr.raw", workflow)
        self.assertNotIn("install.log", workflow)
        self.assertNotIn("uninstall.log", workflow)

    def test_snapshot_probe_rejects_non_windows_selection_and_runs_before_current_msi_lifecycle(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        plan_start = workflow.index('if [ "${VERIFY_V213_DESKTOP_DPI:-false}" = true ]; then')
        plan_end = workflow.index('if [ "$build_windows" != true ]', plan_start)
        plan = workflow[plan_start:plan_end]
        self.assertIn('"$PLATFORM" != windows', plan)
        self.assertNotIn("build_windows=true", plan)
        self.assertIn("runner.environment", workflow)

        compile_probe = workflow.index("Compile historical v2.1.13 desktop DPI probe")
        historical = workflow.index("Download official v2.1.13 Windows x64 MSI for desktop DPI probe")
        product_tests = workflow.index("Use Windows host fonts for offscreen tests")
        fresh_current = workflow.index("Verify Windows MSI installation and removal")
        self.assertLess(compile_probe, historical)
        self.assertLess(historical, product_tests)
        self.assertLess(historical, fresh_current)
        self.assertLess(
            workflow.index("Run official v2.1.13 desktop direct-core DPI probe"),
            workflow.index("GUI configuration and critical contract tests"),
        )

        selected = "github.event.inputs.verify-v213-desktop-dpi != 'true'"
        for step in (
            "Verify Windows MSI installation and removal",
            "Fetch previous official Windows MSI",
            "Verify Windows MSI upgrade with the old service running",
            "Verify Windows MSI no-argument upgrade with the old service running",
        ):
            start = workflow.index(f"- name: {step}")
            following_step = workflow.find("\n      - name:", start + 1)
            block = workflow[start:following_step if following_step != -1 else len(workflow)]
            self.assertIn(selected, block)

    def test_probe_requires_an_interactive_console_and_unique_started_core_before_global_stop(self):
        batch = RUNNER.read_text(encoding="ascii")
        source = PROBE.read_text(encoding="utf-8")
        for required in (
            "PROCESSOR_ARCHITECTURE",
            "APPDATA%\\TuPig Synergy",
            "PROGRAMDATA%\\TuPig Synergy",
        ):
            self.assertIn(required, batch)
        for required in ("WTSGetActiveConsoleSessionId", "ProcessIdToSessionId", "coreProcessIsUnique"):
            self.assertIn(required, source)

    def test_probe_is_desktop_only_and_observes_a_bounded_direct_core_lifecycle(self):
        self.assertTrue(PROBE.is_file(), "v2.1.13 desktop probe missing")
        source = PROBE.read_text(encoding="utf-8")
        for required in (
            "#include <QHostAddress>",
            'QStringLiteral("server")',
            'QStringLiteral("--settings")',
            "CreatePipe",
            "PeekNamedPipe",
            "ReadFile",
            "GetExtendedTcpTable",
            "GetDpiAwarenessContextForProcess",
            "Global\\\\TuPig SynergyClose",
            "SetEvent",
            "listener_removed",
            "dpi_warning",
        ):
            self.assertIn(required, source)
        for forbidden in (
            "DaemonIpcClient",
            "synergy-daemon",
            "CreateProcessAsUser",
            "clipboardSharing = true",
        ):
            self.assertNotIn(forbidden, source)

    def test_probe_starts_the_core_from_its_containing_directory(self):
        source = PROBE.read_text(encoding="utf-8")
        self.assertIn(
            "const auto workingDirectory = QFileInfo(core).absolutePath().toStdWString();", source,
        )
        self.assertNotIn(
            "const auto workingDirectory = QFileInfo(core).absoluteFilePath().toStdWString();", source,
        )

    def test_probe_sends_the_global_close_event_only_for_its_unique_started_core(self):
        source = PROBE.read_text(encoding="utf-8")
        self.assertIn(
            "const bool gracefulStop = processUnique && requestGracefulStop(process);", source,
        )
        snapshot_loop = source.index('_wcsicmp(entry.szExeFile, L"synergy-core.exe")')
        expected_pid_check = source.index("if (entry.th32ProcessID != expectedPid)", snapshot_loop)
        image_handle = source.index("const Handle process(OpenProcess", snapshot_loop)
        self.assertLess(expected_pid_check, image_handle)


if __name__ == "__main__":
    unittest.main()
