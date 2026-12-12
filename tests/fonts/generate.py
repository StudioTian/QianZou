"""Regenerate the test fonts with fontTools. The native CI tests use the checked-in files."""
from pathlib import Path

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTCollection

directory = Path(__file__).resolve().parent
catalogue = (directory.parents[1] / "resources/zh-Hant.txt").read_text(encoding="utf-8")
characters = {ord(c) for c in catalogue if ord(c) >= 0x3000} | {ord("聲"), ord("軌")}


def polygon(points):
    pen = TTGlyphPen(None)
    if points:
        pen.moveTo(points[0])
        for point in points[1:]:
            pen.lineTo(point)
        pen.closePath()
    return pen.glyph()


def face(family, style="Regular", chinese=False, identical=False):
    fb = FontBuilder(1000, isTTF=True)
    triangle = [(80, 80), (80, 720), (720, 80)]
    square = [(80, 80), (80, 720), (720, 720), (720, 80)]
    shapes = {".notdef": polygon([]), "voice": polygon(triangle),
              "track": polygon(triangle if identical else square)}
    fb.setupGlyphOrder(list(shapes))
    cmap = {ord("A"): "voice"}
    if chinese:
        cmap.update(dict.fromkeys(characters, "voice"))
        cmap[ord("軌")] = "track"
    fb.setupCharacterMap(cmap)
    fb.setupGlyf(shapes)
    fb.setupHorizontalMetrics(dict.fromkeys(shapes, (800, 80)))
    fb.setupHorizontalHeader(ascent=800, descent=-200)
    fb.setupNameTable({"familyName": family, "styleName": style, "fullName": family + " " + style,
                       "psName": (family + "-" + style).replace(" ", "")})
    bold = style == "Bold"
    fb.setupOS2(sTypoAscender=800, sTypoDescender=-200, usWinAscent=800, usWinDescent=200,
                usWeightClass=700 if bold else 400, fsSelection=0x20 if bold else 0x40)
    fb.setupPost()
    fb.setupMaxp()
    fb.font["head"].macStyle = int(bold)
    fb.font["head"].created = fb.font["head"].modified = 2082844800
    fb.font.recalcTimestamp = False
    return fb.font


if __name__ == "__main__":
    face("QZ Identical", chinese=True, identical=True).save(directory / "identical.ttf")
    for style in ("Regular", "Bold"):
        face("QZ Drawable", style, chinese=True).save(directory / (style.lower() + ".ttf"))
    collection_dir = directory / "collection"
    collection_dir.mkdir(exist_ok=True)
    face("QZ Latin Sans").save(collection_dir / "latin.ttf")
    collection = TTCollection()
    collection.fonts = [face("QZ Collection Latin"), face("QZ Drawable", chinese=True),
                        face("QZ Drawable", "Bold", chinese=True)]
    collection.save(collection_dir / "faces.ttc")
