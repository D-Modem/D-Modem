# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
"""The figures of the pages in docs/standards.

Each function returns one figure. FIGURES maps the file name of each
figure (in docs/standards/fig) to its function. The figures are our own
drawings. They show the facts that the pages give in their text. They
are not copies of the figures in the Recommendations.
"""
from diagrams import (BlockDiagram, Constellation, FieldRow, Spectrum,
                      Timeline, GREY, SMALL)

CALL_MODEM, ANSWER_MODEM = "Call modem", "Answer modem"


def v8_exchange():
    """V.8 § 8: the sequence of signals at the start of a call."""
    return Timeline(
        "The V.8 exchange: ANSam, CM, JM and CJ",
        [CALL_MODEM, ANSWER_MODEM],
        [[("1 s", 2, "silence"), ("CI  CI  …", 3, "call"),
          ("Te", 1.5, "silence"), ("CM  CM  CM  …", 4, "call"),
          ("CJ", 1, "call"), ("75 ms", 1, "silence"), ("sigC", 2, "call")],
         [("≥ 0.2 s", 3, "silence"), ("ANSam", 6, "answer"),
          ("JM  JM  …", 2.5, "answer"), ("75 ms", 1, "silence"),
          ("sigA", 2, "answer")]],
        events=[(1, 3.6, 0, 4.8, "ANSam"), (0, 8.5, 1, 9.0, "<2 × CM"),
                (1, 10.0, 0, 10.5, "<2 × JM"), (0, 11.0, 1, 11.5, "CJ")],
        notes=["Not to scale. Te is at least 0.5 s, or at least 1 s if the "
               "network echo cancellers must be disabled."])


def v8_sequence():
    """V.8 § 7: the format of CI, CM and JM."""
    return FieldRow(
        "The format of a CI, CM or JM sequence",
        [("Ten ONE bits", 10, "1111111111", "neutral"),
         ("Synchronization", 10, "0000001111 (CM, JM)", "accent"),
         ("0", 1.6, None, "neutral"), ("Octet 1", 8, "8 bits", "call"),
         ("1", 1.6, None, "neutral"), ("0", 1.6, None, "neutral"),
         ("Octet 2", 8, "8 bits", "call"), ("1", 1.6, None, "neutral")],
        caption_left="first bit sent", caption_right="300 bit/s on V.21",
        repeat=True)


def v21_channels():
    """V.21 § 2: the frequencies of the two channels."""
    return Spectrum(
        "The two V.21 channels in the telephone band",
        300, 3400,
        bands=[(980, 1180, "Channel 1\ncall modem", "call"),
               (1650, 1850, "Channel 2\nanswer modem", "answer")],
        tones=[(980, "ONE 980", 0), (1180, "ZERO 1180", 1),
               (1650, "ONE 1650", 0), (1850, "ZERO 1850", 1)],
        ticks=[300, 1000, 1500, 2000, 2500, 3000, 3400])


def v22bis_constellation():
    """V.22 bis § 2.5.2: the 16-point constellation.

    The point of each quadrant comes from the last two bits of the
    quadbit. The points of quadrant 1 turn by 90° for each next quadrant.
    The values agree with v22_points in dsp/dp_v22.cpp.
    """
    first = {"00": (1, 1), "01": (3, 1), "10": (1, 3), "11": (3, 3)}
    points = []
    for quad in range(4):
        for bits, (re_, im) in first.items():
            for _ in range(quad):            # turn 90° counter-clockwise
                re_, im = -im, re_
            points.append((re_, im, bits, "accent" if bits == "01" else "open"))
    return Constellation(
        "The V.22 bis constellation", points, 3,
        quadrants=["Quadrant 1", "Quadrant 2", "Quadrant 3", "Quadrant 4"],
        notes=["The label is the last two bits of the quadbit.",
               "Filled points: the four points of 1200 bit/s (V.22)."])


def v25_answer():
    """V.25 § 3, 4: the calling tone and the answer tone."""
    t = Timeline(
        "The V.25 calling tone and answer tone",
        [CALL_MODEM, ANSWER_MODEM],
        [[("1300 Hz", 1.3, "call"), ("1.5–2.0 s", 2.2, "silence"),
          ("1300 Hz", 1.3, "call"), ("", 5.2, "silence"),
          ("Modulation", 2, "call")],
         [("1.8–2.5 s", 3, "silence"),
          ("Answer tone, 2100 Hz, 3.3 s ± 0.7 s", 6, "answer"),
          ("75 ms", 1, "silence"), ("Modulation", 2, "answer")]],
        events=[(1, 3.4, 0, 4.5, "100–600 ms")],
        notes=["Not to scale. The calling tone is ON for 0.5 s to 0.7 s. "
               "The tick marks show the optional phase reversals,",
               "each 425 ms to 475 ms, that disable the network echo "
               "cancellers."])
    # the phase reversals in the answer tone
    y = t.lane_y(1)
    for k in range(1, 12):
        x = t.LEFT + (3 + k * 0.5) * t.scale
        t.line(x, y, x, y + 7, stroke=GREY)
    return t


def v34_startup():
    """V.34 § 11: the four phases of the start-up."""
    w, h, y = 150, 74, 30
    xs = [16, 182, 348, 514]
    boxes = {
        "p1": (xs[0], y, w, h, "Phase 1", "V.8: ANSam, CM, JM", "neutral"),
        "p2": (xs[1], y, w, h, "Phase 2", "Line probe, delay", "call"),
        "p3": (xs[2], y, w, h, "Phase 3", "S, PP, TRN", "answer"),
        "p4": (xs[3], y, w, h, "Phase 4", "TRN, MP, E", "accent"),
    }
    d = BlockDiagram(
        "The four phases of the V.34 start-up", 680, 190, boxes,
        links=[("p1", "p2", "", "solid"), ("p2", "p3", "", "solid"),
               ("p3", "p4", "", "solid")])
    detail = ["Select V.34", "INFO0, tones A/B,", "Train the", "Exchange MP:"]
    detail2 = ["", "L1/L2, INFO1", "equalizers", "the data rates"]
    for x, a, b in zip(xs, detail, detail2):
        d.text(x + w / 2, y + h + 22, a, SMALL, color=GREY)
        d.text(x + w / 2, y + h + 38, b, SMALL, color=GREY)
    d.text(680 - 16, y + h + 70, "Then data. A retrain starts again at phase 2.",
           SMALL, anchor="end", color=GREY)
    return d


def v42_frame():
    """V.42 § 8.1: the fields of a LAPM frame."""
    return FieldRow(
        "The fields of a V.42 (LAPM) frame",
        [("Flag", 11, "01111110", "neutral"), ("Address", 10, "8 bits", "call"),
         ("Control", 16, "8 or 16 bits", "call"),
         ("Information", 30, "up to N401 octets", "answer"),
         ("FCS", 16, "16 or 32 bits", "accent"), ("Flag", 11, "01111110", "neutral")],
        caption_left="first bit sent",
        caption_right="zero bits inserted between the flags")


def v90_network():
    """V.90: the two modems and the network between them."""
    y, h = 40, 60
    boxes = {
        "dig": (16, y, 150, h, "Digital modem", "digital access", "call"),
        "net": (206, y, 150, h, "Digital network", "G.711 PCM codes", "neutral"),
        "codec": (396, y, 112, h, "Codec", "in the exchange", "neutral"),
        "ana": (532, y, 132, h, "Analogue modem", "analogue line", "answer"),
    }
    d = BlockDiagram(
        "The V.90 connection: a digital modem and an analogue modem",
        680, 200, boxes,
        links=[("dig", "net", "", "plain"), ("net", "codec", "", "plain"),
               ("codec", "ana", "", "plain")])
    top = y + h + 30
    d.line(91, top, 598, top, arrow=True)
    d.text(344, top - 7, "Downstream: PCM, 28000 to 56000 bit/s", SMALL)
    d.line(598, top + 40, 91, top + 40, arrow=True)
    d.text(344, top + 33, "Upstream: V.34, 4800 to 33600 bit/s", SMALL)
    return d


FIGURES = {
    "v8-exchange.svg": v8_exchange,
    "v8-sequence.svg": v8_sequence,
    "v21-channels.svg": v21_channels,
    "v22bis-constellation.svg": v22bis_constellation,
    "v25-answer.svg": v25_answer,
    "v34-startup.svg": v34_startup,
    "v42-frame.svg": v42_frame,
    "v90-network.svg": v90_network,
}
