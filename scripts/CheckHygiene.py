#!/usr/bin/env python3
"""Repository formatting and text hygiene checker/fixer.

Checks (and optionally fixes with --fix):
  - UTF-8 encoding without BOM
  - LF line endings (no CRLF or bare CR)
  - Single trailing newline at EOF for non-empty files
  - No trailing horizontal whitespace on lines
  - clang-format compliance on C++ sources/headers

Read-only by default; requires explicit --fix to modify files (supports --dry-run).

Exit codes:
    0 - All checks passed (or all issues fixed cleanly).
    1 - Hygiene or formatting violations found.
    2 - Missing clang-format or invalid arguments.
"""

from __future__ import annotations

import argparse
import dataclasses
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Sequence

if sys.version_info < (3, 10):
    sys.stderr.write("error: Python 3.10+ is required.\n")
    sys.exit(2)

REPO_ROOT = Path(__file__).resolve().parent.parent
SKIP_DIRS = {"build", "_deps", ".git", ".cache", ".venv"}

CPP_EXTS = {".cpp", ".cc", ".cxx", ".hpp", ".hh", ".hxx", ".h", ".ixx", ".cppm"}
TEXT_EXTS = CPP_EXTS | {
    ".md",
    ".cmake",
    ".yml",
    ".yaml",
    ".json",
    ".py",
    ".tla",
    ".supp",
    ".in",
    ".sh",
}
TEXT_NAMES = {
    "CMakeLists.txt",
    "VERSION",
    ".editorconfig",
    ".clang-format",
    ".clang-tidy",
    ".gitattributes",
    ".gitignore",
}


@dataclasses.dataclass
class FileIssue:
    path: Path
    reasons: list[str]
    fixed: bool = False


def discover_files() -> list[Path]:
    """Return tracked repo files matching supported extensions/names."""
    candidates: list[Path] = []
    if shutil.which("git") and (REPO_ROOT / ".git").exists():
        res = subprocess.run(
            ["git", "ls-files"],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if res.returncode == 0:
            for line in res.stdout.splitlines():
                p = REPO_ROOT / line
                if p.is_file() and (p.suffix in TEXT_EXTS or p.name in TEXT_NAMES):
                    candidates.append(p)
            return sorted(candidates)

    for p in REPO_ROOT.rglob("*"):
        if any(part in SKIP_DIRS for part in p.relative_to(REPO_ROOT).parts):
            continue
        if p.is_file() and (p.suffix in TEXT_EXTS or p.name in TEXT_NAMES):
            candidates.append(p)
    return sorted(candidates)


def check_or_fix_text_hygiene(
    path: Path, *, fix: bool, dry_run: bool
) -> FileIssue | None:
    raw = path.read_bytes()
    reasons: list[str] = []

    has_bom = raw.startswith(b"\xef\xbb\xbf")
    if has_bom:
        reasons.append("UTF-8 BOM")
        raw_no_bom = raw[3:]
    else:
        raw_no_bom = raw

    try:
        text = raw_no_bom.decode("utf-8")
    except UnicodeDecodeError as exc:
        return FileIssue(path=path, reasons=[f"invalid UTF-8 ({exc})"])

    if not text:
        return FileIssue(path=path, reasons=reasons) if reasons else None

    if "\r" in text:
        reasons.append("non-LF line endings (CR/CRLF)")
    normalized = text.replace("\r\n", "\n").replace("\r", "\n")

    lines = normalized.split("\n")
    has_trailing_ws = any(line != line.rstrip(" \t") for line in lines)
    if has_trailing_ws:
        reasons.append("trailing whitespace")
    cleaned_lines = [line.rstrip(" \t") for line in lines]
    cleaned = "\n".join(cleaned_lines)

    if not normalized.endswith("\n"):
        reasons.append("missing final newline")
    if not cleaned.endswith("\n"):
        cleaned += "\n"

    if not reasons:
        return None

    fixed = False
    if fix:
        fixed = True
        if not dry_run:
            path.write_bytes(cleaned.encode("utf-8"))
    return FileIssue(path=path, reasons=reasons, fixed=fixed)


def clang_format_version() -> str:
    try:
        out = subprocess.check_output(
            ["clang-format", "--version"], text=True, stderr=subprocess.STDOUT
        )
        return out.strip().splitlines()[0]
    except (OSError, subprocess.SubprocessError):
        return "unknown"


def run_clang_format(
    cpp_files: Sequence[Path], *, fix: bool, dry_run: bool
) -> list[Path]:
    """Run clang-format in safe chunks; return list of non-compliant files."""
    if not cpp_files:
        return []

    if not shutil.which("clang-format"):
        sys.stderr.write("error: clang-format not found in PATH.\n")
        sys.exit(2)

    bad_files: list[Path] = []
    # Check per-file or in small chunks so we get exact filenames cleanly without xargs.
    chunk_size = 32
    for i in range(0, len(cpp_files), chunk_size):
        chunk = cpp_files[i : i + chunk_size]
        cmd = [
            "clang-format",
            "--dry-run",
            "--Werror",
            *(str(p) for p in chunk),
        ]
        res = subprocess.run(
            cmd, cwd=REPO_ROOT, capture_output=True, text=True, check=False
        )
        if res.returncode == 0:
            continue
        # Narrow down which files in the chunk failed.
        for p in chunk:
            single = subprocess.run(
                ["clang-format", "--dry-run", "--Werror", str(p)],
                cwd=REPO_ROOT,
                capture_output=True,
                text=True,
                check=False,
            )
            if single.returncode != 0:
                bad_files.append(p)
                if fix and not dry_run:
                    subprocess.run(
                        ["clang-format", "-i", str(p)],
                        cwd=REPO_ROOT,
                        check=True,
                    )
    return bad_files


def parse_args(argv: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Check or fix text hygiene and clang-format across the repository."
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--check",
        action="store_true",
        help="Read-only verification (default).",
    )
    mode.add_argument(
        "--fix",
        action="store_true",
        help="Apply text hygiene and clang-format fixes in place.",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Preview what --fix would change without writing files.",
    )
    parser.add_argument(
        "--skip-clang-format",
        action="store_true",
        help="Only run UTF-8/LF/newline/whitespace checks.",
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv if argv is not None else sys.argv[1:])

    if args.dry_run and not args.fix:
        sys.stderr.write("error: --dry-run is only meaningful with --fix.\n")
        return 2

    files = discover_files()
    text_issues: list[FileIssue] = []
    for path in files:
        issue = check_or_fix_text_hygiene(path, fix=args.fix, dry_run=args.dry_run)
        if issue is not None:
            text_issues.append(issue)

    cpp_files = [p for p in files if p.suffix in CPP_EXTS]
    format_issues: list[Path] = []
    if not args.skip_clang_format:
        format_issues = run_clang_format(cpp_files, fix=args.fix, dry_run=args.dry_run)

    if text_issues:
        action = "Would fix" if (args.fix and args.dry_run) else ("Fixed" if args.fix else "Text issue")
        for item in text_issues:
            rel = item.path.relative_to(REPO_ROOT)
            print(f"[{action}] {rel}: {', '.join(item.reasons)}")

    if format_issues:
        action = (
            "Would format"
            if (args.fix and args.dry_run)
            else ("Formatted" if args.fix else "Format mismatch")
        )
        for p in format_issues:
            print(f"[{action}] {p.relative_to(REPO_ROOT)}")
        if not args.fix or args.dry_run:
            print(f"Detected tool: {clang_format_version()}")

    total_issues = len(text_issues) + len(format_issues)
    if total_issues == 0:
        print(f"Hygiene OK ({len(files)} files checked, {len(cpp_files)} C++ formatted).")
        return 0

    if args.fix and not args.dry_run:
        unfixable = [i for i in text_issues if not i.fixed]
        if unfixable:
            print(f"Completed with {len(unfixable)} unfixable encoding issue(s).")
            return 1
        print(f"Fixed {total_issues} file issue(s).")
        return 0

    print(f"Found {total_issues} hygiene/formatting issue(s). Run with --fix to repair.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
