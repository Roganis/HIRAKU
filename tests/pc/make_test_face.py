#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# A made-up font for tests/pc/test_glyphs.c: family "HkTest Face", 'A' a filled box, U+00E9 in its
# cmap with an empty glyph (as some faces have letters they never drew), U+00E7 and U+0153 not in it.
#   make_test_face.py OUT.ttf
import sys

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen


def box(x0, y0, x1, y1):
    pen = TTGlyphPen(None)
    pen.moveTo((x0, y0))
    pen.lineTo((x0, y1))
    pen.lineTo((x1, y1))
    pen.lineTo((x1, y0))
    pen.closePath()
    return pen.glyph()


def empty():
    return TTGlyphPen(None).glyph()


fb = FontBuilder(1000, isTTF=True)
order = [".notdef", "space", "A", "eacute"]
fb.setupGlyphOrder(order)
fb.setupCharacterMap({0x20: "space", 0x41: "A", 0xE9: "eacute"})
fb.setupGlyf({".notdef": box(50, 0, 450, 700), "space": empty(), "A": box(60, 0, 540, 700), "eacute": empty()})
fb.setupHorizontalMetrics({".notdef": (500, 50), "space": (300, 0), "A": (600, 60), "eacute": (500, 0)})
fb.setupHorizontalHeader(ascent=800, descent=-200)
fb.setupNameTable({"familyName": "HkTest Face", "styleName": "Regular", "uniqueFontIdentifier": "HkTest Face Regular 1.0",
                   "fullName": "HkTest Face", "psName": "HkTestFace-Regular", "version": "Version 1.000"})
fb.setupOS2(version=4, sTypoAscender=800, sTypoDescender=-200, usWinAscent=800, usWinDescent=200, usWeightClass=400, fsSelection=0x40,
            achVendID="HKTS", ulUnicodeRange1=3, ulCodePageRange1=1)   # (Latin 1: an ANSI_CHARSET font of it is this face)
fb.setupPost()
fb.save(sys.argv[1])
