"""Host-independent checks for the manually opted-in MSI UI trial."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[3]


class WindowsMsiOccupancyContract(unittest.TestCase):
    def test_trial_reuses_fresh_preflight_and_exact_legacy_cleanup(self):
        raw = (ROOT / "scripts/ci/verify-msi-install-layout.bat").read_bytes()
        self.assertTrue(raw.isascii())
        self.assertNotIn(b"\n", raw.replace(b"\r\n", b""))
        batch = raw.decode("ascii").replace("\r\n", "\n")
        arguments = batch.split("\n:occupancy_arguments\n", 1)[1].split("\n:common_arguments\n", 1)[0]
        self.assertIn('%GITHUB_ACTIONS%', arguments)
        self.assertIn(r'%ProgramFiles%\TuPig Synergy MSI Occupancy Test', arguments)
        self.assertIn(r'%RUNNER_TEMP%\synergy-msi-occupancy-evidence', arguments)
        self.assertIn('if defined occupancy_ui goto :occupancy_trial', batch)
        trial = batch.split("\n:occupancy_trial\n", 1)[1].split("\n:uninstall_legacy\n", 1)[0]
        self.assertIn('WindowsMsiOccupancyProbe.exe" --disposable "%package%" "%occupancy_digest%"', trial)
        self.assertIn('call :uninstall_legacy', trial)
        self.assertIn('if not "%ERRORLEVEL%"=="1060" goto :failed', trial)

    def test_native_probe_does_not_enter_default_ci_or_installer_payload(self):
        cmake = (ROOT / "src/unittests/platform/CMakeLists.txt").read_text()
        self.assertIn("add_executable(WindowsMsiOccupancyProbe EXCLUDE_FROM_ALL", cmake)
        self.assertNotIn("NAME WindowsMsiOccupancyProbe", cmake)
        workflow = (ROOT / ".github/workflows/ci.yml").read_text()
        opt_in = workflow.split("      verify-msi-occupancy:\n", 1)[1].split("      release-notes-zh:", 1)[0]
        self.assertIn("default: false", opt_in)
        trial = workflow.split("      - name: Verify the Chinese Windows MSI occupancy list", 1)[1].split(
            "      - name: Preserve Windows MSI occupancy evidence", 1)[0]
        self.assertIn("github.event_name == 'workflow_dispatch'", trial)
        self.assertIn("inputs['package-type'] == 'snapshot'", trial)
        self.assertIn("inputs['verify-msi-occupancy']", trial)
        self.assertIn("--target WindowsMsiOccupancyProbe", trial)
        self.assertEqual(workflow.count("--occupancy-ui"), 1)
        for path in (ROOT / "deploy/windows").glob("*"):
            if path.suffix in {".cmake", ".in"}:
                self.assertNotIn("WindowsMsiOccupancyProbe", path.read_text())

    def test_native_window_class_and_title_are_checked_only_for_exact_child(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        locate = source.split("BOOL CALLBACK locateInstaller", 1)[1].split("struct Control", 1)[0]
        self.assertLess(locate.index("owner != windows.pid"), locate.index("GetWindowTextW"))
        self.assertIn('QStringLiteral("MsiDialogCloseClass")', locate)
        self.assertIn("matchesClass && matchesTitle", locate)
        self.assertIn("kWindowTitle", locate)
        for field in ("owned_visible=", "installer_class=", "exact_title="):
            self.assertIn(field, source)

    def test_native_overlap_check_does_not_shutdown_and_guards_transaction(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        for banned in ("RmShutdown(", "RmRestart(", "SendInput(", "EnumWindows(", "ExitWindowsEx("):
            self.assertNotIn(banned, source)
        for required in ("RmGetList(", "EnumThreadWindows(", "REBOOT=ReallySuppress", "INSTALLUILEVEL_FULL",
                         "INSTALLLOGMODE_ACTIONSTART", "InstallInitialize", "ERROR_INSTALL_USEREXIT"):
            self.assertIn(required, source)
        self.assertIn("pid != dialog.pid || GetAncestor(hwnd, GA_ROOT) != dialog.hwnd", source)
        self.assertLess(source.index("#include <windows.h>"), source.index("#include <msi.h>"))
        self.assertIn("PostMessageW(button->hwnd, BM_CLICK", source)
        self.assertNotIn("SendMessageTimeoutW(button->hwnd, BM_CLICK", source)
        self.assertIn("cancelQueued = queueClick(dialog", source)


if __name__ == "__main__":
    unittest.main()
