# Release check of 1.3.0, 2026-12-14

RayoPDF 1.3.0 against the release bar of
[roadmap.md](../development/roadmap.md#goal-and-release-bar). The release's code is `b0f8ab4`
(frozen on 2026-12-13; the commits after it pin the cross image's compiler and qemu, `23997f7`,
and change documents and the version). Quality numbers are those of
[v1.3.0-2026-12-14.md](v1.3.0-2026-12-14.md), measured on `17808de`, whose converter writes this
one's output (each later commit output-identical over 58,860 comparisons); speed, footprint, the
ASan sweeps, the output identity runs and the fuzz campaign ran on `b0f8ab4`. Same machine and
harness as [the baselines](baselines-2026-11-05.md).

**Result: every item of the bar holds, as for 1.2.0.**

| item | status | detail |
|---|---|---|
| (a) quality ≥ best text-layer tool; NID and MHS ≥ docling | met | of the 118 aggregates of the strict gate's suites in their declared options, 29 rose and 4 fell, each by less than its epsilon (0.0001), against 1.2.0, which met this item; the [record](v1.3.0-2026-12-14.md#quality) has the headline numbers |
| (b) TEDS ≥ docling | met | READoc arXiv `table_teds` 0.730 in READoc's declared options against docling's 0.656; opendataloader-bench TEDS 0.937 against docling's 0.879 |
| (c) fresh ≤ 1 ms/page, warm ≥ 2,000 pages/s | met | 0.878 ms fresh, 2,233 pages/s warm |
| (d) 24 h clean fuzzing per parser entry point; ASan sweep 0 crashes, 0 hangs | met | 28 targets, 24.9 h aggregate clean; ASan sweeps of 2,837 PDFs in five modes clean |
| (e) binary size, package size, peak RSS per document reported | met | below |

## (a) Quality and (b) tables

The harness converted every suite with the release's converter in the core's default options,
LaTeX mode, with the OCR add-on and in each suite's declared options: every conversion succeeded,
and every aggregate the strict gate reads is at or above 1.2.0's within 0.0001 (the record lists
the four that fell, by 0.00001 at most). With the add-on, olmOCR's headers and footers fell from
0.879 to 0.874, which no gate reads: two image-only pages are now OCR'd, and their running
header counts against the benchmark's `absent` tests (the record explains it). The comparisons
with the other tools in the [release check of 0.5.0](release-check-2026-11-24.md) hold with
1.3.0's numbers.

## (c) Speed

CPU 3, three fresh copies of 1.2.0's release code (`90736c6`, static) and three of 1.3.0's
(`b0f8ab4`), interleaved, 2026-12-13 19:57-20:19 UTC, nothing else running; each figure is the
mean over a version's three copies (how this release is judged: a binary file's place in the page
cache moves warm times by up to 0.5 % and multi-page times by up to 2 %; see the
[record](v1.3.0-2026-12-14.md#speed)):

| measure | 1.3.0 | bar |
|---|---|---|
| fresh-process median per odl document (native `posix_spawn` timer, 12 rotated rounds, `--images=none`) | 0.878 ms (1.2.0: 0.886 in the same run, −0.8 % paired) | ≤ 1 ms/page |
| warm throughput over the 200 odl pages (`--bench`, best of 3; median of three runs) | 2,233 pages/s (1.2.0: 2,237; A/A bound 0.21 %) | ≥ 2,000 pages/s |
| warm median / p95 per page | 0.369 / 0.708 ms | – |

The released program is the one the Release workflow builds on GitHub's runners, in the build
image as the runner builds it from `docker/build.Dockerfile`, whose C library is newer than the
local image's. The workflow's dry run on the release's code with the version raised (run
49162074402) built a static Linux binary of 4,621,352 B, whose output is the local build's in all
58,860 comparisons of the speed steps' ten option sets. Against 1.2.0's released program, three
copies of each, interleaved, 2026-12-14 00:51-01:13 UTC: fresh 0.878 against 0.886 ms (−0.7 %),
warm 0.12 % slower (A/A bound 0.33 %), the 27 multi-page documents 0.39 % slower on one worker
and 0.10 % on four (A/A bounds 0.93 % and 0.65 %).

## (d) Security

**Fuzzing:** 28 libFuzzer targets, one per parser entry point (the 27 of the last check and
`layout_figures` for the figure painter: a page's content drawn beside a captioned plot, its
figures painted and written as PNG), ASan and UBSan, 3,201-3,204 s each on `b0f8ab4` (89,666 s,
24.9 h aggregate) on six CPUs from 2026-12-13 20:23 to 2026-12-14 00:50 UTC, from the merged
corpora and 679 seed PDFs for the four targets that read whole documents:

|target|runs|target|runs|
|---|---|---|---|
|pdf_exact|583.1 M|text_program|1.8 M|
|common_ocr_protocol|168.2 M|text_cjk|1.5 M|
|image_jpx|130.1 M|layout_math|1.2 M|
|pdf_filters|57.8 M|text_bidi|1.2 M|
|text_repair|37.8 M|layout_tables|775 k|
|image_ccitt|32.9 M|layout_structure|589 k|
|image_jpeg|17.9 M|pdf_trees|484 k|
|common_serve|12.2 M|layout_content|367 k|
|text_outline|9.8 M|pdf_document|351 k|
|image_jbig2|8.5 M|text_cmap|261 k|
|image_decode|8.3 M|crypt_handler|183 k|
|ocr_server|6.6 M|layout_document|94 k|
|layout_imagerules|2.9 M|layout_pages|88 k|
|layout_forms|1.9 M|layout_figures|42 k|

28 of 28 clean, no finding. `layout_figures` runs the fewest inputs: each paints its figures and
its whole page at up to 150 dpi. Every committed regression input replays clean on the frozen code
(`python3 tools/fuzz.py replay`).

**ASan sweeps:** an ASan + UBSan build of `b0f8ab4` converted 2,837 PDFs (synthetic corpus, odl,
olmOCR born-digital, SafeDocs census sample) with images written and a 120 s cap per file, in
five modes (default, `--workers=1`, `--math=latex`, `--figures=png`, and
`--internal-links=keep --format=json --json-detail=words`): 0 crashes, 0 hangs, 0 sanitizer
reports in each. Fail-closed rejections: 1 password required (exit 11) and 3 corrupt beyond
repair or not a PDF (exit 10), all in SafeDocs, as for 1.2.0.

## Output identity

Every comparison below is of exit code, `--report` record and every output file, over the 5,886
documents of the speed steps' inputs (synthetic corpus, opendataloader-bench, olmOCR-Bench, READoc
dev and dev2, OmniParseBench's pages, 1,000 SafeDocs documents), against the static x64 program,
in seven option sets: images off, images written, LaTeX mode, JSON, `--figures=png`,
`--internal-links=keep` and JSON with `--json-detail=words` (images off in all but the second and
the fifth):

- **Linux arm64:** the static aarch64 program under qemu: 41,202 comparisons, 0 differ. One of
  them, SafeDocs 0000563 (17 MB) in JSON with words, outran the run's 300 s cap under emulation
  (1.5 s natively) and was compared again with a cap of 3,000 s, its document in all seven sets:
  identical.
- **libc++:** the program built with Clang and libc++ (the standard library of macOS and of the
  WebAssembly module): 41,202 comparisons, 0 differ.
- **macOS:** the Release workflow's dry run built the macOS programs on Apple silicon and Intel;
  CI's identity job, which compares the outputs' digests of Linux x64, Linux arm64 and both macOS
  builds over opendataloader-bench's 200 documents in four option sets, runs on the tag before the
  release is published.
- **WebAssembly:** the npm package's module against `--convert`, images off: 5,886 of 5,886
  identical.
- **Threads:** one `--convert` a document at `--workers=1` against `--workers=4`, in the sets
  above but the second: 35,316 comparisons, 0 differ.

## (e) Footprint

The sixteen core packages as the Release workflow's dry run built them on the release's code with
the version raised (run 49162074402; the tagged archives differ by a few bytes: their entries'
time is the tagged commit's, and the README sections they carry), and the OCR add-on's archives
as `tools/package.py` builds them here:

| artifact | Linux x64 (static) | Linux arm64 (static) | macOS arm64 | macOS x64 | Windows x64 |
|---|---|---|---|---|---|
| `rayopdf` | 4,621,352 B | 4,260,456 B | 3,211,160 B | 3,635,928 B | 5,984,848 B |
| core archive | 2,322,305 B | 2,158,729 B | 1,728,455 B | 1,888,260 B | 2,320,031 B |
| C++ API archive (`librayopdf.a`, header, example) | 2,155,093 B | 2,082,793 B | 1,886,371 B | 2,029,022 B | 2,254,992 B |
| Python wheel (`librayopdf.so`, `.dylib` or `rayopdf.dll` with the package) | 1,965,267 B | 1,896,312 B | 1,698,467 B | 1,855,314 B | 2,291,699 B |
| `rayopdf-ocr` (add-on) | 7,651,424 B | – | – | – | 7,846,661 B |
| add-on archive (with small, tiny and orientation models) | 36,056,090 B | – | – | – | 35,900,138 B |
| script pack archive (optional) | 21,101,028 B | – | – | – | 21,099,164 B |

The npm package, one for every platform, is 1,387,835 B (1.2.0: 1,345,507 B). The static Linux
`rayopdf` grew from 1.2.0's 4,536,280 B to 4,621,352 B (+1.9 %) and the Windows program from
5,918,368 B to 5,984,848 B (+1.1 %). By symbol sizes (both versions' code built with symbols),
most of the growth is the figure painter and its renderer (18 KB), the Markdown writer's spans,
anchors and figure links (17 KB), the anchors' resolution (7 KB), inflate's second decode loop
(5 KB) and the painting of a page's images for the OCR add-on (5 KB). The add-on grew by 64 B on
Linux and 1,300 B on Windows (1.2.0: 7,651,360 B and 7,845,361 B): the audit's fixes to its
engine.

Peak RSS per document of `rayopdf --convert` (static), measured with `wait4` from a small parent,
add-on not installed:

| documents | images off: median / p95 / max | images written: median / p95 / max |
|---|---|---|
| odl (200) | 1.8 / 2.1 / 7.5 MiB | 2.2 / 5.0 / 17.6 MiB |
| olmOCR born-digital (1,403) | 2.1 / 2.9 / 37.0 MiB | 2.5 / 5.5 / 38.8 MiB |
| synthetic development (216) | 1.7 / 3.4 / 4.0 MiB | 1.9 / 6.2 / 7.3 MiB |
| scanned development (362) | 1.4 / 1.9 / 2.1 MiB | 5.6 / 131.0 / 523.0 MiB |
| SafeDocs sample (1,000) | 3.0 / 14.6 / 230.4 MiB | 4.5 / 30.7 / 237.5 MiB |

Against 1.2.0's code measured the same way on the same day, the medians fell by 0.2 to 0.4 MiB
with images off (odl 2.2 → 1.8 MiB, SafeDocs 3.3 → 3.0 MiB) and by 0.1 to 0.4 MiB with images
written, the scans' 5.6 MiB excepted (not traced). The largest values are, as before, the input
file itself (mapped into memory) and JPEG 2000 and JPEG images, which are decoded whole.

## Builds

On the release code: release, ASan + UBSan and ThreadSanitizer 32 of 32 tests; Windows (Wine), OCR
and the wheel configuration (with `tests/verify_python.py`) 33 of 33; the arm64 configuration under
qemu 30 of 30 (the two tests that start the stand-in OCR add-on run on the native arm64 runner in
CI); the WebAssembly configuration 1 of 1 (`tests/verify_wasm.mjs` under Node.js); 0 warnings in a
fresh build of each, and of the static, libc++ and ASan builds of the identity runs and sweeps.
The arm64 builds ran in the `rayopdf-cross:1` image of `23997f7`, with the compiler and qemu it
pins. CI's runners build and test the macOS configurations on Apple silicon and Intel and the
Linux arm64 one natively. Every generated table matches its generator
(`gen_{text,cjk,bidi,math,model}_tables.py --check`); `tools/check_repo.py` 0 findings.
