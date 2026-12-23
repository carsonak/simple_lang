#!/usr/bin/env python3
"""Tells what a change of each header costs.

That is how many .cpp files include it, directly or not, and how long these take to compile
according to the .ninja_log of a build.
"""

from __future__ import annotations

import argparse
import re
from collections import defaultdict
from pathlib import Path

INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"')
SOURCE_ROOTS = ("include", "lib", "tests", "tools")


def find_headers_and_sources(root: Path) -> tuple[dict[str, Path], list[Path]]:
    """Finds the headers, by each name they are included with, and the .cpp files."""
    headers: dict[str, Path] = {}
    sources: list[Path] = []
    for sub in SOURCE_ROOTS:
        base = root / sub
        if not base.exists():
            continue

        for path in sorted(base.rglob("*")):
            if not path.is_file():
                continue

            rel = path.relative_to(root).as_posix()
            if path.suffix in (".hpp", ".h", ".def", ".inc"):
                headers[rel] = path
                if rel.startswith("include/"):
                    headers[rel[len("include/") :]] = path
            elif path.suffix == ".cpp":
                sources.append(path)

    return headers, sources


def resolve_include(inc: str, current: Path, root: Path, headers: dict[str, Path]) -> str | None:
    """Finds the file of the project that an include means, or None for others."""
    local = current.parent / inc
    if local.is_file():
        return local.resolve().relative_to(root.resolve()).as_posix()

    if inc in headers:
        return headers[inc].resolve().relative_to(root.resolve()).as_posix()

    return None


def parse_includes(path: Path, root: Path, headers: dict[str, Path]) -> list[str]:
    """Lists the files of the project that a file includes itself."""
    out: list[str] = []
    with path.open(errors="replace") as fh:
        for line in fh:
            m = INCLUDE_RE.match(line)
            if m:
                target = resolve_include(m.group(1), path, root, headers)
                if target is not None:
                    out.append(target)

    return out


def parse_ninja_log(log_path: Path) -> dict[str, float]:
    """Reads how many seconds each object file took."""
    times: dict[str, float] = {}
    if not log_path.is_file():
        return times

    with log_path.open(errors="replace") as fh:
        for line in fh:
            if line.startswith("#"):
                continue

            parts = line.rstrip("\n").split("\t")
            if len(parts) < 4:
                continue

            start_ms, end_ms, _, out_file = parts[0], parts[1], parts[2], parts[3]
            if not out_file.endswith(".o"):
                continue

            try:
                sec = max(0.0, (int(end_ms) - int(start_ms)) / 1000.0)
            except ValueError:
                continue

            times[out_file] = sec

    return times


def main() -> int:
    """Prints the most expensive headers."""
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--root", type=Path, default=Path.cwd())
    ap.add_argument("--build", type=Path, default=Path("debug"))
    ap.add_argument("--top", type=int, default=25)
    args = ap.parse_args()

    root = args.root.resolve()
    headers, sources = find_headers_and_sources(root)
    direct: dict[str, list[str]] = {}
    for rel, path in {
        p.resolve().relative_to(root).as_posix(): p for p in headers.values()
    }.items():
        direct[rel] = parse_includes(path, root, headers)

    memo: dict[str, set[str]] = {}

    def closure(rel: str, stack: set[str]) -> set[str]:
        if rel in memo:
            return memo[rel]

        if rel in stack:
            return set()

        stack.add(rel)
        acc = {rel}
        for child in direct.get(rel, ()):
            acc |= closure(child, stack)

        stack.remove(rel)
        memo[rel] = acc
        return acc

    ninja_times = parse_ninja_log(
        (root / args.build / ".ninja_log")
        if not args.build.is_absolute()
        else (args.build / ".ninja_log")
    )

    def source_time(src_rel: str) -> float:
        suffix = f"/{Path(src_rel).name}.o"
        for out_file, sec in ninja_times.items():
            if out_file.endswith(suffix):
                return sec

        return 0.0

    users: dict[str, list[tuple[str, float]]] = defaultdict(list)
    total_time = 0.0
    for src in sources:
        src_rel = src.resolve().relative_to(root).as_posix()
        sec = source_time(src_rel)
        total_time += sec
        seen: set[str] = set()
        for inc in parse_includes(src, root, headers):
            seen |= closure(inc, set())

        for h in seen:
            users[h].append((src_rel, sec))

    rows = sorted(
        ((len(u), sum(t for _, t in u), h) for h, u in users.items()),
        key=lambda r: (-r[0], -r[1], r[2]),
    )
    print(f"Sources: {len(sources)}, total compile time in .ninja_log: {total_time:.1f}s")
    print(f"{'Files':>6}  {'Time(s)':>8}  Header")
    for count, sec, h in rows[: args.top]:
        print(f"{count:6d}  {sec:8.1f}  {h}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
