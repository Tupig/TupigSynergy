# SPDX-License-Identifier: MIT

import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
PLATFORM = ROOT / "src/unittests/platform"
PROBE = PLATFORM / "WindowsPrivateClipboardProbe.cpp"


class WindowsPrivateClipboardContract(unittest.TestCase):
    def test_probe_is_explicit_and_outside_default_ctest(self):
        cmake = (PLATFORM / "CMakeLists.txt").read_text()
        self.assertIn("add_executable(WindowsPrivateClipboardProbe EXCLUDE_FROM_ALL", cmake)
        self.assertIn("target_link_libraries(WindowsPrivateClipboardProbe PRIVATE platform base arch", cmake)
        self.assertNotIn("NAME WindowsPrivateClipboardProbe", cmake)
        self.assertIn("if(NOT SYNERGY_ENABLE_INTERACTIVE_TESTS)", cmake)
        workflow = (ROOT / ".github/workflows/windows-coverage.yml").read_text()
        self.assertNotIn("WindowsPrivateClipboardProbe", workflow)

    def test_coverage_requires_explicit_hosted_opt_in_after_the_baseline(self):
        workflow = (ROOT / ".github/workflows/windows-coverage.yml").read_text()
        inputs = workflow.split("      inspect-private-clipboard:\n", 1)[1].split("  pull_request:", 1)[0]
        self.assertIn("default: false", inputs)
        self.assertIn("type: boolean", inputs)
        trial = workflow.split("      - name: Measure private Windows clipboard coverage", 1)[1].split(
            "      - name:", 1
        )[0]
        self.assertIn("github.event_name == 'workflow_dispatch'", trial)
        self.assertIn("inputs['inspect-private-clipboard']", trial)
        self.assertIn("steps.windows_coverage_baseline.outcome == 'success'", trial)
        self.assertIn("--hosted-private-clipboard", trial)
        self.assertLess(workflow.index(r"run: scripts\ci\windows-coverage-baseline.bat"),
                        workflow.index("      - name: Measure private Windows clipboard coverage"))
        upload = workflow.split("      - name: Upload private Windows clipboard coverage evidence", 1)[1]
        self.assertIn("steps.private_clipboard_coverage.outcome == 'success'", upload)
        self.assertNotIn("*.txt", upload)
        self.assertNotIn("private-work", upload)

    def test_supplemental_batch_keeps_profiles_detached_and_fails_before_merging_on_probe_failure(self):
        raw = (ROOT / "scripts/ci/windows-coverage-private-clipboard.bat").read_bytes()
        self.assertTrue(raw.isascii())
        self.assertNotRegex(raw.replace(b"\r\n", b""), b"[\r\n]")
        batch = raw.decode("ascii")
        for gate in ('"%~1"=="--hosted-private-clipboard"', '"%GITHUB_EVENT_NAME%"=="workflow_dispatch"',
                     '"%RUNNER_OS%"=="Windows"', '"%RUNNER_ARCH%"=="X64"',
                     '"%RUNNER_ENVIRONMENT%"=="github-hosted"', "SYNERGY_ENABLE_INTERACTIVE_TESTS:BOOL=OFF"):
            self.assertIn(gate, batch)
        self.assertIn("--target WindowsPrivateClipboardProbe", batch)
        self.assertNotIn("ctest ", batch.lower())
        self.assertIn("clipboard-native-%%p-%%m.profraw", batch)
        resume = batch.split(' --disposable-private-clipboard', 1)[1]
        self.assertLess(resume.index('if not "%probe_exit%"=="0"'), resume.index('-DMODE=export'))
        analyzer = (ROOT / "scripts/ci/windows-coverage-private-clipboard.cmake").read_text()
        for required in ("file(SHA256", "object-lcov/objects.tsv", "zero zero-shaped tests-only merged-entry",
                          "clipboard-only.profdata", "merged-entry-clipboard.profdata",
                         "combined_set STREQUAL expected_set", "object-id\\tsha256"):
            self.assertIn(required, analyzer)

    def test_child_checks_private_station_desktop_and_bound_process_before_user32_clipboard(self):
        raw = PROBE.read_bytes()
        self.assertTrue(raw.isascii())
        source = raw.decode("ascii")
        child = source.split("Outcome runChild(", 1)[1].split("Outcome launchChild(", 1)[0]
        self.assertLess(child.index("verifiedPrivateContext("), child.index("CreateWindowExW("))
        self.assertLess(child.index("GetWindowThreadProcessId("), child.index("verifyClipboard("))
        self.assertEqual(source.count("verifyClipboard("), 2)
        self.assertIn("owned ? verifyClipboard(window) : Outcome::OwnerWindow", child)
        self.assertIn("IsWindowVisible(", child)
        for api in ("GetProcessWindowStation(", "GetThreadDesktop(", "GetUserObjectInformationW(",
                    "GetProcessId(", "actualParentPid(", "QueryFullProcessImageNameW(", "WSF_VISIBLE"):
            self.assertIn(api, source)
        for forbidden in ("SwitchDesktop(", "SendInput(", "SetCursorPos(", "OpenClipboard(nullptr)",
                          'L"WinSta0\\\\Default"'):
            self.assertNotIn(forbidden, source)

    def test_launcher_limits_inheritance_and_cleans_its_own_station(self):
        source = PROBE.read_text(encoding="ascii")
        for required in ("CreateWindowStationW(", "CreateDesktopW(", "CWF_CREATE_ONLY",
                         "PROC_THREAD_ATTRIBUTE_HANDLE_LIST", "EXTENDED_STARTUPINFO_PRESENT",
                         "CloseWindowStation(", "CloseDesktop(", "DeleteProcThreadAttributeList(",
                         "SetProcessWindowStation(originalStation)"):
            self.assertIn(required, source)
        launcher = source.split("Outcome launchChild(", 1)[1].split("Outcome runParent(", 1)[0]
        self.assertIn("startup.StartupInfo.lpDesktop", launcher)
        self.assertIn("WaitForSingleObject(childProcess", launcher)
        self.assertIn("TerminateProcess(childProcess", launcher)

    def test_clipboard_contract_checks_empty_write_read_clear_and_close(self):
        source = PROBE.read_text(encoding="ascii")
        operations = source.split("Outcome verifyClipboard(", 1)[1].split("Outcome runChild(", 1)[0]
        for required in ("MSWindowsClipboard clipboard(window)", "clipboard.open(",
                         "GetOpenClipboardWindow() != window", "CountClipboardFormats() == 0",
                         "clipboard.empty()", "clipboard.add(", "clipboard.has(", "clipboard.get(",
                         "clipboard.emptyUnowned()", "clipboard.close()", "GetOpenClipboardWindow() == nullptr"):
            self.assertIn(required, operations)
        self.assertLess(operations.index("CountClipboardFormats() == 0"), operations.index("clipboard.empty()"))
        self.assertIn("ASCII", source)


if __name__ == "__main__":
    unittest.main()
