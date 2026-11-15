#!/usr/bin/env python3
"""make quick: run the checks that the files changed since the last commit call for.

It reads `git diff --name-only HEAD` and the untracked files, prints each check
it chose and why, then runs them, cheapest first, pinned to 8 CPUs at nice +10
like the regression (rtl_test.pin_process). It is not a substitute for the full
regression: run `make rtl-test` before calling a change done.
"""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

import rtl_test

ROOT = Path(__file__).resolve().parent.parent
CORE = "rtl-test core tier"
SELF_TEST = "rtl-test self-test"
# Every check, in the order they run.
CHECKS = {
    "check": ["make", "--no-print-directory", "check"],
    "sv-lint": ["make", "--no-print-directory", "sv-lint"],
    "sv-format-check": ["make", "--no-print-directory", "sv-format-check"],
    "model-test": ["make", "--no-print-directory", "model-test"],
    SELF_TEST: [sys.executable, "scripts/test_rtl_test.py"],
    CORE: ["make", "--no-print-directory", "rtl-test", "RTL_TEST_TIER=core"],
}
NOT_FULL = "quick: not a substitute for the full regression; run make rtl-test before calling a change done"


def checks_for(path: str) -> tuple[tuple[str, ...], str]:
    """The checks a changed path calls for, and why."""
    if path.endswith(".md"):
        return ("check",), "documentation"
    if path.endswith(".sv"):
        return ("sv-lint", "sv-format-check", CORE), "SystemVerilog"
    if path.startswith(("model/", "tb/dpi/")):
        return ("model-test", CORE), "model or DPI adapter"
    if path == "scripts/rtl_test.py":
        return (SELF_TEST, CORE), "the RTL regression script"
    if path in ("scripts/quick_check.py", "scripts/test_rtl_test.py"):
        return (SELF_TEST,), "make quick or the regression's tests"
    return ("model-test", CORE), "anything else: the model tests and the core tier"


def choose(paths) -> dict[str, list[str]]:
    """Check name -> the changed paths, with reasons, that chose it, in CHECKS order."""
    reasons = {}
    for path in paths:
        names, why = checks_for(path)
        for name in names:
            reasons.setdefault(name, []).append(f"{path} ({why})")
    return {name: reasons[name] for name in CHECKS if name in reasons}


def changed_paths() -> list[str]:
    def git(*args):
        return subprocess.run(["git", *args], cwd=ROOT, check=True, capture_output=True,
                              text=True).stdout.splitlines()
    return sorted(set(git("diff", "--name-only", "HEAD") + git("ls-files", "--others", "--exclude-standard")))


def main() -> int:
    if rtl_test.pin_process() is None:
        print(f"quick: could not pin to {rtl_test.MAX_JOBS} CPUs; not running", file=sys.stderr)
        return 2
    chosen = choose(changed_paths())
    if not chosen:
        print("quick: nothing changed since the last commit")
    for name, why in chosen.items():
        more = f", and {len(why) - 3} more" if len(why) > 3 else ""
        print(f"quick: {name}: {', '.join(why[:3])}{more}")
    print(NOT_FULL, flush=True)
    failed = [name for name in chosen if subprocess.run(CHECKS[name], cwd=ROOT).returncode != 0]
    print(f"quick: {len(chosen) - len(failed)} of {len(chosen)} checks passed"
          + (f"; failed: {', '.join(failed)}" if failed else ""))
    print(NOT_FULL)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
