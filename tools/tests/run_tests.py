#!/usr/bin/env python3
"""Configure, build and run flight's tests for one or more build configurations.

Results go to tools/tests/results/: summary.md for the overview, and per configuration the configure, build and
ctest logs plus ctest's JUnit report.
"""

import argparse
import platform
import shutil
import subprocess
import sys
import time
import xml.etree.ElementTree as ElementTree
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RESULTS = Path(__file__).resolve().parent / "results"
IS_WINDOWS = platform.system() == "Windows"
IS_LINUX = platform.system() == "Linux"


@dataclass
class Config:
    name: str
    description: str
    cmake_args: list[str]
    available: bool = True
    unavailable_reason: str = ""


def configs() -> dict[str, Config]:
    clang = shutil.which("clang++") is not None and shutil.which("clang") is not None
    sanitizers_reason = "sanitizers aren't supported with MSVC" if IS_WINDOWS else ""
    clang_reason = "Linux only" if not IS_LINUX else ("clang/clang++ not in PATH" if not clang else "")
    return {
        c.name: c
        for c in [
            Config("debug", "Debug", ["-DCMAKE_BUILD_TYPE=Debug"]),
            Config("release", "Release", ["-DCMAKE_BUILD_TYPE=Release"]),
            Config(
                "asan",
                "Debug + AddressSanitizer + UBSan",
                ["-DCMAKE_BUILD_TYPE=Debug", "-DFLIGHT_ENABLE_SANITIZERS=ON", "-DFLIGHT_BUILD_EXAMPLES=OFF"],
                not IS_WINDOWS,
                sanitizers_reason,
            ),
            Config(
                "tsan",
                "Debug + ThreadSanitizer",
                ["-DCMAKE_BUILD_TYPE=Debug", "-DFLIGHT_ENABLE_TSAN=ON", "-DFLIGHT_BUILD_EXAMPLES=OFF"],
                not IS_WINDOWS,
                sanitizers_reason,
            ),
            Config(
                "clang",
                "Debug, Clang + libc++",
                [
                    "-DCMAKE_BUILD_TYPE=Debug",
                    "-DCMAKE_C_COMPILER=clang",
                    "-DCMAKE_CXX_COMPILER=clang++",
                    "-DCMAKE_CXX_FLAGS=-stdlib=libc++",
                    "-DCMAKE_EXE_LINKER_FLAGS=-stdlib=libc++",
                ],
                IS_LINUX and clang,
                clang_reason,
            ),
        ]
    }


@dataclass
class TestCase:
    name: str
    status: str  # passed, failed or skipped
    seconds: float
    output: str = ""


@dataclass
class Outcome:
    config: Config
    stage: str = "not run"  # configure, build or test: the last stage reached
    ok: bool = False
    seconds: float = 0.0
    tests: list[TestCase] = field(default_factory=list)

    def count(self, status: str) -> int:
        return sum(1 for t in self.tests if t.status == status)


def run_logged(cmd: list[str], log: Path, verbose: bool) -> bool:
    with log.open("w", encoding="utf-8") as out:
        out.write("$ " + " ".join(cmd) + "\n\n")
        out.flush()
        proc = subprocess.Popen(
            cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace"
        )
        assert proc.stdout is not None
        for line in proc.stdout:
            out.write(line)
            if verbose:
                sys.stdout.write(line)
        return proc.wait() == 0


def parse_junit(path: Path) -> list[TestCase]:
    if not path.is_file():
        return []
    cases = []
    for case in ElementTree.parse(path).getroot().iter("testcase"):
        failure = case.find("failure")
        skipped = case.find("skipped")
        status = case.get("status", "run")
        if failure is not None or status == "fail":
            state = "failed"
        elif skipped is not None or status in ("disabled", "notrun"):
            state = "skipped"
        else:
            state = "passed"
        output = case.findtext("system-out") or (failure.get("message", "") if failure is not None else "")
        cases.append(TestCase(case.get("name", "?"), state, float(case.get("time", "0") or 0), output))
    return cases


def run_config(config: Config, args: argparse.Namespace) -> Outcome:
    outcome = Outcome(config)
    out_dir = RESULTS / config.name
    out_dir.mkdir(parents=True, exist_ok=True)
    build_dir = ROOT / "build" / f"test-{config.name}"
    start = time.monotonic()

    print(f"[{config.name}] configuring {build_dir.relative_to(ROOT)}")
    outcome.stage = "configure"
    configure = ["cmake", "-S", str(ROOT), "-B", str(build_dir), "-G", "Ninja", *config.cmake_args]
    if not run_logged(configure, out_dir / "configure.log", args.verbose):
        outcome.seconds = time.monotonic() - start
        return outcome

    print(f"[{config.name}] building")
    outcome.stage = "build"
    if not run_logged(["cmake", "--build", str(build_dir)], out_dir / "build.log", args.verbose):
        outcome.seconds = time.monotonic() - start
        return outcome

    print(f"[{config.name}] testing")
    outcome.stage = "test"
    junit = out_dir / "junit.xml"
    junit.unlink(missing_ok=True)
    ctest = [
        "ctest",
        "--test-dir",
        str(build_dir),
        "--output-on-failure",
        "--output-junit",
        str(junit),
        "-j",
        str(args.jobs),
    ]
    if args.filter:
        ctest += ["-R", args.filter]
    if args.repeat > 1:
        ctest += ["--repeat", f"until-fail:{args.repeat}"]
    outcome.ok = run_logged(ctest, out_dir / "ctest.log", args.verbose)
    outcome.tests = parse_junit(junit)
    outcome.seconds = time.monotonic() - start
    return outcome


def git_revision() -> str:
    try:
        rev = subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, capture_output=True, text=True, check=True
        ).stdout.strip()
        dirty = subprocess.run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT,
                               capture_output=True, text=True).stdout.strip()
        return rev + (" (uncommitted changes)" if dirty else "")
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def write_summary(outcomes: list[Outcome], skipped: list[Config], args: argparse.Namespace) -> Path:
    lines = [
        "# flight test results",
        "",
        f"- Date: {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}",
        f"- Commit: {git_revision()}",
        f"- Platform: {platform.system()} {platform.machine()}",
    ]
    if args.filter:
        lines.append(f"- Filter: `{args.filter}`")
    if args.repeat > 1:
        lines.append(f"- Repeat: until-fail:{args.repeat}")
    lines += [
        "",
        "| Config | Result | Passed | Failed | Skipped | Time |",
        "|---|---|---|---|---|---|",
    ]
    for o in outcomes:
        result = "PASS" if o.ok else f"FAIL ({o.stage})"
        lines.append(
            f"| {o.config.name} ({o.config.description}) | {result} | {o.count('passed')} | {o.count('failed')} "
            f"| {o.count('skipped')} | {o.seconds:.1f}s |"
        )
    for c in skipped:
        lines.append(f"| {c.name} ({c.description}) | not run: {c.unavailable_reason} | | | | |")

    for o in outcomes:
        if o.ok:
            continue
        lines += ["", f"## {o.config.name}: failed at {o.stage}", ""]
        if o.stage in ("configure", "build"):
            lines.append(f"See `{o.config.name}/{o.stage}.log`.")
            continue
        failed = [t for t in o.tests if t.status == "failed"]
        if not failed:
            lines.append(f"ctest failed without a failing test case; see `{o.config.name}/ctest.log`.")
        for t in failed:
            excerpt = "\n".join(t.output.strip().splitlines()[-40:])
            lines += [f"### {t.name}", "", "```", excerpt or "(no output)", "```", ""]

    summary = RESULTS / "summary.md"
    summary.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return summary


def main() -> int:
    available = configs()
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument(
        "--configs",
        default="debug",
        help=f"comma-separated list from {', '.join(available)}, or 'all' (default: debug)",
    )
    parser.add_argument("-R", "--filter", help="only run tests whose name matches this regex (ctest -R)")
    parser.add_argument("--repeat", type=int, default=1, help="run each test up to N times, stopping on a failure")
    parser.add_argument("-j", "--jobs", type=int, default=1, help="tests to run in parallel (default: 1)")
    parser.add_argument("-v", "--verbose", action="store_true", help="also stream tool output to the terminal")
    args = parser.parse_args()

    if shutil.which("ninja") is None:
        sys.exit("error: ninja not found in PATH (import std needs the Ninja generator)")

    names = list(available) if args.configs == "all" else [n.strip() for n in args.configs.split(",") if n.strip()]
    unknown = [n for n in names if n not in available]
    if unknown:
        sys.exit(f"error: unknown config(s): {', '.join(unknown)}")

    selected = [available[n] for n in names]
    runnable = [c for c in selected if c.available]
    skipped = [c for c in selected if not c.available]
    for c in skipped:
        print(f"[{c.name}] skipped: {c.unavailable_reason}")

    RESULTS.mkdir(parents=True, exist_ok=True)
    outcomes = [run_config(c, args) for c in runnable]
    summary = write_summary(outcomes, skipped, args)

    print()
    for o in outcomes:
        status = "PASS" if o.ok else f"FAIL at {o.stage}"
        print(f"  {o.config.name:8} {status:16} {o.count('passed')} passed, {o.count('failed')} failed")
    print(f"\nSummary written to {summary.relative_to(ROOT)}")
    return 0 if outcomes and all(o.ok for o in outcomes) else 1


if __name__ == "__main__":
    sys.exit(main())
