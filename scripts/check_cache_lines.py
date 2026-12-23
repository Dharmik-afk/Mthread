#!/usr/bin/env python3
"""Static cache-line discipline and C++23 module hygiene audit for Mthread."""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC_DIR = ROOT / "src"
LAYOUT_TEST = ROOT / "tests" / "unit" / "test_layout.cpp"

REQUIRED_LAYOUT_ASSERTS = [
    "sizeof(mthread::error) == 8",
    "alignof(mthread::error) == 8",
    "std::atomic<mthread::error>::is_always_lock_free",
    "mthread::cache_line_size",
]

CPPM_HEADER_ALLOWLIST = {"<mthread/macros.hpp>"}


def audit_cache_line_definitions() -> list[str]:
    errors: list[str] = []
    cache_line_file = SRC_DIR / "mthread" / "core" / "detail_cache_line.cppm"
    if not cache_line_file.is_file():
        return [f"Missing cache-line module interface: {cache_line_file.relative_to(ROOT)}"]

    text = cache_line_file.read_text(encoding="utf-8")
    if "cache_line_size = 128" not in text or "cache_line_size = 64" not in text:
        errors.append(
            f"{cache_line_file.relative_to(ROOT)}: must define 128B (Apple Silicon) and 64B cache_line_size."
        )
    if "alignas(cache_line_size)" not in text:
        errors.append(
            f"{cache_line_file.relative_to(ROOT)}: cache_aligned must specify alignas(cache_line_size)."
        )
    if "std::hardware_destructive_interference_size" in text:
        errors.append(
            f"{cache_line_file.relative_to(ROOT)}: avoid unstable std::hardware_destructive_interference_size in ABI layout."
        )
    return errors


def audit_layout_test() -> list[str]:
    errors: list[str] = []
    if not LAYOUT_TEST.is_file():
        return [f"Missing layout test file: {LAYOUT_TEST.relative_to(ROOT)}"]

    text = LAYOUT_TEST.read_text(encoding="utf-8")
    for snippet in REQUIRED_LAYOUT_ASSERTS:
        if snippet not in text:
            errors.append(
                f"{LAYOUT_TEST.relative_to(ROOT)}: missing required compile-time audit '{snippet}'."
            )
    return errors


def audit_cppm_hygiene() -> list[str]:
    errors: list[str] = []
    for path in sorted(SRC_DIR.rglob("*.cppm")):
        rel = path.relative_to(ROOT)
        text = path.read_text(encoding="utf-8")

        if "import std.compat;" in text:
            errors.append(f"{rel}: forbidden 'import std.compat;' found.")
        if re.search(r"(?m)^\s*namespace\s*\{", text):
            errors.append(f"{rel}: forbidden anonymous namespace in .cppm module interface.")

        for line_no, line in enumerate(text.splitlines(), start=1):
            stripped = line.strip()
            if stripped.startswith("#include"):
                header = stripped.removeprefix("#include").strip()
                if header not in CPPM_HEADER_ALLOWLIST:
                    errors.append(
                        f"{rel}:{line_no}: forbidden #include {header} in .cppm (quarantine headers in .cpp GMF)."
                    )
    return errors


def audit_adjacent_atomics() -> list[str]:
    """Flag unaligned multi-atomic structs in concurrency modules unless explicitly packed/annotated."""
    errors: list[str] = []
    struct_re = re.compile(r"(?m)^\s*(?:struct|class)\s+([A-Za-z_][A-Za-z0-9_]*)[^{;]*\{")
    for path in sorted(SRC_DIR.rglob("*.cpp*")):
        rel = path.relative_to(ROOT)
        text = path.read_text(encoding="utf-8")
        lines = text.splitlines()

        depth = 0
        in_type: str | None = None
        type_start = 0
        atomic_count = 0
        has_cache_align = False

        for idx, line in enumerate(lines, start=1):
            if in_type is None:
                m = struct_re.match(line)
                if m:
                    in_type = m.group(1)
                    type_start = idx
                    atomic_count = 0
                    has_cache_align = "cache_aligned" in line or "alignas(" in line
                    depth = line.count("{") - line.count("}")
                    if depth <= 0:
                        in_type = None
                continue

            if "std::atomic" in line:
                atomic_count += 1
            if "cache_aligned" in line or "alignas(cache_line_size)" in line or "// mthread-packed-atomics" in line:
                has_cache_align = True

            depth += line.count("{") - line.count("}")
            if depth <= 0:
                if atomic_count >= 2 and not has_cache_align:
                    errors.append(
                        f"{rel}:{type_start}: '{in_type}' has {atomic_count} std::atomic members without cache_aligned/alignas(cache_line_size)."
                    )
                in_type = None
    return errors


def main() -> int:
    errors: list[str] = []
    errors.extend(audit_cache_line_definitions())
    errors.extend(audit_layout_test())
    errors.extend(audit_cppm_hygiene())
    errors.extend(audit_adjacent_atomics())

    if errors:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        return 1

    print("Mthread cache-line & module hygiene audit passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
