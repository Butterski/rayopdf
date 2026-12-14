# Benchmark records

For a summary of where RayoPDF stands against other converters, see
[the benchmarks page](../benchmarks.md). This folder keeps the dated records it draws on.

Every record is a dated run of the harness that [evaluation.md](../development/evaluation.md)
specifies, on one machine (AMD Ryzen 5 PRO 4650GE, Docker). The roadmap's gates are stated
against the baselines; each version record compares RayoPDF with them.

## Current

| Record | Contents |
|---|---|
| [baselines-2026-11-05.md](baselines-2026-11-05.md) | The competitors on every suite, the census; the reference for every gate |
| [baselines-scanned-2026-11-07.md](baselines-scanned-2026-11-07.md) | The OCR references on the scanned suites |
| [baselines-readoc-dev-2026-11-10.md](baselines-readoc-dev-2026-11-10.md) | The READoc development split (`readoc-dev`): RayoPDF and the competitors on 300 READoc documents outside the holdout, beside their holdout scores |
| [baselines-2026-11-12.md](baselines-2026-11-12.md) | kordoc, which claims the top of opendataloader-bench: OCR off on every suite, its default on odl, its speed; what RayoPDF took from it after 0.1.0 |
| [baselines-readoc-dev2-2026-11-13.md](baselines-readoc-dev2-2026-11-13.md) | The second READoc development split (`readoc-dev2`): RayoPDF 0.1.1, docling, pymupdf and kordoc on 600 more READoc documents outside the other sets |
| [v1.4.0-2026-12-15.md](v1.4.0-2026-12-15.md) | The hidden-text release: text a reader cannot see left out by default (in the colour of what is under it, covered by opaque paint, or in a layer that is off) through the strict gate, the reading page and the layout view redesigned, a new terminal interface, the twenty-eighth speed round; every suite against 1.3.0, hidden text per development suite, speed against 1.3.0 over three copies of each binary, what the gate refused |
| [release-check-2026-12-15.md](release-check-2026-12-15.md) | 1.4.0 against the release bar: the 28-target fuzz campaign, ASan sweeps in five modes, the arm64, libc++ and WebAssembly builds' output and page threads against the static program with 1.4's options, speed, footprint |
| [v0.5.0-2026-11-24.md](v0.5.0-2026-11-24.md) | The release with `--figure-text=drop`, `--small-caps=keep`, `--tables=pipe-latex`, LaTeX by font codes and table, heading, list, footnote and furniture rules: every suite in its default and its declared options, core and bundle, the holdouts once; speed against 0.4.0; what the strict gate refused |
| [release-check-2026-11-24.md](release-check-2026-11-24.md) | 0.5.0 against the release bar, every item met: quality, READoc tables in READoc's declared options, speed, the 25-target fuzz campaign, ASan sweeps, footprint |
| [v0.1.0-2026-11-12.md](v0.1.0-2026-11-12.md) | The release: every suite, core and bundle, both math modes, the holdouts once; READoc tables on the three READoc sets with docling; speed against 0.0.12 |
| [release-check-2026-11-12.md](release-check-2026-11-12.md) | 0.1.0 against the release bar: quality, speed, the 24-target fuzz campaign, ASan sweeps, footprint |
| [v0.0.15-2026-11-11.md](v0.0.15-2026-11-11.md) | Round 7 and the validation split |
| [v0.0.14-2026-11-11.md](v0.0.14-2026-11-11.md) | Round 6: segment order on papers, the release bar's READoc arXiv keys in LaTeX mode |
| [v0.0.12-2026-11-10.md](v0.0.12-2026-11-10.md) | The comparison of speed with other tools |
| [release-check-2026-11-09.md](release-check-2026-11-09.md) | The first release check (0.0.10 and the 0.0.11 update): the bar not met then |

## History

Each version record links its predecessor.

| Version | Date | Record | Headline change |
|---|---|---|---|
| 0.0.1 | 2026-11-05 | [v0-2026-11-05.md](v0-2026-11-05.md) | The first converter against the baselines |
| 0.0.2 | 2026-11-06 | [v0.0.2-2026-11-06.md](v0.0.2-2026-11-06.md) | Tables, images, footnotes, right-to-left and CJK text |
| 0.0.3 | 2026-11-06 | [v0.0.3-2026-11-06.md](v0.0.3-2026-11-06.md) | odl headings and tables, code listings, the 24-hour fuzz campaign |
| 0.0.4 | 2026-11-06 | [v0.0.4-2026-11-06.md](v0.0.4-2026-11-06.md) | Page furniture, reading order, run-in headings; every odl metric at or above the best text-layer tool |
| 0.0.5 | 2026-11-06 | [v0.0.5-2026-11-06.md](v0.0.5-2026-11-06.md) | Borderless tables, every Adobe CJK CMap, the full Unicode bidi algorithm |
| 0.0.6 | 2026-11-06 | [v0.0.6-2026-11-06.md](v0.0.6-2026-11-06.md) | Table detection; olmOCR born-digital categories except `arxiv_math` at or above the best text-layer tool |
| 0.0.7 | 2026-11-07 | [v0.0.7-2026-11-07.md](v0.0.7-2026-11-07.md) | Tagged PDF, batch and serve, Windows build, ToUnicode repair, JPEG decoding, the OCR/ML gate |
| 0.0.8 | 2026-11-07 | [v0.0.8-2026-11-07.md](v0.0.8-2026-11-07.md) | The first performance campaign, output byte-identical to 0.0.7 |
| 0.0.9 | 2026-11-08 | [v0.0.9-2026-11-08.md](v0.0.9-2026-11-08.md) | The OCR add-on, scan codecs, glyph-shape recovery, exact recovery |
| 0.0.10 | 2026-11-09 | [v0.0.10-2026-11-09.md](v0.0.10-2026-11-09.md) | OCR scripts and rotation, performance rounds 2 and 3, a quality round |
| 0.0.11 | 2026-11-09 | [v0.0.11-2026-11-09.md](v0.0.11-2026-11-09.md) | Optional LaTeX math (`--math=latex`) |
| 0.0.12 | 2026-11-10 | [v0.0.12-2026-11-10.md](v0.0.12-2026-11-10.md) | Performance round 4: 2,215 pages/s warm, 0.885 ms fresh, pages on threads; output byte-identical to 0.0.11 |
| 0.0.13 | 2026-11-11 | [v0.0.13-2026-11-11.md](v0.0.13-2026-11-11.md) | Quality round 5 on scientific papers (READoc arXiv headings 0.473 → 0.688), the READoc development split, images on page threads |
| 0.0.14 | 2026-11-11 | [v0.0.14-2026-11-11.md](v0.0.14-2026-11-11.md) | Segment order and tables on papers (READoc arXiv seg_kt 0.981, table_teds 0.604, LaTeX mode); round 5's speed cost won back; two fuzz findings fixed |
| 0.0.15 | 2026-11-11 | [v0.0.15-2026-11-11.md](v0.0.15-2026-11-11.md) | Page furniture on single pages (olmOCR headers_footers 0.841), table headers, escaping; the READoc validation split, which showed round 7's table rules fitted the development split |
| 0.1.0 | 2026-11-12 | [v0.1.0-2026-11-12.md](v0.1.0-2026-11-12.md) | The first release ([release check](release-check-2026-11-12.md)): table dialect checked on the validation split, Unicode script forms; READoc arXiv tables released as the one open item |
| 0.1.1 | 2026-11-12 | [v0.1.1-2026-11-12.md](v0.1.1-2026-11-12.md) | Lists of contents, slide kickers, heading styles and paper title blocks taken from reading kordoc (odl 0.896 → 0.902) |
| 0.2.0 | 2026-11-13 | [v0.2.0-2026-11-13.md](v0.2.0-2026-11-13.md) | JSON output, page markers and front matter, the C++ API, library archives and a container image ([release check](release-check-2026-11-13.md)); table and furniture rules from a second READoc development split (odl 0.902 → 0.909); the add-on reads tables drawn as images |
| 0.3.0 | 2026-11-14 | [v0.3.0-2026-11-14.md](v0.3.0-2026-11-14.md) | `--plain`, `--tables=html`, `--furniture=keep`, chunks for retrieval and an HTML layout inspector; a C ABI, Python wheels and an npm package ([release check](release-check-2026-11-14.md)); declared benchmark profiles under a strict gate, DocLayNet and OmniParseBench suites; titles, heading levels, page numbers and LaTeX constructs (odl 0.909 → 0.915, 0.936 declared); no small model passed M9 |
| 0.4.0 | 2026-11-15 | [v0.4.0-2026-11-15.md](v0.4.0-2026-11-15.md) | `--tables=pipe` and `--quotes=ascii`, the edge-row furniture model in the core (M9), table rules and a minimum-cost formula tree ([release check](release-check-2026-11-15.md)); odl 0.936 → 0.941 declared, READoc arXiv tables 0.618 → 0.636 declared, synthetic TEDS 0.912 → 0.961 |
| 0.5.0 | 2026-11-24 | [v0.5.0-2026-11-24.md](v0.5.0-2026-11-24.md) | `--figure-text=drop`, `--small-caps=keep` and `--tables=pipe-latex`; LaTeX mode by font codes and arXiv spellings; table, heading, list, footnote and furniture rules; fourteen output-identical speed rounds ([release check](release-check-2026-11-24.md), every item of the bar met); odl 0.941 → 0.944 declared, READoc arXiv tables 0.636 → 0.730 declared, olmOCR arXiv math 0.721 → 0.860, headers and footers 0.850 → 0.891, instructions −4 % on odl |
| 1.0.0 | 2026-11-25 | [v1.0.0-2026-11-25.md](v1.0.0-2026-11-25.md) | The first stable release: 0.5.0's converter with public documentation, a benchmark summary, the mascot and `pip install rayopdf` ([release check](release-check-2026-11-25.md)) |
| 1.1.0 | 2026-11-26 | [v1.1.0-2026-11-26.md](v1.1.0-2026-11-26.md) | One output-identical speed round on the fresh process: 0.924 → 0.883 ms a page, page faults 152 → 132, 2,203 → 2,228 pages/s warm; the OCR add-on's ncnn engine only; edge rows v4, a table-run model and WebAssembly SIMD refused ([release check](release-check-2026-11-26.md)) |
| 1.2.0 | 2026-11-27 | [v1.2.0-2026-11-27.md](v1.2.0-2026-11-27.md) | Form fields and annotations as text (`--annotations`), JSON lines, words, outline, fields, annotations, links, labels and roles, `--format=html` and `text`, chunk overlap, standard input, a Haystack component; Linux arm64 and macOS, every platform's output the same; OmniParseBench tables +0.018, odl TEDS +0.003 ([release check](release-check-2026-11-27.md)) |
| 1.3.0 | 2026-12-14 | [v1.3.0-2026-12-14.md](v1.3.0-2026-12-14.md) | `--figures=png`, `--internal-links=keep`, JSON spans, Python images in memory and image descriptions in the loaders; the audit's sixteen fixes and sixteen more; OmniParseBench text +0.002 with the add-on, scripts' pooled CER 0.203 → 0.172; warm and fresh speed as 1.2.0's, instructions −0.28 % on odl ([release check](release-check-2026-12-14.md)) |
| 1.4.0 | 2026-12-15 | [v1.4.0-2026-12-15.md](v1.4.0-2026-12-15.md) | Text a reader cannot see left out by default (`--hidden-text`), the reading page (`--format=html`) and the layout view redesigned, grouped help, hints and a summary line on a terminal; odl 0.944 → 0.946 declared (MHS 0.927 → 0.931); the pass costs 1.3 % warm and 1.8 % fresh ([release check](release-check-2026-12-15.md)) |

## Naming

- `v<version>-<date>.md`: one record per version measured on the harness (`v0-2026-11-05.md`
  is 0.0.1, named before this rule).
- `baselines-<date>.md` and `baselines-<suite>-<date>.md`: the competitors without RayoPDF.
- `release-check-<date>.md`: a version against the release bar of the
  [roadmap](../development/roadmap.md#goal-and-release-bar).

Add each new record to this index in the same commit, and move the record it replaces from
Current to History.
