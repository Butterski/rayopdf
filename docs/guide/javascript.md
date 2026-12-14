# JavaScript (WebAssembly)

The npm package `rayopdf` is RayoPDF's converter built to WebAssembly with Emscripten. It runs in
browsers and in Node.js 18 or newer, as an ES module, and gives the same output as the command
line.

## Install

Install it from the npm registry:

```sh
npm install rayopdf
```

Each [release](https://github.com/Butterski/rayopdf/releases/latest) also carries the package as
`rayopdf-VERSION.tgz`, which installs from the file: `npm install ./rayopdf-1.4.0.tgz`.

## Convert

```js
import { readFileSync } from "node:fs";
import { convert, version, RayoPdfError } from "rayopdf";

const pdf = new Uint8Array(readFileSync("paper.pdf"));
const result = await convert(pdf);
console.log(result.text);                                   // the Markdown

const { data } = await convert(pdf, { format: "chunks", chunkChars: 2000 });
console.log(data.length, "chunks");
```

The same from the command line:

```sh
node --input-type=module -e 'import { readFileSync } from "node:fs"; import { convert } from "rayopdf";
console.log((await convert(new Uint8Array(readFileSync("paper.pdf")))).text)'
```

`convert(pdf, options)` takes the PDF as a `Uint8Array`. The options are those of the
[Python package](python.md#convert) in camelCase:

| Option | Values |
|---|---|
| `format` | `"markdown"` (default), `"json"`, `"chunks"`, `"inspect"`, `"text"`, `"html"` |
| `math` | `"unicode"` (default), `"latex"` |
| `pages` | `3`, `"2-5"`, `"-4"`, or `[first, last]` with `null` for an open end |
| `password` | the user or owner password |
| `images` | `true` (images linked as `images/NAME`) or the folder name the Markdown links them under |
| `pageMarkers`, `frontMatter`, `plain` | `true` turns them on |
| `furniture` | `"drop"` (default), `"keep"` |
| `tables` | `"auto"` (default), `"html"`, `"pipe"`, `"pipe-latex"` |
| `quotes` | `"keep"` (default), `"ascii"` |
| `smallCaps` | `"lower"` (default), `"keep"` |
| `figureText` | `"keep"` (default), `"drop"` |
| `figures` | `"none"` (default), `"png"`: each captioned vector figure also as a PNG image (with `images`) |
| `internalLinks` | `"drop"` (default), `"keep"`: `--internal-links` (links to places in the document as links to anchors) |
| `chunkChars` | 256 to 1,000,000 bytes a chunk (default 4,000) |
| `chunkOverlap` | bytes of the chunk before each chunk begins with, at most half of `chunkChars` (default 0) |
| `chunkBy` | `"size"` (default), `"page"`: a chunk also ends at every page |
| `jsonDetail` | `"blocks"` (default), `"lines"`, `"words"`: with `format: "json"`, each block's lines, or lines and words, too |
| `structure`, `exact` | `true` (default); `false` is `--no-structure`, `--no-exact` |
| `annotations` | `true` or `"all"` (default), `"links"`, `false` or `"none"`: `--annotations` (form fields and FreeText annotations as text, links only, none) |
| `hiddenText` | `"drop"` (default), `"keep"`: `--hidden-text` (text a reader cannot see left out, or read) |
| `ocr` | `"off"` (default), `"auto"`, `"force"`: WebAssembly finds no OCR add-on, so `"auto"` and `"force"` change nothing |

The [command-line guide](cli.md#options) explains each option, and
[output formats](formats.md) what each format holds.

`convert` resolves to `{ text, data, report, pages, images }`:

| Field | Value |
|---|---|
| `text` | The Markdown, or the JSON, JSON Lines, HTML or plain text of `format`. |
| `data` | The JSON object for `"json"`, the list of chunks for `"chunks"`, else `null`. |
| `report` | The counters of `--report` ([report record](formats.md#the-report-record)). |
| `pages` | The pages converted. |
| `images` | A `Map` from file name to bytes (`Uint8Array`); empty unless `images` is set. |

A failure rejects with a `RayoPdfError` whose `status` is the command line's exit code (2 usage,
3 unreadable, 10 corrupt, 11 password required, 12 unwritable, 13 unsupported encryption).
`version()` resolves to the converter's version. Types are in `rayopdf.d.ts`.

## Differences from the native program

The WebAssembly build runs on one thread and without SIMD. Under Node.js 22 it converts a median
page of opendataloader-bench in 0.60 ms, where the native program in a running process takes
0.37 ms (2026-11-25, one core of an AMD Ryzen 5 PRO 4650GE, images off). Its output is the native
program's on all 200 pages of opendataloader-bench and on 5,867 of 5,886 test documents; the
other 19 differ in a few places, such as the order of some glyphs. It cannot start the OCR
add-on: `ocr: "auto"` and `"force"` find none, and pages without a text layer keep their comment.
