#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Print the Homebrew formula Formula/rayopdf.rb for the tap Butterski/homebrew-tap.

The formula installs the released program archives: macOS arm64 and x64, Linux arm64 and x64
(static). Their SHA-256 come from the release's SHA256SUMS; a missing archive exits 1. The
description is the first sentence of packaging/npm/package.json's description.

  python3 tools/homebrew.py --sums SHA256SUMS [--version V] > Formula/rayopdf.rb

V defaults to the contents of VERSION.
"""

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPOSITORY = "https://github.com/Butterski/rayopdf"

# (Homebrew OS block, CPU block, archive platform)
PLATFORMS = [
    ("on_macos", "on_arm", "macos-arm64"),
    ("on_macos", "on_intel", "macos-x64"),
    ("on_linux", "on_arm", "linux-arm64-static"),
    ("on_linux", "on_intel", "linux-x64-static"),
]


def read_sums(path):
    """Map each file name in a `sha256sum` listing to its SHA-256."""
    sums = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        match = re.fullmatch(r"([0-9a-fA-F]{64}) [ *](\S+)", line.strip())
        if match:
            sums[match.group(2)] = match.group(1).lower()
    return sums


def description():
    """The first sentence of the npm package's description, without a final full stop."""
    manifest = json.loads((ROOT / "packaging" / "npm" / "package.json").read_text(encoding="utf-8"))
    return re.split(r"(?<=\.)\s", manifest["description"].strip())[0].rstrip(".")


def formula(version, sums):
    """The formula's text. The URLs name the version, from which Homebrew reads it (`brew audit
    --strict` refuses a `version` line that repeats it)."""
    lines = [
        "class Rayopdf < Formula",
        f"  desc {json.dumps(description())}",
        f'  homepage "{REPOSITORY}"',
        '  license "Apache-2.0"',
        "",
    ]
    for system in ("on_macos", "on_linux"):
        lines.append(f"  {system} do")
        for os_block, cpu, platform in PLATFORMS:
            if os_block != system:
                continue
            name = f"rayopdf-{version}-{platform}.tar.gz"
            lines += [
                f"    {cpu} do",
                f'      url "{REPOSITORY}/releases/download/v{version}/{name}"',
                f'      sha256 "{sums[name]}"',
                "    end",
            ]
        lines += ["  end", ""]
    lines += [
        "  def install",
        '    bin.install "rayopdf"',
        '    prefix.install "NOTICE", "third_party"',
        "  end",
        "",
        "  test do",
        '    assert_equal "rayopdf #{version}", shell_output("#{bin}/rayopdf --version").strip',
        "  end",
        "end",
    ]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--sums", required=True, help="the release's SHA256SUMS file")
    parser.add_argument("--version", help="the release version (default: VERSION)")
    args = parser.parse_args()
    version = args.version or (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    sums = read_sums(args.sums)
    missing = [f"rayopdf-{version}-{platform}.tar.gz" for _, _, platform in PLATFORMS
               if f"rayopdf-{version}-{platform}.tar.gz" not in sums]
    if missing:
        for name in missing:
            print(f"homebrew.py: {args.sums} has no line for {name}", file=sys.stderr)
        return 1
    sys.stdout.write(formula(version, sums))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
