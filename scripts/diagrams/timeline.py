"""Pictures of what happens when: a line for each task, and bars for what it does.

All panels use the same scale, so that their lengths can be compared.
"""

from drawing import Box, Drawing, width_of

_MARGIN = 20
_PAD = 16
_LANE = 40
_BAR = 28


def draw_timeline(spec: dict) -> Drawing:
    """Draws a picture with `panels`, each with `lanes` of `bars` from one time to another."""
    drawing = Drawing(spec.get("width", 880), spec["title"])
    lanes = [lane for panel in spec["panels"] for lane in panel["lanes"]]
    names = max(width_of(lane["label"], 14) for lane in lanes) + 2 * _PAD
    last = max(bar["to"] for lane in lanes for bar in lane["bars"])
    left = _MARGIN + names
    scale = (drawing.width - _MARGIN - _PAD - left) / last

    y = float(_MARGIN)
    for panel in spec["panels"]:
        height = 44 + len(panel["lanes"]) * _LANE + 36
        drawing.rect(Box(_MARGIN, y, drawing.width - 2 * _MARGIN, height), "group")
        accent = panel.get("accent", "slate")
        drawing.text(_MARGIN + _PAD, y + 27, panel["label"], 14, f"fill-{accent}", bold=True)
        top = y + 44
        for lane in panel["lanes"]:
            _draw_lane(drawing, lane, top, left, scale)
            top += _LANE

        drawing.rule(left, top + 4, last * scale)
        for tick in spec["ticks"]:
            text = f"{tick} {spec['unit']}"
            x = left + tick * scale
            drawing.rule(x, top + 4, 0, 5)
            shift = {0: 0, last: width_of(text, 12)}.get(tick, width_of(text, 12) / 2)
            drawing.text(x - shift, top + 22, text, 12)

        y += height + _PAD

    drawing.height = int(y - _PAD + _MARGIN)
    return drawing


def _draw_lane(drawing: Drawing, lane: dict, top: float, left: float, scale: float):
    """Draws the name of a task and its bars; a bar that only waits has a dashed border."""
    drawing.text(_MARGIN + _PAD, top + 19, lane["label"], 14)
    for bar in lane["bars"]:
        width = (bar["to"] - bar["from"]) * scale
        box = Box(left + bar["from"] * scale, top, width, _BAR)
        waits = bar.get("waits", False)
        drawing.rect(box, "group" if waits else "card", bar.get("accent", "slate"), dashed=waits)
        text = bar.get("label", "")
        room = width_of(text, 13) + 12
        # What does not fit into a short bar stands behind it
        x = box.x + 8 if room <= width else box.x + width + 8
        if text:
            drawing.text(x, top + 19, text, 13)
