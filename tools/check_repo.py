#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check the repository's own rules (AGENTS.md) that need no build.

Usage:
  python3 tools/check_repo.py            # exit 1 and one line per finding when a rule is broken

Checks, over the files git tracks:
  - no generated material is tracked (build trees, benchmark output, PDFs, binaries, models);
  - every own Python, shell, Dockerfile, C and C++ file carries its SPDX line (first line, or the
    line after a shebang or a Dockerfile syntax directive);
  - README.md has the H2 sections tools/package.py copies, and its Status names VERSION;
  - every record under docs/benchmarks/ is linked from docs/benchmarks/README.md;
  - relative links in the Markdown documents point at tracked files, and so do their relative
    HTML src and srcset attributes (the README's images);
  - every fuzz target is named tests/fuzz/fuzz_<module>_<name>.cpp for a module under src/;
  - the public prose (PROSE_FILES) has no dashes, emoji, double hyphens or the wording AI
    writing is known for (PROSE_RULES), outside fenced blocks, code spans, HTML tags and link
    targets.
"""

from __future__ import annotations

import argparse
import re
import subprocess
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
SPDX = "SPDX-License-Identifier: Apache-2.0"
GENERATED = re.compile(r"(^build/|^benchmark-output/|\.(pdf|exe|dll|so|a|o|onnx|param|bin|png|jpg|jp2|gcda)$|^rayopdf$)")
README_SECTIONS = ("Status", "Usage", "License")
PROSE_FILES = (
    "README.md", "docs/README.md", "docs/guide/*.md", "docs/benchmarks.md", "docs/benchmarks/README.md",
    "CONTRIBUTING.md", "SECURITY.md", "skills/rayopdf/SKILL.md", "skills/rayopdf/references/json.md",
    "python/rayopdf/__init__.py", "packaging/npm/rayopdf.d.ts", "packaging/npm/package.json",
    "tools/build_wheel.py",
)
PROSE_RULES = tuple((name, re.compile(pattern)) for name, pattern in (
    ("dash", r"[\u2014\u2013]"),
    ("emoji", r"[\U0001F300-\U0001FAFF\u2705\u2728\u2B50]"),
    ("vocabulary", r"(?i)\b(delv(e|es|ed|ing)|tapestry|testament|pivotal|vibrant|showcas(e|es|ed|ing)|"
                   r"foster(s|ed|ing)?|garner(s|ed|ing)?|interplay|intricate|intricacies|crucial|seamless(ly)?|"
                   r"leverag(e|es|ed|ing)|groundbreaking|renowned|breathtaking|stunning|nestled|boasts?|"
                   r"ever-evolving|blazing(ly)?|lightning[- ]fast|cutting[- ]edge|world[- ]class|game[- ]chang\w+|"
                   r"effortless(ly)?|supercharg\w+|empower\w*|streamlin\w+)\b"),
    ("parallelism", r"(?i)\bnot (just|merely|simply|only) [^.\n]{0,80}\bbut\b"),
    ("significance", r"(?i)\b(plays? an? (key|vital|crucial|pivotal|significant) role|is a testament|"
                     r"marks? a (shift|turning point)|setting the stage)\b"),
    ("filler", r"(?i)\b(in order to|due to the fact that|at this point in time|in the event that|"
               r"has the ability to|it is (important|worth) (to note|noting)|it should be noted)\b"),
    ("signposting", r"(?i)\b(let'?s (dive|explore|break|take a look)|here'?s what you need to know|"
                    r"without further ado|in conclusion|to sum up|deep dive)\b"),
    ("tropes", r"(?i)\b(at its core|the real question is|what really matters|the heart of the matter|"
               r"in today's|rapidly evolving)\b"),
    ("chat", r"(?i)\b(I hope this helps|let me know if|feel free to|great question|you'?re absolutely right)\b"),
    ("hedging", r"(?i)\b(could|might|may) (potentially|possibly)\b"),
    ("double hyphen", r"\w -- \w"),
))


def tracked() -> list[str]:
    out = subprocess.run(["git", "-C", str(REPO), "ls-files"], capture_output=True, text=True, check=True).stdout
    return [line for line in out.splitlines() if line]


def spdx_missing(path: str) -> bool:
    name = Path(path).name
    if path.startswith("third_party/"):
        return False
    if name.endswith((".py", ".sh")) or name.endswith(".Dockerfile") or name == "Dockerfile":
        marker = "# " + SPDX
    elif name.endswith((".cpp", ".h", ".c")):
        marker = "// " + SPDX
    else:
        return False
    lines = (REPO / path).read_text(encoding="utf-8", errors="replace").splitlines()[:2]
    if lines and lines[0].startswith(("#!", "# syntax=")):  # a shebang or a Dockerfile directive
        lines = lines[1:]
    return not lines or lines[0].strip() != marker


def without_code(text: str) -> str:
    """The text without fenced blocks and code spans."""
    text = re.sub(r"(?ms)^```.*?^```", "", text)
    return re.sub(r"`[^`\n]*`", "", text)


def markdown_links(text: str) -> list[str]:
    """Targets of [text](target) outside fenced blocks and code spans."""
    return re.findall(r"\]\(([^)\s]+)\)", without_code(text))


def html_sources(text: str) -> list[str]:
    """Targets of HTML src and srcset attributes outside fenced blocks and code spans; each
    candidate of a srcset counts, without its width or density."""
    targets = []
    for name, value in re.findall(r'\b(src|srcset)="([^"]*)"', without_code(text)):
        candidates = value.split(",") if name == "srcset" else [value]
        targets += [c.split()[0] for c in candidates if c.split()]
    return targets


def resolve(document: str, target: str) -> str:
    """A relative target of `document` as a path from the repository's root ("" for itself)."""
    local = target.split("#", 1)[0]
    resolved = (Path(document).parent / local).as_posix() if local else document
    parts: list[str] = []
    for part in resolved.split("/"):
        if part == "..":
            if parts:
                parts.pop()
        elif part not in ("", "."):
            parts.append(part)
    return "/".join(parts)


def prose_text(text: str) -> str:
    """The text with fenced blocks, code spans, HTML tags and link targets blanked by spaces, so
    line numbers stay."""
    blank = lambda match: re.sub(r"[^\n]", " ", match.group(0))  # noqa: E731
    text = re.sub(r"(?ms)^\s*```.*?^\s*```", blank, text)
    text = re.sub(r"`[^`\n]*`", blank, text)
    text = re.sub(r"<[^>\n]*>", blank, text)
    return re.sub(r"\]\([^)\n]*\)", blank, text)


def prose_findings(path: str, text: str) -> list[str]:
    findings = []
    for number, line in enumerate(prose_text(text).splitlines(), 1):
        for name, rule in PROSE_RULES:
            for match in rule.finditer(line):
                excerpt = line[max(0, match.start() - 30):match.end() + 30].strip()
                findings.append(f"{path}:{number}: prose: {name}: {excerpt}")
    return findings


def main() -> int:
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    files = tracked()
    known = set(files)
    directories = {str(Path(f).parent) for f in files} | {str(p) for f in files for p in Path(f).parents}
    findings: list[str] = []

    for path in files:
        if GENERATED.search(path):
            findings.append(f"{path}: generated material is tracked")
        if spdx_missing(path):
            findings.append(f"{path}: no SPDX line")

    readme = (REPO / "README.md").read_text(encoding="utf-8")
    sections = {line[3:].strip() for line in readme.splitlines() if line.startswith("## ")}
    for section in README_SECTIONS:
        if section not in sections:
            findings.append(f"README.md: no section '{section}' (tools/package.py copies it)")
    version = (REPO / "VERSION").read_text(encoding="utf-8").strip()
    status = readme.split("## Status", 1)[-1].split("\n## ", 1)[0]
    if version not in status:
        findings.append(f"README.md: the Status section does not name version {version}")

    index = (REPO / "docs/benchmarks/README.md").read_text(encoding="utf-8")
    for path in files:
        if path.startswith("docs/benchmarks/") and path.endswith(".md") and Path(path).name != "README.md":
            if f"({Path(path).name})" not in index:
                findings.append(f"{path}: not linked from docs/benchmarks/README.md")

    for path in files:
        if not path.endswith(".md") or path.startswith(("third_party/", "eval/fixtures/")):
            continue
        text = (REPO / path).read_text(encoding="utf-8")
        for target in markdown_links(text):
            if re.match(r"^[a-z][a-z0-9+.-]*:|^#", target):
                continue
            resolved = resolve(path, target)
            if resolved and resolved not in known and resolved not in directories:
                findings.append(f"{path}: link to {target} points at nothing tracked")
        for target in html_sources(text):
            if re.match(r"^[a-z][a-z0-9+.-]*:|^#|^//", target):
                continue
            if resolve(path, target) not in known:
                findings.append(f"{path}: image {target} is not a tracked file")

    modules = {Path(f).parts[1] for f in files if f.startswith("src/") and len(Path(f).parts) > 2}
    for path in files:
        if path.startswith("tests/fuzz/fuzz_") and path.endswith(".cpp"):
            match = re.match(r"tests/fuzz/fuzz_([a-z0-9]+)_[a-z0-9_]+\.cpp$", path)
            if not match or match.group(1) not in modules:
                findings.append(f"{path}: not named fuzz_<module>_<name>.cpp for a module under src/")

    prose = subprocess.run(["git", "-C", str(REPO), "ls-files", "--", *PROSE_FILES],
                           capture_output=True, text=True, check=True).stdout.split()
    for path in prose:
        findings += prose_findings(path, (REPO / path).read_text(encoding="utf-8"))

    for finding in findings:
        print(finding)
    print(f"check_repo: {len(files)} tracked files, {len(findings)} findings")
    return 1 if findings else 0


if __name__ == "__main__":
    raise SystemExit(main())
