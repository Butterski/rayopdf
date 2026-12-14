// SPDX-License-Identifier: Apache-2.0
// Types of rayopdf.js: RayoPDF's converter in WebAssembly.

export interface ConvertOptions {
  /** markdown (default), json (the JSON document, schema 1), chunks (JSON Lines), inspect (HTML), text (plain text, pages separated by form feeds) or html (the document as one HTML5 file). */
  format?: "markdown" | "json" | "chunks" | "inspect" | "text" | "html";
  /** Formulas as Unicode text (default) or rebuilt as LaTeX. */
  math?: "unicode" | "latex";
  /** Running headers, footers and page numbers: left out (default) or kept. */
  furniture?: "drop" | "keep";
  /** Pipe tables unless a span needs HTML (default), every table as HTML, every table as a pipe table (spans flattened), or as one whose cells' % # & outside math are escaped for a LaTeX reader (READoc's convention). */
  tables?: "auto" | "html" | "pipe" | "pipe-latex";
  /** Quotation marks as printed (default), or the typographic ones (curly, low) as ' and ". */
  quotes?: "keep" | "ascii";
  /** Headings set in small capitals in the source's case (default), or as printed, in capitals. */
  smallCaps?: "lower" | "keep";
  /** A figure's own text (tick labels, legends, the labels of a diagram) as paragraphs (default), or left out. */
  figureText?: "keep" | "drop";
  /** Captioned vector figures (plots, diagrams) also written as PNG images beside the other images ("png", with images), or not (default). */
  figures?: "none" | "png";
  /** Links to places in the document as their text (default), or as links to anchors <a id="pN-K"></a> at their targets. */
  internalLinks?: "drop" | "keep";
  /** OCR needs the native add-on, which WebAssembly cannot start: "auto" and "force" find none. */
  ocr?: "off" | "auto" | "force";
  /** User or owner password of an encrypted PDF. */
  password?: string;
  /** 3, "2-5", "-4", or [first, last] with null for an open end. */
  pages?: number | string | [number | null, number | null];
  /** Chunks: at most this many bytes of Markdown a chunk, 256 to 1,000,000 (default 4000). */
  chunkChars?: number;
  /** Chunks: each chunk begins with up to this many bytes of the one before, from a word start (0 to 500,000, at most half of chunkChars; default 0); its "overlap" gives how many. */
  chunkOverlap?: number;
  /** Chunks: closed by size only (default), or also at every page. */
  chunkBy?: "size" | "page";
  /** JSON: each block's boxes only (default), its lines too (page, box, text), or its lines with their words. */
  jsonDetail?: "blocks" | "lines" | "words";
  /** Write the images: true (linked as images/NAME) or the folder name the Markdown links them under. */
  images?: boolean | string;
  /** <!-- page N --> before each page's Markdown. */
  pageMarkers?: boolean;
  /** YAML front matter from the document's information. */
  frontMatter?: boolean;
  /** No inline markup: no emphasis, code spans, links, <sup>/<sub>, footnote marks as numbers. */
  plain?: boolean;
  /** Use a tagged PDF's structure tree (default true). */
  structure?: boolean;
  /** Annotations: true or "all" (default; links become Markdown links, and the text of form fields and FreeText annotations is read), "links" (links only), false or "none" (no annotation read). */
  annotations?: boolean | "all" | "links" | "none";
  /** Hidden text: "drop" (default; text a reader cannot see, in the colour of what is under it, covered by opaque paint or in a layer that is off, is left out and counted in the report) or "keep" (read it). */
  hiddenText?: "drop" | "keep";
  /** Write a verified RayoMD source payload as it is (default true). */
  exact?: boolean;
}

/** x0, y0, x1, y1 in points, origin at the bottom left of the page. */
export type Rect = [number, number, number, number];

export interface Box {
  page: number;
  bbox: Rect;
}

export interface Chunk {
  chunk: number;
  heading_path: string[];
  pages: [number, number];
  boxes: Box[];
  blocks: number[];
  /** With chunkOverlap: how many bytes at the start of markdown come from the chunk before. */
  overlap?: number;
  markdown: string;
}

/** A word of a line (jsonDetail "words"). */
export interface JsonWord {
  box: Rect;
  text: string;
  /** UTF-8 byte offsets [start, end) of the word in its block's markdown (index the UTF-8 encoding), or null when not found there. */
  span: [number, number] | null;
}

/** A line of a block (jsonDetail "lines" or "words"). */
export interface JsonLine {
  page: number;
  box: Rect;
  text: string;
  /** UTF-8 byte offsets [start, end) of the line in its block's markdown (index the UTF-8 encoding), or null when not found there. */
  span: [number, number] | null;
  words?: JsonWord[];
}

export interface JsonCell {
  row: number;
  col: number;
  row_span: number;
  col_span: number;
  text: string;
}

/** A block of the JSON document (schema 1); `markdown` is its last field. */
export interface JsonBlock {
  type: "heading" | "paragraph" | "list_item" | "code" | "table" | "image" | "footnote" | "comment";
  page: number;
  boxes: Box[];
  role?: "caption" | "formula" | "page_header" | "page_footer" | "page_number";
  level?: number;
  depth?: number;
  ordered?: boolean;
  number?: number;
  task?: "open" | "done";
  rows?: number;
  cols?: number;
  header_rows?: number;
  cells?: JsonCell[];
  file?: string | null;
  alt?: string;
  quote?: number;
  alert?: "note" | "tip" | "important" | "warning" | "caution";
  /** With internalLinks "keep": the id of the anchor its markdown holds ("p2-1"), when a link leads to it. */
  anchor?: string;
  lines?: JsonLine[];
  markdown: string;
}

/** A form field of the JSON document, in the order of the form's field tree. */
export interface JsonField {
  /** Its full name, the partial names joined with ".". */
  name: string;
  type: "text" | "checkbox" | "radio" | "choice" | "signature" | "button";
  /** null when it has none, and always for passwords, signatures and pushbuttons. A check box has true or false, a radio group its chosen option, and a choice field its selection, a list when several are selected. */
  value: string | boolean | string[] | null;
  /** The page of its first widget on a converted page. */
  page: number;
  /** That widget's box. */
  box: Rect;
  read_only: boolean;
  required: boolean;
}

/** A markup annotation of the JSON document, page by page in the page's order. */
export interface JsonAnnotation {
  page: number;
  type: "highlight" | "underline" | "strikeout" | "squiggly" | "note" | "freetext";
  /** Each quad's bounding box, or the rectangle when it has no quads. */
  boxes: Rect[];
  /** Its comment. */
  contents: string | null;
  author: string | null;
  /** As metadata's dates. */
  date: string | null;
  /** The four text markups: the page's text under their boxes, in reading order (null past a work budget only hostile files reach); null for the others. */
  text: string | null;
}

/** The JSON document of format "json" (schema 1). */
export interface JsonDocument {
  rayopdf: string;
  schema: 1;
  repaired: boolean;
  /** title, author, subject, keywords, creator, producer, created, modified, language: those the PDF has. */
  metadata: Record<string, string>;
  /** label only when the PDF has page labels; links only when the page has link annotations
   *  (a URI link's uri, or the page a GoTo link leads to, null when none; --annotations=none: none). */
  pages: {
    page: number;
    width: number;
    height: number;
    label?: string;
    links?: ({ box: [number, number, number, number]; uri: string } |
             { box: [number, number, number, number]; page: number | null })[];
    /** Only when text a reader cannot see was left out (--hidden-text=drop, the default): runs of
     *  hidden glyphs, at most 256 a page, boxed as links are. The hidden text itself is never written. */
    hidden?: { reason: "background" | "covered" | "layer"; box: [number, number, number, number]; glyphs: number }[];
  }[];
  /** Only when the PDF has bookmarks; page null when the destination leads to none. */
  outline?: { level: number; title: string; page: number | null }[];
  /** Only when the PDF has form fields with a widget on a converted page (annotations "all"). */
  fields?: JsonField[];
  /** Only when a converted page has markup annotations shown on screen (annotations "all"). */
  annotations?: JsonAnnotation[];
  blocks: JsonBlock[];
}

export interface ConvertResult {
  /** The Markdown, or the JSON, JSON Lines, HTML or plain text of `format`. */
  text: string;
  /** The JSON document for format "json", the chunks for "chunks", else null. */
  data: JsonDocument | Chunk[] | null;
  /** The --report counters. */
  report: Record<string, unknown>;
  /** Pages converted. */
  pages: number;
  /** The image files by name (empty unless options.images). */
  images: Map<string, Uint8Array>;
}

export class RayoPdfError extends Error {
  /** The command line's exit code: 2 usage, 3 unreadable, 10 corrupt, 11 password required, 12 unwritable, 13 unsupported encryption. */
  status: number;
  constructor(status: number, message: string);
}

/** Converts the PDF in `pdf`; rejects with a RayoPdfError. */
export function convert(pdf: Uint8Array, options?: ConvertOptions): Promise<ConvertResult>;

/** The converter's version, "MAJOR.MINOR.PATCH". */
export function version(): Promise<string>;
