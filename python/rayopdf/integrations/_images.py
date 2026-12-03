# SPDX-License-Identifier: Apache-2.0
"""Image descriptions for the integrations' loaders: `describe_image(target, data)`, given each
image of a conversion made with images=True (its link target and its bytes), returns the text
that becomes the image link's alternate text, or None to keep the converter's.

    options = image_options(options, describe_image)     # images=True when a describer is set
    result = convert(source, format=format, **options)
    describe(result, format, describe_image)             # the alternate texts rewritten in place
"""

from __future__ import annotations

import json
import re
import unicodedata
from typing import Any, Callable, Dict, Optional, Pattern

from rayopdf import Result

Describer = Callable[[str, bytes], Optional[str]]

# The formats whose output links its images.
_FORMATS = ("markdown", "html", "chunks")


def check_format(format: str) -> None:
    """Raises ValueError unless `format` links images (markdown, html or chunks)."""
    if format not in _FORMATS:
        raise ValueError("describe_image needs image links: format markdown, html or chunks")


def image_options(options: Dict[str, Any], describe_image: Optional[Describer]) -> Dict[str, Any]:
    """rayopdf.convert's `options`, with images=True when `describe_image` is set (the images in
    memory, which the describer reads); a folder or False there raises ValueError."""
    if describe_image is None:
        return options
    images = options.get("images")
    if images is not None and images is not True:
        raise ValueError(f"describe_image reads the images in memory: images takes True or None, not {images!r}")
    return {**options, "images": True}


class _Descriptions:
    """The describer's text for each link target: asked once, when first needed."""

    def __init__(self, images: Dict[str, bytes], describe_image: Describer) -> None:
        self._images = images
        self._describe_image = describe_image
        self._texts: Dict[str, Optional[str]] = {}

    def get(self, target: str) -> Optional[str]:
        if target not in self._texts:
            text = self._describe_image(target, self._images[target])
            if text is not None and not isinstance(text, str):
                raise TypeError(f"describe_image returns a str or None, not {type(text).__name__}")
            if text is not None:
                text = "".join(" " if unicodedata.category(c) == "Cc" else c for c in text).strip()
            self._texts[target] = text
        return self._texts[target]


def _markdown_target(target: str) -> str:
    """`target` as the converter writes it in a Markdown link: in angle brackets when it holds a
    space, a parenthesis or an angle bracket (which become %3C and %3E)."""
    if any(c in target for c in " ()<>"):
        return "<" + target.replace("<", "%3C").replace(">", "%3E") + ">"
    return target


def _attribute(text: str) -> str:
    """`text` as the value of an HTML attribute in double quotes, as the converter writes it."""
    text = "".join(" " if c < " " else c for c in text)
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace('"', "&quot;")


def _markdown_alt(text: str) -> str:
    """`text` as a Markdown link text: a backslash before what would end it or start markup."""
    return re.sub(r"([\\\[\]*_`<&|])", r"\\\1", text)


def _html_text(text: str) -> str:
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def _alternation(texts: Dict[str, str]) -> str:
    return "|".join(re.escape(t) for t in sorted(texts, key=len, reverse=True))


class _MarkdownLinks:
    """Rewrites the image links of Markdown text whose targets are the result's images."""

    def __init__(self, descriptions: _Descriptions, images: Dict[str, bytes]) -> None:
        self._descriptions = descriptions
        self._targets = {_markdown_target(t): t for t in images}
        targets = _alternation(self._targets)
        self._link: Pattern[str] = re.compile(r"!\[(?:\\.|[^\\\]])*\]\((?P<target>" + targets + r")\)")
        # A text that starts inside a link's text: up to its tail `](TARGET)`, with no `![` before.
        self._tail: Pattern[str] = re.compile(r"(?:(?!!\[)[^\n])*?\]\((?P<target>" + targets + r")\)")

    def _link_text(self, written: str, new: str, in_table: bool) -> str:
        return "![" + (_html_text(new) if in_table else _markdown_alt(new)) + "](" + written + ")"

    def rewrite(self, text: str, head: bool = False) -> str:
        """`text` with every described link's text replaced. With `head` (a chunk's overlap), a
        start inside a link (its tail `](TARGET)` before any `![`) becomes the whole new link."""
        tables = [(m.start(), m.end()) for m in re.finditer(r"<table\b.*?</table>", text, re.S)]
        prefix = ""
        if head:
            tail = self._tail.match(text)
            if tail:
                written = tail.group("target")
                new = self._descriptions.get(self._targets[written])
                if new is not None:
                    prefix = self._link_text(written, new, any(a <= 0 < b for a, b in tables))
                    text = text[tail.end():]
                    tables = [(a - tail.end(), b - tail.end()) for a, b in tables]

        def replace(match: "re.Match[str]") -> str:
            written = match.group("target")
            new = self._descriptions.get(self._targets[written])
            if new is None:
                return match.group(0)
            return self._link_text(written, new, any(a <= match.start() < b for a, b in tables))

        return prefix + self._link.sub(replace, text)


def _rewrite_html(text: str, descriptions: _Descriptions, images: Dict[str, bytes]) -> str:
    targets = {_attribute(t): t for t in images}
    pattern = re.compile(r'<img src="(?P<target>' + _alternation(targets) + r')" alt="[^"]*">')

    def replace(match: "re.Match[str]") -> str:
        new = descriptions.get(targets[match.group("target")])
        if new is None:
            return match.group(0)
        return f'<img src="{match.group("target")}" alt="{_attribute(new)}">'

    return pattern.sub(replace, text)


def describe(result: Result, format: str, describe_image: Describer) -> None:
    """Rewrites, in place, the alternate text of every image link of `result` (converted with
    images=True in `format`) whose target is a key of result.images: `describe_image(target,
    data)` is called once a target, in the order the links come; None keeps the converter's text.
    Chunks keep their `overlap` right: it counts the new head's bytes."""
    check_format(format)
    if not result.images:
        return
    descriptions = _Descriptions(result.images, describe_image)
    if format == "html":
        result.text = _rewrite_html(result.text, descriptions, result.images)
        return
    links = _MarkdownLinks(descriptions, result.images)
    if format == "markdown":
        result.text = links.rewrite(result.text)
        return
    for chunk in result.data:
        raw = chunk["markdown"].encode("utf-8")
        overlap = chunk.get("overlap", 0)
        head = links.rewrite(raw[:overlap].decode("utf-8"), head=True)
        chunk["markdown"] = head + links.rewrite(raw[overlap:].decode("utf-8"))
        if "overlap" in chunk:
            chunk["overlap"] = len(head.encode("utf-8"))
    result.text = "".join(json.dumps(chunk, ensure_ascii=False, separators=(",", ":")) + "\n"
                          for chunk in result.data)
