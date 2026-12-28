#!/usr/bin/env python3
"""Unified build, test, and environment verification runner.

Runs CMake presets (or configured build dirs) without short-circuiting on the
first failure, captures verbose logs under build/.verify-logs/, and prints a
compact summary table. Also provides a read-only --status environment view.

Exit codes:
    0 - All requested checks passed (or --status succeeded).
    1 - One or more build/test checks failed.
    2 - Missing tool, invalid arguments, or unsafe state (e.g., active lock).
"""

from __future__ import annotations

import argparse
import contextlib
import dataclasses
import datetime as dt
import json
import os
import platform
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path
from typing import Iterator, Sequence

if sys.version_info < (3, 10):
    sys.stderr.write("error: Python 3.10+ is required.\n")
    sys.exit(2)

REPO_ROOT = Path(__file__).resolve().parent.parent
BUILD_DIR = REPO_ROOT / "build"
LOG_ROOT = BUILD_DIR / ".verify-logs"
LOCK_FILE = BUILD_DIR / ".verify.lock"
PRESETS_FILE = REPO_ROOT / "CMakePresets.json"

QUICK_PRESETS = ("dev",)
FULL_PRESETS = (
    "dev",
    "release",
    "asan",
    "no-except",
)
CUSTOM_CONFIGS: dict[str, tuple[str, ...]] = {
    "release-shared": (
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_SHARED_LIBS=ON",
        "-DMTHREAD_WERROR=ON",
    ),
    "no-diag": (
        "-DCMAKE_BUILD_TYPE=Debug",
        "-DMTHREAD_ENABLE_DIAG=OFF",
        "-DMTHREAD_WERROR=ON",
    ),
    "no-coro": (
        "-DCMAKE_BUILD_TYPE=Debug",
        "-DMTHREAD_ENABLE_CORO=OFF",
        "-DMTHREAD_WERROR=ON",
    ),
}
TSAN_PRESET = "tsan"

_ACTIVE_PROCS: list[subprocess.Popen[bytes]] = []


@dataclasses.dataclass
class StepResult:
    name: str
    status: str  # PASS, FAIL, SKIP
    duration_s: float
    log_path: Path | None
    note: str = ""


def is_android_bionic() -> bool:
    """Best-effort detection for Android / Termux (Bionic libc; local-only, not CI-verified)."""
    if os.environ.get("ANDROID_ROOT") or os.environ.get("TERMUX_VERSION"):
        return True
    if Path("/system/build.prop").exists():
        return True
    return "android" in platform.platform().lower()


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
    deadline = time.monotonic() + 3.0
    for proc in list(_ACTIVE_PROCS):
        remaining = max(0.0, deadline - time.monotonic())
        try:
            proc.wait(timeout=remaining)
        except subprocess.TimeoutExpired:
            try:
                if os.name == "posix":
                    os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
                else:
                    proc.kill()
            except OSError:
                pass


@contextlib.contextmanager
def acquire_verify_lock(lock_path: Path) -> Iterator[None]:
    """Acquire a non-blocking OS file lock to prevent concurrent builds."""
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    fh = lock_path.open("a+b")
    locked = False
    try:
        if os.name == "posix":
            import fcntl

            try:
                fcntl.flock(fh.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
                locked = True
            except BlockingIOError:
                sys.stderr.write(
                    f"error: another Verify.py run holds {lock_path.relative_to(REPO_ROOT)}; "
                    "refusing concurrent build.\n"
                )
                sys.exit(2)
        else:
            import msvcrt

            try:
                fh.seek(0)
                msvcrt.locking(fh.fileno(), msvcrt.LK_NBLCK, 1)
                locked = True
            except OSError:
                sys.stderr.write(
                    f"error: another Verify.py run holds {lock_path.relative_to(REPO_ROOT)}; "
                    "refusing concurrent build.\n"
                )
                sys.exit(2)

        fh.seek(0)
        fh.truncate()
        fh.write(f"pid={os.getpid()}\n".encode("utf-8"))
        fh.flush()
        yield
    finally:
        if locked:
            try:
                if os.name == "posix":
                    import fcntl

                    fcntl.flock(fh.fileno(), fcntl.LOCK_UN)
                else:
                    import msvcrt

                    fh.seek(0)
                    msvcrt.locking(fh.fileno(), msvcrt.LK_UNLCK, 1)
            except OSError:
                pass
        fh.close()


def load_preset_names() -> tuple[set[str], set[str], set[str]]:
    """Return (configure_presets, build_presets, test_presets) from CMakePresets.json."""
    if not PRESETS_FILE.is_file():
        return set(), set(), set()
    try:
        data = json.loads(PRESETS_FILE.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        sys.stderr.write(f"error: failed to parse {PRESETS_FILE.name}: {exc}\n")
        sys.exit(2)

    def _names(key: str) -> set[str]:
        return {
            item["name"]
            for item in data.get(key, [])
            if isinstance(item, dict) and isinstance(item.get("name"), str)
        }

    return (
        _names("configurePresets"),
        _names("buildPresets"),
        _names("testPresets"),
    )


def run_logged_command(
    name: str,
    cmd: Sequence[str],
    log_path: Path,
    cwd: Path = REPO_ROOT,
) -> StepResult:
    """Run a command, streaming combined output to log_path."""
    log_path.parent.mkdir(parents=True, exist_ok=True)
    start = time.monotonic()
    with log_path.open("wb") as log_fh:
        header = f"$ {' '.join(cmd)}\n(cwd: {cwd})\n\n".encode("utf-8")
        log_fh.write(header)
        log_fh.flush()
        popen_kwargs: dict[str, object] = {
            "cwd": cwd,
            "stdout": log_fh,
            "stderr": subprocess.STDOUT,
        }
        if os.name == "posix":
            popen_kwargs["start_new_session"] = True
        proc = subprocess.Popen(cmd, **popen_kwargs)  # type: ignore[arg-type]
        _ACTIVE_PROCS.append(proc)
        try:
            rc = proc.wait()
        finally:
            if proc in _ACTIVE_PROCS:
                _ACTIVE_PROCS.remove(proc)

    elapsed = time.monotonic() - start
    status = "PASS" if rc == 0 else "FAIL"
    note = "" if rc == 0 else f"exit {rc}"
    return StepResult(
        name=name,
        status=status,
        duration_s=elapsed,
        log_path=log_path,
        note=note,
    )


def run_preset_cycle(
    preset: str,
    log_dir: Path,
    configure_presets: set[str],
    build_presets: set[str],
    test_presets: set[str],
) -> list[StepResult]:
    """Configure, build, and test a single CMake preset."""
    results: list[StepResult] = []
    if configure_presets and preset not in configure_presets:
        results.append(
            StepResult(
                name=f"preset:{preset}",
                status="SKIP",
                duration_s=0.0,
                log_path=None,
                note="preset not defined in CMakePresets.json",
            )
        )
        return results

    cfg = run_logged_command(
        f"{preset}:configure",
        ["cmake", "--preset", preset],
        log_dir / f"{preset}_configure.log",
    )
    results.append(cfg)
    if cfg.status != "PASS":
        return results

    build_cmd = (
        ["cmake", "--build", "--preset", preset]
        if preset in build_presets
        else ["cmake", "--build", str(BUILD_DIR / preset)]
    )
    bld = run_logged_command(
        f"{preset}:build",
        build_cmd,
        log_dir / f"{preset}_build.log",
    )
    results.append(bld)
    if bld.status != "PASS":
        return results

    if preset in test_presets:
        test_cmd = ["ctest", "--preset", preset, "--output-on-failure"]
    else:
        test_cmd = ["ctest", "--test-dir", str(BUILD_DIR / preset), "--output-on-failure"]
    tst = run_logged_command(
        f"{preset}:test",
        test_cmd,
        log_dir / f"{preset}_test.log",
    )
    results.append(tst)
    return results


def run_custom_config_cycle(
    name: str,
    cmake_args: Sequence[str],
    log_dir: Path,
) -> list[StepResult]:
    """Configure, build, and test a non-preset build directory."""
    results: list[StepResult] = []
    build_subdir = BUILD_DIR / name
    cfg = run_logged_command(
        f"{name}:configure",
        ["cmake", "-B", str(build_subdir), "-G", "Ninja", *cmake_args],
        log_dir / f"{name}_configure.log",
    )
    results.append(cfg)
    if cfg.status != "PASS":
        return results

    bld = run_logged_command(
        f"{name}:build",
        ["cmake", "--build", str(build_subdir)],
        log_dir / f"{name}_build.log",
    )
    results.append(bld)
    if bld.status != "PASS":
        return results

    tst = run_logged_command(
        f"{name}:test",
        ["ctest", "--test-dir", str(build_subdir), "--output-on-failure"],
        log_dir / f"{name}_test.log",
    )
    results.append(tst)
    return results


def run_install_check(log_dir: Path, build_subdir: str = "release") -> StepResult:
    """Verify cmake --install into a temporary staging prefix under build/."""
    target_build = BUILD_DIR / build_subdir
    if not target_build.is_dir():
        return StepResult(
            name="install",
            status="SKIP",
            duration_s=0.0,
            log_path=None,
            note=f"{target_build.relative_to(REPO_ROOT)} not built",
        )
    prefix = BUILD_DIR / ".verify-install-stage"
    if prefix.exists():
        shutil.rmtree(prefix)
    return run_logged_command(
        "install",
        ["cmake", "--install", str(target_build), "--prefix", str(prefix)],
        log_dir / "install.log",
    )


def run_examples(log_dir: Path, build_subdir: str = "dev") -> list[StepResult]:
    """Run discovered example executables under build/<build_subdir>/examples/."""
    examples_dir = BUILD_DIR / build_subdir / "examples"
    if not examples_dir.is_dir():
        return [
            StepResult(
                name="examples",
                status="SKIP",
                duration_s=0.0,
                log_path=None,
                note=f"no directory {examples_dir.relative_to(REPO_ROOT)}",
            )
        ]

    executables = sorted(
        p
        for p in examples_dir.iterdir()
        if p.is_file() and os.access(p, os.X_OK) and not p.suffix == ".so"
    )
    if not executables:
        return [
            StepResult(
                name="examples",
                status="SKIP",
                duration_s=0.0,
                log_path=None,
                note="no built example binaries found",
            )
        ]

    results: list[StepResult] = []
    for exe in executables:
        results.append(
            run_logged_command(
                f"example:{exe.name}",
                [str(exe)],
                log_dir / f"example_{exe.name}.log",
            )
        )
    return results


def print_summary_table(results: Sequence[StepResult]) -> None:
    name_w = max((len(r.name) for r in results), default=10)
    name_w = max(name_w, 12)
    print()
    print(f"{'STEP':<{name_w}}  {'STATUS':<6}  {'TIME':>7}  DETAILS")
    print(f"{'-' * name_w}  {'-' * 6}  {'-' * 7}  {'-' * 40}")
    for r in results:
        rel_log = (
            str(r.log_path.relative_to(REPO_ROOT)) if r.log_path is not None else "-"
        )
        detail = f"{r.note} ({rel_log})" if r.note and r.log_path else (r.note or rel_log)
        print(f"{r.name:<{name_w}}  {r.status:<6}  {r.duration_s:6.1f}s  {detail}")
    passed = sum(1 for r in results if r.status == "PASS")
    failed = sum(1 for r in results if r.status == "FAIL")
    skipped = sum(1 for r in results if r.status == "SKIP")
    print()
    print(f"Summary: {passed} passed, {failed} failed, {skipped} skipped.")


def _capture_first_line(cmd: Sequence[str]) -> str:
    exe = shutil.which(cmd[0])
    if not exe:
        return "not found"
    try:
        out = subprocess.check_output(
            cmd, cwd=REPO_ROOT, stderr=subprocess.STDOUT, text=True, timeout=5
        )
        lines = [line.strip() for line in out.splitlines() if line.strip()]
        if not lines:
            return "available"
        if cmd[0] == "clang-tidy" and lines[0].startswith("LLVM ("):
            for line in lines[1:]:
                if "version" in line.lower():
                    return line
        return lines[0]
    except (OSError, subprocess.SubprocessError):
        return "error"


def print_status() -> int:
    """Read-only repository and toolchain status summary."""
    version_file = REPO_ROOT / "VERSION"
    version = (
        version_file.read_text(encoding="utf-8").strip()
        if version_file.is_file()
        else "<missing>"
    )
    print(f"Repo root : {REPO_ROOT}")
    print(f"VERSION   : {version}")
    print(f"Host      : {platform.system()} {platform.machine()} (Python {platform.python_version()})")
    if is_android_bionic():
        print("Platform  : Android/Bionic detected (local-only, not CI-verified; TSan disabled by default)")

    if shutil.which("git"):
        branch = _capture_first_line(["git", "rev-parse", "--abbrev-ref", "HEAD"])
        head = _capture_first_line(["git", "rev-parse", "--short", "HEAD"])
        tag = _capture_first_line(["git", "describe", "--tags", "--abbrev=0"])
        dirty = subprocess.run(
            ["git", "status", "--porcelain"],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        ).stdout.splitlines()
        remotes = subprocess.run(
            ["git", "remote"],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        ).stdout.split()
        print(f"Git HEAD  : {branch} @ {head} (latest tag: {tag})")
        print(f"Dirty     : {len(dirty)} file(s)")
        print(f"Remotes   : {', '.join(remotes) if remotes else 'none'}")
    else:
        print("Git       : not found")

    build_dirs = (
        sorted(p.name for p in BUILD_DIR.iterdir() if p.is_dir() and not p.name.startswith("."))
        if BUILD_DIR.is_dir()
        else []
    )
    print(f"Build dirs: {', '.join(build_dirs) if build_dirs else 'none'}")
    print("Tools     :")
    for tool, flag in (
        ("cmake", "--version"),
        ("ctest", "--version"),
        ("ninja", "--version"),
        ("clang-format", "--version"),
        ("clang-tidy", "--version"),
    ):
        print(f"  - {tool:<13} {_capture_first_line([tool, flag])}")
    return 0


def parse_args(argv: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run CMake preset builds, tests, examples, and install checks."
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--quick",
        action="store_true",
        help="Run the default dev preset build + tests (default mode).",
    )
    mode.add_argument(
        "--full",
        action="store_true",
        help="Run all standard presets, install check, and examples.",
    )
    mode.add_argument(
        "--status",
        action="store_true",
        help="Print read-only repo, build directory, and toolchain status.",
    )
    parser.add_argument(
        "--tsan",
        action="store_true",
        help="Include the opt-in ThreadSanitizer preset.",
    )
    parser.add_argument(
        "--force-tsan",
        action="store_true",
        help="Run TSan even on Android/Bionic hosts (may abort in tsan_rtl).",
    )
    parser.add_argument(
        "--presets",
        nargs="+",
        metavar="PRESET",
        help="Explicit list of CMake presets to run instead of --quick/--full defaults.",
    )
    parser.add_argument(
        "--skip-install",
        action="store_true",
        help="Skip the cmake --install staging check in --full mode.",
    )
    parser.add_argument(
        "--skip-examples",
        action="store_true",
        help="Skip running built example executables in --full mode.",
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv if argv is not None else sys.argv[1:])

    if args.status:
        return print_status()

    for required in ("cmake", "ctest"):
        if not shutil.which(required):
            sys.stderr.write(f"error: required tool '{required}' not found in PATH.\n")
            return 2

    if not PRESETS_FILE.is_file():
        sys.stderr.write(
            f"error: {PRESETS_FILE.relative_to(REPO_ROOT)} not found. "
            "Verify.py delegates build flags to CMake presets.\n"
        )
        return 2

    configure_presets, build_presets, test_presets = load_preset_names()

    if args.presets:
        presets: list[str] = list(args.presets)
    elif args.full:
        presets = list(FULL_PRESETS)
    else:
        presets = list(QUICK_PRESETS)

    results: list[StepResult] = []
    if args.tsan:
        if is_android_bionic() and not args.force_tsan:
            sys.stderr.write(
                "warning: Android/Bionic detected; skipping TSan to avoid "
                "tsan_rtl.cpp:1062 abort (pass --force-tsan to override).\n"
            )
            results.append(
                StepResult(
                    name=f"preset:{TSAN_PRESET}",
                    status="SKIP",
                    duration_s=0.0,
                    log_path=None,
                    note="skipped on Android/Bionic",
                )
            )
        elif TSAN_PRESET not in presets:
            presets.append(TSAN_PRESET)

    stamp = dt.datetime.now().strftime("%Y%m%d-%H%M%S")
    log_dir = LOG_ROOT / stamp

    try:
        with acquire_verify_lock(LOCK_FILE):
            for preset in presets:
                if preset in CUSTOM_CONFIGS and preset not in configure_presets:
                    results.extend(
                        run_custom_config_cycle(preset, CUSTOM_CONFIGS[preset], log_dir)
                    )
                else:
                    results.extend(
                        run_preset_cycle(
                            preset,
                            log_dir,
                            configure_presets,
                            build_presets,
                            test_presets,
                        )
                    )

            if args.full and not args.presets:
                for name, cmake_args in CUSTOM_CONFIGS.items():
                    results.extend(run_custom_config_cycle(name, cmake_args, log_dir))

            if args.full and not args.skip_install:
                results.append(run_install_check(log_dir, build_subdir="release"))
            if args.full and not args.skip_examples:
                results.extend(run_examples(log_dir, build_subdir="dev"))
    except KeyboardInterrupt:
        sys.stderr.write("\nInterrupted; terminating active child processes...\n")
        _terminate_active_procs()
        return 130

    print_summary_table(results)
    has_failure = any(r.status == "FAIL" for r in results)
    return 1 if has_failure else 0


if __name__ == "__main__":
    sys.exit(main())
