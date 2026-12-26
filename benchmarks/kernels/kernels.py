"""What the scripts here share: the kernels, and how each language builds them."""

import json
import shutil
import subprocess
from pathlib import Path
from types import MappingProxyType

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent

# Small sizes, for counting instructions: each takes well below a second.
SMALL = MappingProxyType(
    {
        "big": 2_000,
        "bignum": 500,
        "chan": 20_000,
        "coro": 500,
        "fan": 2_000,
        "idle": 500,
        "json": 2_000,
        "locks": 2_000,
        "loop": 1_000_000,
        "loop_modules": 1_000_000,
        "map": 20_000,
        "pingpong": 2_000,
        "region_json": 2_000,
        "slice": 5,
        "sort": 1_000,
        "spawn": 2_000,
        "strs": 20_000,
        "vecpush": 1,
    }
)
# Objects in the file that the json kernel reads (about 13.5 MB)
JSON_OBJECTS = 300_000
# Rust kernels that need crates; rustc alone builds the others
CARGO = frozenset(
    {"big", "bignum", "coro", "fan", "idle", "json", "locks", "pingpong", "region_json", "spawn"}
)


def write_json(path: Path, objects: int) -> None:
    """Writes the input of the json kernel, unless it is there."""
    if path.exists():
        return

    tags = ("alpha", "beta", "gamma")
    with path.open("w", encoding="utf-8") as file:
        json.dump(
            [{"id": i, "score": (i * 37 + 13) % 1000, "tag": tags[i % 3]} for i in range(objects)],
            file,
        )


def build_with_cargo(name: str, out: Path) -> list[str] | None:
    """Builds a Rust kernel that needs crates, in the versions of Cargo.lock.

    Returns the command that runs it, or None when Cargo is not installed.
    """
    if shutil.which("cargo") is None:
        return None

    target = out / "cargo"
    subprocess.run(
        [
            "cargo",
            "build",
            "--quiet",
            "--release",
            "--locked",
            "--bin",
            name,
            "--manifest-path",
            str(HERE / "rust/Cargo.toml"),
            "--target-dir",
            str(target),
        ],
        check=True,
    )
    return [str(target / "release" / name)]


def build(language: str, name: str, out: Path, slangc: Path) -> list[str] | None:
    """Builds a kernel.

    Returns the command that runs it, or None when the language does not have
    this kernel or is not installed.
    """
    if language == "python":
        # `json.py` would hide the module json
        source = HERE / "python" / ("json_file.py" if name == "json" else f"{name}.py")
        python = shutil.which("python3")
        return [python, str(source)] if python else None

    suffix = {"slang": "sl", "go": "go", "rust": "rs"}[language]
    source = HERE / language / f"{name}.{suffix}"
    if language == "slang" and not source.exists():
        source = HERE / language / name / "main.sl"  # A kernel of several modules

    if not source.exists():
        return None

    if language == "rust" and name in CARGO:
        return build_with_cargo(name, out)

    program = out / f"{language}-{name}"
    if language == "slang":
        command = [str(slangc), "build", "-O3", "--deny-warnings", "-o", str(program), str(source)]
    elif language == "go":
        command = ["go", "build", "-o", str(program), str(source)]
    else:
        command = [
            "rustc",
            "--edition=2024",
            "-Copt-level=3",
            "-Clto=fat",
            "-Ccodegen-units=1",
            "-o",
            str(program),
            str(source),
        ]

    if shutil.which(command[0]) is None:
        return None

    subprocess.run(command, check=True)
    return [str(program)]
