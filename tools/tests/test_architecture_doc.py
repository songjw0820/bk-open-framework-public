# SPDX-License-Identifier: Apache-2.0
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.check_architecture_doc import (
    discover_repo_examples,
    discover_repo_ports,
    validate_architecture_doc,
)


class TestArchitectureDocSync(unittest.TestCase):
    def setUp(self):
        self.doc_path = REPO_ROOT / "docs" / "architecture.md"
        self.doc_text = self.doc_path.read_text(encoding="utf-8")

    def test_current_architecture_doc_matches_repo(self):
        errors = validate_architecture_doc(self.doc_text, repo_root=REPO_ROOT)
        self.assertEqual(errors, [], "\n".join(errors))

    def test_discover_repo_ports_ignores_headers_and_tests(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_root = Path(tmp)
            bk_port = tmp_root / "components" / "bk_port"
            (bk_port / "include").mkdir(parents=True)
            (bk_port / "include" / "bk_port_os.h").write_text("", encoding="utf-8")
            (bk_port / "tests").mkdir(parents=True)
            (bk_port / "tests" / "test_port.c").write_text("", encoding="utf-8")
            (bk_port / "posix_sim").mkdir(parents=True)
            (bk_port / "posix_sim" / "bk_port_posix.c").write_text("", encoding="utf-8")
            (bk_port / "bk7259_v4").mkdir(parents=True)
            (bk_port / "bk7259_v4" / "bk_port_bk7259.c").write_text("", encoding="utf-8")
            self.assertEqual(discover_repo_ports(tmp_root), {"posix_sim", "bk7259_v4"})

    def test_rejects_stale_bk7258_v3_port_claim(self):
        stale = self.doc_text.replace(
            "posix_sim（Host 单测）/ bk7259_v4（Armino SMP 适配，BK7259 与 BK7258 复用）",
            "posix_sim（Host 单测）/ bk7259_v4 / bk7258_v3",
            1,
        )
        self.assertNotEqual(stale, self.doc_text)
        errors = validate_architecture_doc(stale, repo_root=REPO_ROOT)
        self.assertTrue(any("bk7258_v3" in err for err in errors), errors)

    def test_rejects_outdated_numbered_examples_claim(self):
        examples_row = next(
            line for line in self.doc_text.splitlines() if line.startswith("| `examples/` |")
        )
        stale = self.doc_text.replace(
            examples_row,
            "| `examples/` | 面向不同场景的可构建示例（`01`~`06` 与 `usb_4g_ecm`） |",
            1,
        )
        errors = validate_architecture_doc(stale, repo_root=REPO_ROOT)
        self.assertTrue(any("Outdated numbered example" in err for err in errors), errors)
        self.assertTrue(any("'01'" in err and "'06'" in err for err in errors), errors)
        self.assertTrue(any("missing from docs/architecture.md" in err for err in errors), errors)

    def test_rejects_missing_real_port(self):
        stale = self.doc_text.replace(
            "posix_sim（Host 单测）/ bk7259_v4（Armino SMP 适配，BK7259 与 BK7258 复用）",
            "posix_sim（Host 单测）",
            1,
        )
        errors = validate_architecture_doc(stale, repo_root=REPO_ROOT)
        self.assertTrue(any("bk7259_v4" in err and "missing" in err for err in errors), errors)

    def test_rejects_missing_and_unknown_examples(self):
        actual = sorted(discover_repo_examples(REPO_ROOT))
        self.assertGreaterEqual(len(actual), 2)
        omitted = actual[0]
        stale = self.doc_text.replace(f"`{omitted}`", "`nonexistent_demo`", 1)
        errors = validate_architecture_doc(stale, repo_root=REPO_ROOT)
        self.assertTrue(any("nonexistent_demo" in err for err in errors), errors)
        self.assertTrue(any(omitted in err and "missing" in err for err in errors), errors)

    def test_rejects_stray_stale_port_reference_elsewhere_in_doc(self):
        stale = self.doc_text + "\n注：历史参考 `bk7258_v3`。\n"
        errors = validate_architecture_doc(stale, repo_root=REPO_ROOT)
        self.assertTrue(any("bk7258_v3" in err for err in errors), errors)

    def test_cli_succeeds_on_repo_and_fails_on_stale_doc(self):
        ok_res = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools" / "check_architecture_doc.py")],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(ok_res.returncode, 0, ok_res.stderr)
        self.assertIn("OK: docs/architecture.md", ok_res.stdout)

        with tempfile.TemporaryDirectory() as tmp:
            stale_doc = Path(tmp) / "architecture.md"
            stale_text = self.doc_text.replace(
                "posix_sim（Host 单测）/ bk7259_v4（Armino SMP 适配，BK7259 与 BK7258 复用）",
                "posix_sim（Host 单测）/ bk7259_v4 / bk7258_v3",
                1,
            )
            stale_doc.write_text(stale_text, encoding="utf-8")
            bad_res = subprocess.run(
                [
                    sys.executable,
                    str(REPO_ROOT / "tools" / "check_architecture_doc.py"),
                    "--doc",
                    str(stale_doc),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(bad_res.returncode, 0)
            self.assertIn("bk7258_v3", bad_res.stderr)


if __name__ == "__main__":
    unittest.main()
