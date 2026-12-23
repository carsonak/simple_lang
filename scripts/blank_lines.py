#!/usr/bin/env python3
"""Puts a blank line after each indented block of Python that something follows.

ruff has no rule for this. scripts/format.sh runs it, and with --check it only tells.
"""

import ast
import sys
from pathlib import Path


def missing(source: str) -> list[int]:
    """Lists the lines that end a block and have more code or a comment right below."""
    lines = source.splitlines()
    found = set()
    for node in ast.walk(ast.parse(source)):
        for field in ("body", "orelse", "finalbody"):
            block = getattr(node, field, None)
            if not isinstance(block, list):
                continue

            # The last statement of a block needs nothing: what holds the block is looked at too
            for statement in block[:-1]:
                end = statement.end_lineno
                if hasattr(statement, "body") and end < len(lines) and lines[end].strip():
                    found.add(end)

    return sorted(found)


def main(arguments: list[str]) -> int:
    """Repairs the files named, or with --check gives 1 when one needs it."""
    check = arguments[:1] == ["--check"]
    status = 0
    for name in arguments[1:] if check else arguments:
        path = Path(name)
        source = path.read_text(encoding="utf-8")
        ends = missing(source)
        if check:
            for line in ends:
                print(f"{name}:{line}: no blank line after the block")
                status = 1
        elif ends:
            lines = source.splitlines(keepends=True)
            for line in reversed(ends):
                lines.insert(line, "\n")

            path.write_text("".join(lines), encoding="utf-8")

    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
