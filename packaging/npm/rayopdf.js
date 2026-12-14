// SPDX-License-Identifier: Apache-2.0
// RayoPDF in WebAssembly: PDF to Markdown (or JSON, chunks, the layout inspector's HTML, plain
// text, HTML) in the browser or Node.js, with the converter of the command line and its options.
//
//   import { convert } from "rayopdf";
//   const { text } = await convert(new Uint8Array(pdfBytes));
//
// rayopdf-core.mjs and rayopdf-core.wasm are the C ABI (include/rayopdf/rayopdf_c.h) built with
// Emscripten; one module instance serves every call, one call at a time, on one thread.
import createModule from "./rayopdf-core.mjs";

export class RayoPdfError extends Error {
  constructor(status, message) {
    super(message);
    this.name = "RayoPdfError";
    this.status = status; // the command line's exit code: 2 usage, 3 unreadable, 10 corrupt, ...
  }
}

let instance = null;

// The module instance, made on first use; a failed start (or a call that crashed it) leaves the
// next call to make a new one.
function load() {
  if (instance === null) {
    const starting = createModule();
    instance = starting;
    starting.catch(() => { if (instance === starting) instance = null; });
  }
  return instance;
}

// The flags of `rayopdf --convert` for `options` (Python's option names in camelCase).
function flags(options, imageFolder) {
  const out = [
    `--format=${options.format ?? "markdown"}`,
    `--math=${options.math ?? "unicode"}`,
    `--furniture=${options.furniture ?? "drop"}`,
    `--tables=${options.tables ?? "auto"}`,
    `--quotes=${options.quotes ?? "keep"}`,
    `--small-caps=${options.smallCaps ?? "lower"}`,
    `--figure-text=${options.figureText ?? "keep"}`,
    `--figures=${options.figures ?? "none"}`,
    `--json-detail=${options.jsonDetail ?? "blocks"}`,
    `--internal-links=${options.internalLinks ?? "drop"}`,
    `--ocr=${options.ocr ?? "off"}`,
  ];
  if (options.password != null) out.push(`--password=${options.password}`);
  if (options.pages != null) {
    const pages = options.pages;
    if (typeof pages === "number" && !(Number.isInteger(pages) && pages >= 1)) {
      throw new RayoPdfError(2, `invalid page range: ${pages}`);
    }
    out.push(`--pages=${Array.isArray(pages) ? `${pages[0] ?? ""}-${pages[1] ?? ""}` : pages}`);
  }
  if (options.chunkChars != null) out.push(`--chunk-chars=${options.chunkChars}`);
  if (options.chunkOverlap != null) out.push(`--chunk-overlap=${options.chunkOverlap}`);
  if (options.chunkBy != null) out.push(`--chunk-by=${options.chunkBy}`);
  if (imageFolder !== null) out.push(`--images=${imageFolder}`);
  if (options.pageMarkers) out.push("--page-markers");
  if (options.frontMatter) out.push("--front-matter");
  if (options.plain) out.push("--plain");
  if (options.structure === false) out.push("--no-structure");
  if (options.annotations === false) out.push("--annotations=none");
  else if (options.annotations != null && options.annotations !== true) out.push(`--annotations=${options.annotations}`);
  if (options.hiddenText != null && options.hiddenText !== "drop") out.push(`--hidden-text=${options.hiddenText}`);
  if (options.exact === false) out.push("--no-exact");
  return out;
}

function writeString(m, text) {
  const size = m.lengthBytesUTF8(text) + 1;
  const pointer = m._malloc(size);
  m.stringToUTF8(text, pointer, size);
  return pointer;
}

// Moves the image files of MEMFS `folder` into a Map (file name -> bytes) and removes them, and
// the folder when that leaves it empty. Subfolders stay.
function takeImages(m, folder) {
  const images = new Map();
  if (!m.FS.analyzePath(folder).exists) return images;
  for (const name of m.FS.readdir(folder).sort()) {
    if (name === "." || name === "..") continue;
    const path = `${folder}/${name}`;
    if (m.FS.isDir(m.FS.stat(path).mode)) continue;
    images.set(name, m.FS.readFile(path));
    m.FS.unlink(path);
  }
  try {
    m.FS.rmdir(folder);
  } catch {
    // not empty: what is left was not the converter's
  }
  return images;
}

const decoder = new TextDecoder();

// Converts the PDF in `pdf` (a Uint8Array). Resolves to { text, data, report, pages, images }:
// data is the JSON document (format "json") or the array of chunks ("chunks"), else null; images
// is a Map of file name -> bytes, empty unless options.images (true, or the folder name the
// Markdown links them under; true: "images"). Rejects with a RayoPdfError.
export async function convert(pdf, options = {}) {
  if (!(pdf instanceof Uint8Array)) throw new TypeError("convert takes the PDF as a Uint8Array");
  const m = await load();
  const imageFolder = options.images ? (typeof options.images === "string" ? options.images : "images") : null;
  const args = flags(options, imageFolder);
  // The module's file system: a relative folder below /out, the working directory of the call.
  const imagePath = imageFolder === null ? null : imageFolder.startsWith("/") ? imageFolder : `/out/${imageFolder}`;
  const pointers = args.map((arg) => writeString(m, arg));
  const argv = m._malloc(4 * Math.max(args.length, 1));
  const input = m._malloc(Math.max(pdf.length, 1));
  const out = m._malloc(24); // rayopdf_output: six 32-bit fields
  let crashed = false;
  try {
    if (input === 0) throw new RayoPdfError(3, "the input does not fit in the module's memory");
    pointers.forEach((pointer, i) => { m.HEAPU32[(argv >> 2) + i] = pointer; });
    m.HEAPU8.set(pdf, input);
    if (imagePath !== null) {
      m.FS.mkdirTree("/out");
      const parent = imagePath.slice(0, imagePath.lastIndexOf("/"));
      if (parent !== "") m.FS.mkdirTree(parent);
      m.FS.chdir("/out");
    }
    let status;
    try {
      status = m._rayopdf_convert(input, pdf.length, argv, args.length, out);
    } catch (error) {
      // The module stopped (out of memory, a trap): its state is gone, and the next call starts
      // a new one.
      crashed = true;
      instance = null;
      throw error;
    }
    const field = (i) => m.HEAPU32[(out >> 2) + i];
    const text = decoder.decode(m.HEAPU8.subarray(field(2), field(2) + field(3)));
    const report = m.UTF8ToString(field(4));
    const error = m.UTF8ToString(field(5));
    const pages = field(1);
    m._rayopdf_output_free(out);
    const images = imagePath === null ? new Map() : takeImages(m, imagePath);
    if (status !== 0) throw new RayoPdfError(status, error);
    const format = options.format ?? "markdown";
    let data = null;
    if (format === "json") data = JSON.parse(text);
    else if (format === "chunks") data = text.split("\n").filter((line) => line !== "").map((line) => JSON.parse(line));
    return { text, data, report: report === "" ? {} : JSON.parse(report), pages, images };
  } finally {
    if (!crashed) {
      if (imagePath !== null) m.FS.chdir("/");
      for (const pointer of [...pointers, argv, input, out]) m._free(pointer);
    }
  }
}

// The converter's version, "MAJOR.MINOR.PATCH".
export async function version() {
  const m = await load();
  return m.UTF8ToString(m._rayopdf_version());
}
