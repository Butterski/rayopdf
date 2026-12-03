# SPDX-License-Identifier: Apache-2.0
"""LlamaIndex reader over rayopdf.convert.

    from rayopdf.integrations.llama_index import RayoPdfReader

    documents = RayoPdfReader().load_data("paper.pdf")
    reader = SimpleDirectoryReader("papers", file_extractor={".pdf": RayoPdfReader()})

Needs llama-index-core (`pip install llama-index-core`, or `pip install rayopdf[llama-index]`).
"""

from __future__ import annotations

import os
from typing import Any, Callable, Dict, List, Optional, Union

try:
    from llama_index.core.readers.base import BaseReader
    from llama_index.core.schema import Document
except ImportError as error:
    raise ImportError("rayopdf.integrations.llama_index needs llama-index-core: pip install llama-index-core") \
        from error

from rayopdf import convert
from rayopdf.integrations._images import describe, image_options

__all__ = ["RayoPdfReader"]


class RayoPdfReader(BaseReader):
    """Reads a PDF as one Document per chunk (`--format=chunks`), with metadata source, chunk,
    pages [first, last] and heading_path (and overlap with chunk_overlap) over `extra_info`. With
    `describe_image(target, data)`, the images are converted in memory and each image link's text
    is what the callable returns for the image (None keeps it). Other keyword arguments are
    rayopdf.convert's options (chunk_chars, chunk_overlap, chunk_by, password, math, plain, images,
    figures, internal_links, ...), not `format`."""

    def __init__(self, *, describe_image: Optional[Callable[[str, bytes], Optional[str]]] = None,
                 **options: Any) -> None:
        super().__init__()
        if "format" in options:
            raise TypeError("RayoPdfReader reads chunks: leave out format")
        self._describe_image = describe_image
        self._options = image_options(options, describe_image)

    def load_data(self, file: Union[str, os.PathLike], extra_info: Optional[Dict[str, Any]] = None) -> List[Document]:
        source = os.fspath(file)
        result = convert(file, format="chunks", **self._options)
        if self._describe_image is not None:
            describe(result, "chunks", self._describe_image)
        return [Document(text=chunk["markdown"],
                         metadata={**(extra_info or {}), "source": source, "chunk": chunk["chunk"],
                                   "pages": chunk["pages"], "heading_path": chunk["heading_path"],
                                   **({"overlap": chunk["overlap"]} if "overlap" in chunk else {})})
                for chunk in result.data]
