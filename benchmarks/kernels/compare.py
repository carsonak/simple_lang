#!/usr/bin/env python3
"""Compares the kernels in simple_lang, Go, Rust and Python.

Prints the median time of each (with how far the runs spread) and the most memory
it used, as Markdown. Stops when two languages print different results. Run it on
an idle machine.
"""

import argparse
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from kernels import JSON_OBJECTS, ROOT, SMALL, build, write_json

LANGUAGES = ("slang", "go", "rust", "python")


def run(command: list[str], memory_file: Path) -> tuple[float, int, str]:
    """Runs a program; returns its seconds, peak memory in KB, and output.

    GNU time starts the program, because Linux counts the memory of the process
    that starts a program as the program's own, and Python's is more than most
    kernels use.
    """
    start = time.perf_counter()
    result = subprocess.run(
        ["/usr/bin/time", "-f", "%M", "-o", str(memory_file), *command],
        stdout=subprocess.PIPE,
        text=True,
    )
    seconds = time.perf_counter() - start
    if result.returncode != 0:
        sys.exit(f"{command} ended with {result.returncode}")

    return seconds, int(memory_file.read_text()), result.stdout


def main() -> None:
    """Times the kernels named on the command line and prints a table."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernels", nargs="*", default=sorted(SMALL))
    parser.add_argument("--runs", type=int, default=10)
    parser.add_argument(
        "--languages",
        default=",".join(LANGUAGES[:3]),
        help="default: slang,go,rust; python takes long",
    )
    parser.add_argument("--slangc", type=Path, default=ROOT / "release/tools/slangc/slangc")
    options = parser.parse_args()
    languages = options.languages.split(",")
    print("| Kernel | " + " | ".join(languages) + " |")
    print("| --- |" + " --- |" * len(languages))
    with tempfile.TemporaryDirectory() as name:
        out = Path(name)
        for kernel in options.kernels:
            arguments = []
            if kernel == "json":
                write_json(out / "data.json", JSON_OBJECTS)
                arguments = [str(out / "data.json")]

            cells = []
            expected = None
            for language in languages:
                command = build(language, kernel, out, options.slangc.resolve())
                if command is None:
                    cells.append("-")
                    continue

                run(command + arguments, out / "memory")  # The first run fills caches
                results = [run(command + arguments, out / "memory") for _ in range(options.runs)]
                output = results[0][2]
                if expected is not None and output != expected:
                    sys.exit(f"{kernel}: {language} printed {output!r}, not {expected!r}")

                expected = output
                times = [seconds for seconds, _, _ in results]
                memory = max(kilobytes for _, kilobytes, _ in results)
                spread = (max(times) - min(times)) / 2
                cells.append(
                    f"{statistics.median(times):.3f} s ±{spread:.3f}, {memory / 1024:.0f} MB"
                )

            print(f"| {kernel} | " + " | ".join(cells) + " |", flush=True)


if __name__ == "__main__":
    main()
