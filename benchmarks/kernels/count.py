#!/usr/bin/env python3
"""Counts the instructions that the simple_lang kernels run on small inputs.

Counts repeat from run to run, which times do not, so a small loss of speed shows
here. They are compared with baseline.json: more than 3% above it is an error.
A change that is meant to cost more updates the baseline with --update.
The counts depend on the processor's features and on the versions of LLVM and libc,
so a new machine starts with --update on a commit that is known to be good.
"""

import argparse
import json
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from kernels import HERE, ROOT, SMALL, build, write_json

ALLOWED = 0.03
BASELINE = HERE / "baseline.json"
# These run on several threads, whose waiting is counted as well
UNSTEADY = frozenset({"chan", "coro", "fan", "idle", "locks", "pingpong", "spawn"})
# Each run seeds its hash maps anew, and more or fewer keys collide. The lowest
# of several counts is the one without bad luck.
SEEDED = frozenset({"json", "map"})
SEEDED_RUNS = 6


def count(name: str, out: Path, slangc: Path) -> int:
    """Returns the instructions that one kernel takes."""
    command = build("slang", name, out, slangc)
    argument = str(SMALL[name])
    if name == "json":
        data = out / "small.json"
        write_json(data, SMALL[name])
        argument = str(data)

    counts = []
    for _ in range(SEEDED_RUNS if name in SEEDED else 1):
        result = subprocess.run(
            [
                "valgrind",
                "--tool=cachegrind",
                "--cache-sim=no",
                "--cachegrind-out-file=/dev/null",
                *command,
                argument,
            ],
            check=True,
            capture_output=True,
            text=True,
        )
        found = re.search(r"I\s+refs:\s+([\d,]+)", result.stderr)
        if found is None:
            sys.exit(f"{name}: valgrind printed no count\n{result.stderr}")

        counts.append(int(found[1].replace(",", "")))

    return min(counts)


def main() -> int:
    """Counts, compares with the baseline, and gives 1 when a kernel got worse."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--slangc", type=Path, default=ROOT / "release/tools/slangc/slangc")
    parser.add_argument(
        "--update", action="store_true", help="store the counts as the new baseline"
    )
    options = parser.parse_args()
    names = [name for name in SMALL if name not in UNSTEADY]
    with tempfile.TemporaryDirectory() as out, ThreadPoolExecutor(2) as pool:
        counts = dict(
            zip(
                names,
                pool.map(lambda name: count(name, Path(out), options.slangc.resolve()), names),
                strict=True,
            )
        )

    baseline = json.loads(BASELINE.read_text()) if BASELINE.exists() else {}
    worse = False
    for name, now in counts.items():
        before = baseline.get(name)
        change = now / before - 1 if before else 0.0
        is_worse = not options.update and (before is None or change > ALLOWED)
        worse |= is_worse
        note = "  TOO MANY" if is_worse else ""
        if before is None:
            note = "  not in the baseline"

        print(f"{name:12} {now:13,} {change:+7.1%}{note}")

    if options.update:
        BASELINE.write_text(json.dumps(counts, indent=4) + "\n")
    elif min(now / baseline.get(name, now) for name, now in counts.items()) < 1 - ALLOWED:
        print("Some counts fell: store them with --update, so that they stay low.")

    return 1 if worse else 0


if __name__ == "__main__":
    sys.exit(main())
