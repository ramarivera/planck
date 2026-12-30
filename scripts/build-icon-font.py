#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["fonttools==4.60.1", "skia-pathops==0.8.0.post2"]
# ///
# Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
"""Draws assets/fonts/PlanckIcons.otf from assets/icons, and names its glyphs for
the app in blood/pkg/ui_app/icons.blood.

The app's toolkit tints and caches text, not SVGs, so the icons are glyphs: one
em square each, from U+E000 in the order of their names, each named after its
file. The mark is two glyphs of one size, its bone and its ember. Run this after
changing an icon, and commit both. The same icons give the same bytes.
"""
import pathlib
import xml.etree.ElementTree as ET

import pathops
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.svgLib.path import parse_path

ROOT = pathlib.Path(__file__).resolve().parent.parent
EM = 2048
FIRST = 0xE000
SVG = "{http://www.w3.org/2000/svg}"
CAPS = {"square": pathops.LineCap.SQUARE_CAP, "round": pathops.LineCap.ROUND_CAP, "butt": pathops.LineCap.BUTT_CAP}
JOINS = {"miter": pathops.LineJoin.MITER_JOIN, "round": pathops.LineJoin.ROUND_JOIN, "bevel": pathops.LineJoin.BEVEL_JOIN}


def outline(shape):
    """The area a <path> or <circle> covers, in the SVG's units."""
    path = pathops.Path()
    if shape.tag == SVG + "circle":
        x, y, r = (float(shape.get(k)) for k in ("cx", "cy", "r"))
        d = f"M{x - r} {y}A{r} {r} 0 1 1 {x + r} {y}A{r} {r} 0 1 1 {x - r} {y}Z"
    elif shape.tag == SVG + "path":
        d = shape.get("d")
    else:
        raise SystemExit(f"no rule for {shape.tag}")
    parse_path(d, path.getPen(glyphSet=None))
    if shape.get("fill-rule") == "evenodd":
        path.fillType = pathops.FillType.EVEN_ODD
    if shape.get("stroke"):
        if shape.get("fill") != "none":
            raise SystemExit("a shape with a stroke and a fill")
        path.stroke(float(shape.get("stroke-width")), CAPS[shape.get("stroke-linecap", "butt")],
                    JOINS[shape.get("stroke-linejoin", "miter")], 4.0)
    path.simplify(fix_winding=True, keep_starting_points=False)
    return path


def glyph(paths, box):
    """Centres the shapes' box in the em square, as large as it fits."""
    x, y, w, h = box
    k = EM / max(w, h)
    at = (k, 0, 0, -k, (EM - w * k) / 2 - x * k, EM - (EM - h * k) / 2 + y * k)
    whole = pathops.Path()
    for p in paths:
        p.draw(whole.getPen(glyphSet=None))
    whole.simplify(fix_winding=True, keep_starting_points=False)
    pen = TTGlyphPen(None)
    whole.draw(TransformPen(Cu2QuPen(pen, 0.5, reverse_direction=True), at))
    return pen.glyph()


def main():
    glyphs = {".notdef": TTGlyphPen(None).glyph()}
    names = {}
    for file in sorted((ROOT / "assets/icons").glob("ui-*.svg")):
        svg = ET.parse(file).getroot()
        glyphs[file.stem] = glyph([outline(s) for s in svg], [float(v) for v in svg.get("viewBox").split()])
    svg = ET.parse(ROOT / "assets/icons/planck-mark-glyph.svg").getroot()
    box = [float(v) for v in svg.get("viewBox").split()]
    for name, shape in zip(("mark-bone", "mark-ember"), svg, strict=True):
        glyphs[name] = glyph([outline(shape)], box)
    for i, name in enumerate(list(glyphs)[1:]):
        names[FIRST + i] = name
    font = FontBuilder(EM, isTTF=True)
    font.setupGlyphOrder(list(glyphs))
    font.setupCharacterMap(names)
    font.setupGlyf(glyphs)
    font.setupHorizontalMetrics({n: (EM, getattr(font.font["glyf"][n], "xMin", 0) or 0) for n in glyphs})
    # A line is as high as the icon, so a box of its size holds it exactly.
    font.setupHorizontalHeader(ascent=EM, descent=0)
    font.setupNameTable({"familyName": "Planck Icons", "styleName": "Regular", "uniqueFontIdentifier": "PlanckIcons",
                         "fullName": "Planck Icons", "psName": "PlanckIcons", "version": "Version 1.000",
                         "copyright": "Copyright 2026 Planck contributors. Apache-2.0."})
    font.setupOS2(sTypoAscender=EM, sTypoDescender=0, sTypoLineGap=0, usWinAscent=EM, usWinDescent=0, sCapHeight=EM, sxHeight=EM)
    font.setupPost()
    font.font["head"].created = font.font["head"].modified = 0
    font.font.recalcTimestamp = False
    out = ROOT / "assets/fonts/PlanckIcons.otf"
    font.save(out)
    print(f"{out.relative_to(ROOT)}: {len(names)} glyphs, {out.stat().st_size} bytes")

    cases = {code: "".join(w.capitalize() for w in name.removeprefix("ui-").split("-")) for code, name in names.items()}
    lines = ["// Written by scripts/build-icon-font.py from assets/icons. Don't edit it.", "namespace planck.ui_app", "",
             "/// The glyphs of assets/fonts/PlanckIcons.otf.", "@derive(Copy, Eq, Show)", "pub enum Icon {",
             *(f"    {c}" for c in cases.values()), "}", "", "pub fn Icon.glyph(i: Icon) -> str {", "    match i {",
             *(f'        .{c} => "\\u{{{code:x}}}"' for code, c in cases.items()), "    }", "}", ""]
    (ROOT / "blood/pkg/ui_app/icons.blood").write_text("\n".join(lines))


main()
