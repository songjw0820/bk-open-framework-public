# SPDX-License-Identifier: Apache-2.0
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.bk_manifest import ManifestValidationError, load_manifest, validate_manifest_dict
from tools.sdk_patch.apply_sdk_patches import load_and_validate_patch_manifest


class TestSdkPatchIntegration(unittest.TestCase):
    def test_carplay_example_requires_kconfig_and_ci_row(self):
        script = (ROOT / "tools/sdk_patch/prepare_sdk_workspace.sh").read_text(encoding="utf-8")
        ecm = (
            'required_cfgs="CONFIG_USBH_CDC_ECM=y CONFIG_USB_HOST_FIFO_LAYOUT_4BULK=y '
            'CONFIG_BK_OF_MODEM_ECM_ENABLE=y"'
        )
        self.assertIn(ecm, script)
        match = re.search(
            r'if \[ "\$EXAMPLE" = "carplay" \]; then\n\s*required_cfgs="([^"]+)"',
            script,
        )
        self.assertIsNotNone(match)
        keys = match.group(1).split()
        self.assertEqual(
            keys,
            ["CONFIG_BK_OF_CARPLAY_ENABLE=y", "CONFIG_USBH_APPLE_CARPLAY=y"],
        )

        def require(text: str) -> int:
            for key in keys:
                if key not in text.splitlines():
                    return 4
            return 0

        self.assertEqual(require("CONFIG_BK_OF_CARPLAY_ENABLE=y\nCONFIG_USBH_APPLE_CARPLAY=y\n"), 0)
        self.assertEqual(require("CONFIG_BK_OF_CARPLAY_ENABLE=y\n"), 4)

        workflow = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
        self.assertIn("example: carplay", workflow)
        self.assertIn("example: wifi_scan", workflow)
        self.assertIn("example: lan_device", workflow)
        self.assertIn(
            "github.event_name == 'workflow_dispatch' && inputs.firmware_build == true",
            workflow,
        )

    def test_carplay_ncm_patch_uses_shared_parser(self):
        text = (ROOT / "sdk_patches/bk_avdk_smp/patches/0006-usb-host-apple-carplay-ncm.patch").read_text(
            encoding="utf-8"
        )
        self.assertIn("#if CONFIG_USBH_APPLE_CARPLAY", text)
        self.assertIn("bk_cp_ntb16_parse(", text)
        self.assertNotIn("bk_carplay_ncm.c", text)
        # The previous walk stays for builds that do not enable CarPlay.
        self.assertIn("ndp16_datagram->wDatagramIndex", text)
        self.assertIn("ndp16->dwSignature != CDC_NCM_NDP16_SIGNATURE_NCM1", text)

    def test_usb_4g_ecm_platform_and_patch_manifests_valid(self):
        plat = load_manifest(ROOT / "platforms/bk7259_usb_4g_ecm.yaml")
        self.assertEqual(plat["name"], "bk7259_usb_4g_ecm")
        self.assertEqual(plat["sdk_patches"]["base_peeled_commit_sha"], plat["sdk"]["peeled_commit_sha"])

        patch_info = load_and_validate_patch_manifest(ROOT / plat["sdk_patches"]["manifest"])
        self.assertEqual(patch_info["base_peeled_commit_sha"], plat["sdk"]["peeled_commit_sha"])
        self.assertEqual(len(patch_info["patches"]), 9)

    def test_rejects_mismatched_sdk_patches_base_sha(self):
        plat = load_manifest(ROOT / "platforms/bk7259_usb_4g_ecm.yaml")
        plat["sdk_patches"]["base_peeled_commit_sha"] = "0" * 40
        with self.assertRaises(ManifestValidationError):
            validate_manifest_dict(plat)

    def test_rejects_tampered_patch_hash(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            pdir = tmp_path / "patches"
            pdir.mkdir()
            (pdir / "0001-test.patch").write_text("diff --git a/x b/x\n", encoding="utf-8")
            m = tmp_path / "manifest.yaml"
            m.write_text(
                "\n".join([
                    "base_peeled_commit_sha: " + "a" * 40,
                    "patch_dir: patches",
                    "patches:",
                    "  - 0001-test.patch",
                    "patch_sha256:",
                    "  0001-test.patch: " + "0" * 64,
                ]),
                encoding="utf-8",
            )
            with self.assertRaises(ManifestValidationError):
                load_and_validate_patch_manifest(m)

    def test_cli_validate_only_and_doctor_succeed(self):
        res1 = subprocess.run(
            [
                sys.executable,
                str(ROOT / "tools/sdk_patch/apply_sdk_patches.py"),
                "--manifest",
                str(ROOT / "sdk_patches/bk_avdk_smp/manifest.yaml"),
                "--validate-only",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(res1.returncode, 0, res1.stderr)

        res2 = subprocess.run(
            [str(ROOT / "tools/bk"), "doctor", "--profile", "bk7259_usb_4g_ecm"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(res2.returncode, 0, res2.stderr)
        self.assertIn("sdk_patches_verified=9", res2.stdout)
