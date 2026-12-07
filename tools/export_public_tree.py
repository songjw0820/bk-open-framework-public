#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Export a clean sourceless public repository tree based on prebuilt/export_rules.yaml."""

from __future__ import annotations

import argparse
from pathlib import Path
import shutil
import sys
from typing import Any, Dict, List, Set

import yaml

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.bk_manifest import ManifestValidationError
from tools.bk_prebuilt import DEFAULT_MANIFEST_REL, load_prebuilt_manifest
from tools.package_prebuilt import scan_binary_for_secrets

DEFAULT_RULES_REL = Path("prebuilt/export_rules.yaml")


def load_export_rules(path: Path) -> Dict[str, Any]:
    path = Path(path)
    if not path.is_file():
        raise ManifestValidationError(f"Export rules file not found: {path}")
    data = yaml.safe_load(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict) or data.get("schema_version") != 1:
        raise ManifestValidationError(f"Invalid export rules schema in {path}")
    whitelist = data.get("sealed_component_whitelist")
    strip_paths = data.get("strip_paths")
    exclude_top = data.get("exclude_top_level")
    if not isinstance(whitelist, list) or not whitelist or not all(isinstance(p, str) and p.strip() for p in whitelist):
        raise ManifestValidationError(f"'sealed_component_whitelist' must be a non-empty list in {path}")
    if not isinstance(strip_paths, list) or not all(isinstance(p, str) and p.strip() for p in strip_paths):
        raise ManifestValidationError(f"'strip_paths' must be a list of relative paths in {path}")
    if not isinstance(exclude_top, list) or not all(isinstance(p, str) and p.strip() for p in exclude_top):
        raise ManifestValidationError(f"'exclude_top_level' must be a list of names in {path}")
    return data


def _is_under_any(rel_posix: str, prefixes: List[str]) -> bool:
    for prefix in prefixes:
        norm = prefix.strip().rstrip("/")
        if rel_posix == norm or rel_posix.startswith(norm + "/"):
            return True
    return False


def _is_allowed_in_sealed_component(
    rel_posix: str,
    sealed_components: Set[str],
    whitelist: List[str],
) -> bool:
    """For any path under components/<sealed>/, enforce strict whitelist."""
    parts = rel_posix.split("/")
    if len(parts) < 2 or parts[0] != "components" or parts[1] not in sealed_components:
        return True
    if len(parts) == 2:
        return True
    sub_rel = "/".join(parts[2:])
    return _is_under_any(sub_rel, whitelist)


def export_public_tree(
    src_root: Path,
    out_dir: Path,
    rules_path: Path,
    manifest_path: Path,
    clean_out: bool = False,
) -> Dict[str, Any]:
    src_root = Path(src_root).resolve()
    out_dir = Path(out_dir).resolve()
    if out_dir == src_root or src_root in out_dir.parents:
        raise ManifestValidationError(f"Refusing to export inside source repo: {out_dir}")

    rules = load_export_rules(rules_path)
    manifest = load_prebuilt_manifest(manifest_path)

    sealed_components: Set[str] = set(manifest["components"].keys())
    whitelist: List[str] = [p.strip().rstrip("/") for p in rules["sealed_component_whitelist"]]
    strip_paths: List[str] = [p.strip().rstrip("/") for p in rules["strip_paths"]]
    exclude_top = set(rules["exclude_top_level"])

    if out_dir.exists():
        if not clean_out:
            raise ManifestValidationError(f"Output directory already exists (pass --clean): {out_dir}")
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    copied_files = 0
    skipped_files = 0

    for entry in sorted(src_root.iterdir()):
        if entry.name in exclude_top or entry.name.startswith("build-") or entry.name == "build_host":
            continue
        if entry.is_file() or entry.is_symlink():
            rel = entry.relative_to(src_root).as_posix()
            if _is_under_any(rel, strip_paths):
                skipped_files += 1
                continue
            shutil.copy2(entry, out_dir / rel)
            copied_files += 1
        elif entry.is_dir():
            for item in sorted(entry.rglob("*")):
                if "__pycache__" in item.parts or item.suffix in {".pyc", ".pyo"}:
                    continue
                rel = item.relative_to(src_root).as_posix()
                if _is_under_any(rel, strip_paths) or not _is_allowed_in_sealed_component(
                    rel, sealed_components, whitelist
                ):
                    if item.is_file():
                        skipped_files += 1
                    continue
                target = out_dir / rel
                if item.is_dir():
                    target.mkdir(parents=True, exist_ok=True)
                elif item.is_file():
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(item, target)
                    copied_files += 1

    # Sync manifest into exported tree (supports overriding with freshly generated CI manifest).
    out_manifest = out_dir / DEFAULT_MANIFEST_REL
    out_manifest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(manifest_path, out_manifest)

    # Anti-leak verification:
    # 1) No stripped paths remain.
    leaked = [p for p in strip_paths if (out_dir / p).exists()]
    if leaked:
        raise ManifestValidationError(f"Export leak detected; stripped path(s) still exist: {leaked}")

    # 2) Every sealed component keeps required public API files, zero .c files, and zero private key material.
    for comp_name in sorted(sealed_components):
        comp_dir = out_dir / "components" / comp_name
        for req in ("CMakeLists.txt", "Kconfig", "include"):
            if not (comp_dir / req).exists():
                raise ManifestValidationError(
                    f"Exported prebuilt component '{comp_name}' is missing required '{req}'"
                )
        leaked_c = sorted(str(p.relative_to(out_dir)) for p in comp_dir.rglob("*.c"))
        if leaked_c:
            raise ManifestValidationError(
                f"Export leak detected; C source file(s) present under sealed component '{comp_name}': {leaked_c}"
            )
        for fpath in comp_dir.rglob("*"):
            if fpath.is_file():
                findings = scan_binary_for_secrets(fpath, src_root)
                if findings:
                    raise ManifestValidationError(
                        f"Secret leak detected in exported file {fpath.relative_to(out_dir)}: {findings}"
                    )

    return {
        "out_dir": str(out_dir),
        "copied_files": copied_files,
        "skipped_files": skipped_files,
        "stripped_paths": strip_paths,
        "sealed_component_whitelist": whitelist,
        "prebuilt_components": sorted(sealed_components),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", required=True, help="Destination directory for exported public tree")
    parser.add_argument(
        "--src-root",
        default=str(REPO_ROOT),
        help="Internal source repository root (default: detected from script location)",
    )
    parser.add_argument(
        "--rules",
        default=str(REPO_ROOT / DEFAULT_RULES_REL),
        help="Path to export rules YAML (default: prebuilt/export_rules.yaml)",
    )
    parser.add_argument(
        "--manifest",
        default=str(REPO_ROOT / DEFAULT_MANIFEST_REL),
        help="Path to prebuilt/manifest.yaml to embed in exported tree",
    )
    parser.add_argument("--clean", action="store_true", help="Remove existing --out-dir before exporting")
    args = parser.parse_args(argv)

    try:
        summary = export_public_tree(
            src_root=Path(args.src_root),
            out_dir=Path(args.out_dir),
            rules_path=Path(args.rules),
            manifest_path=Path(args.manifest),
            clean_out=args.clean,
        )
    except ManifestValidationError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    print(f"exported_dir={summary['out_dir']}")
    print(f"copied_files={summary['copied_files']}")
    print(f"skipped_files={summary['skipped_files']}")
    print(f"prebuilt_components={','.join(summary['prebuilt_components'])}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
