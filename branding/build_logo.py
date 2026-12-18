"""Build the OpenRowCoach logo SVGs.

The wordmark is converted to outlines so the SVGs need no font at runtime.
Font: Quicksand (SIL Open Font License, see Quicksand-OFL.txt), the variable
TTF from https://github.com/google/fonts/tree/main/ofl/quicksand

    pip install fonttools
    python build_logo.py path/to/Quicksand[wght].ttf
"""
import sys
from pathlib import Path

from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen

OUT = Path(__file__).parent

NAVY = "#0b3c5d"
TEAL = "#1aa6b7"
INK = "#0b3c5d"
INK_DARK = "#e8f4f8"
TEAL_DARK = "#4fd1e0"

# The mark: one stroke of the boat's acceleration. A sharp dip at the catch,
# a long hump through the drive, then the run-out towards the next catch.
CURVE = (
    "M8 35 C12 35 13 49 19 49 C27 49 26 17 36 17 "
    "C45 17 43 35 50 35 C53 35 54 39 56 43"
)
DOT = (19, 49)  # the catch


def mark_group(bg, line, dot):
    return (
        f'<rect width="64" height="64" rx="14" fill="{bg}"/>'
        f'<path d="{CURVE}" fill="none" stroke="{line}" stroke-width="5" '
        f'stroke-linecap="round" stroke-linejoin="round"/>'
        f'<circle cx="{DOT[0]}" cy="{DOT[1]}" r="5" fill="{dot}"/>'
    )


def text_paths(font_path, parts, size):
    """parts: [(text, weight, fill)] -> (svg path elements, total width)."""
    x = 0.0
    out = []
    for text, weight, fill in parts:
        font = instantiateVariableFont(TTFont(font_path), {"wght": weight})
        gs = font.getGlyphSet()
        cmap = font.getBestCmap()
        scale = size / font["head"].unitsPerEm
        d = []
        for ch in text:
            name = cmap[ord(ch)]
            pen = SVGPathPen(gs, ntos=lambda v: f"{v:.2f}".rstrip("0").rstrip("."))
            gs[name].draw(TransformPen(pen, (scale, 0, 0, -scale, x, 0)))
            d.append(pen.getCommands())
            x += gs[name].width * scale
        out.append((" ".join(d), fill))
    return out, x


def render(font_path):
    """Return {file name: svg text}."""
    files = {
        "logo-mark.svg": (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" '
            'role="img" aria-label="OpenRowCoach">'
            f"{mark_group(NAVY, '#ffffff', TEAL_DARK)}</svg>\n"
        )
    }
    # Horizontal logo: mark + wordmark, for light and dark backgrounds.
    for name, ink, accent, mark in (
        ("logo.svg", INK, TEAL, mark_group(NAVY, "#ffffff", TEAL_DARK)),
        ("logo-dark.svg", INK_DARK, TEAL_DARK, mark_group("#16506f", "#ffffff", TEAL_DARK)),
    ):
        parts = [("open", 500, ink), ("row", 700, accent), ("coach", 500, ink)]
        paths, width = text_paths(font_path, parts, 36)
        gap = 14
        total = 64 + gap + width
        baseline = 45
        els = "".join(f'<path d="{d}" fill="{fill}"/>' for d, fill in paths)
        files[name] = (
            f'<svg xmlns="http://www.w3.org/2000/svg" '
            f'viewBox="0 0 {total:.1f} 64" role="img" aria-label="OpenRowCoach">'
            f"{mark}"
            f'<g transform="translate({64 + gap} {baseline})">{els}</g></svg>\n'
        )
    return files


def main(font_path):
    files = render(font_path)
    for name, svg in files.items():
        (OUT / name).write_text(svg)


if __name__ == "__main__":
    main(sys.argv[1])