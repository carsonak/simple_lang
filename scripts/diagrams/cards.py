"""Pictures of things that lead to each other: cards in groups, with arrows between them.

The groups stand side by side, each with rows of cards. An arrow goes from one side of a card to
one side of another, straight or with corners.
"""

from dataclasses import dataclass, field

from drawing import Box, Drawing, width_of

_MARGIN = 20
_GROUP_GAP = 24
_CARD_GAP = 16
_ROW_GAP = 52
_PAD = 16
_HEADER = 40
_LINE = 21


@dataclass
class Card:
    """A thing with a name, and what there is to say about it."""

    name: str
    title: str
    lines: list[str]
    accent: str
    badge: str
    faded: bool
    box: Box = field(default=Box(0, 0, 0, 0))

    @classmethod
    def read(cls, spec: dict) -> "Card":
        """Takes a card from a specification."""
        return cls(
            name=spec["id"],
            title=spec["title"],
            lines=spec.get("lines", []),
            accent=spec.get("accent", "slate"),
            badge=spec.get("badge", ""),
            faded=spec.get("faded", False),
        )

    @property
    def least_width(self) -> float:
        """The room that its texts need."""
        header = width_of(self.title, 15, bold=True)
        if self.badge:
            header += width_of(self.badge, 11, bold=True) + 28

        return 2 * _PAD + max([header, *(width_of(line, 14) for line in self.lines)])

    @property
    def least_height(self) -> float:
        """The height with all of its lines."""
        return _HEADER + (len(self.lines) * _LINE + 12 if self.lines else 0)

    def draw(self, drawing: Drawing):
        """Draws it where its box is."""
        box = self.box
        drawing.rect(box, "card", self.accent, dashed=self.faded)
        drawing.text(box.x + _PAD, box.y + 26, self.title, 15, "strong", bold=True)
        if self.badge:
            width = width_of(self.badge, 11, bold=True)
            x = box.x + box.width - _PAD - width
            drawing.text(x, box.y + 25, self.badge, 11, f"fill-{self.accent}", bold=True)

        if self.lines:
            drawing.rule(box.x, box.y + _HEADER, box.width)

        for index, line in enumerate(self.lines):
            drawing.text(box.x + _PAD, box.y + _HEADER + 22 + index * _LINE, line, 14)

    def side(self, name: str, shift: float) -> tuple[float, float]:
        """Gives the middle of one of its sides, moved along the side by `shift`."""
        box = self.box
        middle = (box.x + box.width / 2 + shift, box.y + box.height / 2 + shift)
        return {
            "top": (middle[0], box.y),
            "bottom": (middle[0], box.y + box.height),
            "left": (box.x, middle[1]),
            "right": (box.x + box.width, middle[1]),
        }[name]


def draw_cards(spec: dict) -> Drawing:
    """Draws a picture with `groups` and `edges`."""
    groups = [[[Card.read(card) for card in row] for row in g["rows"]] for g in spec["groups"]]
    widths = [
        2 * _PAD
        + max(
            width_of(group["label"], 14, bold=True),
            # The cards of a row share its room equally
            *(
                len(row) * max(c.least_width for c in row) + (len(row) - 1) * _CARD_GAP
                for row in rows
            ),
        )
        for group, rows in zip(spec["groups"], groups, strict=True)
    ]
    needed = sum(widths) + (len(groups) - 1) * _GROUP_GAP + 2 * _MARGIN
    width = max(spec.get("width", 880), int(needed + 1))
    spare = (width - needed) / len(groups)
    drawing = Drawing(width, spec["title"])

    cards: dict[str, Card] = {}
    x, bottom = float(_MARGIN), 0.0
    placed = []
    for group, rows, least in zip(spec["groups"], groups, widths, strict=True):
        y = float(_MARGIN + 44)
        for row in rows:
            each = (least + spare - 2 * _PAD - (len(row) - 1) * _CARD_GAP) / len(row)
            height = max(card.least_height for card in row)
            for index, card in enumerate(row):
                card.box = Box(x + _PAD + index * (each + _CARD_GAP), y, each, height)
                cards[card.name] = card

            y += height + _ROW_GAP

        bottom = max(bottom, y - _ROW_GAP + _PAD)
        placed.append((group, x, least + spare))
        x += least + spare + _GROUP_GAP

    for group, left, group_width in placed:
        accent = group.get("accent", "slate")
        drawing.rect(Box(left, _MARGIN, group_width, bottom - _MARGIN), "group")
        drawing.text(left + _PAD, _MARGIN + 27, group["label"], 14, f"fill-{accent}", bold=True)

    for card in cards.values():
        card.draw(drawing)

    for edge in spec.get("edges", []):
        _draw_edge(drawing, cards, edge)

    drawing.height = int(bottom + _MARGIN)
    return drawing


def _end_of(cards: dict[str, Card], text: str) -> tuple[Card, str, float]:
    """Reads one end of an arrow: `card.side`, or `card.side+20` to move it along the side."""
    name, _, side = text.partition(".")
    shift = 0.0
    for sign in "+-":
        if sign in side:
            side, _, number = side.partition(sign)
            shift = float(sign + number)

    return cards[name], side, shift


def _draw_edge(drawing: Drawing, cards: dict[str, Card], edge: dict):
    """Draws an arrow that leaves and enters its cards at a right angle."""
    source, start_side, start_shift = _end_of(cards, edge["from"])
    target, end_side, end_shift = _end_of(cards, edge["to"])
    start, end = source.side(start_side, start_shift), target.side(end_side, end_shift)
    starts_upright = start_side in ("top", "bottom")
    ends_upright = end_side in ("top", "bottom")
    # Straight down or up wherever the other card is wide enough
    if starts_upright and ends_upright and not end_shift:
        box = target.box
        if box.x + _PAD <= start[0] <= box.x + box.width - _PAD:
            end = (start[0], end[1])

    middle = ((start[0] + end[0]) / 2, (start[1] + end[1]) / 2)
    if starts_upright and ends_upright:
        points = [start, (start[0], middle[1]), (end[0], middle[1]), end]
    elif not starts_upright and not ends_upright:
        points = [start, (middle[0], start[1]), (middle[0], end[1]), end]
    else:
        corner = (start[0], end[1]) if starts_upright else (end[0], start[1])
        points = [start, corner, end]

    if start[0] == end[0] or start[1] == end[1]:
        points = [start, end]

    accent = edge.get("accent", "slate")
    drawing.arrow(points, accent, dashed=edge.get("dashed", False))
    if "label" in edge:
        drawing.label(*middle, edge["label"], accent)
