# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
"""Classes that draw the figures of the D-Modem documentation as SVG.

Each class draws one type of figure. Figure, the base class, has the
canvas, the style and the drawing primitives. The subclasses add the
layout of their type:

- Timeline: signals on two or more lanes, against time.
- FieldRow: the fields of a frame or a bit sequence, in a row.
- Spectrum: tones and bands on a frequency axis.
- Constellation: the points of a QAM or PSK signal.
- BlockDiagram: boxes and the connections between them.

All figures use the same fonts, colours and line widths. Thus, the
figures of different pages look the same. The SVG has a white
background, so that it is legible in the dark mode of GitHub, and it
converts to PDF for the manual without changes.
"""
from xml.sax.saxutils import escape

# The style of all figures.
FONT = "DejaVu Sans, Helvetica, Arial, sans-serif"
MONO = "DejaVu Sans Mono, Menlo, Consolas, monospace"
SIZE = 13          # the size of usual text, in px
SMALL = 11         # the size of notes and axis labels, in px
INK = "#1d1d1f"    # lines and text
GREY = "#6e6e73"   # notes, axes and grid lines
PAPER = "#ffffff"  # the background
# The fills for the two modems, and for other items. The fills are
# light, so that black text on them is legible and they print well.
CALL = "#dbe8fb"
ANSWER = "#fde3cc"
NEUTRAL = "#ececec"
ACCENT = "#d8f0dc"
SILENCE = "none"
FILLS = {"call": CALL, "answer": ANSWER, "neutral": NEUTRAL,
         "accent": ACCENT, "silence": SILENCE}


def text_width(text, size=SIZE):
    """Return the approximate width of text in px.

    text: the string.
    size: the font size in px.

    The value is an estimate from the mean width of a sans-serif
    character. It is sufficient to put labels in boxes.
    """
    return len(text) * size * 0.62


class Figure:
    """A canvas that collects SVG elements and writes an SVG file.

    width, height: the size of the canvas in px.
    title: the accessible title of the figure (the SVG <title>).
    """

    def __init__(self, width, height, title):
        self.width = width
        self.height = height
        self.title = title
        self.items = []

    # The drawing primitives. Each adds one SVG element.

    def rect(self, x, y, w, h, fill=NEUTRAL, stroke=INK, dash=False, rx=0):
        """Add a rectangle. dash: draw the border with a dashed line."""
        d = ' stroke-dasharray="4 3"' if dash else ""
        self.items.append(
            f'<rect x="{x:g}" y="{y:g}" width="{w:g}" height="{h:g}" rx="{rx:g}" '
            f'fill="{fill}" stroke="{stroke}" stroke-width="1.2"{d}/>')

    def line(self, x1, y1, x2, y2, stroke=INK, width=1.2, dash=False, arrow=False):
        """Add a line. arrow: put an arrow head at (x2, y2)."""
        d = ' stroke-dasharray="4 3"' if dash else ""
        a = ' marker-end="url(#arrow)"' if arrow else ""
        self.items.append(
            f'<line x1="{x1:g}" y1="{y1:g}" x2="{x2:g}" y2="{y2:g}" '
            f'stroke="{stroke}" stroke-width="{width:g}"{d}{a}/>')

    def circle(self, x, y, r, fill=INK, stroke=INK):
        """Add a circle with its centre at (x, y)."""
        self.items.append(
            f'<circle cx="{x:g}" cy="{y:g}" r="{r:g}" fill="{fill}" '
            f'stroke="{stroke}" stroke-width="1.2"/>')

    def path(self, d, stroke=INK, fill="none", width=1.2):
        """Add an SVG path with the path data d."""
        self.items.append(
            f'<path d="{d}" stroke="{stroke}" fill="{fill}" stroke-width="{width:g}"/>')

    def text(self, x, y, s, size=SIZE, anchor="middle", color=INK,
             bold=False, mono=False, italic=False):
        """Add a line of text with its baseline at y.

        anchor: start, middle or end (the SVG text-anchor).
        """
        attrs = [f'x="{x:g}"', f'y="{y:g}"', f'font-size="{size}"',
                 f'text-anchor="{anchor}"', f'fill="{color}"',
                 f'font-family="{MONO if mono else FONT}"']
        if bold:
            attrs.append('font-weight="bold"')
        if italic:
            attrs.append('font-style="italic"')
        self.items.append(f'<text {" ".join(attrs)}>{escape(s)}</text>')

    def label_box(self, x, y, w, h, label, fill=NEUTRAL, sub=None, dash=False,
                  mono=False):
        """Add a box with a label in its centre, and an optional second line.

        The label size gets smaller if the label is wider than the box.
        """
        self.rect(x, y, w, h, fill=fill, dash=dash)
        size = SIZE
        while size > 8 and text_width(label, size) > w - 4:
            size -= 1
        if sub is None:
            self.text(x + w / 2, y + h / 2 + size * 0.35, label, size, mono=mono)
        else:
            small = SMALL
            while small > 7 and text_width(sub, small) > w - 4:
                small -= 1
            self.text(x + w / 2, y + h / 2 - 2, label, size, mono=mono)
            self.text(x + w / 2, y + h / 2 + SMALL + 1, sub, small, color=GREY)

    def svg(self):
        """Return the SVG document as a string."""
        head = (
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{self.width:g}" '
            f'height="{self.height:g}" viewBox="0 0 {self.width:g} {self.height:g}" '
            f'role="img">\n<title>{escape(self.title)}</title>\n'
            '<defs><marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" '
            'markerWidth="7" markerHeight="7" orient="auto-start-reverse">'
            f'<path d="M0,0 L10,5 L0,10 z" fill="{INK}"/></marker></defs>\n'
            f'<rect width="100%" height="100%" fill="{PAPER}"/>\n')
        return head + "\n".join(self.items) + "\n</svg>\n"

    def save(self, path):
        """Write the SVG document to path."""
        with open(path, "w", encoding="utf-8") as f:
            f.write(self.svg())


class Timeline(Figure):
    """Signals on parallel lanes, against time.

    lanes: a list of lane names, from top to bottom.
    segments: for each lane, a list of (label, length, kind). The
        segments follow each other from the left. length is in the units
        of the figure (not to scale unless the caller makes it so). kind
        is a key of FILLS; "silence" draws a thin line and no box.
    events: a list of (lane_from, x_from, lane_to, x_to, label) arrows in
        the same units. An event shows that a signal on one lane causes
        an action on a different lane. A label that starts with "<" goes
        on the left of the arrow; other labels go on the right.
    notes: lines of text under the time axis.
    """

    LANE_H = 34       # the height of a signal box
    LANE_GAP = 46     # the space between two lanes
    LEFT = 140        # the space for the lane names

    def __init__(self, title, lanes, segments, events=(), width=680,
                 notes=()):
        n = len(lanes)
        height = 24 + n * self.LANE_H + (n - 1) * self.LANE_GAP + 24 + 18 * len(notes)
        super().__init__(width, height, title)
        total = max(sum(s[1] for s in lane) for lane in segments)
        scale = (width - self.LEFT - 16) / total
        self.scale = scale
        for i, (name, lane) in enumerate(zip(lanes, segments)):
            y = self.lane_y(i)
            self.text(12, y + self.LANE_H / 2 + 4, name, anchor="start", bold=True)
            x = self.LEFT
            for label, length, kind in lane:
                w = length * scale
                if kind == "silence":
                    self.draw_silence(x, y, w, label)
                else:
                    self.label_box(x, y, w, self.LANE_H, label, fill=FILLS[kind])
                x += w
        for lane_a, xa, lane_b, xb, label in events:
            self.draw_event(lane_a, self.LEFT + xa * scale, lane_b,
                            self.LEFT + xb * scale, label)
        y = self.lane_y(n) - self.LANE_GAP + 22
        self.line(self.LEFT, y - 12, width - 16, y - 12, stroke=GREY, arrow=True)
        self.text(width - 16, y + 4, "time", SMALL, anchor="end", color=GREY)
        for k, note in enumerate(notes):
            self.text(12, y + 22 + 18 * k, note, SMALL, anchor="start", color=GREY)

    def lane_y(self, i):
        """Return the top of the signal boxes of lane i."""
        return 16 + i * (self.LANE_H + self.LANE_GAP)

    def draw_silence(self, x, y, w, label):
        """Draw a period with no signal: a line at the middle of the lane."""
        mid = y + self.LANE_H / 2
        self.line(x, mid, x + w, mid, stroke=GREY)
        if label:
            self.text(x + w / 2, mid - 6, label, SMALL, color=GREY)

    def draw_event(self, lane_a, xa, lane_b, xb, label):
        """Draw an arrow from the edge of lane_a to the edge of lane_b."""
        down = lane_b > lane_a
        ya = self.lane_y(lane_a) + (self.LANE_H if down else 0)
        yb = self.lane_y(lane_b) + (0 if down else self.LANE_H)
        self.line(xa, ya, xb, yb, stroke=GREY, dash=True, arrow=True)
        if label.startswith("<"):
            self.text((xa + xb) / 2 - 6, (ya + yb) / 2 + 4, label[1:], SMALL,
                      anchor="end", color=GREY)
        elif label:
            self.text((xa + xb) / 2 + 6, (ya + yb) / 2 + 4, label, SMALL,
                      anchor="start", color=GREY)


class FieldRow(Figure):
    """The fields of a frame or a bit sequence, from left to right.

    fields: a list of (label, units, sub, kind). units is the relative
        width of the field. sub is a second line (for example the size)
        or None. kind is a key of FILLS.
    caption_left, caption_right: optional notes at the two ends of the
        row, for example "first bit sent".
    repeat: draw a mark after the row to show that the row repeats.
    """

    ROW_H = 46

    def __init__(self, title, fields, width=680, caption_left=None,
                 caption_right=None, repeat=False, mono=False):
        super().__init__(width, self.ROW_H + 58, title)
        right = 60 if repeat else 16
        total = sum(f[1] for f in fields)
        scale = (width - 16 - right) / total
        x, y = 16, 20
        for label, units, sub, kind in fields:
            w = units * scale
            self.label_box(x, y, w, self.ROW_H, label, fill=FILLS[kind], sub=sub,
                           mono=mono)
            x += w
        if repeat:
            self.text(x + 22, y + self.ROW_H / 2 + 5, "…", 18)
        base = y + self.ROW_H + 26
        self.line(16, base - 10, width - right, base - 10, stroke=GREY, arrow=True)
        if caption_left:
            self.text(16, base + 6, caption_left, SMALL, anchor="start", color=GREY)
        if caption_right:
            self.text(width - right, base + 6, caption_right, SMALL, anchor="end",
                      color=GREY)


class Spectrum(Figure):
    """Tones and bands on a frequency axis.

    fmin, fmax: the limits of the axis in Hz.
    bands: a list of (f1, f2, label, kind): a shaded band. A "\n" in
        the label puts the rest of the label on a second line.
    tones: a list of (f, label, row): a vertical line at frequency f.
        row 0 puts the label near the axis, row 1 higher, and so on.
    ticks: the frequencies with a number on the axis.
    """

    def __init__(self, title, fmin, fmax, bands=(), tones=(), ticks=(), width=680,
                 height=200):
        super().__init__(width, height, title)
        self.fmin, self.fmax = fmin, fmax
        self.x0, self.x1 = 30, width - 30
        axis = height - 40
        top = 44
        for f1, f2, label, kind in bands:
            xa, xb = self.fx(f1), self.fx(f2)
            self.rect(xa, top, xb - xa, axis - top, fill=FILLS[kind], stroke="none")
            lines = label.split("\n")
            for k, part in enumerate(lines):
                self.text((xa + xb) / 2, top - 8 - 14 * (len(lines) - 1 - k), part,
                          SMALL, color=GREY)
        for f, label, row in tones:
            x = self.fx(f)
            h = 50 + 26 * row
            self.line(x, axis, x, axis - h, width=2)
            self.text(x, axis - h - 6, label, SMALL)
        self.line(self.x0, axis, self.x1, axis, arrow=True)
        for f in ticks:
            x = self.fx(f)
            self.line(x, axis, x, axis + 5, stroke=GREY)
            self.text(x, axis + 18, f"{f:g}", SMALL, color=GREY)
        self.text(self.x1, axis + 32, "frequency (Hz)", SMALL, anchor="end", color=GREY)

    def fx(self, f):
        """Return the x position of frequency f."""
        return self.x0 + (f - self.fmin) / (self.fmax - self.fmin) * (self.x1 - self.x0)


class Constellation(Figure):
    """The points of a QAM or PSK signal on the complex plane.

    points: a list of (re, im, label, kind). kind "accent" fills the
        point; other kinds draw an open point.
    extent: the largest coordinate on each axis.
    quadrants: optional labels of quadrants 1 to 4.
    notes: lines of text under the figure.
    """

    def __init__(self, title, points, extent, size=360, notes=(), quadrants=None):
        super().__init__(size, size + 18 * len(notes) + 8, title)
        c = size / 2
        self.c, self.unit = c, (size / 2 - 34) / extent
        self.line(16, c, size - 16, c, stroke=GREY, arrow=True)
        self.line(c, size - 16, c, 16, stroke=GREY, arrow=True)
        self.text(size - 16, c - 6, "I", SMALL, anchor="end", color=GREY)
        self.text(c + 6, 26, "Q", SMALL, anchor="start", color=GREY)
        for v in range(1, int(extent) + 1, 2):
            for s in (1, -1):
                self.text(self.px(s * v), c + 15, f"{s * v:g}", SMALL - 1, color=GREY)
        if quadrants:
            # the label of each quadrant goes in its centre
            q = (extent + 1) / 2
            for label, sx, sy in zip(quadrants, (1, -1, -1, 1), (1, 1, -1, -1)):
                self.text(self.px(sx * q), self.py(sy * q) + 4, label, SMALL,
                          color=GREY, italic=True)
        for re_, im, label, kind in points:
            x, y = self.px(re_), self.py(im)
            fill = INK if kind == "accent" else PAPER
            self.circle(x, y, 4.5, fill=fill)
            self.text(x, y - 9, label, SMALL, mono=True)
        for k, note in enumerate(notes):
            self.text(16, size + 10 + 18 * k, note, SMALL, anchor="start", color=GREY)

    def px(self, re_):
        """Return the x position of the real part re_."""
        return self.c + re_ * self.unit

    def py(self, im):
        """Return the y position of the imaginary part im."""
        return self.c - im * self.unit


class BlockDiagram(Figure):
    """Boxes and the connections between them.

    boxes: a dict of name -> (x, y, w, h, label, sub, kind).
    links: a list of (from, to, label, style). style is "solid" (an
        arrow head at the end), "dash" (the same with a dashed line),
        "both" (an arrow head at each end) or "plain" (no arrow head). The link goes from
        the side of one box to the facing side of the other box.
    """

    def __init__(self, title, width, height, boxes, links=(), notes=()):
        super().__init__(width, height + 18 * len(notes), title)
        self.boxes = boxes
        for a, b, label, style in links:
            self.draw_link(a, b, label, style)
        for x, y, w, h, label, sub, kind in boxes.values():
            self.label_box(x, y, w, h, label, fill=FILLS[kind], sub=sub,
                           dash=(kind == "silence"))
        for k, note in enumerate(notes):
            self.text(16, height + 6 + 18 * k, note, SMALL, anchor="start", color=GREY)

    def draw_link(self, a, b, label, style):
        """Draw a connection from box a to box b, with label above it."""
        ax, ay, aw, ah = self.boxes[a][:4]
        bx, by, bw, bh = self.boxes[b][:4]
        if bx >= ax + aw:            # b is to the right of a
            x1, y1, x2, y2 = ax + aw, ay + ah / 2, bx, by + bh / 2
        elif bx + bw <= ax:          # b is to the left of a
            x1, y1, x2, y2 = ax, ay + ah / 2, bx + bw, by + bh / 2
        elif by >= ay + ah:          # b is below a
            x1, y1, x2, y2 = ax + aw / 2, ay + ah, bx + bw / 2, by
        else:                        # b is above a
            x1, y1, x2, y2 = ax + aw / 2, ay, bx + bw / 2, by + bh
        self.line(x1, y1, x2, y2, dash=(style == "dash"), arrow=(style != "plain"))
        if style == "both":
            self.line(x2, y2, x1, y1, arrow=True)
        if label:
            self.text((x1 + x2) / 2, min(y1, y2) - 7, label, SMALL, color=GREY)
