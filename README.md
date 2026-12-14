<a id="readme-top"></a>

<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme/banner-dark.svg">
  <img src="docs/assets/readme/banner-light.svg" alt="RayoPDF: PDF to Markdown in about a millisecond, from one small executable" width="880">
</picture>

<a href="https://github.com/Butterski/rayopdf/releases"><img alt="Version: 1.3.0" src="https://img.shields.io/badge/version-1.3.0-informational"></a>
<a href="LICENSE"><img alt="License: Apache-2.0" src="https://img.shields.io/badge/license-Apache--2.0-blue.svg"></a>
<a href="https://github.com/Butterski/rayopdf/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/Butterski/rayopdf/actions/workflows/ci.yml/badge.svg"></a>
<img alt="Platforms: Linux, macOS and Windows" src="https://img.shields.io/badge/platform-Linux%20%7C%20macOS%20%7C%20Windows-2ea44f">

</div>

RayoPDF, the reverse of [RayoMD](https://github.com/Butterski/rayomd), reads a PDF and writes
GitHub Flavored Markdown rebuilt from the page's layout: headings, paragraphs, lists, tables,
code, links, footnotes, formulas and images. It can also write JSON with every block's position
on the page, chunks for retrieval, HTML or plain text. It runs on your machine as one
self-contained executable for Linux, macOS or Windows, and Python, JavaScript and C/C++
programs can call it in-process.

## Status

Version 1.3.0, released on 2026-12-14. RayoPDF converts PDFs that have a text layer (most PDFs
made by software); scanned pages need the optional OCR add-on. Each release is checked for
quality, speed, memory use and robustness: see the
[release check of 1.3.0](docs/benchmarks/release-check-2026-12-14.md).

## See it work

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme/demo-dark.svg">
  <img src="docs/assets/readme/demo-light.svg" alt="A terminal: rayopdf converts d04-paper.pdf to paper.md and prints one summary line, then head shows the first lines of the Markdown" width="880">
</picture>

The four-page paper `d04-paper.pdf` of the project's synthetic corpus (made with XeLaTeX),
converted once on an AMD Ryzen 5 PRO 4650GE on 2026-12-14. The time is that one run's, not a
benchmark; see [Benchmarks](#benchmarks) for measured times.

## Why RayoPDF

<table>
<tr>
<td width="50%" valign="top"><b>Fast</b><br>A one-page PDF in 0.96 ms, start to exit, and 2,233 pages a second on one core in a running process (<a href="#benchmarks">Benchmarks</a>).</td>
<td width="50%" valign="top"><b>One executable</b><br>A 2.2 MB download for Linux, macOS or Windows, with no runtime and no model files. Every platform writes the same bytes.</td>
</tr>
<tr>
<td valign="top"><b>Many outputs</b><br>Markdown, JSON with every block's, line's and word's position, HTML, plain text, and chunks for retrieval.</td>
<td valign="top"><b>Structure</b><br>Headings, lists, tables, code, quotes, links, footnotes, formulas (Unicode or LaTeX), images and form fields. Tagged PDFs are read through their structure tree.</td>
</tr>
<tr>
<td valign="top"><b>Scans</b><br>The optional OCR add-on reads pages without text, in Latin, CJK and six more scripts.</td>
<td valign="top"><b>Hidden text left out</b><br>Text a reader cannot see (white on white, covered, or in a layer that is off) is left out by default and counted in the report. Text that could not be read is marked, never dropped silently.</td>
</tr>
</table>

## Install

**Python 3.9 or newer** (Linux x64 and arm64 with glibc 2.28 or newer, macOS, Windows x64):

```sh
pip install rayopdf
```

See the [Python guide](docs/guide/python.md).

**The program.** Download it from [Releases](https://github.com/Butterski/rayopdf/releases/latest).
Each archive holds one folder with the program, its licences and this README's usage section.

```sh
# Linux x64: one static executable, no dependencies
curl -LO https://github.com/Butterski/rayopdf/releases/download/v1.3.0/rayopdf-1.3.0-linux-x64-static.tar.gz
tar -xzf rayopdf-1.3.0-linux-x64-static.tar.gz
./rayopdf-1.3.0-linux-x64-static/rayopdf --version
```

- **Linux arm64** (from 1.2): `rayopdf-<version>-linux-arm64-static.tar.gz`, the same static
  executable for aarch64.
- **macOS** (from 1.2; 11 or newer on Apple silicon, 10.15 or newer on Intel):
  `rayopdf-<version>-macos-arm64.tar.gz` or `rayopdf-<version>-macos-x64.tar.gz`. Downloaded with
  `curl` it runs as it is; downloaded with a browser, Gatekeeper refuses the unsigned program
  until `xattr -d com.apple.quarantine rayopdf`.
- **Windows x64:** unpack `rayopdf-1.3.0-windows-x64.zip` and run `rayopdf.exe`.
- Every platform writes the same bytes for the same file and options.
- **JavaScript** (browsers and Node.js 18 or newer, WebAssembly): the npm package is attached to
  the release and is not on the npm registry: `npm install ./rayopdf-1.3.0.tgz`. See the
  [JavaScript guide](docs/guide/javascript.md).
- **C and C++:** the `rayopdf-lib` archives hold a static library and its header. See the
  [C and C++ guide](docs/guide/cpp.md).

**Container image** (see the [container guide](docs/guide/container.md)):

```sh
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/w" ghcr.io/butterski/rayopdf:1.3.0 --convert in.pdf out.md
```

**OCR add-on** (optional, Linux x64 and Windows x64): unpack `rayopdf-ocr-1.3.0-<platform>`
into the same folder as `rayopdf`. RayoPDF then finds `rayopdf-ocr` beside itself and starts it
only for pages that have no usable text. It reads Latin and CJK text; the optional script pack
adds Cyrillic, Korean, Arabic, Devanagari, Tamil and Kannada. OCR takes about 2 seconds a page,
not milliseconds. See the [OCR guide](docs/guide/ocr.md).

| Release file | Size, 1.3.0 | For |
|---|---:|---|
| `rayopdf-<version>-linux-x64-static.tar.gz` | 2,268 KB | Linux: one static executable |
| `rayopdf-<version>-linux-arm64-static.tar.gz` | 2,108 KB | Linux arm64: one static executable |
| `rayopdf-<version>-macos-arm64.tar.gz`, `-macos-x64.tar.gz` | 1,688 KB / 1,844 KB | macOS: `rayopdf` |
| `rayopdf-<version>-windows-x64.zip` | 2,266 KB | Windows: `rayopdf.exe` |
| `rayopdf-lib-<version>-<platform>` | 1,842 to 2,202 KB | C++ API for each platform: `librayopdf.a`, header, example |
| `rayopdf-<version>-py3-none-<platform>.whl` | 1,659 to 2,238 KB | Python on Linux x64 and arm64, macOS and Windows |
| `rayopdf-<version>.tgz` | 1,355 KB | JavaScript (WebAssembly) |
| `rayopdf-ocr-<version>-<platform>` | 34 MB | The OCR add-on with its models (Linux x64, Windows x64) |
| `rayopdf-ocr-scripts-<version>-<platform>` | 20 MB | Optional: more scripts for the OCR add-on |

To build from source (Linux with Docker and Python 3.10 or newer), see
[CONTRIBUTING.md](CONTRIBUTING.md).

## Quick start

```sh
rayopdf --convert paper.pdf paper.md                   # Markdown; images in paper-images/
rayopdf --convert paper.pdf - --images=none            # Markdown to the terminal
rayopdf --convert paper.pdf paper.json --format=json   # every block with its page and position
rayopdf --convert paper.pdf paper.md --math=latex      # formulas as LaTeX
rayopdf --batch papers/ markdown/ --recursive          # every PDF of a folder
```

```python
import rayopdf
print(rayopdf.convert("paper.pdf").text)
```

## Usage

```sh
rayopdf --convert IN.pdf OUT.md [options]          # one PDF; "-" reads standard input or writes standard output
rayopdf --batch IN-FOLDER OUT-FOLDER [options]     # every *.pdf of a folder
rayopdf --serve --json [options]                   # a long-running process: JSON requests, one a line
rayopdf --inspect IN.pdf                           # the document's properties as JSON, no conversion
rayopdf --version | --help
```

Options go after the paths, in any order. The most used:

| Option | What it does |
|---|---|
| `--images=DIR` / `--images=none` | Write image files to DIR, or write none. Default: `OUT-images/` beside `OUT.md` (none with `-`). |
| `--figures=png` | Also write each captioned vector figure (a plot or diagram drawn with paths) as a PNG image, linked where it stands. Only where images are written. |
| `--pages=A-B` | Convert pages A to B only (1-based; `3`, `3-` and `-7` work too). |
| `--password=PW` | Open an encrypted PDF. |
| `--format=json` | One JSON object: the document's metadata and its blocks, each with its type, page, position and Markdown. `--json-detail=lines` or `words` adds each block's lines, or lines and words, with their positions and where they stand in the block's Markdown. |
| `--format=chunks` | JSON Lines, one chunk for retrieval a line, each with its heading path and pages. `--chunk-chars=N` sets the size (default 4,000 bytes), `--chunk-overlap=N` repeats up to N bytes of the chunk before, `--chunk-by=page` also ends a chunk at every page. |
| `--format=inspect` | One HTML file that draws each page's lines and blocks in reading order beside their Markdown, to see what the layout analysis decided. |
| `--format=text` | Plain text without markup; pages separated by form feeds. |
| `--format=html` | The document as one self-contained HTML5 reading page with contents, figures and a style for light, dark and print, without script. |
| `--math=latex` | Formulas as LaTeX (`$…$`, `$$…$$`) instead of Unicode text. |
| `--page-markers` | Write `<!-- page N -->` before each page's Markdown. |
| `--front-matter` | Start the Markdown with YAML front matter from the PDF's metadata. |
| `--plain` | No inline markup: no emphasis, code spans, links or `<sup>`/`<sub>` (their text stays). |
| `--internal-links=keep` | Write links to places in the document as links to anchors at the blocks they lead to (`[see 2](#p5-3)`). Default: their text only. |
| `--tables=html` / `--tables=pipe` | Every table as HTML, or every table as a pipe table. Default: pipe tables, and HTML only for a table whose cells span rows. |
| `--furniture=keep` | Keep running headers, footers and page numbers (removed by default). |
| `--annotations=links` / `--annotations=none` | Read link annotations only, or no annotation. Default: links, and the text of form fields (check boxes as task items) and FreeText annotations where it stands. |
| `--hidden-text=keep` | Read text a reader cannot see. Default: text in the colour of what is under it, covered by opaque paint, or in an optional content layer that is off, is left out and counted in the report. |
| `--ocr=off` / `--ocr=force` | Never start the OCR add-on, or also OCR pages that already carry an invisible OCR text layer. |
| `--report` | Print one JSON record with the document's counters (pages, repairs, OCR, …). |
| `--workers=N` | Threads (1 to 64). The output never depends on it. |
| `--quiet` | No summary line on a terminal and no hints after errors. |

`rayopdf --help` lists every option. More options adapt the output to a reader's conventions
(`--quotes`, `--small-caps`, `--figure-text`, `--tables=pipe-latex`), and `--batch` takes
`--recursive`, `--skip-unchanged` and `--report=FILE`. The
[command-line guide](docs/guide/cli.md) explains each of them, and the
[output formats guide](docs/guide/formats.md) describes what is written.

On a terminal `--convert` ends with one summary line on standard error
(`✓ paper.pdf → paper.md · 12 pages · 9.1 ms`), `--batch` with one for the folder, and an error
is followed by a hint (`rayopdf: hint: did you mean --figures=png?`). Through a pipe or from a
script a conversion that succeeds prints nothing.

Text that could not be read is never dropped silently: a `<!-- rayopdf: ... -->` comment marks
the place, for example a page without a text layer. Text a reader cannot see is the exception:
it is left out and counted in the `--report` record's `hidden_text`. Exit codes: 0 converted,
2 usage error, 3 unreadable input, 10 corrupt beyond repair, 11 password required, 12 output not
writable, 13 unsupported encryption.

## Benchmarks

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme/speed-dark.svg">
  <img src="docs/assets/readme/speed-light.svg" alt="Bar chart on a log scale: the time each converter takes for a one-page PDF as a fresh process, RayoPDF first. The numbers are in docs/benchmarks.md." width="880">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme/quality-dark.svg">
  <img src="docs/assets/readme/quality-light.svg" alt="Bar chart: each converter's overall score on opendataloader-bench, highest first. The numbers are in docs/benchmarks.md." width="880">
</picture>

- Measured by this project on an AMD Ryzen 5 PRO 4650GE, each tool in its own container: times
  as a fresh process on one pinned core (RayoPDF 1.3.0 on 2026-12-13, the others on
  2026-11-09; kordoc, timed on another day, is left out of the chart), scores on 2026-12-03 and
  04 for RayoPDF and on 2026-11-05 and 12 for the others.
- With each benchmark's conventions RayoPDF scores highest overall on opendataloader-bench, on
  READoc's arXiv papers and GitHub READMEs, on olmOCR-bench's multi-column, table and arXiv math
  tests, and on a synthetic corpus with exact ground truth.
- kordoc leads opendataloader-bench in RayoPDF's default output (0.939 against 0.917) and on its
  headings; docling leads olmOCR-bench's headers and footers and the tables of PDFs rendered from
  HTML; PyMuPDF and docling lead READoc's arXiv tables in the default output.
- Every benchmark, tool version and number, and how to reproduce them:
  [benchmarks](docs/benchmarks.md).

## How it works

```mermaid
flowchart LR
  pdf[PDF file] --> reader[Reader: repair, decryption, filters]
  reader --> interp[Interpreter: fonts, text, paths, images]
  interp --> hidden[Hidden-text filter]
  hidden --> layout[Layout: lines, blocks, tables, formulas, reading order]
  layout --> writers[Writers: Markdown, JSON, HTML, text, chunks]
  interp -. pages without text .-> ocr[OCR add-on, optional]
  ocr -.-> layout
```

## Limitations

- **Not a renderer.** RayoPDF recovers text and structure; it does not render pages. A figure
  drawn as vector graphics becomes an image only with `--figures=png`, and only on a page with a
  figure caption; its labels are drawn where the PDF embeds their font, and shadings, patterns
  and soft masks are drawn plainly.
- **Scans need the OCR add-on**, which takes seconds a page. Hebrew is not read yet; Arabic and
  Kannada are rough. Formulas on scanned pages stay text.
- **Tables of scientific papers** are weaker in the default output than with READoc's
  conventions ([benchmarks](docs/benchmarks.md#readoc-300-documents-test-set)).
- **Encrypted PDFs** need their password; certificate encryption is not supported.
- **Memory** grows with the input file (it is mapped into memory) and, when images are written,
  with the largest JPEG or JPEG 2000 image.
- **Annotations** other than links, form fields and FreeText notes do not reach the Markdown:
  highlights, underlines, strike-outs and comments are listed in the JSON output's `annotations`;
  stamps and drawings are not read.
- **XFA forms**: fields that live only in a form's XFA data are not read; the Markdown starts
  with a comment that says so.

## Documentation

- [Documentation index](docs/README.md): every guide and document.
- Guides: [command line](docs/guide/cli.md), [output formats](docs/guide/formats.md),
  [OCR add-on](docs/guide/ocr.md), [Python](docs/guide/python.md),
  [JavaScript](docs/guide/javascript.md), [C and C++](docs/guide/cpp.md),
  [container image](docs/guide/container.md), [AI agents](docs/guide/agents.md).
- [Benchmarks](docs/benchmarks.md): where RayoPDF stands, and the dated records.
- [SECURITY.md](SECURITY.md): how to report a vulnerability.

## Contributing

[CONTRIBUTING.md](CONTRIBUTING.md) explains how to build, test, fuzz and measure, and
[AGENTS.md](AGENTS.md) holds the project's rules in short form. The core stays its own code with
no runtime dependency. A change to the output comes with its benchmark scores, a change to the
speed with measurements before and after.

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).

<p align="right"><a href="#readme-top">back to top ↑</a></p>
