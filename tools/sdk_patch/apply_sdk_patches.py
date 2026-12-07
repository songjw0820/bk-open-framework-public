#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Validate and apply ordered SDK patches from sdk_patches/bk_avdk_smp/manifest.yaml."""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import yaml

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.bk_manifest import ManifestValidationError, SHA40_RE, verify_git_checkout_sha


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def load_and_validate_patch_manifest(manifest_path: Path) -> dict:
    manifest_path = Path(manifest_path)
    if not manifest_path.is_file():
        raise ManifestValidationError(f"Patch manifest not found: {manifest_path}")
    data = yaml.safe_load(manifest_path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise ManifestValidationError("Patch manifest must be a YAML mapping")

    base_sha = data.get("base_peeled_commit_sha", "")
    if not isinstance(base_sha, str) or not SHA40_RE.match(base_sha):
        raise ManifestValidationError("Patch manifest base_peeled_commit_sha must be 40-char hex SHA1")

    patch_dir = manifest_path.parent / data.get("patch_dir", "patches")
    if not patch_dir.is_dir():
        raise ManifestValidationError(f"Patch directory not found: {patch_dir}")

    patches = data.get("patches")
    if not isinstance(patches, list) or not patches:
        raise ManifestValidationError("Patch manifest 'patches' must be a non-empty list")

    hashes = data.get("patch_sha256", {})
    if not isinstance(hashes, dict):
        raise ManifestValidationError("Patch manifest 'patch_sha256' must be a mapping")

    resolved_patches = []
    for name in patches:
        p = patch_dir / name
        if not p.is_file():
            raise ManifestValidationError(f"Missing patch file: {p}")
        actual = _sha256_file(p)
        if name in hashes:
            expected = hashes[name]
            if not isinstance(expected, str) or actual != expected:
                raise ManifestValidationError(
                    f"Patch SHA-256 mismatch for {name}: expected {expected}, got {actual}"
                )
        resolved_patches.append((name, p, actual))

    return {
        "manifest_path": manifest_path,
        "base_peeled_commit_sha": base_sha,
        "patches": resolved_patches,
    }


def verify_clean_sdk_git(sdk_dir: Path, expected_sha: str) -> None:
    verify_git_checkout_sha(sdk_dir, expected_sha, "SDK")
    status = subprocess.run(
        ["git", "-C", str(sdk_dir), "status", "--porcelain"],
        capture_output=True,
        text=True,
        check=True,
    )
    if status.stdout.strip():
        raise ManifestValidationError(
            f"SDK workspace has uncommitted changes: {sdk_dir}"
        )


def check_or_apply_patches(sdk_dir: Path, manifest_info: dict, apply_mode: bool) -> None:
    sdk_dir = Path(sdk_dir)
    verify_clean_sdk_git(sdk_dir, manifest_info["base_peeled_commit_sha"])

    if not apply_mode:
        # Check cumulative sequential application in a temporary detached worktree
        with tempfile.TemporaryDirectory(prefix="bk_patch_check_") as tmp_dir:
            wt_dir = Path(tmp_dir) / "wt"
            subprocess.run(
                ["git", "-C", str(sdk_dir), "worktree", "add", "--detach", str(wt_dir), "HEAD"],
                check=True,
                capture_output=True,
                text=True,
            )
            try:
                for name, p, digest in manifest_info["patches"]:
                    res = subprocess.run(
                        ["git", "-C", str(wt_dir), "apply", str(p.resolve())],
                        capture_output=True,
                        text=True,
                    )
                    if res.returncode != 0:
                        raise ManifestValidationError(
                            f"git apply failed for {name} on {sdk_dir}:\n{res.stderr.strip()}"
                        )
                    print(f"[CHECK OK] {name} sha256={digest}")
            finally:
                subprocess.run(
                    ["git", "-C", str(sdk_dir), "worktree", "remove", "--force", str(wt_dir)],
                    check=False,
                    capture_output=True,
                    text=True,
                )
        return

    for name, p, digest in manifest_info["patches"]:
        subprocess.run(
            ["git", "-C", str(sdk_dir), "apply", "--check", str(p.resolve())],
            check=True,
            capture_output=True,
            text=True,
        )
        subprocess.run(
            ["git", "-C", str(sdk_dir), "apply", str(p.resolve())],
            check=True,
            capture_output=True,
            text=True,
        )
        print(f"[APPLIED] {name} sha256={digest}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Validate and apply bk_avdk_smp SDK patches")
    parser.add_argument(
        "--manifest",
        default=str(REPO_ROOT / "sdk_patches/bk_avdk_smp/manifest.yaml"),
        help="Path to patch manifest.yaml",
    )
    parser.add_argument("--sdk-dir", help="Path to bk_avdk_smp checkout")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--validate-only", action="store_true", help="Validate manifest and patch SHA-256 only")
    group.add_argument("--check", action="store_true", help="Verify SDK checkout and run git apply --check")
    group.add_argument("--apply", action="store_true", help="Verify SDK checkout and apply patches in order")

    args = parser.parse_args(argv)
    try:
        info = load_and_validate_patch_manifest(Path(args.manifest))
        print(f"patch_manifest={info['manifest_path']}")
        print(f"base_peeled_commit_sha={info['base_peeled_commit_sha']}")
        if args.validate_only:
            for name, _, digest in info["patches"]:
                print(f"[VALID] {name} sha256={digest}")
            return 0
        if not args.sdk_dir:
            raise ManifestValidationError("--sdk-dir is required for --check or --apply")
        check_or_apply_patches(Path(args.sdk_dir), info, apply_mode=args.apply)
    except (ManifestValidationError, subprocess.CalledProcessError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
