// SPDX-License-Identifier: Apache-2.0
// Core tests of src/common/terminal: the summary lines, the nearest option and colour (codes
// 3100-3119).
#include "check.h"
#include "common/terminal.h"

#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace RayoPdf;
using Terminal::TermStyle;

constexpr TermStyle kAscii{false, false};
constexpr TermStyle kUnicode{false, true};
constexpr TermStyle kColour{true, true};

void TestSummary() {
    Terminal::SummaryData data;
    data.input = "paper.pdf";
    data.output = "paper.md";
    data.pages = 12;
    data.milliseconds = 9.14;
    // Only the pages and the time when nothing else is to say.
    RAYOPDF_CHECK(Terminal::FormatSummary(data, kUnicode) ==
                      "\xE2\x9C\x93 paper.pdf \xE2\x86\x92 paper.md \xC2\xB7 12 pages \xC2\xB7 9.1 ms\n",
                  3100);
    data.images = 3;
    data.pagesWithoutText = 1;
    data.ocrMissing = true;
    data.hiddenText = 41;
    RAYOPDF_CHECK(Terminal::FormatSummary(data, kUnicode) ==
                      "\xE2\x9C\x93 paper.pdf \xE2\x86\x92 paper.md \xC2\xB7 12 pages \xC2\xB7 9.1 ms "
                      "\xC2\xB7 3 images \xC2\xB7 1 page without text (install the OCR add-on) "
                      "\xC2\xB7 41 hidden characters left out\n",
                  3101);
    // ASCII, singular counts, seconds from 1000 ms, and the add-on named only when it was missing.
    data.pages = 1;
    data.images = 1;
    data.pagesWithoutText = 2;
    data.ocrMissing = false;
    data.hiddenText = 1;
    data.milliseconds = 1234;
    RAYOPDF_CHECK(Terminal::FormatSummary(data, kAscii) ==
                      "paper.pdf -> paper.md, 1 page, 1.23 s, 1 image, 2 pages without text, 1 hidden character "
                      "left out\n",
                  3102);
    // Colour: a green check mark, the warnings yellow.
    data.images = 0;
    data.hiddenText = 0;
    data.milliseconds = 0.5;
    RAYOPDF_CHECK(Terminal::FormatSummary(data, kColour) ==
                      "\x1b[32m\xE2\x9C\x93\x1b[0m paper.pdf \xE2\x86\x92 paper.md \xC2\xB7 1 page \xC2\xB7 0.5 ms "
                      "\xC2\xB7 \x1b[33m2 pages without text\x1b[0m\n",
                  3103);
}

void TestBatchSummary() {
    RAYOPDF_CHECK(Terminal::FormatBatchSummary(12, "markdown", 340, 4200, 0, kUnicode) ==
                      "\xE2\x9C\x93 12 files \xE2\x86\x92 markdown/ \xC2\xB7 340 pages \xC2\xB7 4.20 s\n",
                  3104);
    RAYOPDF_CHECK(Terminal::FormatBatchSummary(1, "out/", 1, 3.24, 1, kAscii) ==
                      "1 file -> out/, 1 page, 3.2 ms, 1 failed\n",
                  3105);
    RAYOPDF_CHECK(Terminal::FormatBatchSummary(2, "out", 0, 10, 2, kColour) ==
                      "\x1b[32m\xE2\x9C\x93\x1b[0m 2 files \xE2\x86\x92 out/ \xC2\xB7 0 pages \xC2\xB7 10.0 ms "
                      "\xC2\xB7 \x1b[31m2 failed\x1b[0m\n",
                  3106);
}

void TestSuggest() {
    const std::vector<std::string_view> options = {"--format", "--figure-text", "--figures", "--furniture", "--json"};
    RAYOPDF_CHECK(Terminal::Suggest("--figure", options) == "--figures", 3107);
    const std::vector<std::string_view> formats = {"markdown", "json", "chunks", "inspect", "text", "html"};
    RAYOPDF_CHECK(Terminal::Suggest("mardown", formats) == "markdown", 3108);
    RAYOPDF_CHECK(Terminal::Suggest("--zzz", options).empty(), 3109);
    // Two letters swapped are two edits, allowed in a word of six or more.
    RAYOPDF_CHECK(Terminal::Suggest("--fromat", options) == "--format", 3110);
    // A short word allows a third of its length: one edit in "jsn", none in "js".
    RAYOPDF_CHECK(Terminal::Suggest("jsn", formats) == "json" && Terminal::Suggest("js", {"jx"}).empty(), 3111);
    // Equally near candidates: the first.
    RAYOPDF_CHECK(Terminal::Suggest("--tab", {"--tax", "--tad"}) == "--tax", 3112);
}

void TestPaint() {
    RAYOPDF_CHECK(Terminal::Paint(kColour, "1;31", "rayopdf:") == "\x1b[1;31mrayopdf:\x1b[0m", 3113);
    RAYOPDF_CHECK(Terminal::Paint(kUnicode, "1;31", "rayopdf:") == "rayopdf:", 3114);
}

} // namespace

int main() {
    TestSummary();
    TestBatchSummary();
    TestSuggest();
    TestPaint();
    return 0;
}
