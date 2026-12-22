#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
"""Make the body of the D-Modem Technical Reference Manual.

The script reads the Markdown pages of docs/ in the order of PARTS. It
converts each page to LaTeX with pandoc, and writes the result to
<out>/body.tex. manual.tex includes body.tex.

Usage: build.py <docs directory> <output directory>
"""
import os
import re
import subprocess
import sys

# The manual: each part has a title, an introduction and its chapters.
# A chapter is a list of pages: the first page gives the title of the
# chapter, and each other page becomes a section of it.
PARTS = [
    ("Introduction",
     "An introduction to D-Modem, what standards it implements, and how "
     "the various pieces operate.",
     [["how-it-works.md"],
      ["features.md"],
      ["standards/README.md"]]),
    ("Call Progress and Start-Up",
     "Standards that start a call, covering the answer tones, modulation "
     "selection, and carrier control.",
     [["standards/v25.md", "standards/v25-details.md"],
      ["standards/v8.md", "standards/v8-details.md"],
      ["standards/v8bis.md", "standards/v8bis-details.md"],
      ["dsp/v8bis.md", "dsp/v8bis-details.md"],
      ["standards/v13.md", "standards/v13-details.md"]]),
    ("Modulations",
     "The ITU-T modulations for the telephone line, from 300 bit/s to "
     "56000 bit/s.",
     [["standards/v21.md", "standards/v21-details.md"],
      ["standards/v22.md", "standards/v22-details.md"],
      ["standards/v22bis.md", "standards/v22bis-details.md"],
      ["standards/v23.md", "standards/v23-details.md"],
      ["standards/v26bis.md", "standards/v26bis-details.md"],
      ["standards/v26ter.md", "standards/v26ter-details.md"],
      ["standards/v27ter.md", "standards/v27ter-details.md"],
      ["standards/v29.md", "standards/v29-details.md"],
      ["standards/v32.md", "standards/v32-details.md"],
      ["standards/v32bis.md", "standards/v32bis-details.md"],
      ["standards/v33.md", "standards/v33-details.md"],
      ["standards/v17.md", "standards/v17-details.md"],
      ["standards/v34.md", "standards/v34-details.md"],
      ["standards/v90.md", "standards/v90-details.md"],
      ["standards/v91.md", "standards/v91-details.md"],
      ["standards/v92.md", "standards/v92-details.md"],
      ["standards/v18.md", "standards/v18-details.md"],
      ["standards/v61.md", "standards/v61-details.md"]]),
    ("Data Pumps",
     "How D-Modem implements each modulation in its data pumps, and the "
     "vendor modulations that it also supports.",
     [["dsp/README.md", "dsp/dsp-details.md"],
      ["floating-point.md"],
      ["benchmark.md"],
      ["dsp/v26.md", "dsp/v26-details.md"],
      ["dsp/fastpos.md", "dsp/fastpos-details.md"],
      ["leased.md", "leased-details.md"],
      ["dsp/v34.md", "dsp/v34-details.md"],
      ["dsp/v90.md", "dsp/v90-details.md"],
      ["dsp/v90a.md", "dsp/v90a-details.md"],
      ["dsp/v91.md", "dsp/v91-details.md"],
      ["dsp/v92.md", "dsp/v92-details.md"],
      ["dsp/v61.md", "dsp/v61-details.md"],
      ["dsp/k56flex.md", "dsp/k56flex-details.md"],
      ["dsp/x2.md", "dsp/x2-details.md"],
      ["dsp/x2-symmetric.md", "dsp/x2-symmetric-details.md"],
      ["dsp/v32terbo.md", "dsp/v32terbo-details.md"],
      ["dsp/vfc.md", "dsp/vfc-details.md"],
      ["dsp/hst.md", "dsp/hst-details.md"],
      ["dsp/pep.md", "dsp/pep-details.md"],
      ["dsp/zyxel.md", "dsp/zyxel-details.md"],
      ["dsp/zyxel-adpcm.md"],
      ["dsp/vcvm.md", "dsp/vcvm-details.md"],
      ["vcvm-spec.md", "vcvm-spec-details.md"],
      ["dsp/vwb.md", "dsp/vwb-details.md"],
      ["dsp/varc.md"],
      ["varc-spec.md", "varc-spec-details.md"]]),
    ("Error Correction and Data Compression",
     "Link protocols that correct errors and compress data, and the "
     "D-Modem link layer.",
     [["standards/v42.md", "standards/v42-details.md"],
      ["standards/v42bis.md", "standards/v42bis-details.md"],
      ["standards/v44.md", "standards/v44-details.md"],
      ["link.md", "link-details.md"],
      ["zmodem-zstd.md"]]),
    ("Proprietary Protocols",
     "Vendor protocols: MNP, the Hayes V-series protocols, the x2 "
     "upgrade, ZyXEL security and encryption, and Unimodem diagnostics.",
     [["proprietary/README.md"],
      ["proprietary/mnp/README.md"],
      ["proprietary/mnp/mnp1.md"],
      ["proprietary/mnp/mnp2.md"],
      ["proprietary/mnp/mnp3.md"],
      ["proprietary/mnp/mnp4.md"],
      ["proprietary/mnp/mnp5.md"],
      ["proprietary/mnp/mnp6.md"],
      ["proprietary/mnp/mnp7.md"],
      ["proprietary/mnp/mnp9.md"],
      ["proprietary/mnp/mnp10.md"],
      ["proprietary/mnp/mnp10ec.md"],
      ["proprietary/mnp/firmware-findings.md"],
      ["proprietary/hayes.md", "proprietary/hayes-details.md"],
      ["proprietary/x2-upgrade.md", "proprietary/x2-upgrade-details.md"],
      ["proprietary/zyxel-security.md"],
      ["proprietary/zyxel-des.md"],
      ["proprietary/umud.md", "proprietary/umud-details.md"]]),
    ("Fax",
     "The fax procedure, page codings, fax commands, fax over IP, and "
     "the D-Modem fax implementation.",
     [["standards/t30.md", "standards/t30-details.md"],
      ["standards/t4.md", "standards/t4-details.md"],
      ["standards/t6.md", "standards/t6-details.md"],
      ["standards/t82.md", "standards/t82-details.md"],
      ["standards/t85.md", "standards/t85-details.md"],
      ["standards/t42.md", "standards/t42-details.md"],
      ["standards/t43.md", "standards/t43-details.md"],
      ["standards/t44.md", "standards/t44-details.md"],
      ["standards/t45.md", "standards/t45-details.md"],
      ["standards/t88.md", "standards/t88-details.md"],
      ["standards/t434.md", "standards/t434-details.md"],
      ["standards/t31.md", "standards/t31-details.md"],
      ["standards/t32.md", "standards/t32-details.md"],
      ["standards/t38.md", "standards/t38-details.md"],
      ["dsp/fax.md", "dsp/fax-details.md"],
      ["proprietary/zyxel-fax.md"]]),
    ("Voice and Multimedia",
     "Speech codecs, voice commands, and standards for voice and data "
     "on one call.",
     [["standards/g711.md", "standards/g711-details.md"],
      ["standards/g729.md", "standards/g729-details.md"],
      ["standards/v253.md", "standards/v253-details.md"],
      ["standards/v70.md", "standards/v70-details.md"],
      ["standards/v75.md", "standards/v75-details.md"],
      ["standards/v76.md", "standards/v76-details.md"],
      ["standards/h245.md", "standards/h245-details.md"],
      ["specs/v70.md", "specs/v70-details.md"]]),
    ("ISDN",
     "Standards for data calls on ISDN, the signalling on the D-channel, "
     "CAPI, and the D-Modem ISDN implementation.",
     [["standards/en300403.md", "standards/en300403-details.md"],
      ["standards/en300402.md", "standards/en300402-details.md"],
      ["standards/q850.md", "standards/q850-details.md"],
      ["standards/ets300838.md", "standards/ets300838-details.md"],
      ["standards/i460.md", "standards/i460-details.md"],
      ["standards/v110.md", "standards/v110-details.md"],
      ["standards/v120.md", "standards/v120-details.md"],
      ["standards/x75.md", "standards/x75-details.md"],
      ["isdn.md", "isdn-details.md"]]),
    ("Internet Protocol",
     "Standards for modem calls over IP networks, the IETF protocols for "
     "SIP and RTP, and the D-Modem SIP line.",
     [["standards/v150-1.md", "standards/v150-1-details.md"],
      ["standards/v152.md", "standards/v152-details.md"],
      ["standards/rfc3261.md", "standards/rfc3261-details.md"],
      ["standards/rfc3264.md", "standards/rfc3264-details.md"],
      ["standards/rfc3550.md", "standards/rfc3550-details.md"],
      ["standards/rfc4733.md", "standards/rfc4733-details.md"],
      ["standards/rfc4040.md", "standards/rfc4040-details.md"],
      ["standards/rfc2198.md", "standards/rfc2198-details.md"],
      ["standards/rfc3711.md", "standards/rfc3711-details.md"],
      ["specs/v150.md", "specs/v150-details.md"],
      ["dsp/sip-client.md", "dsp/sip-client-details.md"]]),
    ("The Interface to the Computer",
     "The circuits to the computer, AT commands, flow control, "
     "synchronous access mode, and the modem core that implements them.",
     [["standards/v24.md", "standards/v24-details.md"],
      ["standards/v250.md", "standards/v250-details.md"],
      ["standards/v251.md", "standards/v251-details.md"],
      ["standards/v80.md", "standards/v80-details.md"],
      ["standards/v14.md", "standards/v14-details.md"],
      ["standards/v43.md", "standards/v43-details.md"],
      ["core.md", "core-details.md"],
      ["ebcdic.md"]]),
    ("Tests and Management",
     "Test loops, test patterns, and management and diagnostic "
     "objects.",
     [["standards/v54.md", "standards/v54-details.md"],
      ["standards/v52.md", "standards/v52-details.md"],
      ["standards/v58.md", "standards/v58-details.md"],
      ["standards/v59.md", "standards/v59-details.md"]]),
    ("The Telephone Network",
     "The rules for terminals on the analogue telephone network in Europe "
     "and in other countries, the tones and signals of the network, and "
     "caller ID.",
     [["standards/tbr21.md", "standards/tbr21-details.md"],
      ["standards/es203021.md", "standards/es203021-details.md"],
      ["standards/ets300001.md", "standards/ets300001-details.md"],
      ["standards/ets300114.md", "standards/ets300114-details.md"],
      ["standards/es201970.md", "standards/es201970-details.md"],
      ["standards/es201187.md", "standards/es201187-details.md"],
      ["standards/es201235.md", "standards/es201235-details.md"],
      ["standards/e180.md", "standards/e180-details.md"],
      ["standards/q24.md", "standards/q24-details.md"],
      ["standards/g168.md", "standards/g168-details.md"],
      ["standards/v56bis.md", "standards/v56bis-details.md"],
      ["standards/k21.md", "standards/k21-details.md"],
      ["standards/en300659.md", "standards/en300659-details.md"],
      ["standards/es200778.md", "standards/es200778-details.md"],
      ["standards/es201912.md", "standards/es201912-details.md"],
      ["standards/part68.md", "standards/part68-details.md"],
      ["standards/cs03.md", "standards/cs03-details.md"],
      ["standards/s002.md", "standards/s002-details.md"],
      ["standards/ptc200.md", "standards/ptc200-details.md"],
      ["standards/japan.md", "standards/japan-details.md"]]),
]

REPO = "https://github.com/D-Modem/D-Modem/blob/main/"
ITU_URL = "https://www.itu.int/rec/"

def slug(path):
    """Return the label prefix of a page, from its path in docs/."""
    return "p-" + re.sub(r"[^a-z0-9]+", "-", path.lower().removesuffix(".md"))


def all_pages():
    """Return the set of the pages in the manual."""
    return {p for _, _, chs in PARTS for ch in chs for p in ch}


def gfm_id(text):
    """Return the GitHub anchor of a heading text."""
    t = re.sub(r"`|\*\*|\*|_", "", text).strip().lower()
    t = re.sub(r"[^\w\- ]", "", t)
    return t.replace(" ", "-")


# Text that is correct on a page in docs/ but not in the manual, by page:
# (old, new). The manual has chapters, not pages, and pdflatex cannot set
# the Japanese characters.
MANUAL_TEXT = {
    "standards/README.md": [
        ("This folder has a description of each", "This chapter lists each"),
        ("Each page tells what the\nstandard", "Each chapter tells what the\nstandard"),
        ("Each standard has two pages. The first page is a summary: what the standard\n"
         "does, the main steps and where D-Modem uses it. The second page,\n"
         "\"technical details\", gives",
         "The first sections of each chapter are a summary: what the standard\n"
         "does, the main steps and where D-Modem uses it. The section\n"
         "\"technical details\" gives"),
        ("has no pages yet.", "has no chapter yet."),
        ("Each page has a \"Related standards\" section. In that section",
         "Each chapter has a \"Related standards\" section. In that section"),
        ("our page for that standard", "our chapter for that standard"),
        ("If\nwe have no page for a standard", "If\nwe have no chapter for a standard"),
        ("They\nhave no pages yet.", "They\nhave no chapter yet."),
    ],
    "standards/japan.md": [
        ("(端末設備等規則)", "(Tanmatsu Setsubi-tō Kisoku)"),
    ],
    "proprietary/README.md": [
        ("This folder has the pages about protocols", "This part has the chapters about protocols"),
        ("| Page |", "| Chapter |"),
    ],
}


def manual_text(md, page):
    """Change the text of a page for the manual."""
    for old, new in MANUAL_TEXT.get(page, []):
        if old not in md:
            raise SystemExit(f"build.py: {page}: text not found: {old[:40]!r}")
        md = md.replace(old, new)
    md = md.replace("This page describes", "This chapter describes")
    md = md.replace("This page gives", "This section gives")
    return md


def rewrite_links(md, page, pages):
    """Change the relative links of a page.

    A link to a page in the manual becomes an internal link. A link to a
    different file becomes a link to the file on GitHub.
    """
    base = os.path.dirname(page)

    def sub(m):
        """Return the new text of one Markdown link."""
        text, target = m.group(1), m.group(2)
        if re.match(r"[a-z]+:", target) or target.startswith("#"):
            if target.startswith("#"):
                return f"[{text}](#{slug(page)}--{target[1:]})"
            return m.group(0)
        path, _, anchor = target.partition("#")
        full = os.path.normpath(os.path.join(base, path))
        if full in pages:
            ref = slug(full) + (f"--{anchor}" if anchor else "")
            return f"[{text}](#{ref})"
        repo_path = os.path.normpath(os.path.join("docs", full))
        return f"[{text}]({REPO}{repo_path}" + (f"#{anchor}" if anchor else "") + ")"
    return re.sub(r"\[((?:[^\[\]]|\[[^\]]*\])*)\]\(([^)\s]+)\)", sub, md)


# The words of a title that stay in lower case, if they are not the
# first or the last word: articles, conjunctions and short prepositions.
MINOR_WORDS = {"a", "an", "the", "and", "but", "or", "nor", "for", "so", "yet",
               "as", "at", "by", "in", "of", "on", "to", "via", "per",
               "vs", "from", "with", "into", "than", "over", "if"}

# Lower case words that are names (programs, libraries and lines) or
# parts of a name (V.8 bis, A-law): they stay in lower case.
LOWER_NAMES = {"dmodem", "dmodem-ari", "dmodem-capid", "dmodemd", "fwconsole",
               "libdmodem", "netsim", "spandsp", "zstd", "clang-cl",
               "clang-retro", "pico-serial", "bis", "ter", "law"}


def title_word(word, edge):
    """Return one word of a title in Title Case.

    A word with a capital letter, a digit or a symbol (a name, a command,
    a unit or a clause number) does not change. A word with a hyphen gets
    a capital letter in each part, but not in a minor word after the
    first part (Point-to-Point).
    """
    if word.strip("\"'(),:;.!?").lower() in LOWER_NAMES:
        return word
    if "-" in word.strip("-"):
        parts = word.split("-")
        return "-".join([title_word(parts[0], True)]
                        + [title_word(w, False) for w in parts[1:]])
    core = word.strip("\"'(),:;.!?")
    if (not core or not core.isascii() or not core.isalpha() or not core.islower()
            or core in LOWER_NAMES or (core in MINOR_WORDS and not edge)):
        return word
    return word.replace(core, core[0].upper() + core[1:], 1)


def title_case(title):
    """Return a heading in Title Case.

    Code in backquotes, links and the clause label after the en dash do
    not change. The first word, the last word and the word after a colon
    get a capital letter.
    """
    text, dash, label = title.partition(" – ")
    tokens = list(re.finditer(r"`[^`]*`|\[[^\]]*\]\([^)]*\)|[^\s`\[]+", text))
    out, pos, edge = [], 0, True
    for n, t in enumerate(tokens):
        w = t.group(0)
        out.append(text[pos:t.start()])
        if not w.startswith(("`", "[")):
            w = title_word(w, edge or n == len(tokens) - 1)
        out.append(w)
        pos = t.end()
        edge = w.endswith(":")
    return "".join(out) + text[pos:] + dash + label


def add_ids(md, page):
    """Give each heading an identifier: the page prefix and its anchor.

    The first heading also gets the identifier of the page. The text of
    the heading is in Title Case. A line in a code block is not a heading.
    """
    out, first, fence = [], True, False
    for line in md.split("\n"):
        if line.lstrip().startswith(("```", "~~~")):
            fence = not fence
        m = None if fence else re.match(r"^(#{1,6}) (.*)$", line)
        if m:
            hid = f"{slug(page)}--{gfm_id(m.group(2))}"
            line = f"{m.group(1)} {title_case(m.group(2))} {{#{hid}}}"
            if first:
                line += f"\n\n```{{=latex}}\n\\hypertarget{{{slug(page)}}}{{}}\\label{{{slug(page)}}}\n```\n"
                first = False
        out.append(line)
    return "\n".join(out)


def convert(md, shift):
    """Convert Markdown to LaTeX with pandoc."""
    r = subprocess.run(
        ["pandoc", "-f", "gfm+attributes+raw_attribute-gfm_auto_identifiers",
         "-t", "latex", "--wrap=preserve", "--no-highlight",
         "--top-level-division=chapter", f"--shift-heading-level-by={shift}"],
        input=md, capture_output=True, text=True, check=True)
    return r.stdout


def visible(cell):
    """Return the approximate printed length of a LaTeX table cell."""
    c = re.sub(r"\\href\{[^}]*\}", "", cell)
    c = re.sub(r"\\hyperlink\{[^}]*\}", "", c)
    c = re.sub(r"\\protect", "", c)
    c = re.sub(r"\\[a-zA-Z]+\*?", "", c)
    c = re.sub(r"[{}\\]", "", c)
    return len(c.strip())


def fit_table(m):
    """Give a table of l columns paragraph columns if it is too wide.

    Each column gets a width from the longest text in it, with a limit,
    so that the table fills the line and the text wraps. A column with
    a long mean text gets a width from that mean, with a higher limit.
    """
    spec, body = m.group(1), m.group(2)
    n = len(spec)
    rows = [r for r in re.split(r"\\\\\s*\n", body) if "&" in r or n == 1]
    lens = [0] * n
    sums = [0] * n
    for r in rows:
        r = re.sub(r".*\\endlastfoot\n", "", r, flags=re.S)
        r = r.replace("\\rowcolor{dmhead}", "")
        for i, cell in enumerate(re.split(r"(?<!\\)&", r)[:n]):
            lens[i] = max(lens[i], visible(cell))
            sums[i] += visible(cell)
    if sum(lens) + 2 * n <= 88:
        return m.group(0)
    # a column with much text in each row gets more width
    w = [max(min(x, 48), 6, min(t / max(len(rows), 1), 150))
         for x, t in zip(lens, sums)]
    cols = "".join(
        ">{\\raggedright\\arraybackslash}p{(\\linewidth - %d\\tabcolsep) * \\real{%.4f}}"
        % (2 * n, x / sum(w)) for x in w)
    return "\\begin{longtable}[]{@{}" + cols + "@{}}" + body + "\\end{longtable}"


def url_note(m):
    """Return a web link with its full URL in a footnote.

    A link to an ITU-T Recommendation gets no footnote: appendix A gives
    the full URL of each Recommendation. The URL in the footnote can
    break after / . - _ and #.
    """
    url, text = m.group(1), m.group(2)
    if url.startswith(ITU_URL):
        # appendix A gives the full URL of each Recommendation
        return m.group(0)
    shown = url.replace("_", "\\_")
    shown = re.sub(r"(\\#|\\_|/|\.|-)", lambda n: n.group(1) + "\\allowbreak{}", shown)
    return (f"\\href{{{url}}}{{{text}}}"
            f"\\footnote{{\\href{{{url}}}{{\\texttt{{{shown}}}}}}}")


def table_lines(table):
    """Return the approximate height of each row of a table, in lines.

    The first value is for the header row. A paragraph column wraps its
    text: its number of lines is the length of the text divided by the
    characters on a line of that width. A row has the height of its
    highest cell, plus the space between the rows.
    """
    widths = [float(x) for x in re.findall(r"\\real\{([0-9.]+)\}", table)]
    body = table.split("\\endlastfoot", 1)[-1]
    head = re.search(r"\\rowcolor\{dmhead\}(.*?)\\\\\n", table, flags=re.S)
    rows = ([head.group(1)] if head else []) + [
        r for r in re.split(r"\\\\\s*\n", body) if "&" in r]
    heights = []
    for r in rows:
        cells = re.split(r"(?<!\\)&", r)
        h = 1
        for i, cell in enumerate(cells):
            if i < len(widths):
                h = max(h, -(-visible(cell) // max(int(95 * widths[i]), 1)))
        heights.append(h + 0.4)
    return heights


def first_rows(heights):
    """Return the lines that the header and the first rows of a table need.

    The header and the first row always go together. More rows follow,
    up to three rows, while the total stays at 12 lines or less: a page
    break cannot occur in a row, and a very high row must not push the
    table to the next page when it fits on this page.
    """
    lines = sum(heights[:2])
    for h in heights[2:4]:
        if lines + h > 12:
            break
        lines += h
    return int(min(lines, 40))


def keep_table(m):
    """Return a heading and its table, with a need for space before them.

    A very short table (8 lines or fewer) starts on the same page as
    its heading: the table goes to the next page with the heading, not
    across the page break. A longer table can break across pages, so it
    needs only the space for its heading, its header and its first
    three rows. The one or two paragraphs between the heading and the
    table stay with them.
    """
    heights = table_lines(m.group(0).split("\\end{longtable}")[0])
    if sum(heights) <= 8:
        lines = int(sum(heights)) + 3
    else:
        lines = first_rows(heights) + 5
    if m.group(1):
        # the paragraphs between the heading and the table: about 95
        # characters on a line, and a space between the paragraphs
        text = m.group(1).strip()
        lines += 2 + text.count("\n\n") + len(re.sub(r"\s+", " ", text)) // 95
    # "%kept" tells keep_short_table that this table has its space
    kept = m.group(0).replace("\\begin{longtable}", "%kept\n\\begin{longtable}", 1)
    return f"\\Needspace{{{lines}\\baselineskip}}\n" + kept


def keep_short_table(m):
    """Return a table, with a need for space before it.

    A very short table (8 lines or fewer) does not break across pages.
    If there is not sufficient space for all of the table, the table
    starts on the next page. A longer table can break across pages,
    but its header and its first three rows stay together.
    """
    heights = table_lines(m.group(0))
    if sum(heights) <= 8:
        lines = int(sum(heights)) + 3
    else:
        lines = first_rows(heights) + 3
    return f"\\Needspace{{{lines}\\baselineskip}}\n" + m.group(0)


def style(tex):
    """Adjust the LaTeX of pandoc to the theme of the manual."""
    # tinted header rows in the tables
    tex = tex.replace("\\toprule\\noalign{}\n", "\\toprule\\noalign{}\n\\rowcolor{dmhead}")
    # wide tables of l columns: paragraph columns
    tex = re.sub(r"\\begin\{longtable\}\[\]\{@\{\}([lcr]+)@\{\}\}(.*?)\\end\{longtable\}",
                 fit_table, tex, flags=re.S)
    # code in the text: line breaks allowed after / . _ and ,
    tex = re.sub(r"\\texttt\{((?:[^{}]|\{[^{}]*\})*)\}", lambda m: "\\texttt{" + re.sub(
        r"(\\_|/|\.|,|\()", lambda n: n.group(1) + "\\allowbreak{}", m.group(1)) + "}", tex)
    # links to the web: the full URL in a footnote, for the printed page
    tex = re.sub(r"\\href\{([^{}]*)\}\{((?:[^{}]|\{(?:[^{}]|\{[^{}]*\})*\})*)\}",
                 url_note, tex)
    # a heading and the table after it: on the same page
    tex = re.sub(r"\\hypertarget\{[^}\n]*\}\{%\n\\(?:(?:sub)*section|paragraph)\{[^\n]*\n\n"
                 r"((?:(?:[^\n\\][^\n]*\n)+\n){1,2})?\\begin\{longtable\}.*?\\end\{longtable\}",
                 keep_table, tex, flags=re.S)
    # any other heading: on the same page as its first lines of text
    tex = re.sub(r"(?<!baselineskip\}\n)(\\hypertarget\{[^}\n]*\}\{%\n\\(?:sub)*section\{)",
                 lambda m: "\\Needspace{8\\baselineskip}\n" + m.group(1), tex)
    # a short table after text: not across a page break
    # (not a table after a heading: keep_table gave it its space)
    tex = re.sub(r"(?<!%kept\n)\\begin\{longtable\}.*?\\end\{longtable\}",
                 keep_short_table, tex, flags=re.S)
    # code blocks: listings, which break the long lines
    tex = tex.replace("\\begin{verbatim}", "\\begin{lstlisting}")
    tex = tex.replace("\\end{verbatim}", "\\end{lstlisting}")
    return tex


# A figure in a page: the image, an empty line, and the caption in
# italics. The caption starts with "Figure <n> – ". LaTeX gives the
# numbers in the manual, so the number of the page is not used.
FIGURE = re.compile(r"!\[[^\]]*\]\(([^)\s]+\.svg)\)\n\n\*Figure [0-9]+ – (.+?)\*\n")
FIGURE_WIDTH = 680      # the width in px of a figure as wide as the text


def figures(md, page, docs, out):
    """Replace each figure of a page with a LaTeX figure.

    md: the Markdown of the page.
    page: the path of the page, relative to docs.
    docs, out: the docs directory and the output directory.

    pdflatex cannot read SVG. Thus, rsvg-convert makes a PDF of each
    SVG in <out>/fig. The figure gets the width of the text times the
    width of the SVG divided by FIGURE_WIDTH. Thus, all figures have
    the same scale and the same size of text.
    """
    def sub(m):
        svg = os.path.normpath(os.path.join(docs, os.path.dirname(page), m.group(1)))
        pdf = os.path.join(out, "fig", os.path.basename(svg)[:-4] + ".pdf")
        os.makedirs(os.path.dirname(pdf), exist_ok=True)
        subprocess.run(["rsvg-convert", "-f", "pdf", "-o", pdf, svg], check=True)
        head = open(svg, encoding="utf-8").read(400)
        width = float(re.search(r'width="([0-9.]+)"', head).group(1))
        scale = min(1.0, width / FIGURE_WIDTH)
        caption = convert(m.group(2), 0).strip()
        return ("```{=latex}\n\\begin{figure}[htbp]\\centering\n"
                f"\\includegraphics[width={scale:.3f}\\linewidth]{{{pdf}}}\n"
                f"\\caption{{{caption}}}\n\\end{{figure}}\n```\n")
    return FIGURE.sub(sub, md)


def page_tex(page, docs, pages, shift, out):
    """Return the LaTeX of one page."""
    md = open(os.path.join(docs, page), encoding="utf-8").read()
    md = manual_text(md, page)
    md = figures(md, page, docs, out)
    md = rewrite_links(md, page, pages)
    md = add_ids(md, page)
    return style(convert(md, shift))


# The EIA and TIA standards of appendix A: the number, the title, the
# ITU-T Recommendation that took its place or has the same contents (and
# its page), and what D-Modem does with it.
EIA_STANDARDS = [
    ("EIA/TIA-232 (RS-232)",
     "Interface between DTE and DCE employing serial binary data interchange",
     "V.24, V.28", None,
     "The serial port of a hardware modem; DTR, DSR, RTS, CTS, DCD and RI of the modem"),
    ("EIA/TIA-578",
     "Asynchronous facsimile DCE control standard, service class 1",
     "T.31", "standards/t31.md", "Class 1 fax (`AT+FCLASS=1`)"),
    ("SP-2388",
     "The draft of EIA/TIA-592: service class 2",
     "T.32", "standards/t32.md", "Class 2 fax (`AT+FCLASS=2`)"),
    ("EIA/TIA-592",
     "Asynchronous facsimile DCE control standard, service class 2",
     "T.32", "standards/t32.md", "Class 2.0 fax (`AT+FCLASS=2.0`)"),
    ("EIA/TIA-602",
     "Serial asynchronous automatic dialing and control",
     "V.25 ter (now V.250)", "standards/v250.md", "The basic AT commands"),
    ("TIA IS-101",
     "Voice control interim standard for asynchronous DCE",
     "V.253", "standards/v253.md", "The voice commands (`AT+FCLASS=8`, `+VSM`, `+VTS`)"),
    ("TIA-617",
     "In-band DCE control and synchronous data modes for asynchronous DTE",
     "V.80", "standards/v80.md", "The synchronous access mode (`AT+ES=6,,8`)"),
    ("TIA-825-A",
     "A 45.45 and 50 bit/s asynchronous FSK modem for the PSTN (Baudot text telephone)",
     "V.18 (its 5-bit mode)", "standards/v18.md", "The 5-bit text telephone mode (`AT+MS=BAUDOT`)"),
]


# The ETSI standards of appendix A: the number, the edition, the title,
# the URL of the document on etsi.org, and what D-Modem does with it.
ETSI = "https://www.etsi.org/deliver/"
ETSI_STANDARDS = [
    ("ETS 300 001", "4th edition, 1997",
     "General technical requirements for equipment connected to an analogue "
     "subscriber interface in the PSTN",
     ETSI + "etsi_i_ets/300001_300099/300001/04_60/ets_300001e04p.pdf",
     "The limit of repeated call attempts (UMUD's CallAttemptsLimitExceeded)"),
    ("TBR 21", "1998",
     "Attachment requirements for pan-European approval for connection to "
     "the analogue PSTNs of terminal equipment (not voice telephony)",
     ETSI + "etsi_tbr/001_099/021/01_60/tbr_021e01p.pdf",
     "The TBR21 setting of the line interface (DAA) of the Si3054 and "
     "Si3056 modems"),
    ("ETS 300 114", "2nd edition, 1996",
     "Basic Category I and Category II specifications for modems "
     "standardized for use on the PSTN",
     ETSI + "etsi_i_ets/300100_300199/300114/02_60/ets_300114e02p.pdf",
     "The test lines of Annex C in the tests (work in progress)"),
    ("ES 203 021-1", "V2.1.1, 2005",
     "Harmonized basic attachment requirements for terminals for connection "
     "to analogue interfaces of the telephone networks; Part 1: General aspects",
     ETSI + "etsi_es/203000_203099/20302101/02.01.01_60/es_20302101v020101p.pdf",
     "The country `CTR21EUROPE` (the same software rules as TBR 21)"),
    ("ES 203 021-2", "V2.1.2, 2006",
     "Part 2: Basic transmission and protection of the network from harm",
     ETSI + "etsi_es/203000_203099/20302102/02.01.02_60/es_20302102v020102p.pdf",
     "The transmission levels and the line interface (DAA)"),
    ("ES 203 021-3", "V2.1.2, 2006",
     "Part 3: Basic interworking with the Public Telephone Networks",
     ETSI + "etsi_es/203000_203099/20302103/02.01.02_60/es_20302103v020102p.pdf",
     "Blind dialling, the time on hook and the limits for repeated call attempts"),
    ("ES 201 970", "V1.1.1, 2002",
     "Harmonized specification of physical and electrical characteristics at "
     "a 2-wire analogue presented Network Termination Point (NTP)",
     ETSI + "etsi_es/201900_201999/201970/01.01.01_60/es_201970v010101p.pdf",
     "The network tones and the hook flash of `CTR21EUROPE`"),
    ("ES 201 187", "V1.1.1, 1999",
     "2-wire analogue voice band interfaces; Loop Disconnect (LD) dialling "
     "specific requirements",
     ETSI + "etsi_es/201100_201199/201187/01.01.01_60/es_201187v010101p.pdf",
     "Pulse dialling (`ATDP`), with the timing of the country record"),
    ("ES 201 235-1", "V1.1.1, 2000",
     "Specification of Dual Tone Multi-Frequency (DTMF) Transmitters and "
     "Receivers; Part 1: General",
     ETSI + "etsi_es/201200_201299/20123501/01.01.01_60/es_20123501v010101p.pdf",
     "DTMF dialling and DTMF detection"),
    ("ES 201 235-2", "V1.2.1, 2002",
     "Part 2: Transmitters",
     ETSI + "etsi_es/201200_201299/20123502/01.02.01_60/es_20123502v010201p.pdf",
     "The DTMF transmitter (dialling and `+VTS`)"),
    ("ES 201 235-3", "V1.3.1",
     "Part 3: Receivers",
     ETSI + "etsi_es/201200_201299/20123503/01.03.01_60/es_20123503v010301p.pdf",
     "The rules for receivers in the network (D-Modem uses part 4)"),
    ("ES 201 235-4", "V1.3.1, 2006",
     "Part 4: Transmitters and receivers for use in terminal equipment for "
     "end-to-end signalling",
     ETSI + "etsi_es/201200_201299/20123504/01.03.01_60/es_20123504v010301p.pdf",
     "The DTMF receiver in voice mode, for Contact ID and for caller ID"),
    ("EN 300 659-1", "V1.3.1, 2001",
     "Subscriber line protocol over the local loop for display (and related) "
     "services; Part 1: On-hook data transmission",
     ETSI + "etsi_en/300600_300699/30065901/01.03.01_60/en_30065901v010301p.pdf",
     "Caller ID before the first ring, and DTMF caller ID (Annex B)"),
    ("EN 300 659-2", "V1.3.1, 2001",
     "Part 2: Off-hook data transmission",
     ETSI + "etsi_en/300600_300699/30065902/01.03.01_60/en_30065902v010301p.pdf",
     "Not implemented. D-Modem has the Type II caller ID of North America"),
    ("EN 300 659-3", "V1.3.1, 2001",
     "Part 3: Data link message and parameter codings",
     ETSI + "etsi_en/300600_300699/30065903/01.03.01_60/en_30065903v010301p.pdf",
     "The caller ID messages and their parameters"),
    ("ES 200 778-1", "V1.2.2, 2002",
     "Protocol over the local loop for display and related services; "
     "Terminal equipment requirements; Part 1: On-hook data transmission",
     ETSI + "etsi_es/200700_200799/20077801/01.02.02_60/es_20077801v010202p.pdf",
     "The caller ID receiver (no detection of the dual tone alerting signal on hook)"),
    ("ES 200 778-2", "V1.2.2, 2002",
     "Part 2: Off-hook data transmission",
     ETSI + "etsi_es/200700_200799/20077802/01.02.02_60/es_20077802v010202p.pdf",
     "Not implemented"),
    ("ES 200 778-3", "V1.1.2, 2002",
     "Part 3: Data link message and parameter codings",
     ETSI + "etsi_es/200700_200799/20077803/01.01.02_60/es_20077803v010102p.pdf",
     "The caller ID messages, at the terminal"),
    ("EN 300 403-1", "V1.3.2, 1999",
     "ISDN; DSS1 protocol; signalling network layer for circuit-mode basic "
     "call control (Q.931, modified)",
     ETSI + "etsi_en/300400_300499/30040301/01.03.02_60/en_30040301v010302p.pdf",
     "The user side of Euro-ISDN call control on a basic rate interface"),
    ("EN 300 402-1, -2", "",
     "Digital Subscriber Signalling System No. one (DSS1) protocol; Data "
     "link layer (LAPD, ITU-T Q.921 with the European changes)",
     "",
     "LAPD of the mISDN layer 2 of the Linux kernel"),
    ("ETS 300 838", "1998",
     "ISDN; Harmonized Programmable Communication Interface (HPCI) for ISDN "
     "(COMMON-ISDN-API 2.0)",
     ETSI + "etsi_i_ets/300800_300899/300838/01_60/ets_300838e01p.pdf",
     "The CAPI 2.0 messages of the CAPI interface"),
    ("ES 201 912", "V1.2.1, 2004",
     "Short Message Service (SMS) for PSTN/ISDN; short message communication "
     "between a fixed network terminal and a service centre",
     ETSI + "etsi_es/201900_201999/201912/01.02.01_60/es_201912v010201p.pdf",
     "Fixed-line SMS, protocol 1 (`AT+MS=SMS`)"),
    ("TS 123 040 (3GPP TS 23.040)", "V19.0.0, 2025",
     "Technical realization of the Short Message Service (SMS)",
     ETSI + "etsi_ts/123000_123099/123040/19.00.00_60/ts_123040v190000p.pdf",
     "The SMS-SUBMIT and SMS-DELIVER messages of fixed-line SMS"),
    ("TS 123 038 (3GPP TS 23.038)", "V19.0.0, 2025",
     "Alphabets and language-specific information",
     ETSI + "etsi_ts/123000_123099/123038/19.00.00_60/ts_123038v190000p.pdf",
     "The alphabets of fixed-line SMS"),
    ("TS 126 090 (3GPP TS 26.090)", "V19.0.0, 2025",
     "Adaptive Multi-Rate (AMR) speech codec; transcoding functions",
     ETSI + "etsi_ts/126000_126099/126090/19.00.00_60/ts_126090v190000p.pdf",
     "The simulated AMR codec of the V.cvm tests"),
    ("TS 126 190 (3GPP TS 26.190)", "V19.0.0, 2025",
     "Adaptive Multi-Rate - Wideband (AMR-WB) speech codec; transcoding "
     "functions",
     ETSI + "etsi_ts/126100_126199/126190/19.00.00_60/ts_126190v190000p.pdf",
     "The simulated AMR-WB codec of the V.cvm tests"),
    ("TS 126 445 (3GPP TS 26.445)", "V19.1.0, 2026",
     "Codec for Enhanced Voice Services (EVS); detailed algorithmic "
     "description",
     ETSI + "etsi_ts/126400_126499/126445/19.01.00_60/ts_126445v190100p.pdf",
     "The EVS codec of the V.cvm proposal (not in the tests yet)"),
]

# The IETF RFCs of appendix A: the number, the date, the title and the
# page of the manual. The URL is on www.rfc-editor.org.
RFC_URL = "https://www.rfc-editor.org/rfc/rfc"
IETF_RFCS = [
    ("2198", "September 1997", "RTP Payload for Redundant Audio Data", "standards/rfc2198.md"),
    ("3261", "June 2002", "SIP: Session Initiation Protocol", "standards/rfc3261.md"),
    ("3263", "June 2002", "Session Initiation Protocol (SIP): Locating SIP Servers",
     "standards/rfc3261.md"),
    ("3264", "June 2002", "An Offer/Answer Model with the Session Description "
     "Protocol (SDP)", "standards/rfc3264.md"),
    ("3323", "November 2002", "A Privacy Mechanism for the Session Initiation "
     "Protocol (SIP)", "standards/rfc3261.md"),
    ("3550", "July 2003", "RTP: A Transport Protocol for Real-Time Applications",
     "standards/rfc3550.md"),
    ("3551", "July 2003", "RTP Profile for Audio and Video Conferences with "
     "Minimal Control", "standards/rfc3550.md"),
    ("3711", "March 2004", "The Secure Real-time Transport Protocol (SRTP)",
     "standards/rfc3711.md"),
    ("4040", "April 2005", "RTP Payload Format for a 64 kbit/s Transparent Call",
     "standards/rfc4040.md"),
    ("4568", "July 2006", "Session Description Protocol (SDP) Security "
     "Descriptions for Media Streams", "standards/rfc3711.md"),
    ("4733", "December 2006", "RTP Payload for DTMF Digits, Telephony Tones, "
     "and Telephony Signals", "standards/rfc4733.md"),
    ("4734", "December 2006", "Definition of Events for Modem, Fax, and Text "
     "Telephony Signals", "standards/rfc4733.md"),
    ("5109", "December 2007", "RTP Payload Format for Generic Forward Error "
     "Correction", "standards/rfc2198.md"),
    ("8866", "January 2021", "SDP: Session Description Protocol",
     "standards/rfc3264.md"),
]

# The national rules of appendix A: the name, the body, the title, the URL
# and the page of the manual.
NATIONAL_RULES = [
    ("47 CFR Part 68", "FCC, USA",
     "Connection of terminal equipment to the telephone network",
     "https://www.ecfr.gov/current/title-47/chapter-I/subchapter-B/part-68",
     "standards/part68.md"),
    ("TIA-968", "TIA, USA",
     "The technical criteria of Part 68 since 2001 (TIA sells it)", "",
     "standards/part68.md"),
    ("CS-03", "ISED, Canada",
     "Compliance Specification for Terminal Equipment, Terminal Systems, "
     "Network Protection Devices, Connection Arrangements and Hearing Aids "
     "Compatibility",
     "https://ised-isde.canada.ca/site/spectrum-management-telecommunications/"
     "en/devices-and-equipment/standards", "standards/cs03.md"),
    ("AS/CA S002:2010", "Communications Alliance, Australia",
     "Analogue interworking and non-interference requirements for Customer "
     "Equipment for connection to the Public Switched Telephone Network",
     "https://www.commsalliance.com.au/wp-content/uploads/2025/06/S002_2010.pdf",
     "standards/s002.md"),
    ("PTC 200", "Spark, New Zealand",
     "Requirements for connection of customer equipment to analogue lines", "",
     "standards/ptc200.md"),
    ("Terminal facilities ordinance", "MIC, Japan",
     "Ordinance concerning terminal facilities (in Japanese)",
     "https://www.soumu.go.jp/main_content/000245247.pdf", "standards/japan.md"),
]


def doc_table(head, rows):
    """Return a LaTeX table of standards with their documents and chapters.

    Each row of rows has the number, a second value (the date or the
    body), the title, the URL (or "") and the page of the manual.
    """
    out = ["\\begin{longtable}[]{@{}"
           ">{\\raggedright\\arraybackslash}p{2.6cm}"
           ">{\\raggedright\\arraybackslash}p{\\dimexpr\\linewidth-8.2cm-6\\tabcolsep\\relax}"
           ">{\\raggedright\\arraybackslash}p{2.8cm}"
           ">{\\raggedright\\arraybackslash}p{2.8cm}@{}}",
           "\\toprule\\noalign{}", head + " \\\\",
           "\\midrule\\noalign{}", "\\endhead",
           "\\bottomrule\\noalign{}", "\\endlastfoot"]
    for number, second, title, url, page in rows:
        doc = f"\\newline{{\\footnotesize\\url{{{url}}}}}" if url else ""
        out.append(f"{cell_tex(number)} & {cell_tex(title)}{doc} & "
                   f"{cell_tex(second)} & \\hyperlink{{{slug(page)}}}"
                   f"{{{cell_tex(chapter_name(page))}}} \\\\")
    out.append("\\end{longtable}")
    return "\n".join(out)


def chapter_name(page):
    """Return the short name of a chapter: its title before the colon."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", page)
    with open(path, encoding="utf-8") as f:
        title = f.readline().lstrip("# ").strip()
    return title.split(":")[0]



def etsi_table():
    """Return the LaTeX table of the ETSI standards.

    Each row has the number, the title with the full URL of the document
    under it, the edition and what D-Modem does with the standard.
    """
    out = ["\\begin{longtable}[]{@{}"
           ">{\\raggedright\\arraybackslash}p{2.3cm}"
           ">{\\raggedright\\arraybackslash}p{\\dimexpr\\linewidth-9.2cm-6\\tabcolsep\\relax}"
           ">{\\raggedright\\arraybackslash}p{2.4cm}"
           ">{\\raggedright\\arraybackslash}p{4.5cm}@{}}",
           "\\toprule\\noalign{}",
           "Standard & Title and document & Edition & In D-Modem \\\\",
           "\\midrule\\noalign{}", "\\endhead",
           "\\bottomrule\\noalign{}", "\\endlastfoot"]
    for number, edition, title, url, use in ETSI_STANDARDS:
        doc = f"\\newline{{\\footnotesize\\url{{{url}}}}}" if url else ""
        out.append(f"{cell_tex(number)} & {cell_tex(title)}{doc} "
                   f"& {cell_tex(edition)} & {cell_tex(use)} \\\\")
    out.append("\\end{longtable}")
    return "\n".join(out)


def rec_rows(text, columns):
    """Return the rows of the first Markdown table that has these columns.

    Each row is a list of its cells.
    """
    lines = text.split("\n")
    for i, line in enumerate(lines):
        if line.startswith("| " + columns):
            rows = []
            for row in lines[i + 2:]:
                if not row.startswith("|"):
                    break
                rows.append([c.strip() for c in row.strip("|").split(" | ")])
            return rows
    raise SystemExit(f"build.py: no table with the columns {columns!r}")


def rec_page(name, docs):
    """Return the page of the manual for a Recommendation, or None."""
    fn = name.lower().replace(" ", "").replace(".", "", 1).replace(".", "-") + ".md"
    for d in ("standards", "specs"):
        if os.path.exists(os.path.join(docs, d, fn)):
            return f"{d}/{fn}"
    return None


def rec_edition(page, docs, name=""):
    """Return the edition that a page describes, for example "10/1996".

    A page can describe two Recommendations. Then the edition after the
    name of the Recommendation is the edition of that Recommendation.
    """
    if not page:
        return ""
    text = open(os.path.join(docs, page), encoding="utf-8").read()
    if name:
        m = re.search(re.escape(name).replace("\\ ", "\\s") + r"\s+\(([0-9]{1,2}/[0-9]{2,4})\)",
                      text)
        if m:
            return m.group(1)
    m = re.search(r"ITU-T\s+Recommendations?\s+[A-Z]\.[0-9.]+(?:\s(?:bis|ter))?"
                  r"\s+\(([0-9]{1,2}/[0-9]{2,4})\)", text)
    return m.group(1) if m else ""


def rec_body(edition):
    """Return the body that published an edition: CCITT before 1993."""
    if not edition:
        return ""
    year = int(edition.split("/")[1])
    year += 1900 if year >= 50 and year < 100 else 2000 if year < 50 else 0
    return "CCITT" if year < 1993 else "ITU-T"


def cell_tex(md):
    """Return the LaTeX of the Markdown text of one table cell."""
    return convert(md, 0).strip()


def network_rows(std):
    """Return the rows of the ITU-T Recommendations of the later README tables.

    docs/specs/README.md does not list these Recommendations (the network,
    the DTE interface and ISDN). Each row has the name with its ITU-T URL,
    the subject, an empty cell and the page.
    """
    rows = []
    for section in ("ITU-T: the network and the DTE interface", "ISDN"):
        part = std.split("## " + section + "\n", 1)[1].split("\n## ", 1)[0]
        for line in part.split("\n"):
            m = re.match(r"\| \[([^\]]*)\]\(([^)]*)\)[^|]*\| ([^|]*) \|", line)
            if not m:
                continue
            for name in m.group(1).split(" and "):
                if re.match(r"[A-Z]\.[0-9]", name):
                    url = ITU_URL + "T-REC-" + name.replace(" ", "")
                    rows.append([f"[{name}]({url})", m.group(3), "",
                                 "standards/" + m.group(2)])
    return rows


def rec_table(specs, docs, std=""):
    """Return the LaTeX table of the Recommendations that D-Modem implements.

    Each row has the number, the subject with the full URL of the original
    document under it, the edition and the chapter.
    """
    rows = [r + [None] for r in rec_rows(specs, "Recommendation | Subject | In D-Modem")]
    rows += network_rows(std)
    rows = sorted(rows, key=lambda r: rec_key(re.sub(r"\[([^\]]*)\].*", r"\1", r[0])))
    out = ["\\begin{longtable}[]{@{}"
           ">{\\raggedright\\arraybackslash}p{1.5cm}"
           ">{\\raggedright\\arraybackslash}p{\\dimexpr\\linewidth-5.5cm-6\\tabcolsep\\relax}"
           ">{\\raggedright\\arraybackslash}p{2.4cm}"
           ">{\\raggedright\\arraybackslash}p{1.6cm}@{}}",
           "\\toprule\\noalign{}",
           "Number & Subject and original document & Edition & Chapter \\\\",
           "\\midrule\\noalign{}", "\\endhead",
           "\\bottomrule\\noalign{}", "\\endlastfoot"]
    for cells in rows:
        m = re.match(r"\[([^\]]*)\]\(([^)]*)\)", cells[0])
        name, url = m.group(1), m.group(2)
        page = cells[-1] or rec_page(name, docs)
        ed = rec_edition(page, docs, name)
        edition = f"\\mbox{{{rec_body(ed)} {ed}}}" if ed else ""
        chap = f"\\hyperlink{{{slug(page)}}}{{{name}}}" if page else ""
        out.append(f"{name} & {cell_tex(cells[1])}\\newline"
                   f"{{\\footnotesize\\url{{{url}}}}} & {edition} & {chap} \\\\")
    out.append("\\end{longtable}")
    return "\n".join(out)


# Recommendations that the chapters link to, but that the "Related
# standards" table of docs/standards/README.md does not list
RELATED_EXTRA = [
    ["[V.25 ter](https://www.itu.int/rec/T-REC-V.25ter)",
     "AT commands (now V.250)", "V.25"],
    ["[T.140](https://www.itu.int/rec/T-REC-T.140)",
     "The text protocol of text conversation", "V.18"],
]


def related_table(std):
    """Return the LaTeX table of the related Recommendations.

    Each row has the numbers, the subject with the full URL of each
    original document under it, and the chapters that refer to them.
    """
    rows = rec_rows(std, "Recommendation | Subject | Referred to by") + RELATED_EXTRA
    rows.sort(key=lambda r: rec_key(re.sub(r"\[([^\]]*)\].*", r"\1", r[0])))
    out = ["\\begin{longtable}[]{@{}"
           ">{\\raggedright\\arraybackslash}p{2.4cm}"
           ">{\\raggedright\\arraybackslash}p{\\dimexpr\\linewidth-6.4cm-4\\tabcolsep\\relax}"
           ">{\\raggedright\\arraybackslash}p{4cm}@{}}",
           "\\toprule\\noalign{}",
           "Number & Subject and original documents & Referred to by \\\\",
           "\\midrule\\noalign{}", "\\endhead",
           "\\bottomrule\\noalign{}", "\\endlastfoot"]
    for cells in rows:
        links = re.findall(r"\[([^\]]*)\]\(([^)]*)\)", cells[0])
        names = ", ".join(n for n, _ in links)
        urls = "".join(f"\\newline{{\\footnotesize\\url{{{u}}}}}" for _, u in links)
        out.append(f"{names} & {cell_tex(cells[1])}{urls} & {cell_tex(cells[2])} \\\\")
    out.append("\\end{longtable}")
    return "\n".join(out)


def appendix_md(docs):
    """Return the Markdown of the appendix: the Recommendations and links."""
    specs = open(os.path.join(docs, "specs/README.md"), encoding="utf-8").read()
    std = open(os.path.join(docs, "standards/README.md"), encoding="utf-8").read()
    out = ["# ITU-T, ETSI, IETF and other standards", "",
           "This appendix lists the standards that this manual refers to. "
           "The URL under the subject of each Recommendation goes to its page "
           "on the ITU-T website. On that page, you can download each edition "
           "of the Recommendation "
           "free of charge. Before March 1993, the CCITT published the "
           "Recommendations. Then the ITU-T replaced the CCITT.", "",
           "## The Recommendations that D-Modem implements", "",
           "The edition is the edition that the chapter describes.", "",
           "```{=latex}", rec_table(specs, docs, std), "```"]
    out += ["", "## Related Recommendations", "",
            "The chapters refer to these Recommendations. D-Modem does not "
            "implement them as a whole, or they are only a part of a different "
            "standard.", "",
            "```{=latex}", related_table(std), "```"]
    out += ["", "```{=latex}", "\\clearpage", "```", "", "## EIA and TIA standards", "",
            "The Electronic Industries Association (EIA) and the "
            "Telecommunications Industry Association (TIA) made these "
            "standards for the modems of North America. Most of them became "
            "the base of an ITU-T Recommendation. The chapter of that "
            "Recommendation tells how D-Modem implements it. TIA sells the "
            "current editions. It does not publish them free of charge.", "",
            "| Standard | Title | ITU-T Recommendation | In D-Modem |",
            "|---|---|---|---|"]
    for number, title, itu, page, use in EIA_STANDARDS:
        rec = f"[{itu}]({page})" if page else itu
        out.append(f"| {number} | {title} | {rec} | {use} |")
    out += ["", "```{=latex}", "\\clearpage", "```", "", "## ETSI standards", "",
            "The European Telecommunications Standards Institute (ETSI) makes "
            "the standards for the telephone networks of Europe. It also "
            "publishes the 3GPP specifications for mobile networks as ETSI "
            "TS 1xx xxx. ETSI publishes its standards free of charge. The URL "
            "under each title goes to the PDF of the edition in the table.", "",
            "```{=latex}", etsi_table(), "```"]
    out += ["", "```{=latex}", "\\clearpage", "```", "", "## IETF RFCs", "",
            "The Internet Engineering Task Force (IETF) makes the protocols of "
            "the Internet. D-Modem uses these RFCs for its SIP line. The IETF "
            "publishes the RFCs free of charge. The URL under each title goes "
            "to the RFC.", "",
            "```{=latex}",
            doc_table("RFC & Title and document & Date & Chapter",
                      [(f"RFC {n}", d, t, RFC_URL + n, p) for n, d, t, p in IETF_RFCS]),
            "```"]
    out += ["", "## National rules outside Europe", "",
            "Each of these countries has its own rules for terminals on its "
            "telephone network. The URL under each title goes to the document, "
            "if the body publishes it free of charge.", "",
            "```{=latex}",
            doc_table("Rules & Title and document & Body & Chapter", NATIONAL_RULES),
            "```"]
    return "\n".join(out) + "\n"


def rec_key(name):
    """Return the sort key of a Recommendation name: the series, then the numbers."""
    m = re.match(r"([A-Z])\.([0-9]+)(?:\.([0-9]+))?\s*(bis|ter)?", name)
    return (m.group(1), int(m.group(2)), int(m.group(3) or 0),
            {"": 0, "bis": 1, "ter": 2}[m.group(4) or ""])


def appendix_tex(docs, pages):
    """Return the LaTeX of the appendix."""
    md = appendix_md(docs)
    md = rewrite_links(md, "appendix.md", pages)
    md = add_ids(md, "appendix.md")
    return style(convert(md, 0))


def main():
    """Write body.tex from the pages of PARTS."""
    docs, out = sys.argv[1], sys.argv[2]
    pages = all_pages()
    body = []
    for title, intro, chapters in PARTS:
        body.append(f"\\dmpart{{{title}}}{{{intro}}}\n")
        for chapter in chapters:
            for i, page in enumerate(chapter):
                # the first page: a chapter; the next pages: sections
                body.append(page_tex(page, docs, pages, 0 if i == 0 else 1, out))
    body.append("\\dmappendix\n")
    body.append(appendix_tex(docs, pages))
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "body.tex"), "w", encoding="utf-8") as f:
        f.write("\n".join(body))


if __name__ == "__main__":
    main()
