# Release check of 1.4.0, 2026-12-15

RayoPDF 1.4.0 against the release bar of
[roadmap.md](../development/roadmap.md#goal-and-release-bar). The release's code is `58d1d52`
(frozen on 2026-12-14; the commit after it changes documents and the version). Quality numbers
are those of [v1.4.0-2026-12-15.md](v1.4.0-2026-12-15.md), measured on `c6feb62`, whose converter
writes this one's output (each later commit output-identical over 58,860 comparisons); speed,
footprint, the ASan sweeps, the output identity runs and the fuzz campaign ran on `58d1d52`. Same
machine and harness as [the baselines](baselines-2026-11-05.md).

**Result: every item of the bar holds, as for 1.3.0.**

| item | status | detail |
|---|---|---|
| (a) quality ≥ best text-layer tool; NID and MHS ≥ docling | met | of the 98 aggregates of the development and validation suites in their declared options, 12 rose and 9 fell, eight of them by less than the strict gate's epsilon (0.0001); DocLayNet's furniture F1 on its test split fell by 0.00044, its gate base reset by decision of 2026-12-14; the holdouts' aggregates did not change. The [record](v1.4.0-2026-12-15.md#quality) has the headline numbers |
| (b) TEDS ≥ docling | met | READoc arXiv `table_teds` 0.730 in READoc's declared options against docling's 0.656; opendataloader-bench TEDS 0.937 against docling's 0.879 |
| (c) fresh ≤ 1 ms/page, warm ≥ 2,000 pages/s | met | 0.895 ms fresh, 2,202 pages/s warm |
| (d) 24 h clean fuzzing per parser entry point; ASan sweep 0 crashes, 0 hangs | met | 28 targets, 24.9 h aggregate clean; ASan sweeps of 2,837 PDFs in five modes clean |
| (e) binary size, package size, peak RSS per document reported | met | below |

## (a) Quality and (b) tables

The harness converted every suite with the release's converter in the core's default options,
LaTeX mode, with the OCR add-on and in each suite's declared options: every conversion succeeded,
and every aggregate the strict gate reads is at or above 1.3.0's within 0.0001 but one.
DocLayNet's furniture F1 on its test split fell from 0.5080 to 0.5076 as the hidden text left out
changed what the furniture rules read (on a development page, an invisible "PAGE HEADER"
placeholder had stood for the header). The gate's base for both DocLayNet furniture metrics was
reset to the new values by decision of 2026-12-14. No other tool is measured on DocLayNet, so
item (a) does not read it. The comparisons with the other tools in the
[release check of 0.5.0](release-check-2026-11-24.md) hold with 1.4.0's numbers.

## (c) Speed

CPU 3, three fresh copies of 1.3.0's release code (`a551667`, static) and three of 1.4.0's
(`58d1d52`), interleaved, 2026-12-14 21:21-21:43 UTC, nothing else running; each figure is the
mean over a version's three copies (see the [record](v1.4.0-2026-12-15.md#speed)):

| measure | 1.4.0 | bar |
|---|---|---|
| fresh-process median per odl document (native `posix_spawn` timer, 12 rotated rounds, `--images=none`) | 0.895 ms (1.3.0: 0.879 in the same run, +1.8 % paired) | ≤ 1 ms/page |
| warm throughput over the 200 odl pages (`--bench`, best of 3; median of three runs) | 2,202 pages/s (1.3.0: 2,231; A/A bound 0.28 %) | ≥ 2,000 pages/s |
| warm median / p95 per page | 0.373 / 0.710 ms | n/a |

The bar holds. The hidden-text pass, on by default, costs 1.3 % of the warm time and 1.8 % of the
fresh time against 1.3.0; the record explains where.

The released program is the one the Release workflow builds on GitHub's runners, in the build
image as the runner builds it from `docker/build.Dockerfile`, whose C library is newer than the
local image's. The workflow's dry run on the release's code with the version raised (run
49401580465) built a static Linux binary of 4,713,792 B, whose output is the local build's in all
58,860 comparisons of the speed steps' ten option sets. Against 1.3.0's released program, three
copies of each, interleaved, 2026-12-15 02:49-03:12 UTC: fresh 0.895 against 0.879 ms (+1.8 %),
warm 1.09 % slower (A/A bound 0.30 %), the 27 multi-page documents 2.46 % slower on one worker
and 0.34 % on four (A/A bounds 0.55 % and 5.73 %).

## (d) Security

**Fuzzing:** 28 libFuzzer targets, one per parser entry point (those of the last check;
`layout_content` now sets the input between the paints the hidden-text pass reads, draws it once
more in an optional content group that is off, and converts the page in both hidden-text modes),
ASan and UBSan, 3,201-3,203 s each on `58d1d52` (89,653 s, 24.9 h aggregate) on six CPUs from
2026-12-14 21:49 to 2026-12-15 02:18 UTC, from the merged corpora and 679 seed PDFs for the four
targets that read whole documents:

|target|runs|target|runs|
|---|---|---|---|
|pdf_exact|497.5 M|layout_forms|1.8 M|
|common_ocr_protocol|186.3 M|layout_math|1.2 M|
|image_jpx|140.2 M|text_cjk|826 k|
|pdf_filters|67.4 M|text_bidi|747 k|
|text_repair|34.9 M|layout_tables|663 k|
|image_ccitt|26.2 M|layout_structure|517 k|
|image_jpeg|20.5 M|pdf_trees|270 k|
|text_outline|15.9 M|pdf_document|218 k|
|common_serve|13.1 M|text_cmap|213 k|
|image_decode|6.7 M|layout_content|196 k|
|image_jbig2|6.2 M|crypt_handler|130 k|
|ocr_server|5.4 M|layout_document|90 k|
|layout_imagerules|2.7 M|layout_pages|84 k|
|text_program|2.6 M|layout_figures|39 k|

28 of 28 clean, no finding. Every committed regression input replays clean on the frozen code
(`python3 tools/fuzz.py replay`).

**ASan sweeps:** an ASan + UBSan build of `58d1d52` converted 2,837 PDFs (synthetic corpus, odl,
olmOCR born-digital, SafeDocs census sample) with images written and a 120 s cap per file, in
five modes (default, `--workers=1`, `--math=latex`, `--figures=png`, and
`--internal-links=keep --format=json --json-detail=words`): 0 crashes, 0 hangs, 0 sanitizer
reports in each. Fail-closed rejections: 1 password required (exit 11) and 3 corrupt beyond
repair or not a PDF (exit 10), all in SafeDocs, as for 1.3.0.

## Output identity

Every comparison below is of exit code, `--report` record and every output file, over the 5,886
documents of the speed steps' inputs (synthetic corpus, opendataloader-bench, olmOCR-Bench, READoc
dev and dev2, OmniParseBench's pages, 1,000 SafeDocs documents), against the static x64 program,
in ten option sets: images off, images written, LaTeX mode, JSON, `--figures=png`,
`--internal-links=keep`, JSON with `--json-detail=words`, `--format=html`, `--format=inspect` and
`--hidden-text=keep` (images off in all but the second and the fifth):

- **Linux arm64:** the static aarch64 program under qemu: 58,860 comparisons, 0 differ. Three of
  them outran the run's 300 s cap under emulation: SafeDocs 0000563 (17 MB) in JSON with words,
  as for 1.3.0, and SafeDocs 0000888 (3.9 MB) in JSON with words and as the layout view (1.2 to
  1.8 s natively). Both documents were compared again in all ten sets with a cap of 3,000 s:
  identical.
- **libc++:** the program built with Clang and libc++ (the standard library of macOS and of the
  WebAssembly module): 58,860 comparisons, 0 differ.
- **macOS:** the Release workflow's dry run built the macOS programs on Apple silicon and Intel;
  CI's identity job, which compares the outputs' digests of Linux x64, Linux arm64 and both macOS
  builds over opendataloader-bench's 200 documents in four option sets, runs on the tag before the
  release is published.
- **WebAssembly:** the npm package's module against `--convert`, images off, as HTML, as the
  layout view and with `--hidden-text=keep`: 5,886 of 5,886 identical in each.
- **Threads:** one `--convert` a document at `--workers=1` against `--workers=4`, in the first
  seven sets but the second: 35,316 comparisons, 0 differ.
- **Keep:** `--hidden-text=keep` against 1.3.0's program in the byte gate's ten option sets
  (58,860 comparisons, 0 differ), checked when each hidden-text step landed.

## (e) Footprint

The sixteen core packages as the Release workflow's dry run built them on the release's code with
the version raised (run 49401580465; the tagged archives differ by a few bytes: their entries'
time is the tagged commit's, and the README sections they carry), and the OCR add-on's archives
as `tools/package.py` builds them here:

| artifact | Linux x64 (static) | Linux arm64 (static) | macOS arm64 | macOS x64 | Windows x64 |
|---|---|---|---|---|---|
| `rayopdf` | 4,713,792 B | 4,343,968 B | 3,305,480 B | 3,717,176 B | 6,123,275 B |
| core archive | 2,366,111 B | 2,200,789 B | 1,767,372 B | 1,928,238 B | 2,364,838 B |
| C++ API archive (`librayopdf.a`, header, example) | 2,206,397 B | 2,135,244 B | 1,927,089 B | 2,072,669 B | 2,311,773 B |
| Python wheel (`librayopdf.so`, `.dylib` or `rayopdf.dll` with the package) | 1,999,648 B | 1,929,187 B | 1,726,304 B | 1,888,274 B | 2,329,867 B |
| `rayopdf-ocr` (add-on) | 7,651,424 B | n/a | n/a | n/a | 7,846,661 B |
| add-on archive (with small, tiny and orientation models) | 36,056,283 B | n/a | n/a | n/a | 35,900,343 B |
| script pack archive (optional) | 21,101,194 B | n/a | n/a | n/a | 21,099,369 B |

The npm package, one for every platform, is 1,408,862 B (1.3.0: 1,387,835 B). The static Linux
`rayopdf` grew from 1.3.0's 4,621,352 B to 4,713,792 B (+2.0 %) and the Windows program from
5,984,848 B to 6,123,275 B (+2.3 %): the hidden-text pass, the reader HTML's style and the layout
view's page. The add-on is 1.3.0's.

Peak RSS per document of `rayopdf --convert` (static), measured with `wait4` from a small parent,
add-on not installed:

| documents | images off: median / p95 / max | images written: median / p95 / max |
|---|---|---|
| odl (200) | 1.9 / 2.3 / 7.9 MiB | 2.4 / 5.3 / 17.9 MiB |
| olmOCR born-digital (1,403) | 2.2 / 3.0 / 41.4 MiB | 2.6 / 5.7 / 41.6 MiB |
| synthetic development (216) | 1.9 / 3.5 / 4.0 MiB | 2.1 / 6.4 / 7.3 MiB |
| scanned development (362) | 1.6 / 2.0 / 2.2 MiB | 5.6 / 131.3 / 523.1 MiB |
| SafeDocs sample (1,000) | 3.3 / 14.7 / 231.9 MiB | 4.7 / 31.0 / 236.6 MiB |

Against 1.3.0's release check, the medians rose by 0.1 to 0.3 MiB: the hidden-text pass keeps a
page's paint records and its grids. The largest olmOCR document rose from 37.0 to 41.4 MiB with
images off, its record grid (bounded at 4 MB). The largest values are, as before, the input file
itself (mapped into memory) and JPEG 2000 and JPEG images, which are decoded whole.

## Builds

On the release code: release, ASan + UBSan and ThreadSanitizer 34 of 34 tests; Windows (Wine), OCR
and the wheel configuration (with `tests/verify_python.py`) 35 of 35; the arm64 configuration under
qemu 32 of 32 (the two tests that start the stand-in OCR add-on run on the native arm64 runner in
CI);
the WebAssembly configuration 1 of 1 (`tests/verify_wasm.mjs` under Node.js); 0 warnings in a
fresh build of each, and of the static, arm64, libc++, ASan and WebAssembly builds of the identity
runs and sweeps. CI's runners build and test the macOS configurations on Apple silicon and Intel
and the Linux arm64 one natively. Every generated table matches its generator
(`gen_{text,cjk,bidi,math,model}_tables.py --check`); `tools/check_repo.py` 0 findings.
