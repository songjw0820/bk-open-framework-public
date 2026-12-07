#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Verify that docs/architecture.md stays in sync with repo ports and examples."""

from __future__ import annotations

import argparse
from pathlib import Path
import re
import sys

REPO_ROOT = Path(__file__).resolve().parents[1]

PORT_PARENTHETICAL_RE = re.compile(r"（[^）]*）|\([^)]*\)")
PORT_TOKEN_RE = re.compile(r"^[a-z0-9][a-z0-9_-]*$")
VERSIONED_PORT_REF_RE = re.compile(r"\bbk\d{4}_v\d+(?!\.\d)\b")
EXAMPLES_ROW_RE = re.compile(r"^\|\s*`examples/`\s*\|\s*(.+?)\s*\|$", re.MULTILINE)
BACKTICK_TOKEN_RE = re.compile(r"`([^`]+)`")
LEGACY_NUMBERED_EXAMPLE_RE = re.compile(r"(?:^|[^0-9a-zA-Z_])0[1-9](?:_|`|~)")


def discover_repo_ports(repo_root: Path = REPO_ROOT) -> set[str]:
    """Return port backend directory names under components/bk_port/."""
    port_root = repo_root / "components" / "bk_port"
    if not port_root.is_dir():
        raise FileNotFoundError(f"Port directory not found: {port_root}")
    ports: set[str] = set()
    for entry in port_root.iterdir():
        if not entry.is_dir():
            continue
        if entry.name in {"include", "tests"} or entry.name.startswith((".", "_")):
            continue
        if any(entry.glob("*.c")):
            ports.add(entry.name)
    return ports


def discover_repo_examples(repo_root: Path = REPO_ROOT) -> set[str]:
    """Return example directory names under examples/."""
    examples_root = repo_root / "examples"
    if not examples_root.is_dir():
        raise FileNotFoundError(f"Examples directory not found: {examples_root}")
    return {
        entry.name
        for entry in examples_root.iterdir()
        if entry.is_dir() and not entry.name.startswith((".", "_"))
    }


def extract_doc_ports(doc_text: str) -> list[str]:
    """Extract port backend names from the bk_port layer line in docs/architecture.md."""
    lines = doc_text.splitlines()
    raw_port_line: str | None = None
    for idx, line in enumerate(lines[:-1]):
        if "bk_port" in line and "│" in lines[idx + 1]:
            raw_port_line = lines[idx + 1].split("│", 1)[1].strip()
            break
    if raw_port_line is None:
        raise ValueError("Could not find bk_port backend line in architecture diagram")

    cleaned = PORT_PARENTHETICAL_RE.sub("", raw_port_line)
    tokens = [
        part.strip().strip("`")
        for part in re.split(r"[/、,]", cleaned)
        if part.strip().strip("`")
    ]
    if not tokens:
        raise ValueError(f"No port names found on bk_port line: {raw_port_line!r}")

    invalid = [tok for tok in tokens if not PORT_TOKEN_RE.match(tok)]
    if invalid:
        raise ValueError(f"Invalid port token(s) on bk_port line: {invalid}")
    return tokens


def extract_doc_examples(doc_text: str) -> tuple[list[str], str]:
    """Extract backticked example names and raw cell text from the examples/ table row."""
    match = EXAMPLES_ROW_RE.search(doc_text)
    if match is None:
        raise ValueError("Could not find '| `examples/` | ... |' row in directory table")
    cell = match.group(1)
    tokens = [tok.strip() for tok in BACKTICK_TOKEN_RE.findall(cell) if tok.strip()]
    if not tokens:
        raise ValueError(f"No backticked example names found in examples/ row: {cell!r}")
    return tokens, cell


def _find_duplicates(items: list[str]) -> list[str]:
    seen: set[str] = set()
    dups: set[str] = set()
    for item in items:
        if item in seen:
            dups.add(item)
        seen.add(item)
    return sorted(dups)


def validate_architecture_doc(doc_text: str, repo_root: Path = REPO_ROOT) -> list[str]:
    """Validate claimed ports and examples in docs/architecture.md against the repo."""
    errors: list[str] = []
    actual_ports = discover_repo_ports(repo_root)
    actual_examples = discover_repo_examples(repo_root)

    doc_port_set: set[str] = set()
    try:
        doc_ports = extract_doc_ports(doc_text)
    except ValueError as exc:
        errors.append(str(exc))
    else:
        dups = _find_duplicates(doc_ports)
        if dups:
            errors.append(f"Duplicate port(s) in docs/architecture.md: {dups}")
        doc_port_set = set(doc_ports)
        extra_ports = sorted(doc_port_set - actual_ports)
        missing_ports = sorted(actual_ports - doc_port_set)
        if extra_ports:
            errors.append(
                f"Unknown port(s) claimed in docs/architecture.md (not in components/bk_port/): {extra_ports}"
            )
        if missing_ports:
            errors.append(
                f"Actual port(s) in components/bk_port/ missing from docs/architecture.md: {missing_ports}"
            )

    stray_versioned_ports = sorted(
        {
            match.group(0)
            for match in VERSIONED_PORT_REF_RE.finditer(doc_text)
            if match.group(0) not in actual_ports and match.group(0) not in doc_port_set
        }
    )
    if stray_versioned_ports:
        errors.append(
            f"Stale versioned port reference(s) in docs/architecture.md: {stray_versioned_ports}"
        )

    try:
        doc_examples, examples_cell = extract_doc_examples(doc_text)
    except ValueError as exc:
        errors.append(str(exc))
    else:
        dups = _find_duplicates(doc_examples)
        if dups:
            errors.append(f"Duplicate example(s) in docs/architecture.md: {dups}")
        if LEGACY_NUMBERED_EXAMPLE_RE.search(examples_cell):
            errors.append(
                f"Outdated numbered example reference in docs/architecture.md examples/ row: {examples_cell!r}"
            )
        doc_example_set = set(doc_examples)
        extra_examples = sorted(doc_example_set - actual_examples)
        missing_examples = sorted(actual_examples - doc_example_set)
        if extra_examples:
            errors.append(
                f"Unknown example(s) claimed in docs/architecture.md (not in examples/): {extra_examples}"
            )
        if missing_examples:
            errors.append(
                f"Actual example(s) in examples/ missing from docs/architecture.md: {missing_examples}"
            )

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--doc",
        type=Path,
        default=None,
        help="Path to architecture doc (default: <repo-root>/docs/architecture.md)",
    )
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=REPO_ROOT,
        help="Path to repository root (default: detected from script location)",
    )
    args = parser.parse_args(argv)

    repo_root = args.repo_root.resolve()
    doc_path = args.doc.resolve() if args.doc is not None else repo_root / "docs" / "architecture.md"
    if not doc_path.is_file():
        print(f"ERROR: architecture doc not found: {doc_path}", file=sys.stderr)
        return 1

    errors = validate_architecture_doc(doc_path.read_text(encoding="utf-8"), repo_root=repo_root)
    if errors:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        return 1

    ports = sorted(discover_repo_ports(repo_root))
    examples = sorted(discover_repo_examples(repo_root))
    print(
        f"OK: {doc_path.relative_to(repo_root) if doc_path.is_relative_to(repo_root) else doc_path} "
        f"matches {len(ports)} ports ({', '.join(ports)}) and {len(examples)} examples"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
