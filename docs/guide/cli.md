# Command-line guide

`rayopdf` converts PDF files to Markdown, JSON, chunks for retrieval or an HTML layout view. This
page explains every command and option. [Output formats](formats.md) describes what each format
contains. `rayopdf --help` prints a short version of this page, grouped by task, with examples.

- [Commands](#commands)
- [Converting one PDF](#converting-one-pdf)
- [Options](#options)
- [Options for a reader's conventions](#options-for-a-readers-conventions)
- [PDFs made by RayoMD](#pdfs-made-by-rayomd)
- [A folder of PDFs: `--batch`](#a-folder-of-pdfs---batch)
- [A long-running process: `--serve --json`](#a-long-running-process---serve---json)
- [Document properties: `--inspect`](#document-properties---inspect)
- [Messages on a terminal](#messages-on-a-terminal)
- [Exit codes](#exit-codes)

## Commands

```sh
rayopdf --convert IN.pdf OUT.md [options]
rayopdf --batch IN-FOLDER OUT-FOLDER [options]
rayopdf --serve --json [options]
rayopdf --inspect IN.pdf [--password=PW]
rayopdf --version | --help
```

Without arguments `rayopdf` prints this synopsis on standard error and exits with code 2.

Options go after the paths, in any order. On Windows the program is `rayopdf.exe`, and paths and
arguments are UTF-8. The output is byte for byte the same on every platform: Linux x64 and arm64,
macOS arm64 and x64, and Windows x64. On macOS Gatekeeper refuses a program downloaded with a
browser (it is not signed by a registered developer) until you remove its quarantine flag with
`xattr -d com.apple.quarantine rayopdf`. A program downloaded with `curl` runs as it is.

## Converting one PDF

```sh
rayopdf --convert report.pdf report.md
```

The command prints nothing through a pipe. On a terminal it prints one summary line on standard
error unless `--quiet` is given ([messages on a terminal](#messages-on-a-terminal)). It exits
with code 0 when it succeeds. It writes `report.md` and the document's images to
`report-images/` beside it, linked from the Markdown as `report-images/p<page>-<n>.<ext>`. An
image is written as PNG, or as the PDF's own JPEG or JPEG 2000 data when that data shows what the
PDF shows.

The output `-` writes to standard output. Then no images are written unless `--images=DIR`
names a folder:

```sh
rayopdf --convert report.pdf - | less
```

An output below `/dev/` (`/dev/null`, `/dev/stdout`) is written in place, and also takes no
images unless `--images=DIR` names a folder. The operands come before the options: an operand that
starts with `-` (other than `-` itself) is a usage error, and so is an OUT.md that names a PDF,
which the Markdown would replace.

The same file and the same options always give the same bytes.

The input `-` reads the PDF from standard input, to its end, and converts it as the file with
the same bytes. Messages call it `standard input`, and the `--report` record's `input` is `-`:

```sh
curl -s https://example.org/report.pdf | rayopdf --convert - report.md
```

`--batch`, `--serve` and the developer option `--bench` read files only.

## Options

### Pages, passwords and images

| Option | Effect |
|---|---|
| `--pages=A-B` | Convert pages A to B only. Pages count from 1; `--pages=3`, `--pages=3-` and `--pages=-7` work too. |
| `--password=PW` | The user or owner password of an encrypted PDF. Without it, an encrypted PDF that needs one stops with exit code 11. Certificate encryption is not supported (exit code 13). |
| `--images=DIR` | Write image files to DIR (made, with its missing parents, when the first image is written), linked from the Markdown relative to the output file. |
| `--images=none` | Write no image files. The Markdown then has no image links. |
| `--figures=png` | Also write each captioned vector figure (a plot or a diagram drawn with paths, on a page with a figure caption) as a PNG image beside the other images, linked where the figure stands. The default is `--figures=none`. |

`--figures=png` paints a figure at 150 dpi from the page: paths in their colours, rectangle clips
and constant transparency, and the labels in black where the PDF embeds their font. Shadings,
patterns, soft masks, dashes and colour images are drawn in gray or plainly. The figure's own
text stays in the Markdown too (`--figure-text=drop` leaves it out). Nothing is drawn without
image files (`--images=none`, or the output `-` without `--images=DIR`).

### Output format

| Option | Effect |
|---|---|
| `--format=markdown` | GitHub Flavored Markdown (the default). |
| `--format=json` | One JSON object: the metadata, the pages' sizes and every block with its type, page, position and Markdown. |
| `--json-detail=lines` | With JSON: each block also lists its lines, each with its page, box and text. `--json-detail=words` adds each line's words with their boxes; `blocks` (the default) gives neither. |
| `--format=chunks` | JSON Lines: one chunk for retrieval-augmented generation a line, with its heading path, pages, positions and Markdown. |
| `--chunk-chars=N` | With chunks: at most N bytes of Markdown a chunk, 256 to 1,000,000 (default 4,000). A longer block is split. |
| `--chunk-overlap=N` | With chunks: each chunk begins with up to N bytes of the chunk before it, from a word start, and its `overlap` says how many (0 to 500,000, at most half of `--chunk-chars`; default 0). |
| `--chunk-by=page` | With chunks: a chunk also ends at every page (default `size`: by size and headings only). |
| `--format=inspect` | One HTML file that draws each page: its lines, its blocks numbered in reading order, removed headers and footers struck through, table cells and images, with each block's Markdown beside the page. Labels hide or show each kind of block. Open it in a browser. |
| `--format=text` | Plain text without markup: headings and paragraphs as their text, list markers kept, code without fences, a table one row a line with its cells separated by tabs, footnotes `[n] text` at the end. Pages are separated by form feeds. |
| `--format=html` | The document as one self-contained HTML5 reading page, styled for light and dark screens and for print, without script. [Output formats](formats.md#html---formathtml) lists what it holds. |
| `--page-markers` | Markdown only: write `<!-- page N -->` before each page's Markdown. |
| `--front-matter` | Markdown only: start with YAML front matter from the PDF's metadata (title, author, dates, language, page count). |

[Output formats](formats.md) shows each format with an example.

### Formulas: `--math`

`--math=unicode` (the default) writes formulas as Unicode text. A raised or lowered part of a
formula uses Unicode superscript and subscript characters (`mc²`, `x₀`), or `<sup>`/`<sub>`
when one of its characters has no such form. Raised or lowered ordinary text
(`H<sub>2</sub>O`) uses `<sup>`/`<sub>` too.

`--math=latex` writes formulas as LaTeX, rebuilt from the positions of their glyphs: inline
formulas as `$…$`, displayed formulas as `$$…$$`, followed by `(n)` when the formula has an
equation number. The rebuild handles fractions, roots, scripts (also a script's own script,
drawn apart from its line), limits, matrices, cases, binomials, `\overset`/`\underset` and
`\overbrace`/`\underbrace`. Some details:

- A formula whose accents the first reading cannot attach (an accent with no letter under it,
  accents stacked on one letter) is read again as the cheapest tree joining its glyphs by
  baselines, scripts, fraction bars and roots, unless it is a paragraph's whole text without
  being set as a display.
- A formula that neither reading can rebuild stays Unicode text.
- A number in a table cell (`−0.1`, `308±6`) stays text, as in the default mode.
- A `$` in the text is written `\$` where it could start a formula; `$8,000` stays as it is.
- In a tagged PDF, a formula whose alternate text is LaTeX (a command, `^` or `_`, balanced
  braces) is written as that text, as `$$…$$` when the formula is a block of its own.

Formulas are read from the glyphs of the text layer. On scanned pages they stay text.

### Reading the PDF

| Option | Effect |
|---|---|
| `--no-structure` | Ignore the structure tree of a tagged PDF and use layout analysis only. By default a structure tree that passes RayoPDF's checks decides the blocks. |
| `--annotations=MODE` | `all` (default): links, form fields and FreeText annotations (below). `links`: link annotations only. `none` (also `--no-annotations`): no annotation is read. |
| `--hidden-text=MODE` | `drop` (default): leave out text a reader cannot see (below). `keep`: read it. |
| `--no-exact` | Convert the pages even when the PDF carries its RayoMD source ([below](#pdfs-made-by-rayomd)). |

With `--annotations=all`, link annotations become Markdown links, and the text of form fields
and FreeText annotations is read where it stands on the page, as a viewer shows it (hidden ones
left out). A check box or radio button becomes a task box (`- [x]`, `- [ ]`), and a password
field is never read. With `--format=json` the form's fields and the markup annotations
(highlights, comments, …) are also listed as data
([output formats](formats.md#json---formatjson)).

With `--hidden-text=drop`, three kinds of text are left out:

- text in the colour of what is painted under it: white on bare paper, or the colour of an
  opaque filled rectangle drawn before it, within 12 of 255 in each RGB channel;
- text covered by an opaque filled rectangle drawn after it;
- text in optional content (a layer) that is off in the document's default view, with what that
  layer paints.

Hidden text may be an injected prompt or a failed redaction, so it is never written. The
[report record](formats.md#the-report-record) counts it in `hidden_text`, and the JSON output
gives its boxes in each page's `hidden`. Images never count as covering. A hidden copy of
visible text (the same characters at the same place, as bold and emboss effects draw them) stays.

### OCR

| Option | Effect |
|---|---|
| `--ocr=auto` | The default: when the OCR add-on is installed, use it for pages and images whose text the PDF lacks. |
| `--ocr=off` | Never start the add-on. |
| `--ocr=force` | Also OCR pages that already carry an invisible OCR text layer, replacing that layer. |
| `--ocr-addon=PATH` | The add-on to run. By default: the `RAYOPDF_OCR` environment variable, then `rayopdf-ocr` beside `rayopdf`, then `PATH`. |

The [OCR guide](ocr.md) explains the add-on.

### Diagnostics and threads

| Option | Effect |
|---|---|
| `--report` | Print one JSON record of the document to standard output (to standard error when OUT is `-` or `/dev/stdout`): status, pages, size, time and the counters behind the `<!-- rayopdf: ... -->` comments. [Output formats](formats.md#the-report-record) lists the fields. |
| `--workers=N` | 1 to 64. With `--convert`: how many pages of the document are read at once (default: one a CPU, at most 4; a thread starts only when the pages read so far are worth it). With `--batch` and `--serve`: how many documents are converted at once. The output never depends on N. |
| `--quiet` | No summary line on a terminal and no hints after errors; the errors stay. Every mode takes it; a `--serve` request's `args` and the C ABI do not. |

## Options for a reader's conventions

Readers and benchmarks disagree on some details of Markdown: whether page headers belong in the
text, whether tables should be HTML, how quotation marks should look. RayoPDF's default output
stays faithful to the page. These options adapt it to a reader that expects something else.
Each is off by default.

| Option | Effect | Default |
|---|---|---|
| `--plain` | No inline markup: no emphasis, code spans, strikethrough or links (the link text stays), no `<sup>`/`<sub>` tags (their text stays, and so do Unicode script forms such as `x₀`). A footnote reference is its bare number (`text.1`) and a footnote is written `1 text`. Headings, lists, tables and escapes are unchanged. | inline markup written |
| `--tables=html` | Every table as an HTML `<table>`, one row a line, with a space between tags and around each cell's text (`<tr> <td> 12 </td> </tr>`), as HTML pretty-printers write them. | `--tables=auto` |
| `--tables=pipe` | Every table as a pipe table, for readers that take no HTML. A cell that spans rows or columns is written in its first row and column, the cells it covers stay empty, and header rows after the first become body rows. | `--tables=auto` |
| `--tables=pipe-latex` | The pipe tables of `--tables=pipe`, for a reader that passes each cell through LaTeX (READoc's evaluator does): `%`, `#` and `&` outside `$…$` math and code spans are written as the text `\%`, `\#`, `\&` (in the Markdown `\\%`). A Markdown reader shows the backslash. | `--tables=auto` |
| `--furniture=keep` | Keep running headers, footers and page numbers as text, in paragraphs of their own and never as headings: those in the upper half of a page before its text, the others after it (and after its footnotes). A tagged PDF whose structure tree is used still leaves out what the tree marks as artifacts. | `--furniture=drop`: left out |
| `--quotes=ascii` | Write typographic quotation marks (`‘ ’ ‚ ‛ “ ” „ ‟`) as `'` and `"`. Dashes and other punctuation stay as printed. | `--quotes=keep`: as printed |
| `--small-caps=keep` | Write a heading set in small capitals as printed, every letter a capital (`## V. CONCLUSION`). | `--small-caps=lower`: the source's case (`## V. Conclusion`) |
| `--figure-text=drop` | Leave out a figure's own text: on a page with a figure caption, the blocks that stand in or beside a drawn figure or image (tick labels, axis titles, legends, a diagram's labels) and do not read as prose. Captions, subfigure captions (`(b) …`) and sentences near a figure stay. | `--figure-text=keep`: written as paragraphs |
| `--internal-links=keep` | Write links to places in the document (a link annotation that leads to a page) as links to an anchor at the block they lead to (below). In Markdown, JSON, chunks and HTML, and not with `--plain`. | `--internal-links=drop`: their text only |

With `--internal-links=keep`, a link becomes `[see Section 2](#p5-3)`, and the block it leads to
starts with `<a id="p5-3"></a>` (page 5, its third block). The block is the one below the point
the link's destination shows, else the first on its page. A link to a page outside `--pages`
stays text.

By default (`--tables=auto`) a table is a pipe table, unless a cell spanning rows, or spanning
columns below the header rows, needs HTML. That HTML has no extra spaces.

Example, for a reader that wants page headers kept, plain text and HTML tables:

```sh
rayopdf --convert paper.pdf paper.md --plain --tables=html --furniture=keep
```

The [benchmarks page](../benchmarks.md#the-benchmarks-conventions) lists the options each
benchmark is measured with, and why.

## PDFs made by RayoMD

A PDF that [RayoMD](https://github.com/Butterski/rayomd) exported with `--embed-source` carries
its Markdown source (the `rayomd-source/1` profile). RayoPDF then writes that Markdown byte for
byte instead of converting the pages, after two checks:

1. The payload's own checks: its object layout, length, SHA-256 digest and UTF-8.
2. A comparison with the pages: the letters and digits of the source, compared in runs of 8 with
   those of a normal conversion, may miss or add at most 32 plus 20 % of either side's (to allow
   for link targets, the TeX commands of formulas and comments).

The digest detects damage, not forgery, and the comparison does not cover punctuation, Markdown
syntax or link targets beyond that allowance. The payload carries no images: the source's image
links stay as written and no image files are written.

The `exact` field of the [report record](formats.md#the-report-record) says what happened:

| `exact` | Meaning |
|---|---|
| `used` | The source was written. |
| `none` | The PDF carries no source. |
| `off` | `--no-exact` was given. |
| `pages` | Not used because `--pages` selects part of the document. |
| `format` | Not used because an option needs the pages' layout: `--format=json`, `chunks`, `inspect`, `text` or `html`, `--page-markers`, `--plain`, any `--tables` other than `auto`, `--furniture=keep`, `--quotes=ascii`, `--small-caps=keep`, `--figure-text=drop`, or `--figures=png` with images written. |
| `unsupported`, `corrupt`, `integrity`, `limit`, `utf8`, `mismatch` | The payload was rejected for this reason, and the pages were converted. |

`--no-exact` always converts the pages.

## A folder of PDFs: `--batch`

```sh
rayopdf --batch papers md-out --recursive --skip-unchanged --report=report.jsonl --workers=8
```

`--batch` converts every `*.pdf` of a folder (any case of `.pdf`) to `OUT-FOLDER/NAME.md`, and
its images to `OUT-FOLDER/NAME-images/`. With `--format=json` the file is `NAME.json`, with
`--format=chunks` `NAME.jsonl`, with `--format=inspect` or `html` `NAME.html`, with
`--format=text` `NAME.txt`.

| Option | Effect |
|---|---|
| `--recursive` | Include subfolders (not hidden ones), mirrored under OUT-FOLDER. A subfolder that cannot be read is skipped and named on standard error; the rest converts. |
| `--skip-unchanged` | Keep output files that are at least as new as their PDF. |
| `--report` / `--report=FILE` | One JSON record a document, in the sorted order of the inputs, to standard output or to FILE. |
| `--workers=N` | Documents converted at once, 1 to 64 (default: one a CPU, at most 6). |

Every option of `--convert` applies to each document, except that `--images` takes only `none`.
The files and records do not depend on the number of workers, except each record's `ms`.
Inputs are taken in the order of their UTF-8 paths. When two inputs would write the same output
(`a.pdf` and `a.PDF`), the second is refused with code 12. The exit code is 0 when every
document converted, else the code of the last one that failed, in input order; standard error
names each failure. When every document converted but a subfolder could not be read, the exit
code is 3.

## A long-running process: `--serve --json`

`--serve --json` keeps one process running for an editor plugin, an agent tool or a script, and
saves the start-up time of a process for each document. It speaks protocol 1 of
[RayoMD](https://github.com/Butterski/rayomd): each line in is a JSON request, each line out is
the request's record.

```sh
printf '%s\n' '{"id":"1","input":"a.pdf","output":"out/a.md","args":["--pages=1-3"]}' \
  '{"id":2,"input":"b.pdf"}' | rayopdf --serve --json
```

- The first line out is `{"rayopdf":"VERSION","protocol":1}`.
- A request has `input` (a PDF path) and optionally `id` (a string or an integer, sent back as it
  came), `output` and `args`.
- With `output`, the converted file is written there, with its images beside it as with
  `--convert`. Without `output`, or with `"output":"-"`, the answer carries the result and no
  images are written: the Markdown as `markdown`, with `--format=json` the JSON object as `json`,
  with `--format=chunks` the chunks as the array `chunks`, with `--format=inspect` or `html` the
  HTML as `html`, with `--format=text` the text as `text`. An `output` naming a PDF gets an error
  record with code 2.
- `args` holds options of `--convert` (such as `--pages`, `--password`, `--format`, `--math` or
  `--plain`), applied over the options the session started with. Batch options are refused.
- A malformed request gets an error record with code 2, and the session goes on. A line is at
  most 1 MiB, and `args` at most 64 options.
- `quit`, `exit` or the end of the input ends the session.
- With `--workers=N`, requests already sent are converted N at a time, and the answers still
  come in request order. The default is 1.

The record has the fields of the [report record](formats.md#the-report-record) plus `id`.

## Document properties: `--inspect`

```sh
rayopdf --inspect file.pdf [--password=PW]
```

`--inspect` prints the document's properties as one JSON object, without converting it:
`file`, `bytes`, `version`, `pages`, `objects`, `encrypted`, `repaired`, `linearized`,
`xref_sections`, `title`, `producer` and `creator` (when the PDF has them), `tagged`,
`first_page` (its `width`, `height` and `rotate`) and `broken_objects`. The input `-` reads the
PDF from standard input, as with `--convert`, and `file` is then `-`. It takes `--password` and no
other option except `--quiet`.

## Messages on a terminal

When standard error is a terminal, `--convert` with an output file ends with one summary line:

```text
✓ paper.pdf → paper.md · 12 pages · 9.1 ms · 3 images · 1 page without text (install the OCR add-on)
```

The pages and the time are always there. The images, the pages without text and the hidden
characters left out appear only when there are any. `--batch` ends with one line for the folder:
`✓ 12 files → markdown/ · 340 pages · 4.20 s`, and `· 1 failed` when documents failed.

After an error of `--convert`, `--inspect` or the arguments, a second line gives a hint:

```text
rayopdf: unknown option: --figure=png
rayopdf: hint: did you mean --figures=png?
Try 'rayopdf --help'.
```

A mistyped option or value gets the nearest one the program knows. A file that cannot be read, is
not a PDF or is damaged gets a short explanation. `--batch` and `--serve` print no hints. The hints
appear through a pipe too, the summary line only on a terminal.

Colour is used only on a terminal, and not when the `NO_COLOR` environment variable is set to a
value or `TERM` is `dumb`. The check mark, the arrow and the middle dots appear when the locale
(`LC_ALL`, `LC_CTYPE` or `LANG`) names UTF-8, and on Windows when the console's code page is
UTF-8. Otherwise the line reads `paper.pdf -> paper.md, 12 pages, 9.1 ms`. `--quiet` leaves out the
summary line and the hints. Through a pipe, into a file and from a script there is no colour and
no summary line, and a conversion that succeeds prints nothing.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | Converted. |
| 2 | Usage error: an unknown option or an invalid value. |
| 3 | The input cannot be read: missing, not a file, larger than 4 GiB, or a failed read of standard input. |
| 10 | Not a PDF, corrupt beyond repair, or past a document limit. |
| 11 | Password required: the PDF is encrypted and no password, or a wrong one, was given. |
| 12 | An output could not be written: the Markdown (or another output), the report file, or an image file. When only image files could not be written, the output is still written in full, and standard error names the image folder. |
| 13 | Unsupported encryption: a security handler other than the standard one (revisions 2 to 6). |

A converted document can still have parts without text. Check the `<!-- rayopdf: ... -->`
comments in the output, or the counters of `--report` ([output formats](formats.md#the-report-record)).

`rayopdf` also has two developer options, `--bench` and `--features`, for performance
measurements and model training; `rayopdf --help` lists them.
