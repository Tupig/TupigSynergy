"""Static contracts for the path-scoped macOS native coverage workflow."""
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[3]


class MacosCoverageContract(unittest.TestCase):
    def test_workflow_is_path_scoped_and_preserves_reproducible_artifacts(self):
        workflow = (ROOT / ".github/workflows/macos-coverage.yml").read_text()
        self.assertIn("pull_request:", workflow)
        self.assertIn("paths:", workflow)
        self.assertIn("runs-on: macos-15", workflow)
        self.assertIn("DEVELOPER_DIR: /Applications/Xcode_26.2.app/Contents/Developer", workflow)
        self.assertIn("name: macos-arm64-native-coverage", workflow)
        self.assertIn("retention-days: 90", workflow)
        for path in ("profiles/*.profraw", "*.profdata", "*.lcov", "*.json", "object-lcov/", "object-maps.jsonl.gz"):
            self.assertIn(path, workflow)

    def test_collector_enables_interactive_tests_on_disposable_runner_and_instruments_objc(self):
        script = (ROOT / "scripts/ci/macos-coverage-baseline.sh").read_text()
        self.assertIn("-DSYNERGY_ENABLE_INTERACTIVE_TESTS=ON", script)
        self.assertIn("GitHub-hosted macOS runners are disposable", script)
        self.assertIn("-DCMAKE_C_FLAGS=\"$flags\"", script)
        self.assertIn("-DCMAKE_CXX_FLAGS=\"$flags\"", script)
        self.assertIn("-DCMAKE_OBJC_FLAGS=\"$flags\"", script)
        self.assertIn("-DCMAKE_OBJCXX_FLAGS=\"$flags\"", script)
        self.assertIn('DYLD_FRAMEWORK_PATH="${QT_ROOT_DIR:?}/lib', script)
        self.assertIn('xcode-select -p', script)
        self.assertIn('"$cov" export --help-hidden', script)
        self.assertIn('toolchain-probe', script)
        self.assertIn('"$clang" -isysroot "$sdk"', script)
        self.assertIn("__tupig_coverage_empty_sentinel_not_a_product_symbol__", script)
        self.assertIn('"$profdata" merge', script)
        self.assertNotIn("--empty-profile", script)

    def test_collector_emits_zero_and_executed_source_object_evidence(self):
        collector = (ROOT / "scripts/ci/macos-coverage-objects.py").read_text()
        for artifact in ("coverage-zero.lcov", "coverage-executed.lcov", "uncovered-lines.json", "objects.json", "raw-sha256.json", "coverage-summary.json"):
            self.assertIn(artifact, collector)
        self.assertIn("__llvm_covmap", collector)
        self.assertIn("empty_profile_sentinel", collector)
        self.assertIn("__tupig_coverage_empty_sentinel_not_a_product_symbol__", collector)
        self.assertNotIn('command.append("--empty-profile")', collector)
        self.assertIn("objects_from_build_tree", collector)
        self.assertIn('run("git", "-C", str(root), "status"', collector)
        self.assertIn("src/apps", collector)
        self.assertIn("src/lib", collector)


if __name__ == "__main__":
    unittest.main()
