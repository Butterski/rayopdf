#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate src/hot.ld and src/hot_data.ld, the GNU ld scripts that group the code a fresh
conversion runs and the read-only data it reads.

A one-shot `rayopdf --convert` faults its code and its read-only data in by 64 KiB windows of the
executable (the kernel's fault-around). Release builds put every function and every variable in a
section of its own (-ffunction-sections, -fdata-sections); this script finds the sections a set of
documents executes or reads and writes two linker scripts that place them, most used first, in an
output section before .text and one after .rodata:

  SECTIONS { .text.hot : { *(.text._ZN...) ... *libc.a:malloc.o(.text) ... } } INSERT BEFORE .text;
  SECTIONS { .rodata.hot : { *(.rodata._ZN...) ... *libc.a:vfprintf.o(.rodata) ... } } INSERT AFTER .rodata;

CMake passes both scripts to GNU ld for Release builds of the command line on Linux x86-64 (the
release and the static config); .rodata.hot stays in the read-only, non-executable segment of
.rodata. Placement changes no output byte. A name that no longer exists matches nothing and is
ignored, so a stale list is harmless; it only stops helping. Regenerate them after larger changes
to the code every conversion runs (the method of RayoMD's scripts/hot_sections.py at ef106ca,
Apache-2.0, same author):

  python3 tools/dev.py build --config release
  python3 tools/dev.py build --config static
  python3 tools/dev.py --image rayopdf-perf:2 run --mount benchmark-output:/src/benchmark-output:ro -- \\
      python3 tools/hot_sections.py --build-dir build/release --build-dir build/static --jobs 3

For each build directory the script relinks rayopdf from its objects with a link map and without
the current scripts (the link command of the Ninja build, `ninja -t commands rayopdf`), runs
`valgrind --tool=callgrind --dump-instr=yes` on a fresh `--convert ... --images=none` of every
document, and maps each executed instruction to the input section that holds it. It then runs
`valgrind --tool=lackey --trace-mem=yes` on the same conversion, streamed, and maps each address
loaded (or modified) to the .rodata input section that holds it, less the load bias that lines
the trace's instructions up with what the callgrind run executed. Code sections are ordered by
the share of the first tier's conversions (the odl-bench PDFs, or the --doc documents) that ran
them, in steps of 5 %, then by the share of the second tier's (the synthetic fixtures) in steps of
5 %, then by their place in the default layout: within a step the functions of one source file
keep their order, so code that runs together stays together (an exact count order parts code run
by 398 of 400 conversions from code run by all 400; it made the warm loop 1 % slower). Data
sections are ordered by how many conversions of the first tier read them, then of the second,
then by size and place.
Data stays in .rodata when ld merges it (.rodata.str*, .rodata.cst*) or when it is larger than
64 KiB and fewer than 95 % of the first tier's conversions read it. Archive members without
function or data sections (glibc's in the static build) and generic section names of single
objects are named with their file.

Documents: from the evaluation harness's corpus (--corpus, default benchmark-output/eval, made by
tools/eval.py): every odl-bench PDF and four synthetic fixtures of eight producers, or those given
with --doc. Needs valgrind, ninja and the compiler the build directories were configured with (the
rayopdf-perf:2 image has them); Python 3 standard library only.
"""

from __future__ import annotations

import argparse
import bisect
import concurrent.futures
import os
import re
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# The default documents, relative to the corpus folder: every odl-bench PDF (the first tier), then
# the synthetic fixtures (the second).
ODL = Path("data") / "odl-bench" / "pdfs"
PRODUCERS = ["chromium", "libreoffice", "libreoffice-tagged", "rayomd", "rayomd-pdfua", "rayomd-tech", "typst",
             "xelatex"]
FIXTURES = ["c01-headings", "c02-paragraphs", "c06-tables", "d02-business-report"]

# Section names that more than one object uses: only with their file they name one section.
GENERIC = {".text", ".text.unlikely", ".text.hot", ".text.startup", ".text.exit", ".rodata"}

# Read-only data left in .rodata: what ld merges (.rodata.str1.1, .rodata.cst8, also with a
# function's name between: .rodata._ZN....str1.1), and sections over this size that fewer than
# WIDE_SHARE of the first tier's conversions read.
MERGED = re.compile(r"\.rodata(\.\S+)?\.(str\d+\.\d+|cst\d+)$")
LARGE = 64 * 1024
WIDE_SHARE = 0.95
# Code is ranked in steps of 1/RANK_STEPS of a tier's conversions, rounded up.
RANK_STEPS = 20

# One instruction (`I  0010a2c4,3`, group 1 "I"), load or modify (` L 04a3b0c0,8`) of lackey's trace.
TRACE = re.compile(rb"^(?:(I)  | [LM] )([0-9a-f]+),", re.M)


def default_documents(corpus: Path) -> tuple[list[Path], list[Path]]:
    odl = sorted((corpus / ODL).glob("*.pdf"))
    if not odl:
        raise SystemExit(f"hot_sections: no PDF in {corpus / ODL} (make the corpus with tools/eval.py, or give "
                         "--corpus or --doc)")
    synthetic = [corpus / "corpus" / p / f"{f}.pdf" for p in PRODUCERS for f in FIXTURES]
    missing = [str(d) for d in synthetic if not d.is_file()]
    if missing:
        raise SystemExit(f"hot_sections: {len(missing)} documents missing, first {missing[0]} "
                         "(make the corpus with tools/eval.py, or give --corpus or --doc)")
    return odl, synthetic


def parse_map(path: Path, prefix: str) -> list[tuple[str, int, int, str]]:
    """Input sections of the executable whose names start with `prefix`: (name, address, size, file)."""
    sections = []
    pending = None
    started = False
    name = re.escape(prefix) + r"\S*"
    for line in path.read_text(errors="replace").splitlines():
        if not started:
            started = line.startswith("Linker script and memory map")
            continue
        if pending is not None:
            m = re.match(r"\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$", line)
            if m:
                sections.append((pending, int(m.group(1), 16), int(m.group(2), 16), m.group(3).strip()))
            pending = None
            continue
        m = re.match(rf" ({name})\s*$", line)
        if m:
            pending = m.group(1)
            continue
        m = re.match(rf" ({name})\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$", line)
        if m:
            sections.append((m.group(1), int(m.group(2), 16), int(m.group(3), 16), m.group(4).strip()))
    return sorted((s for s in sections if s[2] > 0), key=lambda s: s[1])


def pattern(name: str, file: str) -> str:
    """The input section description of one section in a GNU ld script."""
    m = re.match(r"(.*/)?([^/]+\.a)\(([^)]+)\)$", file)
    if m:
        archive = re.sub(r"-\d+(\.\d+)*\.a$", "-*.a", m.group(2))  # libm-2.39.a: any glibc
        return f"*{archive}:{m.group(3)}({name})"
    if name in GENERIC:
        return f"*{os.path.basename(file)}({name})"
    return f"*({name})"


def executed_addresses(callgrind_out: Path, binary: Path) -> tuple[set[int], int | None]:
    """The instruction addresses the profiled binary itself executed, and main's lowest one."""
    addresses = set()
    in_binary = False
    current_fn = ""
    main_low = None
    for line in callgrind_out.read_text(errors="replace").splitlines():
        if line.startswith("ob="):
            in_binary = Path(line[3:].strip()).name == binary.name
        elif line.startswith("fn="):
            current_fn = line[3:].strip()
        elif in_binary and line.startswith("0x"):
            address = int(line.split()[0], 16)
            addresses.add(address)
            if current_fn == "main" and (main_low is None or address < main_low):
                main_low = address
    return addresses, main_low


def traced_addresses(command: list[str], cwd: Path) -> tuple[set[int], set[int]]:
    """The instructions lackey's trace of `command` runs, and the addresses it loads or modifies."""
    seen: set[tuple[bytes, bytes]] = set()
    tail = b""
    with subprocess.Popen(command, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as proc:
        while True:
            chunk = proc.stdout.read(1 << 24)
            if not chunk:
                break
            cut = chunk.rfind(b"\n") + 1
            block, tail = tail + chunk[:cut], chunk[cut:]
            seen.update(TRACE.findall(block))
    instructions, loads = set(), set()
    for kind, address in seen:
        (instructions if kind else loads).add(int(address, 16))
    return instructions, loads


def trace_bias(instructions: set[int], executed: set[int], main: int, doc: Path) -> int:
    """Where lackey's run put the binary: the whole number of pages that moves main's entry onto a traced
    instruction and most of what the callgrind run executed (link addresses) onto traced ones too.
    Callgrind gives addresses within the object, lackey the process's."""
    sample = sorted(executed)[::max(1, len(executed) // 256)]
    best, score = 0, -1
    for address in instructions:
        bias = address - main
        if bias % 4096 == 0:
            hits = sum(1 for link in sample if link + bias in instructions)
            if hits > score:
                best, score = bias, hits
    if score < 0.9 * len(sample):
        raise SystemExit(f"hot_sections: lackey's trace of {doc} does not run what callgrind's did")
    return best


def sections_hit(sections: list[tuple[str, int, int, str]], starts: list[int], addresses, bias: int) -> set[int]:
    """The indexes of `sections` that hold one of `addresses`, less `bias`."""
    hit = set()
    for address in addresses:
        address -= bias
        at = bisect.bisect_right(starts, address) - 1
        if at >= 0 and address < sections[at][1] + sections[at][2]:
            hit.add(at)
    return hit


# What every worker of one build reads (set by `start`).
BUILD: dict = {}


def start(build: dict) -> None:
    BUILD.update(build)


def profile(doc: Path) -> tuple[set[int], set[int]]:
    """The code and data sections (indexes) one conversion of `doc` uses, in the worker's own folder."""
    binary, work, valgrind = BUILD["binary"], BUILD["work"] / f"job{os.getpid()}", BUILD["valgrind"]
    work.mkdir(exist_ok=True)
    convert = [str(binary), "--convert", str(doc.resolve()), str(work / "out.md"), "--images=none"]
    out = work / "cg.out"
    subprocess.run([valgrind, "--tool=callgrind", "--dump-instr=yes", "--compress-pos=no", "--compress-strings=no",
                    f"--callgrind-out-file={out}"] + convert,
                   cwd=work, check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    addresses, main_low = executed_addresses(out, binary)
    if main_low is None:
        raise SystemExit(f"hot_sections: main not found in the profile of {doc}")
    bias = main_low - BUILD["main"]  # where callgrind puts a PIE
    code = sections_hit(BUILD["code"], BUILD["code_starts"], addresses, bias)
    instructions, loads = traced_addresses([valgrind, "--tool=lackey", "--trace-mem=yes", "--log-fd=1"] + convert,
                                           work)
    bias = trace_bias(instructions, {address - bias for address in addresses}, BUILD["main"], doc)
    data = sections_hit(BUILD["data"], BUILD["data_starts"], loads, bias)
    return code, data


def symbol_address(binary: Path, name: str) -> int:
    out = subprocess.run(["nm", "--defined-only", str(binary)], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name and parts[1] in "Tt":
            return int(parts[0], 16)
    raise SystemExit(f"hot_sections: no symbol {name} in {binary}")


def link_command(build: Path) -> list[str]:
    """The command that links rayopdf in `build`, as Ninja runs it (`: && c++ ... && :`)."""
    out = subprocess.run(["ninja", "-C", str(build), "-t", "commands", "rayopdf"], capture_output=True, text=True,
                         check=True).stdout
    lines = [line for line in out.splitlines() if re.search(r"(^|\s)-o rayopdf(\s|$)", line)]
    if not lines:
        raise SystemExit(f"hot_sections: no link command of rayopdf in {build}")
    words = shlex.split(lines[-1])
    while words and words[0] in (":", "&&"):
        words.pop(0)
    if "&&" in words:
        words = words[:words.index("&&")]
    return words


def relink(build: Path, work: Path) -> tuple[Path, Path]:
    args = [a for a in link_command(build) if a != "-s" and not re.match(r"-Wl,-T,.*hot(_data)?\.ld$", a)]
    out = args.index("-o")
    binary, map_file = work / f"{build.name}-rayopdf", work / f"{build.name}.map"
    args[out + 1] = str(binary)
    args.insert(1, f"-Wl,-Map={map_file}")
    subprocess.run(args, cwd=build, check=True)
    return binary, map_file


def write_script(path: Path, head: list[str], name: str, keys: list[str], insert: str) -> None:
    lines = head + ["SECTIONS", "{", f"  {name} :", "  {"]
    lines += [f"    {key}" for key in keys]
    lines += ["  }", "}", insert, ""]
    path.write_text("\n".join(lines))
    print(f"{path}: {len(keys)} sections", file=sys.stderr)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--build-dir", action="append", required=True, type=Path,
                        help="a configured and built Release tree (Ninja); repeat for the release and the static build")
    parser.add_argument("--corpus", type=Path, default=ROOT / "benchmark-output" / "eval",
                        help="the evaluation harness's output folder, for the default documents")
    parser.add_argument("--doc", action="append", type=Path, help="a PDF to convert (repeatable; replaces the default)")
    parser.add_argument("--out", type=Path, default=ROOT / "src" / "hot.ld")
    parser.add_argument("--out-data", type=Path, default=ROOT / "src" / "hot_data.ld")
    parser.add_argument("--valgrind", default="valgrind")
    parser.add_argument("--jobs", type=int, default=1, help="documents profiled at once")
    args = parser.parse_args()

    if args.doc:
        tiers = [args.doc, []]
    else:
        tiers = list(default_documents(args.corpus))
    docs = [(doc, tier) for tier, group in enumerate(tiers) for doc in group]
    # Per pattern: conversions of the first and of the second tier that used it.
    uses: dict[str, list[int]] = {}
    order: dict[str, tuple[int, int]] = {}
    data_uses: dict[str, list[int]] = {}
    data_order: dict[str, tuple[int, int]] = {}
    data_size: dict[str, int] = {}
    data_runs: dict[str, int] = {}  # first-tier conversions of the builds whose map has the pattern
    with tempfile.TemporaryDirectory(prefix="rayopdf-hot-") as temp:
        work = Path(temp)
        for index, build in enumerate(args.build_dir):
            build = build.resolve()
            binary, map_file = relink(build, work)
            code = parse_map(map_file, ".text")
            data = [s for s in parse_map(map_file, ".rodata") if not MERGED.match(s[0])]
            for name, address, size, file in data:
                key = pattern(name, file)
                data_size[key] = max(data_size.get(key, 0), size)
                data_order.setdefault(key, (index, address))
            for key in {pattern(name, file) for name, _, _, file in data}:
                data_runs[key] = data_runs.get(key, 0) + len(tiers[0])
            shared = {"binary": binary, "work": work, "valgrind": args.valgrind, "main": symbol_address(binary, "main"),
                      "code": code, "code_starts": [s[1] for s in code], "data": data,
                      "data_starts": [s[1] for s in data]}
            with concurrent.futures.ProcessPoolExecutor(max_workers=args.jobs, initializer=start,
                                                        initargs=(shared,)) as pool:
                results = list(pool.map(profile, [doc for doc, _ in docs]))
            for (doc, tier), (code_hit, data_hit) in zip(docs, results):
                for at in code_hit:
                    name, address, _, file = code[at]
                    key = pattern(name, file)
                    uses.setdefault(key, [0, 0])[tier] += 1
                    order.setdefault(key, (index, address))
                for at in data_hit:
                    name, _, _, file = data[at]
                    data_uses.setdefault(pattern(name, file), [0, 0])[tier] += 1
                print(f"{build.name}: {doc.name}: {len(code_hit)} code sections, {len(data_hit)} data sections",
                      file=sys.stderr)

    runs = [len(group) * len(args.build_dir) for group in tiers]

    def step(key: str, tier: int) -> int:
        return -(-uses[key][tier] * RANK_STEPS // runs[tier]) if runs[tier] else 0

    ranked = sorted(uses, key=lambda key: (-step(key, 0), -step(key, 1), order[key]))
    write_script(args.out, [
        "/* The code fresh conversions run, grouped before .text so that they fault in fewer pages.",
        "   Generated by tools/hot_sections.py; regenerate it with that script, never by hand.",
        "   Names that no longer exist match nothing. */",
    ], ".text.hot", ranked, "INSERT BEFORE .text;")
    placed = [key for key in data_uses
              if data_size[key] <= LARGE or data_uses[key][0] >= WIDE_SHARE * data_runs.get(key, 0) > 0]
    placed.sort(key=lambda key: (-data_uses[key][0], -data_uses[key][1], data_size[key], data_order[key]))
    write_script(args.out_data, [
        "/* The read-only data fresh conversions read, grouped after .rodata so that they fault in fewer",
        "   pages. Generated by tools/hot_sections.py; regenerate it with that script, never by hand.",
        "   Names that no longer exist match nothing. */",
    ], ".rodata.hot", placed, "INSERT AFTER .rodata;")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
