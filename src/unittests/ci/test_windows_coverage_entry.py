# SPDX-License-Identifier: MIT
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[3]
SCRIPT = ROOT / "scripts/ci/windows-coverage-entry.cmake"


class WindowsCoverageEntryTests(unittest.TestCase):
    def test_full_coverage_exercises_every_delivered_role_from_one_image(self):
        script = SCRIPT.read_text(encoding="utf-8")
        self.assertIn("set(roles gui core service uninstall)", script)
        self.assertIn('if(NOT EXISTS "${bin}/synergy.exe")', script)
        self.assertNotIn('file(GLOB gui "${bin}/synergy_*.exe")', script)
        self.assertNotIn("Expected exactly one version-named GUI", script)
        for assignment in (
            'set(gui "${bin}/synergy.exe")',
            'set(core "${bin}/synergy.exe")',
            'set(service "${bin}/synergy.exe")',
            'set(uninstall "${bin}/uninstall.exe")',
        ):
            self.assertIn(assignment, script)
        self.assertIn('set(arguments --core --version)', script)
        self.assertIn('set(arguments --service --version)', script)
        self.assertIn('set(arguments /unsupported-coverage-probe)', script)
        self.assertIn('COMMAND "${executable}" ${arguments}', script)

    def test_baseline_enables_interactive_tests_on_disposable_runner(self):
        script = (ROOT / "scripts/ci/windows-coverage-baseline.bat").read_text(encoding="ascii")
        self.assertIn("GitHub-hosted Windows runners are disposable", script)
        self.assertIn("-DSYNERGY_ENABLE_INTERACTIVE_TESTS=ON", script)
        self.assertNotIn("-DSYNERGY_ENABLE_INTERACTIVE_TESTS=OFF", script)

    def test_workflow_runs_for_product_and_test_source_changes(self):
        workflow = (ROOT / ".github/workflows/windows-coverage.yml").read_text(encoding="utf-8")
        for path in (
            "CMakeLists.txt",
            "cmake/**",
            "deploy/windows/**",
            "src/apps/**",
            "src/lib/**",
            "src/unittests/**",
        ):
            self.assertIn(f"      - {path}\n", workflow)

    def test_core_only_probe_keeps_the_standalone_core_entry(self):
        script = SCRIPT.read_text(encoding="utf-8")
        core_branch = script[script.index("if(CORE_ONLY)"):script.index("else()", script.index("if(CORE_ONLY)"))]
        full_branch = script[script.index("else()", script.index("if(CORE_ONLY)")):script.index("set(profile")]
        self.assertIn("if(CORE_ONLY)", script)
        self.assertIn('set(roles core)', core_branch)
        self.assertIn('set(core "${bin}/synergy-core.exe")', core_branch)
        self.assertNotIn('set(core "${bin}/synergy.exe")', core_branch)
        self.assertIn('set(core "${bin}/synergy.exe")', full_branch)


if __name__ == "__main__":
    unittest.main()
