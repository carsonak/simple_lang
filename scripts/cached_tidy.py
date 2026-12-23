#!/usr/bin/env python3
"""Runs clang-tidy on many sources and remembers what it said about each.

A source is only looked at again when something that clang-tidy reads for it differs: the
source, any header it includes (those of the system too), its compiler options, the rules in
.clang-tidy, or the version of clang-tidy. scripts/lint.sh uses it.

Usage: cached_tidy.py <directory of compile_commands.json> <logs> [clang-tidy arguments] < sources
  Reads names of sources, one on each line, relative to the current directory.
  LINT_CACHE=<directory>  where answers are kept (default ~/.cache/simple_lang/lint; every
                          checkout may share it); LINT_CACHE=off keeps none
  JOBS=<n>                sources to look at at once (default: all cores)
  CXX=<c++>               its clang-scan-deps finds the headers (default clang++-21)
Writes to <logs>:
  <source>.txt  what clang-tidy said, with '.' in place of '/' in the name
  failed        sources that clang-tidy could not compile
  unbuilt       sources that no target builds, which have no options
Exit status: 0 also with findings; 2 when it could not run.
"""

import concurrent.futures
import dataclasses
import functools
import hashlib
import json
import os
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
import time

ROOT = str(pathlib.Path.cwd())
PLACEHOLDER = "@ROOT@"
KEPT_DAYS = 30


@dataclasses.dataclass(frozen=True)
class Answer:
    """What clang-tidy said about a source."""

    text: str
    status: int


@functools.cache
def content_hash(path: str) -> str | None:
    """Return the hash of a file's content, or None if it cannot be read."""
    try:
        return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()

    except OSError:
        return None


def program_beside(compiler: str, name: str) -> str | None:
    """Find a program that belongs to a compiler, such as clang-scan-deps of clang++-21."""
    found = shutil.which(compiler)
    beside = pathlib.Path(found).resolve().parent / name if found else None
    if beside and beside.exists():
        return str(beside)

    version = re.search(r"-\d+$", compiler)
    return shutil.which(name + (version[0] if version else ""))


def scan_headers(scanner: str, database: pathlib.Path, jobs: int) -> dict[str, list[str]]:
    """Ask clang-scan-deps for the files that the compiler reads for each source of a database."""
    sources = {os.path.normpath(entry["file"]) for entry in json.loads(database.read_text())}
    result = subprocess.run(
        [scanner, "-compilation-database", str(database), "-format=make", "-j", str(jobs)],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        print(f"{scanner} could not read every source: {result.stderr[:300]}", file=sys.stderr)

    headers = {}
    # A rule for each source: "target: file file", with a backslash before line ends. The source
    # comes before its headers, but after lists that options name, such as those of sanitizers.
    for rule in result.stdout.replace("\\\n", " ").splitlines():
        names = re.split(r"(?<!\\) +", rule.partition(": ")[2].strip())
        files = [os.path.normpath(name.replace("\\ ", " ")) for name in names if name]
        source = next((name for name in files if name in sources), None)
        if source:
            headers[source] = files

    return headers


class Cache:
    """Answers of earlier runs, each in a file named by what it depends on."""

    def __init__(self, directory: pathlib.Path | None) -> None:
        """Use a directory, or keep nothing."""
        self.directory = directory

    def path(self, key: str) -> pathlib.Path | None:
        """Return where an answer lies."""
        return self.directory / key[:2] / key if self.directory else None

    def find(self, key: str | None) -> Answer | None:
        """Return the answer for a key, if there is one."""
        path = self.path(key) if key else None
        if path is None or not path.exists():
            return None

        os.utime(path)  # still in use
        return Answer(path.read_text().replace(PLACEHOLDER, ROOT), 0)

    def keep(self, key: str | None, answer: Answer) -> None:
        """Keep an answer. One about a source that does not compile may depend on more."""
        path = self.path(key) if key else None
        if path is None or answer.status != 0:
            return

        path.parent.mkdir(parents=True, exist_ok=True)
        # Under another name first: a run beside this one must not read half of it
        unfinished = path.with_suffix(f".{os.getpid()}")
        unfinished.write_text(answer.text.replace(ROOT, PLACEHOLDER))
        unfinished.replace(path)

    def forget_old(self) -> None:
        """Remove answers that no run has asked for in a long time."""
        if not self.directory or not self.directory.exists():
            return

        oldest = time.time() - KEPT_DAYS * 24 * 60 * 60
        for path in self.directory.glob("??/*"):
            if path.stat().st_mtime < oldest:
                path.unlink(missing_ok=True)


def cache_from_environment() -> Cache:
    """Return the cache that LINT_CACHE names."""
    named = os.environ.get("LINT_CACHE", "")
    if named == "off":
        return Cache(None)

    base = pathlib.Path(os.environ.get("XDG_CACHE_HOME") or pathlib.Path.home() / ".cache")
    return Cache(pathlib.Path(named) if named else base / "simple_lang" / "lint")


def rules_for(source: str) -> str:
    """Return the .clang-tidy of each directory above a source, which may add to one another."""
    rules = [parent / ".clang-tidy" for parent in pathlib.PurePath(source).parents]
    return "\n".join(f"{name} {content_hash(str(name))}" for name in rules)


def key_of(entry: dict, files: list[str] | None, common: str) -> str | None:
    """Return a hash of everything that the answer about a source depends on.

    None when that is not known: then nobody would notice when a header changes.
    """
    hashes = [content_hash(name) for name in files or []]
    if not hashes or None in hashes:
        return None

    parts = [common, entry["command"].replace(ROOT, PLACEHOLDER)]
    parts += [
        f"{name.replace(ROOT, PLACEHOLDER)} {known}"
        for name, known in zip(files or [], hashes, strict=True)
    ]
    return hashlib.sha256("\n".join(parts).encode()).hexdigest()


def look_at(entry: dict, command: list[str]) -> Answer:
    """Run clang-tidy on a source."""
    result = subprocess.run(
        [*command, entry["file"]],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        check=False,
    )
    return Answer(result.stdout, result.returncode)


def main() -> int:
    """Answer for each source on standard input."""
    if len(sys.argv) < 3:
        print(__doc__, file=sys.stderr)
        return 2

    commands, logs = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    tidy = shutil.which("clang-tidy")
    if tidy is None:
        print("clang-tidy is missing", file=sys.stderr)
        return 2

    jobs = int(os.environ.get("JOBS") or os.cpu_count() or 1)
    command = [tidy, "--quiet", "-p", str(commands), *sys.argv[3:]]
    entries = {
        os.path.relpath(entry["file"]): entry
        for entry in json.loads((commands / "compile_commands.json").read_text())
    }
    sources = [line.strip() for line in sys.stdin if line.strip()]
    unbuilt = [source for source in sources if source not in entries]
    wanted = [source for source in sources if source in entries]

    cache = cache_from_environment()
    headers = {}
    scanner = program_beside(os.environ.get("CXX") or "clang++-21", "clang-scan-deps")
    if cache.directory and scanner:
        # Only the wanted ones: for a small change, scanning all takes longer than looking at it
        asked = logs / "scanned"
        asked.mkdir(parents=True, exist_ok=True)
        database = asked / "compile_commands.json"
        database.write_text(json.dumps([entries[source] for source in wanted]))
        headers = scan_headers(scanner, database, jobs)
        lost = len(wanted) - len(headers)
        if lost:
            print(f"the headers of {lost} sources are not known; these are always looked at")

    version = subprocess.run([tidy, "--version"], capture_output=True, text=True, check=False)
    common = "\n".join([version.stdout, shlex.join(sys.argv[3:])]).replace(ROOT, PLACEHOLDER)

    def answer(source: str) -> tuple[str, Answer, bool]:
        entry = entries[source]
        files = headers.get(os.path.normpath(entry["file"]))
        key = key_of(entry, files, common + rules_for(source))
        known = cache.find(key)
        if known:
            return source, known, True

        fresh = look_at(entry, command)
        cache.keep(key, fresh)
        return source, fresh, False

    failed, remembered = [], 0
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for source, said, was_known in pool.map(answer, wanted):
            (logs / f"{source.replace('/', '.')}.txt").write_text(said.text)
            remembered += was_known
            if said.status != 0:
                failed.append(source)

    for name, names in (("failed", failed), ("unbuilt", unbuilt)):
        if names:
            (logs / name).write_text("".join(f"{source}\n" for source in names))

    cache.forget_old()
    print(f"{remembered} of {len(wanted)} sources are as clang-tidy saw them before")
    return 0


if __name__ == "__main__":
    sys.exit(main())
