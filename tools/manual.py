#!/usr/bin/env python3
"""The PDF manual: README.md (its sections for players, up to Building) and docs/MIDI.md, with the screens that
`make test` renders, laid out for print and printed to PDF by headless Chrome / Chromium. Built for each release by
CI (attached to it as ColumbiaStreet-manual.pdf), or by `make manual`.

    tools/manual.py --version 0.10.0 --shots build/test --out build/ColumbiaStreet-manual.pdf

Needs markdown-it-py (pip install markdown-it-py: CommonMark, as GitHub reads the README) and Chrome or Chromium
($CHROME, else found on the path). Screens are taken as .png or as the harness's .ppm (converted here); a missing one is left out."""
import argparse
import datetime
import glob
import html
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

from markdown_it import MarkdownIt

REPO = "https://github.com/sydilaxe/Trimui-Columbiastreet-dev"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# the pages, shown together after the introduction
PAGES = [
    ("perform", "PERFORM: the page to play on"),
    ("pattern", "PATTERN: the cells of the five channels"),
    ("chop", "CHOP: the break, its slices and its sound"),
    ("bass", "BASS: the bass voice and its riff"),
    ("mix", "MIX: levels, pans, sends, input and choke groups"),
    ("song", "SONG: slots, the chain, the fill and the settings"),
]
# screens shown under a section (by its heading's anchor), each with its caption
SECTION_SHOTS = {
    "playing-live-perform": [("perform_live", "PERFORM while a journey plays: BRK2 muted, ENERGY up, an anchor dropped"),
                             ("perform_double", "A double drop: A's breaks over C's bass"),
                             ("journey_pop", "The JOURNEY pop-up (B + START)")],
    "your-own-breaks-sets": [("sets", "The SET stop: loading another set")],
    "the-audio-pop-up": [("routing", "The routing page")],
    "the-fill": [("fill", "A fill playing"), ("fillpop", "The FILL pop-up: its style and settings")],
    "the-remix": [("remixpop", "The REMIX pop-up")],
    "mute-scenes": [("scenes", "Mute scenes M1 and M2 in the header")],
    "the-groove": [("groove", "The groove playing"), ("groove_kept", "A groove kept with the pattern")],
    "sampling": [("sampler", "The SAMPLE stop")],
}
# the pop-ups, shown together after the controls
POPUPS = [
    ("steps", "STEPS (B + START on PATTERN): every channel's steps"),
    ("step_pop", "The SEQUENCER pop-up (B + START again): all of a channel's rows"),
    ("rate_pop", "RATE in the SEQUENCER pop-up: how long the lane's steps are"),
    ("step_locks", "Step locks: a step's own slice"),
    ("step_cond", "Step locks: a condition (1:2)"),
    ("lock_paste", "Holding R2: copy and paste a step's locks"),
    ("motion", "MOTION (B + START on CHOP, BASS or MIX): a channel's two modulators"),
    ("pads", "PADS (L2 + R1), recording"),
    ("pads_repeat", "PADS with REPEAT 1/32"),
    ("chain_entry", "A chain entry's pop-up (B + A)"),
    ("chain_rec", "A chain recorded with CHAIN REC"),
    ("beatpop", "The NEW BEAT pop-up (A on NEW BEAT in SETUP): what SELECT makes"),
    ("midipop", "The MIDI pop-up"),
]

CSS = """
@page { size: A4; margin: 18mm 16mm 20mm 16mm;
        @bottom-center { content: "Columbia Street " var(--v) "   ·   " counter(page); font: 8.5pt sans-serif; color: #888; } }
@page :first { @bottom-center { content: none; } }
:root { --accent: #e8572a; --v: ""; }
html { font: 10.2pt/1.45 "DejaVu Sans", "Liberation Sans", Arial, sans-serif; color: #1c1c1c; }
body { margin: 0; }
h1, h2, h3, h4 { font-family: "DejaVu Sans", Arial, sans-serif; line-height: 1.2; break-after: avoid; }
h2 { font-size: 17pt; border-bottom: 2.5px solid var(--accent); padding-bottom: 3px; margin: 0 0 10px; break-before: page; }
h3 { font-size: 12.5pt; margin: 18px 0 6px; color: #2a2a2a; }
h4 { font-size: 11pt; margin: 14px 0 4px; }
p, li { orphans: 3; widows: 3; }
a { color: #b8401c; text-decoration: none; }
code { font: 9pt "DejaVu Sans Mono", monospace; background: #f1efec; padding: 0 3px; border-radius: 2px; }
pre { background: #f1efec; padding: 8px 10px; border-radius: 3px; white-space: pre-wrap; font-size: 8.8pt; break-inside: avoid; }
pre code { background: none; padding: 0; }
table { border-collapse: collapse; width: 100%; margin: 8px 0 12px; font-size: 9pt; }
th, td { border: 1px solid #d5d1cc; padding: 3px 6px; vertical-align: top; text-align: left; }
th { background: #2b2b2b; color: #fff; }
tr { break-inside: avoid; }
tr:nth-child(even) td { background: #faf8f6; }
figure { margin: 10px 0 14px; text-align: center; break-inside: avoid; }
figure img { width: 78%; border: 1px solid #333; border-radius: 3px; }
figcaption { font-size: 8.8pt; color: #555; margin-top: 4px; }
.grid { display: grid; grid-template-columns: 1fr 1fr; gap: 6px 14px; }
.grid figure img { width: 100%; }
.cover { height: 250mm; display: flex; flex-direction: column; justify-content: center; text-align: center; }
.cover .mark { font-size: 46pt; font-weight: bold; letter-spacing: 1px; margin: 0; }
.cover .mark span { color: var(--accent); }
.cover .sub { font-size: 13pt; color: #444; margin: 8px 0 26px; }
.cover img { width: 82%; margin: 0 auto; border: 1px solid #222; border-radius: 4px; }
.cover .meta { margin-top: 26px; font-size: 11pt; color: #333; }
.cover .meta b { color: var(--accent); }
.contents h2 { break-before: avoid; }
.contents > div > ul { columns: 2; column-gap: 24px; padding-left: 18px; font-weight: bold; }
.contents li { margin: 2px 0; break-inside: avoid; }
.contents ul ul { columns: 1; font-size: 9pt; padding-left: 14px; font-weight: normal; }
.cover { break-after: page; }
"""


def gh_slug(text):
    """A heading's anchor as GitHub makes it (the README's own links use these)"""
    t = re.sub(r"<[^>]+>", "", text).strip().lower()
    t = re.sub(r"[^\w\- ]", "", t)
    return t.replace(" ", "-")


def ppm_to_png(src, dst):
    """a P6 PPM (the harness's screens) as a PNG, without anything outside the standard library"""
    with open(src, "rb") as f:
        data = f.read()
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+(\d+)\s", data)
    if not m:
        raise ValueError(f"{src}: not a P6 PPM")
    w, h = int(m.group(1)), int(m.group(2))
    px = data[m.end():m.end() + w * h * 3]
    rows = b"".join(b"\x00" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    with open(dst, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


class Shots:
    """the screens, copied (or converted) next to the page as name.png; None for a missing one"""

    def __init__(self, src, dst):
        self.src, self.dst, self.used = src, dst, []

    def get(self, name):
        out = os.path.join(self.dst, name + ".png")
        if os.path.exists(out):
            if name not in self.used:
                self.used.append(name)
            return name + ".png"
        png, ppm = os.path.join(self.src, name + ".png"), os.path.join(self.src, name + ".ppm")
        if os.path.exists(png):
            shutil.copy(png, out)
        elif os.path.exists(ppm):
            ppm_to_png(ppm, out)
        else:
            return None
        self.used.append(name)
        return name + ".png"

    def figure(self, name, caption):
        f = self.get(name)
        if not f:
            return ""
        return f'<figure><img src="{f}" alt=""><figcaption>{html.escape(caption)}</figcaption></figure>\n'


def readme_for_players(text):
    """README.md without its first heading, the Latest release line and what is for builders (Building on, but the
    License); its links made to work in a PDF"""
    text = re.sub(r"\A# Columbia Street\n", "", text)
    text = re.sub(r"^\*\*Latest release:\*\*.*\n", "", text, flags=re.M)
    parts = re.split(r"(?m)^(?=## )", text)
    keep = [p for p in parts if not re.match(r"## (Building)\b", p)]
    text = "".join(keep)
    text = text.replace("](../../releases", f"]({REPO}/releases")
    text = text.replace("](docs/MIDI.md)", "](#midi-reference)")
    text = re.sub(r"\]\((?!https?:|#|mailto:)([^)]+)\)", lambda m: f"]({REPO}/blob/main/{m.group(1)})", text)
    return text


def midi_chart(text):
    """docs/MIDI.md as a chapter: its title the chapter's heading, the rest a level down"""
    text = re.sub(r"\A# .*\n", "", text)
    text = re.sub(r"(?m)^(#{2,5}) ", lambda m: "#" + m.group(1) + " ", text)
    text = re.sub(r"\]\((?!https?:|#|mailto:)([^)]+)\)", lambda m: f"]({REPO}/blob/main/docs/{m.group(1)})", text)
    text = text.replace("<!-- cc table -->", "").replace("<!-- end cc table -->", "")
    return "## MIDI reference\n\n" + text


def build_html(version, shots_dir, out_dir):
    with open(os.path.join(ROOT, "README.md"), encoding="utf-8") as f:
        readme = f.read()
    with open(os.path.join(ROOT, "docs", "MIDI.md"), encoding="utf-8") as f:
        midi = f.read()
    shots = Shots(shots_dir, out_dir)
    md = readme_for_players(readme)
    intro, _, rest = md.partition("\n## ")
    rest = "## " + rest
    # the License last, after the MIDI chart; the pop-ups after the controls
    lic = ""
    m = re.search(r"(?ms)^## License\b.*", rest)
    if m:
        lic, rest = m.group(0), rest[:m.start()]
    cut = re.search(r"(?m)^## (?!Controls)", rest[rest.find("## Controls") + 3:]) if "## Controls" in rest else None
    at = rest.find("## Controls") + 3 + cut.start() if cut else len(rest)
    # the pages together, after the introduction
    pages = "".join(shots.figure(n, c) for n, c in PAGES)
    popups = "".join(shots.figure(n, c) for n, c in POPUPS)
    body_md = ("## Introduction\n\n" + intro + "\n\n## The pages at a glance\n\n<div class=\"grid\">\n" + pages +
               "</div>\n\n" + rest[:at] + "\n\n## Pop-ups at a glance\n\n<div class=\"grid\">\n" + popups +
               "</div>\n\n" + rest[at:] + "\n\n" + midi_chart(midi) + "\n\n" + lic)
    body = MarkdownIt("commonmark", {"html": True}).enable("table").enable("strikethrough").render(body_md)
    # the headings' anchors as GitHub makes them (the README's links use them), and the contents from them
    toc, seen = [], {}

    def anchor(m):
        level, inner = int(m.group(1)), m.group(2)
        slug = gh_slug(inner)
        if slug in seen:
            seen[slug] += 1
            slug = f"{slug}-{seen[slug]}"
        else:
            seen[slug] = 0
        if level in (2, 3):
            toc.append((level, slug, re.sub(r"<[^>]+>", "", inner)))
        return f'<h{level} id="{slug}">{inner}</h{level}>'

    body = re.sub(r"<h([2-4])>(.*?)</h\1>", anchor, body, flags=re.S)
    items, open_sub = [], False
    for level, slug, text in toc:
        if level == 2:
            if open_sub:
                items.append("</ul>")
                open_sub = False
            if items:
                items.append("</li>")
            items.append(f'<li><a href="#{slug}">{text}</a>')
        else:
            if not open_sub:
                items.append("<ul>")
                open_sub = True
            items.append(f'<li><a href="#{slug}">{text}</a></li>')
    items.append("</ul></li>" if open_sub else "</li>")
    toc_html = "<div><ul>" + "".join(items) + "</ul></div>"
    # the screens under their sections: after each heading's first paragraph or list
    for anchor, figs in SECTION_SHOTS.items():
        add = "".join(shots.figure(n, c) for n, c in figs)
        if not add:
            continue
        m = re.search(r'<h[23] id="%s">.*?</h[23]>\s*(<(p|ul|ol|table)>.*?</\2>)' % re.escape(anchor), body, re.S)
        if m:
            body = body[:m.end()] + "\n" + add + body[m.end():]
    date = datetime.date.today().strftime("%d %B %Y").lstrip("0")
    cover_img = shots.get("pattern")
    cover = (
        '<section class="cover">\n'
        '<p class="mark">COL<span>ST</span></p>\n'
        '<p class="sub">Columbia Street: a jungle sequencer for the TrimUI Brick, Brick Hammer and Brick Pro</p>\n'
        + (f'<img src="{cover_img}" alt="">\n' if cover_img else "")
        + f'<p class="meta">Manual for <b>v{html.escape(version)}</b> · {date}<br>{REPO}</p>\n'
        "</section>\n")
    toc = f'<section class="contents"><h2>Contents</h2>{toc_html}</section>\n'
    css = CSS.replace('--v: ""', '--v: "v%s"' % version)
    page = (f'<!DOCTYPE html>\n<html lang="en"><head><meta charset="utf-8">'
            f'<title>Columbia Street v{html.escape(version)} manual</title>'
            f'<style>{css}</style></head>\n'
            f'<body>\n{cover}{toc}<main>\n{body}\n</main>\n</body></html>\n')
    path = os.path.join(out_dir, "manual.html")
    with open(path, "w", encoding="utf-8") as f:
        f.write(page)
    return path, shots.used


def find_chrome():
    cands = [os.environ.get("CHROME")] + [shutil.which(n) for n in
                                          ("google-chrome", "google-chrome-stable", "chromium", "chromium-browser")]
    cands += sorted(glob.glob("/opt/pw-browsers/chromium-*/chrome-linux*/chrome"))
    for c in cands:
        if c and os.path.exists(c):
            return c
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--version", required=True, help="the version the manual is for (0.10.0, no v)")
    ap.add_argument("--shots", default=os.path.join(ROOT, "build", "test"), help="where make test put the screens")
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "ColumbiaStreet-manual.pdf"))
    ap.add_argument("--html", help="also keep the HTML (and its screens) in this folder")
    a = ap.parse_args()
    version = a.version[1:] if a.version.startswith("v") else a.version
    chrome = find_chrome()
    if not chrome:
        sys.exit("manual: no Chrome or Chromium found (set CHROME)")
    work = a.html or tempfile.mkdtemp(prefix="csmanual")
    os.makedirs(work, exist_ok=True)
    page, used = build_html(version, a.shots, work)
    out = os.path.abspath(a.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    cmd = [chrome, "--headless", "--no-sandbox", "--disable-gpu", "--no-pdf-header-footer",
           "--run-all-compositor-stages-before-draw", "--virtual-time-budget=10000", f"--print-to-pdf={out}",
           "file://" + os.path.abspath(page)]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
    if r.returncode or not os.path.exists(out) or os.path.getsize(out) < 10000:
        sys.exit(f"manual: printing failed ({r.returncode}):\n{r.stderr[-2000:]}")
    if not a.html:
        shutil.rmtree(work, ignore_errors=True)
    print(f"manual: {out} (v{version}, {len(used)} screens, {os.path.getsize(out) // 1024} KB)")


if __name__ == "__main__":
    main()
