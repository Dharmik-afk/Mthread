#!/usr/bin/env python3
"""Read-only version synchronization validator.

Reads the canonical SemVer string from VERSION and verifies that key
documentation files stay in sync with it. Intentionally read-only: prose
updates in README/CHANGELOG/roadmap are left to explicit edits.

Exit codes:
    0 - All tracked docs are in sync with VERSION.
    1 - Version drift or missing version reference detected.
    2 - Missing/invalid VERSION file or bad arguments.
"""

from __future__ import annotations

import argparse
import dataclasses
import json
import re
import sys
from pathlib import Path
from typing import Sequence

if sys.version_info < (3, 10):
    sys.stderr.write("error: Python 3.10+ is required.\n")
    sys.exit(2)

REPO_ROOT = Path(__file__).resolve().parent.parent
VERSION_FILE = REPO_ROOT / "VERSION"
SEMVER_RE = re.compile(r"^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$")
VERSION_TOKEN_RE = re.compile(r"\bv?(\d+\.\d+\.\d+)\b")
CURRENT_MARKER_RE = re.compile(r"\*\(Current\)\*", re.IGNORECASE)
API_COMPAT_RE = re.compile(
    r"without\s+breaking\s+the\s+`?v?(\d+\.\d+\.\d+)`?\s+public\s+API",
    re.IGNORECASE,
)

DEFAULT_TARGETS = (
    "AGENTS.md",
    "README.md",
    "CHANGELOG.md",
    "plan/README.md",
    "plan/roadmap.md",
)


@dataclasses.dataclass
class CheckFinding:
    file: str
    ok: bool
    message: str


def read_canonical_version() -> str:
    if not VERSION_FILE.is_file():
        sys.stderr.write(f"error: {VERSION_FILE.relative_to(REPO_ROOT)} not found.\n")
        sys.exit(2)
    version = VERSION_FILE.read_text(encoding="utf-8").strip()
    if not SEMVER_RE.match(version):
        sys.stderr.write(
            f"error: VERSION contains '{version}', expected strict MAJOR.MINOR.PATCH.\n"
        )
        sys.exit(2)
    return version


def check_file(rel_path: str, version: str, *, allow_missing: bool) -> CheckFinding:
    path = REPO_ROOT / rel_path
    if not path.is_file():
        if allow_missing:
            return CheckFinding(rel_path, True, "skipped (file not present)")
        return CheckFinding(rel_path, False, "file missing")

    text = path.read_text(encoding="utf-8")
    lines = text.splitlines()

    if rel_path == "CHANGELOG.md":
        # Expect a heading referencing the current version, e.g. ## [0.1.1] or ## v0.1.1
        heading_re = re.compile(
            rf"^##\s+\[?v?{re.escape(version)}\]?\b", re.MULTILINE
        )
        if heading_re.search(text):
            return CheckFinding(rel_path, True, f"has release heading for {version}")
        return CheckFinding(
            rel_path,
            False,
            f"missing '## [{version}]' (or '## v{version}') heading",
        )

    if rel_path == "plan/roadmap.md":
        # Verify the *(Current)* line references the exact current version.
        current_lines = [
            (idx + 1, line)
            for idx, line in enumerate(lines)
            if CURRENT_MARKER_RE.search(line)
        ]
        if not current_lines:
            if version in text:
                return CheckFinding(
                    rel_path, True, f"mentions {version} (no *(Current)* marker found)"
                )
            return CheckFinding(
                rel_path, False, f"neither *(Current)* marker nor {version} found"
            )
        mismatches: list[str] = []
        for lineno, line in current_lines:
            found = VERSION_TOKEN_RE.findall(line)
            if version not in found:
                mismatches.append(
                    f"line {lineno}: expected {version}, found {found or 'none'}"
                )
        if mismatches:
            return CheckFinding(rel_path, False, "; ".join(mismatches))

        compat_mismatches: list[str] = []
        for idx, line in enumerate(lines):
            for match in API_COMPAT_RE.finditer(line):
                found_ver = match.group(1)
                if found_ver != version:
                    compat_mismatches.append(
                        f"line {idx + 1}: API-compat target is {found_ver}, expected {version}"
                    )
        if compat_mismatches:
            return CheckFinding(rel_path, False, "; ".join(compat_mismatches))

        return CheckFinding(
            rel_path, True, f"*(Current)* marker and API-compat target match {version}"
        )

    # Generic doc check (AGENTS.md, README.md, plan/README.md):
    # Must mention the current version; flag if only older/different versions appear.
    found_versions = sorted(set(VERSION_TOKEN_RE.findall(text)))
    if version in found_versions:
        return CheckFinding(rel_path, True, f"references {version}")
    if found_versions:
        return CheckFinding(
            rel_path,
            False,
            f"expected {version}, found {', '.join(found_versions)}",
        )
    return CheckFinding(rel_path, False, f"no reference to {version} found")


def parse_args(argv: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Verify documentation files match the canonical VERSION file."
    )
    parser.add_argument(
        "--targets",
        nargs="+",
        default=list(DEFAULT_TARGETS),
        help="Repo-relative files to validate (defaults to standard doc set).",
    )
    parser.add_argument(
        "--allow-missing",
        action="store_true",
        help="Skip target files that do not exist instead of failing.",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Emit machine-readable JSON output.",
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv if argv is not None else sys.argv[1:])
    version = read_canonical_version()

    findings = [
        check_file(target, version, allow_missing=args.allow_missing)
        for target in args.targets
    ]
    all_ok = all(f.ok for f in findings)

    if args.json:
        payload = {
            "version": version,
            "ok": all_ok,
            "findings": [dataclasses.asdict(f) for f in findings],
        }
        print(json.dumps(payload, indent=2))
    else:
        print(f"Canonical VERSION: {version}")
        for f in findings:
            tag = "PASS" if f.ok else "FAIL"
            print(f"[{tag}] {f.file}: {f.message}")

    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
