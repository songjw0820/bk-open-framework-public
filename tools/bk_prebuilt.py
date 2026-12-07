# SPDX-License-Identifier: Apache-2.0
"""Prebuilt static library (.a + abi_manifest.json) manifest validation and fetch logic."""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import tarfile
import tempfile
from typing import Any, Dict, Iterable, List, Optional
from urllib.parse import urlparse
import urllib.request

import yaml

from tools.bk_manifest import ManifestValidationError

GITHUB_AUTH_HOSTS = frozenset({"github.com", "api.github.com"})

FULL_SHA_RE = re.compile(r"^[0-9a-f]{40}$")
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")

DEFAULT_MANIFEST_REL = Path("prebuilt/manifest.yaml")
DEFAULT_PREBUILT_DIR_REL = Path("external/bk_prebuilt")
FETCH_MARKER_NAME = ".archive.sha256"


def compute_file_sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def load_prebuilt_manifest(path: Path) -> Dict[str, Any]:
    path = Path(path)
    if not path.is_file():
        raise ManifestValidationError(f"Prebuilt manifest not found: {path}")
    data = yaml.safe_load(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise ManifestValidationError(f"Prebuilt manifest must be a YAML mapping: {path}")

    if data.get("schema_version") != 1:
        raise ManifestValidationError(f"Unsupported prebuilt manifest schema_version: {data.get('schema_version')!r}")

    sdk_sha = data.get("sdk_peeled_commit_sha")
    if not isinstance(sdk_sha, str) or not FULL_SHA_RE.match(sdk_sha):
        raise ManifestValidationError(
            f"prebuilt manifest 'sdk_peeled_commit_sha' must be 40-char lowercase hex: {sdk_sha!r}"
        )

    patches_sha = data.get("sdk_patches_manifest_sha256")
    if patches_sha is not None and (not isinstance(patches_sha, str) or not SHA256_RE.match(patches_sha)):
        raise ManifestValidationError(
            f"prebuilt manifest 'sdk_patches_manifest_sha256' must be 64-char lowercase hex: {patches_sha!r}"
        )

    toolchain_ver = data.get("toolchain_version")
    if not isinstance(toolchain_ver, str) or not toolchain_ver.strip():
        raise ManifestValidationError("prebuilt manifest requires non-empty 'toolchain_version'")

    components = data.get("components")
    if not isinstance(components, dict) or not components:
        raise ManifestValidationError("prebuilt manifest requires non-empty 'components' mapping")

    for comp_name, entry in components.items():
        if not isinstance(comp_name, str) or not comp_name.strip():
            raise ManifestValidationError(f"Invalid component name in prebuilt manifest: {comp_name!r}")
        if not isinstance(entry, dict):
            raise ManifestValidationError(f"Component '{comp_name}' entry must be a mapping")
        for field in ("version", "soc", "archive", "url", "sha256"):
            val = entry.get(field)
            if not isinstance(val, str) or not val.strip():
                raise ManifestValidationError(f"Component '{comp_name}' missing non-empty field '{field}'")
        if not SHA256_RE.match(entry["sha256"]):
            raise ManifestValidationError(
                f"Component '{comp_name}' field 'sha256' must be 64-char lowercase hex: {entry['sha256']!r}"
            )
        if "requires_sdk_patches" in entry and not isinstance(entry["requires_sdk_patches"], bool):
            raise ManifestValidationError(
                f"Component '{comp_name}' field 'requires_sdk_patches' must be a boolean"
            )

    return data


def _select_components(manifest: Dict[str, Any], components: Optional[Iterable[str]]) -> List[str]:
    all_comps = manifest["components"]
    if not components:
        return sorted(all_comps.keys())
    selected: List[str] = []
    for name in components:
        if name not in all_comps:
            raise ManifestValidationError(
                f"Unknown prebuilt component '{name}' (available: {', '.join(sorted(all_comps))})"
            )
        if name not in selected:
            selected.append(name)
    return selected


def resolve_archive_source(
    entry: Dict[str, Any],
    local_dir: Optional[Path] = None,
    mirror_base: Optional[str] = None,
) -> tuple[str, str]:
    """Return (kind, location) where kind is 'local' or 'url'."""
    if local_dir is not None:
        return ("local", str(Path(local_dir) / entry["archive"]))
    mirror = mirror_base if mirror_base is not None else os.environ.get("BK_PREBUILT_MIRROR", "").strip()
    if mirror:
        return ("url", f"{mirror.rstrip('/')}/{entry['archive']}")
    return ("url", entry["url"])


def _is_github_auth_url(url: str) -> bool:
    parsed = urlparse(url)
    return parsed.scheme == "https" and (parsed.hostname or "").lower() in GITHUB_AUTH_HOSTS


class _StripAuthRedirectHandler(urllib.request.HTTPRedirectHandler):
    """Strip Authorization header whenever redirecting across hosts/schemes/ports."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        new_req = super().redirect_request(req, fp, code, msg, headers, newurl)
        if new_req is None:
            return None
        old_p = urlparse(req.full_url)
        new_p = urlparse(new_req.full_url)
        same_origin = (
            old_p.scheme.lower() == new_p.scheme.lower()
            and (old_p.hostname or "").lower() == (new_p.hostname or "").lower()
            and old_p.port == new_p.port
        )
        if not same_origin:
            for key in list(new_req.headers.keys()):
                if key.lower() == "authorization":
                    del new_req.headers[key]
            for key in list(new_req.unredirected_hdrs.keys()):
                if key.lower() == "authorization":
                    del new_req.unredirected_hdrs[key]
        return new_req


def build_download_request(url: str, token: Optional[str] = None) -> urllib.request.Request:
    headers = {"User-Agent": "bk-open-framework-fetch/1"}
    if token and _is_github_auth_url(url):
        headers["Authorization"] = f"Bearer {token}"
        if "/releases/assets/" in url:
            headers["Accept"] = "application/octet-stream"
    return urllib.request.Request(url, headers=headers)


def _download_url(url: str, dest_file: Path, token: Optional[str] = None) -> None:
    req = build_download_request(url, token=token)
    opener = urllib.request.build_opener(_StripAuthRedirectHandler())
    with opener.open(req, timeout=60) as resp, dest_file.open("wb") as out:
        shutil.copyfileobj(resp, out)


def _safe_extract_tar(archive_path: Path, target_dir: Path) -> None:
    target_resolved = target_dir.resolve()
    with tarfile.open(archive_path, "r:*") as tf:
        members = tf.getmembers()
        for member in members:
            member_path = (target_dir / member.name).resolve()
            if not member_path.is_relative_to(target_resolved):
                raise ManifestValidationError(f"Unsafe tar member path escapes destination: {member.name!r}")
            if member.issym() or member.islnk():
                raise ManifestValidationError(f"Refusing symlink/hardlink in prebuilt archive: {member.name!r}")
        for member in members:
            if member.isdir():
                (target_dir / member.name).mkdir(parents=True, exist_ok=True)
            elif member.isfile():
                dest_file = target_dir / member.name
                dest_file.parent.mkdir(parents=True, exist_ok=True)
                src = tf.extractfile(member)
                if src is None:
                    raise ManifestValidationError(f"Failed to read tar member: {member.name}")
                with src, dest_file.open("wb") as out:
                    shutil.copyfileobj(src, out)


def verify_extracted_component(
    comp_name: str,
    entry: Dict[str, Any],
    manifest: Dict[str, Any],
    comp_dir: Path,
) -> Dict[str, Any]:
    lib_path = comp_dir / f"lib{comp_name}.a"
    abi_path = comp_dir / "abi_manifest.json"
    if not lib_path.is_file():
        raise ManifestValidationError(f"Missing prebuilt library: {lib_path}")
    if not abi_path.is_file():
        raise ManifestValidationError(f"Missing ABI manifest: {abi_path}")

    try:
        abi = json.loads(abi_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise ManifestValidationError(f"Invalid JSON in {abi_path}: {exc}") from exc

    if abi.get("component") != comp_name:
        raise ManifestValidationError(
            f"ABI manifest component mismatch in {abi_path}: expected '{comp_name}', got {abi.get('component')!r}"
        )
    if abi.get("soc") != entry["soc"]:
        raise ManifestValidationError(
            f"ABI manifest soc mismatch in {abi_path}: expected '{entry['soc']}', got {abi.get('soc')!r}"
        )
    if abi.get("sdk_peeled_commit_sha") != manifest["sdk_peeled_commit_sha"]:
        raise ManifestValidationError(
            f"ABI manifest SDK SHA mismatch for '{comp_name}': "
            f"expected {manifest['sdk_peeled_commit_sha']}, got {abi.get('sdk_peeled_commit_sha')!r}"
        )

    abi_macros = abi.get("compile_macros")
    if isinstance(abi_macros, dict) and abi_macros.get("CONFIG_BK_OF_CARPLAY_EMBED_SW_TEST_AUTH") == "1":
        raise ManifestValidationError(
            f"Refusing prebuilt '{comp_name}': ABI manifest reports embedded development test auth enabled"
        )

    expected_lib_sha = abi.get("library_sha256")
    if not isinstance(expected_lib_sha, str) or not SHA256_RE.match(expected_lib_sha):
        raise ManifestValidationError(f"ABI manifest missing valid 'library_sha256': {abi_path}")
    actual_lib_sha = compute_file_sha256(lib_path)
    if actual_lib_sha != expected_lib_sha:
        raise ManifestValidationError(
            f"Library SHA-256 mismatch for '{comp_name}': expected {expected_lib_sha}, got {actual_lib_sha}"
        )
    return abi


def fetch_prebuilt_components(
    manifest_path: Path,
    dest_root: Path,
    components: Optional[Iterable[str]] = None,
    local_dir: Optional[Path] = None,
    dry_run: bool = False,
) -> List[str]:
    manifest = load_prebuilt_manifest(manifest_path)
    selected = _select_components(manifest, components)
    dest_root = Path(dest_root)
    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN") or None
    messages: List[str] = []

    for comp_name in selected:
        entry = manifest["components"][comp_name]
        soc = entry["soc"]
        expected_sha = entry["sha256"]
        comp_dir = dest_root / soc / comp_name
        marker_path = comp_dir / FETCH_MARKER_NAME
        src_kind, src_loc = resolve_archive_source(entry, local_dir=local_dir)

        summary = (
            f"[prebuilt:{comp_name}] soc={soc} version={entry['version']} "
            f"sha256={expected_sha[:12]} source={src_loc} dest={comp_dir}"
        )
        if dry_run:
            messages.append(summary)
            continue

        if marker_path.is_file() and marker_path.read_text(encoding="utf-8").strip() == expected_sha:
            try:
                verify_extracted_component(comp_name, entry, manifest, comp_dir)
                messages.append(f"{summary} (cached)")
                continue
            except ManifestValidationError:
                pass

        with tempfile.TemporaryDirectory(prefix=f"bk_prebuilt_{comp_name}_") as tmp_str:
            tmp_dir = Path(tmp_str)
            archive_path = tmp_dir / entry["archive"]
            if src_kind == "local":
                local_file = Path(src_loc)
                if not local_file.is_file():
                    raise ManifestValidationError(f"Local prebuilt archive not found: {local_file}")
                shutil.copy2(local_file, archive_path)
            else:
                try:
                    _download_url(src_loc, archive_path, token=token)
                except Exception as exc:
                    raise ManifestValidationError(
                        f"Failed to download prebuilt '{comp_name}' from {src_loc}: {exc}"
                    ) from exc

            actual_sha = compute_file_sha256(archive_path)
            if actual_sha != expected_sha:
                raise ManifestValidationError(
                    f"Archive SHA-256 mismatch for '{comp_name}': expected {expected_sha}, got {actual_sha}"
                )

            extract_stage = tmp_dir / "extracted"
            extract_stage.mkdir(parents=True, exist_ok=True)
            _safe_extract_tar(archive_path, extract_stage)
            verify_extracted_component(comp_name, entry, manifest, extract_stage)

            if comp_dir.exists():
                shutil.rmtree(comp_dir)
            comp_dir.parent.mkdir(parents=True, exist_ok=True)
            shutil.move(str(extract_stage), str(comp_dir))
            marker_path.write_text(expected_sha + "\n", encoding="utf-8")

        messages.append(f"{summary} (fetched)")

    return messages


def verify_prebuilt_state(
    repo_root: Path,
    manifest_path: Path,
    dest_root: Path,
    platform_manifest: Optional[Dict[str, Any]] = None,
    require_extracted_for_sourceless: bool = True,
) -> List[str]:
    """Validate prebuilt manifest alignment with repo SDK/patches and verify extracted .a files."""
    manifest = load_prebuilt_manifest(manifest_path)

    platform_soc = None
    if platform_manifest is not None:
        platform_soc = str(platform_manifest.get("chip", "")).lower() or None

    matching_entries = [
        (comp_name, entry)
        for comp_name, entry in sorted(manifest["components"].items())
        if platform_soc is None or entry["soc"].lower() == platform_soc
    ]
    if platform_manifest is not None and not matching_entries:
        return []

    if platform_manifest is not None:
        plat_sdk_sha = platform_manifest["sdk"]["peeled_commit_sha"]
        if manifest["sdk_peeled_commit_sha"] != plat_sdk_sha:
            raise ManifestValidationError(
                f"Prebuilt manifest sdk_peeled_commit_sha ({manifest['sdk_peeled_commit_sha']}) "
                f"does not match platform manifest ({plat_sdk_sha})"
            )

    expected_patches_sha = manifest.get("sdk_patches_manifest_sha256")
    if expected_patches_sha is not None:
        patch_manifest_path = repo_root / "sdk_patches" / "bk_avdk_smp" / "manifest.yaml"
        if not patch_manifest_path.is_file():
            raise ManifestValidationError(f"Missing SDK patch manifest: {patch_manifest_path}")
        actual_patches_sha = compute_file_sha256(patch_manifest_path)
        if actual_patches_sha != expected_patches_sha:
            raise ManifestValidationError(
                f"Prebuilt manifest sdk_patches_manifest_sha256 ({expected_patches_sha}) "
                f"does not match {patch_manifest_path.relative_to(repo_root)} ({actual_patches_sha})"
            )

    verified: List[str] = []
    for comp_name, entry in matching_entries:
        comp_src_dir = repo_root / "components" / comp_name / "src"
        comp_prebuilt_dir = Path(dest_root) / entry["soc"] / comp_name
        has_src = comp_src_dir.is_dir()
        has_prebuilt = (comp_prebuilt_dir / f"lib{comp_name}.a").is_file()

        if has_prebuilt or (require_extracted_for_sourceless and not has_src):
            verify_extracted_component(comp_name, entry, manifest, comp_prebuilt_dir)
            verified.append(f"{comp_name}@{entry['version']}({entry['soc']})")

    return verified
