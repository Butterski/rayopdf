// SPDX-License-Identifier: Apache-2.0
// Checks of the npm package (packaging/npm/rayopdf.js) over the built WebAssembly module: a
// one-page PDF to Markdown, the JSON document and chunks; a page with an image gives one image in
// the Map; corrupt input rejects with status 10; a bad option with status 2. The package's files
// and the module are copied into a temporary folder and imported from there; the PDFs are built
// by the script.
//
//   node tests/verify_wasm.mjs --module build/wasm/rayopdf-core.mjs
import { copyFileSync, mkdtempSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { deflateSync } from "node:zlib";

const repo = join(dirname(fileURLToPath(import.meta.url)), "..");
const at = process.argv.indexOf("--module");
if (at < 0 || at + 1 >= process.argv.length) {
  console.error("usage: node tests/verify_wasm.mjs --module build/wasm/rayopdf-core.mjs");
  process.exit(2);
}
const core = process.argv[at + 1];

// A one-page PDF showing `text` in Helvetica, with a 64x64 RGB image drawn when `image`; with
// `page`, that content instead of `text`; with `link`, the text under a GoTo link to its own page.
function onePagePdf(text, image = false, page = null, link = false) {
  const draw = image ? "q 128 0 0 128 72 500 cm /Im1 Do Q " : "";
  const content = deflateSync(Buffer.from(page ?? `${draw}BT /F1 12 Tf 72 700 Td (${text}) Tj ET`, "latin1"));
  const parts = [
    Buffer.from("<< /Type /Catalog /Pages 2 0 R >>"),
    Buffer.from("<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
    Buffer.from("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >>" +
      (image ? " /XObject << /Im1 6 0 R >>" : "") + " >> /Contents 4 0 R" +
      (link ? " /Annots [<< /Subtype /Link /Rect [72 696 300 712] /Dest [3 0 R /Fit] >>]" : "") + " >>"),
    Buffer.concat([Buffer.from(`<< /Length ${content.length} /Filter /FlateDecode >>\nstream\n`), content,
      Buffer.from("\nendstream")]),
    Buffer.from("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>"),
  ];
  if (image) {
    const raw = Buffer.alloc(64 * 64 * 3);
    for (let i = 0; i < raw.length; i++) raw[i] = (i * 7) & 255;
    const pixels = deflateSync(raw);
    parts.push(Buffer.concat([Buffer.from("<< /Type /XObject /Subtype /Image /Width 64 /Height 64 /ColorSpace " +
      `/DeviceRGB /BitsPerComponent 8 /Filter /FlateDecode /Length ${pixels.length} >>\nstream\n`), pixels,
      Buffer.from("\nendstream")]));
  }
  const chunks = [Buffer.from("%PDF-1.7\n")];
  let size = chunks[0].length;
  const offsets = [];
  parts.forEach((body, i) => {
    offsets.push(size);
    const object = Buffer.concat([Buffer.from(`${i + 1} 0 obj\n`), body, Buffer.from("\nendobj\n")]);
    chunks.push(object);
    size += object.length;
  });
  let xref = `xref\n0 ${parts.length + 1}\n0000000000 65535 f \n`;
  for (const offset of offsets) xref += `${String(offset).padStart(10, "0")} 00000 n \n`;
  xref += `trailer\n<< /Size ${parts.length + 1} /Root 1 0 R >>\nstartxref\n${size}\n%%EOF\n`;
  chunks.push(Buffer.from(xref));
  return new Uint8Array(Buffer.concat(chunks));
}

let failures = 0;
function check(condition, what) {
  if (!condition) {
    failures++;
    console.error(`FAIL ${what}`);
  }
}

const work = mkdtempSync(join(tmpdir(), "rayopdf-wasm-"));
try {
  for (const name of ["rayopdf.js", "rayopdf.d.ts", "package.json"]) {
    copyFileSync(join(repo, "packaging", "npm", name), join(work, name));
  }
  copyFileSync(core, join(work, "rayopdf-core.mjs"));
  copyFileSync(core.replace(/\.mjs$/, ".wasm"), join(work, "rayopdf-core.wasm"));
  const rayopdf = await import(pathToFileURL(join(work, "rayopdf.js")).href);

  const expected = readFileSync(join(repo, "VERSION"), "utf8").trim();
  check((await rayopdf.version()) === expected, `version() is VERSION ${expected}`);
  const pdf = onePagePdf("Hello from WebAssembly");
  let result = await rayopdf.convert(pdf);
  check(result.text.includes("Hello from WebAssembly") && result.pages === 1 && result.data === null &&
    typeof result.report.glyphs === "number" && result.images.size === 0, "Markdown");
  result = await rayopdf.convert(pdf, { format: "json" });
  check(result.text.startsWith('{"rayopdf":') && result.data.schema === 1, "format json");
  result = await rayopdf.convert(pdf, { format: "json", jsonDetail: "words" });
  check(result.data.blocks.some((block) => (block.lines ?? []).some((line) =>
    line.text === "Hello from WebAssembly" && line.words.map((word) => word.text).join(" ") === line.text)),
    "format json with jsonDetail words");
  const linked = onePagePdf("Back to the top", false, null, true);
  result = await rayopdf.convert(linked, { internalLinks: "keep" });
  check(result.text === '<a id="p1-1"></a>[Back to the top](#p1-1)\n' &&
    (await rayopdf.convert(linked)).text === "Back to the top\n", "internalLinks keep links to the anchor");
  result = await rayopdf.convert(pdf, { format: "chunks", chunkChars: 256, plain: true, quotes: "ascii",
    smallCaps: "keep", figureText: "drop", tables: "pipe-latex", pages: [1, null] });
  check(Array.isArray(result.data) && result.data.length === 1 &&
    result.data[0].markdown.includes("Hello from WebAssembly") && result.data[0].pages[1] === 1, "format chunks");
  result = await rayopdf.convert(pdf, { format: "chunks", chunkOverlap: 20, chunkBy: "page" });
  check(result.data.length === 1 && result.data[0].overlap === 0 &&
    result.data[0].markdown.includes("Hello from WebAssembly"), "format chunks with chunkOverlap and chunkBy");
  result = await rayopdf.convert(pdf, { format: "text" });
  check(result.text === "Hello from WebAssembly\n" && result.data === null, "format text");
  result = await rayopdf.convert(pdf, { format: "html" });
  check(result.text.startsWith("<!DOCTYPE html>") && result.text.includes("<p>Hello from WebAssembly</p>") &&
    result.data === null, "format html");
  result = await rayopdf.convert(onePagePdf("A page with a picture", true), { images: true });
  const names = [...result.images.keys()];
  check(names.length === 1 && result.images.get(names[0]).length > 8 && result.text.includes(`](images/${names[0]})`),
    `one image in the Map, linked as images/NAME: ${names}`);
  result = await rayopdf.convert(onePagePdf("A page with a picture", true));
  check(result.images.size === 0 && !result.text.includes("]("), "no images without options.images");
  // An absolute folder (twice: the first call leaves nothing behind) and one with a parent.
  for (const folder of ["/img", "/img", "assets/img"]) {
    result = await rayopdf.convert(onePagePdf("A page with a picture", true), { images: folder });
    const taken = [...result.images.keys()];
    check(taken.length === 1 && result.text.includes(`](${folder}/${taken[0]})`),
      `images: "${folder}" gives one image linked as ${folder}/NAME: ${taken} ${result.text}`);
  }
  // A captioned plot drawn with paths: axes, ten ticks on each, a curve, labels and the caption.
  let plot = "0 G 1 w 100 400 m 400 400 l S 100 400 m 100 600 l S\n";
  for (let i = 1; i <= 10; i++) plot += `${100 + 30 * i} 396 m ${100 + 30 * i} 400 l S 96 ${400 + 20 * i} m 100 ${400 + 20 * i} l S\n`;
  plot += "100 500 m";
  for (let i = 0; i < 10; i++) plot += ` ${130 + 30 * i} ${i % 2 ? 580 : 520} l`;
  plot += " S\nBT /F1 8 Tf 127 384 Td (10) Tj 57 0 Td (20) Tj ET\nBT /F1 10 Tf 100 360 Td (Figure 1: Growth.) Tj ET";
  const plotPdf = onePagePdf("", false, plot);
  result = await rayopdf.convert(plotPdf, { images: true, figures: "png" });
  check(result.images.size === 1 && result.text.includes("](images/p1-1.png)") &&
    result.images.get("p1-1.png")?.[1] === 0x50, `figures png: one image in the Map: ${[...result.images.keys()]}`);
  result = await rayopdf.convert(plotPdf, { images: true });
  check(result.images.size === 0 && !result.text.includes("]("), "no figure by default");
  const whitePdf = onePagePdf("", false,
    "BT /F1 12 Tf 72 700 Td (Seen by readers) Tj ET 1 g BT /F1 12 Tf 72 650 Td (Hidden from readers) Tj ET");
  result = await rayopdf.convert(whitePdf);
  check(result.text.includes("Seen by readers") && !result.text.includes("Hidden"),
    `white text left out by default: ${JSON.stringify(result.text)}`);
  result = await rayopdf.convert(whitePdf, { hiddenText: "keep" });
  check(result.text.includes("Hidden from readers"), `hiddenText keep reads it: ${JSON.stringify(result.text)}`);
  for (const [input, options, status, what] of [
    [whitePdf, { hiddenText: "maybe" }, 2, "a bad hiddenText value"],
    [new TextEncoder().encode("not a pdf"), {}, 10, "corrupt input"],
    [pdf, { figures: "svg" }, 2, "a bad figures value"],
    [pdf, { math: "tex" }, 2, "a bad option"],
    [pdf, { pages: -1 }, 2, "a page number below 1"],
  ]) {
    try {
      await rayopdf.convert(input, options);
      check(false, `${what} rejects`);
    } catch (error) {
      check(error instanceof rayopdf.RayoPdfError && error.status === status && error.message !== "",
        `${what} rejects with status ${status}: ${error.status} ${error.message}`);
    }
  }
} finally {
  rmSync(work, { recursive: true, force: true });
}
if (failures > 0) {
  console.error(`${failures} check(s) failed`);
  process.exit(1);
}
console.log("wasm: all checks passed");
