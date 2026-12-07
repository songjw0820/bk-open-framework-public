#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Package a compiled BK Open Framework component .a into a deterministic prebuilt archive."""

from __future__ import annotations

import argparse
import gzip
import json
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
from typing import Any, Dict, List, Optional

import yaml

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.bk_manifest import load_manifest
from tools.bk_prebuilt import compute_file_sha256

DEFAULT_DOCKER_IMAGE = "bekencorp/armino-idk:1.5"
DEFAULT_CONTAINER_TOOLCHAIN = "/opt/arm-gnu-toolchain-14.3.rel1-x86_64-arm-none-eabi/bin"
NM_LINE_RE = re.compile(r"^[0-9a-fA-F]+\s+([A-Za-z?])\s+(\S+)$")


def parse_exports_file(path: Path) -> List[str]:
    symbols: List[str] = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].strip()
        if line and line not in symbols:
            symbols.append(line)
    if not symbols:
        raise ValueError(f"Export symbol list is empty: {path}")
    return symbols


def parse_global_defined_symbols(nm_output: str) -> set[str]:
    """Parse `nm --defined-only` output and return globally visible defined symbols."""
    globals_set: set[str] = set()
    for line in nm_output.splitlines():
        m = NM_LINE_RE.match(line.strip())
        if not m:
            continue
        sym_type, sym_name = m.group(1), m.group(2)
        if sym_type.isupper() and sym_type != "U":
            globals_set.add(sym_name)
    return globals_set


def detect_container_toolchain_dir(cmake_cache: Path) -> str:
    if cmake_cache.is_file():
        for line in cmake_cache.read_text(encoding="utf-8", errors="ignore").splitlines():
            if line.startswith("CMAKE_OBJCOPY:FILEPATH=") or line.startswith("CMAKE_STRIP:FILEPATH="):
                tool_path = line.split("=", 1)[1].strip()
                if tool_path:
                    return str(Path(tool_path).parent)
    return DEFAULT_CONTAINER_TOOLCHAIN


def _run_binutils_pipeline(
    input_lib: Path,
    exports_list: List[str],
    out_lib: Path,
    toolchain_dir: str,
    docker_image: Optional[str],
) -> tuple[str, List[str]]:
    """Strip debug info, localize non-exported globals, and verify exported symbols."""
    with tempfile.TemporaryDirectory(prefix="bk_pkg_prebuilt_") as tmp_str:
        tmp_dir = Path(tmp_str)
        work_in = tmp_dir / input_lib.name
        shutil.copy2(input_lib, work_in)
        exports_file = tmp_dir / "exports.sym"
        exports_file.write_text("\n".join(exports_list) + "\n", encoding="utf-8")
        work_out = tmp_dir / out_lib.name
        ver_file = tmp_dir / "toolchain_version.txt"
        nm_after_file = tmp_dir / "nm_after.txt"
        sections_after_file = tmp_dir / "sections_after.txt"

        if docker_image:
            base = "/work"
            prefix = f"{toolchain_dir}/arm-none-eabi-"
        else:
            base = str(tmp_dir)
            prefix = f"{toolchain_dir}/arm-none-eabi-" if toolchain_dir else "arm-none-eabi-"

        script = "\n".join(
            [
                "set -euo pipefail",
                f'TC_GCC={shlex.quote(prefix + "gcc")}',
                f'TC_AR={shlex.quote(prefix + "ar")}',
                f'TC_LD={shlex.quote(prefix + "ld")}',
                f'TC_OBJCOPY={shlex.quote(prefix + "objcopy")}',
                f'TC_STRIP={shlex.quote(prefix + "strip")}',
                f'TC_NM={shlex.quote(prefix + "nm")}',
                f'TC_OBJDUMP={shlex.quote(prefix + "objdump")}',
                f'"$TC_GCC" --version | head -n 1 > {shlex.quote(base + "/toolchain_version.txt")}',
                f'mkdir -p {shlex.quote(base + "/objs")}',
                f'cd {shlex.quote(base + "/objs")}',
                f'"$TC_AR" x {shlex.quote(base + "/" + work_in.name)}',
                'shopt -s nullglob',
                'objs=(*.o *.obj)',
                'if [ "${#objs[@]}" -eq 0 ]; then echo "ERROR: archive has no object files" >&2; exit 1; fi',
                f'merged={shlex.quote(base + "/merged.o")}',
                '"$TC_LD" -r -o "$merged" "${objs[@]}"',
                f'"$TC_OBJCOPY" --keep-global-symbols={shlex.quote(base + "/exports.sym")} "$merged"',
                '"$TC_STRIP" --strip-debug --strip-unneeded "$merged"',
                f'rm -f {shlex.quote(base + "/" + work_out.name)}',
                f'"$TC_AR" rcsD {shlex.quote(base + "/" + work_out.name)} "$merged"',
                f'"$TC_NM" --defined-only {shlex.quote(base + "/" + work_out.name)} > {shlex.quote(base + "/nm_after.txt")}',
                f'"$TC_OBJDUMP" -h {shlex.quote(base + "/" + work_out.name)} > {shlex.quote(base + "/sections_after.txt")}',
            ]
        )

        if docker_image:
            cmd = [
                "docker",
                "run",
                "--rm",
                "--platform",
                "linux/amd64",
                "-v",
                f"{tmp_dir}:/work",
                docker_image,
                "bash",
                "-lc",
                script,
            ]
        else:
            cmd = ["bash", "-lc", script]

        res = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if res.returncode != 0:
            raise RuntimeError(
                f"Binutils packaging failed (rc={res.returncode}):\n{res.stdout}\n{res.stderr}"
            )

        sections_text = sections_after_file.read_text(encoding="utf-8")
        if ".debug_info" in sections_text or ".debug_line" in sections_text:
            raise RuntimeError("Stripped library still contains DWARF .debug_* sections")

        actual_globals = parse_global_defined_symbols(nm_after_file.read_text(encoding="utf-8"))
        expected_globals = set(exports_list)
        missing = sorted(expected_globals - actual_globals)
        unexpected = sorted(actual_globals - expected_globals)
        if missing:
            raise RuntimeError(f"Expected exported symbol(s) missing from {out_lib.name}: {missing}")
        if unexpected:
            raise RuntimeError(f"Unexpected global symbol(s) leaked in {out_lib.name}: {unexpected}")

        out_lib.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(work_out, out_lib)
        toolchain_ver = ver_file.read_text(encoding="utf-8").strip()
        return toolchain_ver, sorted(actual_globals)


def create_deterministic_tarball(files: Dict[str, Path], archive_path: Path) -> None:
    archive_path.parent.mkdir(parents=True, exist_ok=True)
    with archive_path.open("wb") as raw:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw, compresslevel=9, mtime=0) as gz:
            with tarfile.open(fileobj=gz, mode="w") as tf:
                for arcname in sorted(files.keys()):
                    src = files[arcname]
                    info = tf.gettarinfo(str(src), arcname=arcname)
                    info.uid = 0
                    info.gid = 0
                    info.uname = ""
                    info.gname = ""
                    info.mtime = 0
                    info.mode = 0o644
                    with src.open("rb") as fh:
                        tf.addfile(info, fh)


def update_prebuilt_manifest_file(
    manifest_path: Path,
    component: str,
    version: str,
    soc: str,
    archive_name: str,
    archive_sha256: str,
    sdk_peeled_commit_sha: str,
    sdk_patches_manifest_sha256: Optional[str],
    toolchain_version: str,
    release_url: str,
    requires_sdk_patches: bool,
) -> None:
    if manifest_path.is_file():
        data = yaml.safe_load(manifest_path.read_text(encoding="utf-8")) or {}
    else:
        data = {}
    data["schema_version"] = 1
    data["sdk_peeled_commit_sha"] = sdk_peeled_commit_sha
    if sdk_patches_manifest_sha256 is not None:
        data["sdk_patches_manifest_sha256"] = sdk_patches_manifest_sha256
    data["toolchain_version"] = toolchain_version
    comps = data.setdefault("components", {})
    comps[component] = {
        "version": version,
        "soc": soc,
        "archive": archive_name,
        "url": release_url,
        "sha256": archive_sha256,
        "requires_sdk_patches": requires_sdk_patches,
    }
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    header = "# SPDX-License-Identifier: Apache-2.0\n"
    manifest_path.write_text(header + yaml.safe_dump(data, sort_keys=False), encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--component", required=True, help="Component name (e.g. bk_net_diag)")
    parser.add_argument("--version", required=True, help="Semantic version (e.g. 0.1.0)")
    parser.add_argument("--soc", default="bk7259", help="Target SoC (default: bk7259)")
    parser.add_argument(
        "--platform-manifest",
        default=str(REPO_ROOT / "platforms" / "bk7259_minimal.yaml"),
        help="Platform manifest providing locked sdk.peeled_commit_sha",
    )
    parser.add_argument(
        "--input-lib",
        help="Path to compiled lib<component>.a (default: auto-detect under .build/sdk/bk_avdk_smp)",
    )
    parser.add_argument(
        "--exports",
        help="Path to exports.sym (default: components/<component>/exports.sym)",
    )
    parser.add_argument(
        "--out-dir",
        default=str(REPO_ROOT / "dist" / "prebuilt"),
        help="Output directory for .tar.gz and debug symbol backup",
    )
    parser.add_argument(
        "--docker-image",
        default=DEFAULT_DOCKER_IMAGE,
        help=f"Docker image with ARM binutils (pass '' to use host binutils; default: {DEFAULT_DOCKER_IMAGE})",
    )
    parser.add_argument(
        "--toolchain-dir",
        help="Binutils directory inside container or on host (auto-detected from CMakeCache.txt)",
    )
    parser.add_argument(
        "--requires-sdk-patches",
        action="store_true",
        help="Mark this component as requiring sdk_patches in manifest",
    )
    parser.add_argument(
        "--update-manifest",
        help="Optional path to prebuilt/manifest.yaml to create/update",
    )
    parser.add_argument(
        "--release-repo",
        default="songjw0820/bk-open-framework-public",
        help="GitHub owner/repo for Release download URL",
    )
    parser.add_argument(
        "--release-tag",
        help="GitHub Release tag (default: prebuilt-v<version>)",
    )
    args = parser.parse_args(argv)

    comp = args.component
    soc = args.soc
    plat = load_manifest(Path(args.platform_manifest))
    sdk_sha = plat["sdk"]["peeled_commit_sha"]

    default_build_ap = REPO_ROOT / ".build" / "sdk" / "bk_avdk_smp" / "build" / soc / "app" / f"{soc}_ap"
    input_lib = Path(args.input_lib) if args.input_lib else (default_build_ap / "armino" / comp / f"lib{comp}.a")
    if not input_lib.is_file():
        print(f"ERROR: compiled library not found: {input_lib}", file=sys.stderr)
        return 1

    exports_path = Path(args.exports) if args.exports else (REPO_ROOT / "components" / comp / "exports.sym")
    if not exports_path.is_file():
        print(f"ERROR: exports symbol list not found: {exports_path}", file=sys.stderr)
        return 1
    exports_list = parse_exports_file(exports_path)

    patch_manifest = REPO_ROOT / "sdk_patches" / "bk_avdk_smp" / "manifest.yaml"
    patches_sha = compute_file_sha256(patch_manifest) if patch_manifest.is_file() else None

    toolchain_dir = args.toolchain_dir or detect_container_toolchain_dir(default_build_ap / "CMakeCache.txt")
    docker_image = args.docker_image.strip() or None

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    debug_dir = out_dir / "debug" / soc / comp
    debug_dir.mkdir(parents=True, exist_ok=True)
    debug_backup = debug_dir / f"lib{comp}.debug.a"
    shutil.copy2(input_lib, debug_backup)

    with tempfile.TemporaryDirectory(prefix="bk_pkg_stage_") as stage_str:
        stage_dir = Path(stage_str)
        stripped_lib = stage_dir / f"lib{comp}.a"
        toolchain_ver, actual_symbols = _run_binutils_pipeline(
            input_lib=input_lib,
            exports_list=exports_list,
            out_lib=stripped_lib,
            toolchain_dir=toolchain_dir,
            docker_image=docker_image,
        )
        lib_sha = compute_file_sha256(stripped_lib)
        abi_manifest: Dict[str, Any] = {
            "schema_version": 1,
            "component": comp,
            "version": args.version,
            "soc": soc,
            "sdk_peeled_commit_sha": sdk_sha,
            "sdk_patches_manifest_sha256": patches_sha,
            "toolchain_version": toolchain_ver,
            "library_file": f"lib{comp}.a",
            "library_sha256": lib_sha,
            "exported_symbols": actual_symbols,
        }
        abi_path = stage_dir / "abi_manifest.json"
        abi_path.write_text(json.dumps(abi_manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")

        archive_name = f"{comp}-v{args.version}-{soc}-sdk{sdk_sha[:8]}.tar.gz"
        archive_path = out_dir / archive_name
        create_deterministic_tarball(
            {
                f"lib{comp}.a": stripped_lib,
                "abi_manifest.json": abi_path,
            },
            archive_path,
        )

    archive_sha = compute_file_sha256(archive_path)
    tag = args.release_tag or f"prebuilt-v{args.version}"
    release_url = f"https://github.com/{args.release_repo}/releases/download/{tag}/{archive_name}"

    if args.update_manifest:
        update_prebuilt_manifest_file(
            manifest_path=Path(args.update_manifest),
            component=comp,
            version=args.version,
            soc=soc,
            archive_name=archive_name,
            archive_sha256=archive_sha,
            sdk_peeled_commit_sha=sdk_sha,
            sdk_patches_manifest_sha256=patches_sha,
            toolchain_version=toolchain_ver,
            release_url=release_url,
            requires_sdk_patches=args.requires_sdk_patches,
        )

    print(f"archive={archive_path}")
    print(f"archive_sha256={archive_sha}")
    print(f"library_sha256={lib_sha}")
    print(f"debug_backup={debug_backup}")
    print(f"toolchain_version={toolchain_ver}")
    print(f"exported_symbols={len(actual_symbols)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
