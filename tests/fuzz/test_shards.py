#!/usr/bin/env python3
"""Checks how the replay of the fuzzers is divided into tests.

Together the parts must cover the same inputs as an undivided run, and
SLANG_FUZZ_SEED_OFFSET must shift the seeds the same way each time.
"""

import os
import subprocess
import sys


def run_list(replay: str, args: list[str], env: dict[str, str] | None = None) -> list[str]:
    """Asks the program which inputs it would try."""
    merged = os.environ.copy()
    if env:
        merged.update(env)
    else:
        merged.pop("SLANG_FUZZ_SEED_OFFSET", None)

    res = subprocess.run([replay, *args, "--list"], capture_output=True, text=True, env=merged)
    if res.returncode != 0:
        raise RuntimeError(f"command failed ({res.returncode}): {args}\n{res.stderr}")

    return [line.strip() for line in res.stdout.splitlines() if line.strip()]


def check_parity(replay: str, name: str, unsplit: list[str], shards: list[list[str]]) -> None:
    """Fails unless the parts have each input of the whole exactly once."""
    expected = sorted(run_list(replay, unsplit))
    combined: list[str] = []
    for s in shards:
        combined.extend(run_list(replay, s))

    if len(combined) != len(set(combined)):
        raise AssertionError(f"{name}: duplicate inputs across shards")

    if sorted(combined) != expected:
        raise AssertionError(f"{name}: shard union ({len(combined)}) != unsplit ({len(expected)})")


def main() -> int:
    """Checks each kind of input."""
    if len(sys.argv) != 4:
        print("usage: test_shards.py <slang_fuzz_replay> <corpus_dir> <lang_dir>", file=sys.stderr)
        return 2

    replay, corpus, lang_dir = sys.argv[1:4]

    check_parity(
        replay,
        "references",
        ["references", "--random=6"],
        [["references", f"--seed={i}", "--random=1"] for i in range(6)],
    )
    check_parity(
        replay,
        "programs",
        ["programs", "--random=24"],
        [["programs", f"--seed={i * 6}", "--random=6"] for i in range(4)],
    )
    check_parity(
        replay,
        "rejected",
        ["rejected", "--random=100"],
        [["rejected", f"--seed={i * 25}", "--random=25"] for i in range(4)],
    )
    check_parity(
        replay,
        "frontend",
        ["frontend", "--random=200", corpus, lang_dir],
        [["frontend", "--random=200", f"--shard={i}/4", corpus, lang_dir] for i in range(4)],
    )

    shifted = run_list(
        replay, ["references", "--seed=2", "--random=2"], {"SLANG_FUZZ_SEED_OFFSET": "1000"}
    )
    if shifted != ["seed:1002", "seed:1003"]:
        raise AssertionError(f"SLANG_FUZZ_SEED_OFFSET failed: got {shifted}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
