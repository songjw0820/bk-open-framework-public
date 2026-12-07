# SPDX-License-Identifier: Apache-2.0
import os
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class TestDbuildScript(unittest.TestCase):
    def _make_mock_docker(self, bin_dir: Path, log_file: Path) -> None:
        docker_bin = bin_dir / "docker"
        docker_bin.write_text(
            f"""#!/usr/bin/env bash
set -euo pipefail
case "${{1:-}}" in
  info)
    exit 0
    ;;
  --version)
    echo "Docker version 26.0.0, build mock"
    exit 0
    ;;
  images)
    echo "bekencorp/armino-idk 1.6"
    exit 0
    ;;
  run)
    printf '%s\\n' "$*" > "{log_file}"
    exit 0
    ;;
  *)
    exit 0
    ;;
esac
""",
            encoding="utf-8",
        )
        docker_bin.chmod(docker_bin.stat().st_mode | stat.S_IXUSR)

    def test_help_mentions_usb_4g_ecm(self):
        res = subprocess.run(
            [str(ROOT / "dbuild.sh"), "--help"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("usb_4g_ecm", res.stdout)

    def test_rejects_unknown_profile(self):
        res = subprocess.run(
            [str(ROOT / "dbuild.sh"), "--profile", "nonexistent"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(res.returncode, 2)
        self.assertIn("unsupported --profile", res.stderr)

    def test_minimal_profile_invokes_docker_with_probe(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            bin_dir = tmp_path / "bin"
            bin_dir.mkdir()
            log_file = tmp_path / "docker_run.log"
            self._make_mock_docker(bin_dir, log_file)

            sdk_dir = tmp_path / "sdk"
            sdk_dir.mkdir()
            (sdk_dir / "Makefile").write_text("all:\n", encoding="utf-8")

            env = os.environ.copy()
            env["PATH"] = f"{bin_dir}:{env['PATH']}"
            env["BK_DOCKER_SKIP_GROUP_CHECK"] = "1"

            res = subprocess.run(
                [
                    str(ROOT / "dbuild.sh"),
                    "--profile",
                    "minimal",
                    "--sdk-dir",
                    str(sdk_dir),
                    "--config-mode",
                    "on",
                ],
                capture_output=True,
                text=True,
                env=env,
                check=False,
            )
            self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
            logged = log_file.read_text(encoding="utf-8")
            self.assertIn("./tools/spikes/bk7259_component_probe/probe.sh --profile minimal --sdk-dir /work/sdk --config-mode on --build --clean-build", logged)

    def test_usb_4g_ecm_profile_prepares_sdk_when_available(self):
        sdk_dir = ROOT / "external/bk_avdk_smp"
        if not (sdk_dir / ".git").exists():
            self.skipTest("external/bk_avdk_smp not checked out locally")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            bin_dir = tmp_path / "bin"
            bin_dir.mkdir()
            log_file = tmp_path / "docker_run.log"
            self._make_mock_docker(bin_dir, log_file)

            env = os.environ.copy()
            env["PATH"] = f"{bin_dir}:{env['PATH']}"
            env["BK_DOCKER_SKIP_GROUP_CHECK"] = "1"

            res = subprocess.run(
                [
                    str(ROOT / "dbuild.sh"),
                    "--profile",
                    "usb_4g_ecm",
                    "--sdk-dir",
                    str(sdk_dir),
                    "--config-mode",
                    "on",
                ],
                capture_output=True,
                text=True,
                env=env,
                check=False,
            )
            self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
            logged = log_file.read_text(encoding="utf-8")
            self.assertIn("/.build/sdk/bk_avdk_smp:/work/sdk", logged)
            self.assertIn("--profile minimal --sdk-dir /work/sdk --config-mode on --build", logged)

    def test_board_example_prepares_sdk_for_wifi_scan_and_lan_device(self):
        sdk_dir = ROOT / "external/bk_avdk_smp"
        if not (sdk_dir / ".git").exists():
            self.skipTest("external/bk_avdk_smp not checked out locally")

        for example, expected_req in (
            ("wifi_scan", "bk_wifi"),
            ("lan_device", "lwip_intf_v2_1"),
        ):
            with self.subTest(example=example):
                with tempfile.TemporaryDirectory() as tmp:
                    tmp_path = Path(tmp)
                    bin_dir = tmp_path / "bin"
                    bin_dir.mkdir()
                    log_file = tmp_path / "docker_run.log"
                    self._make_mock_docker(bin_dir, log_file)

                    env = os.environ.copy()
                    env["PATH"] = f"{bin_dir}:{env['PATH']}"
                    env["BK_DOCKER_SKIP_GROUP_CHECK"] = "1"

                    res = subprocess.run(
                        [
                            str(ROOT / "dbuild.sh"),
                            "--board",
                            "bk7259_qfn128b_evb_v1",
                            "--example",
                            example,
                            "--sdk-dir",
                            str(sdk_dir),
                            "--config-mode",
                            "on",
                        ],
                        capture_output=True,
                        text=True,
                        env=env,
                        check=False,
                    )
                    self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
                    logged = log_file.read_text(encoding="utf-8")
                    self.assertIn("/.build/sdk/bk_avdk_smp:/work/sdk", logged)
                    self.assertIn("--profile minimal --sdk-dir /work/sdk --config-mode on --build", logged)

                    cmake_txt = (ROOT / ".build/sdk/bk_avdk_smp/projects/app/ap/CMakeLists.txt").read_text(encoding="utf-8")
                    self.assertIn(expected_req, cmake_txt)
                    defconfig = (ROOT / ".build/sdk/bk_avdk_smp/projects/app/ap/config/bk7259_ap/defconfig").read_text(encoding="utf-8")
                    self.assertIn("CONFIG_BK_OF_BOARD_ENABLE=y", defconfig)
