// SPDX-License-Identifier: Apache-2.0
// What the command line writes for a person at a terminal (roadmap D7): colour and Unicode only
// when the stream is a terminal that takes them, the summary line of a conversion, and the
// nearest option or value for a mistyped one. Pure functions apart from IsTerminal and StyleFor,
// which ask the platform; nothing here runs when the output goes to a pipe or a file.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace RayoPdf::Terminal {

struct TermStyle {
    bool colour = false;   // SGR escape sequences
    bool unicode = false;  // characters past ASCII (the check mark, arrows, middle dots)
};

// Whether the standard stream `stream` (1 output, 2 error) is a terminal: isatty on POSIX, a
// console handle (GetConsoleMode succeeds) on Windows.
bool IsTerminal(int stream);

// The style of the standard stream `stream`. Colour: a terminal, NO_COLOR unset or empty, TERM
// not "dumb", and on Windows a console that turns on its escape sequence processing. Unicode: on
// POSIX when the first set of LC_ALL, LC_CTYPE and LANG names UTF-8 (or utf8, any case), on
// Windows when the console's output code page is 65001.
TermStyle StyleFor(int stream);

// `text` in the SGR attributes `sgr` ("1;31" bold red), reset after it; `text` alone without colour.
std::string Paint(const TermStyle& style, std::string_view sgr, std::string_view text);

// The candidate nearest to `word` by edit distance (insertions, deletions and substitutions of
// bytes), the first of equals, when that distance is at most 2 and at most a third of the word's
// length; else "".
std::string Suggest(std::string_view word, const std::vector<std::string_view>& candidates);

// One --convert that succeeded. `hiddenText`: the characters left out as hidden text, of every
// reason.
struct SummaryData {
    std::string_view input, output;
    uint64_t pages = 0, images = 0, pagesWithoutText = 0, hiddenText = 0;
    bool ocrMissing = false;  // pages needed the OCR add-on and it was not found
    double milliseconds = 0;
};

// The summary line of one conversion, with its line break:
//   unicode  "✓ IN → OUT · 12 pages · 9.1 ms · 3 images · 1 page without text (install the OCR
//            add-on) · 41 hidden characters left out"
//   ASCII    "IN -> OUT, 12 pages, 9.1 ms, 3 images, ..."
// The segments after the time only when they are not zero; the time in ms to one decimal below a
// second, else in s to two. With colour the check mark is green and the last two segments yellow.
std::string FormatSummary(const SummaryData& data, const TermStyle& style);

// The summary line of a --batch, with its line break: "✓ 12 files → markdown/ · 340 pages · 0.42 s",
// and " · 1 failed" (red with colour) when documents failed. `folder` gets a trailing '/'.
std::string FormatBatchSummary(uint64_t files, std::string_view folder, uint64_t pages, double milliseconds,
                               uint64_t failed, const TermStyle& style);

} // namespace RayoPdf::Terminal
