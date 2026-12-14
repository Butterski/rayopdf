#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Write the README's SVG assets from tracked text.

Usage:
  python3 tools/gen_readme_assets.py            # write the SVG files below
  python3 tools/gen_readme_assets.py --check    # write nothing; exit 1 naming each file that differs

Inputs:
  VERSION                               the size column of the README must name it
  docs/benchmarks.md                    the table under "## Speed" and the one under
                                        "### opendataloader-bench, 200 pages"
  README.md                             the size of rayopdf-<version>-linux-x64-static.tar.gz
  docs/assets/branding/rayopdf.svg      the logo's paths
  docs/assets/readme/demo.txt           the terminal transcript; lines starting "$ " are commands

Outputs, each in a light and a dark variant (the social card in light only):
  docs/assets/readme/banner-{light,dark}.svg     960 x 300, logo, name, lead lines, three numbers
  docs/assets/readme/demo-{light,dark}.svg       880 x 520, the transcript in a terminal window
  docs/assets/readme/speed-{light,dark}.svg      880 x 380, one-page time per tool, log scale
  docs/assets/readme/quality-{light,dark}.svg    880 x 420, opendataloader-bench overall score
  docs/assets/branding/social-card.svg           1280 x 640, the banner scaled to the card

The files have LF endings, a fixed attribute order and no timestamp, so the same inputs always
give the same bytes. A table or row that is missing stops the script with exit status 1.
"""

from __future__ import annotations

import argparse
import math
import re
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
README_DIR = "docs/assets/readme"
SOCIAL_CARD = "docs/assets/branding/social-card.svg"

# GitHub shows an SVG through <img>; set this to False if it shows the demo frozen with its lines
# hidden: every line is then drawn in its final state and only the cursor blinks.
ANIMATE_REVEAL = True
REVEAL_STEP = 0.6  # seconds between two lines of the demo

SPEED_HEADER = "| Tool | Version | One page | × | 33-page report | × | Peak memory |"
QUALITY_HEADER = "| Tool | Overall | Text (NID) | Tables (TEDS) | Headings (MHS) |"
SPEED_LEFT_OUT = ("kordoc",)  # timed on another day, while other jobs ran (docs/benchmarks.md)

BRAND_RED = "#E3241B"
LOGO_NAVY = "#1C2539"
PALETTES = {
    "light": {"card": "#F6F8FA", "border": "#D0D7DE", "text": "#1F2328", "muted": "#59636E",
              "bar": "#8C959F", "chip": "#FFFFFF", "prompt": "#1A7F37", "accent": BRAND_RED, "logo": LOGO_NAVY},
    "dark": {"card": "#161B22", "border": "#30363D", "text": "#E6EDF3", "muted": "#9198A1",
             "bar": "#6E7681", "chip": "#0D1117", "prompt": "#3FB950", "accent": "#FF7B72", "logo": "#E6EDF3"},
}
SANS = "ui-sans-serif,system-ui,-apple-system,'Segoe UI',Roboto,Helvetica,Arial,sans-serif"
MONO = "ui-monospace,SFMono-Regular,Menlo,Consolas,'Liberation Mono',monospace"

# Advance widths of Helvetica (thousandths of the font size) for printable ASCII, to place text
# that follows other text; other characters count as a digit.
_WIDTHS = (
    "278 278 355 556 556 889 667 191 333 333 389 584 278 333 278 278 556 556 556 556 556 556 556 "
    "556 556 556 278 278 584 584 584 556 1015 667 667 722 722 667 611 778 722 278 500 667 556 833 "
    "722 778 667 778 722 667 611 722 667 944 667 667 611 278 278 278 469 556 333 556 556 500 556 "
    "556 278 556 556 222 222 500 222 833 556 556 556 556 333 500 278 556 500 722 500 500 500 334 "
    "260 334 584"
)
WIDTHS = {chr(32 + i): int(w) for i, w in enumerate(_WIDTHS.split())}


def fail(message: str) -> SystemExit:
    return SystemExit(f"gen_readme_assets: {message}")


def num(value: float) -> str:
    """Every number written into an SVG goes through here: at most two decimals, no trailing zero."""
    text = f"{value:.2f}".rstrip("0").rstrip(".")
    return "0" if text == "-0" else text


def esc(text: str) -> str:
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace('"', "&quot;")


def text_width(text: str, size: float, bold: bool = False) -> float:
    width = sum(WIDTHS.get(c, 556) for c in text) * size / 1000
    return width * 1.08 if bold else width


def thousands(value: float) -> str:
    return f"{value:,.0f}"


# Inputs.

def table_rows(text: str, heading: str, header: str) -> list[list[str]]:
    """The cells of the table under the heading line `heading` whose header line is `header`."""
    lines = text.splitlines()
    try:
        start = lines.index(heading)
    except ValueError:
        raise fail(f"docs/benchmarks.md has no heading '{heading}'") from None
    for i in range(start + 1, len(lines)):
        if lines[i].startswith("#"):
            break
        if lines[i].strip() == header:
            rows = []
            for line in lines[i + 2:]:
                if not line.startswith("|"):
                    break
                rows.append([cell.strip().replace("**", "") for cell in line.strip().strip("|").split("|")])
            if not rows:
                raise fail(f"the table under '{heading}' has no rows")
            return rows
    raise fail(f"docs/benchmarks.md has no table '{header}' under '{heading}'")


def value_of(cell: str) -> float | None:
    """The number of a cell such as '1,074 ms' or '0.944'; None for 'n/a' and '–'."""
    if cell in ("n/a", "–", "-", ""):
        return None
    match = re.match(r"^([0-9][0-9,]*(?:\.[0-9]+)?)(?:\s*(?:ms|MiB|KB|s))?$", cell)
    if not match:
        raise fail(f"docs/benchmarks.md: cannot read the number '{cell}'")
    return float(match.group(1).replace(",", ""))


class Inputs:
    def __init__(self) -> None:
        version = (REPO / "VERSION").read_text(encoding="utf-8").strip()
        bench = (REPO / "docs/benchmarks.md").read_text(encoding="utf-8")

        # (tool, version, time as written, milliseconds) in the table's order.
        self.speed: list[tuple[str, str, str, float]] = []
        for cells in table_rows(bench, "## Speed", SPEED_HEADER):
            tool, tool_version, one_page = cells[0], cells[1], cells[2]
            ms = value_of(one_page)
            if ms is None or tool in SPEED_LEFT_OUT:
                continue
            self.speed.append((tool, tool_version, one_page, ms))
        own = [row for row in self.speed if row[0] == "RayoPDF"]
        if not own:
            raise fail("the Speed table has no RayoPDF row")
        self.one_page = own[0][2]

        # (tool, overall) sorted by the score, highest first; ties keep the table's order.
        quality = []
        for cells in table_rows(bench, "### opendataloader-bench, 200 pages", QUALITY_HEADER):
            overall = value_of(cells[1])
            if overall is not None:
                quality.append((cells[0], overall))
        self.quality = sorted(quality, key=lambda row: -row[1])
        own_scores = [score for tool, score in self.quality if tool.startswith("RayoPDF")]
        if not own_scores:
            raise fail("the opendataloader-bench table has no RayoPDF row")
        self.best_score = max(own_scores)

        readme = (REPO / "README.md").read_text(encoding="utf-8")
        if f"| Release file | Size, {version} | For |" not in readme:
            raise fail(f"README.md: the sizes table does not give the sizes of {version} (VERSION)")
        size = re.search(r"^\| `rayopdf-<version>-linux-x64-static\.tar\.gz` \| ([0-9,]+) KB \|", readme, re.M)
        if not size:
            raise fail("README.md: no size row for rayopdf-<version>-linux-x64-static.tar.gz")
        self.download_mb = int(size.group(1).replace(",", "")) / 1024

        logo = (REPO / "docs/assets/branding/rayopdf.svg").read_text(encoding="utf-8")
        self.logo = re.findall(r'<path fill="(#[0-9A-Fa-f]{6})" fill-rule="evenodd" d="([^"]+)"/>', logo)
        if len(self.logo) != 4:
            raise fail(f"docs/assets/branding/rayopdf.svg: expected 4 paths, found {len(self.logo)}")

        demo = REPO / README_DIR / "demo.txt"
        if not demo.is_file():
            raise fail(f"{README_DIR}/demo.txt is missing")
        self.demo = demo.read_text(encoding="utf-8").rstrip("\n").split("\n")


# Drawing.

def document(width: int, height: int, title: str, style: str, body: list[str]) -> str:
    head = [
        "<!-- SPDX-License-Identifier: Apache-2.0 -->",
        "<!-- Written by tools/gen_readme_assets.py; do not edit. -->",
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}" role="img" aria-labelledby="title">',
        f'<title id="title">{esc(title)}</title>',
        f"<style>{style}</style>",
    ]
    return "\n".join(head + body + ["</svg>"]) + "\n"


def card(width: float, height: float, radius: float, colours: dict[str, str]) -> str:
    return (f'<rect x="0.5" y="0.5" width="{num(width - 1)}" height="{num(height - 1)}" rx="{num(radius)}" '
            f'fill="{colours["card"]}" stroke="{colours["border"]}"/>')


def text(x: float, y: float, size: float, fill: str, content: str, *, weight: int = 400,
         anchor: str = "start", cls: str = "") -> str:
    attrs = f' class="{cls}"' if cls else ""
    weight_attr = f' font-weight="{weight}"' if weight != 400 else ""
    anchor_attr = f' text-anchor="{anchor}"' if anchor != "start" else ""
    return (f'<text{attrs} x="{num(x)}" y="{num(y)}" font-size="{num(size)}"{weight_attr}{anchor_attr} '
            f'fill="{fill}">{content}</text>')


def banner_body(inputs: Inputs, colours: dict[str, str]) -> list[str]:
    """The banner's content on a 960 x 300 card, without the card."""
    logo_height = 212
    logo_width = logo_height * 713 / 768
    body = [f'<svg x="48" y="{num((300 - logo_height) / 2)}" width="{num(logo_width)}" '
            f'height="{logo_height}" viewBox="201 118 713 768">']
    for fill, path in inputs.logo:
        fill = colours["logo"] if fill.upper() == LOGO_NAVY else fill
        body.append(f'<path fill="{fill}" fill-rule="evenodd" d="{path}"/>')
    body.append("</svg>")
    body.append(text(300, 128, 64, colours["text"], "RayoPDF", weight=700))
    body.append(text(300, 172, 24, colours["text"], "PDF to Markdown in about a millisecond.", weight=500))
    body.append(text(300, 208, 20, colours["muted"], "One small executable. No GPU, no runtime, no models."))

    chips = [
        (inputs.one_page, " a page"),
        (f"{inputs.download_mb:.1f} MB", " download"),
        (f"{inputs.best_score:.3f}", " on opendataloader-bench"),
    ]
    x, y, height, size, pad = 300.0, 234.0, 36.0, 16.0, 14.0
    for value, rest in chips:
        width = text_width(value, size, bold=True) + text_width(rest, size) + 2 * pad
        body.append(f'<rect x="{num(x)}" y="{num(y)}" width="{num(width)}" height="{num(height)}" '
                    f'rx="{num(height / 2)}" fill="{colours["chip"]}" stroke="{colours["border"]}"/>')
        body.append(f'<text x="{num(x + pad)}" y="{num(y + 24)}" font-size="{num(size)}" fill="{colours["text"]}">'
                    f'<tspan font-weight="700" fill="{colours["accent"]}">{esc(value)}</tspan>{esc(rest)}</text>')
        x += width + 12
    if x - 12 > 930:
        raise fail("the banner's chips do not fit its width")
    return body


BANNER_TITLE = "RayoPDF: PDF to Markdown in about a millisecond, from one small executable"


def banner(inputs: Inputs, colours: dict[str, str]) -> str:
    return document(960, 300, BANNER_TITLE, f"text{{font-family:{SANS}}}",
                    [card(960, 300, 20, colours)] + banner_body(inputs, colours))


def social_card(inputs: Inputs) -> str:
    colours = PALETTES["light"]
    scale = 1.25
    body = [f'<rect width="1280" height="640" fill="{colours["card"]}"/>',
            f'<g transform="translate({num((1280 - 960 * scale) / 2)} {num((640 - 300 * scale) / 2)}) '
            f'scale({num(scale)})">']
    body += banner_body(inputs, colours)
    body.append("</g>")
    return document(1280, 640, BANNER_TITLE, f"text{{font-family:{SANS}}}", body)


def demo(inputs: Inputs, colours: dict[str, str]) -> str:
    width, height = 880, 520
    size, line_height, left, first = 14, 26, 24, 80
    max_chars = int((width - 2 * left) / (size * 0.6)) - 1
    body = [card(width, height, 14, colours)]
    for i, dot in enumerate(("#FF5F57", "#FEBC2E", "#28C840")):
        body.append(f'<circle cx="{22 + 20 * i}" cy="20" r="6" fill="{dot}"/>')
    body.append(f'<line x1="0.5" y1="40.5" x2="{num(width - 0.5)}" y2="40.5" stroke="{colours["border"]}"/>')
    body.append(text(width / 2, 25, 13, colours["muted"], "rayopdf", anchor="middle", cls="ui"))

    lines = inputs.demo + ["$ "]
    if first + (len(lines) - 1) * line_height > height - 20:
        raise fail(f"{README_DIR}/demo.txt has more lines than the window holds")
    for i, line in enumerate(lines):
        y = first + i * line_height
        shown = line if len(line) <= max_chars else line[:max_chars - 1] + "…"
        if shown.startswith("$ "):
            content = (f'<tspan fill="{colours["prompt"]}" font-weight="700">$</tspan> '
                       f'{esc(shown[2:])}')
            timing = f"steps({max(len(shown) - 2, 1)},end)"
            duration = ".5s"
        elif shown.startswith("✓ "):
            content = f'<tspan fill="{colours["prompt"]}">✓</tspan>{esc(shown[1:])}'
            timing, duration = "linear", ".15s"
        else:
            content = esc(shown)
            timing, duration = "linear", ".15s"
        delay = f"{num(i * REVEAL_STEP)}s"
        if i == len(lines) - 1:
            cursor_x = left + text_width_mono(shown, size)
            body.append(f'<g class="r" style="animation-delay:{delay}">' if ANIMATE_REVEAL else "<g>")
            body.append(text(left, y, size, colours["text"], content))
            body.append(f'<rect class="cursor" x="{num(cursor_x)}" y="{num(y - 13)}" width="{num(size * 0.6)}" '
                        f'height="17" fill="{colours["text"]}"/>')
            body.append("</g>")
        elif ANIMATE_REVEAL:
            body.append(f'<g class="r" style="animation-delay:{delay};animation-duration:{duration};animation-timing-function:{timing}">'
                        f'{text(left, y, size, colours["text"], content)}</g>')
        else:
            body.append(text(left, y, size, colours["text"], content))

    style = (f"text{{font-family:{MONO};white-space:pre}}text.ui{{font-family:{SANS}}}"
             "@media (prefers-reduced-motion:no-preference){"
             ".r{animation:reveal .5s both}"
             ".cursor{animation:blink 1.1s step-end infinite}"
             "@keyframes reveal{from{clip-path:inset(-4px 100% -4px -4px)}to{clip-path:inset(-4px -4px -4px -4px)}}"
             "@keyframes blink{50%{opacity:0}}}")
    title = "A terminal: rayopdf converts d04-paper.pdf to Markdown, then head shows the first lines"
    return document(width, height, title, style, body)


def text_width_mono(text: str, size: float) -> float:
    return len(text) * size * 0.6


def bar_chart(colours: dict[str, str], *, height: int, title: str, rows: list[tuple[str, str, str, float, bool]],
              scale, ticks: list[tuple[float, str]], label_right: float) -> str:
    """rows: (label, muted label part, value label, value, own); scale maps a value to 0..1."""
    width = 880
    plot_left, plot_right = label_right + 12, 790.0
    top, bottom = 64.0, height - 60.0
    row_height = (bottom - top) / len(rows)
    bar_height = min(18.0, row_height - 8)

    def x_of(value: float) -> float:
        return plot_left + (plot_right - plot_left) * scale(value)

    body = [card(width, height, 14, colours)]
    body.append(text(24, 38, 18, colours["text"], esc(title), weight=700))
    for value, label in ticks:
        x = x_of(value)
        body.append(f'<line x1="{num(x)}" y1="{num(top - 4)}" x2="{num(x)}" y2="{num(bottom + 4)}" '
                    f'stroke="{colours["border"]}"/>')
        body.append(text(x, bottom + 22, 12, colours["muted"], esc(label), anchor="middle"))
    for i, (label, muted, value_label, value, own) in enumerate(rows):
        middle = top + (i + 0.5) * row_height
        baseline = middle + 4.5
        weight = 700 if own else 400
        label_text = esc(label) + (f' <tspan fill="{colours["muted"]}" font-weight="400">{esc(muted)}</tspan>'
                                   if muted else "")
        body.append(text(label_right, baseline, 13, colours["text"], label_text, weight=weight, anchor="end"))
        end = x_of(value)
        body.append(f'<rect x="{num(plot_left)}" y="{num(middle - bar_height / 2)}" width="{num(end - plot_left)}" '
                    f'height="{num(bar_height)}" rx="3" fill="{BRAND_RED if own else colours["bar"]}"/>')
        body.append(text(end + 6, baseline, 13, colours["text"], esc(value_label), weight=weight))
    body.append(text(24, height - 16, 12, colours["muted"], "Source: docs/benchmarks.md"))
    return document(width, height, title, f"text{{font-family:{SANS}}}", body)


SPEED_TITLE = "One-page PDF, fresh process (lower is better)"
QUALITY_TITLE = "opendataloader-bench, overall score (higher is better)"


def speed(inputs: Inputs, colours: dict[str, str]) -> str:
    low, high = math.log10(0.5), math.log10(20000)
    rows = [(tool, version, time, ms, tool == "RayoPDF") for tool, version, time, ms in inputs.speed]
    ticks = [(v, f"{thousands(v)} ms") for v in (1, 10, 100, 1000, 10000)]
    return bar_chart(colours, height=380, title=SPEED_TITLE, rows=rows,
                     scale=lambda v: (math.log10(v) - low) / (high - low), ticks=ticks, label_right=330)


def quality(inputs: Inputs, colours: dict[str, str]) -> str:
    rows = [(tool, "", f"{score:.3f}", score, tool.startswith("RayoPDF")) for tool, score in inputs.quality]
    ticks = [(v / 5, num(v / 5)) for v in range(6)]
    return bar_chart(colours, height=420, title=QUALITY_TITLE, rows=rows, scale=lambda v: v, ticks=ticks,
                     label_right=330)


def outputs(inputs: Inputs) -> dict[str, str]:
    files = {}
    for name, colours in PALETTES.items():
        files[f"{README_DIR}/banner-{name}.svg"] = banner(inputs, colours)
        files[f"{README_DIR}/demo-{name}.svg"] = demo(inputs, colours)
        files[f"{README_DIR}/speed-{name}.svg"] = speed(inputs, colours)
        files[f"{README_DIR}/quality-{name}.svg"] = quality(inputs, colours)
    files[SOCIAL_CARD] = social_card(inputs)
    return files


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="write nothing; exit 1 if a file differs")
    args = parser.parse_args()
    files = outputs(Inputs())
    differ = []
    for path, content in files.items():
        target = REPO / path
        data = content.encode("utf-8")
        if target.is_file() and target.read_bytes() == data:
            continue
        differ.append(path)
        if not args.check:
            target.write_bytes(data)
    if args.check:
        for path in differ:
            print(f"{path}: differs from what tools/gen_readme_assets.py writes")
        return 1 if differ else 0
    print(f"gen_readme_assets: {len(differ)} of {len(files)} files written")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
