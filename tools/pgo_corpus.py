#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Write the training corpus of the profile-guided static build (tools/dev.py --config static).

The PDFs exercise what conversions of real documents run, in the ways five kinds of producer write
them: standard-14 fonts in WinAnsi, with and without /Widths (classic); embedded Type 1 fonts with
a built-in encoding or /Differences, ligatures, accents composed from two glyphs and displayed
equations in TeX's math fonts (TeX); Type 0 fonts (Identity-H, /W widths, CIDs small or large, a
ToUnicode CMap), simple and symbolic TrueType fonts, drawn bullets and check boxes, boxed tables
and tagged structure (office suites); CFF fonts placed line by line with Tm (Distiller); Type 0
fonts named by an embedded TrueType cmap instead of a ToUnicode, words placed one by one
(browsers). Across them: ToUnicode CMaps on simple fonts, literal and hex strings, TJ kerning and
word gaps without space glyphs, word and character spacing, the ' operator, relative and absolute
line moves, numbers with and without a zero before the point, headings, inline bold and italic,
raised and lowered indices, lists, footnotes with raised marks, line numbers, one and two
columns, ruled, borderless and boxed tables, charts (some dense) and diagrams of stroked and
filled paths with curves, clips, RGB, CMYK and colour-space colours and transparency, rotated
labels, running heads in form XObjects, page numbers, links, outlines, hidden text, inline images
(Flate, ASCIIHex) and image XObjects (a screenshot at a page's resolution among them), scanned
pages with and without an invisible OCR layer, nested page trees and split content streams; a
third of the files keep their objects in object streams with a cross-reference stream. The output
is the same bytes on every run and machine (fixed seeds, no dates); the default corpus must hash
to DIGEST, or the script fails: a Python or zlib that writes other bytes would train another
profile, and the binary would differ.

Usage:
  python3 tools/pgo_corpus.py [--out build/pgo] [--count 300]

The files are named pgo-000.pdf, pgo-001.pdf, ...; nothing else in the folder is touched. They are
generated material: never commit them (AGENTS.md rule 1). A change to the generator pins the new
digest it prints in DIGEST, in the same commit.
"""

from __future__ import annotations

import argparse
import hashlib
import random
import struct
import sys
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
COUNT = 300
# SHA-256 over the default corpus: each file's name, a zero byte and its bytes, in order.
DIGEST = "498fd375767f1831884d45a942727ce0ddce875b80e72ae6c4cba35749666e40"

# ---- Text ----------------------------------------------------------------------------------------

SYLLABLES = ["ra", "yo", "pen", "dor", "mi", "sta", "lu", "ver", "con", "tra", "ble", "qui", "so",
             "net", "al", "gor", "ith", "mic", "pro", "ces", "lay", "out", "ta", "ble", "col",
             "umn", "re", "port", "da", "ta", "ex", "am", "ple", "struc", "ture", "graph", "in",
             "fi", "fl", "ef", "fic", "of", "fle"]
ACCENTED = [b"caf\xe9", b"na\xefve", b"\xfcber", b"Stra\xdfe", b"r\xe9sum\xe9", b"se\xf1or",
            b"co\xf6perate", b"fa\xe7ade"]
PUNCT = [b",", b",", b";", b":", b"", b"", b"", b""]
# Advance widths in 1/1000 em by character class: an estimate for line breaking, and the widths
# the fonts declare.
NARROW, WIDE = set(b"iljtfr.,;:'!|()[] \x92\xb4\xa8\xb8`"), set(b"mwMW@\x97")


def char_width(c: int, mono: bool) -> int:
    if mono:
        return 600
    if c in NARROW:
        return 278
    if c in WIDE:
        return 833
    if 65 <= c <= 90:
        return 667
    if 48 <= c <= 57:
        return 556
    return 500


def text_width(text: bytes, size: float, mono: bool = False) -> float:
    return sum(char_width(c, mono) for c in text) * size / 1000


def word(rng: random.Random) -> bytes:
    if rng.random() < 0.03:
        return rng.choice(ACCENTED)
    if rng.random() < 0.05:
        return str(rng.randint(1, 2030)).encode()
    text = "".join(rng.choice(SYLLABLES) for _ in range(rng.randint(1, 3))).encode()
    return text + b"'s" if rng.random() < 0.02 else text


def sentence(rng: random.Random, words: int) -> bytes:
    parts = [word(rng) for _ in range(words)]
    parts[0] = parts[0][:1].upper() + parts[0][1:]
    for i in range(len(parts) - 1):
        parts[i] += rng.choice(PUNCT)
        if rng.random() < 0.015:
            parts[i] += rng.choice([b" \x96", b" \x97", b" \x85"])
    return b" ".join(parts) + rng.choice([b".", b".", b".", b"?", b"!"])


def paragraph(rng: random.Random) -> bytes:
    return b" ".join(sentence(rng, rng.randint(4, 16)) for _ in range(rng.randint(1, 5)))


def wrap(text: bytes, width: float, size: float, mono: bool = False) -> list[bytes]:
    lines, line = [], b""
    for w in text.split(b" "):
        candidate = line + b" " + w if line else w
        if line and text_width(candidate, size, mono) > width:
            lines.append(line)
            line = w
        else:
            line = candidate
    if line:
        lines.append(line)
    return lines


def literal(text: bytes) -> bytes:
    out = bytearray(b"(")
    for c in text:
        if c in b"()\\":
            out += b"\\" + bytes([c])
        elif c >= 128 or c < 32:
            out += b"\\%03o" % c
        else:
            out.append(c)
    return bytes(out + b")")


def hexstring(text: bytes) -> bytes:
    return b"<" + text.hex().upper().encode() + b">"


# Whether the document being written drops the zero before a point (.5, -.25), as files from
# PostScript often do (Document.build and serialize set it).
SHORT_NUMBERS = [False]


def num(value: float) -> bytes:
    text = f"{value:.2f}".rstrip("0").rstrip(".")
    if text == "-0":
        text = "0"
    elif SHORT_NUMBERS[0] and text.startswith(("0.", "-0.")):
        text = text.replace("0.", ".", 1)
    return text.encode()


# ---- Glyph names ---------------------------------------------------------------------------------

ASCII_NAMES = (
    "space exclam quotedbl numbersign dollar percent ampersand quotesingle parenleft parenright asterisk plus "
    "comma hyphen period slash zero one two three four five six seven eight nine colon semicolon less equal "
    "greater question at A B C D E F G H I J K L M N O P Q R S T U V W X Y Z bracketleft backslash "
    "bracketright asciicircum underscore grave a b c d e f g h i j k l m n o p q r s t u v w x y z braceleft "
    "bar braceright asciitilde").split()
# WinAnsi code -> glyph name of every code the corpus shows.
NAMES = dict(zip(range(32, 127), ASCII_NAMES))
NAMES.update({0x85: "ellipsis", 0x88: "circumflex", 0x91: "quoteleft", 0x92: "quoteright", 0x93: "quotedblleft",
              0x94: "quotedblright", 0x95: "bullet", 0x96: "endash", 0x97: "emdash", 0x98: "tilde",
              0xA7: "section", 0xA8: "dieresis", 0xA9: "copyright", 0xB0: "degree", 0xB1: "plusminus",
              0xB4: "acute", 0xB8: "cedilla", 0xD7: "multiply", 0xDF: "germandbls", 0xE7: "ccedilla",
              0xE9: "eacute", 0xEF: "idieresis", 0xF1: "ntilde", 0xF6: "odieresis", 0xFC: "udieresis"})
CODES = sorted(NAMES)
# The standard strings of CFF (Adobe TN 5176, appendix A) up to the ISOAdobe charset's last: SID = index.
CFF_STRINGS = (
    ".notdef " + " ".join(ASCII_NAMES[:7]) + " quoteright parenleft parenright asterisk plus comma hyphen "
    "period slash zero one two three four five six seven eight nine colon semicolon less equal greater "
    "question at A B C D E F G H I J K L M N O P Q R S T U V W X Y Z bracketleft backslash bracketright "
    "asciicircum underscore quoteleft a b c d e f g h i j k l m n o p q r s t u v w x y z braceleft bar "
    "braceright asciitilde exclamdown cent sterling fraction yen florin section currency quotesingle "
    "quotedblleft guillemotleft guilsinglleft guilsinglright fi fl endash dagger daggerdbl periodcentered "
    "paragraph bullet quotesinglbase quotedblbase quotedblright guillemotright ellipsis perthousand "
    "questiondown grave acute circumflex tilde macron breve dotaccent dieresis ring cedilla hungarumlaut "
    "ogonek caron emdash AE ordfeminine Lslash Oslash OE ordmasculine ae dotlessi lslash oslash oe "
    "germandbls onesuperior logicalnot mu trademark Eth onehalf plusminus Thorn onequarter divide brokenbar "
    "degree thorn threequarters twosuperior registered minus eth multiply threesuperior copyright Aacute "
    "Acircumflex Adieresis Agrave Aring Atilde Ccedilla Eacute Ecircumflex Edieresis Egrave Iacute "
    "Icircumflex Idieresis Igrave Ntilde Oacute Ocircumflex Odieresis Ograve Otilde Scaron Uacute "
    "Ucircumflex Udieresis Ugrave Yacute Ydieresis Zcaron aacute acircumflex adieresis agrave aring atilde "
    "ccedilla eacute ecircumflex edieresis egrave iacute icircumflex idieresis igrave ntilde oacute "
    "ocircumflex odieresis ograve otilde scaron uacute ucircumflex udieresis ugrave yacute ydieresis "
    "zcaron").split()
CFF_SID = {name: sid for sid, name in enumerate(CFF_STRINGS)}
# Accented letters the TeX documents compose from a base glyph and an accent glyph.
COMPOSED = {0xE9: (ord("e"), 0xB4), 0xFC: (ord("u"), 0xA8), 0xF6: (ord("o"), 0xA8), 0xEF: (ord("i"), 0xA8),
            0xF1: (ord("n"), 0x98), 0xE7: (ord("c"), 0xB8)}


def unicode_of(code: int) -> str:
    return bytes([code]).decode("cp1252")


def utf16(text: str) -> bytes:
    return text.encode("utf-16-be").hex().upper().encode()


# ---- Font programs -------------------------------------------------------------------------------

def cff_index(items: list[bytes]) -> bytes:
    if not items:
        return b"\x00\x00"
    offsets = [1]
    for item in items:
        offsets.append(offsets[-1] + len(item))
    size = 1 if offsets[-1] < 0x100 else 2 if offsets[-1] < 0x10000 else 4
    return (struct.pack(">HB", len(items), size) + b"".join(o.to_bytes(size, "big") for o in offsets)
            + b"".join(items))


def cff_program(name: bytes, codes: dict[int, str]) -> bytes:
    """A bare CFF font (FontFile3 /Type1C): .notdef and a glyph a code, a built-in encoding."""
    order = sorted(codes)
    sids = [CFF_SID[codes[c]] for c in order]
    head = bytes([1, 0, 4, 1]) + cff_index([name])
    rest = cff_index([]) + cff_index([])  # String INDEX, Global Subr INDEX
    charset = b"\x00" + b"".join(s.to_bytes(2, "big") for s in sids)
    encoding = bytes([0, len(order)]) + bytes(order)
    charstrings = cff_index([b"\x8b\x0e"] * (len(order) + 1))  # 0 endchar
    private = b"\x8b\x14"  # defaultWidthX 0

    def int5(value: int) -> bytes:
        return b"\x1d" + value.to_bytes(4, "big", signed=True)

    start = len(head) + len(cff_index([b"\0" * 29])) + len(rest)
    at_encoding = start + len(charset)
    at_charstrings = at_encoding + len(encoding)
    at_private = at_charstrings + len(charstrings)
    top = (int5(start) + b"\x0f" + int5(at_encoding) + b"\x10" + int5(at_charstrings) + b"\x11"
           + int5(len(private)) + int5(at_private) + b"\x12")
    return head + cff_index([top]) + rest + charset + encoding + charstrings + private


def type1_program(name: bytes, codes: dict[int, str], rng: random.Random) -> tuple[bytes, bytes, bytes]:
    """A Type 1 font program's three parts: the clear text with its built-in encoding, the eexec
    part (bytes no conversion decrypts) and the trailer of zeros."""
    clear = (b"%!PS-AdobeFont-1.0: " + name + b" 001.001\n12 dict begin\n/FontName /" + name + b" def\n"
             b"/PaintType 0 def\n/FontType 1 def\n/FontMatrix [0.001 0 0 0.001 0 0] readonly def\n"
             b"/Encoding 256 array\n0 1 255 {1 index exch /.notdef put} for\n"
             + b"".join(b"dup %d /%s put\n" % (c, codes[c].encode()) for c in sorted(codes))
             + b"readonly def\n/FontBBox {-40 -250 1009 750} readonly def\ncurrentdict end\ncurrentfile eexec\n")
    binary = bytes(rng.getrandbits(8) for _ in range(rng.randint(600, 1600)))
    trailer = (b"0" * 64 + b"\n") * 8 + b"cleartomark\n"
    return clear, binary, trailer


def sfnt(tables: dict[bytes, bytes]) -> bytes:
    tags = sorted(tables)
    selector = len(tags).bit_length() - 1
    search = (1 << selector) * 16
    out = struct.pack(">IHHHH", 0x00010000, len(tags), search, selector, len(tags) * 16 - search)
    body = b""
    for tag in tags:
        data = tables[tag] + b"\0" * (-len(tables[tag]) % 4)
        check = sum(struct.unpack(f">{len(data) // 4}I", data)) & 0xFFFFFFFF
        out += tag + struct.pack(">III", check, 12 + 16 * len(tags) + len(body), len(tables[tag]))
        body += data
    return out + body


def cmap_format4(mapping: dict[int, int]) -> bytes:
    segments = [(c, c, (mapping[c] - c) & 0xFFFF) for c in sorted(mapping)] + [(0xFFFF, 0xFFFF, 1)]
    count = len(segments)
    selector = count.bit_length() - 1
    search = 2 * (1 << selector)
    arrays = (b"".join(struct.pack(">H", s[1]) for s in segments) + b"\0\0"
              + b"".join(struct.pack(">H", s[0]) for s in segments)
              + b"".join(struct.pack(">H", s[2]) for s in segments) + b"\0\0" * count)
    return struct.pack(">HHHHHHH", 4, 14 + len(arrays), 0, 2 * count, search, selector, 2 * count - search) + arrays


def truetype_program(unicodes: list[int], names: list[str], platform_encoding: int) -> bytes:
    """A TrueType program without outlines: glyph i + 1 for unicodes[i] in a (3, platform_encoding)
    format 4 cmap (encoding 0, symbolic: the code at 0xF000 + code), 'post' format 2 names."""
    glyphs = len(unicodes) + 1
    cmap_codes = {u: g for g, u in enumerate(unicodes, 1)}
    sub = cmap_format4(cmap_codes)
    cmap = struct.pack(">HHHHI", 0, 1, 3, platform_encoding, 12) + sub
    post = (struct.pack(">IIhhIIIII", 0x00020000, 0, -100, 50, 0, 0, 0, 0, 0) + struct.pack(">H", glyphs)
            + struct.pack(">H", 0) + b"".join(struct.pack(">H", 258 + i) for i in range(len(names)))
            + b"".join(bytes([len(n)]) + n.encode() for n in names))
    head = struct.pack(">IIIIHHQQhhhhHHhhh", 0x00010000, 0x00010000, 0, 0x5F0F3CF5, 0, 1000, 0, 0,
                       -40, -250, 1009, 750, 0, 8, 2, 0, 0)
    hhea = struct.pack(">IhhhHhhhhhhhhhhhH", 0x00010000, 905, -212, 33, 1000, 0, 0, 1000, 1, 0, 0,
                       0, 0, 0, 0, 0, glyphs)
    tables = {b"cmap": cmap, b"glyf": b"", b"head": head, b"hhea": hhea,
              b"hmtx": b"".join(struct.pack(">Hh", 500, 0) for _ in range(glyphs)),
              b"loca": b"\0\0" * (glyphs + 1), b"maxp": struct.pack(">IH", 0x00005000, glyphs), b"post": post}
    return sfnt(tables)


# ---- Fonts ---------------------------------------------------------------------------------------

def subset_tag(rng: random.Random) -> bytes:
    return bytes(rng.choice(b"ABCDEFGHIJKLMNOPQRSTUVWXYZ") for _ in range(6)) + b"+"


def widths(first: int, last: int, width) -> bytes:
    return b" ".join(b"%d" % width(c) for c in range(first, last + 1))


def descriptor(w: "Writer", name: bytes, flags: int, program: bytes = b"") -> int:
    return w.add(b"<</Type /FontDescriptor /FontName /%s /Flags %d /FontBBox [-40 -250 1009 750] /ItalicAngle 0 "
                 b"/Ascent 750 /Descent -250 /CapHeight 683 /XHeight 431 /StemV 80%s>>" % (name, flags, program))


# Glyph name -> text, for the ToUnicode CMaps of simple fonts.
NAME_TEXT = {name: unicode_of(code) for code, name in NAMES.items()}
NAME_TEXT.update({"fi": "fi", "fl": "fl", "quotesingle": "'", "grave": "`"})


def tounicode(pairs: list[tuple[int, str]], two_byte: bool) -> bytes:
    """A ToUnicode CMap of (code, text) pairs in code order: bfrange for runs whose one-character
    texts run too (an array of texts for one in three of the other runs of three), bfchar for the
    rest."""
    code = b"%04X" if two_byte else b"%02X"
    chars, ranges, i = [], [], 0
    while i < len(pairs):
        j = i
        while (j + 1 < len(pairs) and pairs[j + 1][0] == pairs[j][0] + 1 and len(pairs[j][1]) == 1
               and len(pairs[j + 1][1]) == 1 and ord(pairs[j + 1][1]) == ord(pairs[j][1]) + 1):
            j += 1
        first = pairs[i][0]
        if j > i:
            ranges.append(b"<%s> <%s> <%s>" % (code % first, code % pairs[j][0], utf16(pairs[i][1])))
        elif i % 3 == 0 and i + 2 < len(pairs) and pairs[i + 2][0] == first + 2:
            texts = b" ".join(b"<%s>" % utf16(t) for _, t in pairs[i:i + 3])
            ranges.append(b"<%s> <%s> [%s]" % (code % first, code % (first + 2), texts))
            j = i + 2
        else:
            chars.append(b"<%s> <%s>" % (code % first, utf16(pairs[i][1])))
        i = j + 1
    space = b"<0000> <FFFF>" if two_byte else b"<00> <FF>"
    out = [b"/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CIDSystemInfo << /Registry (Adobe) "
           b"/Ordering (UCS) /Supplement 0 >> def\n/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n"
           b"1 begincodespacerange\n" + space + b"\nendcodespacerange"]
    for k in range(0, len(chars), 100):
        part = chars[k:k + 100]
        out.append(b"%d beginbfchar\n%s\nendbfchar" % (len(part), b"\n".join(part)))
    for k in range(0, len(ranges), 100):
        part = ranges[k:k + 100]
        out.append(b"%d beginbfrange\n%s\nendbfrange" % (len(part), b"\n".join(part)))
    out.append(b"endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n")
    return b"\n".join(out)


def simple_tounicode(w: "Writer", codes: dict[int, str], wanted: bool) -> bytes:
    """A simple font's /ToUnicode entry for its code -> glyph name map, or nothing."""
    if not wanted:
        return b""
    pairs = sorted((c, NAME_TEXT[name]) for c, name in codes.items())
    return b" /ToUnicode %d 0 R" % w.stream(b"", tounicode(pairs, False), True)


class Font:
    """A font resource of a document: how a text of WinAnsi bytes shows with it, and its objects."""

    two_byte = False

    def __init__(self, base: bytes, mono: bool, rng: random.Random):
        self.base, self.mono, self.rng = base, mono, rng

    def encode(self, text: bytes) -> bytes:
        return text

    def token(self, text: bytes, hexed: bool) -> bytes:
        data = self.encode(text)
        return hexstring(data) if hexed or self.two_byte else literal(data)

    def width(self, c: int) -> int:
        return char_width(c, self.mono) if c in NAMES else 0

    def write(self, w: "Writer") -> int:
        raise NotImplementedError


class StandardFont(Font):
    def __init__(self, base: bytes, mono: bool, rng: random.Random, with_widths: bool):
        super().__init__(base, mono, rng)
        self.with_widths = with_widths

    def write(self, w: "Writer") -> int:
        entry = b"<</Type /Font /Subtype /Type1 /BaseFont /%s /Encoding /WinAnsiEncoding" % self.base
        if self.with_widths:
            entry += b" /FirstChar 32 /LastChar 255 /Widths [%s]" % widths(32, 255, self.width)
        return w.add(entry + b">>")


class Type1Font(Font):
    """An embedded Type 1 font as TeX writes it: the codes named by the program's built-in encoding
    (OT1's ligatures and quotes) or by /Differences over it."""

    def __init__(self, base: bytes, mono: bool, rng: random.Random, differences: bool, with_tounicode: bool):
        super().__init__(subset_tag(rng) + base, mono, rng)
        self.differences, self.with_tounicode = differences, with_tounicode

    def encode(self, text: bytes) -> bytes:
        return text if self.mono else text.replace(b"fi", b"\x0c").replace(b"fl", b"\x0d")

    def width(self, c: int) -> int:
        return 556 if c in (12, 13) and not self.mono else super().width(c)

    def write(self, w: "Writer") -> int:
        codes = dict(NAMES)
        codes.update({0x27: "quoteright", 0x60: "quoteleft"})
        if not self.mono:
            codes.update({12: "fi", 13: "fl"})
        clear, binary, trailer = type1_program(self.base, codes, self.rng)
        program = w.stream(b"/Length1 %d /Length2 %d /Length3 %d" % (len(clear), len(binary), len(trailer)),
                           clear + binary + trailer, True)
        desc = descriptor(w, self.base, 4, b" /FontFile %d 0 R" % program)
        entry = (b"<</Type /Font /Subtype /Type1 /BaseFont /%s /FirstChar 0 /LastChar 255 /Widths [%s] "
                 b"/FontDescriptor %d 0 R" % (self.base, widths(0, 255, self.width), desc))
        if self.differences:
            entry += b" /Encoding <</Type /Encoding /Differences [12 /fi /fl 39 /quoteright 96 /quoteleft]>>"
        return w.add(entry + simple_tounicode(w, codes, self.with_tounicode) + b">>")


# Codes and glyph names of TeX's math fonts, as their AFMs name them: math italic (OML: Greek,
# letters), symbols (OMS) and extension (OMX: large operators and delimiters).
MATH_ITALIC = {0x0B: "alpha", 0x0C: "beta", 0x0D: "gamma", 0x0E: "delta", 0x15: "lambda", 0x19: "pi",
               0x1B: "sigma", **{c: chr(c) for c in range(0x41, 0x5B)}, **{c: chr(c) for c in range(0x61, 0x7B)}}
MATH_SYMBOL = {0x00: "minus", 0x02: "multiply", 0x06: "plusminus", 0x14: "lessequal", 0x15: "greaterequal",
               0x21: "arrowright", 0x31: "infinity", 0x32: "element"}
MATH_EXTENSION = {0x00: "parenleftbig", 0x01: "parenrightbig", 0x50: "summationtext", 0x58: "summationdisplay",
                  0x5A: "integraldisplay"}


class MathFont(Font):
    """A TeX math font embedded as Type 1 with its built-in encoding and no ToUnicode, as pdfTeX
    writes cmmi10, cmsy10 and cmex10."""

    def __init__(self, base: bytes, codes: dict[int, str], rng: random.Random):
        super().__init__(subset_tag(rng) + base, False, rng)
        self.codes = codes

    def width(self, c: int) -> int:
        return 600 if c in self.codes else 0

    def write(self, w: "Writer") -> int:
        clear, binary, trailer = type1_program(self.base, self.codes, self.rng)
        program = w.stream(b"/Length1 %d /Length2 %d /Length3 %d" % (len(clear), len(binary), len(trailer)),
                           clear + binary + trailer, True)
        desc = descriptor(w, self.base, 4, b" /FontFile %d 0 R" % program)
        return w.add(b"<</Type /Font /Subtype /Type1 /BaseFont /%s /FirstChar 0 /LastChar 127 /Widths [%s] "
                     b"/FontDescriptor %d 0 R>>" % (self.base, widths(0, 127, self.width), desc))


class CffFont(Font):
    """A CFF font (FontFile3 /Type1C): named by the program's built-in encoding, or WinAnsi."""

    def __init__(self, base: bytes, mono: bool, rng: random.Random, builtin: bool, with_tounicode: bool):
        super().__init__(subset_tag(rng) + base, mono, rng)
        self.builtin, self.with_tounicode = builtin, with_tounicode

    def write(self, w: "Writer") -> int:
        codes = {c: NAMES[c] for c in CODES}
        program = w.stream(b"/Subtype /Type1C", cff_program(self.base, codes), True)
        desc = descriptor(w, self.base, 4 if self.builtin else 32, b" /FontFile3 %d 0 R" % program)
        entry = (b"<</Type /Font /Subtype /Type1 /BaseFont /%s /FirstChar 32 /LastChar 255 /Widths [%s] "
                 b"/FontDescriptor %d 0 R" % (self.base, widths(32, 255, self.width), desc))
        if not self.builtin:
            entry += b" /Encoding /WinAnsiEncoding"
        return w.add(entry + simple_tounicode(w, codes, self.with_tounicode) + b">>")


class TrueTypeFont(Font):
    """A simple TrueType font in WinAnsi with its program, as older office suites write it."""

    def __init__(self, base: bytes, mono: bool, rng: random.Random, with_tounicode: bool):
        super().__init__(subset_tag(rng) + base, mono, rng)
        self.with_tounicode = with_tounicode

    def write(self, w: "Writer") -> int:
        program = truetype_program([ord(unicode_of(c)) for c in CODES], [NAMES[c] for c in CODES], 1)
        file = w.stream(b"/Length1 %d" % len(program), program, True)
        desc = descriptor(w, self.base, 32, b" /FontFile2 %d 0 R" % file)
        entry = (b"<</Type /Font /Subtype /TrueType /BaseFont /%s /FirstChar 32 /LastChar 255 /Widths [%s] "
                 b"/Encoding /WinAnsiEncoding /FontDescriptor %d 0 R" % (self.base, widths(32, 255, self.width), desc))
        return w.add(entry + simple_tounicode(w, {c: NAMES[c] for c in CODES}, self.with_tounicode) + b">>")


class SymbolFont(Font):
    """The Symbol font of office suites' bullets: symbolic TrueType, codes through its (3, 0) cmap."""

    def __init__(self, rng: random.Random):
        super().__init__(b"Symbol", False, rng)

    def width(self, c: int) -> int:
        return 460

    def write(self, w: "Writer") -> int:
        program = truetype_program([0xF0B7, 0xF0A7], ["bullet", "uni25AA"], 0)
        file = w.stream(b"/Length1 %d" % len(program), program, True)
        desc = descriptor(w, self.base, 4, b" /FontFile2 %d 0 R" % file)
        return w.add(b"<</Type /Font /Subtype /TrueType /BaseFont /Symbol /FirstChar 167 /LastChar 183 /Widths [%s] "
                     b"/FontDescriptor %d 0 R>>" % (widths(167, 183, self.width), desc))


class Type0Font(Font):
    """A Type 0 font with Identity-H: two-byte CIDs grouped as a subset's glyphs are, /W widths, and
    the text from a ToUnicode CMap (some with a ligature) or from an embedded TrueType's cmap."""

    two_byte = True
    GROUPS = [[32], list(range(48, 58)), list(range(65, 91)), list(range(97, 123)),
              [c for c in CODES if c < 48 and c != 32] + [c for c in CODES if 57 < c < 65 or 90 < c < 97 or 122 < c]]

    def __init__(self, base: bytes, mono: bool, rng: random.Random, tounicode: bool):
        super().__init__(subset_tag(rng) + base, mono, rng)
        self.tounicode = tounicode
        self.cids: dict[int, int] = {}
        # Small CIDs as a subset renumbers them, or a whole font's glyph ids.
        large = rng.random() < 0.5
        cid = rng.randint(300, 3000) if large else rng.randint(1, 40)
        for group in self.GROUPS:
            cid += rng.randint(0, 150 if large else 12)
            for c in group:
                self.cids[c] = cid
                cid += 1
        self.ligature = cid + 2 if tounicode and not mono and rng.random() < 0.5 else 0

    def encode(self, text: bytes) -> bytes:
        out = bytearray()
        i = 0
        while i < len(text):
            if self.ligature and text[i:i + 2] == b"fi":
                out += self.ligature.to_bytes(2, "big")
                i += 2
                continue
            out += self.cids[text[i]].to_bytes(2, "big")
            i += 1
        return bytes(out)

    def write(self, w: "Writer") -> int:
        by_cid = sorted((cid, c) for c, cid in self.cids.items())
        # /W: a run of one width as `first last w`, the others as `first [w ...]`.
        items, i = [], 0
        while i < len(by_cid):
            j = i
            while j + 1 < len(by_cid) and by_cid[j + 1][0] == by_cid[j][0] + 1:
                j += 1
            run = [self.width(c) for _, c in by_cid[i:j + 1]]
            if len(run) > 3 and len(set(run)) == 1:
                items.append(b"%d %d %d" % (by_cid[i][0], by_cid[j][0], run[0]))
            else:
                items.append(b"%d [%s]" % (by_cid[i][0], b" ".join(b"%d" % x for x in run)))
            i = j + 1
        if self.ligature:
            items.append(b"%d [556]" % self.ligature)
        program = b""
        if not self.tounicode:
            gids = [0] * (by_cid[-1][0] + 1)
            unicodes = [ord(unicode_of(c)) for _, c in by_cid]
            # CIDToGIDMap: CID -> glyph i + 1 of the program, whose cmap names it.
            for g, (cid, _) in enumerate(by_cid, 1):
                gids[cid] = g
            data = truetype_program(unicodes, [NAMES[c] for _, c in by_cid], 1)
            program = b" /FontFile2 %d 0 R" % w.stream(b"/Length1 %d" % len(data), data, True)
            cid_to_gid = b"%d 0 R" % w.stream(b"", b"".join(g.to_bytes(2, "big") for g in gids), True)
        else:
            cid_to_gid = b"/Identity"
        desc = descriptor(w, self.base, 32, program)
        cid_font = w.add(b"<</Type /Font /Subtype /CIDFontType2 /BaseFont /%s /CIDSystemInfo <</Registry (Adobe) "
                         b"/Ordering (Identity) /Supplement 0>> /FontDescriptor %d 0 R /DW 1000 /W [%s] "
                         b"/CIDToGIDMap %s>>" % (self.base, desc, b" ".join(items), cid_to_gid))
        entry = (b"<</Type /Font /Subtype /Type0 /BaseFont /%s /Encoding /Identity-H /DescendantFonts [%d 0 R]"
                 % (self.base, cid_font))
        if self.tounicode:
            pairs = [(cid, unicode_of(c)) for cid, c in by_cid] + ([(self.ligature, "fi")] if self.ligature else [])
            entry += b" /ToUnicode %d 0 R" % w.stream(b"", tounicode(sorted(pairs), True), True)
        return w.add(entry + b">>")


# The fonts F1 to F7 play: serif, serif bold, sans, sans bold, serif italic, mono, sans italic.
FAMILIES = {
    "classic": [b"Times-Roman", b"Times-Bold", b"Helvetica", b"Helvetica-Bold", b"Times-Italic", b"Courier",
                b"Helvetica-Oblique"],
    "tex": [b"LMRoman10-Regular", b"LMRoman10-Bold", b"LMSans10-Regular", b"LMSans10-Bold", b"LMRoman10-Italic",
            b"LMMono10-Regular", b"LMSans10-Oblique"],
    "office": [b"TimesNewRomanPSMT", b"TimesNewRomanPS-BoldMT", b"ArialMT", b"Arial-BoldMT",
               b"TimesNewRomanPS-ItalicMT", b"CourierNewPSMT", b"Arial-ItalicMT"],
    "distiller": [b"MinionPro-Regular", b"MinionPro-Bold", b"MyriadPro-Regular", b"MyriadPro-Bold", b"MinionPro-It",
                  b"CourierStd", b"MyriadPro-It"],
    "browser": [b"NotoSerif-Regular", b"NotoSerif-Bold", b"Roboto-Regular", b"Roboto-Bold", b"NotoSerif-Italic",
                b"RobotoMono-Regular", b"Roboto-Italic"],
}


def make_fonts(profile: str, rng: random.Random, style: dict) -> dict[bytes, Font]:
    fonts: dict[bytes, Font] = {}
    simple_tt = profile == "office" and rng.random() < 0.3
    for n, base in enumerate(FAMILIES[profile], 1):
        mono = n == 6
        if profile == "classic":
            font: Font = StandardFont(base, mono, rng, style["widths"])
        elif profile == "tex":
            font = Type1Font(base, mono, rng, rng.random() < 0.5, rng.random() < 0.4)
        elif profile == "distiller":
            font = CffFont(base, mono, rng, rng.random() < 0.5, rng.random() < 0.5)
        elif simple_tt or (profile == "office" and mono):
            font = TrueTypeFont(base, mono, rng, rng.random() < 0.5)
        else:
            font = Type0Font(base, mono, rng, profile == "office" or rng.random() < 0.5)
        fonts[b"F%d" % n] = font
    if profile == "office":
        fonts[b"F8"] = SymbolFont(rng)
    if profile == "tex":
        fonts[b"F9"] = MathFont(b"CMMI10", MATH_ITALIC, rng)
        fonts[b"F10"] = MathFont(b"CMSY10", MATH_SYMBOL, rng)
        fonts[b"F11"] = MathFont(b"CMEX10", MATH_EXTENSION, rng)
    return fonts


# ---- Pages ---------------------------------------------------------------------------------------

class Element:
    """A structure element of a tagged document: kids are elements and (page, MCID) pairs."""

    def __init__(self, tag: bytes, parent: "Element | None"):
        self.tag, self.parent, self.kids = tag, parent, []
        self.number = 0
        if parent is not None:
            parent.kids.append(self)


class Page:
    def __init__(self, doc: "Document", index: int):
        self.doc, self.index = doc, index
        self.rng, self.style, self.fonts = doc.rng, doc.style, doc.fonts
        self.ops: list[bytes] = []
        self.uses_image = self.uses_gs = self.uses_form = self.uses_scan = self.uses_screenshot = False
        self.marks: list[Element] = []  # the element of each MCID
        self.baselines: list[float] = []  # of body lines, for line numbers
        self.links: list[tuple[bytes, bytes]] = []  # (rect, target)
        self.note = b""

    def begin(self, element: Element | None) -> None:
        if element is not None:
            self.ops.append(b"/%s <</MCID %d>> BDC" % (element.tag, len(self.marks)))
            element.kids.append((self, len(self.marks)))
            self.marks.append(element)

    def end(self, element: Element | None) -> None:
        if element is not None:
            self.ops.append(b"EMC")

    def artifact(self, op: bytes) -> bytes:
        return b"/Artifact <</Type /Pagination>> BDC\n" + op + b"\nEMC" if self.doc.tagged else op

    def items(self, font: bytes, text: bytes) -> list:
        """`text` as TJ items, strings and numbers, in the document's string style."""
        f = self.fonts[font]
        style = self.style
        out: list = []
        for i, w in enumerate(text.split(b" ")):
            if i:
                out.append(-250 - self.rng.choice((0, 0, 10, 30)) if style["nospace"] else b" ")
            if style["strings"] == "kern" and len(w) > 3 and self.rng.random() < 0.6:
                cut = self.rng.randint(1, len(w) - 1)
                out += [w[:cut], -self.rng.choice((10, 15, 20, 30)), w[cut:]]
            else:
                out.append(w)
        if style["compose"] and not f.two_byte:
            composed: list = []
            for item in out:
                if not isinstance(item, bytes):
                    composed.append(item)
                    continue
                start = 0
                for k, c in enumerate(item):
                    if c in COMPOSED:
                        base, accent = COMPOSED[c]
                        wb, wa = f.width(base), f.width(accent)
                        if style["accent_first"]:  # moved over the base's middle, then back to its start
                            composed += [item[start:k], -(wb - wa) / 2, bytes([accent]), (wb + wa) / 2, bytes([base])]
                        else:
                            composed += [item[start:k] + bytes([base]), (wb + wa) / 2, bytes([accent]), -(wb - wa) / 2]
                        start = k + 1
                composed.append(item[start:])
            out = composed
        merged: list = []
        for item in out:
            if isinstance(item, bytes) and merged and isinstance(merged[-1], bytes):
                merged[-1] += item
            elif not isinstance(item, bytes) or item:
                merged.append(item)
        return merged

    def show(self, font: bytes, text: bytes, operator: bytes = b"Tj") -> bytes:
        """One text-showing operator for a line, in the document's string style."""
        f = self.fonts[font]
        mode = self.style["strings"]
        if mode == "mixed":
            mode = self.rng.choice(("literal", "hex", "kern"))
        hexed = mode == "hex"
        items = self.items(font, text)
        if len(items) == 1 and isinstance(items[0], bytes):
            return f.token(items[0], hexed) + b" " + operator
        array = b"[" + b" ".join(f.token(x, hexed) if isinstance(x, bytes) else num(x) for x in items) + b"] TJ"
        return array if operator == b"Tj" else b"T* " + array

    def line(self, font: bytes, size: float, x: float, y: float, text: bytes, element: Element | None = None) -> None:
        self.begin(element)
        if self.style["position"] == "td":
            self.ops.append(b"BT /%s %s Tf %s %s Td %s ET" % (font, num(size), num(x), num(y), self.show(font, text)))
        else:
            self.ops.append(b"BT /%s %s Tf 1 0 0 1 %s %s Tm %s ET" % (font, num(size), num(x), num(y), self.show(font, text)))
        self.end(element)

    def inline_styles(self, font: bytes, size: float, text: bytes) -> list[bytes]:
        """A line with a few words in bold or italic between the rest: its operators."""
        words = text.split(b" ")
        a = self.rng.randint(1, len(words) - 3)
        b = a + self.rng.randint(1, 2)
        other = self.rng.choice([b"F2", b"F5"]) if font == b"F1" else b"F4"
        parts = [(font, b" ".join(words[:a]) + b" "), (other, b" ".join(words[a:b]) + b" "), (font, b" ".join(words[b:]))]
        ops = []
        for k, (fn, part) in enumerate(parts):
            if k:
                ops.append(b"/%s %s Tf" % (fn, num(size)))
            ops.append(self.show(fn, part))
        return ops

    def text_block(self, font: bytes, size: float, x: float, y: float, lines: list[bytes], leading: float,
                   justify: float = 0.0, element: Element | None = None, body: bool = False, mark: bytes = b"",
                   spacing: float = 0.0, scale: float = 0.0) -> None:
        """A block of lines from (x, y) down, placed as the document's producer places them."""
        f = self.fonts[font]
        style = self.style
        position = style["position"]
        self.begin(element)
        ops = [b"BT /%s %s Tf" % (font, num(size))]
        if spacing:
            ops.append(b"%s Tc" % num(spacing))
        if scale:
            ops.append(b"%s Tz" % num(scale))
        if position == "td":
            ops.append(b"%s TL %s %s Td" % (num(leading), num(x), num(y)))
        elif position == "tdrel":
            ops.append(b"%s %s Td" % (num(x), num(y)))
        for i, text in enumerate(lines):
            ly = y - i * leading
            if body:
                self.baselines.append(ly)
            last = i == len(lines) - 1
            if position == "words":
                wx = x
                for w in text.split(b" "):
                    ops.append(b"1 0 0 1 %s %s Tm %s Tj" % (num(wx), num(ly), f.token(w, False)))
                    wx += (sum(f.width(c) for c in w) + f.width(32)) * size / 1000
                continue
            if position == "tm":
                ops.append(b"1 0 0 1 %s %s Tm" % (num(x), num(ly)))
            elif position == "tdrel":
                if i:
                    ops.append(b"0 %s Td" % num(-leading))
            elif i:
                if not f.two_byte and self.rng.random() < 0.2:
                    ops.append(self.show(font, text, b"'"))
                    continue
                ops.append(b"T*")
            if justify and not f.two_byte and not style["nospace"]:
                spaces = text.count(b" ")
                tw = (justify - text_width(text, size)) / spaces if spaces and not last else 0
                ops.append(b"%s Tw" % num(min(max(tw, 0), size * 0.6)))
            if style["inline"] and len(text.split(b" ")) > 5 and self.rng.random() < 0.12:
                ops += self.inline_styles(font, size, text)
            else:
                ops.append(self.show(font, text))
            if style["formulas"] and self.rng.random() < 0.04:
                # A lowered index after the line's last word, as in H2O.
                ops.append(b"/%s %s Tf %s Ts %s Tj 0 Ts /%s %s Tf" % (font, num(size * 0.7), num(-size * 0.25),
                                                                     f.token(b"2", False), font, num(size)))
        if mark:
            ops.append(b"/%s %s Tf %s Ts %s Tj 0 Ts" % (font, num(size * 0.6), num(size * 0.35), f.token(mark, False)))
        if spacing:
            ops.append(b"0 Tc")
        if scale:
            ops.append(b"100 Tz")
        ops.append(b"ET")
        self.ops.append(b"\n".join(ops))
        self.end(element)

    def rule(self, x0: float, y0: float, x1: float, y1: float, width: float = 0.5) -> None:
        self.ops.append(b"%s w %s %s m %s %s l S" % (num(width), num(x0), num(y0), num(x1), num(y1)))

    def circle(self, x: float, y: float, r: float, paint: bytes) -> bytes:
        k = 0.5523 * r
        return (b"%s %s m %s %s %s %s %s %s c %s %s %s %s %s %s c %s %s %s %s %s %s c %s %s %s %s %s %s c %s"
                % (tuple(num(v) for v in (x + r, y, x + r, y + k, x + k, y + r, x, y + r, x - k, y + r, x - r, y + k,
                                          x - r, y, x - r, y - k, x - k, y - r, x, y - r, x + k, y - r, x + r, y - k,
                                          x + r, y)) + (paint,)))

    def bullet(self, kind: str, x: float, y: float, size: float, n: int) -> None:
        """A list item's mark, its top at baseline y + size * 0.7."""
        if kind == "char":
            self.line(b"F1", size, x, y, b"\x95")
        elif kind == "dash":
            self.line(b"F1", size, x, y, b"\x96")
        elif kind == "symbol":
            self.ops.append(b"BT /F8 %s Tf %s %s Td (\\267) Tj ET" % (num(size), num(x), num(y)))
        elif kind == "disc":
            self.ops.append(self.circle(x + 2, y + size * 0.3, size * 0.17, b"f"))
        elif kind == "square":
            self.ops.append(b"%s %s %s %s re f" % (num(x), num(y + size * 0.15), num(size * 0.32), num(size * 0.32)))
        else:  # a check box, every other one checked
            s = size * 0.75
            self.ops.append(b"0.6 w %s %s %s %s re S" % (num(x), num(y - 1), num(s), num(s)))
            if n % 2:
                self.ops.append(b"1 w %s %s m %s %s l %s %s l S" % (num(x + s * 0.2), num(y - 1 + s * 0.5),
                                                                    num(x + s * 0.42), num(y - 1 + s * 0.2),
                                                                    num(x + s * 0.85), num(y - 1 + s * 0.85)))

    def inline_image(self, x: float, y: float, w: float, h: float) -> None:
        cols, rows = self.rng.choice([(8, 8), (16, 12), (24, 24)])
        gray = self.rng.random() < 0.5
        channels = 1 if gray else 3
        data = bytes((r * 13 + c * 7 + k * 50) & 255 for r in range(rows) for c in range(cols) for k in range(channels))
        if self.rng.random() < 0.5:
            filt, data = b"/F /Fl", zlib.compress(data, 9)
        else:
            filt, data = b"/F /AHx", data.hex().encode() + b">"
        cs = b"/G" if gray else b"/RGB"
        self.ops.append(b"q %s 0 0 %s %s %s cm BI /W %d /H %d /CS %s /BPC 8 %s ID\n" %
                        (num(w), num(h), num(x), num(y), cols, rows, cs, filt) + data + b"\nEI Q")

    def xobject_image(self, x: float, y: float, w: float, h: float, screenshot: bool = False) -> None:
        """The document's small image (Im1), or its screenshot (Im3) at a page's resolution."""
        if screenshot:
            self.uses_screenshot = True
        else:
            self.uses_image = True
        self.ops.append(b"q %s 0 0 %s %s %s cm /%s Do Q" % (num(w), num(h), num(x), num(y), b"Im3" if screenshot else b"Im1"))

    def fill_rect(self, x: float, y: float, w: float, h: float) -> None:
        shade = num(0.85 + 0.1 * self.rng.random())
        self.ops.append(b"q %s %s %s rg %s %s %s %s re f Q" % (shade, shade, num(0.9), num(x), num(y), num(w), num(h)))

    def label(self, x: float, y: float, text: bytes, size: float = 6.5, rotated: bool = False) -> bytes:
        f = self.fonts[b"F3"]
        matrix = b"0 1 -1 0" if rotated else b"1 0 0 1"
        return b"BT /F3 %s Tf %s %s %s Tm %s Tj ET" % (num(size), matrix, num(x), num(y), f.token(text, False))

    def colour(self, rgb: tuple[float, float, float], stroke: bool = False) -> bytes:
        """Set a colour as the document's producer does: rg, a colour space and sc or scn, or CMYK."""
        r, g, b = rgb
        mode = self.style["colours"]
        if mode == "cmyk":
            k = 1 - max(rgb)
            c, m, y = ((1 - v - k) / (1 - k) if k < 1 else 0 for v in rgb)
            return b"%s %s %s %s %s" % (num(c), num(m), num(y), num(k), b"K" if stroke else b"k")
        if mode in ("sc", "scn"):
            op = mode.upper().encode() if stroke else mode.encode()
            return b"/DeviceRGB %s %s %s %s %s" % (b"CS" if stroke else b"cs", num(r), num(g), num(b), op)
        return b"%s %s %s %s" % (num(r), num(g), num(b), b"RG" if stroke else b"rg")

    def chart(self, x: float, y: float, w: float, h: float, element: Element | None) -> None:
        """A bar, line or dense chart: axes, ticks and grid, bars or lines with markers, labels, a
        legend."""
        rng = self.rng
        self.begin(element)
        ops = [b"q"]
        if rng.random() < 0.5:
            ops.append(b"%s %s %s %s re W n" % (num(x - 30), num(y - 20), num(w + 40), num(h + 30)))
        if rng.random() < 0.3:
            self.uses_gs = True
            ops.append(b"/GS1 gs")
        kind = rng.choice(["bars", "lines", "dense"])
        ox, oy = x + 28, y + 14
        pw, ph = w - 36, h - 24
        ops.append(b"0.8 G 0.3 w [2 2] 0 d")
        ticks = rng.randint(12, 24) if kind == "dense" else rng.randint(3, 6)
        for t in range(1, ticks + 1):
            ty = oy + ph * t / ticks
            ops.append(b"%s %s m %s %s l S" % (num(ox), num(ty), num(ox + pw), num(ty)))
            if kind == "dense":
                tx = ox + pw * t / ticks
                ops.append(b"%s %s m %s %s l S" % (num(tx), num(oy), num(tx), num(oy + ph)))
        ops.append(b"[] 0 d 0 G 0.6 w %s %s m %s %s l %s %s l S" % (num(ox), num(oy + ph), num(ox), num(oy),
                                                                   num(ox + pw), num(oy)))
        for t in range(0, ticks + 1, 1 if ticks < 10 else 4):
            ty = oy + ph * t / ticks
            ops.append(b"%s %s m %s %s l S" % (num(ox - 3), num(ty), num(ox), num(ty)))
            ops.append(self.label(ox - 20, ty - 2, b"%d" % (t * rng.choice((5, 10, 20, 25)))))
        series = rng.randint(1, 3)
        points = rng.randint(40, 120) if kind == "dense" else rng.randint(4, 10)
        colours = [(rng.random() * 0.8, rng.random() * 0.8, rng.random() * 0.8) for _ in range(series)]
        if kind == "bars":
            bw = pw / (points * (series + 1))
            for p in range(points):
                for s in range(series):
                    bh = ph * (0.1 + 0.85 * rng.random())
                    ops.append(self.colour(colours[s]) + b" %s %s %s %s re f" % (
                        num(ox + bw * (p * (series + 1) + s + 0.5)), num(oy), num(bw), num(bh)))
        else:
            for s in range(series):
                ys = [oy + ph * (0.1 + 0.85 * rng.random()) for _ in range(points)]
                xs = [ox + pw * (p + 0.5) / points for p in range(points)]
                path = b"%s %s m " % (num(xs[0]), num(ys[0])) + b" ".join(
                    b"%s %s l" % (num(px), num(py)) for px, py in zip(xs[1:], ys[1:]))
                ops.append(self.colour(colours[s], True) + b" 1.2 w 1 j %s S" % path)
                if kind == "lines":
                    ops.append(self.colour(colours[s]))
                    ops += [self.circle(px, py, 1.6, b"f") for px, py in zip(xs, ys)]
        ops.append(b"0 g")
        for p in range(0, points, 1 if points <= 10 else 10):
            ops.append(self.label(ox + pw * (p + 0.3) / points, oy - 9, word(rng)[:6]))
        ops.append(self.label(x + 6, oy + ph / 3, sentence(rng, 2).rstrip(b".?!"), 7, rotated=True))
        for s in range(series):
            lx = ox + pw - 60
            ly = oy + ph - 8 - 9 * s
            ops.append(self.colour(colours[s]) + b" %s %s 5 5 re f 0 g" % (num(lx), num(ly)))
            ops.append(self.label(lx + 8, ly, word(rng)))
        ops.append(b"Q")
        self.ops.append(b"\n".join(ops))
        self.end(element)

    def diagram(self, x: float, y: float, w: float, h: float, element: Element | None) -> None:
        """Boxes, some rounded, with text, joined by arrows."""
        rng = self.rng
        self.begin(element)
        boxes = rng.randint(3, 6)
        bw, bh = w / (boxes * 1.4), min(h * 0.5, 34)
        by = y + (h - bh) / 2
        ops = [b"q 0.7 w 0.15 0.25 0.5 RG"]
        for b in range(boxes):
            bx = x + b * bw * 1.4
            if rng.random() < 0.5:
                ops.append(b"%s %s %s %s re S" % (num(bx), num(by), num(bw), num(bh)))
            else:
                r, k = 4.0, 4.0 * 0.5523
                ops.append(b"%s %s m %s %s l %s %s %s %s %s %s c %s %s l %s %s %s %s %s %s c %s %s l %s %s %s %s %s %s c "
                           b"%s %s l %s %s %s %s %s %s c h S" % tuple(num(v) for v in (
                               bx + r, by, bx + bw - r, by, bx + bw - r + k, by, bx + bw, by + r - k, bx + bw, by + r,
                               bx + bw, by + bh - r, bx + bw, by + bh - r + k, bx + bw - r + k, by + bh, bx + bw - r, by + bh,
                               bx + r, by + bh, bx + r - k, by + bh, bx, by + bh - r + k, bx, by + bh - r,
                               bx, by + r, bx, by + r - k, bx + r - k, by, bx + r, by)))
            ops.append(self.label(bx + 4, by + bh / 2 - 2, word(rng).capitalize(), 7))
            if b + 1 < boxes:
                ax0, ax1, ay = bx + bw, bx + bw * 1.4, by + bh / 2
                ops.append(b"%s %s m %s %s l S" % (num(ax0), num(ay), num(ax1 - 4), num(ay)))
                ops.append(b"0.15 0.25 0.5 rg %s %s m %s %s l %s %s l h f 0 g" % (num(ax1), num(ay), num(ax1 - 5), num(ay + 2.5),
                                                                                  num(ax1 - 5), num(ay - 2.5)))
        ops.append(b"Q")
        self.ops.append(b"\n".join(ops))
        self.end(element)

    def equation(self, x: float, y: float, width: float, size: float, number: int, element: Element | None) -> None:
        """A displayed formula as TeX sets one: a large operator, math italic letters and Greek,
        symbols and digits, indices raised and lowered in smaller type, a fraction with its bar, and
        the equation's number at the right."""
        rng = self.rng
        self.begin(element)
        pieces: list[tuple[bytes, int, float, float]] = []  # font, code, size, rise
        if rng.random() < 0.5:
            pieces.append((b"F11", rng.choice([0x58, 0x5A]), size * 1.5, -size * 0.4))
        for k in range(rng.randint(2, 6)):
            if k:
                font, code = rng.choice([(b"F1", 0x2B), (b"F1", 0x3D), (b"F10", 0x00), (b"F10", 0x14), (b"F10", 0x02)])
                pieces.append((font, code, size, 0.0))
            pieces.append((b"F9", rng.choice(list(MATH_ITALIC)), size, 0.0))
            if rng.random() < 0.4:
                pieces.append((b"F9", rng.choice(b"ijkn"), size * 0.7, -size * 0.25))
            if rng.random() < 0.4:
                pieces.append((b"F1", ord(str(rng.randint(2, 9))), size * 0.7, size * 0.4))
        ops = [b"BT 1 0 0 1 %s %s Tm" % (num(x + width * 0.25), num(y))]
        for font, code, s, rise in pieces:
            ops.append(b"/%s %s Tf %s Ts %s Tj" % (font, num(s), num(rise), literal(bytes([code]))))
        ops.append(b"0 Ts ET")
        if rng.random() < 0.4:
            fx = x + width * 0.62
            ops.append(b"BT /F9 %s Tf %s %s Td %s Tj ET" % (num(size), num(fx + 4), num(y + size * 0.7),
                                                           literal(bytes([rng.choice(list(MATH_ITALIC))]))))
            ops.append(b"%s %s %s %s re f" % (num(fx), num(y + size * 0.35), num(size * 1.6), num(0.4)))
            ops.append(b"BT /F1 %s Tf %s %s Td (2) Tj ET" % (num(size), num(fx + 4), num(y - size * 0.6)))
        ops.append(b"BT /F1 %s Tf %s %s Td %s Tj ET" % (num(size), num(x + width - 22), num(y), literal(b"(%d)" % number)))
        self.ops.append(b"\n".join(ops))
        self.end(element)

    def content(self) -> bytes:
        ops = list(self.ops)
        d = self.doc
        if self.note:
            ops.append(self.artifact(b"0.4 w %s %s m %s %s l S" % (num(d.margin), num(d.margin - 4), num(d.margin + 100),
                                                                   num(d.margin - 4))))
            f = self.fonts[b"F1"]
            ops.append(b"BT /F1 5 Tf 3 Ts %s %s Td %s Tj 0 Ts /F1 7.5 Tf %s Tj ET" % (
                num(d.margin), num(d.margin - 13), f.token(b"1", False), f.token(b" " + self.note, False)))
        if self.style["linenos"]:
            f = self.fonts[b"F3"]
            for n, y in enumerate(sorted(self.baselines, reverse=True), 1):
                if n % self.style["linenos"] == 0 or self.style["linenos"] == 1:
                    text = b"%d" % n
                    ops.append(self.artifact(b"BT /F3 7 Tf %s %s Td %s Tj ET" % (
                        num(d.margin - 10 - text_width(text, 7)), num(y), f.token(text, False))))
        return b"\n".join(ops) + b"\n"


class Flow:
    """Places blocks top-down in one or more columns of a page, opening pages as needed."""

    def __init__(self, doc: "Document", columns: int):
        self.doc, self.columns = doc, columns
        self.page: Page = doc.new_page()
        self.column = 0
        self.y = self.top = doc.top  # top: where the columns of this page start

    def new_page(self) -> None:
        self.page = self.doc.new_page()
        self.column = 0
        self.y = self.top = self.doc.top

    def col_geometry(self) -> tuple[float, float]:
        d = self.doc
        gutter = 24.0
        width = (d.width - 2 * d.margin - gutter * (self.columns - 1)) / self.columns
        return d.margin + self.column * (width + gutter), width

    def need(self, height: float) -> Page:
        if self.y - height < self.doc.bottom:
            self.column += 1
            self.y = self.top
            if self.column >= self.columns:
                self.new_page()
        return self.page

    def heading(self, text: bytes, size: float, tag: bytes = b"H2") -> None:
        _, width = self.col_geometry()
        lines = wrap(text, width, size)
        page = self.need(size * 1.3 * len(lines) + size)
        x, _ = self.col_geometry()
        self.y -= size * 0.8
        spacing = 0.8 if self.doc.style["spaced"] else 0.0
        page.text_block(b"F4" if size > 12 else b"F2", size, x, self.y - size, lines, size * 1.25,
                        element=self.doc.element(tag), spacing=spacing)
        self.doc.headings.append((text, page, self.y))
        self.y -= size * 1.25 * len(lines) + size * 0.4

    def paragraph(self, text: bytes, size: float, font: bytes = b"F1", indent: float = 0.0,
                  element: Element | None = None, tag: bytes = b"P") -> None:
        doc, rng = self.doc, self.doc.rng
        x, width = self.col_geometry()
        mono = font == b"F6"
        if doc.style["links"] and not mono and rng.random() < 0.08:
            text += b" See https://example.org/" + word(rng) + b"."
            link = True
        else:
            link = False
        lines = wrap(text, width - indent, size, mono)
        leading = size * 1.2
        if element is None:
            element = doc.element(tag)
        mark = b"1" if doc.style["notes"] and not mono and rng.random() < 0.06 else b""
        while lines:
            page = self.need(leading * 2)
            x, _ = self.col_geometry()
            room = max(1, int((self.y - doc.bottom) // leading))
            part, lines = lines[:room], lines[room:]
            justify = width - indent if doc.style["justify"] and not mono else 0.0
            note = mark and not lines and not page.note
            page.text_block(font, size, x + indent, self.y - size, part, leading, justify, element,
                            body=not mono, mark=b"1" if note else b"",
                            scale=92.0 if mono and doc.style["scaled"] else 0.0)
            if note:
                page.note = sentence(rng, rng.randint(5, 12))
            if link and not lines:
                ly = self.y - size - leading * (len(part) - 1)
                page.links.append((b"[%s %s %s %s]" % (num(x + indent), num(ly - 2), num(x + width), num(ly + size)),
                                   b"/A <</S /URI /URI (https://example.org/)>>"))
            if doc.style["hidden"] and not mono and rng.random() < 0.15:
                # White words where nothing else is (the bottom margin), or an opaque box drawn over
                # the block's last line.
                ly = self.y - size - leading * (len(part) - 1)
                if rng.random() < 0.5:
                    page.ops.append(b"1 g BT /%s 6 Tf %s %s Td %s ET 0 g" % (
                        font, num(doc.width - doc.margin - 90), num(doc.margin * 0.75), page.show(font, sentence(rng, 3))))
                else:
                    page.ops.append(b"q 1 1 1 rg %s %s %s %s re f Q" % (num(x + indent), num(ly - 2), num(width / 2),
                                                                        num(size + 3)))
            self.y -= leading * len(part)
        self.y -= size * 0.6

    def list_items(self, items: list[bytes], size: float, ordered: bool) -> None:
        doc = self.doc
        _, width = self.col_geometry()
        kind = doc.style["bullets"] if not ordered else "number"
        group = doc.element(b"L")
        for n, item in enumerate(items, 1):
            li = doc.element(b"LI", group)
            label = doc.element(b"Lbl", li)
            lines = wrap(item, width - 18, size)
            page = self.need(size * 1.2 * min(len(lines), 2))
            x, _ = self.col_geometry()
            page.begin(label)
            if kind == "number":
                page.line(b"F1", size, x, self.y - size, b"%d." % n)
            else:
                page.bullet(kind, x + 2, self.y - size, size, n)
            page.end(label)
            self.paragraph(item, size, indent=18, element=doc.element(b"LBody", li))
            self.y += size * 0.4

    def space(self, height: float) -> Page:
        page = self.need(height)
        self.y -= height
        return page


class Document:
    PROFILES = ["classic", "classic", "classic", "tex", "tex", "tex", "office", "office", "office", "distiller",
                "browser", "browser"]

    def __init__(self, index: int):
        rng = self.rng = random.Random(index * 7919 + 17)
        self.profile = profile = self.PROFILES[index % len(self.PROFILES)]
        self.width, self.height = rng.choice([(612.0, 792.0), (595.0, 842.0)])
        self.margin = rng.choice([54.0, 63.0, 72.0])
        self.top, self.bottom = self.height - self.margin, self.margin
        office = profile in ("office", "browser")
        self.style = {
            "strings": rng.choice(["literal", "literal", "hex", "kern", "mixed"]),
            "nospace": rng.random() < (0.5 if profile == "office" else 0.15),
            "justify": rng.random() < 0.5, "widths": rng.random() < 0.35, "objstm": index % 3 == 2,
            "compress": rng.random() < 0.85,
            "position": {"distiller": "tm", "browser": "words", "tex": "td"}.get(profile) or rng.choice(["td", "tdrel"]),
            "compose": profile == "tex" and rng.random() < 0.6, "accent_first": rng.random() < 0.5,
            "inline": rng.random() < 0.5, "notes": rng.random() < 0.4, "links": rng.random() < 0.4,
            "linenos": rng.choice([0] * 9 + [1, 5]), "hidden": rng.random() < 0.15, "spaced": rng.random() < 0.15,
            "scaled": rng.random() < 0.2, "form_head": rng.random() < 0.25, "split": rng.random() < 0.15,
            "outlines": rng.random() < 0.4, "formulas": rng.random() < 0.3,
            "short": rng.random() < (0.5 if profile in ("tex", "distiller") else 0.1),
            "colours": rng.choice(["rg", "rg", "sc", "scn", "cmyk"]),
            "bullets": rng.choice(["symbol", "disc", "square", "box"] if profile == "office" else
                                  ["char", "char", "dash", "disc", "square", "box"]),
        }
        if self.style["nospace"]:
            self.style["strings"] = "kern"
        self.fonts = make_fonts(profile, rng, self.style)
        self.tagged = rng.random() < (0.7 if office else 0.15)
        self.root = Element(b"Document", None) if self.tagged else None
        self.pages: list[Page] = []
        self.headings: list[tuple[bytes, Page, float]] = []
        self.equations = 0
        self.title = sentence(rng, rng.randint(3, 7)).rstrip(b".?!")

    def element(self, tag: bytes, parent: Element | None = None) -> Element | None:
        return Element(tag, parent or self.root) if self.tagged else None

    def new_page(self) -> Page:
        page = Page(self, len(self.pages))
        self.pages.append(page)
        return page

    def body(self, flow: Flow, blocks: int) -> None:
        rng = self.rng
        for _ in range(blocks):
            kind = rng.random()
            if kind < 0.11:
                flow.heading(b"%d %s" % (rng.randint(1, 9), sentence(rng, rng.randint(2, 5)).rstrip(b".?!")),
                             rng.choice([12.0, 13.0, 14.0]))
            elif kind < 0.19:
                flow.list_items([sentence(rng, rng.randint(3, 14)) for _ in range(rng.randint(2, 6))],
                                10.0, rng.random() < 0.4)
            elif kind < 0.23:
                code = b" ".join(b"x%d = f(%d);" % (i, i * 3) for i in range(rng.randint(4, 12)))
                flow.paragraph(code, 9.0, b"F6", tag=b"Code")
            elif kind < 0.27:
                h = rng.uniform(40, 120)
                page = flow.space(h + 8)
                x, width = flow.col_geometry()
                figure = self.element(b"Figure")
                page.begin(figure)
                which = rng.random()
                if which < 0.4:
                    page.inline_image(x, flow.y + 4, min(width, h * 1.5), h)
                else:
                    page.xobject_image(x, flow.y + 4, min(width, h * 1.5), h, screenshot=which > 0.75)
                page.end(figure)
                flow.paragraph(b"Figure %d. " % rng.randint(1, 20) + sentence(rng, rng.randint(4, 10)), 9.0, b"F5",
                               tag=b"Caption")
            elif kind < 0.33:
                h = rng.uniform(110, 190)
                page = flow.space(h + 10)
                x, width = flow.col_geometry()
                if rng.random() < 0.7:
                    page.chart(x, flow.y + 4, width, h, self.element(b"Figure"))
                else:
                    page.diagram(x, flow.y + 4, width, h, self.element(b"Figure"))
                flow.paragraph(b"Figure %d. " % rng.randint(1, 20) + sentence(rng, rng.randint(4, 10)), 9.0, b"F5",
                               tag=b"Caption")
            elif kind < 0.36:
                page = flow.space(30)
                x, width = flow.col_geometry()
                page.fill_rect(x, flow.y + 4, width, 22)
                page.line(b"F4", 10, x + 6, flow.y + 11, sentence(rng, rng.randint(3, 6)), self.element(b"P"))
            elif kind < 0.41 and b"F9" in self.fonts:
                page = flow.space(30)
                x, width = flow.col_geometry()
                self.equations += 1
                page.equation(x, flow.y + 9, width, 10.0, self.equations, self.element(b"Formula"))
            else:
                flow.paragraph(paragraph(rng), rng.choice([9.5, 10.0, 10.0, 11.0]),
                               b"F5" if rng.random() < 0.05 else b"F1")

    def table(self, flow: Flow, ruling: str) -> None:
        rng = self.rng
        cols, rows = rng.randint(3, 6), rng.randint(4, 14)
        size = 9.0
        _, width = flow.col_geometry()
        header = [word(rng).capitalize() for _ in range(cols)]
        kinds = [rng.choice(["word", "int", "dec", "pct"]) for _ in range(cols)]
        kinds[0] = "word"
        cells = []
        for _ in range(rows):
            row = []
            for kind in kinds:
                if kind == "int":
                    row.append(f"{rng.randint(0, 99999):,}".encode())
                elif kind == "dec":
                    row.append(f"{rng.uniform(0, 1000):.2f}".encode())
                elif kind == "pct":
                    row.append(f"{rng.uniform(0, 100):.1f}%".encode())
                else:
                    row.append(b" ".join(word(rng) for _ in range(rng.randint(1, 2))))
            cells.append(row)
        col_w = [max(text_width(t, size) for t in [header[c]] + [r[c] for r in cells]) + 12 for c in range(cols)]
        scale = min(1.0, width / sum(col_w))
        col_w = [w * scale for w in col_w]
        row_h = size * 1.6
        flow.paragraph(b"Table %d. " % rng.randint(1, 30) + sentence(rng, rng.randint(3, 9)), 9.0, b"F2",
                       tag=b"Caption")
        page = flow.need(row_h * (rows + 1) + 6)
        x, _ = flow.col_geometry()
        top = flow.y
        xs = [x]
        for w in col_w:
            xs.append(xs[-1] + w)
        bottom = top - row_h * (rows + 1)
        if ruling == "zebra":
            for r in range(1, rows + 1, 2):
                page.fill_rect(xs[0], top - row_h * (r + 1), xs[-1] - xs[0], row_h)
        if rng.random() < 0.3:
            page.fill_rect(xs[0], top - row_h, xs[-1] - xs[0], row_h)
        table = self.element(b"Table")
        for r, row in enumerate([header] + cells):
            base = top - row_h * (r + 1) + size * 0.5
            tr = self.element(b"TR", table)
            for c, text in enumerate(row):
                font = b"F4" if r == 0 else b"F3"
                if kinds[c] != "word" and r:
                    tx = xs[c + 1] - 6 - text_width(text, size)
                else:
                    tx = xs[c] + 6
                page.line(font, size, tx, base, text, self.element(b"TH" if r == 0 else b"TD", tr))
        if ruling == "ruled":
            for r in range(rows + 2):
                page.rule(xs[0], top - row_h * r, xs[-1], top - row_h * r)
            for xv in xs:
                page.rule(xv, top, xv, bottom)
        elif ruling == "boxed":
            for r in range(rows + 1):
                for c in range(cols):
                    page.ops.append(b"0.5 w %s %s %s %s re S" % (num(xs[c]), num(top - row_h * (r + 1)), num(col_w[c]),
                                                                 num(row_h)))
        elif ruling == "filled":
            t = 0.6
            for r in range(rows + 2):
                page.ops.append(b"%s %s %s %s re f" % (num(xs[0]), num(top - row_h * r - t / 2), num(xs[-1] - xs[0]), num(t)))
            for xv in xs:
                page.ops.append(b"%s %s %s %s re f" % (num(xv - t / 2), num(bottom), num(t), num(top - bottom)))
        elif ruling == "booktabs":
            page.rule(xs[0], top, xs[-1], top, 0.8)
            page.rule(xs[0], top - row_h, xs[-1], top - row_h, 0.4)
            page.rule(xs[0], bottom, xs[-1], bottom, 0.8)
        flow.y = bottom - size

    def build(self, index: int) -> None:
        rng = self.rng
        SHORT_NUMBERS[0] = self.style["short"]
        layout = index % 5
        flow = Flow(self, 1)
        page = flow.page
        title = wrap(self.title, self.width - 2 * self.margin, 18.0)
        page.text_block(b"F4", 18.0, self.margin, self.top - 18, title, 22.0, element=self.element(b"H1"))
        self.headings.append((self.title, page, self.top))
        flow.y -= 22.0 * len(title) + 8
        flow.paragraph(b" ".join(word(rng).capitalize() for _ in range(rng.randint(2, 6))), 11.0, b"F5")
        if layout == 1 or (layout == 4 and rng.random() < 0.5):
            flow.columns = 2
            flow.top = flow.y
        rulings = ["ruled", "none", "booktabs"] + (["boxed", "filled", "zebra"] if self.profile == "office" else ["booktabs"])
        for _ in range(rng.randint(1, 4)):
            self.body(flow, rng.randint(3, 10))
            if layout in (2, 4) or rng.random() < 0.25:
                self.table(flow, rng.choice(rulings))
            if layout == 3 and rng.random() < 0.7:
                self.table(flow, "none")
        if len(self.pages) > 1 or rng.random() < 0.5:
            head = b"%s \x97 %s" % (word(rng).capitalize(), self.title[:40])
            f = self.fonts[b"F7"]
            for n, page in enumerate(self.pages, 1):
                if self.style["form_head"]:
                    page.uses_form = True
                    page.ops.append(page.artifact(b"/Fm1 Do"))
                else:
                    page.ops.append(page.artifact(b"BT /F7 8 Tf %s %s Td %s Tj ET" % (
                        num(self.margin), num(self.height - self.margin / 2), f.token(head, False))))
                folio = b"%d" % n if rng.random() < 0.9 else b"Page %d" % n
                px = self.width / 2 - 5 if n % 2 or index % 2 else self.width - self.margin - 10
                page.ops.append(page.artifact(b"BT /F3 9 Tf %s %s Td %s Tj ET" % (
                    num(px), num(self.margin / 2), self.fonts[b"F3"].token(folio, False))))
            self.head = head
        if rng.random() < 0.07:
            self.scan_page(rng.random() < 0.7)

    def scan_page(self, ocr: bool) -> None:
        """A scanned page: a page-sized image, with an invisible OCR text layer (3 Tr) or without."""
        rng = self.rng
        page = self.new_page()
        page.uses_scan = True
        ops = [b"q %s 0 0 %s 0 0 cm /Im2 Do Q" % (num(self.width), num(self.height))]
        if ocr:
            f = self.fonts[b"F3"]
            ops.append(b"BT 3 Tr /F3 10 Tf")
            y = self.top
            while y > self.bottom:
                ops.append(b"1 0 0 1 %s %s Tm %s Tj" % (num(self.margin), num(y),
                                                         f.token(sentence(rng, rng.randint(5, 11)), False)))
                y -= rng.choice((12.5, 13.0, 14.0))
            ops.append(b"0 Tr ET")
        page.ops.append(b"\n".join(ops))

    def serialize(self) -> bytes:
        SHORT_NUMBERS[0] = self.style["short"]
        w = Writer()
        font_refs = {name: f.write(w) for name, f in self.fonts.items()}
        fonts = b" ".join(b"/%s %d 0 R" % (n, r) for n, r in font_refs.items())
        pixels = bytes((r * 9 + c * 5 + k * 80) & 255 for r in range(24) for c in range(32) for k in range(3))
        image = w.stream(b"/Type /XObject /Subtype /Image /Width 32 /Height 24 /ColorSpace /DeviceRGB "
                         b"/BitsPerComponent 8", pixels, True)
        scan = 0
        if any(p.uses_scan for p in self.pages):
            # A page of grey text lines on white, 150 by 200 pixels.
            rows = (bytes(255 if (c // 7 + r) % 5 else 90 for c in range(150)) if (r // 4) % 3 else bytes([250]) * 150
                    for r in range(200))
            scan = w.stream(b"/Type /XObject /Subtype /Image /Width 150 /Height 200 /ColorSpace /DeviceGray "
                            b"/BitsPerComponent 8", b"".join(rows), True)
        screenshot = 0
        if any(p.uses_screenshot for p in self.pages):
            # 200 by 150 pixels of a screenshot, as Flate images in documents are: a title bar and a
            # side panel of flat colour, lines of dark word runs on white, a gradient bar.
            data = bytearray(b"\xff" * (200 * 150 * 3))
            state = len(self.pages) * 7919 + 1
            for y in range(150):
                ink = 18 <= y <= 130 and (y - 18) % 10 in (3, 4, 5, 6)
                if ink and (y - 18) % 10 == 3:
                    runs, x = [], 44
                    while x < 196:
                        state = (state * 1103515245 + 12345) & 0x7FFFFFFF
                        length = 6 + (state >> 26)
                        runs.append((x, min(x + length, 196)))
                        x += length + 4
                for x in range(200):
                    if y < 18:
                        pixel = (40, 70, 140)
                    elif x < 40:
                        pixel = (230, 232, 236)
                    elif y > 130:
                        pixel = (x, 255 - x // 2, 128)
                    elif ink and any(a <= x < b for a, b in runs):
                        pixel = (30, 30, 30)
                    else:
                        continue
                    i = (y * 200 + x) * 3
                    data[i:i + 3] = bytes(pixel)
            screenshot = w.stream(b"/Type /XObject /Subtype /Image /Width 200 /Height 150 /ColorSpace /DeviceRGB "
                             b"/BitsPerComponent 8", bytes(data), True)
        gs = w.add(b"<</Type /ExtGState /CA 0.7 /ca 0.7 /LW 0.8>>")
        form = 0
        if self.style["form_head"] and any(p.uses_form for p in self.pages):
            f = self.fonts[b"F7"]
            form = w.stream(b"/Type /XObject /Subtype /Form /BBox [0 0 %s %s] /Resources <</Font <<%s>>>>"
                            % (num(self.width), num(self.height), fonts),
                            b"BT /F7 8 Tf %s %s Td %s Tj ET" % (num(self.margin), num(self.height - self.margin / 2),
                                                                f.token(self.head, False)), self.style["compress"])
        page_ids = [w.reserve() for _ in self.pages]
        # Pages: one node, or nodes of five pages under the root for longer documents.
        root_pages = w.reserve()
        parents = [root_pages] * len(self.pages)
        if len(self.pages) > 8:
            kids = []
            for k in range(0, len(self.pages), 5):
                node = w.reserve()
                kids.append((node, page_ids[k:k + 5]))
                for i in range(k, min(k + 5, len(self.pages))):
                    parents[i] = node
            for node, ids in kids:
                w.put(node, b"<</Type /Pages /Parent %d 0 R /Kids [%s] /Count %d>>" % (
                    root_pages, b" ".join(b"%d 0 R" % i for i in ids), len(ids)))
            w.put(root_pages, b"<</Type /Pages /Kids [%s] /Count %d>>" % (
                b" ".join(b"%d 0 R" % n for n, _ in kids), len(self.pages)))
        else:
            w.put(root_pages, b"<</Type /Pages /Kids [%s] /Count %d>>" % (
                b" ".join(b"%d 0 R" % i for i in page_ids), len(self.pages)))
        struct_root = self.write_structure(w, page_ids) if self.tagged else 0
        for i, page in enumerate(self.pages):
            data = page.content()
            if self.style["split"] and len(page.ops) > 4:
                cut = data.index(b"\n", len(data) // 2) + 1
                contents = b"[%d 0 R %d 0 R]" % (w.stream(b"", data[:cut], self.style["compress"]),
                                                 w.stream(b"", data[cut:], self.style["compress"]))
            else:
                contents = b"%d 0 R" % w.stream(b"", data, self.style["compress"])
            resources = b"/Font <<%s>>" % fonts
            xobjects = (b" /Im1 %d 0 R" % image if page.uses_image else b"") + (b" /Fm1 %d 0 R" % form if page.uses_form else b"")
            if page.uses_scan:
                xobjects += b" /Im2 %d 0 R" % scan
            if page.uses_screenshot:
                xobjects += b" /Im3 %d 0 R" % screenshot
            if xobjects:
                resources += b" /XObject <<%s>>" % xobjects
            if page.uses_gs:
                resources += b" /ExtGState <</GS1 %d 0 R>>" % gs
            extra = b""
            if page.links:
                annots = [w.add(b"<</Type /Annot /Subtype /Link /Rect %s /Border [0 0 0] %s>>" % link) for link in page.links]
                extra += b" /Annots [%s]" % b" ".join(b"%d 0 R" % a for a in annots)
            if self.tagged:
                extra += b" /StructParents %d" % i
            w.put(page_ids[i], b"<</Type /Page /Parent %d 0 R /MediaBox [0 0 %s %s] /Contents %s /Resources <<%s>>%s>>" % (
                parents[i], num(self.width), num(self.height), contents, resources, extra))
        catalog_extra = b""
        if self.style["outlines"] and len(self.headings) > 1:
            catalog_extra += b" /Outlines %d 0 R /PageMode /UseOutlines" % self.write_outlines(w, page_ids)
        if self.tagged:
            catalog_extra += b" /StructTreeRoot %d 0 R /MarkInfo <</Marked true>> /Lang (en-US)" % struct_root
        info = w.add(b"<</Title %s /Producer (RayoPDF pgo_corpus %s)>>" % (literal(self.title), self.profile.encode()))
        catalog = w.add(b"<</Type /Catalog /Pages %d 0 R%s>>" % (root_pages, catalog_extra))
        return w.write_objstm(catalog, info) if self.style["objstm"] else w.write_table(catalog, info)

    def write_structure(self, w: "Writer", page_ids: list[int]) -> int:
        """The structure tree: elements, the parent tree of each page's MCIDs, the root."""
        order: list[Element] = []

        def number(e: Element) -> None:
            e.number = w.reserve()
            order.append(e)
            for kid in e.kids:
                if isinstance(kid, Element):
                    number(kid)

        number(self.root)
        tree_root = w.reserve()
        for e in order:
            parent = e.parent.number if e.parent else tree_root
            pages = [k[0].index for k in e.kids if not isinstance(k, Element)]
            pg = pages[0] if pages else -1
            kids = []
            for kid in e.kids:
                if isinstance(kid, Element):
                    kids.append(b"%d 0 R" % kid.number)
                elif kid[0].index == pg:
                    kids.append(b"%d" % kid[1])
                else:
                    kids.append(b"<</Type /MCR /Pg %d 0 R /MCID %d>>" % (page_ids[kid[0].index], kid[1]))
            body = b"<</Type /StructElem /S /%s /P %d 0 R" % (e.tag, parent)
            if pg >= 0:
                body += b" /Pg %d 0 R" % page_ids[pg]
            w.put(e.number, body + b" /K [%s]>>" % b" ".join(kids))
        nums = b" ".join(b"%d [%s]" % (i, b" ".join(b"%d 0 R" % e.number for e in p.marks)) for i, p in enumerate(self.pages))
        parent_tree = w.add(b"<</Nums [%s]>>" % nums)
        w.put(tree_root, b"<</Type /StructTreeRoot /K %d 0 R /ParentTree %d 0 R /ParentTreeNextKey %d>>" % (
            self.root.number, parent_tree, len(self.pages)))
        return tree_root

    def write_outlines(self, w: "Writer", page_ids: list[int]) -> int:
        top = w.reserve()
        items = [w.reserve() for _ in self.headings]
        for k, (title, page, y) in enumerate(self.headings):
            links = b""
            if k:
                links += b" /Prev %d 0 R" % items[k - 1]
            if k + 1 < len(items):
                links += b" /Next %d 0 R" % items[k + 1]
            w.put(items[k], b"<</Title %s /Parent %d 0 R%s /Dest [%d 0 R /XYZ 0 %s 0]>>" % (
                literal(title[:60]), top, links, page_ids[page.index], num(y)))
        w.put(top, b"<</Type /Outlines /First %d 0 R /Last %d 0 R /Count %d>>" % (items[0], items[-1], len(items)))
        return top


class Writer:
    """The objects of a file, numbered from 1; streams are kept out of object streams."""

    def __init__(self):
        self.objects: list[bytes | None] = [None]
        self.streams: set[int] = set()

    def reserve(self) -> int:
        self.objects.append(None)
        return len(self.objects) - 1

    def put(self, n: int, body: bytes, stream: bool = False) -> None:
        self.objects[n] = body
        if stream:
            self.streams.add(n)

    def add(self, body: bytes, stream: bool = False) -> int:
        n = self.reserve()
        self.put(n, body, stream)
        return n

    def stream(self, items: bytes, data: bytes, compress: bool) -> int:
        if compress:
            data = zlib.compress(data, 6)
            items += b" /Filter /FlateDecode"
        return self.add(b"<<%s /Length %d>>\nstream\n" % (items, len(data)) + data + b"\nendstream", True)

    def write_table(self, catalog: int, info: int) -> bytes:
        out = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
        offsets = [0]
        for n in range(1, len(self.objects)):
            offsets.append(len(out))
            out += b"%d 0 obj\n" % n + self.objects[n] + b"\nendobj\n"
        xref = len(out)
        out += b"xref\n0 %d\n0000000000 65535 f \n" % len(self.objects)
        for offset in offsets[1:]:
            out += b"%010d 00000 n \n" % offset
        out += b"trailer\n<</Size %d /Root %d 0 R /Info %d 0 R>>\nstartxref\n%d\n%%%%EOF\n" % (
            len(self.objects), catalog, info, xref)
        return bytes(out)

    def write_objstm(self, catalog: int, info: int) -> bytes:
        objects = self.objects
        out = bytearray(b"%PDF-1.5\n%\xe2\xe3\xcf\xd3\n")
        packed = [n for n in range(1, len(objects)) if n not in self.streams]
        stm_id, xref_id = len(objects), len(objects) + 1
        entries: dict[int, tuple[int, int, int]] = {0: (0, 0, 65535)}
        for n in range(1, len(objects)):
            if n in self.streams:
                entries[n] = (1, len(out), 0)
                out += b"%d 0 obj\n" % n + objects[n] + b"\nendobj\n"
        header, body = [], bytearray()
        for i, n in enumerate(packed):
            header.append(b"%d %d" % (n, len(body)))
            body += objects[n] + b"\n"
            entries[n] = (2, stm_id, i)
        head = b" ".join(header) + b"\n"
        data = zlib.compress(head + bytes(body), 6)
        entries[stm_id] = (1, len(out), 0)
        out += b"%d 0 obj\n<</Type /ObjStm /N %d /First %d /Filter /FlateDecode /Length %d>>\nstream\n" % (
            stm_id, len(packed), len(head), len(data)) + data + b"\nendstream\nendobj\n"
        entries[xref_id] = (1, len(out), 0)
        rows = b"".join(bytes([t]) + a.to_bytes(4, "big") + b.to_bytes(2, "big")
                        for t, a, b in (entries[n] for n in range(xref_id + 1)))
        rows = zlib.compress(rows, 6)
        xref = len(out)
        out += b"%d 0 obj\n<</Type /XRef /Size %d /W [1 4 2] /Root %d 0 R /Info %d 0 R /Filter /FlateDecode " \
               b"/Length %d>>\nstream\n" % (xref_id, xref_id + 1, catalog, info, len(rows)) + rows + \
               b"\nendstream\nendobj\nstartxref\n%d\n%%%%EOF\n" % xref
        return bytes(out)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter,
                                     epilog=__doc__.split("\n\n", 1)[1])
    parser.add_argument("--out", type=Path, default=REPO / "build" / "pgo", help="output folder (default build/pgo)")
    parser.add_argument("--count", type=int, default=COUNT, help=f"number of PDFs (default {COUNT})")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    pages = 0
    digest = hashlib.sha256()
    for index in range(args.count):
        doc = Document(index)
        doc.build(index)
        pages += len(doc.pages)
        name, data = f"pgo-{index:03d}.pdf", doc.serialize()
        digest.update(name.encode() + b"\0" + data)
        (args.out / name).write_bytes(data)
    print(f"pgo_corpus: {args.count} PDFs, {pages} pages in {args.out}, SHA-256 {digest.hexdigest()}")
    if args.count == COUNT and digest.hexdigest() != DIGEST:
        print(f"pgo_corpus: the corpus should hash to {DIGEST or '(nothing pinned)'}; pin the new digest "
              "if the generator changed, else this Python or zlib writes other bytes", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
