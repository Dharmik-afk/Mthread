#!/usr/bin/env python3
"""Enforce the Manual-Equivalence Rule for mthread.manager.

Verifies that every source file under src/mthread/manager/:
  - imports only public Mthread modules or std (never mthread.{time,fn,wait,os},
    std.compat, or the umbrella mthread module);
  - includes only <mthread/macros.hpp>;
  - never references internal namespaces, private shared headers, or `virtual`.

Exit codes:
    0 - All checks passed.
    1 - One or more Manual-Equivalence violations found.
    2 - Missing src/mthread/manager/ directory.
"""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
MANAGER_DIR = ROOT / "src" / "mthread" / "manager"
SIM_MANAGER_FILES = (
    ROOT / "src" / "mthread" / "sim" / "sim.cppm.in",
    ROOT / "src" / "mthread" / "sim" / "manager.cppm",
)

ALLOWED_PUBLIC_MODULES = {
    "std",
    "mthread.core",
    "mthread.sync",
    "mthread.exec",
    "mthread.memory",
    "mthread.diag",
    "mthread.sim",
    "mthread.coro",
    "mthread.io",
    "mthread.par",
}
HEADER_ALLOWLIST = {"<mthread/macros.hpp>"}
FORBIDDEN_HEADERS = (
    "chase_lev.hpp",
    "eventcount.hpp",
    "spsc_ring.hpp",
    "oneshot_ctrl.hpp",
)
IMPORT_RE = re.compile(r"^\s*(?:export\s+)?import\s+([^;\s]+)\s*;")
INTERNAL_NS_RE = re.compile(
    r"\b(?:mthread::)?(?:core|sync|exec|time|fn|wait|os)::"
)
VIRTUAL_RE = re.compile(r"\bvirtual\b")


def strip_line_comment(line: str) -> str:
    idx = line.find("//")
    return line if idx == -1 else line[:idx]


def audit_file(path: pathlib.Path) -> list[str]:
    rel = path.relative_to(ROOT)
    errors: list[str] = []
    text = path.read_text(encoding="utf-8")

    for line_no, raw_line in enumerate(text.splitlines(), start=1):
        line = strip_line_comment(raw_line)
        stripped = line.strip()
        if not stripped:
            continue

        if stripped.startswith("#include"):
            header = stripped.removeprefix("#include").strip()
            if header not in HEADER_ALLOWLIST:
                errors.append(
                    f"{rel}:{line_no}: forbidden #include {header} in mthread.manager."
                )

        m = IMPORT_RE.match(stripped)
        if m:
            mod = m.group(1)
            if not mod.startswith(":") and mod not in ALLOWED_PUBLIC_MODULES:
                errors.append(
                    f"{rel}:{line_no}: forbidden import '{mod}' "
                    "(mthread.manager may only import public modules or sibling partitions)."
                )

        for hdr in FORBIDDEN_HEADERS:
            if hdr in line:
                errors.append(
                    f"{rel}:{line_no}: forbidden private header reference '{hdr}'."
                )

        ns_match = INTERNAL_NS_RE.search(line)
        if ns_match:
            errors.append(
                f"{rel}:{line_no}: forbidden internal namespace '{ns_match.group(0)}'."
            )

        if VIRTUAL_RE.search(line):
            errors.append(
                f"{rel}:{line_no}: forbidden 'virtual' keyword in mthread.manager."
            )

    return errors


def main() -> int:
    if not MANAGER_DIR.is_dir():
        print(f"ERROR: missing directory {MANAGER_DIR.relative_to(ROOT)}", file=sys.stderr)
        return 2

    files = sorted(
        p
        for p in MANAGER_DIR.iterdir()
        if p.is_file() and (p.suffix in {".cppm", ".cpp"} or p.name.endswith(".cppm.in"))
    )
    for sim_file in SIM_MANAGER_FILES:
        if sim_file.is_file():
            files.append(sim_file)
    if not files:
        print(f"ERROR: no source files found in {MANAGER_DIR.relative_to(ROOT)}", file=sys.stderr)
        return 2

    errors: list[str] = []
    for f in files:
        errors.extend(audit_file(f))

    if errors:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        return 1

    print(f"mthread.manager import audit passed ({len(files)} file(s)).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
