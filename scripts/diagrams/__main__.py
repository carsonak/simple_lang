"""Draws the pictures of the documentation from their descriptions.

Usage: python3 scripts/diagrams [--check]

Makes docs/images/<name>.svg from each docs/diagrams/<name>.toml. With --check it changes nothing,
and tells which pictures do not fit their description. docs/compiler/building_and_checks.md says
what a description contains. Exit status: 0 when done or nothing to do, 1 otherwise.
"""

import sys
import tomllib
from pathlib import Path

from cards import draw_cards
from timeline import draw_timeline

_KINDS = {"cards": draw_cards, "timeline": draw_timeline}


def drawn(source: Path) -> str:
    """Draws one description.

    Raises:
        ValueError: it cannot be read, or texts in the picture would cover each other.
    """
    spec = tomllib.loads(source.read_text(encoding="utf-8"))
    kind = spec.get("kind", "cards")
    if kind not in _KINDS:
        raise ValueError(f"there is no kind '{kind}', only {', '.join(_KINDS)}")

    try:
        return _KINDS[kind](spec).finish()
    except KeyError as missing:
        raise ValueError(f"{missing} is missing, or names nothing") from missing


def main(arguments: list[str]) -> int:
    """Draws or checks every picture."""
    if arguments not in ([], ["--check"]):
        print(__doc__, file=sys.stderr)
        return 1

    sources = {path.stem: path for path in sorted(Path("docs/diagrams").glob("*.toml"))}
    status = 0
    for name, source in sources.items():
        target = Path("docs/images", f"{name}.svg")
        try:
            picture = drawn(source)
        except ValueError as error:
            print(f"{source}: {error}")
            status = 1
            continue

        if target.exists() and target.read_text(encoding="utf-8") == picture:
            continue

        if arguments:
            print(f"{target}: does not fit {source}; run `mise run docs:diagrams`")
            status = 1
        else:
            target.parent.mkdir(exist_ok=True)
            target.write_text(picture, encoding="utf-8")
            print(f"drew {target}")

    for picture in sorted(Path("docs/images").glob("*.svg")):
        if picture.stem not in sources:
            print(f"{picture}: has no description in docs/diagrams")
            status = 1

    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
