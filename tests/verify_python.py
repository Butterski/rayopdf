#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checks of the Python package (python/rayopdf) over a built librayopdf.so or librayopdf.dylib:
Markdown, the JSON document, chunks, the error classes, the Haystack component against a stub
haystack package, and the library's ABI: a library of this machine's architecture (ELF x86-64 or
aarch64, Mach-O arm64 or x86_64) exporting only the rayopdf_* functions; an ELF one (read with
`objdump -T`) with no glibc symbol version above 2.28, the manylinux_2_28 wheels' promise.
The package is copied with the library into a temporary folder and imported from there; the PDF
is built by the script.

Usage:
  python3 tests/verify_python.py --library build/wheel/librayopdf.so [--objdump objdump]
  python3 tests/verify_python.py --library build/macos-lib/librayopdf.dylib   # macOS: Mach-O, read with nm
"""

from __future__ import annotations

import argparse
import importlib
import logging
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
MAX_GLIBC = (2, 28)
# ELF e_machine of the architectures the wheels are built for, by platform.machine().
ELF_MACHINES = {"x86_64": 62, "aarch64": 183}
# Mach-O CPU types by platform.machine() (macOS).
MACHO_CPUS = {"arm64": 0x0100000C, "x86_64": 0x01000007}


def make_pdf(*texts: str, image: bool = False) -> bytes:
    """A PDF of one page per text, each showing it in Helvetica; with `image`, a 64x64 RGB image
    drawn on the first page. Objects: Catalog 1, Pages 2, Font 3, Image 4 (null without one), then
    Page 5+2i and Contents 6+2i per text."""
    pixels = zlib.compress(bytes((i * 7) & 255 for i in range(64 * 64 * 3)))
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [" + b" ".join(b"%d 0 R" % (5 + 2 * i) for i in range(len(texts))) +
        b"] /Count %d >>" % len(texts),
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
        b"<< /Type /XObject /Subtype /Image /Width 64 /Height 64 /ColorSpace /DeviceRGB /BitsPerComponent 8"
        b" /Length %d /Filter /FlateDecode >>\nstream\n" % len(pixels) + pixels + b"\nendstream" if image else b"null",
    ]
    for i, text in enumerate(texts):
        content = b"BT /F1 12 Tf 72 700 Td (" + text.encode("latin-1") + b") Tj ET"
        if image and i == 0:
            content += b" q 128 0 0 128 72 500 cm /Im1 Do Q"
        content = zlib.compress(content)
        objects.append(b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >>" +
                       (b" /XObject << /Im1 4 0 R >>" if image else b"") + b" >> /Contents %d 0 R >>" % (6 + 2 * i))
        objects.append(b"<< /Length %d /Filter /FlateDecode >>\nstream\n" % len(content) + content + b"\nendstream")
    return pdf_file(objects)


def white_text_pdf() -> bytes:
    """One page: "Seen by readers" in black over "Hidden from readers" in white on bare paper."""
    content = zlib.compress(b"BT /F1 12 Tf 72 700 Td (Seen by readers) Tj ET"
                            b" 1 g BT /F1 12 Tf 72 650 Td (Hidden from readers) Tj ET")
    return pdf_file([
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >>"
        b" /Contents 4 0 R >>",
        b"<< /Length %d /Filter /FlateDecode >>\nstream\n" % len(content) + content + b"\nendstream",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
    ])


def separator_pdf(code_point: int) -> bytes:
    """A one-page PDF whose Helvetica maps the code of "|" to `code_point` through a ToUnicode
    CMap, showing "Left|Right"."""
    cmap = (b"/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CMapName /Separator def\n"
            b"1 begincodespacerange <00> <FF> endcodespacerange\n"
            b"2 beginbfrange <20> <7B> <0020> <7D> <7E> <007D> endbfrange\n"
            b"1 beginbfchar <7C> <%04X> endbfchar\n" % code_point +
            b"endcmap CMapName currentdict /CMap defineresource pop end end\n")
    content = b"BT /F1 12 Tf 72 700 Td (Left|Right) Tj ET"
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >>"
        b" /Contents 4 0 R >>",
        b"<< /Length %d >>\nstream\n" % len(content) + content + b"\nendstream",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding /ToUnicode 6 0 R >>",
        b"<< /Length %d >>\nstream\n" % len(cmap) + cmap + b"\nendstream",
    ]
    return pdf_file(objects)


def plot_pdf() -> bytes:
    """A one-page PDF of a captioned plot drawn with paths: axes, ten ticks on each, a curve of ten
    segments, labels and the caption in Helvetica."""
    parts = [b"0 G 1 w 100 400 m 400 400 l S 100 400 m 100 600 l S"]
    for i in range(1, 11):
        x, y = 100 + 30 * i, 400 + 20 * i
        parts.append(b"%d 396 m %d 400 l S 96 %d m 100 %d l S" % (x, x, y, y))
    parts.append(b"100 500 m " + b" ".join(b"%d %d l" % (130 + 30 * i, 580 if i % 2 else 520) for i in range(10)) +
                 b" S")
    parts.append(b"BT /F1 8 Tf 127 384 Td (10) Tj 57 0 Td (20) Tj ET")
    parts.append(b"BT /F1 10 Tf 100 360 Td (Figure 1: Growth of the series.) Tj ET")
    content = zlib.compress(b"\n".join(parts))
    return pdf_file([
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >>"
        b" /Contents 4 0 R >>",
        b"<< /Length %d /Filter /FlateDecode >>\nstream\n" % len(content) + content + b"\nendstream",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
    ])


def pdf_file(objects: list) -> bytes:
    """The PDF file of `objects` (object i + 1 is objects[i], 1 the catalog) with its xref table."""
    out = bytearray(b"%PDF-1.7\n")
    offsets = []
    for number, body in enumerate(objects, 1):
        offsets.append(len(out))
        out += b"%d 0 obj\n" % number + body + b"\nendobj\n"
    xref = len(out)
    out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objects) + 1)
    out += b"".join(b"%010d 00000 n \n" % offset for offset in offsets)
    out += b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (len(objects) + 1, xref)
    return bytes(out)


def linked_pdf() -> bytes:
    """A one-page PDF showing "Back to the top" in Helvetica under a GoTo link to its own page."""
    content = zlib.compress(b"BT /F1 12 Tf 72 700 Td (Back to the top) Tj ET")
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >>"
        b" /Contents 4 0 R /Annots [<< /Subtype /Link /Rect [72 696 180 712] /Dest [3 0 R /Fit] >>] >>",
        b"<< /Length %d /Filter /FlateDecode >>\nstream\n" % len(content) + content + b"\nendstream",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
    ]
    out = bytearray(b"%PDF-1.7\n")
    offsets = []
    for number, body in enumerate(objects, 1):
        offsets.append(len(out))
        out += b"%d 0 obj\n" % number + body + b"\nendobj\n"
    xref = len(out)
    out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objects) + 1)
    out += b"".join(b"%010d 00000 n \n" % offset for offset in offsets)
    out += b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (len(objects) + 1, xref)
    return bytes(out)


# A stand-in for the part of haystack-ai's API that rayopdf.integrations.haystack uses.
HAYSTACK_STUB = '''
import dataclasses
from typing import Any, Dict, Optional


@dataclasses.dataclass
class Document:
    content: Optional[str] = None
    meta: Dict[str, Any] = dataclasses.field(default_factory=dict)


class _Component:
    def __call__(self, cls):
        cls.__haystack_component__ = True
        return cls

    @staticmethod
    def output_types(**types):
        def wrap(run):
            run.__haystack_output_types__ = types
            return run
        return wrap


component = _Component()


def default_to_dict(obj, **init_parameters):
    return {"type": f"{type(obj).__module__}.{type(obj).__name__}", "init_parameters": init_parameters}


def default_from_dict(cls, data):
    return cls(**data.get("init_parameters", {}))
'''
HAYSTACK_DATACLASSES_STUB = '''
import dataclasses
from typing import Any, Dict, Optional


@dataclasses.dataclass
class ByteStream:
    data: bytes
    meta: Dict[str, Any] = dataclasses.field(default_factory=dict)
    mime_type: Optional[str] = None
'''
HAYSTACK_UTILS_STUB = '''
import importlib


def serialize_callable(function):
    return f"{function.__module__}.{function.__name__}"


def deserialize_callable(name):
    module, _, attribute = name.rpartition(".")
    return getattr(importlib.import_module(module), attribute)
'''
# Stand-ins for the parts of langchain-core and llama-index-core the loaders use.
LANGCHAIN_STUBS = {
    "langchain_core/__init__.py": "",
    "langchain_core/document_loaders/__init__.py": '''
class BaseLoader:
    def load(self):
        return list(self.lazy_load())
''',
    "langchain_core/documents/__init__.py": '''
class Document:
    def __init__(self, page_content, metadata=None):
        self.page_content = page_content
        self.metadata = metadata or {}
''',
    "llama_index/__init__.py": "",
    "llama_index/core/__init__.py": "",
    "llama_index/core/readers/__init__.py": "",
    "llama_index/core/readers/base.py": '''
class BaseReader:
    pass
''',
    "llama_index/core/schema.py": '''
class Document:
    def __init__(self, text, metadata=None):
        self.text = text
        self.metadata = metadata or {}
''',
}

# The targets the describer was asked for.
DESCRIBED: list[str] = []


def describe_picture(target: str, data: bytes) -> str:
    """A describer whose text needs every escape (module level: Haystack serializes it by name)."""
    DESCRIBED.append(target)
    return f'A [chart] *of* <{target}> & "more" | x\ny' if data[:8] == b"\x89PNG\r\n\x1a\n" else "not a PNG"


PLAIN_LINK = "![](images/p1-1.png)"
DESCRIBED_LINK = '![A \\[chart\\] \\*of\\* \\<images/p1-1.png> \\& "more" \\| x y](images/p1-1.png)'
PLAIN_IMG = '<img src="images/p1-1.png" alt="">'
DESCRIBED_IMG = '<img src="images/p1-1.png" alt="A [chart] *of* &lt;images/p1-1.png&gt; &amp; &quot;more&quot; | x y">'


def check_images(work: Path, picture_path: Path, check) -> None:
    """images=True: the files in memory, keyed by their link targets, the temporary folder gone;
    image_links as the links' prefix, with a folder too, and refused alone."""
    import rayopdf
    scratch = work / "scratch"
    scratch.mkdir()
    tempfile.tempdir = str(scratch)
    try:
        result = rayopdf.convert(picture_path, images=True)
        check(list(result.images) == ["images/p1-1.png"] and
              result.images["images/p1-1.png"][:8] == b"\x89PNG\r\n\x1a\n" and PLAIN_LINK in result.text,
              f"images=True: one PNG keyed images/p1-1.png: {list(result.images)} {result.text!r}")
        check(not any(scratch.iterdir()), "images=True: the temporary folder is gone after success")
        try:
            rayopdf.convert(b"not a pdf", images=True)
            check(False, "images=True of b'not a pdf' raises CorruptError")
        except rayopdf.CorruptError:
            pass
        check(not any(scratch.iterdir()), "images=True: the temporary folder is gone after CorruptError")
    finally:
        tempfile.tempdir = None
    result = rayopdf.convert(picture_path, images=True, image_links="media")
    check(list(result.images) == ["media/p1-1.png"] and "![](media/p1-1.png)" in result.text,
          f"image_links='media': {list(result.images)}")
    result = rayopdf.convert(picture_path, images=True, image_links="")
    check(list(result.images) == ["p1-1.png"] and "![](p1-1.png)" in result.text, f"image_links='': {list(result.images)}")
    result = rayopdf.convert(picture_path, images=True, format="json")
    files = [block.get("file") for block in result.data["blocks"] if block["type"] == "image"]
    check(files == ["images/p1-1.png"] and files[0] in result.images, f"the JSON file is a key: {files}")
    folder = work / "image-folder"
    result = rayopdf.convert(picture_path, images=folder, image_links="media")
    check("![](media/p1-1.png)" in result.text and (folder / "p1-1.png").is_file() and result.images == {},
          f"a folder with image_links: {result.text!r}")
    try:
        rayopdf.convert(picture_path, image_links="media")
        check(False, "image_links without images raises UsageError")
    except rayopdf.UsageError as error:
        check(error.status == 2 and "--image-links" in error.message, f"image_links alone: {error}")


def check_describers(work: Path, picture_path: Path, check) -> None:
    """describe_image in the three loaders: the escaped descriptions in Markdown, HTML and chunks,
    the describer called once a conversion, None keeping the link, the refused options, Haystack's
    to_dict/from_dict, and a chunk's overlap counted again."""
    for name, text in LANGCHAIN_STUBS.items():
        (work / name).parent.mkdir(parents=True, exist_ok=True)
        (work / name).write_text(text, encoding="utf-8")
    importlib.invalidate_caches()
    import rayopdf
    from rayopdf.integrations._images import describe
    from rayopdf.integrations.haystack import RayoPdfToDocument
    from rayopdf.integrations.langchain import RayoPdfLoader
    from rayopdf.integrations.llama_index import RayoPdfReader

    plain = rayopdf.convert(picture_path, images=True).text
    html = rayopdf.convert(picture_path, images=True, format="html").text
    chunks = [c["markdown"] for c in rayopdf.convert(picture_path, images=True, format="chunks").data]
    check(PLAIN_LINK in plain and PLAIN_IMG in html and any(PLAIN_LINK in c for c in chunks),
          f"the undescribed links: {plain!r} {html[-300:]!r}")
    markdown = plain.replace(PLAIN_LINK, DESCRIBED_LINK)
    html = html.replace(PLAIN_IMG, DESCRIBED_IMG)
    chunks = [c.replace(PLAIN_LINK, DESCRIBED_LINK) for c in chunks]

    def described(what: str, got, expected) -> None:
        check(got == expected and DESCRIBED == ["images/p1-1.png"], f"{what}: {got!r} {DESCRIBED}")
        DESCRIBED.clear()

    DESCRIBED.clear()
    loader = RayoPdfLoader(picture_path, mode="single", describe_image=describe_picture)
    described("langchain single", [d.page_content for d in loader.load()], [markdown])
    loader = RayoPdfLoader(picture_path, describe_image=describe_picture)
    described("langchain chunks", [d.page_content for d in loader.load()], chunks)
    reader = RayoPdfReader(describe_image=describe_picture)
    described("llama_index chunks", [d.text for d in reader.load_data(picture_path)], chunks)
    for format, expected in (("markdown", [markdown]), ("html", [html]), ("chunks", chunks)):
        converter = RayoPdfToDocument(format=format, describe_image=describe_picture)
        described(f"haystack {format}", [d.content for d in converter.run(sources=[picture_path])["documents"]],
                  expected)
    loader = RayoPdfLoader(picture_path, mode="single", describe_image=lambda target, data: None)
    check(PLAIN_LINK in loader.load()[0].page_content, "a describer's None keeps the link")
    try:
        RayoPdfLoader(picture_path, mode="single", describe_image=lambda target, data: 5).load()
        check(False, "a describer returning an int raises TypeError")
    except TypeError:
        pass
    for what, make in (("a folder", lambda: RayoPdfLoader(picture_path, describe_image=describe_picture,
                                                          images=str(work))),
                       ("images=False", lambda: RayoPdfReader(describe_image=describe_picture, images=False)),
                       ("format=text", lambda: RayoPdfToDocument(format="text", describe_image=describe_picture)),
                       ("format json", lambda: describe(rayopdf.convert(picture_path, images=True, format="json"),
                                                        "json", describe_picture))):
        try:
            make()
            check(False, f"describe_image with {what} raises ValueError")
        except ValueError:
            pass
    DESCRIBED.clear()

    # Haystack: the describer serialized by name and read back.
    data = RayoPdfToDocument(describe_image=describe_picture, pages=1).to_dict()
    again = RayoPdfToDocument.from_dict(data)
    check(data["init_parameters"] == {"format": "markdown", "describe_image": "__main__.describe_picture", "pages": 1}
          and again.describe_image is describe_picture and again.options == {"pages": 1},
          f"haystack: to_dict and from_dict with describe_image: {data}")
    described("haystack from_dict", [d.content for d in again.run(sources=[picture_path])["documents"]], [markdown])

    # A chunk that begins with the end of the one before counts the new text in its overlap.
    two_pages = work / "two-pages.pdf"
    two_pages.write_bytes(make_pdf("First page of the report", "Second page of the report", image=True))
    documents = RayoPdfLoader(two_pages, chunk_by="page", chunk_overlap=100, describe_image=describe_picture).load()
    overlap = documents[-1].metadata.get("overlap", 0) if len(documents) == 2 else 0
    head = documents[-1].page_content.encode("utf-8")[:overlap].decode("utf-8") if overlap else ""
    check(DESCRIBED_LINK in head and documents[0].page_content.rstrip().endswith(head.rstrip()) and
          documents[-1].page_content[len(head):].lstrip().startswith("Second page"),
          f"chunk overlap counted again: {[(d.page_content, d.metadata) for d in documents]}")
    DESCRIBED.clear()


def check_haystack(work: Path, pdf_path: Path, check) -> None:
    """RayoPdfToDocument against the stub haystack package: paths and ByteStreams, meta for every
    source or one a source, failed sources skipped with a warning, chunks, to_dict/from_dict."""
    (work / "haystack" / "dataclasses").mkdir(parents=True)
    (work / "haystack" / "__init__.py").write_text(HAYSTACK_STUB, encoding="utf-8")
    (work / "haystack" / "dataclasses" / "__init__.py").write_text(HAYSTACK_DATACLASSES_STUB, encoding="utf-8")
    (work / "haystack" / "utils").mkdir()
    (work / "haystack" / "utils" / "__init__.py").write_text(HAYSTACK_UTILS_STUB, encoding="utf-8")
    importlib.invalidate_caches()
    from haystack.dataclasses import ByteStream
    from rayopdf import UsageError
    from rayopdf.integrations.haystack import RayoPdfToDocument

    warnings: list[logging.LogRecord] = []
    handler = logging.Handler()
    handler.emit = warnings.append
    logging.getLogger("rayopdf.integrations.haystack").addHandler(handler)
    sources = [pdf_path, ByteStream(data=pdf_path.read_bytes(), meta={"file_path": "memory.pdf"}),
               str(work / "missing.pdf"), ByteStream(data=b"not a pdf")]
    documents = RayoPdfToDocument().run(sources=sources, meta={"batch": 7})["documents"]
    check(len(documents) == 2 and all("Hello from Python" in d.content for d in documents) and
          documents[0].meta == {"file_path": str(pdf_path), "batch": 7, "pages": 1} and
          documents[1].meta == {"file_path": "memory.pdf", "batch": 7, "pages": 1},
          f"haystack: one Document a PDF, its meta: {[d.meta for d in documents]}")
    check(len(warnings) == 2 and all(w.levelno == logging.WARNING for w in warnings),
          f"haystack: each failed source skipped with a warning: {len(warnings)}")
    converter = RayoPdfToDocument(format="chunks", chunk_chars=256)
    documents = converter.run(sources=[pdf_path], meta=[{"n": 1}])["documents"]
    check(len(documents) == 1 and "Hello from Python" in documents[0].content and
          documents[0].meta == {"file_path": str(pdf_path), "n": 1, "chunk": 0, "pages": [1, 1], "heading_path": []},
          f"haystack: format=chunks gives a Document a chunk: {[d.meta for d in documents]}")
    data = converter.to_dict()
    again = RayoPdfToDocument.from_dict(data)
    check(data["init_parameters"] == {"format": "chunks", "chunk_chars": 256} and again.format == "chunks" and
          again.options == {"chunk_chars": 256}, f"haystack: to_dict and from_dict: {data}")
    for bad in ("json", "inspect"):
        try:
            RayoPdfToDocument(format=bad)
            check(False, f"haystack: format={bad} raises ValueError")
        except ValueError:
            pass
    try:
        RayoPdfToDocument(math="tex").run(sources=[pdf_path])
        check(False, "haystack: an invalid option raises UsageError")
    except UsageError as error:
        check(error.status == 2, f"haystack: UsageError: {error}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter,
                                     epilog=__doc__.split("\n\n", 1)[1])
    parser.add_argument("--library", required=True, help="the built librayopdf.so or librayopdf.dylib")
    parser.add_argument("--objdump", default="objdump", help="objdump of the toolchain (ELF libraries)")
    args = parser.parse_args()
    failures: list[str] = []

    def check(condition: bool, what: str) -> None:
        if not condition:
            failures.append(what)
            print(f"FAIL {what}", file=sys.stderr)

    data = Path(args.library).read_bytes()
    if data[:4] == b"\xcf\xfa\xed\xfe":  # Mach-O, 64-bit little-endian: librayopdf.dylib
        name = "librayopdf.dylib"
        check(struct.unpack_from("<I", data, 4)[0] == MACHO_CPUS.get(platform.machine()),
              f"a Mach-O library of this machine ({platform.machine()})")
        symbols = subprocess.run(["nm", "-gU", args.library], capture_output=True, text=True, check=True).stdout
        exported = sorted(line.split()[-1].removeprefix("_") for line in symbols.splitlines() if line.strip())
    else:
        name = "librayopdf.so"
        check(data[:4] == b"\x7fELF" and len(data) >= 20 and
              struct.unpack_from("<H", data, 18)[0] == ELF_MACHINES.get(platform.machine()),
              f"an ELF library of this machine ({platform.machine()})")
        symbols = subprocess.run([args.objdump, "-T", args.library], capture_output=True, text=True, check=True).stdout
        versions = {tuple(int(n) for n in m) for m in re.findall(r"GLIBC_(\d+)\.(\d+)", symbols)}
        check(bool(versions) and max(versions) <= MAX_GLIBC,
              f"glibc symbol versions at most {MAX_GLIBC}: {sorted(versions)[-1:] if versions else 'none'}")
        exported = sorted(line.split()[-1] for line in symbols.splitlines()
                          if " DF " in line and "*UND*" not in line)
    check(exported == ["rayopdf_convert", "rayopdf_output_free", "rayopdf_version"],
          f"exports exactly the C ABI: {exported}")

    with tempfile.TemporaryDirectory() as work:
        package = Path(work) / "rayopdf"
        shutil.copytree(REPO / "python" / "rayopdf", package)
        (package / "_lib").mkdir()
        shutil.copy(args.library, package / "_lib" / name)
        sys.path.insert(0, work)
        import rayopdf

        version = (REPO / "VERSION").read_text(encoding="utf-8").strip()
        check(rayopdf.version() == version, f"version() is VERSION: {rayopdf.version()}")
        pdf_path = Path(work) / "hello.pdf"
        pdf_path.write_bytes(make_pdf("Hello from Python"))
        result = rayopdf.convert(pdf_path)
        check("Hello from Python" in result.text and result.pages == 1 and result.data is None and
              isinstance(result.report, dict) and "glyphs" in result.report, "a path converts to Markdown")
        result = rayopdf.convert(pdf_path.read_bytes(), format="json", workers=2)
        check(isinstance(result.data, dict) and result.data.get("schema") == 1 and result.text.startswith('{"rayopdf":'),
              "format=json parses, schema 1")
        result = rayopdf.convert(pdf_path, format="json", json_detail="words")
        lines = [line for block in result.data["blocks"] for line in block.get("lines", [])]
        check(any(line["text"] == "Hello from Python" and [w["text"] for w in line["words"]] == ["Hello", "from", "Python"]
                  for line in lines), "json_detail=words gives the lines and their words")
        linked = linked_pdf()
        check(rayopdf.convert(linked, internal_links="keep").text ==
              '<a id="p1-1"></a>[Back to the top](#p1-1)\n' and
              rayopdf.convert(linked).text == "Back to the top\n", "internal_links=keep links to the anchor")
        try:
            rayopdf.convert(linked, internal_links="yes")
            check(False, "internal_links='yes' raises UsageError")
        except rayopdf.UsageError as error:
            check(error.status == 2 and "--internal-links" in str(error), "a bad internal_links is a usage error")
        white = white_text_pdf()
        text = rayopdf.convert(white).text
        check("Seen by readers" in text and "Hidden" not in text, "white text is left out by default")
        check("Hidden from readers" in rayopdf.convert(white, hidden_text="keep").text, "hidden_text=keep reads it")
        try:
            rayopdf.convert(white, hidden_text="maybe")
            check(False, "hidden_text='maybe' raises UsageError")
        except rayopdf.UsageError as error:
            check(error.status == 2 and "--hidden-text" in str(error), "a bad hidden_text is a usage error")
        result = rayopdf.convert(pdf_path, format="chunks", chunk_chars=256, plain=True, quotes="ascii",
                                 small_caps="keep", figure_text="drop", tables="pipe-latex", pages=(1, None))
        check(isinstance(result.data, list) and len(result.data) == 1 and
              "Hello from Python" in result.data[0]["markdown"] and result.data[0]["pages"] == [1, 1],
              "format=chunks gives a list of chunks")
        result = rayopdf.convert(pdf_path, format="chunks", chunk_overlap=20, chunk_by="page")
        check(len(result.data) == 1 and result.data[0]["overlap"] == 0 and
              "Hello from Python" in result.data[0]["markdown"], "chunk_overlap and chunk_by pass through")
        result = rayopdf.convert(pdf_path, format="text")
        check(result.text == "Hello from Python\n" and result.data is None, "format=text gives the plain text")
        result = rayopdf.convert(pdf_path, format="html")
        check(result.text.startswith("<!DOCTYPE html>") and "<p>Hello from Python</p>" in result.text and
              result.data is None, "format=html gives an HTML document")
        plot = Path(work) / "plot.pdf"
        plot.write_bytes(plot_pdf())
        folder = Path(work) / "plot-images"
        result = rayopdf.convert(plot, images=folder, figures="png")
        check((folder / "p1-1.png").is_file() and (folder / "p1-1.png").read_bytes()[:8] == b"\x89PNG\r\n\x1a\n" and
              f"]({folder}/p1-1.png)" in result.text, "figures='png' writes the figure as an image")
        result = rayopdf.convert(plot, images=Path(work) / "none-images")
        check(not (Path(work) / "none-images").exists() and "](" not in result.text, "no figure by default")
        try:
            rayopdf.convert(plot, figures="svg")
            check(False, "figures='svg' raises UsageError")
        except rayopdf.UsageError as error:
            check(error.status == 2 and "--figures" in error.message, f"UsageError names --figures: {error.message}")
        try:
            rayopdf.convert(b"not a pdf")
            check(False, "b'not a pdf' raises CorruptError")
        except rayopdf.CorruptError as error:
            check(error.status == 10 and isinstance(error, rayopdf.RayoPdfError) and str(error) != "",
                  "CorruptError carries status 10 and a message")
        try:
            rayopdf.convert(pdf_path, math="tex")
            check(False, "math='tex' raises UsageError")
        except rayopdf.UsageError as error:
            check(error.status == 2 and "--math" in error.message, f"UsageError names the flag: {error.message}")
        for missing in (Path(work) / "missing.pdf", Path(work)):
            try:
                rayopdf.convert(missing)
                check(False, f"{missing} raises UnreadableError")
            except rayopdf.UnreadableError as error:
                check(error.status == 3 and "cannot open" in error.message,
                      f"UnreadableError carries status 3: {error}")
        try:
            rayopdf.convert(pdf_path, pages=-1)
            check(False, "pages=-1 raises UsageError")
        except rayopdf.UsageError as error:
            check(error.status == 2 and "-1" in error.message, f"pages=-1: {error}")
        # Chunks are lines ending at "\n" only: a line separator inside a string is no line end.
        separator = rayopdf.convert(separator_pdf(0x2028), format="chunks")
        check(len(separator.data) == 1 and "\u2028" in separator.data[0]["markdown"],
              f"chunks keep U+2028 inside a string: {separator.text!r}")
        picture_path = Path(work) / "picture.pdf"
        picture_path.write_bytes(make_pdf("A picture from Python", image=True))
        if os.name == "posix" and os.geteuid() != 0:
            # An image file that cannot be written: status 12 (chmod stops no write of root's).
            locked = Path(work) / "read-only"
            locked.mkdir()
            locked.chmod(0o555)
            try:
                rayopdf.convert(picture_path, images=locked / "sub")
                check(False, "an unwritable image folder raises UnwritableError")
            except rayopdf.UnwritableError as error:
                check(error.status == 12, f"UnwritableError carries status 12: {error}")
            finally:
                locked.chmod(0o755)
        for module in ("rayopdf.integrations.langchain", "rayopdf.integrations.llama_index",
                       "rayopdf.integrations.haystack"):
            try:
                __import__(module)
            except ImportError as error:
                check("pip install" in str(error), f"{module} names what to install: {error}")
        check_images(Path(work), picture_path, check)
        check_haystack(Path(work), pdf_path, check)
        check_describers(Path(work), picture_path, check)
    if failures:
        print(f"{len(failures)} check(s) failed", file=sys.stderr)
        return 1
    print("python: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
