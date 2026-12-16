# Contributing

RayoPDF converts PDFs to Markdown in its own C++17 code: one small static binary, fast enough to
run per file, and explicit about what it could not read. Contributions are welcome when they keep
that shape. [AGENTS.md](AGENTS.md) holds the rules in short form; this file says how to work with
them.

## Priorities

- The core is its own code, with no runtime. It links no third-party library, and a new
  dependency needs a permissive licence and a measured reason
  ([roadmap D2](docs/development/roadmap.md#d2-dependencies)). The OCR add-on is a separate
  program and is never linked into `rayopdf`.
- Input is untrusted. Every loop over input is bounded and every limit fails closed
  ([roadmap D8](docs/development/roadmap.md#d8-limits)). A new parser comes with a fuzz target.
- Claims are measured. Quality is what the evaluation harness scores, and speed is what a pinned
  A/B shows. Both are recorded with date, machine and versions.
- Nothing generated goes into the repository: no PDFs, corpora, models, images, build trees or
  benchmark output. The exceptions are written by a script from tracked text: the generated
  tables and model dumps (below), and the README's SVG images `docs/assets/readme/*.svg` and
  `docs/assets/branding/social-card.svg`.

## Build and test

The compilers live in a Docker image; nothing is installed on the host. Requirements: Linux,
Docker and Python 3.10 or newer.

```sh
python3 tools/dev.py image                    # rayopdf-build:3, once
python3 tools/dev.py build                    # build/release/rayopdf
python3 tools/dev.py test --config asan       # core tests and the CLI verifier, ASan + UBSan
python3 tools/dev.py test --config tsan       # the same under ThreadSanitizer
python3 tools/dev.py test --config windows    # rayopdf.exe and rayopdf.dll (MinGW-w64), tested under Wine
python3 tools/dev.py image --name wheel       # rayopdf-wheel:1 (manylinux_2_28), once
python3 tools/dev.py test --config wheel      # librayopdf.so and the Python package (tests/verify_python.py)
python3 tools/dev.py image --name wasm        # rayopdf-wasm:1 (Emscripten), once
python3 tools/dev.py test --config wasm       # the WebAssembly module and the npm package (tests/verify_wasm.mjs)
python3 tools/dev.py image --name cross       # rayopdf-cross:1 (GCC for aarch64, qemu-user, Clang + libc++), once
python3 tools/dev.py test --config arm64      # the Linux arm64 build, its tests under qemu-aarch64-static
python3 tools/fuzz.py replay                  # every fuzz target over the committed regressions
python3 tools/check_repo.py                   # the repository's rules that need no build
```

The image is pinned: its base by digest and every package from one Ubuntu snapshot (the date in
`docker/build.Dockerfile`), so one commit builds into the same bytes on every machine, GitHub's
runners included. Moving the snapshot (a newer compiler or glibc) is a change of its own, with a
new image tag.

`--config static` builds the release's Linux x64 binary profile-guided, in three stages: rayopdf
instrumented, the PDFs `tools/pgo_corpus.py` writes converted with it (one process a document,
single-threaded, in name order, the option sets taken in turn), and the build that uses that
profile. The corpus is generated, never committed, and its bytes are pinned (`DIGEST` in the
script; a change to the generator pins its new digest in the same commit). `--config
static-plain` is the same build without a profile.

On a Mac the configs `macos` (the CLI, `librayopdf.a`, the core tests and the CLI verifier) and
`macos-lib` (`librayopdf.dylib` and the Python package) run with the host's toolchain instead,
which `tools/dev.py` pins: Xcode 16.4 (`DEVELOPER_DIR`, by default
`/Applications/Xcode_16.4.app/Contents/Developer`), CMake 3.31.6 and Ninja 1.13.2
(`python3 -m pip install cmake==3.31.6 ninja==1.13.2`, in a virtual environment). Elsewhere it
refuses them; nobody needs a Mac for a change, since CI runs them (below).

```sh
python3 tools/dev.py test --config macos      # build/macos/rayopdf for this Mac's architecture
python3 tools/dev.py test --config macos-lib  # librayopdf.dylib and tests/verify_python.py
```

Before a change is proposed: `test --config asan` passes, a fresh build has no compiler
warning and `tools/check_repo.py` finds nothing (the Repository Hygiene workflow runs it on
every push). Changes to threads also pass `--config tsan`; changes to files, paths or processes also
pass `--config windows`; changes to the C ABI or the Python package (`python/`) also pass
`--config wheel` and `--config windows`; changes to the C ABI or the npm package
(`packaging/npm/`) also pass `--config wasm`; changes to the add-on pass `--config ocr` (image
`rayopdf-ocr:2`); changes to CMake or to code under a platform's `#if` also pass `--config arm64`.

The CI workflow (`.github/workflows/ci.yml`) runs the same commands in the same image on pull
requests and once a night when master changed: the release build without warnings, the tests in
release and ASan + UBSan, and the fuzz regressions; on a tag `v*` and by hand
(`gh workflow run ci.yml`) also ThreadSanitizer, Windows, the wheel config and the wasm config,
on GitHub's arm64 runner (`ubuntu-24.04-arm`) the release build, the tests in release and
ASan + UBSan, the fuzz regressions and the wheel config natively for Linux arm64, and on the
`macos-15` (arm64) and `macos-15-intel` (x64) runners the `macos` and `macos-lib` configs and the
CLI over the fuzz regressions with four page threads; then its identity job compares the output
hashes of the four platforms over odl-bench (`tools/bench.py hashes`, four option sets). It does
not run on pushes to master.

Tests live in `tests/test_<module>[_<part>].cpp`, each check with its own code from the range
`tests/check.h` lists, and build the PDFs they read in memory. `tests/verify_cli.py` checks the
built binary from outside.

## Changing what a parser accepts

Every parser of untrusted input has a libFuzzer target `tests/fuzz/fuzz_<module>_<name>.cpp`.
Run the targets of the code you changed (`python3 tools/fuzz.py run --seconds 600 --targets
fuzz_<module>_<name>`), and commit the minimized input of anything it finds under
`tests/fuzz/regressions/<target>/` together with the fix.

## Changing the output

Output quality is measured by the harness of
[evaluation.md](docs/development/evaluation.md) (`tools/eval.py`; its § Commands); the public
summary of the results is [docs/benchmarks.md](docs/benchmarks.md).

- Work against the development suites. The holdouts (the `weasyprint` producer, the `readoc`
  suite) are scored as aggregates only and never inspected per document.
- A rule is general: it speaks of geometry, typography and structure, not of one document. It
  comes with a core test.
- Report the change of every development aggregate, not only the one the change was made for.
- A version measured on the harness gets a record `docs/benchmarks/v<version>-<date>.md`, added to
  [the index](docs/benchmarks/README.md) in the same commit.

## Changing the speed

[performance.md](docs/development/performance.md) has the method and what was tried;
`tools/bench.py` measures (performance.md § Rerunning; `--help` has every option). `BASE` is the
binary of the commit before, `NEW` the changed one, both kept as files outside `build/`:

```sh
docker build -f docker/perf.Dockerfile -t rayopdf-perf:2 docker       # the measuring image, once
E=benchmark-output/eval; O=$E/data/odl-bench/pdfs
python3 tools/bench.py identical --a BASE --b NEW --input $E/corpus --input $O   # same output
python3 tools/bench.py instr --bin base=BASE --bin new=NEW --doc DOC.pdf --opt=--images=none
python3 tools/bench.py warm  --bin base=BASE --bin new=NEW --dir $O --opt=--images=none
python3 tools/bench.py fresh --bin base=BASE --bin new=NEW --dir $O --opt=--images=none
python3 tools/bench.py pages --bin NEW --dir MULTIPAGE-PDFS             # per --workers count
python3 tools/bench.py serve --bin base=BASE --bin new=NEW --dir $O --opt=--images=none   # --serve
python3 tools/bench.py tools --bin NEW --doc NAME=DOC.pdf               # against the other tools
```

- The output stays byte-identical (Markdown, image files, exit codes, `--report` records) on the
  whole corpus and for every `--workers` count, unless changing it is the purpose
  (`bench.py identical`: 0 differ).
- Instruction counts decide (`bench.py instr`: callgrind per conversion, no fixture more than
  0.3 % up), counted on `--config static-plain` builds, where the code alone changes them (the
  profile of `--config static` moves with every change); times (`warm`, `fresh`) are reported
  from one pinned, otherwise idle CPU, base and candidate interleaved, with the line `bench.py`
  prints first: machine, CPU, date.
- One step is one commit with its numbers. An attempt that lost goes into performance.md's
  "Tried and rejected" with its numbers, so that it is not tried again blindly.
- `src/hot.ld` and `src/hot_data.ld` are generated (`tools/hot_sections.py`); regenerate them after
  hot code or data moved.

## Generated tables

`src/text/*_data.cpp`, `src/layout/math_data.cpp` and `src/layout/model_data.cpp` are written by
`tools/gen_*_tables.py` only. `model_data.cpp` holds the small models' decision trees from the
trained dumps `eval/models/<name>.json` and `<name>.meta.json` (written by `eval/train/<name>.py`,
docs/development/evaluation.md § Training data of the small models). After changing a generator
or a model, regenerate and check: `python3 tools/gen_<name>_tables.py --check`.

The README's banner, terminal demo and charts (`docs/assets/readme/*.svg`, light and dark) and
the social preview card (`docs/assets/branding/social-card.svg`) are written by
`tools/gen_readme_assets.py` only, from `docs/benchmarks.md` (the speed table and the
opendataloader-bench table), the README's sizes table, the logo `docs/assets/branding/rayopdf.svg`
and the terminal transcript `docs/assets/readme/demo.txt`. After changing one of those, run
`python3 tools/gen_readme_assets.py`; `--check` writes nothing and names each file that differs
(the Repository Hygiene workflow runs it).

## Writing

The public text (the README, `docs/README.md`, the user guides, the benchmark summary, this
file, `SECURITY.md`, the Agent Skill, the package descriptions and the Python and TypeScript
doc comments) follows the house style. Use British spelling with -ize, sentence-case headings,
"a" for "per" (`2,233 pages a second`), and numbers with their date and scope. Where another
tool leads, say so. Write plain sentences: no bold lead-ins on list items, no semicolon chains,
no table cells over about 300 characters (move the detail into prose), and no asides that
anchor a fact to the version that added it.

`python3 tools/check_repo.py` checks that text, outside fenced blocks, code spans, HTML tags and
link targets. It reports `path:line: prose: RULE: excerpt` for em and en dashes (write `n/a` in
an empty table cell), emoji, a spaced double hyphen, and the wording AI writing is known for:
its vocabulary (`delve`, `crucial`, `seamless`, `leverage` and others), `not just X but Y`,
inflated significance, filler such as `in order to`, signposting such as `let's dive in`,
tropes such as `at its core`, chat phrases and stacked hedges (`may potentially`).
`PROSE_RULES` in the script holds the exact patterns.

## Versions and releases

`VERSION` holds the version; CMake and `tools/package.py` read it, and the README's Status section
names it (change both in one commit). `tools/package.py` builds the release archives byte for
byte reproducibly from already-built binaries; it copies the README's title block and its
`Status`, `Usage` and `License` sections, so those three headings stay; the same excerpt is the
Python wheel's description (`tools/build_wheel.py`), so it must read well on its own, offline.
It puts into each archive the licences of what that archive holds (`LICENSES` in the script: a
new file under `third_party/licenses/` is added there).

A release is a tag `v<VERSION>` on a commit of master:

```sh
V=$(cat VERSION)
gh workflow run release.yml              # optional dry run: the core archives as workflow artifacts
git tag v$V && git push origin v$V
```

The tag starts two workflows. CI runs every configuration, ThreadSanitizer and Windows included.
Release stops unless the tag is `v<VERSION>`, builds `--config static`, `--config windows` and
`--config arm64` in their images, `--config wheel` in `rayopdf-wheel:1` (on `ubuntu-latest` and
natively on `ubuntu-24.04-arm`), `--config wasm` in `rayopdf-wasm:1` and `--config macos` and
`macos-lib` on the `macos-15` and `macos-15-intel` runners, packages them twice to check the bytes
repeat, and makes a **draft** release with the sixteen core packages and `SHA256SUMS`: the
programs `rayopdf-$V-linux-x64-static.tar.gz`, `rayopdf-$V-linux-arm64-static.tar.gz`,
`rayopdf-$V-macos-arm64.tar.gz`, `rayopdf-$V-macos-x64.tar.gz` and `rayopdf-$V-windows-x64.zip`,
the C++ API's `rayopdf-lib-$V-<platform>` for the same five platforms (`librayopdf.a`, which those
builds' `rayopdf_bundle` target merges from the modules, with its header and example), the Python
wheels `rayopdf-$V-py3-none-manylinux_2_28_x86_64.whl`, `…-manylinux_2_28_aarch64.whl`,
`…-macosx_11_0_arm64.whl`, `…-macosx_10_15_x86_64.whl` and `…-win_amd64.whl`
(`tools/build_wheel.py`: the package with `librayopdf.so`, `librayopdf.dylib` or `rayopdf.dll`)
and the npm package `rayopdf-$V.tgz` (the WebAssembly module). After the release is published,
the user runs the PyPI workflow, `gh workflow run pypi.yml -f tag=v$V`: it checks the five wheels
against `SHA256SUMS` and uploads them through PyPI's trusted publishing, whose publisher names
this repository, the workflow `pypi.yml` and the environment `pypi` (the wheels' description is
`tools/package.py`'s README excerpt, whose links and images point at the tag). The user also
publishes the npm package with 2FA: `npm publish ./rayopdf-$V.tgz --access public`. The Release workflow's `container` job builds the image of
`packaging/container/Dockerfile` from the Linux archive, checks that it prints its version and
converts a one-page PDF, and pushes it as `ghcr.io/butterski/rayopdf:$V` and `:latest`.

The OCR add-on's archives need the `rayopdf-ocr:2` image (the ncnn runtime and the models; its
build took 6 minutes on 2026-11-25), so they are built locally from the tagged commit and
attached to the draft:

```sh
git checkout v$V
python3 tools/dev.py image --name ocr                        # rayopdf-ocr:2, once
python3 tools/dev.py test --config ocr                       # the add-on and its tests
python3 tools/dev.py build --config ocr-windows --target rayopdf-ocr
python3 tools/dev.py --image rayopdf-ocr:2 run -- \
    sh -c 'rm -rf build/ocr-models && cp -r /opt/ocr/models build/ocr-models'
rm -rf build/dist && mkdir -p build/dist
gh release download v$V --dir build/dist --pattern "rayopdf-$V-*" --pattern "rayopdf-$V.tgz" \
    --pattern "rayopdf-lib-$V-*"                             # the sixteen core packages
for part in ocr-linux ocr-windows ocr-scripts-linux ocr-scripts-windows; do
    python3 tools/package.py --only $part                    # SHA256SUMS: every archive in build/dist
done
(cd build/dist && sha256sum -c SHA256SUMS)                   # twenty packages
gh release upload v$V build/dist/rayopdf-ocr-* build/dist/SHA256SUMS --clobber
```

`SHA256SUMS` then lists all twenty packages, the sixteen core ones with the bytes the workflow built.
Publish the draft (`gh release edit v$V --draft=false`) once CI has passed on the tag and the
version has its record under `docs/benchmarks/`.

The Homebrew tap `Butterski/homebrew-tap` takes each published release. `tools/homebrew.py`
writes its formula from the release's `SHA256SUMS`; commit it to the tap and push:

```sh
gh release download v$V --dir build/dist --pattern SHA256SUMS --clobber
python3 tools/homebrew.py --sums build/dist/SHA256SUMS > ../homebrew-tap/Formula/rayopdf.rb
```

## Licence

RayoPDF is Apache-2.0, and contributions are accepted under it. Every own source file starts with
its SPDX line. Code forked from another project names its origin and commit in its header comment
and is listed in [NOTICE](NOTICE). GPL or AGPL code and data (PyMuPDF/MuPDF, Poppler, marker, Grok)
are never copied into the repository: such tools run as black boxes inside the evaluation images
only.
