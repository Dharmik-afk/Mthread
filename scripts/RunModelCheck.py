#!/usr/bin/env python3
"""TLC and GenMC model-check runner with runtime-generated TLC configs.

Runs Mthread's TLA+ specifications (specs/*.tla) via TLC using temporary .cfg
files generated at runtime (no .cfg files committed to the repository) and
Mthread's shared-header weak-memory litmus tests (tests/model_check/*.cpp) via
GenMC.

Exit codes:
    0 - Selected model checks passed (or --dry-run / --status completed).
    1 - One or more model checks failed.
    2 - Missing tool (java/tla2tools.jar/tlc or genmc) or invalid arguments.
"""

from __future__ import annotations

import argparse
import dataclasses
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Sequence

if sys.version_info < (3, 10):
    sys.stderr.write("error: Python 3.10+ is required.\n")
    sys.exit(2)

REPO_ROOT = Path(__file__).resolve().parent.parent
SPECS_DIR = REPO_ROOT / "specs"
LITMUS_DIR = REPO_ROOT / "tests" / "model_check"


@dataclasses.dataclass(frozen=True)
class TlaSpec:
    name: str
    path: Path
    specification: str
    invariants: tuple[str, ...]
    disable_deadlock: bool = False


TLA_SPECS: dict[str, TlaSpec] = {
    "chase_lev_deque": TlaSpec(
        name="chase_lev_deque",
        path=SPECS_DIR / "chase_lev_deque.tla",
        specification="Spec",
        invariants=("TypeOK", "NoDoubleExecute", "NoLostTask", "QueueOrderValid"),
        disable_deadlock=False,
    ),
    "eventcount": TlaSpec(
        name="eventcount",
        path=SPECS_DIR / "eventcount.tla",
        specification="Spec",
        invariants=("TypeOK", "NoLostWakeup"),
        # Single-shot handshake terminates once wState = "done" and workReady = TRUE.
        disable_deadlock=True,
    ),
    "async_scope_teardown": TlaSpec(
        name="async_scope_teardown",
        path=SPECS_DIR / "async_scope_teardown.tla",
        specification="Spec",
        invariants=(
            "TypeOK",
            "ActiveCountExact",
            "NoLeakedFrames",
            "NoUseAfterDestroy",
            "CancelPropagates",
        ),
        # Terminating protocol: stops once mgrPhase = "stopped" and all frames destroyed.
        disable_deadlock=True,
    ),
}

@dataclasses.dataclass(frozen=True)
class GenmcTest:
    path: Path
    include_dir: Path


GENMC_TESTS: dict[str, GenmcTest] = {
    "chase_lev": GenmcTest(
        path=LITMUS_DIR / "litmus_chase_lev.cpp",
        include_dir=REPO_ROOT / "src" / "mthread" / "exec",
    ),
    "eventcount": GenmcTest(
        path=LITMUS_DIR / "litmus_eventcount.cpp",
        include_dir=REPO_ROOT / "src" / "mthread" / "exec",
    ),
    "eventcount_multi": GenmcTest(
        path=LITMUS_DIR / "litmus_eventcount_multi.cpp",
        include_dir=REPO_ROOT / "src" / "mthread" / "exec",
    ),
    "spsc": GenmcTest(
        path=LITMUS_DIR / "litmus_spsc.cpp",
        include_dir=REPO_ROOT / "src" / "mthread" / "sync",
    ),
    "oneshot": GenmcTest(
        path=LITMUS_DIR / "litmus_oneshot.cpp",
        include_dir=REPO_ROOT / "src" / "mthread" / "sync",
    ),
}


def render_tlc_config(spec: TlaSpec, *, max_items: int, max_thieves: int) -> str:
    lines = [f"SPECIFICATION {spec.specification}"]
    if spec.name == "chase_lev_deque":
        lines.extend(
            [
                "",
                "CONSTANTS",
                f"    MaxItems = {max_items}",
                f"    MaxThieves = {max_thieves}",
            ]
        )
    elif spec.name == "async_scope_teardown":
        lines.extend(
            [
                "",
                "CONSTANTS",
                "    MaxScopes = 2",
                "    MaxTasks = 2",
            ]
        )
    lines.extend(["", "INVARIANTS"])
    for inv in spec.invariants:
        lines.append(f"    {inv}")
    lines.append("")
    return "\n".join(lines)


def resolve_tlc_command(tlc_jar_arg: str | None) -> list[str] | None:
    if tlc_jar_arg:
        jar = Path(tlc_jar_arg).expanduser()
        java = shutil.which("java")
        if not java or not jar.is_file():
            return None
        return [java, "-XX:+UseParallelGC", "-cp", str(jar), "tlc2.TLC"]

    env_jar = os.environ.get("TLA2TOOLS_JAR")
    if env_jar:
        jar = Path(env_jar).expanduser()
        java = shutil.which("java")
        if java and jar.is_file():
            return [java, "-XX:+UseParallelGC", "-cp", str(jar), "tlc2.TLC"]

    tlc_bin = shutil.which("tlc") or shutil.which("tlc2")
    if tlc_bin:
        return [tlc_bin]
    return None


def resolve_genmc_command() -> str | None:
    return shutil.which("genmc")


def build_tlc_invocation(
    base_cmd: list[str],
    spec: TlaSpec,
    cfg_path: Path,
    *,
    workers: str,
) -> list[str]:
    cmd = [*base_cmd, "-workers", workers, "-cleanup"]
    if spec.disable_deadlock:
        cmd.append("-deadlock")
    cmd.extend(["-config", str(cfg_path), spec.path.name])
    return cmd


def build_genmc_invocation(genmc_bin: str, test: GenmcTest, *, unroll: int) -> list[str]:
    return [
        genmc_bin,
        f"-unroll={unroll}",
        "--",
        "-std=c++23",
        f"-I{test.include_dir}",
        "-DMTHREAD_MODEL_CHECK=1",
        "-DMTHREAD_GENMC_SINGLE_SHOT=1",
        str(test.path),
    ]


def print_status(tlc_jar_arg: str | None) -> int:
    java = shutil.which("java")
    tlc_cmd = resolve_tlc_command(tlc_jar_arg)
    genmc_bin = resolve_genmc_command()
    print(f"java  : {java or 'not found'}")
    print(f"tlc   : {' '.join(tlc_cmd) if tlc_cmd else 'not found (set TLA2TOOLS_JAR or --tlc-jar)'}")
    print(f"genmc : {genmc_bin or 'not found'}")
    print(f"specs : {', '.join(TLA_SPECS)}")
    print(f"litmus: {', '.join(GENMC_TESTS)}")
    return 0


def parse_args(argv: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run TLC (with runtime-generated .cfg) and GenMC model checks."
    )
    parser.add_argument(
        "--tool",
        choices=("all", "tlc", "genmc"),
        default="all",
        help="Select which verification tool(s) to run (default: all).",
    )
    parser.add_argument(
        "--spec",
        choices=("all", *TLA_SPECS.keys()),
        default="all",
        help="Select which TLA+ specification to check (default: all).",
    )
    parser.add_argument(
        "--test",
        choices=("all", *GENMC_TESTS.keys()),
        default="all",
        help="Select which GenMC litmus test to check (default: all).",
    )
    parser.add_argument(
        "--max-items",
        type=int,
        default=3,
        help="MaxItems constant for chase_lev_deque.tla (default: 3).",
    )
    parser.add_argument(
        "--max-thieves",
        type=int,
        default=2,
        help="MaxThieves constant for chase_lev_deque.tla (default: 2).",
    )
    parser.add_argument(
        "--workers",
        default="auto",
        help="TLC -workers value (default: auto).",
    )
    parser.add_argument(
        "--tlc-jar",
        default=None,
        help="Path to tla2tools.jar (overrides TLA2TOOLS_JAR env var).",
    )
    parser.add_argument(
        "--genmc-unroll",
        type=int,
        default=10,
        help="Loop unroll bound passed to GenMC as -unroll=N (default: 10).",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Print generated TLC configs and commands without running tools.",
    )
    parser.add_argument(
        "--status",
        action="store_true",
        help="Report local availability of java, TLC, and GenMC.",
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv if argv is not None else sys.argv[1:])

    if args.status:
        return print_status(args.tlc_jar)

    if args.max_items < 1 or args.max_thieves < 1 or args.genmc_unroll < 1:
        sys.stderr.write("error: --max-items, --max-thieves, and --genmc-unroll must be >= 1.\n")
        return 2

    selected_specs = (
        list(TLA_SPECS.values()) if args.spec == "all" else [TLA_SPECS[args.spec]]
    )
    selected_tests = (
        list(GENMC_TESTS.items())
        if args.test == "all"
        else [(args.test, GENMC_TESTS[args.test])]
    )

    run_tlc = args.tool in ("all", "tlc")
    run_genmc = args.tool in ("all", "genmc")

    tlc_base: list[str] | None = None
    genmc_bin: str | None = None

    if run_tlc:
        tlc_base = resolve_tlc_command(args.tlc_jar)
        if not tlc_base and not args.dry_run:
            sys.stderr.write(
                "error: TLC not found. Install java + tla2tools.jar (set TLA2TOOLS_JAR "
                "or pass --tlc-jar) or put tlc on PATH.\n"
            )
            return 2

    if run_genmc:
        genmc_bin = resolve_genmc_command()
        if not genmc_bin and not args.dry_run:
            sys.stderr.write("error: genmc not found in PATH.\n")
            return 2

    failed = 0

    if run_tlc:
        effective_tlc = tlc_base or ["java", "-XX:+UseParallelGC", "-cp", "<tla2tools.jar>", "tlc2.TLC"]
        with tempfile.TemporaryDirectory(prefix="mthread-tlc-") as tmp_dir:
            tmp_path = Path(tmp_dir)
            for spec in selected_specs:
                if not spec.path.is_file():
                    sys.stderr.write(f"error: missing spec file: {spec.path}\n")
                    return 2
                cfg_text = render_tlc_config(
                    spec, max_items=args.max_items, max_thieves=args.max_thieves
                )
                cfg_path = tmp_path / f"{spec.name}.cfg"
                cfg_path.write_text(cfg_text, encoding="utf-8")
                cmd = build_tlc_invocation(effective_tlc, spec, cfg_path, workers=args.workers)
                if args.dry_run:
                    print(f"=== TLC {spec.name} (cwd={SPECS_DIR}) ===")
                    print(cfg_text.rstrip())
                    print("CMD:", " ".join(cmd))
                    print()
                    continue
                print(f"[TLC] {spec.name} ...")
                proc = subprocess.run(cmd, cwd=SPECS_DIR, check=False)
                if proc.returncode != 0:
                    print(f"[FAIL] TLC {spec.name} (exit {proc.returncode})")
                    failed += 1
                else:
                    print(f"[PASS] TLC {spec.name}")

    if run_genmc:
        effective_genmc = genmc_bin or "genmc"
        for name, test in selected_tests:
            if not test.path.is_file():
                sys.stderr.write(f"error: missing litmus test file: {test.path}\n")
                return 2
            cmd = build_genmc_invocation(effective_genmc, test, unroll=args.genmc_unroll)
            if args.dry_run:
                print(f"=== GenMC {name} ===")
                print("CMD:", " ".join(cmd))
                print()
                continue
            print(f"[GenMC] {name} ...")
            proc = subprocess.run(cmd, cwd=REPO_ROOT, check=False)
            if proc.returncode != 0:
                print(f"[FAIL] GenMC {name} (exit {proc.returncode})")
                failed += 1
            else:
                print(f"[PASS] GenMC {name}")

    if args.dry_run:
        return 0
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
