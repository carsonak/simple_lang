"""Draws shapes and text into an SVG file that looks the same everywhere.

A reader's machine has other fonts than ours. Every text therefore says how wide it is, and the
reader's font is squeezed or stretched to that. So the widths below only have to be close to those
of common fonts, and no font is needed to make a drawing.
"""

from dataclasses import dataclass, field
from html import escape

SANS = "Helvetica, Arial, 'Liberation Sans', sans-serif"
MONO = "Menlo, Consolas, 'DejaVu Sans Mono', monospace"

# How wide Helvetica draws the characters from the space to the tilde, in thousandths of its size
# fmt: off
_SANS_WIDTHS = [
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,
    556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556,
    1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,
    667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556,
    333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556,
    556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584,
]
# fmt: on
_MONO_WIDTH = 602
_BOLD = 1.06

# Colours for a light page, and for a dark one: all readable on the surfaces below them
SURFACES = {
    "canvas": ("#ffffff", "#0b1120"),
    "group": ("#f1f5f9", "#0f172a"),
    "card": ("#ffffff", "#172236"),
    "rule": ("#cbd5e1", "#334155"),
    "strong": ("#0f172a", "#ffffff"),
    "text": ("#334155", "#e2e8f0"),
}
ACCENTS = {
    "blue": ("#1d4ed8", "#60a5fa"),
    "cyan": ("#0e7490", "#22d3ee"),
    "emerald": ("#047857", "#34d399"),
    "amber": ("#b45309", "#fbbf24"),
    "violet": ("#6d28d9", "#c084fc"),
    "rose": ("#be123c", "#fb7185"),
    "slate": ("#475569", "#94a3b8"),
}


@dataclass(frozen=True)
class Box:
    """A rectangle, with the text in it for messages."""

    x: float
    y: float
    width: float
    height: float
    text: str = ""

    def overlaps(self, other: "Box") -> bool:
        """Tells whether both cover some place."""
        return (
            self.x < other.x + other.width
            and other.x < self.x + self.width
            and self.y < other.y + other.height
            and other.y < self.y + self.height
        )


def parts_of(text: str) -> list[tuple[str, bool]]:
    """Splits a text at its backticks, and says of each part whether it is code."""
    return [(part, index % 2 == 1) for index, part in enumerate(text.split("`")) if part]


def width_of(text: str, size: int, *, bold: bool = False) -> float:
    """Gives the room that a text takes; what stands in backticks is code."""
    total = 0.0
    for part, is_code in parts_of(text):
        if is_code:
            total += len(part) * _MONO_WIDTH * size / 1000
        else:
            widths = (_SANS_WIDTHS[ord(char) - 32] if " " <= char <= "~" else 600 for char in part)
            total += sum(widths) * size / 1000 * (_BOLD if bold else 1)

    return total


@dataclass
class Drawing:
    """Collects the elements of a picture, and finds texts that cover each other."""

    width: int
    description: str
    height: int = 0
    _shapes: list[str] = field(default_factory=list)
    _labels: list[str] = field(default_factory=list)
    _texts: list[Box] = field(default_factory=list)

    def rect(self, box: Box, surface: str, accent: str | None = None, *, dashed: bool = False):
        """Draws a rectangle with round corners, and a border in the colour of `accent`."""
        style = f' class="{surface}' + (f' line-{accent}"' if accent else '"')
        dash = ' stroke-dasharray="6 4"' if dashed else ""
        self._shapes.append(
            f'<rect x="{box.x:g}" y="{box.y:g}" width="{box.width:g}" height="{box.height:g}" '
            f'rx="8"{style}{dash}/>'
        )

    def rule(self, x: float, y: float, width: float, height: float = 0):
        """Draws a thin line that separates two things."""
        self._shapes.append(f'<path d="M{x:g} {y:g}l{width:g} {height:g}" class="rule"/>')

    def text(
        self, x: float, y: float, text: str, size: int, style: str = "text", *, bold: bool = False
    ) -> Box:
        """Writes a text that starts at `x`, on the line `y`.

        Raises:
            ValueError: another text is there already.
        """
        box = self._claim(x, y, text, size, bold=bold)
        self._shapes.append(self._written(x, y, text, size, style, bold=bold))
        return box

    def label(self, x: float, y: float, text: str, accent: str):
        """Writes a text in a frame around the point, above everything else.

        Raises:
            ValueError: another text is there already.
        """
        size = 13
        width = width_of(text, size)
        box = self._claim(x - width / 2, y + 5, text, size)
        self._labels.append(
            f'<rect x="{box.x - 8:g}" y="{y - 12:g}" width="{width + 16:g}" height="24" rx="6" '
            f'class="canvas line-{accent}"/>'
        )
        self._labels.append(self._written(box.x, y + 5, text, size, f"fill-{accent}"))

    def arrow(self, points: list[tuple[float, float]], accent: str, *, dashed: bool = False):
        """Draws a line with round corners through the points, and a head at its end."""
        start = points[0]
        path = [f"M{start[0]:g} {start[1]:g}"]
        for before, corner, after in zip(points, points[1:], points[2:], strict=False):
            into, out = _towards(corner, before), _towards(corner, after)
            path.append(
                f"L{into[0]:g} {into[1]:g}Q{corner[0]:g} {corner[1]:g} {out[0]:g} {out[1]:g}"
            )

        path.append(f"L{points[-1][0]:g} {points[-1][1]:g}")
        dash = ' stroke-dasharray="6 4"' if dashed else ""
        self._shapes.append(
            f'<path d="{"".join(path)}" class="arrow line-{accent}"{dash} '
            f'marker-end="url(#head-{accent})"/>'
        )

    def finish(self) -> str:
        """Gives the text of the SVG file."""
        size = f"{self.width} {self.height}"
        used = [name for name in ACCENTS if any(f"head-{name})" in shape for shape in self._shapes)]
        heads = (
            f'<marker id="head-{name}" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="7" '
            f'markerHeight="7" orient="auto">'
            f'<path d="M0 0L10 5L0 10z" class="fill-{name}"/></marker>'
            for name in used
        )
        return "\n".join(
            [
                f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {size}" '
                f'width="{self.width}" height="{self.height}" role="img">',
                f"<title>{escape(self.description)}</title>",
                f"<style>{_styles()}</style>",
                f"<defs>{''.join(heads)}</defs>",
                f'<rect width="{self.width}" height="{self.height}" rx="12" class="canvas"/>',
                *self._shapes,
                *self._labels,
                "</svg>\n",
            ]
        )

    def _claim(self, x: float, y: float, text: str, size: int, *, bold: bool = False) -> Box:
        box = Box(x, y - size * 0.8, width_of(text, size, bold=bold), size, text)
        for other in self._texts:
            if box.overlaps(other):
                raise ValueError(f"'{text}' covers '{other.text}'")

        if box.x < 0 or box.x + box.width > self.width:
            raise ValueError(f"'{text}' does not fit into the picture")

        self._texts.append(box)
        return box

    @staticmethod
    def _written(
        x: float, y: float, text: str, size: int, style: str, *, bold: bool = False
    ) -> str:
        out = []
        for part, is_code in parts_of(text):
            marked = f"`{part}`" if is_code else part
            width = width_of(marked, size, bold=bold)
            # A space at the edge of a part would be dropped, and the rest stretched
            shown = part.strip()
            lead = width_of(part[: len(part) - len(part.lstrip())], size, bold=bold)
            inner = width_of(f"`{shown}`" if is_code else shown, size, bold=bold)
            if shown:
                weight = ' font-weight="700"' if bold else ""
                kind = f"mono {style}" if is_code else style
                out.append(
                    f'<text x="{x + lead:.1f}" y="{y:g}" font-size="{size}"{weight} '
                    f'textLength="{inner:.1f}" lengthAdjust="spacingAndGlyphs" '
                    f'class="{kind}">{escape(shown, quote=False)}</text>'
                )

            x += width

        return "\n".join(out)


def _towards(corner: tuple[float, float], point: tuple[float, float]) -> tuple[float, float]:
    """Goes a little way from a corner to a point, where its curve begins or ends."""
    dx, dy = point[0] - corner[0], point[1] - corner[1]
    length = max(abs(dx), abs(dy), 1)
    step = min(8, length / 2) / length
    return corner[0] + dx * step, corner[1] + dy * step


def _styles() -> str:
    """Writes the colours, first for a light page and then for a dark one."""

    def rules(which: int) -> str:
        out = [f".{name}{{fill:{colours[which]}}}" for name, colours in SURFACES.items()]
        for name, colours in ACCENTS.items():
            out.append(
                f".fill-{name}{{fill:{colours[which]}}}.line-{name}{{stroke:{colours[which]}}}"
            )

        out.append(f".rule{{stroke:{SURFACES['rule'][which]}}}")
        return "".join(out)

    return (
        f"text{{font-family:{SANS}}}.mono{{font-family:{MONO}}}rect{{stroke-width:2}}"
        f".arrow{{fill:none!important;stroke-width:2.5}}{rules(0)}"
        f"@media(prefers-color-scheme:dark){{{rules(1)}}}"
    )
