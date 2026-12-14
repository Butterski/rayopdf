# SPDX-License-Identifier: Apache-2.0
"""RayoPDF: PDF to Markdown in the calling process.

The package wraps the converter's C ABI (include/rayopdf/rayopdf_c.h) with ctypes; the library,
librayopdf.so, librayopdf.dylib or rayopdf.dll, lies in the package's _lib folder and needs nothing
else installed.

    import rayopdf

    result = rayopdf.convert("paper.pdf")              # a path, or the PDF's bytes
    print(result.text)                                 # the Markdown
    chunks = rayopdf.convert("paper.pdf", format="chunks").data
    try:
        rayopdf.convert(b"not a pdf")
    except rayopdf.CorruptError as error:
        print(error.status, error)

The options are those of `rayopdf --convert`; a call converts on `workers` page threads and
releases the GIL while it runs. LangChain and LlamaIndex loaders and a Haystack component:
rayopdf.integrations.
"""

from __future__ import annotations

import ctypes
import json
import os
import sys
import tempfile
import threading
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple, Union

__all__ = [
    "convert",
    "version",
    "Result",
    "RayoPdfError",
    "UsageError",
    "UnreadableError",
    "CorruptError",
    "PasswordRequiredError",
    "UnwritableError",
    "UnsupportedEncryptionError",
]


class RayoPdfError(Exception):
    """A conversion that failed: `status` is the command line's exit code, `message` why."""

    def __init__(self, status: int, message: str) -> None:
        super().__init__(message)
        self.status = status
        self.message = message


class UsageError(RayoPdfError):
    """Status 2: an option with an invalid value."""


class UnreadableError(RayoPdfError):
    """Status 3: the input cannot be read."""


class CorruptError(RayoPdfError):
    """Status 10: not a PDF, corrupt beyond repair, or past a document limit."""


class PasswordRequiredError(RayoPdfError):
    """Status 11: encrypted, and the password does not open it."""


class UnwritableError(RayoPdfError):
    """Status 12: an output (an image file) could not be written."""


class UnsupportedEncryptionError(RayoPdfError):
    """Status 13: encrypted with a handler RayoPDF does not implement."""


_ERRORS = {2: UsageError, 3: UnreadableError, 10: CorruptError, 11: PasswordRequiredError, 12: UnwritableError,
           13: UnsupportedEncryptionError}


class Result:
    """A conversion's output.

    text: the Markdown (or the JSON, JSON Lines, HTML or plain text of `format`);
    data: the JSON object for format="json", the list of chunks for format="chunks", else None;
    report: the --report counters (a dict);
    pages: the pages converted;
    images: with images=True, the image files' bytes by their link target (the Markdown's and
    HTML's link, the JSON's `file`), sorted; else empty.
    """

    __slots__ = ("text", "data", "report", "pages", "images")

    def __init__(self, text: str, data: Any, report: dict, pages: int,
                 images: Optional[Dict[str, bytes]] = None) -> None:
        self.text = text
        self.data = data
        self.report = report
        self.pages = pages
        self.images = images or {}

    def __repr__(self) -> str:
        return f"Result(pages={self.pages}, text={len(self.text)} characters)"


class _Output(ctypes.Structure):
    _fields_ = [("status", ctypes.c_int), ("pages", ctypes.c_int), ("text", ctypes.c_void_p),
                ("text_size", ctypes.c_size_t), ("report", ctypes.c_void_p), ("error", ctypes.c_void_p)]


_library = None
_library_lock = threading.Lock()


def _lib() -> ctypes.CDLL:
    global _library
    with _library_lock:
        if _library is None:
            name = ("rayopdf.dll" if sys.platform == "win32" else
                    "librayopdf.dylib" if sys.platform == "darwin" else "librayopdf.so")
            library = ctypes.CDLL(str(Path(__file__).resolve().parent / "_lib" / name))
            library.rayopdf_convert.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_char_p),
                                                ctypes.c_size_t, ctypes.POINTER(_Output)]
            library.rayopdf_convert.restype = ctypes.c_int
            library.rayopdf_output_free.argtypes = [ctypes.POINTER(_Output)]
            library.rayopdf_output_free.restype = None
            library.rayopdf_version.argtypes = []
            library.rayopdf_version.restype = ctypes.c_char_p
            _library = library
        return _library


def version() -> str:
    """The library's version, "MAJOR.MINOR.PATCH"."""
    return _lib().rayopdf_version().decode("ascii")


def _pages_flag(pages: Union[int, str, Tuple[Optional[int], Optional[int]]]) -> str:
    if isinstance(pages, bool):
        raise TypeError("pages takes an int, a string \"A-B\" or a tuple (first, last)")
    if isinstance(pages, int):
        if pages < 1:
            raise UsageError(2, f"invalid page range: {pages}")
        return str(pages)
    if isinstance(pages, str):
        return pages
    if isinstance(pages, (tuple, list)) and len(pages) == 2:
        first, last = pages
        return f"{'' if first is None else int(first)}-{'' if last is None else int(last)}"
    raise TypeError("pages takes an int, a string \"A-B\" or a tuple (first, last)")


def _run(pdf: bytes, args: List[str]) -> Tuple[str, dict, int]:
    """The library's conversion of `pdf` with `args`: its text, report and pages; raises the
    RayoPdfError of a status other than 0."""
    encoded = [a.encode("utf-8") for a in args]
    argv = (ctypes.c_char_p * len(encoded))(*encoded)
    library = _lib()
    out = _Output()
    status = library.rayopdf_convert(pdf, len(pdf), argv, len(encoded), ctypes.byref(out))
    try:
        if status != 0:
            message = ctypes.string_at(out.error).decode("utf-8", "replace") if out.error else ""
            raise _ERRORS.get(status, RayoPdfError)(status, message)
        text = ctypes.string_at(out.text, out.text_size).decode("utf-8") if out.text_size else ""
        report = json.loads(ctypes.string_at(out.report).decode("utf-8")) if out.report else {}
        return text, report, out.pages
    finally:
        library.rayopdf_output_free(ctypes.byref(out))


def convert(source: Union[str, os.PathLike, bytes, bytearray, memoryview], *, password: Optional[str] = None,
            pages: Union[None, int, str, Tuple[Optional[int], Optional[int]]] = None,
            images: Union[None, bool, str, os.PathLike] = None, image_links: Optional[str] = None,
            format: str = "markdown", math: str = "unicode",
            page_markers: bool = False, front_matter: bool = False, furniture: str = "drop", plain: bool = False,
            tables: str = "auto", quotes: str = "keep", small_caps: str = "lower", figure_text: str = "keep",
            figures: str = "none",
            chunk_chars: Optional[int] = None, chunk_overlap: int = 0, chunk_by: str = "size",
            json_detail: str = "blocks", internal_links: str = "drop", structure: bool = True,
            annotations: Union[bool, str] = True, hidden_text: str = "drop", exact: bool = True, ocr: str = "off",
            ocr_addon: Union[None, str, os.PathLike] = None, workers: int = 1) -> Result:
    """Converts a PDF (a path, or its bytes) as `rayopdf --convert` does.

    Keywords:
      format: markdown, json, chunks, inspect, text or html.
      math: unicode or latex.
      furniture: drop or keep.
      tables: auto, html, pipe or pipe-latex.
      quotes: keep or ascii.
      small_caps: lower or keep (headings in small capitals in the source's case or as printed).
      figure_text: keep or drop (a figure's own text, its tick labels and legends, as paragraphs
        or left out).
      figures: none or png (each captioned vector figure written as a PNG image beside the other
        images, with `images`).
      json_detail: blocks, lines or words (with format json: each block's lines, or its lines and
        their words, besides its boxes).
      chunk_overlap: with format chunks, each chunk begins with up to this many bytes of the one
        before (its "overlap" gives how many).
      chunk_by: size or page (with format chunks, a chunk also ends at every page).
      internal_links: drop or keep (links to places in the document as their text, or as links
        to anchors <a id="pN-K"></a> at their targets).
      ocr: off, auto or force (the rayopdf-ocr add-on, found as the command line finds it, or
        `ocr_addon`).
      images: True (the image files in memory, in Result.images, linked as IMAGE_LINKS/NAME, by
        default images/NAME), a folder the image files are written to (linked as FOLDER/NAME, or
        IMAGE_LINKS/NAME), or None or False (default: no images).
      image_links: the prefix the links take ("" for NAME alone), with images only.
      pages: 3, "2-5", (2, None).
      workers: page threads, 1 to 64.
      annotations: True or "all" (links, and the text of form fields and FreeText annotations),
        "links" (links only), False or "none" (no annotation read).
      hidden_text: drop or keep. With drop, text a reader cannot see (in the colour of what is
        under it, covered by opaque paint or in a layer that is off) is left out and counted in
        the report. With keep it is read.

    Raises a RayoPdfError subclass when the conversion fails.
    """
    if isinstance(source, (bytes, bytearray, memoryview)):
        pdf = bytes(source)
    else:
        path = os.fspath(source)
        try:
            with open(path, "rb") as file:
                pdf = file.read()
        except OSError as error:
            raise UnreadableError(3, f"cannot open {os.fsdecode(path)}: {error.strerror or error}") from error
    args = [f"--format={format}", f"--math={math}", f"--furniture={furniture}", f"--tables={tables}",
            f"--quotes={quotes}", f"--small-caps={small_caps}", f"--figure-text={figure_text}",
            f"--figures={figures}",
            f"--json-detail={json_detail}", f"--internal-links={internal_links}",
            f"--chunk-overlap={int(chunk_overlap)}", f"--chunk-by={chunk_by}", f"--ocr={ocr}",
            f"--workers={int(workers)}"]
    if password is not None:
        args.append(f"--password={password}")
    if pages is not None:
        args.append(f"--pages={_pages_flag(pages)}")
    in_memory = images is True
    if images is not None and not isinstance(images, bool):
        args.append(f"--images={os.fspath(images)}")
    if image_links is not None and not in_memory:
        args.append(f"--image-links={image_links}")  # without a folder the library refuses it
    if chunk_chars is not None:
        args.append(f"--chunk-chars={int(chunk_chars)}")
    if ocr_addon is not None:
        args.append(f"--ocr-addon={os.fspath(ocr_addon)}")
    if annotations is not True:
        args.append("--annotations=none" if annotations is False else f"--annotations={annotations}")
    if hidden_text != "drop":
        args.append(f"--hidden-text={hidden_text}")
    for flag, on in (("--page-markers", page_markers), ("--front-matter", front_matter), ("--plain", plain),
                     ("--no-structure", not structure), ("--no-exact", not exact)):
        if on:
            args.append(flag)
    files: Dict[str, bytes] = {}
    if in_memory:
        # The files go to a folder of this call, removed whatever happens, and are read back.
        prefix = "images" if image_links is None else image_links
        with tempfile.TemporaryDirectory(prefix="rayopdf-") as folder:
            text, report, pages_converted = _run(pdf, args + [f"--images={folder}", f"--image-links={prefix}"])
            if prefix and not prefix.endswith("/"):
                prefix += "/"
            for name in sorted(os.listdir(folder)):
                file_path = os.path.join(folder, name)
                if os.path.isfile(file_path):
                    with open(file_path, "rb") as file:
                        files[prefix + name] = file.read()
    else:
        text, report, pages_converted = _run(pdf, args)
    data: Any = None
    if format == "json":
        data = json.loads(text)
    elif format == "chunks":
        # Lines end at "\n" only: U+2028, U+2029 and U+0085 stay raw inside the JSON strings.
        data = [json.loads(line) for line in text.split("\n") if line]
    return Result(text, data, report, pages_converted, files)
