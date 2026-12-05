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

    def test_error_1610_uses_a_distinct_snapshot_opt_in_and_fixed_evidence(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text()
        opt_in = workflow.split("      verify-msi-error-1610:\n", 1)[1].split("      release-notes-zh:", 1)[0]
        self.assertIn("default: false", opt_in)
        stage = workflow.split("      - name: Verify the Chinese Windows MSI error 1610", 1)[1].split(
            "      - name: Preserve Windows MSI error 1610 evidence", 1)[0]
        for boundary in ("github.event_name == 'workflow_dispatch'", "inputs['package-type'] == 'snapshot'",
                         "inputs['verify-msi-error-1610']", "steps.windows_legacy_msi.outcome == 'success'"):
            self.assertIn(boundary, stage)
        self.assertIn("--occupancy-error-1610", stage)
        self.assertEqual(workflow.count("--occupancy-error-1610"), 1)
        evidence = workflow.split("      - name: Preserve Windows MSI error 1610 evidence", 1)[1].split(
            "      - name:", 1)[0]
        self.assertNotIn(".log", evidence)
        self.assertIn("synergy-msi-error-1610-evidence/occupancy-ui.txt", evidence)

    def test_error_1610_uses_one_scoped_native_response_without_shutdown(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        handler = source.split("int CALLBACK installerGuard", 1)[1].split("int installUi", 1)[0]
        self.assertEqual(source.count("return IDNO;"), 1)
        for required in ("INSTALLMESSAGE_RMFILESINUSE", "holderMatchesRecord", "std::exchange",
                         "MsiRecordGetInteger(record, 1) == 1610", "NATIVE_ERROR_1610", "return IDCANCEL;"):
            self.assertIn(required, handler)
        self.assertNotIn("return IDOK;", source)
        self.assertNotIn("MsiProcessMessage(", source)
        self.assertIn('result.append(QStringLiteral("--error-1610"))', source)
        self.assertIn('output.contains("NATIVE_ERROR_1610")', source)
        self.assertIn('hasControl(dialog, text, kError1610)', source)

    def test_error_1610_accepts_only_the_observed_eight_fields_after_scoping(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        match = source.split("bool soleOwnedRmFields(", 1)[1].split("enum class ProbeMode", 1)[0]
        self.assertIn("fields.size() == static_cast<qsizetype>(kOwnedRmFieldCount)", match)
        self.assertIn("fields[0] == QString::number(holderPid)", match)
        self.assertIn("fields[1] == expected", match)
        self.assertIn("std::all_of(fields.cbegin() + 2, fields.cend()", match)
        self.assertIn("field.isEmpty()", match)
        self.assertIn("kOwnedRmFieldCount = 8", source)
        reader = source.split("bool holderMatchesRecord(", 1)[1].split("const char *recordSlot(", 1)[0]
        self.assertIn("fieldCount != kOwnedRmFieldCount", reader)
        self.assertLess(reader.index("scopedHolder(context"), reader.index("checkedRmField(record"))
        rejection = reader.split("if (!value)", 1)[1].split("fields.append", 1)[0]
        self.assertIn("RM_RECORD_READ_REJECTED", rejection)
        self.assertIn("return false;", rejection)

    def test_error_1610_rejects_classic_fallback_and_never_converts_read_failure_to_empty(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        callback = source.split("int CALLBACK installerGuard", 1)[1].split("int installUi", 1)[0]
        fallback = callback.split("if (message == INSTALLMESSAGE_FILESINUSE)", 1)[1].split(
            "if (message == INSTALLMESSAGE_RMFILESINUSE)", 1
        )[0]
        self.assertIn("context->sawRmRecord = true", fallback)
        self.assertIn("RM_SCOPE_REJECTED", fallback)
        self.assertIn("return IDCANCEL;", fallback)
        read = source.split("std::optional<QString> checkedRmField(", 1)[1].split("bool holderMatchesRecord(", 1)[0]
        self.assertEqual(read.count("MsiRecordGetStringW("), 1)
        self.assertIn("!= ERROR_SUCCESS", read)
        self.assertIn("length >= 256", read)
        self.assertIn(r"value[length] != L'\0'", read)
        self.assertIn("return std::nullopt;", read)
        install = source.split("int installUi(", 1)[1].split("struct WindowSet", 1)[0]
        self.assertIn("const bool guardRm = mode != ProbeMode::Occupancy", install)
        self.assertIn("INSTALLLOGMODE_RMFILESINUSE | INSTALLLOGMODE_FILESINUSE", install)

    def test_error_1610_reports_only_fixed_booleans_after_all_eight_reads(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        match = source.split("bool soleOwnedRmFields(", 1)[1].split("enum class ProbeMode", 1)[0]
        self.assertNotIn("kHolderTitle", match)
        reader = source.split("bool holderMatchesRecord(", 1)[1].split("const char *recordSlot(", 1)[0]
        comparison = reader.split("fields.append(*value);", 1)[1].split("WaitForSingleObject", 1)[0]
        self.assertIn("RM_FIELDS_COMPARED", comparison)
        for predicate in ("fields[0] == QString::number(context.holderPid)", "fields[1] == *expected",
                          "fields[1] == kHolderTitle", "field.isEmpty()"):
            self.assertIn(predicate, comparison)
        self.assertNotIn("%s", comparison)
        self.assertNotIn("qPrintable", comparison)
        report = source.split("if (error1610 && !guardControl) {", 1)[1].split('"%s: owned_window', 1)[0]
        self.assertIn('if (output.contains("RM_FIELDS_COMPARED"))', report)
        for item in ("pid_matches", "rm_title_matches", "fixture_title_matches", "remaining_empty"):
            self.assertIn(f"record_{item}=%d", report)
            self.assertIn(f'output.contains("RM_{item.upper()}=1")', report)

    def test_error_1611_uses_a_distinct_snapshot_opt_in_and_fixed_evidence(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text()
        opt_in = workflow.split("      verify-msi-error-1611:\n", 1)[1].split("      inspect-msi-rm-shape:", 1)[0]
        self.assertIn("default: false", opt_in)
        stage = workflow.split("      - name: Verify the Chinese Windows MSI error 1611", 1)[1].split(
            "      - name: Preserve Windows MSI error 1611 evidence", 1)[0]
        for boundary in ("github.event_name == 'workflow_dispatch'", "inputs['package-type'] == 'snapshot'",
                         "inputs['verify-msi-error-1611']", "steps.windows_legacy_msi.outcome == 'success'"):
            self.assertIn(boundary, stage)
        self.assertIn("--occupancy-error-1611", stage)
        self.assertEqual(workflow.count("--occupancy-error-1611"), 1)
        evidence = workflow.split("      - name: Preserve Windows MSI error 1611 evidence", 1)[1].split(
            "      - name:", 1)[0]
        self.assertNotIn(".log", evidence)
        self.assertIn("synergy-msi-error-1611-evidence/occupancy-ui.txt", evidence)

    def test_error_1611_uses_one_scoped_idyes_response_and_chinese_dialog(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        handler = source.split("int CALLBACK installerGuard", 1)[1].split("int installUi", 1)[0]
        self.assertEqual(source.count("return IDYES;"), 1)
        self.assertIn('std::puts("SCOPED_RM_IDYES");', handler)
        self.assertIn("MsiRecordGetInteger(record, 1) == 1611", handler)
        self.assertIn("NATIVE_ERROR_1611", handler)
        self.assertIn("return IDCANCEL;", handler)
        self.assertNotIn("return IDOK;", source)
        self.assertIn('result.append(QStringLiteral("--error-1611"))', source)
        self.assertIn("refuseCloseWindowProc", source)
        self.assertIn("SetWindowLongPtrW(window, GWLP_WNDPROC", source)
        self.assertIn("const qint64 timeout_ms = error1611 ? 110000 : 55000", source)
        self.assertIn("timeout.elapsed() < timeout_ms", source)
        self.assertIn('QStringLiteral(u"安装程序未能关闭所有占用文件的程序。请关闭相关程序后重试。")', source)

    def test_error_1611_batch_scope_and_cleanup_are_explicit(self):
        raw = (ROOT / "scripts/ci/verify-msi-install-layout.bat").read_bytes()
        self.assertTrue(raw.isascii())
        self.assertNotIn(b"\n", raw.replace(b"\r\n", b""))
        batch = raw.decode("ascii")
        self.assertIn('if /i "%~1"=="--occupancy-error-1611" goto :occupancy_1611_arguments', batch)
        self.assertIn(r'%RUNNER_TEMP%\synergy-msi-error-1611-evidence', batch)
        trial = batch.split("\r\n:occupancy_1611_trial\r\n", 1)[1].split("\r\n:occupancy_cleanup\r\n", 1)[0]
        self.assertIn('--disposable-1611 "%package%" "%occupancy_digest%"', trial)
        self.assertIn('goto :occupancy_cleanup', trial)
        cleanup = batch.split("\r\n:occupancy_cleanup\r\n", 1)[1].split("\r\n:uninstall_legacy\r\n", 1)[0]
        self.assertIn('call :uninstall_legacy', cleanup)
        self.assertIn('if not "%ERRORLEVEL%"=="1060" goto :failed', cleanup)

    def test_record_shape_diagnostic_has_explicit_batch_scope(self):
        raw = (ROOT / "scripts/ci/verify-msi-install-layout.bat").read_bytes()
        self.assertTrue(raw.isascii())
        self.assertNotIn(b"\n", raw.replace(b"\r\n", b""))
        batch = raw.decode("ascii")
        self.assertIn('if /i "%~1"=="--occupancy-rm-shape" goto :occupancy_rm_shape_arguments', batch)
        self.assertIn(r'%RUNNER_TEMP%\synergy-msi-rm-shape-evidence', batch)
        self.assertIn('--disposable-rm-shape "%package%" "%occupancy_digest%"', batch)
        trial = batch.split("\r\n:occupancy_rm_shape_trial\r\n", 1)[1].split("\r\n:occupancy_cleanup\r\n", 1)[0]
        self.assertIn(r'> "%evidence%\rm-shape-report.txt" 2> "%evidence%\rm-shape-stderr.txt"', trial)
        self.assertIn('echo cleanup=pass', batch)
        self.assertIn('if /i not "%RUNNER_OS%"=="Windows" goto :unsafe_host', batch)
        self.assertIn('if /i not "%RUNNER_ENVIRONMENT%"=="github-hosted" goto :unsafe_host', batch)

    def test_record_shape_snapshot_runs_only_on_hosted_windows_and_publishes_only_the_report(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text()
        opt_in = workflow.split("      inspect-msi-rm-shape:\n", 1)[1].split("      release-notes-zh:", 1)[0]
        self.assertIn("default: false", opt_in)
        self.assertIn("type: boolean", opt_in)
        validate = workflow.split("      - name: Require an isolated Windows snapshot for RM diagnostics", 1)[1].split(
            "      - name:", 1)[0]
        for option in ("inputs['inspect-msi-rm-shape']", "inputs['package-type'] != 'snapshot'",
                       "inputs.platform != 'windows'", "inputs['verify-msi-occupancy']",
                       "inputs['verify-msi-error-1610']", "inputs['verify-msi-error-1611']"):
            self.assertIn(option, validate)
        windows = workflow.split("  build-windows:\n", 1)[1].split("  build-macos:\n", 1)[0]
        self.assertIn("runs-on: windows-2022", windows)
        trial = windows.split("      - name: Inspect the Windows MSI Restart Manager record shape", 1)[1].split(
            "      - name:", 1)[0]
        for gate in ("github.event_name == 'workflow_dispatch'", "inputs['package-type'] == 'snapshot'",
                     "inputs.platform == 'windows'", "inputs['inspect-msi-rm-shape']",
                     "!inputs['verify-msi-occupancy']", "!inputs['verify-msi-error-1610']",
                     "runner.os == 'Windows'", "runner.environment == 'github-hosted'",
                     "steps.windows_legacy_msi.outcome == 'success'"):
            self.assertIn(gate, trial)
        self.assertIn("--target WindowsMsiOccupancyProbe", trial)
        self.assertIn("file_digest", trial)
        self.assertIn("--occupancy-rm-shape", trial)
        self.assertEqual(workflow.count("--occupancy-rm-shape"), 1)
        preserve = windows.split("      - name: Preserve the sanitized Windows MSI record shape report", 1)[1].split(
            "      - name:", 1)[0]
        self.assertIn("steps.windows_msi_rm_shape_trial.outcome != 'skipped'", preserve)
        paths = [line.strip() for line in preserve.splitlines() if "path:" in line or "runner.temp" in line]
        self.assertEqual(paths, [
            "path: ${{ runner.temp }}/synergy-msi-rm-shape-evidence/rm-shape-report.txt",
        ])

    def test_record_shape_cancels_the_classic_files_in_use_fallback(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        callback = source.split("int CALLBACK installerGuard", 1)[1].split("int installUi", 1)[0]
        fallback = callback.split("message == INSTALLMESSAGE_FILESINUSE", 1)[1].split("return IDCANCEL;", 1)[0]
        self.assertIn("RM_SHAPE_CLASSIC_FALLBACK", fallback)
        self.assertIn("INSTALLLOGMODE_RMFILESINUSE | INSTALLLOGMODE_FILESINUSE", source)
        self.assertIn("!classicFallback", source)

    def test_record_shape_authenticates_before_bounded_reads_and_always_cancels(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        capture = source.split("void reportRmShape", 1)[1].split("int CALLBACK installerGuard", 1)[0]
        self.assertLess(capture.index("scopedHolder(context"), capture.index("MsiRecordGetFieldCount"))
        self.assertIn("constexpr UINT maxFields = 8", capture)
        self.assertIn("recordSlot(record, 0", capture)
        self.assertIn("qMin(count, maxFields)", capture)
        callback = source.split("if (context->describeRmShape)", 1)[1].split("holderMatchesRecord", 1)[0]
        self.assertIn("reportRmShape", callback)
        self.assertIn("return IDCANCEL;", callback)
        self.assertNotIn("return IDNO;", callback)
        self.assertNotIn("return IDOK;", callback)
        slot = source.split("const char *recordSlot(", 1)[1].split("void reportRmShape", 1)[0]
        self.assertIn("checkedRmField(record, field)", slot)
        self.assertIn("wchar_t value[256]", source)
        self.assertIn('return "other";', slot)

    def test_record_shape_artifact_is_an_exact_allowlisted_frame(self):
        source = (ROOT / "src/unittests/platform/WindowsMsiOccupancyProbe.cpp").read_text()
        filter_code = source.split("QByteArray validatedRmShape", 1)[1].split("QStringList installerArguments", 1)[0]
        self.assertIn("rm-shape count=", filter_code)
        self.assertIn("omitted|empty|pid|title|resource|image|other", filter_code)
        self.assertIn("if (!shape.isEmpty()", filter_code)
        self.assertIn("validatedRmShape(output)", source)
        self.assertIn("RM_SHAPE_DUPLICATE", source)
        self.assertNotIn("puts(output.constData())", source)


if __name__ == "__main__":
    unittest.main()
