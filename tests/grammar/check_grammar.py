#!/usr/bin/env python3
"""Checks docs/simple_lang.g4 and docs/simple_lang_lexer.g4 with ANTLR4.

Generates the Java lexer/parser from the grammar files (with `-Werror`) and verifies:
  - Every `.sl` source in `std/` and `benchmarks/kernels/slang/` parses cleanly.
  - Every valid `.sl` test in `tests/lang/` (including semantic/module/warning `.reject.sl`
    files that have no `L`/`P` error markers) parses cleanly.
  - Every `P`-code parser-error test in `tests/lang/` and `docs/` is rejected, except an
    explicit allowlist of context-dependent parser checks (nesting depth, numeric range).
  - Every non-`ignore=` `slang` code block in `docs/`, `std/`, and `README.md` matches its
    expected accept/reject status.

When `antlr4`, `javac`, `java`, or `antlr4-runtime.jar` is unavailable on this host, the
script prints a clear `SKIP:` message and exits 0 (CTest skips without silently claiming a
grammar pass).
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

# Parser-error tests that are syntactically valid context-free grammar and rejected only by
# non-CFG parser checks (recursion depth limit or numeric range checks in format specs).
CONTEXT_DEPENDENT_P_REJECTS: set[str] = {
    "tests/lang/syntax/nesting.reject.sl",  # P0019: 1000+ nested `~` operators
}

# Lexer-error tests that require Unicode NFC/UTF-8/character-escape checks beyond CFG lexing.
LEXER_ERROR_CODES = re.compile(r"\bL\d{4}\b")
PARSER_ERROR_CODES = re.compile(r"\bP\d{4}\b")

ANTLR_RUNTIME_CANDIDATES = (
    "/usr/share/java/antlr4-runtime.jar",
    "/usr/local/share/java/antlr4-runtime.jar",
)


def find_antlr_runtime(explicit: str | None) -> Path | None:
    """Locate antlr4-runtime.jar on the system."""
    if explicit:
        p = Path(explicit)
        return p if p.is_file() else None

    env_cp = os.environ.get("ANTLR4_RUNTIME_JAR")
    if env_cp and Path(env_cp).is_file():
        return Path(env_cp)

    for candidate in ANTLR_RUNTIME_CANDIDATES:
        p = Path(candidate)
        if p.is_file():
            return p

    return None


def doc_comments_of(text: str) -> str:
    """Extract `///` doc-comment lines from a `.sl` file (matching runner/text.cpp)."""
    out: list[str] = []
    for line in text.splitlines():
        stripped = line.lstrip()
        if stripped.startswith("///") and not stripped.startswith("////"):
            body = stripped[3:]
            if body.startswith(" "):
                body = body[1:]

            out.append(body)

    return "\n".join(out) + ("\n" if out else "")


def extract_doc_examples(
    path: Path, rel: str, tmp_dir: Path, counter: list[int]
) -> list[tuple[str, str, Path]]:
    """Extract slang code blocks from Markdown or `.sl` doc comments."""
    raw = path.read_text(encoding="utf-8")
    text = doc_comments_of(raw) if path.suffix == ".sl" else raw
    entries: list[tuple[str, str, Path]] = []
    in_example = False
    in_other = False
    expect = "accept"
    start_line = 0
    buf: list[str] = []

    for lineno, line in enumerate(text.splitlines(), start=1):
        bare = line.strip()
        if not bare.startswith("```"):
            if in_example:
                buf.append(line)

            continue

        if in_example or in_other:
            if in_example:
                label = f"{rel}:{start_line}"
                if expect != "skip":
                    counter[0] += 1
                    out_file = tmp_dir / f"doc_{counter[0]:05d}.sl"
                    out_file.write_text("\n".join(buf) + "\n", encoding="utf-8")
                    entries.append((expect, label, out_file))

            in_example = False
            in_other = False
            buf = []
            continue

        info = bare[3:].strip()
        marks = info.split()
        if marks and marks[0] == "slang" and "ignore=" not in info:
            in_example = True
            start_line = lineno
            buf = []
            expect = "accept"
            if len(marks) == 2 and marks[1].startswith("reject="):
                codes = marks[1].removeprefix("reject=").split(",")
                has_l = any(c.startswith("L") for c in codes)
                has_p = any(c.startswith("P") for c in codes)
                if has_l:
                    expect = "skip"
                elif has_p:
                    expect = "reject"
            elif len(marks) == 2 and marks[1].startswith("file="):
                expect = "accept"
        else:
            in_other = True

    return entries


def collect_manifest(repo: Path, tmp_dir: Path) -> list[tuple[str, str, Path]]:
    """Gather all (expect, label, path) checks across the repository."""
    entries: list[tuple[str, str, Path]] = []

    # 1. std/ and benchmarks/kernels/slang/
    for folder in (repo / "std", repo / "benchmarks" / "kernels" / "slang"):
        if not folder.is_dir():
            continue

        for sl in sorted(folder.rglob("*.sl")):
            rel = sl.relative_to(repo).as_posix()
            entries.append(("accept", rel, sl))

    # 2. tests/lang/
    lang_dir = repo / "tests" / "lang"
    for sl in sorted(lang_dir.rglob("*.sl")):
        rel = sl.relative_to(repo).as_posix()
        try:
            text = sl.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            # Invalid UTF-8 lexer test (e.g. L0006).
            continue

        marks = [line.split("//~", 1)[1] for line in text.splitlines() if "//~" in line]
        mark_blob = "\n".join(marks)
        has_l = bool(LEXER_ERROR_CODES.search(mark_blob))
        has_p = bool(PARSER_ERROR_CODES.search(mark_blob))
        if has_l:
            # Lexer-only diagnostics (bad UTF-8, NFC, bad escapes, etc.) are tested by test_lexer.
            continue

        if has_p:
            if rel in CONTEXT_DEPENDENT_P_REJECTS:
                continue

            entries.append(("reject", rel, sl))
        else:
            entries.append(("accept", rel, sl))

    # 3. Documentation examples in docs/, std/ doc comments, and README.md
    counter = [0]
    doc_sources: list[Path] = []
    for root in (repo / "docs", repo / "std"):
        if root.is_dir():
            doc_sources.extend(
                sorted(p for p in root.rglob("*") if p.suffix in {".md", ".sl"} and p.is_file())
            )

    readme = repo / "README.md"
    if readme.is_file():
        doc_sources.append(readme)

    for src in doc_sources:
        rel = src.relative_to(repo).as_posix()
        entries.extend(extract_doc_examples(src, rel, tmp_dir, counter))

    return entries


def main() -> int:
    """Entry point for the ANTLR4 grammar verification test."""
    parser = argparse.ArgumentParser(description="Verify docs/simple_lang.g4 using ANTLR4")
    parser.add_argument("--repo", required=True, help="Repository root directory")
    parser.add_argument("--antlr4", default=None, help="Path to antlr4 binary")
    parser.add_argument("--javac", default=None, help="Path to javac binary")
    parser.add_argument("--java", default=None, help="Path to java binary")
    parser.add_argument("--runtime-jar", default=None, help="Path to antlr4-runtime.jar")
    args = parser.parse_args()

    antlr4 = args.antlr4 or shutil.which("antlr4")
    javac = args.javac or shutil.which("javac")
    java = args.java or shutil.which("java")
    runtime_jar = find_antlr_runtime(args.runtime_jar)

    missing = []
    if not antlr4:
        missing.append("antlr4")

    if not javac:
        missing.append("javac")

    if not java:
        missing.append("java")

    if not runtime_jar:
        missing.append("antlr4-runtime.jar")

    if missing:
        print(
            f"SKIP: grammar check requires {', '.join(missing)} "
            "(not installed on this host; verified where antlr4 + Java are present)"
        )
        return 0

    repo = Path(args.repo).resolve()
    docs_dir = repo / "docs"
    java_driver = repo / "tests" / "grammar" / "GrammarCheck.java"

    with tempfile.TemporaryDirectory(prefix="slang_grammar_check_") as tmp:
        tmp_path = Path(tmp)
        gen_dir = tmp_path / "gen"
        gen_dir.mkdir()
        docs_tmp = tmp_path / "docs"
        docs_tmp.mkdir()

        # 1. Generate lexer & parser with -Werror
        subprocess.run(
            [antlr4, "-Werror", "-o", str(gen_dir), "simple_lang_lexer.g4"],
            cwd=docs_dir,
            check=True,
        )
        subprocess.run(
            [
                antlr4,
                "-Werror",
                "-o",
                str(gen_dir),
                "-lib",
                str(gen_dir),
                "simple_lang.g4",
            ],
            cwd=docs_dir,
            check=True,
        )

        # 2. Compile generated Java sources + batch driver
        java_files = [str(p) for p in sorted(gen_dir.glob("*.java"))] + [str(java_driver)]
        subprocess.run(
            [javac, "-cp", str(runtime_jar), "-d", str(gen_dir), *java_files],
            check=True,
        )

        # 3. Build manifest and parse all inputs in one JVM run
        manifest_entries = collect_manifest(repo, docs_tmp)
        manifest_file = tmp_path / "manifest.tsv"
        with manifest_file.open("w", encoding="utf-8") as fh:
            for expect, label, path in manifest_entries:
                fh.write(f"{expect}\t{label}\t{path}\n")

        cp = f"{gen_dir}{os.pathsep}{runtime_jar}"
        proc = subprocess.run([java, "-cp", cp, "GrammarCheck", str(manifest_file)])
        return proc.returncode


if __name__ == "__main__":
    sys.exit(main())
