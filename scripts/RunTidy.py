#!/usr/bin/env python3
"""Parallel clang-tidy runner with compile_commands routing and noise filtering.

Discovers C++ translation units via git ls-files (respecting .gitignore),
routes each file to the matching compile_commands.json (e.g., build/no-except
vs build/dev), caps concurrency based on available RAM, and prints only real
diagnostics and timings.

Exit codes:
    0 - clang-tidy completed with no errors/diagnostics failures.
    1 - One or more files failed clang-tidy.
    2 - Missing clang-tidy, missing compile_commands.json/BMIs, or bad arguments.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import dataclasses
import json
import os
import platform
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path
from typing import Sequence

if sys.version_info < (3, 10):
    sys.stderr.write("error: Python 3.10+ is required.\n")
    sys.exit(2)

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BUILD_DIR = REPO_ROOT / "build" / "dev"
DEFAULT_NO_EXCEPT_BUILD_DIR = REPO_ROOT / "build" / "no-except"
DEFAULT_BENCH_BUILD_DIR = REPO_ROOT / "build" / "bench"
DEFAULT_FUZZ_BUILD_DIR = REPO_ROOT / "build" / "fuzz"
CPP_EXTENSIONS = {".cpp", ".cc", ".cxx"}
SKIP_DIRS = {"build", "_deps", ".git", ".cache", ".venv", "compile_fail", "install_consumer"}

NOISE_PATTERNS = (
    re.compile(r"^\d+\s+warnings?\s+generated\.\s*$"),
    re.compile(r"^Suppressed\s+\d+\s+warnings?"),
    re.compile(r"^Use\s+-header-filter=.*$"),
)

_ACTIVE_PROCS: list[subprocess.Popen[str]] = []


@dataclasses.dataclass
class TidyResult:
    file: Path
    build_dir: Path
    returncode: int
    duration_s: float
    diagnostics: str


def detect_total_ram_gb() -> float | None:
    """Return host RAM in GiB using stdlib only, or None if unavailable."""
    try:
        if Path("/proc/meminfo").is_file():
            for line in Path("/proc/meminfo").read_text(encoding="utf-8").splitlines():
                if line.startswith("MemTotal:"):
                    kb = int(line.split()[1])
                    return kb / (1024 * 1024)
        if sys.platform == "darwin":
            out = subprocess.check_output(["sysctl", "-n", "hw.memsize"], text=True)
            return int(out.strip()) / (1024**3)
        if os.name == "nt":
            import ctypes

            class MEMORYSTATUSEX(ctypes.Structure):
                _fields_ = [
                    ("dwLength", ctypes.c_ulong),
                    ("dwMemoryLoad", ctypes.c_ulong),
                    ("ullTotalPhys", ctypes.c_ulonglong),
                    ("ullAvailPhys", ctypes.c_ulonglong),
                    ("ullTotalPageFile", ctypes.c_ulonglong),
                    ("ullAvailPageFile", ctypes.c_ulonglong),
                    ("ullTotalVirtual", ctypes.c_ulonglong),
                    ("ullAvailVirtual", ctypes.c_ulonglong),
                    ("ullAvailExtendedVirtual", ctypes.c_ulonglong),
                ]

            stat = MEMORYSTATUSEX()
            stat.dwLength = ctypes.sizeof(stat)
            if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(stat)):
                return stat.ullTotalPhys / (1024**3)
    except (OSError, ValueError, subprocess.SubprocessError):
        return None
    return None


def is_android_host() -> bool:
    return bool(
        os.environ.get("ANDROID_ROOT")
        or os.environ.get("TERMUX_VERSION")
        or Path("/system/build.prop").exists()
        or "android" in platform.platform().lower()
    )


def default_jobs() -> int:
    cpus = os.cpu_count() or 2
    ram_gb = detect_total_ram_gb()
    # C++20 module ASTs + BMIs use substantial RAM per clang-tidy worker (~2 GiB).
    ram_cap = max(1, int(ram_gb // 2)) if ram_gb is not None else cpus
    jobs = min(cpus, ram_cap)
    if is_android_host():
        jobs = min(jobs, 2)
    return max(1, jobs)


def _terminate_active_procs() -> None:
    for proc in list(_ACTIVE_PROCS):
        if proc.poll() is not None:
            continue
        try:
            if os.name == "posix":
                os.killpg(os.getpgid(proc.pid), signal.SIGTERM)
            else:
                proc.terminate()
        except OSError:
            pass


def discover_cpp_files(changed_ref: str | None) -> list[Path]:
    """Discover tracked C++ source files (optionally restricted to changed files)."""
    if shutil.which("git") and (REPO_ROOT / ".git").exists():
        if changed_ref is not None:
            cmds = [
                ["git", "diff", "--name-only", "--diff-filter=ACMR", changed_ref],
                ["git", "diff", "--name-only", "--diff-filter=ACMR", "--cached"],
                ["git", "ls-files", "--others", "--exclude-standard"],
            ]
            seen: set[Path] = set()
            for cmd in cmds:
                res = subprocess.run(
                    cmd, cwd=REPO_ROOT, capture_output=True, text=True, check=False
                )
                if res.returncode != 0:
                    continue
                for line in res.stdout.splitlines():
                    p = (REPO_ROOT / line).resolve()
                    rel_parts = p.relative_to(REPO_ROOT).parts
                    if (
                        p.is_file()
                        and p.suffix in CPP_EXTENSIONS
                        and not any(part in SKIP_DIRS for part in rel_parts)
                    ):
                        seen.add(p)
            return sorted(seen)

        res = subprocess.run(
            ["git", "ls-files"],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if res.returncode == 0:
            return sorted(
                (REPO_ROOT / line).resolve()
                for line in res.stdout.splitlines()
                if (REPO_ROOT / line).is_file()
                and Path(line).suffix in CPP_EXTENSIONS
                and not any(part in SKIP_DIRS for part in Path(line).parts)
            )

    if changed_ref is not None:
        sys.stderr.write("error: --changed requires git inside a git repository.\n")
        sys.exit(2)

    files: list[Path] = []
    for path in REPO_ROOT.rglob("*"):
        if any(part in SKIP_DIRS for part in path.relative_to(REPO_ROOT).parts):
            continue
        if path.is_file() and path.suffix in CPP_EXTENSIONS:
            files.append(path.resolve())
    return sorted(files)


def load_compile_db_files(build_dir: Path) -> set[Path]:
    """Return resolved source paths listed in build_dir/compile_commands.json."""
    db_path = build_dir / "compile_commands.json"
    if not db_path.is_file():
        return set()
    try:
        entries = json.loads(db_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        sys.stderr.write(f"error: failed to parse {db_path}: {exc}\n")
        sys.exit(2)

    result: set[Path] = set()
    for entry in entries:
        if not isinstance(entry, dict) or "file" not in entry:
            continue
        file_p = Path(entry["file"])
        if not file_p.is_absolute() and "directory" in entry:
            file_p = Path(entry["directory"]) / file_p
        result.add(file_p.resolve())
    return result


def check_bmis_if_needed(build_dir: Path) -> None:
    """Fail fast if compile_commands.json references module files/BMIs that are absent."""
    db_path = build_dir / "compile_commands.json"
    if not db_path.is_file():
        sys.stderr.write(
            f"error: missing {db_path.relative_to(REPO_ROOT)}. "
            "Configure and build the preset first (e.g., scripts/Verify.py --quick).\n"
        )
        sys.exit(2)

    text = db_path.read_text(encoding="utf-8", errors="ignore")
    uses_modules = any(
        token in text for token in ("-fmodule-file=", "@CMakeFiles/", ".pcm", ".bmi")
    )
    if uses_modules:
        has_bmi = any(build_dir.rglob("*.pcm")) or any(build_dir.rglob("*.bmi"))
        if not has_bmi:
            sys.stderr.write(
                f"error: {build_dir.relative_to(REPO_ROOT)} uses C++20 modules but no "
                ".pcm/.bmi files were found. Run a build first so module BMIs exist.\n"
            )
            sys.exit(2)


def filter_noise(raw_output: str) -> str:
    """Strip clang-tidy summary noise while preserving all real diagnostics."""
    kept: list[str] = []
    for line in raw_output.splitlines():
        if any(pat.match(line) for pat in NOISE_PATTERNS):
            continue
        kept.append(line)
    return "\n".join(kept).strip()


def run_one(
    file_path: Path,
    build_dir: Path,
    extra_args: Sequence[str],
    *,
    warnings_as_errors: bool,
) -> TidyResult:
    cmd = ["clang-tidy", "-p", str(build_dir)]
    if warnings_as_errors:
        cmd.append("--warnings-as-errors=*")
    cmd.extend([str(file_path), *extra_args])
    start = time.monotonic()
    popen_kwargs: dict[str, object] = {
        "cwd": REPO_ROOT,
        "stdout": subprocess.PIPE,
        "stderr": subprocess.PIPE,
        "text": True,
    }
    if os.name == "posix":
        popen_kwargs["start_new_session"] = True
    proc = subprocess.Popen(cmd, **popen_kwargs)  # type: ignore[arg-type]
    _ACTIVE_PROCS.append(proc)
    try:
        stdout, stderr = proc.communicate()
    finally:
        if proc in _ACTIVE_PROCS:
            _ACTIVE_PROCS.remove(proc)
    elapsed = time.monotonic() - start

    # Keep stdout intact; filter known summary noise only from stderr.
    filtered_err = filter_noise(stderr)
    combined = "\n".join(part for part in (stdout.strip(), filtered_err) if part)
    if proc.returncode != 0 and not combined:
        combined = f"clang-tidy exited with code {proc.returncode} (raw stderr):\n{stderr.strip()}"
    return TidyResult(
        file=file_path,
        build_dir=build_dir,
        returncode=proc.returncode,
        duration_s=elapsed,
        diagnostics=combined,
    )


def parse_args(argv: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run clang-tidy in parallel with compile_commands routing."
    )
    parser.add_argument(
        "--changed",
        nargs="?",
        const="HEAD",
        default=None,
        metavar="REF",
        help="Only check C++ files changed relative to REF (default: HEAD + working tree).",
    )
    parser.add_argument(
        "-j",
        "--jobs",
        type=int,
        default=None,
        help="Parallel worker count (default: CPU count capped by available RAM).",
    )
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=DEFAULT_BUILD_DIR,
        help="Primary build directory containing compile_commands.json (default: build/dev).",
    )
    parser.add_argument(
        "--no-except-build-dir",
        type=Path,
        default=DEFAULT_NO_EXCEPT_BUILD_DIR,
        help="Build directory for no-except sources (default: build/no-except).",
    )
    parser.add_argument(
        "--bench-build-dir",
        type=Path,
        default=DEFAULT_BENCH_BUILD_DIR,
        help="Build directory for benchmark sources (default: build/bench).",
    )
    parser.add_argument(
        "--fuzz-build-dir",
        type=Path,
        default=DEFAULT_FUZZ_BUILD_DIR,
        help="Build directory for LibFuzzer harnesses (default: build/fuzz).",
    )
    parser.add_argument(
        "files",
        nargs="*",
        type=Path,
        help="Optional explicit C++ file paths to analyze.",
    )
    parser.add_argument(
        "--extra-arg",
        action="append",
        default=[],
        help="Extra flag forwarded verbatim to clang-tidy (may be repeated).",
    )
    parser.add_argument(
        "--no-werror",
        action="store_true",
        help="Do not pass --warnings-as-errors='*' to clang-tidy.",
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv if argv is not None else sys.argv[1:])

    if not shutil.which("clang-tidy"):
        sys.stderr.write("error: clang-tidy not found in PATH.\n")
        return 2

    if args.jobs is not None and args.jobs < 1:
        sys.stderr.write("error: -j/--jobs must be >= 1.\n")
        return 2

    primary_dir = (
        args.build_dir if args.build_dir.is_absolute() else REPO_ROOT / args.build_dir
    ).resolve()
    no_except_dir = (
        args.no_except_build_dir
        if args.no_except_build_dir.is_absolute()
        else REPO_ROOT / args.no_except_build_dir
    ).resolve()
    bench_dir = (
        args.bench_build_dir
        if args.bench_build_dir.is_absolute()
        else REPO_ROOT / args.bench_build_dir
    ).resolve()
    fuzz_dir = (
        args.fuzz_build_dir
        if args.fuzz_build_dir.is_absolute()
        else REPO_ROOT / args.fuzz_build_dir
    ).resolve()

    if args.files:
        targets = [(f if f.is_absolute() else Path.cwd() / f).resolve() for f in args.files]
        missing = [str(f) for f in targets if not f.is_file()]
        if missing:
            sys.stderr.write(f"error: file(s) not found: {', '.join(missing)}\n")
            return 2
    else:
        targets = discover_cpp_files(args.changed)

    if not targets:
        print("No matching C++ files to analyze.")
        return 0

    primary_db = load_compile_db_files(primary_dir)
    no_except_db = load_compile_db_files(no_except_dir)
    bench_db = load_compile_db_files(bench_dir)
    fuzz_db = load_compile_db_files(fuzz_dir)

    routed: list[tuple[Path, Path]] = []
    used_build_dirs: set[Path] = set()
    for f in targets:
        rel_parts = f.relative_to(REPO_ROOT).parts if f.is_relative_to(REPO_ROOT) else f.parts
        if f in primary_db:
            routed.append((f, primary_dir))
            used_build_dirs.add(primary_dir)
        elif f in no_except_db or "no_except" in f.name:
            routed.append((f, no_except_dir))
            used_build_dirs.add(no_except_dir)
        elif f in bench_db or "benchmarks" in rel_parts:
            routed.append((f, bench_dir))
            used_build_dirs.add(bench_dir)
        elif f in fuzz_db or "fuzz" in rel_parts:
            routed.append((f, fuzz_dir))
            used_build_dirs.add(fuzz_dir)
        else:
            routed.append((f, primary_dir))
            used_build_dirs.add(primary_dir)

    for bdir in sorted(used_build_dirs):
        check_bmis_if_needed(bdir)

    jobs = args.jobs if args.jobs is not None else default_jobs()
    jobs = min(jobs, len(routed))
    print(f"Running clang-tidy on {len(routed)} file(s) with -j {jobs}...")

    wall_start = time.monotonic()
    results: list[TidyResult] = []
    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            futs = [
                pool.submit(
                    run_one,
                    file_path,
                    bdir,
                    args.extra_arg,
                    warnings_as_errors=not args.no_werror,
                )
                for file_path, bdir in routed
            ]
            for fut in concurrent.futures.as_completed(futs):
                res = fut.result()
                results.append(res)
                rel = res.file.relative_to(REPO_ROOT)
                tag = "PASS" if res.returncode == 0 else "FAIL"
                print(f"[{tag}] {rel} ({res.duration_s:.1f}s)")
                if res.diagnostics:
                    print(res.diagnostics)
                    print()
    except KeyboardInterrupt:
        sys.stderr.write("\nInterrupted; terminating active clang-tidy processes...\n")
        _terminate_active_procs()
        return 130

    wall_s = time.monotonic() - wall_start
    failed = [r for r in results if r.returncode != 0]
    print(
        f"clang-tidy finished: {len(results) - len(failed)} passed, "
        f"{len(failed)} failed in {wall_s:.1f}s wall time."
    )
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
