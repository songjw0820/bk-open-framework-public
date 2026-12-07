# SPDX-License-Identifier: Apache-2.0
import io
import json
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.bk_manifest import ManifestValidationError
from tools.bk_prebuilt import (
    _StripAuthRedirectHandler,
    build_download_request,
    compute_file_sha256,
    fetch_prebuilt_components,
    load_prebuilt_manifest,
    verify_prebuilt_state,
)
from tools.export_public_tree import export_public_tree, load_export_rules
from tools.package_prebuilt import (
    EC_PKCS8_OID_BYTES,
    EC_PRIVKEY_OCTET32_MARKER,
    create_deterministic_tarball,
    parse_exports_file,
    parse_global_defined_symbols,
    scan_binary_for_secrets,
)


def _make_fake_archive(
    dest_dir: Path,
    comp: str = "bk_net_diag",
    soc: str = "bk7259",
    version: str = "0.1.0",
    sdk_sha: str = "584b947920c414230f9909375f008e7d6a2c6c6b",
) -> tuple[Path, str, str]:
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp)
        lib_file = stage / f"lib{comp}.a"
        lib_file.write_bytes(b"!<arch>\nfake-ar-content-for-unit-test\n")
        lib_sha = compute_file_sha256(lib_file)
        abi = {
            "schema_version": 1,
            "component": comp,
            "version": version,
            "soc": soc,
            "sdk_peeled_commit_sha": sdk_sha,
            "library_file": f"lib{comp}.a",
            "library_sha256": lib_sha,
            "exported_symbols": ["bk_net_diag_cli_init"],
        }
        abi_file = stage / "abi_manifest.json"
        abi_file.write_text(json.dumps(abi), encoding="utf-8")
        archive_name = f"{comp}-v{version}-{soc}-sdk{sdk_sha[:8]}.tar.gz"
        archive_path = dest_dir / archive_name
        create_deterministic_tarball(
            {f"lib{comp}.a": lib_file, "abi_manifest.json": abi_file},
            archive_path,
        )
        return archive_path, compute_file_sha256(archive_path), lib_sha


class TestPrebuiltTooling(unittest.TestCase):
    def test_repo_prebuilt_manifest_and_exports_valid(self):
        manifest_path = REPO_ROOT / "prebuilt" / "manifest.yaml"
        data = load_prebuilt_manifest(manifest_path)
        self.assertIn("bk_net_diag", data["components"])
        self.assertIn("bk_carplay", data["components"])

        exports = parse_exports_file(REPO_ROOT / "components" / "bk_net_diag" / "exports.sym")
        self.assertIn("bk_net_diag_http_check", exports)
        self.assertIn("bk_net_diag_cli_init", exports)

        cp_exports = parse_exports_file(REPO_ROOT / "components" / "bk_carplay" / "exports.sym")
        self.assertIn("bk_carplay_create", cp_exports)
        self.assertIn("bk_cp_ntb16_parse", cp_exports)
        self.assertIn("apple_usbmux_class_info", cp_exports)
        self.assertIn("usbh_get_hport_active_config_index", cp_exports)
        self.assertNotIn("bk_carplay_auth_sw_init", cp_exports)
        self.assertNotIn("bk_carplay_auth_sw_get", cp_exports)

        rules = load_export_rules(REPO_ROOT / "prebuilt" / "export_rules.yaml")
        self.assertIn("include", rules["sealed_component_whitelist"])
        self.assertIn(".github/workflows/release-prebuilt.yml", rules["strip_paths"])
        self.assertIn(".github/workflows/sync-public.yml", rules["strip_paths"])

    def test_parse_global_defined_symbols(self):
        nm_out = (
            "bk_net_diag.c.obj:\n"
            "00000000 T bk_net_diag_http_check\n"
            "00000000 t helper_internal\n"
            "         U lwip_socket\n"
            "00000000 b s_local_bss\n"
            "00000000 D bk_exported_data\n"
        )
        self.assertEqual(
            parse_global_defined_symbols(nm_out),
            {"bk_net_diag_http_check", "bk_exported_data"},
        )

    def test_fetch_verify_cache_and_tamper_detection(self):
        sdk_sha = "584b947920c414230f9909375f008e7d6a2c6c6b"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archives_dir = root / "archives"
            archives_dir.mkdir()
            archive_path, archive_sha, _ = _make_fake_archive(archives_dir, sdk_sha=sdk_sha)

            manifest_path = root / "manifest.yaml"
            manifest_data = {
                "schema_version": 1,
                "sdk_peeled_commit_sha": sdk_sha,
                "toolchain_version": "arm-none-eabi-gcc 14.3.1",
                "components": {
                    "bk_net_diag": {
                        "version": "0.1.0",
                        "soc": "bk7259",
                        "archive": archive_path.name,
                        "url": f"https://example.invalid/{archive_path.name}",
                        "sha256": archive_sha,
                        "requires_sdk_patches": False,
                    }
                },
            }
            manifest_path.write_text(yaml.safe_dump(manifest_data), encoding="utf-8")

            dest = root / "external" / "bk_prebuilt"
            msgs1 = fetch_prebuilt_components(manifest_path, dest, local_dir=archives_dir)
            self.assertEqual(len(msgs1), 1)
            self.assertIn("(fetched)", msgs1[0])
            self.assertTrue((dest / "bk7259" / "bk_net_diag" / "libbk_net_diag.a").is_file())

            # Second fetch should hit cache
            msgs2 = fetch_prebuilt_components(manifest_path, dest, local_dir=archives_dir)
            self.assertIn("(cached)", msgs2[0])

            # Sourceless repo verification succeeds when extracted .a exists
            fake_repo = root / "repo"
            (fake_repo / "components" / "bk_net_diag" / "include").mkdir(parents=True)
            verified = verify_prebuilt_state(fake_repo, manifest_path, dest)
            self.assertEqual(verified, ["bk_net_diag@0.1.0(bk7259)"])

            # Tampering extracted .a must fail verification
            (dest / "bk7259" / "bk_net_diag" / "libbk_net_diag.a").write_bytes(b"corrupted")
            with self.assertRaises(ManifestValidationError):
                verify_prebuilt_state(fake_repo, manifest_path, dest)

            # Tampering archive hash must fail fetch
            archive_path.write_bytes(b"not-valid-archive")
            with self.assertRaises(ManifestValidationError):
                fetch_prebuilt_components(manifest_path, dest, local_dir=archives_dir)

    def test_refuses_tar_path_traversal(self):
        sdk_sha = "584b947920c414230f9909375f008e7d6a2c6c6b"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archives_dir = root / "archives"
            archives_dir.mkdir()
            bad_tar = archives_dir / "evil.tar.gz"
            with tarfile.open(bad_tar, "w:gz") as tf:
                payload = b"evil"
                info = tarfile.TarInfo(name="../escape.txt")
                info.size = len(payload)
                tf.addfile(info, io.BytesIO(payload))
            bad_sha = compute_file_sha256(bad_tar)

            manifest_path = root / "manifest.yaml"
            manifest_path.write_text(
                yaml.safe_dump(
                    {
                        "schema_version": 1,
                        "sdk_peeled_commit_sha": sdk_sha,
                        "toolchain_version": "arm-none-eabi-gcc 14.3.1",
                        "components": {
                            "bk_net_diag": {
                                "version": "0.1.0",
                                "soc": "bk7259",
                                "archive": bad_tar.name,
                                "url": "https://example.invalid/evil.tar.gz",
                                "sha256": bad_sha,
                            }
                        },
                    }
                ),
                encoding="utf-8",
            )
            with self.assertRaises(ManifestValidationError):
                fetch_prebuilt_components(manifest_path, root / "out", local_dir=archives_dir)

    def test_bk_cli_fetch_prebuilt_dry_run_and_doctor(self):
        res = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools" / "bk"), "fetch-prebuilt", "--dry-run"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("[prebuilt:bk_net_diag]", res.stdout)

        doc = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools" / "bk"), "doctor", "--profile", "bk7259_minimal"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(doc.returncode, 0, doc.stderr)
        self.assertIn("prebuilt_verified=", doc.stdout)

    def test_export_public_tree_strips_sealed_sources_and_blocks_nested_out(self):
        with tempfile.TemporaryDirectory() as tmp:
            out_dir = Path(tmp) / "public_export"
            summary = export_public_tree(
                src_root=REPO_ROOT,
                out_dir=out_dir,
                rules_path=REPO_ROOT / "prebuilt" / "export_rules.yaml",
                manifest_path=REPO_ROOT / "prebuilt" / "manifest.yaml",
                clean_out=True,
            )
            self.assertEqual(summary["prebuilt_components"], ["bk_carplay", "bk_net_diag"])
            self.assertFalse((out_dir / "components" / "bk_net_diag" / "src").exists())
            self.assertFalse((out_dir / "components" / "bk_carplay" / "src").exists())
            self.assertFalse((out_dir / "components" / "bk_carplay" / "airplay").exists())
            self.assertFalse((out_dir / ".github" / "workflows" / "release-prebuilt.yml").exists())
            self.assertFalse((out_dir / ".github" / "workflows" / "sync-public.yml").exists())
            self.assertTrue((out_dir / "components" / "bk_net_diag" / "include" / "bk_net_diag.h").is_file())
            self.assertTrue((out_dir / "components" / "bk_carplay" / "include" / "bk_carplay.h").is_file())
            self.assertTrue((out_dir / "prebuilt" / "manifest.yaml").is_file())

            with self.assertRaises(ManifestValidationError):
                export_public_tree(
                    src_root=REPO_ROOT,
                    out_dir=REPO_ROOT / "dist" / "illegal_nested",
                    rules_path=REPO_ROOT / "prebuilt" / "export_rules.yaml",
                    manifest_path=REPO_ROOT / "prebuilt" / "manifest.yaml",
                    clean_out=True,
                )

    def test_download_auth_limited_to_github_and_stripped_on_cross_origin_redirect(self):
        gh_req = build_download_request(
            "https://github.com/songjw0820/bk-open-framework-public/releases/download/v1/a.tar.gz",
            token="secret-tok",
        )
        self.assertEqual(gh_req.get_header("Authorization"), "Bearer secret-tok")

        mirror_req = build_download_request("https://mirror.example.com/a.tar.gz", token="secret-tok")
        self.assertIsNone(mirror_req.get_header("Authorization"))

        handler = _StripAuthRedirectHandler()
        cdn_req = handler.redirect_request(
            gh_req,
            fp=None,
            code=302,
            msg="Found",
            headers={},
            newurl="https://objects.githubusercontent.com/github-production-release-asset/a.tar.gz",
        )
        self.assertIsNotNone(cdn_req)
        self.assertIsNone(cdn_req.get_header("Authorization"))
        self.assertNotIn("Authorization", cdn_req.unredirected_hdrs)

        same_origin_req = handler.redirect_request(
            gh_req,
            fp=None,
            code=302,
            msg="Found",
            headers={},
            newurl="https://github.com/songjw0820/other",
        )
        self.assertEqual(same_origin_req.get_header("Authorization"), "Bearer secret-tok")

    def test_secret_scanner_detects_pem_and_pkcs8_and_passes_clean_blob(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            clean = root / "clean.a"
            clean.write_bytes(b"!<arch>\nnormal object bytes without secrets\n")
            self.assertEqual(scan_binary_for_secrets(clean, repo_root=root), [])

            pem = root / "pem.a"
            pem.write_bytes(b"header-----BEGIN PRIVATE KEY-----\nMII...")
            self.assertTrue(scan_binary_for_secrets(pem, repo_root=root))

            pkcs8 = root / "pkcs8.a"
            pkcs8.write_bytes(b"\x00\x30\x81\x87" + EC_PKCS8_OID_BYTES + b"\x00\x01" + EC_PRIVKEY_OCTET32_MARKER + b"\xaa" * 32)
            self.assertTrue(scan_binary_for_secrets(pkcs8, repo_root=root))

    def test_whitelist_export_blocks_unknown_subdir_under_sealed_component(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            fake_src = root / "src_repo"
            (fake_src / "components" / "bk_net_diag" / "include").mkdir(parents=True)
            (fake_src / "components" / "bk_net_diag" / "include" / "bk_net_diag.h").write_text("int x;\n", encoding="utf-8")
            (fake_src / "components" / "bk_net_diag" / "CMakeLists.txt").write_text("# cmake\n", encoding="utf-8")
            (fake_src / "components" / "bk_net_diag" / "Kconfig").write_text("# kconfig\n", encoding="utf-8")
            (fake_src / "components" / "bk_net_diag" / "certs").mkdir(parents=True)
            (fake_src / "components" / "bk_net_diag" / "certs" / "dev_key.pem").write_text("SECRET", encoding="utf-8")

            manifest = root / "manifest.yaml"
            manifest.write_text(
                yaml.safe_dump(
                    {
                        "schema_version": 1,
                        "sdk_peeled_commit_sha": "584b947920c414230f9909375f008e7d6a2c6c6b",
                        "toolchain_version": "arm-none-eabi-gcc 14.3.1",
                        "components": {
                            "bk_net_diag": {
                                "version": "0.2.0",
                                "soc": "bk7259",
                                "archive": "bk_net_diag.tar.gz",
                                "url": "https://github.com/o/r/releases/download/v/bk_net_diag.tar.gz",
                                "sha256": "0" * 64,
                            }
                        },
                    }
                ),
                encoding="utf-8",
            )
            out_dir = root / "exported"
            export_public_tree(
                src_root=fake_src,
                out_dir=out_dir,
                rules_path=REPO_ROOT / "prebuilt" / "export_rules.yaml",
                manifest_path=manifest,
                clean_out=True,
            )
            self.assertFalse((out_dir / "components" / "bk_net_diag" / "certs").exists())
            self.assertTrue((out_dir / "components" / "bk_net_diag" / "include" / "bk_net_diag.h").is_file())

    def test_workflow_security_and_concurrency_invariants(self):
        rel_path = REPO_ROOT / ".github" / "workflows" / "release-prebuilt.yml"
        sync_path = REPO_ROOT / ".github" / "workflows" / "sync-public.yml"
        if not rel_path.is_file() or not sync_path.is_file():
            self.skipTest("internal release/sync workflows are stripped in public export")
        rel_wf = rel_path.read_text(encoding="utf-8")
        sync_wf = sync_path.read_text(encoding="utf-8")
        self.assertNotIn("--clobber", rel_wf)
        self.assertNotIn("x-access-token:${", rel_wf)
        self.assertNotIn("x-access-token:${", sync_wf)
        self.assertIn("group: public-repo-publish", rel_wf)
        self.assertIn("group: public-repo-publish", sync_wf)
        self.assertNotIn("HEAD~1", sync_wf)
        self.assertIn("BEFORE_SHA", sync_wf)


if __name__ == "__main__":
    unittest.main()
