// SPDX-License-Identifier: Apache-2.0
// Core tests of src/layout: the layout and semantic stages on pages built glyph by glyph, then the
// whole conversion on PDFs built in memory (tests/pdf_builder.h), and the output options (front
// matter, page markers, JSON). Exit codes 400-499, 700-749, 1900-1949, 2400-2449, 2450-2469,
// 2585-2599 and 3000-3049.
#include "check.h"
#include "pdf_builder.h"
#include "test_files.h"

#include "common/file.h"
#include "common/utf8.h"
#include "layout/convert.h"
#include "layout/glyph_box.h"
#include "layout/lines.h"
#include "layout/math.h"
#include "layout/metadata.h"
#include "layout/ocr_route.h"
#include "layout/page.h"
#include "layout/path_box.h"
#include "layout/pipeline.h"
#include "layout/reading_order.h"
#include "text/repair.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace RayoPdf;
using namespace RayoPdf::Layout;

namespace {

// Appends `text` to `page` as glyphs of `size` points from (x, y), each `advance` em wide; a
// space is a space glyph. Returns the x after the text.
float AddText(PageData& page, std::string_view text, float x, float y, float size, uint16_t flags = 0,
              float advance = 0.5f) {
    size_t at = 0;
    uint32_t cp = 0;
    size_t length = 0;
    while (Utf8::Decode(text, at, cp, length)) {
        Glyph g;
        const float w = advance * size;
        g.u0 = x, g.u1 = x + w, g.vb = y - 0.2f * size, g.vt = y + 0.8f * size, g.v = y;
        g.size = size;
        g.text = static_cast<uint32_t>(page.text.size());
        page.text.append(text.substr(at, length));
        g.textLength = static_cast<uint16_t>(length);
        g.flags = flags;
        if (cp == ' ') g.flags |= kGlyphSpace;
        page.glyphs.push_back(g);
        x += w;
        at += length;
    }
    return x;
}

PageData NewPage(int number) {
    PageData page;
    page.number = number;
    page.width = 612;
    page.height = 792;
    return page;
}

std::string Run(std::vector<PageData>& pages, const std::vector<OutlineEntry>& outline = {}) {
    std::string md;
    ConvertReport report;
    std::vector<PageTextQuality> quality(pages.size());
    ConvertPages(pages, quality, outline, false, md, report);
    return md;
}

bool Contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

void Show(const char* name, const std::string& md) {
    if (std::getenv("RAYOPDF_TEST_VERBOSE")) std::fprintf(stderr, "--- %s\n%s", name, md.c_str());
}

// A line's glyph texts appended by runs: a glyph whose text is out of page-text order, or runs past
// its end, starts a new run, and the bytes equal the glyph-by-glyph texts.
void TestGlyphTextRuns() {
    PageData page = NewPage(1);
    page.text = "abcdef";
    const uint32_t offsets[] = {2, 0, 4, 5};
    const uint16_t lengths[] = {2, 2, 1, 4};  // the last follows "e" but runs past the text: "f"
    for (uint32_t i = 0; i < 4; ++i) {
        Glyph g;
        g.text = offsets[i];
        g.textLength = lengths[i];
        page.glyphs.push_back(g);
        page.lineGlyphs.push_back(i);
    }
    Line line;
    line.count = 4;
    std::string text;
    AppendGlyphTexts(page, line, 0, 4, text);
    RAYOPDF_CHECK(text == "cdabef", 448);
    std::vector<std::string> runs;
    ForGlyphTextRuns(page, line, 0, 4, [&](std::string_view run) { runs.emplace_back(run); });
    RAYOPDF_CHECK(runs.size() == 4 && runs[0] == "cd" && runs[1] == "ab" && runs[2] == "e" && runs[3] == "f",
                  449);
}

void TestWordGaps() {
    std::vector<PageData> pages{NewPage(1)};
    // "Hello" and "world" with a gap and no space glyph; kerning-sized gaps inside words.
    float x = AddText(pages[0], "Hel", 72, 700, 10);
    x = AddText(pages[0], "lo", x + 0.2f, 700, 10);
    AddText(pages[0], "world", x + 3, 700, 10);
    const std::string md = Run(pages);
    Show("word gaps", md);
    RAYOPDF_CHECK(md == "Hello world\n", 400);
}

// Lines 1-3 (and 4-5) of a paragraph wrapped around a three-line initial at x 72, then a column
// on the right; `cap` draws the initial first in content order, followed by a space glyph.
std::string DropCapPage(bool cap) {
    std::vector<PageData> pages{NewPage(1)};
    if (cap) AddText(pages[0], "T ", 72, 676, 40);
    const char* left[] = {cap ? "his is the opening line of a tale" : "This is the opening line of a tale",
                          "that goes on beside the initial", "for a third line and then",
                          "returns to the margin of the column", "where the paragraph ends."};
    for (int i = 0; i < 5; ++i) AddText(pages[0], left[i], i >= 3 || (i == 0 && !cap) ? 72 : 92, 700 - 12.0f * i, 10);
    const char* right[] = {"the other column opens here", "and runs down its own lines", "beside the first one",
                           "until it comes to its", "own end on this line."};
    for (int i = 0; i < 5; ++i) AddText(pages[0], right[i], 330, 700 - 12.0f * i, 10);
    return Run(pages);
}

// A drop cap starts the topmost line beside it and completes its word ("T" and "his"); it bridges
// no lines (on its own baseline the third line would join the first), and the paragraph goes on
// at the margin below it. The same shape without an initial (the first line set out, the next
// two indented) ends its paragraph where a line is set out to the left again.
void TestDropCap() {
    std::string md = DropCapPage(true);
    Show("drop cap", md);
    RAYOPDF_CHECK(Contains(md, "This is the opening line of a tale that goes on beside the initial for a third line"), 1920);
    RAYOPDF_CHECK(Contains(md, "for a third line and then returns to the margin of the column where the paragraph ends.\n"),
                  1924);
    md = DropCapPage(false);
    Show("set out without a drop cap", md);
    RAYOPDF_CHECK(Contains(md, "for a third line and then\n\nreturns to the margin"), 1943);
}

void TestHeadingParagraph() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Big Title", 72, 700, 20);
    AddText(pages[0], "Body text that is long enough to be a paragraph line.", 72, 660, 10);
    AddText(pages[0], "Second line of the same paragraph goes here and ends.", 72, 648, 10);
    AddText(pages[0], "Another paragraph after a gap.", 72, 620, 10);
    const std::string md = Run(pages);
    Show("heading", md);
    RAYOPDF_CHECK(Contains(md, "# Big Title\n\n"), 401);
    RAYOPDF_CHECK(Contains(md, "paragraph line. Second line"), 402);
    RAYOPDF_CHECK(Contains(md, "ends.\n\nAnother paragraph"), 403);
}

void TestTwoColumns() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "A Title Across Both Columns Of The Page", 150, 740, 10, kGlyphBold);
    const char* left[] = {"left one alpha beta gamma delta", "left two alpha beta gamma delta",
                          "left three alpha beta gamma delt", "left four alpha beta gamma delta"};
    const char* right[] = {"right one alpha beta gamma delt", "right two alpha beta gamma delt",
                           "right three alpha beta gamma de", "right four alpha beta gamma delt"};
    for (int i = 0; i < 4; ++i) {
        AddText(pages[0], left[i], 72, 700 - 12.0f * i, 10);
        AddText(pages[0], right[i], 330, 700 - 12.0f * i, 10);
    }
    const std::string md = Run(pages);
    Show("two columns", md);
    const size_t l4 = md.find("left four"), r1 = md.find("right one"), title = md.find("A Title");
    RAYOPDF_CHECK(l4 != std::string::npos && r1 != std::string::npos && title != std::string::npos, 404);
    RAYOPDF_CHECK(title < l4 && l4 < r1, 405);
}

void TestLists() {
    std::vector<PageData> pages{NewPage(1)};
    float x = AddText(pages[0], "\xE2\x80\xA2", 72, 700, 10);
    AddText(pages[0], "first item", x + 8, 700, 10);
    x = AddText(pages[0], "\xE2\x80\xA2", 72, 686, 10);
    AddText(pages[0], "second item", x + 8, 686, 10);
    x = AddText(pages[0], "\xE2\x97\xA6", 90, 672, 10);
    AddText(pages[0], "nested item", x + 8, 672, 10);
    AddText(pages[0], "1. one", 72, 640, 10);
    AddText(pages[0], "2. two", 72, 626, 10);
    AddText(pages[0], "a) letter", 72, 600, 10);
    const std::string md = Run(pages);
    Show("lists", md);
    RAYOPDF_CHECK(Contains(md, "- first item\n- second item\n  - nested item"), 406);
    RAYOPDF_CHECK(Contains(md, "1. one\n2. two"), 407);
    RAYOPDF_CHECK(Contains(md, "- a) letter"), 408);
}

void TestRunningHeaders() {
    std::vector<PageData> pages;
    for (int p = 1; p <= 3; ++p) {
        pages.push_back(NewPage(p));
        AddText(pages.back(), "ACME Quarterly Report 2026", 72, 760, 9);
        AddText(pages.back(), "Body text of page " + std::to_string(p) + " stays.", 72, 600, 10);
        AddText(pages.back(), std::to_string(p), 300, 40, 9);
    }
    const std::string md = Run(pages);
    Show("running headers", md);
    RAYOPDF_CHECK(!Contains(md, "ACME"), 409);
    RAYOPDF_CHECK(Contains(md, "Body text of page 3 stays."), 410);
    RAYOPDF_CHECK(!Contains(md, "\n2\n") && md.find("1\n") == std::string::npos, 411);
}

void TestSinglePageEdges() {
    // One page: a small running head in the top margin, a page number at the bottom, set apart
    // from the body: removed. A body-size first line above a heading stays.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Journal of Examples, Vol. 3", 72, 760, 8);
    for (int i = 0; i < 5; ++i)
        AddText(pages[0], "Body line " + std::to_string(i) + " of the only page goes on here.", 72, 700 - 12.0f * i, 10);
    AddText(pages[0], "12", 300, 30, 10);
    ConvertReport report;
    std::string md;
    std::vector<PageTextQuality> quality(pages.size());
    ConvertPages(pages, quality, {}, false, md, report);
    Show("single-page edges", md);
    RAYOPDF_CHECK(!Contains(md, "Journal") && !Contains(md, "12") && Contains(md, "Body line 4"), 491);
    RAYOPDF_CHECK(report.headerFooterLines == 2, 492);
    std::vector<PageData> first{NewPage(1)};
    AddText(first[0], "First words of the document.", 72, 760, 10);
    AddText(first[0], "A Large Heading", 72, 720, 20, kGlyphBold);
    for (int i = 0; i < 4; ++i) AddText(first[0], "Body text line that runs on and on.", 72, 690 - 12.0f * i, 10);
    md = Run(first);
    Show("single-page edges: first line", md);
    RAYOPDF_CHECK(Contains(md, "First words of the document."), 493);
}

void TestDehyphenation() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "This is an experi-", 72, 700, 10);
    AddText(pages[0], "ment that works and a well-", 72, 688, 10);
    AddText(pages[0], "Known name.", 72, 676, 10);
    const std::string md = Run(pages);
    Show("dehyphenation", md);
    RAYOPDF_CHECK(Contains(md, "experiment that works"), 412);
    RAYOPDF_CHECK(Contains(md, "well-Known"), 413);
}

// A compound broken at its own hyphen keeps it: the part before is one letter or holds a hyphen
// already, the line goes on in a capital, or the document writes the pair as a two-part compound
// inside a line elsewhere ("to-day" of "day-to-day" is none). A paragraph never ends inside a
// word: a line ending in a word broken at a hyphen goes on below it however wide the leading (its
// first line too; a list item keeps its own rules); a lowercase letter enumerator right below such
// a line is the word's end, no list item.
void TestHyphenBreaks() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "The method is state-of-the-", 72, 700, 10);
    AddText(pages[0], "art and the N-", 72, 688, 10);
    AddText(pages[0], "fertilizer helps the experi-", 72, 676, 10);
    AddText(pages[0], "mental plots.", 72, 664, 10);
    std::string md = Run(pages);
    Show("compound hyphens", md);
    RAYOPDF_CHECK(Contains(md, "state-of-the-art and the N-fertilizer helps the experimental plots."), 2585);
    std::vector<PageData> wide{NewPage(1)};
    AddText(wide[0], "A first line of the paragraph that runs on", 72, 700, 10);
    AddText(wide[0], "and a second line set close that ends in experi-", 72, 688, 10);
    AddText(wide[0], "ment set far below it.", 72, 668, 10);
    md = Run(wide);
    Show("hyphen across wide leading", md);
    RAYOPDF_CHECK(Contains(md, "ends in experiment set far below it."), 2586);
    std::vector<PageData> first{NewPage(1)};
    AddText(first[0], "A lone opening line of the paragraph that ends in experi-", 72, 700, 10);
    AddText(first[0], "ment, set far below it, and a last line.", 72, 680, 10);
    md = Run(first);
    Show("hyphen after a paragraph's first line", md);
    RAYOPDF_CHECK(Contains(md, "ends in experiment, set far below it"), 2587);
    std::vector<PageData> longer{NewPage(1)};
    AddText(longer[0], "The day-to-day work goes on and we meet again to-", 72, 700, 10);
    AddText(longer[0], "day at noon.", 72, 688, 10);
    md = Run(longer);
    Show("part of a longer compound", md);
    RAYOPDF_CHECK(Contains(md, "we meet again today at noon."), 2588);
    std::vector<PageData> known{NewPage(1)};
    AddText(known[0], "We compute the cross-correlation of both signals and the", 72, 700, 10);
    AddText(known[0], "result shows that the cross-", 72, 688, 10);
    AddText(known[0], "correlation peaks early while the experi-", 72, 676, 10);
    AddText(known[0], "ment ends.", 72, 664, 10);
    md = Run(known);
    Show("known compound", md);
    RAYOPDF_CHECK(Contains(md, "the cross-correlation peaks early while the experiment ends."), 2589);
    std::vector<PageData> letter{NewPage(1)};
    AddText(letter[0], "we can manually select multiple regions that comprise a single objec-", 72, 700, 9);
    AddText(letter[0], "t. Examples of this user-guided object segmentation are shown in", 72, 689, 9);
    AddText(letter[0], "the figure below and in the text.", 72, 678, 9);
    md = Run(letter);
    Show("letter enumerator after a broken word", md);
    RAYOPDF_CHECK(Contains(md, "a single object. Examples of this"), 2592);
}

// A dash ending a line right after a letter or digit joins the next line's word without a space
// ("291–" / "302", "Hirzebruch–" / "Riemann"); a dash set apart by a space keeps the space. A
// hyphen ending a line before a function word and a hyphen stays ("state-" / "of-the-art"): no
// hyphenation leaves "of" before a hyphen. Another fragment there is a word broken in two
// ("sin-" / "gle-cell"). The same with an italic word in the paragraph (the writer's full path).
void TestLineEndJoins() {
    for (int styled = 0; styled < 2; ++styled) {
        std::vector<PageData> pages{NewPage(1)};
        const float x = styled ? AddText(pages[0], "Note: ", 72, 700, 10, kGlyphItalic) : 72;
        AddText(pages[0], "the bound of Hirzebruch\xE2\x80\x93", x, 700, 10);
        AddText(pages[0], "Riemann\xE2\x80\x93Roch holds on pages 291\xE2\x80\x93", 72, 688, 10);
        AddText(pages[0], "302 and the state-", 72, 676, 10);
        AddText(pages[0], "of-the-art signal ratio is high \xE2\x80\x93", 72, 664, 10);
        AddText(pages[0], "as expected in the sin-", 72, 652, 10);
        AddText(pages[0], "gle-cell case.", 72, 640, 10);
        const std::string md = Run(pages);
        Show(styled ? "line-end joins, styled" : "line-end joins", md);
        RAYOPDF_CHECK(Contains(md, "Hirzebruch\xE2\x80\x93Riemann\xE2\x80\x93Roch holds on pages 291\xE2\x80\x93" "302 and the "
                                   "state-of-the-art signal ratio is high \xE2\x80\x93 as expected in the single-cell case."),
                      2590 + styled);
    }
}

// A soft hyphen right after a word break (a typesetter's hyphenation point at a word's start) is
// invisible inside a line, but the word break before it stays: "these ­distributions" is two
// words, mid-line or at a line's start.
void TestSoftHyphenWordBreak() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "If these \xC2\xAD" "distributions are symmetric, we can say much", 72, 700, 10);
    AddText(pages[0], "\xC2\xAD" "about them, as brought here by the", 72, 688, 10);
    AddText(pages[0], "traders and bought by the \xC2\xAD" "Arabians at the port.", 72, 676, 10);
    const std::string md = Run(pages);
    Show("soft hyphen word break", md);
    RAYOPDF_CHECK(Contains(md, "If these distributions are symmetric, we can say much about them,") &&
                      Contains(md, "by the Arabians at the port.") && !Contains(md, "\xC2\xAD"),
                  1919);
}

void TestCjkLineJoin() {
    // A paragraph wrapping between two ideographs joins them without a space.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x81\xAE\xE6\x96\x87\xE7\xAB\xA0\xE3\x81\x8C\xE7\xB6\x9A", 72,
            700, 10, 0, 1.0f);
    AddText(pages[0], "\xE3\x81\x8F\xE3\x80\x82", 72, 688, 10, 0, 1.0f);
    const std::string md = Run(pages);
    Show("cjk join", md);
    RAYOPDF_CHECK(Contains(md, "\xE7\xB6\x9A\xE3\x81\x8F\xE3\x80\x82"), 494);
}

void TestCodeBlock() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Some code follows.", 72, 720, 10);
    AddText(pages[0], "def f(x):", 72, 700, 10, kGlyphMonospace, 0.6f);
    AddText(pages[0], "return x * 2", 72 + 4 * 6, 688, 10, kGlyphMonospace, 0.6f);
    const std::string md = Run(pages);
    Show("code", md);
    RAYOPDF_CHECK(Contains(md, "```\ndef f(x):\n    return x * 2\n```"), 414);
}

void TestDuplicateBold() {
    std::vector<PageData> pages{NewPage(1)};
    float x = AddText(pages[0], "Plain ", 72, 700, 10);
    AddText(pages[0], "strong", x, 700, 10);
    AddText(pages[0], "strong", x + 0.3f, 700, 10);
    AddText(pages[0], " words.", x + 30, 700, 10);
    const std::string md = Run(pages);
    Show("duplicate bold", md);
    RAYOPDF_CHECK(md == "Plain **strong** words.\n", 415);
}

// A copy just inside the tolerance (0.15 em) folds whatever 4-unit cells the two straddle, with
// the filter's window found in float near the origin and in double beyond 2048 units.
void TestDuplicateCells() {
    for (const float x : {79.0f, 80.74f, 2046.6f, 2050.0f, -2049.0f}) {
        std::vector<PageData> pages{NewPage(1)};
        const float at = AddText(pages[0], "Plain ", x - 30, 700, 10);
        AddText(pages[0], "strong", at, 700, 10);
        AddText(pages[0], "strong", at + 1.49f, 701.49f, 10);
        const std::string md = Run(pages);
        Show("duplicate cells", md);
        RAYOPDF_CHECK(md == "Plain **strong**\n", 430);
    }
}

// A glyph with an infinite or NaN frame coordinate sends its page through the NaN-tested min and
// max; the other text still forms its lines.
void TestNonFiniteGlyph() {
    for (const float bad : {INFINITY, NAN}) {
        std::vector<PageData> pages{NewPage(1)};
        AddText(pages[0], "Words on a page.", 72, 700, 10);
        AddText(pages[0], "x", 72, 600, 10);
        pages[0].glyphs.back().u1 = bad;
        const std::string md = Run(pages);
        Show("non-finite glyph", md);
        RAYOPDF_CHECK(Contains(md, "Words on a page."), 431);
    }
}

void TestEmptyPage() {
    std::vector<PageData> pages{NewPage(1), NewPage(2)};
    AddText(pages[0], "Only page one has text.", 72, 700, 10);
    const std::string md = Run(pages);
    Show("empty page", md);
    RAYOPDF_CHECK(Contains(md, "<!-- rayopdf: page 2 has no extractable text -->"), 416);
}

void TestLinkAnnotation() {
    std::vector<PageData> pages{NewPage(1)};
    float x = AddText(pages[0], "Visit ", 72, 700, 10);
    const float x1 = AddText(pages[0], "our site", x, 700, 10);
    AddText(pages[0], " today.", x1, 700, 10);
    LinkArea link;
    link.x0 = x, link.x1 = x1, link.y0 = 695, link.y1 = 712;
    link.uri = static_cast<uint32_t>(pages[0].text.size());
    pages[0].text += "https://example.com/";
    link.uriLength = static_cast<uint32_t>(pages[0].text.size() - link.uri);
    pages[0].links.push_back(link);
    const std::string md = Run(pages);
    Show("link", md);
    RAYOPDF_CHECK(md == "Visit [our site](https://example.com/) today.\n", 417);
}

void TestEscaping() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "# not a heading and 2*3 a_b _x_ <b> [1] [x](y)", 72, 700, 10);
    const std::string md = Run(pages);
    Show("escaping", md);
    RAYOPDF_CHECK(md == "\\# not a heading and 2\\*3 a_b \\_x_ \\<b> [1] [x\\](y)\n", 418);
}

// Stars and underscores are escaped only where CommonMark could read them as emphasis delimiters:
// a run that can open, one that could close a delimiter written before it, one beside a
// non-ASCII or the same character, one that starts a block. The others are written as they are.
void TestEmphasisEscapes() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "p<0.05** and *** but 3*4 **x y** a_b_ __init__ x\\** \\*x \xC3\xA9** a|**", 72, 700, 10);
    AddText(pages[0], "** starts a block", 72, 660, 10);
    const float x = AddText(pages[0], "Bold", 72, 620, 10, kGlyphBold);
    AddText(pages[0], " then 0.05** and _x and y_", x, 620, 10);
    AddText(pages[0], "Results***", 72, 560, 20, kGlyphBold);
    const float item = AddText(pages[0], "\xE2\x80\xA2", 72, 500, 10);
    AddText(pages[0], "0.05** in an item", item + 8, 500, 10);
    const std::string md = Run(pages);
    Show("emphasis escapes", md);
    // Closers with no opener before them, runs between spaces, `_` inside a word: as they are;
    // openers, `*` inside a word, a run beside "é": escaped. A backslash before a run is escaped.
    RAYOPDF_CHECK(Contains(md, "p<0.05** and *** but 3\\*4 \\*\\*x y** a_b_ \\_\\_init__ x\\\\** \\\\\\*x \xC3\xA9\\*\\* a|**\n"),
                  1900);
    RAYOPDF_CHECK(Contains(md, "\\*\\* starts a block\n"), 1901);
    // After a delimiter the writer wrote, a run that can close stays escaped.
    RAYOPDF_CHECK(Contains(md, "**Bold** then 0.05\\*\\* and \\_x and y_\n"), 1902);
    RAYOPDF_CHECK(Contains(md, "# Results***\n"), 1903);
    RAYOPDF_CHECK(Contains(md, "- 0.05** in an item"), 1904);
}

void TestBlanksAndUrlLinks() {
    // A form's blank stays unescaped; link text that shows its URL (broken by a line end) is text.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Name: ________ and see", 72, 700, 10);
    const float x0 = 72;
    const float x1 = AddText(pages[0], "https://example.org/a/ b-c.", x0, 680, 10);
    LinkArea link;
    link.x0 = x0, link.x1 = x1, link.y0 = 675, link.y1 = 692;
    link.uri = static_cast<uint32_t>(pages[0].text.size());
    pages[0].text += "https://example.org/a/b-c";
    link.uriLength = static_cast<uint32_t>(pages[0].text.size() - link.uri);
    pages[0].links.push_back(link);
    const std::string md = Run(pages);
    Show("blanks and url links", md);
    RAYOPDF_CHECK(Contains(md, "Name: ________ and see"), 495);
    RAYOPDF_CHECK(Contains(md, "https://example.org/a/ b-c.") && !Contains(md, "]("), 496);
}

void TestSuperscript() {
    std::vector<PageData> pages{NewPage(1)};
    float x = AddText(pages[0], "E = mc", 72, 700, 10);
    x = AddText(pages[0], "2", x, 704, 6);
    AddText(pages[0], " and H", x, 700, 10);
    const std::string md = Run(pages);
    Show("superscript", md);
    RAYOPDF_CHECK(Contains(md, "mc<sup>2</sup> and H"), 419);
    // A formula's script (after an italic variable) in Unicode forms; a script of text stays a tag.
    std::vector<PageData> math{NewPage(1)};
    x = AddText(math[0], "Energy is ", 72, 700, 10);
    x = AddText(math[0], "mc", x, 700, 10, kGlyphItalic);
    x = AddText(math[0], "2", x, 704, 6);
    x = AddText(math[0], " and water is H", x, 700, 10);
    x = AddText(math[0], "2", x, 698, 6);
    AddText(math[0], "O.", x, 700, 10);
    const std::string forms = Run(math);
    Show("superscript forms", forms);
    RAYOPDF_CHECK(Contains(forms, "Energy is mc\xC2\xB2 and water is H<sub>2</sub>O."), 499);
}

void TestOutlineHeading() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Introduction", 72, 700, 10);
    AddText(pages[0], "Text of the introduction section is here.", 72, 680, 10);
    std::vector<OutlineEntry> outline{{"Introduction", 2}};
    const std::string md = Run(pages, outline);
    Show("outline", md);
    // The outline makes it a heading; set in the body size, it is a section, not a title.
    RAYOPDF_CHECK(Contains(md, "## Introduction\n\nText"), 420);
}

void TestHeadingLevels() {
    // Sections at 1.2 times the body size and no title: level 2, as in a title-less Markdown file.
    std::vector<PageData> sections{NewPage(1)};
    AddText(sections[0], "First Section", 72, 700, 12, kGlyphBold);
    AddText(sections[0], "Body text of the first section that runs long enough.", 72, 680, 10);
    AddText(sections[0], "Second Section", 72, 650, 12, kGlyphBold);
    AddText(sections[0], "Body text of the second section that runs long enough.", 72, 630, 10);
    std::string md = Run(sections);
    Show("heading levels: sections", md);
    RAYOPDF_CHECK(Contains(md, "## First Section\n") && Contains(md, "## Second Section\n"), 474);
    // A title twice the body size over sections at 1.5 times: levels 1 and 2.
    std::vector<PageData> titled{NewPage(1)};
    AddText(titled[0], "Document Title", 72, 740, 20, kGlyphBold);
    AddText(titled[0], "Section One", 72, 700, 15, kGlyphBold);
    AddText(titled[0], "Body text of the first section that runs long enough.", 72, 680, 10);
    AddText(titled[0], "Section Two", 72, 650, 15, kGlyphBold);
    AddText(titled[0], "Body text of the second section that runs long enough.", 72, 630, 10);
    md = Run(titled);
    Show("heading levels: titled", md);
    RAYOPDF_CHECK(Contains(md, "# Document Title\n") && Contains(md, "## Section One\n"), 475);
    // One large style heading several sections, no title above it: level 2 as well.
    std::vector<PageData> large{NewPage(1)};
    AddText(large[0], "Large One", 72, 740, 20, kGlyphBold);
    AddText(large[0], "Body text of the first section that runs long enough.", 72, 700, 10);
    AddText(large[0], "Large Two", 72, 660, 20, kGlyphBold);
    AddText(large[0], "Body text of the second section that runs long enough.", 72, 620, 10);
    md = Run(large);
    Show("heading levels: large", md);
    RAYOPDF_CHECK(Contains(md, "## Large One\n") && Contains(md, "## Large Two\n"), 476);
}

void TestFootnotes() {
    // References as raised small digits; notes at the page bottom in a smaller size, starting
    // with the same raised digits.
    std::vector<PageData> pages{NewPage(1)};
    float x = AddText(pages[0], "A claim needs a source.", 72, 700, 10);
    x = AddText(pages[0], "1", x, 704, 6);
    x = AddText(pages[0], " Another one does too.", x, 700, 10);
    AddText(pages[0], "2", x, 704, 6);
    AddText(pages[0], "3. not a note but a list item", 72, 670, 10);
    x = AddText(pages[0], "1", 72, 104, 5);
    AddText(pages[0], "Smith, Collected Essays, 2020.", x, 100, 8);
    x = AddText(pages[0], "2", 72, 94, 5);
    AddText(pages[0], "Doe, On Footnotes, 2021.", x, 90, 8);
    ConvertReport report;
    std::string md;
    std::vector<PageTextQuality> quality(pages.size());
    ConvertPages(pages, quality, {}, false, md, report);
    Show("footnotes", md);
    RAYOPDF_CHECK(Contains(md, "source.[^1] Another one does too.[^2]"), 477);
    RAYOPDF_CHECK(Contains(md, "\n\n[^1]: Smith, Collected Essays, 2020.\n\n[^2]: Doe, On Footnotes, 2021.\n"), 478);
    RAYOPDF_CHECK(Contains(md, "3. not a note but a list item") && report.footnotes == 2, 479);
    // A body-size numbered list under a raised number stays a list; so does a "References"
    // list in a small size on a later page.
    std::vector<PageData> refs{NewPage(1), NewPage(2)};
    x = AddText(refs[0], "Prior work exists.", 72, 700, 10);
    AddText(refs[0], "1", x, 704, 6);
    AddText(refs[0], "1. A numbered point in the body.", 72, 650, 10);
    AddText(refs[1], "References", 72, 700, 14, kGlyphBold);
    AddText(refs[1], "1. Smith, J. A cited work. 2020.", 72, 680, 8);
    md = Run(refs);
    Show("footnotes: references", md);
    RAYOPDF_CHECK(!Contains(md, "[^") && Contains(md, "1. Smith, J. A cited work. 2020."), 480);
    // Raised numbers that answer no note (a unit's "m²" on every page before) do not use up the
    // references a late page's note looks at: the note scans its own page first.
    std::vector<PageData> late;
    for (uint32_t p = 1; p <= 71; ++p) late.push_back(NewPage(p));
    for (uint32_t p = 0; p < 70; ++p) {
        // In the middle of the page, where no running-head rule takes it.
        x = AddText(late[p], "Room " + std::to_string(p + 1) + " measures twelve m", 72, 500, 10);
        x = AddText(late[p], "2", x, 504, 6);
        AddText(late[p], " in all and has two windows on the street side.", x, 500, 10);
    }
    x = AddText(late[70], "A late claim needs a source.", 72, 500, 10);
    AddText(late[70], "2", x, 504, 6);
    x = AddText(late[70], "2", 72, 104, 5);
    AddText(late[70], "Roe, Late Notes, 2022.", x, 100, 8);
    md = Run(late);
    Show("footnotes: late page", md);
    RAYOPDF_CHECK(Contains(md, "source.[^") && Contains(md, ": Roe, Late Notes, 2022."), 1949);
    // The references a document collects grow with its pages: 70 pages of over 300 raised numbers
    // each that answer no note (more than 2^14 in all) leave the last page's reference its note.
    std::vector<PageData> many;
    for (uint32_t p = 1; p <= 71; ++p) many.push_back(NewPage(p));
    for (uint32_t p = 0; p < 70; ++p)
        for (int line = 0; line < 24; ++line) {
            const float y = 740 - 20.0f * line;
            x = 72;
            for (int j = 0; j < 14; ++j) {
                x = AddText(many[p], j ? " area m" : "Room " + std::to_string(p * 24 + line) + " has m", x, y, 10, 0,
                            0.3f);
                x = AddText(many[p], "2", x, y + 4, 6, 0, 0.3f);
            }
        }
    x = AddText(many[70], "A late claim needs a source.", 72, 500, 10);
    AddText(many[70], "2", x, 504, 6);
    x = AddText(many[70], "2", 72, 104, 5);
    AddText(many[70], "Roe, Late Notes, 2022.", x, 100, 8);
    md = Run(many);
    Show("footnotes: many pages of references", md);
    RAYOPDF_CHECK(Contains(md, "source.[^") && Contains(md, ": Roe, Late Notes, 2022."), 2405);
    // One page of more than 2^14 raised numbers in 3-point type takes no more than its share:
    // the next page's footnote is still linked.
    std::vector<PageData> dense{NewPage(1), NewPage(2)};
    for (int line = 0; line < 137; ++line) {
        const float y = 770 - 5.0f * line;
        x = 72;
        for (int j = 0; j < 120; ++j) {
            x = AddText(dense[0], j ? " m" : "m", x, y, 3);
            x = AddText(dense[0], "2", x, y + 1.2f, 1.8f);
        }
    }
    x = AddText(dense[1], "A claim on the next page needs a source.", 72, 700, 10);
    AddText(dense[1], "1", x, 704, 6);
    AddText(dense[1], "The body of the second page goes on for one more line.", 72, 680, 10);
    x = AddText(dense[1], "1", 72, 104, 5);
    AddText(dense[1], "Smith, Collected Essays, 2020.", x, 100, 8);
    md = Run(dense);
    Show("footnotes: a dense page", md);
    RAYOPDF_CHECK(Contains(md, "source.[^") && Contains(md, ": Smith, Collected Essays, 2020."), 2406);
}

// Footnotes set in other ways. A raised mark in a ruled table's cell answers a note at the page
// foot. A note's raised mark set at the margin a tab before its text (a word processor's) stays
// with it. A bold letter in parentheses after a word ("Act 1965(a)") answers a note that starts
// with it in a smaller size (United Kingdom statutory instruments). A note's number alone on its
// line takes the text a tab to its right, on the reference's page only: a reference list's lone
// number on a later page answers no unit's exponent ("cm²").
void TestFootnoteKinds() {
    std::vector<PageData> cell{NewPage(1)};
    AddText(cell[0], "The table below lists the figures of the year in full detail.", 72, 740, 10);
    for (float y : {700.0f, 680.0f, 660.0f}) cell[0].rulings.push_back(Ruling{72, y - 0.25f, 300, y + 0.25f, kRulingStroke});
    for (float x : {72.0f, 180.0f, 300.0f}) cell[0].rulings.push_back(Ruling{x - 0.25f, 660, x + 0.25f, 700, kRulingStroke});
    AddText(cell[0], "Item", 76, 686, 10);
    AddText(cell[0], "Amount", 184, 686, 10);
    float x = AddText(cell[0], "Net income", 76, 666, 10);
    AddText(cell[0], "1", x, 670, 6);
    AddText(cell[0], "42", 184, 666, 10);
    AddText(cell[0], "More text after the table closes the page body here.", 72, 620, 10);
    x = AddText(cell[0], "1", 72, 104, 5);
    AddText(cell[0], "Restated for the merger.", x, 100, 8);
    std::string md = Run(cell);
    Show("footnote kinds: table", md);
    RAYOPDF_CHECK(Contains(md, "Net income[^1]") && Contains(md, "[^1]: Restated for the merger."), 2400);

    std::vector<PageData> tab{NewPage(1)};
    x = AddText(tab[0], "Every tender needs a signature of each member of the group.", 90, 700, 10);
    AddText(tab[0], "8", x, 704, 6);
    x = AddText(tab[0], "The second paragraph of the body text runs on for a while.", 90, 680, 10);
    AddText(tab[0], "9", x, 684, 6);
    AddText(tab[0], "And a third one closes the body of the page before its notes.", 90, 660, 10);
    AddText(tab[0], "8", 72, 134, 6);
    AddText(tab[0], "Members sign on the last page of the form.", 90, 130, 9);
    AddText(tab[0], "of the tender and on each annex to it, in ink.", 90, 119, 9);
    AddText(tab[0], "A copy of the form goes with the tender.", 90, 108, 9);
    AddText(tab[0], "9", 72, 101, 6);
    AddText(tab[0], "The data serve to grant access to the building.", 90, 97, 9);
    AddText(tab[0], "Details are in the statement on data protection.", 90, 86, 9);
    md = Run(tab);
    Show("footnote kinds: tab", md);
    RAYOPDF_CHECK(Contains(md, "group.[^1]") && Contains(md, "[^1]: Members sign on the last page of the form.") &&
                      Contains(md, "[^2]: The data serve to grant access"),
                  2401);

    std::vector<PageData> letters{NewPage(1)};
    x = AddText(letters[0], "Section 11", 72, 700, 10);
    x = AddText(letters[0], "(", x, 700, 10);
    x = AddText(letters[0], "a", x, 700, 10, kGlyphBold);
    x = AddText(letters[0], ")", x, 700, 10);
    AddText(letters[0], " of the 1965 Act applies to the land.", x, 700, 10);
    AddText(letters[0], "(1) A list item of the body in its own size.", 72, 680, 10);
    x = AddText(letters[0], "(", 72, 100, 8);
    x = AddText(letters[0], "a", x, 100, 8, kGlyphBold);
    x = AddText(letters[0], ")", x, 100, 8);
    AddText(letters[0], " Section 11 was amended by the 1981 Act.", x, 100, 8);
    md = Run(letters);
    Show("footnote kinds: letters", md);
    RAYOPDF_CHECK(Contains(md, "Section 11[^1] of the 1965 Act") && Contains(md, "[^1]: Section 11 was amended by the 1981 Act."),
                  2402);

    std::vector<PageData> alone{NewPage(1)};
    x = AddText(alone[0], "The first claim of the body text needs a source.", 72, 700, 10);
    AddText(alone[0], "1", x, 704, 6);
    x = AddText(alone[0], "The second claim of the body text needs one too.", 72, 680, 10);
    AddText(alone[0], "2", x, 684, 6);
    AddText(alone[0], "A third line closes the body of the page before its notes.", 72, 660, 10);
    AddText(alone[0], "1.", 72, 120, 8);
    AddText(alone[0], "The first source is a report of the board.", 96, 120, 8);
    AddText(alone[0], "It was published in the spring of that year.", 96, 110, 8);
    AddText(alone[0], "2.", 72, 96, 8);
    AddText(alone[0], "The second source is the annual statement.", 96, 96, 8);
    AddText(alone[0], "It covers every office of the company.", 96, 86, 8);
    md = Run(alone);
    Show("footnote kinds: number alone", md);
    RAYOPDF_CHECK(Contains(md, "a source.[^1]") && Contains(md, "[^1]: The first source is a report of the board.") &&
                      Contains(md, "[^2]: The second source is the annual statement."),
                  2403);

    std::vector<PageData> list{NewPage(1), NewPage(2)};
    x = AddText(list[0], "The detector covers an area of 9500 cm", 72, 700, 10);
    AddText(list[0], "2", x, 704, 6);
    AddText(list[0], "The first page of the body text closes with this line.", 72, 680, 10);
    AddText(list[1], "The second page of the body text runs on over a few lines of text.", 72, 700, 10);
    AddText(list[1], "Its lines are set in the body size, ten points, as the first page's.", 72, 686, 10);
    AddText(list[1], "So the body size of the document stays that of these lines.", 72, 672, 10);
    AddText(list[1], "The second page of the body text ends before the references.", 72, 658, 10);
    AddText(list[1], "1.", 72, 120, 8);
    AddText(list[1], "A. Author, and others, The Journal 696, 1084 (2009).", 96, 120, 8);
    AddText(list[1], "2.", 72, 108, 8);
    AddText(list[1], "B. Author, and others, Science 325, 840 (2009).", 96, 108, 8);
    AddText(list[1], "3.", 72, 96, 8);
    AddText(list[1], "C. Author, and others, The Letters 700, 127 (2009).", 96, 96, 8);
    md = Run(list);
    Show("footnote kinds: reference list", md);
    RAYOPDF_CHECK(!Contains(md, "[^") && Contains(md, "B. Author, and others, Science 325"), 2404);
}

void TestAffiliations() {
    // Affiliations under the author list, each after its raised mark, at the size of the text
    // below: they stay in the title block as text, no notes and no headings, and their marks are
    // no notes' for a numbered list on the next page. Nor is a mark of the author list that no
    // affiliation answers: a mark in larger print than the body refers to no endnote.
    std::vector<PageData> pages{NewPage(1), NewPage(2)};
    AddText(pages[0], "A Title of the Paper", 72, 740, 16);
    float x = AddText(pages[0], "Ann Author", 72, 710, 12);
    x = AddText(pages[0], "1", x, 715, 7);
    x = AddText(pages[0], " and Bob Writer", x, 710, 12);
    x = AddText(pages[0], "2", x, 715, 7);
    x = AddText(pages[0], " and Cy Third", x, 710, 12);
    AddText(pages[0], "3", x, 715, 7);
    x = AddText(pages[0], "1", 72, 694, 6);
    AddText(pages[0], "University of Alpha, Somewhere", x, 690, 10);
    x = AddText(pages[0], "2", 72, 680, 6);
    AddText(pages[0], "Institute of Beta, Elsewhere", x, 676, 10);
    for (int i = 0; i < 36; ++i) AddText(pages[0], "Body text of the paper that runs long enough to fill a line", 72, 640.0f - 14 * i, 10);
    AddText(pages[1], "The list on the next page follows its introduction here:", 72, 700, 10);
    AddText(pages[1], "1. First point of the list", 72, 680, 10);
    AddText(pages[1], "2. Second point of the list", 72, 666, 10);
    AddText(pages[1], "3. Third point of the list", 72, 652, 10);
    const std::string md = Run(pages);
    Show("affiliations", md);
    RAYOPDF_CHECK(!Contains(md, "[^"), 438);
    RAYOPDF_CHECK(md.find("University of Alpha") < md.find("Body text") && !Contains(md, "# <sup>"), 439);
    RAYOPDF_CHECK(Contains(md, "1. First point of the list") && Contains(md, "3. Third point of the list"), 440);
}

void TestRightToLeft() {
    // Hebrew placed in visual order (the last letter leftmost) is written in logical order.
    std::vector<PageData> pages{NewPage(1)};
    const float right = AddText(pages[0], "This English line sets the width of the text on the page.", 72, 720, 10);
    // Logical "שלום עולם" drawn right to left, "םלוע םולש" from the left, flush left: a short
    // line of a left-to-right paragraph.
    AddText(pages[0], "\xD7\x9D\xD7\x9C\xD7\x95\xD7\xA2 \xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9", 72, 700, 10);
    // Logical "(שלום)" flush right: a right-to-left paragraph, whose brackets at an odd level are
    // mirrored (the glyph drawn leftmost, "(", is the closing bracket); unmirrored they would read
    // ")שלום(".
    AddText(pages[0], "(\xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9)", right - 6 * 5, 650, 10);
    const std::string md = Run(pages);
    Show("right to left", md);
    RAYOPDF_CHECK(Contains(md, "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xD7\xA2\xD7\x95\xD7\x9C\xD7\x9D"), 481);
    RAYOPDF_CHECK(Contains(md, "(\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D)"), 482);
}

// --- Whole conversions of PDFs built in memory -------------------------------------------------

std::string ConvertPdf(const std::string& pdf, ConvertReport* reportOut = nullptr) {
    std::unique_ptr<Document> doc;
    const OpenStatus status = Document::Open(pdf, "", doc);
    RAYOPDF_CHECK(status == OpenStatus::Ok, 450);
    std::string md;
    ConvertReport report;
    Convert(*doc, ConvertOptions(), md, report);
    if (reportOut) *reportOut = report;
    return md;
}

void TestPdfTjTj() {
    // TJ kerning inside words, a large TJ gap between words, Tj words with explicit spaces.
    const std::string md = ConvertPdf(Test::OnePage(
        "BT /F1 12 Tf 72 700 Td [(Ke) 30 (rn) -20 (ing) -350 (gap)] TJ [-400 (here)] TJ ET\n"
        "BT /F1 12 Tf 72 680 Td (Spaces are here.) Tj ET\n"));
    Show("pdf Tj/TJ", md);
    RAYOPDF_CHECK(Contains(md, "Kerning gap here"), 451);
    RAYOPDF_CHECK(Contains(md, "Spaces are here."), 452);
}

void TestPdfTextState() {
    // Tc letter spacing and Tz scaling keep words; Tw widens word spaces; a raised Ts superscript.
    const std::string md = ConvertPdf(Test::OnePage(
        "BT /F1 12 Tf 0.5 Tc 72 700 Td (Spaced letters) Tj ET\n"
        "BT /F1 12 Tf 50 Tz 72 680 Td (Narrow text) Tj ET\n"
        "BT /F1 12 Tf 5 Tw 72 660 Td (Wide words) Tj ET\n"
        "BT /F1 12 Tf 72 640 Td (x) Tj /F1 7 Tf 5 Ts (2) Tj 0 Ts /F1 12 Tf ( squared) Tj ET\n"));
    Show("pdf text state", md);
    RAYOPDF_CHECK(Contains(md, "Spaced letters"), 453);
    RAYOPDF_CHECK(Contains(md, "Narrow text"), 454);
    RAYOPDF_CHECK(Contains(md, "Wide words"), 455);
    RAYOPDF_CHECK(Contains(md, "x<sup>2</sup> squared"), 456);
}

void TestPdfDroppedSpaces() {
    // A line that draws its spaces may leave one out where a run ends: a gap as wide as its spaces
    // between letters set tight breaks the words. Letters spaced as wide (Tc) keep theirs.
    const std::string md = ConvertPdf(Test::OnePage(
        "BT /F1 12 Tf 72 700 Td [(Runs drop) -278 (their spaces)] TJ ET\n"
        "BT /F1 12 Tf 3.3 Tc 72 680 Td (TRACKED HEAD) Tj ET\n"));
    Show("pdf dropped spaces", md);
    RAYOPDF_CHECK(Contains(md, "Runs drop their spaces"), 1905);
    RAYOPDF_CHECK(Contains(md, "TRACKED HEAD"), 1906);
}

// The rules of a one-column lattice painted as dvips with Ghostscript paints every rule of TeX: a
// stencil mask of one sample scaled to the rule. The painted sample (0, or 1 under /D [1 0]) is a
// ruling and the rows are a table; a sample that is masked out, or a turned one, paints no rule.
void TestPdfStencilRules() {
    const auto page = [](const std::string& image, const std::string& turn) {
        std::string content;
        const auto rule = [&](double w, double h, double x, double y) {
            char cm[96];
            std::snprintf(cm, sizeof(cm), "q %s%.1f 0 0 %.1f %.1f %.1f cm ", turn.c_str(), w, h, x, y);
            content += cm + image + " Q\n";
        };
        for (int i = 0; i <= 4; ++i) rule(300, 0.4, 100, 700 - 20 * i);
        rule(0.4, 80, 100, 620);
        rule(0.4, 80, 400, 620);
        const char* const rows[] = {"Competence Framework", "Recycle", "Lifecycle", "Social"};
        for (int r = 0; r < 4; ++r)
            content += "BT /F1 10 Tf 104 " + std::to_string(686 - 20 * r) + " Td (" + rows[r] + ") Tj ET\n";
        return ConvertPdf(Test::OnePage(content));
    };
    const std::string table = "| Competence Framework |\n| --- |\n| Recycle |";
    const std::string zero = page(std::string("BI /IM true /W 1 /H 1 /BPC 1 ID ") + '\0' + "\nEI", "");
    Show("pdf stencil rules", zero);
    RAYOPDF_CHECK(Contains(zero, table), 434);
    const std::string one = page("BI /IM true /W 1 /H 1 /BPC 1 /D [1 0] ID \x80\nEI", "");
    RAYOPDF_CHECK(Contains(one, table), 435);
    const std::string masked = page("BI /IM true /W 1 /H 1 /BPC 1 ID \x80\nEI", "");
    RAYOPDF_CHECK(!Contains(masked, "| ---") && Contains(masked, "Competence Framework"), 436);
    const std::string turned = page(std::string("BI /IM true /W 1 /H 1 /BPC 1 ID ") + '\0' + "\nEI", "0.8 0.6 -0.6 0.8 0 0 cm ");
    RAYOPDF_CHECK(!Contains(turned, "| ---") && Contains(turned, "Competence Framework"), 437);
}

void TestPdfForm() {
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    const int form = b.AddStream("/Type /XObject /Subtype /Form /BBox [0 0 600 800] /Matrix [1 0 0 1 0 -100] "
                                 "/Resources << /Font << /F2 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >>",
                                 "BT /F2 12 Tf 72 700 Td (Inside the form.) Tj ET");
    const int content = b.AddFlateStream("", "BT /F1 12 Tf 72 700 Td (Page text.) Tj ET q /X1 Do Q /X1 Do");
    const int page = b.Add("<< /Type /Page /Parent " + std::to_string(pages) +
                           " 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 "
                           "/BaseFont /Helvetica >> >> /XObject << /X1 " + std::to_string(form) +
                           " 0 R >> >> /Contents " + std::to_string(content) + " 0 R >>");
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    const std::string md = ConvertPdf(b.Build(catalog));
    Show("pdf form", md);
    RAYOPDF_CHECK(Contains(md, "Page text."), 457);
    RAYOPDF_CHECK(Contains(md, "Inside the form."), 458);
    // The second Do draws the same text at the same place: one copy, as bold.
    RAYOPDF_CHECK(md.find("Inside the form.") == md.rfind("Inside the form."), 459);
}

// A form whose content is shorter than a string's inline buffer calls a second form, then reads on:
// the second form's buffer must not move the first's (a use after free before 2026-11-09).
void TestPdfNestedShortForm() {
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    const std::string font = "/Font << /F2 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >>";
    const int inner = b.AddStream("/Type /XObject /Subtype /Form /BBox [0 0 600 800] /Resources << " + font + " >>",
                                  "BT /F2 12 Tf 72 700 Td (Nested form text.) Tj ET");
    const int second = b.AddStream("/Type /XObject /Subtype /Form /BBox [0 0 600 800] /Resources << " + font + " >>",
                                   "BT /F2 12 Tf 72 600 Td (Second inner form.) Tj ET");
    // 11 bytes: inside the std::string object.
    const int outer = b.AddStream("/Type /XObject /Subtype /Form /BBox [0 0 600 800] /Resources << /XObject << /I " +
                                      std::to_string(inner) + " 0 R /J " + std::to_string(second) + " 0 R >> >>",
                                  "/I Do /J Do");
    const int content = b.AddFlateStream("", "/O Do");
    const int page = b.Add("<< /Type /Page /Parent " + std::to_string(pages) +
                           " 0 R /MediaBox [0 0 612 792] /Resources << /XObject << /O " + std::to_string(outer) +
                           " 0 R >> >> /Contents " + std::to_string(content) + " 0 R >>");
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    const std::string md = ConvertPdf(b.Build(catalog));
    Show("pdf nested short form", md);
    // The outer form read on after the first inner one returned.
    RAYOPDF_CHECK(Contains(md, "Nested form text."), 432);
    RAYOPDF_CHECK(Contains(md, "Second inner form."), 433);
}

void TestPdfRotation() {
    // /Rotate 90 with text drawn rotated so that it reads upright on screen.
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    // In user space the text's "up" is -x: the line at x = 480 is above the one at x = 494.
    const int content = b.AddFlateStream("", "BT /F1 12 Tf 0 1 -1 0 480 72 Tm (Upright on screen.) Tj ET\n"
                                             "BT /F1 12 Tf 0 1 -1 0 494 72 Tm (Second line.) Tj ET");
    const int page = b.Add("<< /Type /Page /Parent " + std::to_string(pages) +
                           " 0 R /MediaBox [0 0 612 792] /Rotate 90 /Resources << /Font << /F1 << /Type /Font "
                           "/Subtype /Type1 /BaseFont /Helvetica >> >> >> /Contents " + std::to_string(content) + " 0 R >>");
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    const std::string md = ConvertPdf(b.Build(catalog));
    Show("pdf rotation", md);
    RAYOPDF_CHECK(Contains(md, "Upright on screen. Second line."), 460);
    // Rotated text on an unrotated page still reads as lines of its own direction.
    const std::string side = ConvertPdf(Test::OnePage("BT /F1 12 Tf 0 1 -1 0 300 100 Tm (Sideways words here) Tj ET"));
    Show("pdf sideways", side);
    RAYOPDF_CHECK(Contains(side, "Sideways words here"), 461);
}

void TestPdfTurnedLabels() {
    // A chart's turned axis labels read where they stand: after the axis above them, before the
    // source line below the chart, left to right; not after the page's text.
    std::string content = "BT /F1 12 Tf 72 700 Td (Figure 1. Permits by month) Tj ET\n"
                          "BT /F1 8 Tf 72 660 Td (300) Tj ET\nBT /F1 8 Tf 72 620 Td (0) Tj ET\n";
    for (int i = 0; i < 5; ++i)
        content += "BT /F1 8 Tf 0 1 -1 0 " + std::to_string(110 + 30 * i) + " 560 Tm (Month " + std::to_string(i) + ") Tj ET\n";
    content += "BT /F1 10 Tf 72 520 Td (Source: the agency) Tj ET\n"
               "BT /F1 10 Tf 72 490 Td (Body text after the chart goes on here.) Tj ET\n";
    const std::string md = ConvertPdf(Test::OnePage(content));
    Show("pdf turned labels", md);
    const size_t axis = md.find("\n0\n"), first = md.find("Month 0"), last = md.find("Month 4");
    RAYOPDF_CHECK(axis < first && first < md.find("Month 1") && md.find("Month 3") < last, 1907);
    RAYOPDF_CHECK(last < md.find("Source: the agency"), 1908);
}

void TestPdfColumnsAndHeading() {
    std::string content = "BT /F1 20 Tf 200 740 Td (Paper Title) Tj ET\n";
    for (int i = 0; i < 5; ++i) {
        const int y = 700 - 14 * i;
        content += "BT /F1 10 Tf 72 " + std::to_string(y) + " Td (Left column line number " + std::to_string(i) +
                   " has text) Tj ET\n";
        content += "BT /F1 10 Tf 320 " + std::to_string(y) + " Td (Right column line number " + std::to_string(i) +
                   " has text) Tj ET\n";
    }
    const std::string md = ConvertPdf(Test::OnePage(content));
    Show("pdf columns", md);
    RAYOPDF_CHECK(Contains(md, "# Paper Title"), 462);
    const size_t l4 = md.find("Left column line number 4"), r0 = md.find("Right column line number 0");
    RAYOPDF_CHECK(l4 != std::string::npos && r0 != std::string::npos && l4 < r0, 463);
}

void TestPdfActualText() {
    const std::string md = ConvertPdf(Test::OnePage(
        "BT /F1 12 Tf 72 700 Td (The ) Tj /Span << /ActualText (Drucker) >> BDC (Druk-) Tj EMC ( prints.) Tj ET"));
    Show("pdf actualtext", md);
    RAYOPDF_CHECK(Contains(md, "The Drucker prints."), 464);
}

void TestPdfLinkAndEmptyPage() {
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    const int content = b.AddFlateStream("", "BT /F1 12 Tf 72 700 Td (See the docs now.) Tj ET");
    const int empty = b.AddFlateStream("", "0 0 m 100 100 l S");
    const std::string fonts = "/Resources << /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >>";
    // "the docs" spans from 72 + width("See ") to before " now.": a generous rectangle over it.
    const int page1 = b.Add("<< /Type /Page /Parent " + std::to_string(pages) + " 0 R /MediaBox [0 0 612 792] " + fonts +
                            " /Contents " + std::to_string(content) +
                            " 0 R /Annots [<< /Type /Annot /Subtype /Link /Rect [96 695 142 712] /A << /S /URI /URI "
                            "(https://example.org/docs) >> >>] >>");
    const int page2 = b.Add("<< /Type /Page /Parent " + std::to_string(pages) + " 0 R /MediaBox [0 0 612 792] " + fonts +
                            " /Contents " + std::to_string(empty) + " 0 R >>");
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page1) + " 0 R " + std::to_string(page2) +
                     " 0 R] /Count 2 >>");
    ConvertReport report;
    const std::string md = ConvertPdf(b.Build(catalog), &report);
    Show("pdf link", md);
    RAYOPDF_CHECK(Contains(md, "[the docs](https://example.org/docs)"), 465);
    RAYOPDF_CHECK(Contains(md, "<!-- rayopdf: page 2 has no extractable text -->"), 466);
    RAYOPDF_CHECK(report.pages == 2 && report.pagesWithoutText == 1 && report.links == 1, 467);
}

void TestPdfOcrLayer() {
    // An invisible OCR layer (Tr 3) over a scan, in a fixed-pitch font with sizes fitted per word
    // box: plain paragraphs, no code spans, no code blocks, no headings, no scripts.
    const std::string fonts = "/F1 << /Type /Font /Subtype /Type1 /BaseFont /Courier >>";
    std::string content = "q 612 0 0 792 0 0 cm Q 3 Tr\n";
    const char* words[] = {"Scanned", "pages", "carry", "an", "invisible", "text", "layer", "fitted", "to", "words."};
    const int sizes[] = {18, 9, 11, 7, 16, 10, 12, 8, 14, 10};
    for (int line = 0; line < 4; ++line) {
        float x = 72;
        for (int w = 0; w < 10; ++w) {
            const int size = sizes[(w + line) % 10];
            content += "BT /F1 " + std::to_string(size) + " Tf " + std::to_string(x) + " " +
                       std::to_string(700 - 14 * line) + " Td (" + words[w] + ") Tj ET\n";
            x += 0.6f * static_cast<float>(size) * static_cast<float>(std::string(words[w]).size()) + 4;
        }
    }
    const std::string md = ConvertPdf(Test::OnePage(content, fonts));
    Show("pdf ocr layer", md);
    RAYOPDF_CHECK(Contains(md, "Scanned pages carry an invisible text layer fitted to words."), 470);
    RAYOPDF_CHECK(md.find('`') == std::string::npos && md.find('#') == std::string::npos, 471);
    RAYOPDF_CHECK(md.find("<sup>") == std::string::npos && md.find("<sub>") == std::string::npos, 472);
    RAYOPDF_CHECK(md.find('*') == std::string::npos, 473);
}

void TestPdfTurnedRightToLeft() {
    // Hebrew on a line turned a quarter (a ToUnicode CMap maps ABCD to ם ו ל ש, set in visual
    // order) beside an upright English line: the turned word is written in logical order.
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    const int cmap = b.AddStream("", "/CIDInit /ProcSet findresource begin 12 dict begin begincmap\n"
                                     "1 begincodespacerange <00> <FF> endcodespacerange\n"
                                     "5 beginbfchar <41> <05DD> <42> <05D5> <43> <05DC> <44> <05E9> <20> <0020>\n"
                                     "endbfchar endcmap CMapName currentdict /CMap defineresource pop end end");
    const int content = b.AddFlateStream("", "BT /F1 12 Tf 72 700 Td (An upright English line of ordinary text.) Tj ET\n"
                                             "BT /F2 12 Tf 0 1 -1 0 300 100 Tm (ABCD) Tj ET");
    const int page = b.Add("<< /Type /Page /Parent " + std::to_string(pages) +
                           " 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 "
                           "/BaseFont /Helvetica >> /F2 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica /ToUnicode " +
                           std::to_string(cmap) + " 0 R >> >> >> /Contents " + std::to_string(content) + " 0 R >>");
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    const std::string md = ConvertPdf(b.Build(catalog));
    Show("pdf turned right to left", md);
    RAYOPDF_CHECK(Contains(md, "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D") && !Contains(md, "\xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9"),
                  3002);
}

void TestPdfMalformed() {
    // Broken operands, unbalanced q/Q and marked content, a missing font: no crash, errors counted.
    ConvertReport report;
    const std::string md = ConvertPdf(Test::OnePage("Q Q q q 1 0 0 cm BT /F9 12 Tf (x) Tj ET BT /F1 Tf (y) Tj "
                                                    "/F1 12 Tf 72 700 Td (Still read.) Tj ET EMC EMC BDC ] >> 1 2 3 Tj"),
                                      &report);
    Show("pdf malformed", md);
    RAYOPDF_CHECK(Contains(md, "Still read."), 468);
    RAYOPDF_CHECK(report.contentErrors >= 1, 469);
}

void TestPdfImages() {
    // Page 1: a photo drawn twice, a logo, text above and below. Page 2: the photo again, the logo
    // at the same place, a 10-pixel icon, a JBIG2 image and an inline image. Page 3: the photo
    // alone over the whole page.
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    const std::string gray = "/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /BitsPerComponent 8";
    const int photo = b.AddStream(gray + " /Width 40 /Height 40", std::string(1600, '\x70'));
    const int logo = b.AddStream(gray + " /Width 32 /Height 32", std::string(1024, '\x40'));
    const int icon = b.AddStream(gray + " /Width 10 /Height 10", std::string(100, '\x20'));
    // A filter no decoder knows, so the image is reported as an unsupported encoding.
    const int unknown = b.AddStream("/Type /XObject /Subtype /Image /Width 64 /Height 64 /ColorSpace /DeviceGray "
                                    "/BitsPerComponent 1 /Filter /FooDecode",
                                    std::string(64, '\x01'));
    const std::string xobjects = "/XObject << /Ph " + std::to_string(photo) + " 0 R /Lo " + std::to_string(logo) +
                                 " 0 R /Ic " + std::to_string(icon) + " 0 R /Jb " + std::to_string(unknown) + " 0 R >>";
    const std::string resources = "/Resources << /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> "
                                  ">> " + xobjects + " >>";
    const int c1 = b.AddFlateStream("", "BT /F1 12 Tf 72 720 Td (Before the figures.) Tj ET\n"
                                        "q 200 0 0 200 72 450 cm /Ph Do Q q 200 0 0 200 320 450 cm /Ph Do Q\n"
                                        "q 80 0 0 80 500 700 cm /Lo Do Q\n"
                                        "BT /F1 12 Tf 72 400 Td (After the figures.) Tj ET\n"
                                        "q 30 0 0 30 172 400 cm /Ph Do Q");
    const int c2 = b.AddFlateStream("", "BT /F1 12 Tf 72 720 Td (Second page text.) Tj ET\n"
                                        "q 150 0 0 150 72 500 cm /Ph Do Q q 80 0 0 80 500 700 cm /Lo Do Q\n"
                                        "q 100 0 0 100 300 500 cm /Ic Do Q q 100 0 0 100 72 300 cm /Jb Do Q\n"
                                        "q 150 0 0 150 300 300 cm BI /W 30 /H 30 /CS /G /BPC 8 ID " +
                                            std::string(900, '\x60') +
                                            " EI Q\n"
                                            "BT /F1 12 Tf 72 100 Td (End of page two.) Tj ET");
    const int c3 = b.AddFlateStream("", "q 612 0 0 792 0 0 cm /Ph Do Q");
    std::string kids;
    for (int content : {c1, c2, c3}) {
        const int page = b.Add("<< /Type /Page /Parent " + std::to_string(pages) + " 0 R /MediaBox [0 0 612 792] " +
                               resources + " /Contents " + std::to_string(content) + " 0 R >>");
        kids += std::to_string(page) + " 0 R ";
    }
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + kids + "] /Count 3 >>");
    const std::string pdf = b.Build(catalog);
    std::unique_ptr<Document> doc;
    RAYOPDF_CHECK(Document::Open(pdf, "", doc) == OpenStatus::Ok, 483);
    ConvertOptions options;
    // A fresh temporary directory, so the test leaves nothing in the working directory.
    std::string directory;
    RAYOPDF_CHECK(TestFiles::MakeTemporaryDirectory("rayopdf-test-layout-", directory), 498);
    options.imageDirectory = directory + "/images";
    options.imageLinkPrefix = "media/";
    std::string md;
    ConvertReport report;
    Convert(*doc, options, md, report);
    Show("pdf images", md);
    // Written once, referenced at each placement in reading order.
    RAYOPDF_CHECK(Contains(md, "Before the figures.\n\n![](media/p1-1.png)\n\n![](media/p1-1.png)\n\nAfter the figures."),
                  484);
    RAYOPDF_CHECK(Contains(md, "Second page text.\n\n![](media/p1-1.png)") && Contains(md, "![](media/p2-1.png)"), 485);
    // A small image on a text baseline, next to the text: written inline in its sentence.
    RAYOPDF_CHECK(Contains(md, "After the figures. ![](media/p1-1.png)"), 497);
    RAYOPDF_CHECK(Contains(md, "<!-- rayopdf: image on page 2 not extracted (unsupported encoding) -->"), 486);
    RAYOPDF_CHECK(Contains(md, "<!-- rayopdf: page 3 has no extractable text -->\n\n![](media/p1-1.png)"), 487);
    // Logo (2 placements), icon and the unknown-filter image skipped; photo and inline image written.
    RAYOPDF_CHECK(report.images == 2 && report.imagesSkipped == 4 && report.pagesWithoutText == 1, 488);
    {
        // Scoped: Windows removes no mapped file.
        File::InputFile file;
        RAYOPDF_CHECK(file.Open(options.imageDirectory + "/p1-1.png", 1u << 20) == File::ReadStatus::Ok &&
                          file.Bytes().substr(0, 4) == "\x89PNG",
                      489);
    }
    for (const char* name : {"/p1-1.png", "/p2-1.png"}) TestFiles::RemoveFile(options.imageDirectory + name);
    File::RemoveEmptyDirectory(options.imageDirectory);
    File::RemoveEmptyDirectory(directory);
    // No directory: no files and no references.
    std::string plain;
    Convert(*doc, ConvertOptions(), plain, report);
    RAYOPDF_CHECK(!Contains(plain, "![") && report.images == 0 && report.imagesSkipped == 0, 490);
}

void TestPdfBoldFontNames() {
    // URW's "-Medi" weight (LaTeX's Times-Bold clone) and TeX's "CMBX12" are bold: a body-size line
    // in them heads a section. "-DemiLight" stays regular.
    std::string widths = "/FirstChar 32 /LastChar 126 /Widths [";
    for (int c = 32; c <= 126; ++c) widths += "500 ";
    widths += "]";
    const std::string fonts = "/F1 << /Type /Font /Subtype /Type1 /BaseFont /NimbusRomNo9L-Regu " + widths + " >> " +
                              "/F2 << /Type /Font /Subtype /Type1 /BaseFont /ABCDEF+NimbusRomNo9L-Medi " + widths +
                              " >> /F3 << /Type /Font /Subtype /Type1 /BaseFont /CMBX12 " + widths + " >> " +
                              "/F4 << /Type /Font /Subtype /Type1 /BaseFont /NotoSans-DemiLight " + widths + " >>";
    std::string content = "BT /F2 10 Tf 72 720 Td (B.3 Prompt Engineering) Tj ET\n";
    content += "BT /F1 10 Tf 72 700 Td (A key research area is the design of prompts for models.) Tj ET\n";
    content += "BT /F1 10 Tf 72 688 Td (It runs over a second line of plain body text here.) Tj ET\n";
    content += "BT /F3 10 Tf 72 660 Td (B.4 Instruction Tuning) Tj ET\n";
    content += "BT /F1 10 Tf 72 640 Td (Instruction tuning adjusts models with formatted data.) Tj ET\n";
    content += "BT /F4 10 Tf 72 612 Td (A light line) Tj ET\n";
    content += "BT /F1 10 Tf 72 592 Td (The last paragraph of body text closes the page here.) Tj ET\n";
    const std::string md = ConvertPdf(Test::OnePage(content, fonts));
    Show("pdf bold font names", md);
    RAYOPDF_CHECK(Contains(md, "## B.3 Prompt Engineering\n") && Contains(md, "## B.4 Instruction Tuning\n"), 700);
    RAYOPDF_CHECK(!Contains(md, "# A light line"), 701);
}

void TestHeadingCues() {
    std::vector<PageData> pages{NewPage(1)};
    // A bold body-size line may end in a colon or a question mark; a bold sentence is emphasis.
    AddText(pages[0], "Steps for Using the Microscope:", 72, 740, 10, kGlyphBold);
    AddText(pages[0], "Place the slide on the stage and line it up with the clips here.", 72, 720, 10);
    AddText(pages[0], "Are Smokers Time Discounters?", 72, 690, 10, kGlyphBold);
    AddText(pages[0], "Recall the distinction between two kinds of discounting in time.", 72, 670, 10);
    AddText(pages[0], "This sentence is bold.", 72, 640, 10, kGlyphBold);
    AddText(pages[0], "Body text after the bold sentence runs on for a while longer.", 72, 620, 10);
    // A caption set larger than the body is no heading.
    AddText(pages[0], "Figure 4.5. Breakdown of Fuel", 72, 590, 12);
    AddText(pages[0], "Body text under the caption runs on for a while longer too.", 72, 570, 10);
    const std::string md = Run(pages);
    Show("heading cues", md);
    RAYOPDF_CHECK(Contains(md, "## Steps for Using the Microscope:\n") &&
                      Contains(md, "## Are Smokers Time Discounters?\n"),
                  702);
    RAYOPDF_CHECK(!Contains(md, "# This sentence is bold."), 703);
    RAYOPDF_CHECK(!Contains(md, "# Figure") && Contains(md, "Figure 4.5. Breakdown of Fuel"), 704);
}

Shape Bar(float x, float y0, float y1) {
    Shape s;
    s.x0 = x, s.x1 = x + 3, s.y0 = y0, s.y1 = y1;
    s.kind = ShapeKind::Rect;
    s.filled = true;
    return s;
}

void TestQuoteBarsAndHeadings() {
    // An accent bar beside a slide title is no quote.
    std::vector<PageData> slide{NewPage(1)};
    AddText(slide[0], "Our Purpose Today", 80, 700, 22);
    slide[0].shapes.push_back(Bar(70, 694, 720));
    AddText(slide[0], "Body text of the slide runs long enough to set the body size.", 72, 660, 11);
    AddText(slide[0], "More body text of the slide runs long enough to set the size.", 72, 646, 11);
    std::string md = Run(slide);
    Show("quote bars: slide", md);
    RAYOPDF_CHECK(Contains(md, "# Our Purpose Today\n") && !Contains(md, ">"), 705);
    // A heading inside a quote whose paragraph goes on beside the same bar stays quoted.
    std::vector<PageData> quote{NewPage(1)};
    AddText(quote[0], "Body text before the quote runs long enough to set the body size.", 72, 740, 10);
    AddText(quote[0], "Quoted Heading", 80, 700, 14);
    AddText(quote[0], "The quoted paragraph follows the heading inside the same bar.", 80, 680, 10);
    quote[0].shapes.push_back(Bar(70, 676, 716));
    md = Run(quote);
    Show("quote bars: quote", md);
    RAYOPDF_CHECK(Contains(md, "> ## Quoted Heading\n") || Contains(md, "> # Quoted Heading\n"), 706);
}

void TestAffiliationNotes() {
    // Raised digits after author names and before affiliations under them: the affiliations are no
    // footnotes, since body text follows below them; they stay in place.
    std::vector<PageData> pages{NewPage(1)};
    float x = AddText(pages[0], "Ann Author", 200, 740, 10);
    AddText(pages[0], "1", x, 744, 6);
    x = AddText(pages[0], "1", 150, 724, 5);
    AddText(pages[0], "University of Somewhere, Some Town", x, 720, 8);
    AddText(pages[0], "Abstract text of the paper runs long enough to be the body text.", 72, 690, 10);
    AddText(pages[0], "It goes on over a second line so that the body size is clear.", 72, 678, 10);
    const std::string md = Run(pages);
    Show("affiliation notes", md);
    RAYOPDF_CHECK(!Contains(md, "[^"), 707);
    const size_t affiliation = md.find("University of Somewhere"), abstract = md.find("Abstract text");
    RAYOPDF_CHECK(affiliation != std::string::npos && abstract != std::string::npos && affiliation < abstract, 708);
}

void TestTitleNotes() {
    // An author's raised mark answered by a note at the page bottom: the note is front matter,
    // written with its mark under the title block before the abstract; the body's note stays a
    // footnote at the end, numbered 1.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "A Title of the Paper", 72, 740, 16);
    float x = AddText(pages[0], "Ann Author", 72, 712, 10);
    AddText(pages[0], "1", x, 716, 6);
    AddText(pages[0], "Abstract", 72, 684, 12, kGlyphBold);
    x = AddText(pages[0], "A claim of the paper needs a source.", 72, 664, 10);
    AddText(pages[0], "2", x, 668, 6);
    for (int i = 0; i < 30; ++i) AddText(pages[0], "Body text of the paper that runs long enough to fill a line", 72, 640.0f - 14 * i, 10);
    x = AddText(pages[0], "1", 72, 104, 5);
    AddText(pages[0], "University of Alpha, ann@alpha.edu", x, 100, 8);
    x = AddText(pages[0], "2", 72, 94, 5);
    AddText(pages[0], "Doe, On Footnotes, 2021.", x, 90, 8);
    const std::string md = Run(pages);
    Show("title notes", md);
    const size_t note = md.find("<sup>1</sup>University of Alpha"), abstract = md.find("Abstract");
    RAYOPDF_CHECK(note != std::string::npos && note < abstract && Contains(md, "Ann Author<sup>1</sup>"), 442);
    RAYOPDF_CHECK(Contains(md, "source.[^1]") && Contains(md, "\n\n[^1]: Doe, On Footnotes, 2021.\n") &&
                      !Contains(md, "[^2]"),
                  443);
    // A page that opens with body text (an excerpt), or a title followed by a long paragraph,
    // has no title block: a note referenced from that text stays a footnote.
    const auto excerpt = [](bool title) {
        std::vector<PageData> page{NewPage(1)};
        float y = 740;
        if (title) {
            AddText(page[0], "A Title of the Paper", 72, y, 16);
            y -= 28;
        }
        float at = AddText(page[0], "The excerpt opens in the middle of the text, and its claim needs a source.", 72, y, 10);
        AddText(page[0], "1", at, y + 4, 6);
        for (int i = 1; i < 6; ++i)
            AddText(page[0], "Body text of the excerpt that runs on long enough to fill a whole line", 72, y - 14.0f * i, 10);
        AddText(page[0], "2 Methods", 72, y - 110, 12, kGlyphBold);
        for (int i = 0; i < 20; ++i)
            AddText(page[0], "Body text of the section that runs on long enough to fill a whole line", 72, y - 134 - 14.0f * i, 10);
        at = AddText(page[0], "1", 72, 94, 5);
        AddText(page[0], "Doe, On Footnotes, 2021.", at, 90, 8);
        return Run(page);
    };
    const std::string bare = excerpt(false), titled = excerpt(true);
    Show("excerpt notes", bare);
    RAYOPDF_CHECK(Contains(bare, "source.[^1]") && Contains(bare, "\n\n[^1]: Doe, On Footnotes, 2021.\n"), 444);
    RAYOPDF_CHECK(Contains(titled, "source.[^1]") && Contains(titled, "\n\n[^1]: Doe, On Footnotes, 2021.\n"), 445);
    // A page that opens at a numbered section ("2.2 Structure of the tender") is inside its
    // document: the note its short paragraph references stays a footnote.
    std::vector<PageData> inside{NewPage(1)};
    AddText(inside[0], "2.2 Structure of the tender", 72, 740, 12, kGlyphBold);
    float at = AddText(inside[0], "Every tender gives its information in the e-Submission system.", 72, 716, 10);
    AddText(inside[0], "1", at, 720, 6);
    AddText(inside[0], "2.3 Submission of the tender", 72, 690, 12, kGlyphBold);
    for (int i = 0; i < 20; ++i)
        AddText(inside[0], "Body text of the section that runs on long enough to fill a whole line", 72, 666 - 14.0f * i, 10);
    at = AddText(inside[0], "1", 72, 94, 5);
    AddText(inside[0], "See the e-Submission guide.", at, 90, 8);
    const std::string section = Run(inside);
    Show("section opening notes", section);
    RAYOPDF_CHECK(Contains(section, "system.[^1]") && Contains(section, "\n\n[^1]: See the e-Submission guide.\n"), 1940);
}

// A note printed at the foot of a page before the last is written after the paragraph that
// references it, before the paragraph that follows; a note printed on the last page stays at the
// end.
void TestNotesInFlow() {
    std::vector<PageData> pages{NewPage(1), NewPage(2)};
    for (int i = 0; i < 3; ++i)
        AddText(pages[0], "Opening text of the paper that runs on long enough to fill a whole line", 72, 700.0f - 14 * i, 10);
    float x = AddText(pages[0], "and the claim needs a source.", 72, 658, 10);
    AddText(pages[0], "1", x, 662, 6);
    for (int i = 0; i < 20; ++i)
        AddText(pages[0], std::string(i == 0 ? "A later paragraph" : "Text of the later paragraph") + " runs on long enough to fill a whole line",
                i == 0 ? 87.0f : 72.0f, 644.0f - 14 * i, 10);
    x = AddText(pages[0], "1", 72, 104, 5);
    AddText(pages[0], "Doe, On Footnotes, 2021.", x, 100, 8);
    x = AddText(pages[1], "The second page cites another work.", 72, 700, 10);
    AddText(pages[1], "2", x, 704, 6);
    for (int i = 0; i < 20; ++i)
        AddText(pages[1], std::string(i == 0 ? "The closing paragraph" : "Text of the closing paragraph") + " runs on long enough to fill a line",
                i == 0 ? 87.0f : 72.0f, 686.0f - 14 * i, 10);
    x = AddText(pages[1], "2", 72, 104, 5);
    AddText(pages[1], "Smith, Collected Essays, 2020.", x, 100, 8);
    const std::string md = Run(pages);
    Show("notes in flow", md);
    RAYOPDF_CHECK(Contains(md, "source.[^1]\n\n[^1]: Doe, On Footnotes, 2021.\n\nA later paragraph"), 446);
    const std::string last = "\n\n[^2]: Smith, Collected Essays, 2020.\n";
    RAYOPDF_CHECK(md.size() > last.size() && md.compare(md.size() - last.size(), last.size(), last) == 0 &&
                      Contains(md, "work.[^2]"),
                  447);
}

void TestFigureObstacle() {
    // A figure on the left with its caption under it, a column of text on the right whose
    // paragraph gap lies beside the figure: the column is read whole, not cut at the gap.
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    ImageBox figure;
    figure.x0 = 72, figure.x1 = 250, figure.y0 = 300, figure.y1 = 500;
    page.images.push_back(figure);
    const char* first[] = {"First paragraph of the right column, line one.",
                           "First paragraph of the right column, line two.",
                           "First paragraph of the right column ends here."};
    const char* second[] = {"Second paragraph of the right column, line one.",
                            "Second paragraph of the right column, more text.",
                            "Second paragraph of the right column, line three.",
                            "Second paragraph of the right column ends here."};
    for (int i = 0; i < 3; ++i) AddText(page, first[i], 300, 490.0f - 12 * i, 10);
    // The second paragraph runs down beside the caption.
    for (int i = 0; i < 16; ++i) {
        const char* text = i == 15 ? second[3] : i == 0 ? second[0] : second[1 + i % 2];
        AddText(page, text, 300, 430.0f - 12 * i, 10);
    }
    AddText(page, "Figure 1. The caption under the figure.", 72, 285, 9);
    AddText(page, "It runs over two lines of small text.", 72, 274, 9);
    const std::string md = Run(pages);
    Show("figure obstacle", md);
    // The caption comes before the column or after it, never between its paragraphs.
    const size_t caption = md.find("Figure 1."), start = md.find("First paragraph"),
                 end = md.find("Second paragraph of the right column ends here.");
    RAYOPDF_CHECK(caption != std::string::npos && end != std::string::npos && (caption < start || caption > end), 709);
}

void TestNumberedListing() {
    // A listing with line numbers in the margin (Eisvogel, listings, minted): one code block, the
    // numbers dropped, the indentation and the blank line kept, the frame's side rules no quote.
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    AddText(page, "Prose before the listing runs long enough to be the body text here.", 72, 740, 10);
    const char* code[] = {"import json", "", "class Loader:", "    def load(self):", "        return 1"};
    for (int i = 0; i < 5; ++i) {
        const float y = 710.0f - 12 * i;
        AddText(page, std::to_string(i + 1), 82, y, 10);
        if (code[i][0]) {
            const char* text = code[i];
            float x = 98;
            while (*text == ' ') x += 5, ++text;
            AddText(page, text, x, y, 10, kGlyphMonospace);
        }
        Shape left, right;
        left.x0 = 70, left.x1 = 70.4f, right.x0 = 526, right.x1 = 526.4f;
        left.y0 = right.y0 = y - 4, left.y1 = right.y1 = y + 8;
        left.kind = right.kind = ShapeKind::Rect;
        left.filled = right.filled = true;
        page.shapes.push_back(left);
        page.shapes.push_back(right);
    }
    AddText(page, "Prose after the listing runs long enough to be the body text too.", 72, 630, 10);
    const std::string md = Run(pages);
    Show("numbered listing", md);
    RAYOPDF_CHECK(Contains(md, "```\nimport json\n\nclass Loader:\n    def load(self):\n        return 1\n```"), 710);
    RAYOPDF_CHECK(!Contains(md, ">") && !Contains(md, "|"), 711);
}

void TestMathIsNoHeading() {
    // Display math set large is no heading; neither is a raised digit after a math letter a note
    // reference that a later numbered line could take.
    std::vector<PageData> pages{NewPage(1), NewPage(2)};
    AddText(pages[0], "Body text before the formula runs long enough to set the body size.", 72, 740, 10);
    AddText(pages[0], "\xE2\x88\xAB \xF0\x9D\x91\xA5 \xF0\x9D\x91\x91\xF0\x9D\x91\xA5 =", 200, 710, 16);
    float x = AddText(pages[0], "The root needs \xF0\x9D\x91\x8F", 72, 680, 10);
    AddText(pages[0], "2", x, 684, 6);
    AddText(pages[0], "Body text after the formula runs long enough to set the body size.", 72, 660, 10);
    AddText(pages[1], "2. Second numbered item", 72, 700, 8);
    const std::string md = Run(pages);
    Show("math is no heading", md);
    RAYOPDF_CHECK(!Contains(md, "# \xE2\x88\xAB"), 712);
    RAYOPDF_CHECK(!Contains(md, "[^"), 713);
}

void TestJustifiedLineStaysWhole() {
    // A justified line with wide word spaces between short lines (a quote's last lines) is one
    // line, not columns: no line beside it has text on both sides of a gap.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Nested quote.", 97, 332, 10);
    float x = AddText(pages[0], "Lazy quote continuation starts here", 84, 285, 10);
    for (const char* word : {"and", "continues", "without", "another", "quote"}) x = AddText(pages[0], word, x + 7, 285, 10);
    AddText(pages[0], "marker.", 84, 269, 10);
    AddText(pages[0], "Short line after.", 86, 241, 10);
    const std::string md = Run(pages);
    Show("justified line", md);
    RAYOPDF_CHECK(Contains(md, "starts here and continues without another quote marker."), 714);
}

void TestSmallTitle() {
    // LaTeX at 11 pt: \section at 1.31 times the body, used once above \subsection at 1.09 times:
    // a title (H1) over sections (H2), not sections over subsections.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Document Title", 72, 740, 14.4f, kGlyphBold);
    AddText(pages[0], "Body text under the title runs long enough to set the body size here.", 72, 710, 11);
    AddText(pages[0], "Section One", 72, 680, 12, kGlyphBold);
    AddText(pages[0], "Body text of the first section runs long enough to set the body size.", 72, 655, 11);
    AddText(pages[0], "Section Two", 72, 625, 12, kGlyphBold);
    AddText(pages[0], "Body text of the second section runs long enough to set the body size.", 72, 600, 11);
    const std::string md = Run(pages);
    Show("small title", md);
    RAYOPDF_CHECK(md.compare(0, 17, "# Document Title\n") == 0 && Contains(md, "\n## Section One\n"), 715);
}

void TestRunInHeading() {
    // A bold run set off by a quad starts its paragraph: a heading one level below the last
    // heading of its own line. A bold lead-in that ends its sentence stays in the paragraph.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Subsection Title", 72, 740, 10, kGlyphBold);
    AddText(pages[0], "Body text under the subsection runs long enough to be the body here.", 72, 720, 10);
    float x = AddText(pages[0], "Topic Heading", 72, 690, 10, kGlyphBold);
    AddText(pages[0], "The topic text goes on beside its heading on this line.", x + 10, 690, 10);
    AddText(pages[0], "It continues on the next line of the same paragraph here.", 72, 678, 10);
    x = AddText(pages[0], "Results.", 72, 650, 10, kGlyphBold);
    AddText(pages[0], "We find that lead-ins ending a sentence stay in the text.", x + 10, 650, 10);
    AddText(pages[0], "The paragraph with the lead-in goes on for a second line.", 72, 638, 10);
    const std::string md = Run(pages);
    Show("run-in heading", md);
    RAYOPDF_CHECK(Contains(md, "## Subsection Title\n") && Contains(md, "\n### Topic Heading\n\nThe topic text"), 716);
    RAYOPDF_CHECK(Contains(md, "**Results.** We find"), 717);
}

void TestRunInLabelParagraph() {
    // A line opening with an emphasised run-in label ("Proof.") after a sentence's end starts a
    // paragraph where more space than the paragraph's pitch sets it off (here 15 pt against 12,
    // under the 1.3 times the pitch that ends any paragraph); at the paragraph's pitch, or without
    // a label, the text runs on.
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    const float step[] = {15, 12, 15};
    for (int c = 0; c < 3; ++c) {
        const float top = 700 - 80.0f * c;
        float x = AddText(page, "Theorem 3.1.", 72, top, 10, kGlyphBold);
        AddText(page, " There is a character such that all these line bundles", x, top, 10, kGlyphItalic);
        AddText(page, "descend to an exceptional sequence of line bundles on the surface.", 72, top - 12, 10,
                kGlyphItalic);
        const float y = top - 12 - step[c];
        if (c < 2) {
            x = AddText(page, "Proof.", 72, y, 10, kGlyphItalic);
            AddText(page, " Because the surface has no holomorphic forms, each bundle L", x, y, 10);
        } else {
            AddText(page, "Because the surface has no holomorphic forms, every line bundle L", 72, y, 10);
        }
        AddText(page, "on it is an exceptional object, and so the whole sequence follows.", 72, y - 12, 10);
    }
    const std::string md = Run(pages);
    Show("run-in label paragraph", md);
    RAYOPDF_CHECK(Contains(md, "the surface.*\n\n*Proof.* Because"), 1921);
    RAYOPDF_CHECK(Contains(md, "the surface. Proof.* Because"), 1922);
    RAYOPDF_CHECK(Contains(md, "the surface.* Because the"), 1923);
}

void TestContentsAndChapterNumbers() {
    // Table-of-contents entries (a page number far right on the baseline) are no headings; a
    // chapter number set large above its title heads it with the title.
    std::vector<PageData> contents{NewPage(1)};
    AddText(contents[0], "Table of contents", 152, 553, 20);
    const char* entries[] = {"Introduction", "Part I: New Children", "Part II: Solitary Play"};
    for (int i = 0; i < 3; ++i) {
        AddText(contents[0], entries[i], 57, 515.0f - 20 * i, 12);
        AddText(contents[0], std::to_string(7 + 14 * i), 380, 515.0f - 20 * i, 10.5f);
        AddText(contents[0], "1. A chapter entry set in the body size of the page", 57, 505.0f - 20 * i, 10.5f);
        AddText(contents[0], std::to_string(8 + 14 * i), 380, 505.0f - 20 * i, 10.5f);
    }
    std::string md = Run(contents);
    Show("contents", md);
    RAYOPDF_CHECK(Contains(md, "# Table of contents") && !Contains(md, "# Introduction") && !Contains(md, "# Part"), 718);
    std::vector<PageData> chapter{NewPage(1)};
    AddText(chapter[0], "4", 61, 575, 24.8f, kGlyphBold);
    AddText(chapter[0], "Basis Fields", 61, 550, 17.2f, kGlyphBold);
    AddText(chapter[0], "A vector field may be written as a combination of basis fields.", 61, 519, 10.9f);
    AddText(chapter[0], "If n is the dimension, any n independent fields make a basis.", 61, 506, 10.9f);
    md = Run(chapter);
    Show("chapter number", md);
    RAYOPDF_CHECK(Contains(md, "# 4 Basis Fields\n"), 719);
    // Bold entries in the body size whose numbers stand apart, lines of their own: the entry is
    // still no heading.
    std::vector<PageData> numbered{NewPage(1)};
    AddText(numbered[0], "Contents", 108, 700, 14.3f, kGlyphBold);
    const char* titles[] = {"Introduction", "Methods", "Results", "Analysis"};
    for (int i = 0; i < 4; ++i) {
        AddText(numbered[0], std::to_string(1 + i), 108, 670.0f - 30 * i, 10, kGlyphBold);
        AddText(numbered[0], titles[i], 140, 670.0f - 30 * i, 10, kGlyphBold);
        AddText(numbered[0], std::to_string(2 + 3 * i), 498, 670.0f - 30 * i, 10, kGlyphBold);
    }
    for (int i = 0; i < 12; ++i)
        AddText(numbered[0], "Body text of the page that runs on long enough to fill its line.", 108, 520.0f - 12 * i, 10);
    md = Run(numbered);
    Show("contents with numbers apart", md);
    RAYOPDF_CHECK(Contains(md, "# Contents") && !Contains(md, "# 3") && !Contains(md, "# Results"), 441);
}

void TestWrappedListingLine() {
    // A numbered listing breaks a long source line and indents the rest without a number: one
    // source line again.
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    AddText(page, "Prose before the listing runs long enough to be the body text here.", 72, 740, 10);
    AddText(page, "1", 82, 710, 10);
    AddText(page, "./configure --prefix=/usr/local --enable-static --disable-shared --with", 98, 710, 10,
            kGlyphMonospace);
    AddText(page, "-simd=avx2 --with-tests", 118, 698, 10, kGlyphMonospace);
    AddText(page, "2", 82, 686, 10);
    AddText(page, "make check", 98, 686, 10, kGlyphMonospace);
    AddText(page, "3", 82, 674, 10);
    AddText(page, "make install", 98, 674, 10, kGlyphMonospace);
    AddText(page, "Prose after the listing runs long enough to be the body text too.", 72, 640, 10);
    const std::string md = Run(pages);
    Show("wrapped listing", md);
    RAYOPDF_CHECK(Contains(md, "--with-simd=avx2 --with-tests\nmake check\nmake install\n"), 720);
}

void TestVerbatimEnumerators() {
    // "(2)" and "(iv)" have no Markdown list form: the item keeps them as text.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Body text before the list runs long enough to be the body text.", 72, 740, 10);
    AddText(pages[0], "(1) Voluntary service is one of the options here.", 72, 720, 10);
    AddText(pages[0], "(2) Paid service is the other of the options here.", 72, 706, 10);
    AddText(pages[0], "(iv) Aumento de la cobertura en todo el pais.", 72, 692, 10);
    const std::string md = Run(pages);
    Show("verbatim enumerators", md);
    RAYOPDF_CHECK(Contains(md, "(2) Paid service") && Contains(md, "(iv) Aumento") && !Contains(md, "2. Paid"), 721);
}

void TestListMarkerText() {
    // Letters keep their marker as text; "4)" stays "4)" with its printed number.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Body text before the list runs long enough to be the body text.", 72, 740, 10);
    AddText(pages[0], "4) Drainage, flooding, or grading of the land.", 72, 720, 10);
    AddText(pages[0], "5) Outbuildings or unattached structures here.", 72, 706, 10);
    AddText(pages[0], "Another paragraph sits between the two lists here.", 72, 680, 10);
    AddText(pages[0], "(e) No charge has been made to the borrower.", 72, 660, 10);
    AddText(pages[0], "f. The loan is insured under the program.", 72, 646, 10);
    std::string md = Run(pages);
    Show("list marker text", md);
    RAYOPDF_CHECK(Contains(md, "4) Drainage") && Contains(md, "\n5) Outbuildings") && !Contains(md, "4. Drainage"), 1934);
    RAYOPDF_CHECK(Contains(md, "- (e) No charge") && Contains(md, "- f. The loan") && !Contains(md, "5. No charge"), 1935);

    // Reference entries numbered in brackets are list items; a citation that starts a line of a
    // paragraph is not.
    std::vector<PageData> refs{NewPage(1)};
    AddText(refs[0], "Earlier work by the group, first described in", 72, 740, 10);
    AddText(refs[0], "[12] showed the effect for the same samples.", 72, 728, 10);
    AddText(refs[0], "[1] A. Author, A title of the first paper that runs on to", 72, 700, 10);
    AddText(refs[0], "a second line, Journal 3 (2001) 1-9.", 82, 688, 10);
    AddText(refs[0], "[2] B. Author, A second paper, Journal 4 (2002) 2-7.", 72, 676, 10);
    md = Run(refs);
    Show("reference entries", md);
    RAYOPDF_CHECK(Contains(md, "- [1] A. Author, A title of the first paper that runs on to a second line") &&
                      Contains(md, "\n- [2] B. Author"),
                  1936);
    RAYOPDF_CHECK(Contains(md, "described in [12] showed") && !Contains(md, "- [12]"), 1937);

    // A bullet split from its text by a gutter (the nested items' markers start where the text
    // does, nothing between them and the bullets): its own line, joined with the text beside it.
    // A dash beside a number alone (a table's zero) takes no text.
    std::vector<PageData> apart{NewPage(1)};
    const struct {
        float x, y;
        const char* marker;
        float textX;
        const char* text;
    } rows[] = {{72, 700, "\xE2\x80\xA2", 90, "Fruit"},   {90, 682, "\xE2\x80\x93", 102, "Apples"},
                {90, 664, "\xE2\x80\x93", 102, "Pears"},  {72, 646, "\xE2\x80\xA2", 90, "Vegetables"},
                {90, 628, "\xE2\x80\x93", 102, "Carrots"}, {90, 610, "\xE2\x80\x93", 102, "Leeks"},
                {72, 592, "\xE2\x80\xA2", 90, "Grains"},  {72, 574, "\xE2\x80\x93", 90, "5,004"}};
    for (const auto& row : rows) {
        AddText(apart[0], row.marker, row.x, row.y, 12);
        AddText(apart[0], row.text, row.textX, row.y, 12);
    }
    md = Run(apart);
    Show("bullets apart", md);
    RAYOPDF_CHECK(Contains(md, "- Vegetables\n  - Carrots\n  - Leeks\n- Grains"), 1938);
    RAYOPDF_CHECK(!Contains(md, "- 5,004"), 1939);

    // An equation's number that starts a line inside a sentence is no list item; an item "(a)"
    // after a sentence end is one, and so is the next of its run after a line without one.
    std::vector<PageData> refer{NewPage(1)};
    AddText(refer[0], "Letting O denote the optimal value of the problem, we embark to solve", 72, 740, 10);
    AddText(refer[0], "(3) and characterize the optimal value. Towards that end, we assume", 72, 728, 10);
    AddText(refer[0], "a labeling of the user indices such that the rates are ordered.", 72, 716, 10);
    AddText(refer[0], "The method has two parts, each of them described below in turn.", 72, 690, 10);
    AddText(refer[0], "(a) the first part computes the mean of all of the samples and", 72, 676, 10);
    AddText(refer[0], "(b) the second part computes the variance of the same samples.", 72, 662, 10);
    md = Run(refer);
    Show("equation numbers starting lines", md);
    RAYOPDF_CHECK(Contains(md, "we embark to solve (3) and characterize") && !Contains(md, "- (3)"), 1941);
    RAYOPDF_CHECK(Contains(md, "- (a) the first part") && Contains(md, "- (b) the second part"), 1942);
    // The last item of an enumeration in a sentence ("...; and" before it) stays an item.
    std::vector<PageData> last{NewPage(1)};
    AddText(last[0], "Records kept by the hospital hold the dates of all of the inspections.", 72, 740, 10);
    AddText(last[0], "They also hold the measures taken to prevent any exposure; and", 72, 726, 10);
    AddText(last[0], "(v) the names of the physicians who use the radioactive sources.", 72, 712, 10);
    md = Run(last);
    Show("last item of an enumeration", md);
    RAYOPDF_CHECK(Contains(md, "- (v) the names"), 1942);
}

void TestMonospaceDocument() {
    // A page set in a monospace font: its lines make paragraphs, with no code spans.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Critical investigation of the roles public art plays in", 72, 740, 10, kGlyphMonospace);
    AddText(pages[0], "transnational social justice movements, historically and", 72, 728, 10, kGlyphMonospace);
    AddText(pages[0], "currently. Examination of the history of the mural.", 72, 716, 10, kGlyphMonospace);
    const std::string md = Run(pages);
    Show("monospace document", md);
    RAYOPDF_CHECK(Contains(md, "plays in transnational social justice movements, historically and currently.") &&
                      !Contains(md, "`"),
                  722);
}

Shape Box(float x0, float y0, float x1, float y1, ShapeKind kind, bool filled) {
    Shape s;
    s.x0 = x0, s.y0 = y0, s.x1 = x1, s.y1 = y1;
    s.kind = kind;
    s.filled = filled;
    s.stroked = !filled;
    return s;
}

void TestInlineStyles() {
    // A rule through the middle of a word strikes it; styles nest; punctuation set upright stays
    // outside a span; an italic letter alone is math, the pronoun "I" emphasis.
    std::vector<PageData> pages{NewPage(1)};
    float x = AddText(pages[0], "Some text with ", 72, 700, 10);
    const float x2 = AddText(pages[0], "deleted", x, 700, 10);
    AddText(pages[0], " words in it here.", x2, 700, 10);
    pages[0].shapes.push_back(Box(x, 702.8f, x2, 703.3f, ShapeKind::Line, false));
    x = AddText(pages[0], "Nesting: ", 72, 660, 10);
    x = AddText(pages[0], "strong ", x, 660, 10, kGlyphBold);
    x = AddText(pages[0], "inner", x, 660, 10, kGlyphBold | kGlyphItalic);
    x = AddText(pages[0], " text", x, 660, 10, kGlyphBold);
    AddText(pages[0], ", and plain words after it.", x, 660, 10);
    x = AddText(pages[0], "Let a page contain ", 72, 620, 10);
    x = AddText(pages[0], "n", x, 620, 10, kGlyphItalic);
    x = AddText(pages[0], " blocks, as ", x, 620, 10);
    x = AddText(pages[0], "I", x, 620, 10, kGlyphItalic);
    AddText(pages[0], " said before.", x, 620, 10);
    const std::string md = Run(pages);
    Show("inline styles", md);
    RAYOPDF_CHECK(Contains(md, "with ~~deleted~~ words"), 723);
    RAYOPDF_CHECK(Contains(md, "Nesting: **strong *inner* text**, and"), 724);
    // A URL broken over two lines under its link annotation is written whole.
    std::vector<PageData> url{NewPage(1)};
    const float u1 = AddText(url[0], "See https://example.com/do", 72, 700, 10);
    const float u2 = AddText(url[0], "cs/page for the details of this.", 72, 688, 10);
    for (int line = 0; line < 2; ++line) {
        LinkArea a;
        a.x0 = line == 0 ? 92 : 72, a.x1 = line == 0 ? u1 : u2 - 120, a.y0 = 698 - 12.0f * line, a.y1 = 708 - 12.0f * line;
        a.uri = static_cast<uint32_t>(url[0].text.size());
        url[0].text += "https://example.com/docs/page";
        a.uriLength = 29;
        url[0].links.push_back(a);
    }
    const std::string linked = Run(url);
    Show("broken url", linked);
    RAYOPDF_CHECK(Contains(linked, "See https://example.com/docs/page for"), 732);
    RAYOPDF_CHECK(Contains(md, "contain n blocks, as *I* said"), 725);
}

void TestAlertAndListings() {
    // A quote bar beside a lone "Note" and its text: a GitHub alert.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "A paragraph before the alert box.", 54, 650, 10);
    AddText(pages[0], "Note", 68, 615, 10, kGlyphBold);
    AddText(pages[0], "Useful information for readers here.", 68, 600, 10);
    pages[0].shapes.push_back(Box(54, 592, 57, 627, ShapeKind::Rect, true));
    std::string md = Run(pages);
    Show("alert", md);
    RAYOPDF_CHECK(Contains(md, "> [!NOTE]\n> Useful information for readers here."), 726);
    // Two listings 1.5 lines apart are two code blocks; a blank line inside one is a whole line.
    std::vector<PageData> code{NewPage(1)};
    AddText(code[0], "Two listings follow here.", 72, 720, 10);
    AddText(code[0], "a1 = 1", 72, 700, 10, kGlyphMonospace, 0.6f);
    AddText(code[0], "a2 = 2", 72, 688, 10, kGlyphMonospace, 0.6f);
    AddText(code[0], "a3 = 3", 72, 664, 10, kGlyphMonospace, 0.6f);
    AddText(code[0], "b1 = 4", 72, 646, 10, kGlyphMonospace, 0.6f);
    AddText(code[0], "b2 = 5", 72, 634, 10, kGlyphMonospace, 0.6f);
    AddText(code[0], "A closing paragraph after both listings.", 72, 610, 10);
    md = Run(code);
    Show("listings", md);
    RAYOPDF_CHECK(Contains(md, "```\na1 = 1\na2 = 2\n\na3 = 3\n```\n\n```\nb1 = 4\nb2 = 5\n```"), 727);
    // The dots of a dotted rule beside lines are no bullets.
    std::vector<PageData> dots{NewPage(1)};
    for (int i = 0; i < 4; ++i)
        AddText(dots[0], "Reference entry line number " + std::to_string(i) + " here.", 80, 700 - 10.0f * i, 7.5f);
    for (int i = 0; i < 10; ++i)
        dots[0].shapes.push_back(Box(70, 668 + 4.0f * i, 71, 669 + 4.0f * i, ShapeKind::Other, true));
    md = Run(dots);
    Show("dotted rule", md);
    RAYOPDF_CHECK(!Contains(md, "- ") && Contains(md, "number 0 here."), 728);
    // Upright closing punctuation set after an italic glyph with TeX's italic correction
    // (0.14 em) stays in the word; an italic word, a space and an upright word stay two words.
    std::vector<PageData> ital{NewPage(1)};
    float x = AddText(ital[0], "The genes ", 72, 700, 10);
    x = AddText(ital[0], "Toc1", x, 700, 10, kGlyphItalic);
    x = AddText(ital[0], "/", x + 1.4f, 700, 10);
    x = AddText(ital[0], "Cca1", x, 700, 10, kGlyphItalic);
    AddText(ital[0], " are expressed in the cells.", x + 1.4f, 700, 10);
    x = AddText(ital[0], "Here the ", 72, 680, 10);
    x = AddText(ital[0], "italic", x, 680, 10, kGlyphItalic);
    AddText(ital[0], " word ends before more text.", x, 680, 10);
    md = Run(ital);
    Show("italic correction", md);
    RAYOPDF_CHECK(Contains(md, "*Toc1/Cca1* are"), 1944);
    RAYOPDF_CHECK(Contains(md, "*italic* word ends"), 1948);
}

void TestTitleBlockAndRtlStop() {
    // A two-line centred title joins; the author line centred under it is no heading.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Pinching Systems:", 221, 720, 20);
    AddText(pages[0], "Curse?", 276, 696, 20);
    AddText(pages[0], "Jane Roe", 282, 664, 12);
    AddText(pages[0], "1 Introduction", 72, 630, 12, kGlyphBold);
    for (int i = 0; i < 5; ++i)
        AddText(pages[0], "Body text of the paper runs across the whole column here.", 72, 610 - 12.0f * i, 10);
    std::string md = Run(pages);
    Show("title block", md);
    RAYOPDF_CHECK(Contains(md, "# Pinching Systems: Curse?\n\nJane Roe\n\n"), 729);
    RAYOPDF_CHECK(Contains(md, "# 1 Introduction"), 730);
    // A full stop after a right-to-left word in a left-to-right line touches the word.
    std::vector<PageData> rtl{NewPage(1)};
    const float x = AddText(rtl[0], "\xD8\xA8\xD8\xA7\xD8\xAA\xD9\x83", 72, 700, 10);  // visual order of كتاب
    AddText(rtl[0], ".", x, 700, 10);
    AddText(rtl[0], "A long left-to-right line that sets the right edge of the text block.", 72, 680, 10);
    md = Run(rtl);
    Show("rtl stop", md);
    RAYOPDF_CHECK(Contains(md, "\xD9\x83\xD8\xAA\xD8\xA7\xD8\xA8."), 731);
}

void TestLinksMathAndNumbering() {
    // A link annotation over "reference," leaves the comma after the link.
    std::vector<PageData> pages{NewPage(1)};
    const float x = AddText(pages[0], "See the full ", 72, 700, 10);
    const float x2 = AddText(pages[0], "reference,", x, 700, 10);
    AddText(pages[0], " and more text after it.", x2, 700, 10);
    LinkArea a;
    a.x0 = x - 1, a.x1 = x2 + 1, a.y0 = 697, a.y1 = 709;
    a.uri = static_cast<uint32_t>(pages[0].text.size());
    pages[0].text += "https://x.org/";
    a.uriLength = 14;
    pages[0].links.push_back(a);
    // Mathematical alphanumerics in a fixed-pitch math font are no code.
    float m = AddText(pages[0], "The relation ", 72, 670, 10);
    m = AddText(pages[0], "\xF0\x9D\x90\xB8=\xF0\x9D\x91\x9A\xF0\x9D\x91\x90", m, 670, 10, kGlyphMonospace);
    AddText(pages[0], " holds for every body at rest.", m, 670, 10);
    std::string md = Run(pages);
    Show("link punctuation and math", md);
    RAYOPDF_CHECK(Contains(md, "full [reference](https://x.org/), and"), 733);
    RAYOPDF_CHECK(!Contains(md, "`"), 734);
    // Section numbers split one heading style into levels; "Abstract" sits with the sections.
    std::vector<PageData> paper{NewPage(1)};
    const char* heads[] = {"Abstract", "4 Results", "4.1 Setup", "4.1.1 Details", "5 Discussion"};
    AddText(paper[0], "A Paper Title", 72, 740, 20);
    for (int i = 0; i < 5; ++i) {
        AddText(paper[0], heads[i], 72, 700 - 60.0f * i, i == 0 ? 10 : 12, kGlyphBold);
        AddText(paper[0], "Body text of this part runs long enough to set the body size of the page.", 72,
                680 - 60.0f * i, 10);
        AddText(paper[0], "It goes on over a second line of body text in the same paragraph here.", 72,
                668 - 60.0f * i, 10);
    }
    md = Run(paper);
    Show("numbered levels", md);
    RAYOPDF_CHECK(Contains(md, "## Abstract") && Contains(md, "## 4 Results") && Contains(md, "### 4.1 Setup") &&
                      Contains(md, "#### 4.1.1 Details") && Contains(md, "## 5 Discussion"),
                  735);
    // A document set bold throughout keeps its "Table of Contents" title.
    std::vector<PageData> toc{NewPage(1)};
    AddText(toc[0], "Table of Contents", 72, 720, 12, kGlyphBold);
    for (int i = 0; i < 8; ++i)
        AddText(toc[0], "Laboratory exercise number " + std::to_string(i) + " ........................ " + std::to_string(3 * i + 3),
                72, 690 - 20.0f * i, 12, kGlyphBold);
    md = Run(toc);
    Show("bold contents", md);
    RAYOPDF_CHECK(Contains(md, "# Table of Contents\n"), 736);
}

// List markers: every bullet and task box, enumerators with their values, and look-alikes that
// are none (ParseMarker filters on the first byte before comparing).
void TestMarkers() {
    static const char* const kBullets[] = {
        "\xE2\x80\xA2", "\xE2\x97\xA6", "\xE2\x96\xAA", "\xE2\x96\xAB", "\xE2\x97\x8F", "\xE2\x97\x8B",
        "\xE2\x80\xA3", "\xE2\x81\x83", "\xE2\x80\x93", "-",            "*",            "\xC2\xB7",
        "\xE2\x96\xA0", "\xE2\x96\xA1", "\xE2\x96\xBA", "\xE2\x96\xB6", "\xE2\x9E\xA2", "\xE2\x9E\xA4",
        "\xE2\x9D\x96", "\xE2\x99\xA6", "\xE2\x97\x86", "\xE2\x88\x99", "\xE2\x97\xBE", "\xEF\x82\xB7",
        "\xEF\x82\xA7", "\xEF\x83\x98", "\xEF\x81\xB6", "\xEF\x82\xA8", "\xE2\x80\x94", "\xE2\x9C\x93",
        "\xE2\x9C\x94",
    };
    uint32_t value = 7;
    for (const char* b : kBullets) RAYOPDF_CHECK(ParseMarker(b, value) == Marker::Bullet && value == 0, 421);
    RAYOPDF_CHECK(ParseMarker("\xE2\x98\x90", value) == Marker::TaskOpen, 422);
    RAYOPDF_CHECK(ParseMarker("\xE2\x98\x91", value) == Marker::TaskDone, 423);
    RAYOPDF_CHECK(ParseMarker("\xE2\x98\x92", value) == Marker::TaskDone, 424);
    for (const char* none : {"", "+", "--", "**", "\xC2\xB7\xC2\xB7", "\xE2\x80\xA0", "\xE2\x80\xA2x", "x", "\xEF\x82\xB6",
                             "\xC2\xA0", "1", "123456789."})
        RAYOPDF_CHECK(ParseMarker(none, value) == Marker::None, 425);
    RAYOPDF_CHECK(ParseMarker("12.", value) == Marker::Number && value == 12, 426);
    RAYOPDF_CHECK(ParseMarker("(iv)", value) == Marker::Roman && value == 4, 427);
    RAYOPDF_CHECK(ParseMarker("b)", value) == Marker::Letter && value == 2, 428);
    RAYOPDF_CHECK(ParseMarker("-.", value) == Marker::None, 429);
}

void TestQuotesTasksAndFormulas() {
    // A paragraph inset by about two and a half em on both sides between body paragraphs: a quote
    // set by indentation alone (LaTeX's quote environment).
    const std::string body = "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu nu xi omicron pi rho sig.";
    std::vector<PageData> pages{NewPage(1)};
    for (int i = 0; i < 3; ++i) AddText(pages[0], body, 72, 700 - 12.0f * i, 10);
    AddText(pages[0], "The quoted words run on over two lines that are inset from both edges of the column", 96, 658, 10);
    AddText(pages[0], "and end the quotation here.", 96, 646, 10);
    for (int i = 0; i < 3; ++i) AddText(pages[0], body, 72, 622 - 12.0f * i, 10);
    std::string md = Run(pages);
    Show("indented quote", md);
    RAYOPDF_CHECK(Contains(md, "\n\n> The quoted words run on over two lines") && Contains(md, "quotation here.\n\nalpha"), 737);
    // LaTeX's third itemize level "∗", and task lists drawn as "⊠" (done) and "□" (open).
    std::vector<PageData> lists{NewPage(1)};
    float x = AddText(lists[0], "\xE2\x80\xA2", 72, 700, 10);
    AddText(lists[0], "Fruit", x + 4, 700, 10);
    x = AddText(lists[0], "\xE2\x80\x93", 90, 688, 10);
    AddText(lists[0], "Apples", x + 4, 688, 10);
    x = AddText(lists[0], "\xE2\x88\x97", 108, 676, 10);
    AddText(lists[0], "Granny Smith", x + 4, 676, 10);
    x = AddText(lists[0], "\xE2\x8A\xA0", 72, 650, 10);
    AddText(lists[0], "Write the draft", x + 4, 650, 10);
    x = AddText(lists[0], "\xE2\x96\xA1", 72, 638, 10);
    AddText(lists[0], "Review the draft", x + 4, 638, 10);
    md = Run(lists);
    Show("bullets and boxes", md);
    RAYOPDF_CHECK(Contains(md, "    - Granny Smith") && Contains(md, "- [x] Write the draft\n- [ ] Review the draft"), 738);
    // A display formula in pieces (a limit above, one below) is one paragraph.
    std::vector<PageData> formula{NewPage(1)};
    AddText(formula[0], "The integral of the square function over the unit interval follows here:", 72, 700, 10);
    AddText(formula[0], "1", 300, 670, 7);
    AddText(formula[0], "\xE2\x88\xAB \xF0\x9D\x91\xA5 \xF0\x9D\x91\x91\xF0\x9D\x91\xA5 = \xF0\x9D\x91\xA6", 290, 660, 10);
    AddText(formula[0], "0", 300, 652, 7);
    AddText(formula[0], "The sum of the first natural numbers comes next in the same way below.", 72, 620, 10);
    md = Run(formula);
    Show("formula pieces", md);
    const size_t integral = md.find("\xE2\x88\xAB");
    const size_t from = md.rfind("\n\n", integral), to = md.find("\n\n", integral);
    RAYOPDF_CHECK(integral != std::string::npos && from != std::string::npos && to != std::string::npos &&
                      md.compare(from, to - from, "\n\n1 \xE2\x88\xAB \xF0\x9D\x91\xA5 \xF0\x9D\x91\x91\xF0\x9D\x91\xA5 = "
                                                  "\xF0\x9D\x91\xA6 0") == 0,
                  739);
}

void TestShadingMathAndGutters() {
    // Lines shaded one by one in bands of one width, in a proportional font: a code listing.
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "The listing below prints a greeting when it runs.", 54, 720, 11);
    AddText(pages[0], "package main", 62, 700, 9.5f);
    AddText(pages[0], "func main() {", 62, 687, 9.5f);
    AddText(pages[0], "}", 62, 674, 9.5f);
    for (const float y : {700.0f, 687.0f, 674.0f}) pages[0].shapes.push_back(Box(54, y - 4, 541, y + 9.5f, ShapeKind::Rect, true));
    AddText(pages[0], "Text after the listing ends the example.", 54, 650, 11);
    std::string md = Run(pages);
    Show("shaded listing", md);
    RAYOPDF_CHECK(Contains(md, "```\npackage main\nfunc main() {\n}\n```"), 740);
    // Text that goes on in lowercase heads nothing, however large; italic letters of a product
    // ("4ac") and of an ordinal ("n-th") are math, not emphasis; a bold letter beside math is no
    // strong emphasis.
    std::vector<PageData> math{NewPage(1)};
    AddText(math[0], "Body text of the page runs long enough here to set the body size of it.", 72, 700, 10);
    AddText(math[0], "and so on", 72, 670, 14);
    float x = AddText(math[0], "The discriminant is b squared minus 4", 72, 640, 10);
    x = AddText(math[0], "ac", x, 640, 10, kGlyphItalic);
    x = AddText(math[0], ", for the ", x, 640, 10);
    x = AddText(math[0], "n", x, 640, 10, kGlyphItalic);
    x = AddText(math[0], "-th root. The field ", x, 640, 10);
    x = AddText(math[0], "E", x, 640, 10, kGlyphBold);
    AddText(math[0], " = \xF0\x9D\x9C\x8C holds.", x, 640, 10);
    md = Run(math);
    Show("lowercase and math styles", md);
    RAYOPDF_CHECK(!Contains(md, "# and so on") && Contains(md, "and so on"), 741);
    RAYOPDF_CHECK(Contains(md, "minus 4ac, for the n-th root. The field E = "), 742);
    // A column's first quote mark hanging into the gutter: the gutter still splits the line.
    PageData columns = NewPage(1);
    const char* left[] = {"left one alpha beta gamma delt", "left two alpha beta gamma and.", "left three alpha beta gamma de",
                          "left four alpha beta gamma del"};
    for (int i = 0; i < 4; ++i) {
        const float y = 700 - 12.0f * i;
        AddText(columns, left[i], 150, y, 10);
        if (i == 1) {
            // The left text ends at 300, the mark hangs at 304, the right text starts at 314.
            AddText(columns, "\xE2\x80\x9C", 304, y, 10);
            AddText(columns, "Would it be of use now said", 314, y, 10);
        } else {
            AddText(columns, "right column words go here ok", 314, y, 10);
        }
    }
    BuildLines(columns);
    bool split = false, joined = false;
    std::string text;
    for (const Line& line : columns.lines) {
        LineText(columns, line, text);
        split = split || (text.compare(0, 3, "\xE2\x80\x9C") == 0 && Contains(text, "Would"));
        joined = joined || (Contains(text, "and.") && Contains(text, "Would"));
    }
    RAYOPDF_CHECK(split && !joined, 743);
}

// The bits of a glyph's four box floats.
bool SameBoxBits(const Glyph& a, const Glyph& b) {
    const float fa[4] = {a.u0, a.u1, a.vb, a.vt};
    const float fb[4] = {b.u0, b.u1, b.vb, b.vt};
    return std::memcmp(fa, fb, sizeof fa) == 0;
}

// layout/glyph_box.h: the SSE2 box has the scalar reference's bits on random terms and on the
// edges (±0, equal corners, sums overflowing to infinity, every direction, centres on the clip's
// edges, an empty clip), and the reference gives the box of a plain upright glyph.
void TestGlyphBox() {
    uint64_t state = 1;
    const auto next = [&state]() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(state >> 33);
    };
    // A finite value: random magnitudes and signs, with zeros of both signs, small integers (equal
    // corners and centres on the clip) and huge values (overflow) mixed in.
    const auto value = [&]() -> double {
        switch (next() % 8) {
        case 0: return (next() & 1) ? 0.0 : -0.0;
        case 1: return static_cast<double>(static_cast<int>(next() % 9) - 4);
        case 2: return ((next() & 1) ? 1 : -1) * 1e308 * (1 + (next() % 7) / 8.0);
        case 3: return (static_cast<double>(next()) - 2147483648.0) / 65536.0 * 1e-300;
        default: return (static_cast<double>(next()) - 2147483648.0) / 4194304.0;
        }
    };
    size_t infinite = 0, clipped = 0, inside = 0;
    for (int i = 0; i < 200000; ++i) {
        const double xa0 = value(), xb0 = value(), yc0 = value(), yd0 = value(), yc1 = value(), yd1 = value();
        BoxTerms t;
        t.r[0] = value(), t.r[1] = value();
        t.s0[0] = xa0 + yc0, t.s0[1] = xb0 + yd0;
        t.s1[0] = xa0 + yc1, t.s1[1] = xb0 + yd1;
        t.y0[0] = yc0, t.y0[1] = yd0;
        t.y1[0] = yc1, t.y1[1] = yd1;
        t.clipLo[0] = value(), t.clipLo[1] = value();
        t.clipHi[0] = (next() & 3) ? t.clipLo[0] + std::fabs(value()) : value();
        t.clipHi[1] = (next() & 3) ? t.clipLo[1] + std::fabs(value()) : value();
        t.clipEmpty = next() % 16 == 0;
        const double width = value(), e = value(), f = value();
        const uint8_t dir = static_cast<uint8_t>(next() % 4);
        Glyph scalar, simd;
        const bool clipScalar = BoxScalar(t, width, e, f, dir, scalar);
#if defined(RAYOPDF_GLYPH_BOX_SSE2)
        const bool clipSimd = BoxSse2(t, width, e, f, dir, simd);
#else
        const bool clipSimd = BoxScalar(t, width, e, f, dir, simd);
#endif
        RAYOPDF_CHECK(SameBoxBits(scalar, simd), 744);
        RAYOPDF_CHECK(clipScalar == clipSimd, 745);
        infinite += std::isinf(scalar.u0) || std::isinf(scalar.vt);
        (clipScalar ? clipped : inside)++;
    }
    RAYOPDF_CHECK(infinite > 0 && clipped > 0 && inside > 0, 746);
    // An upright glyph 0.5 wide at size 10 from (100, 200), descent -0.25, ascent 0.75: Trm is
    // [10 0 0 10 100 200], so the box is 100..105 by 197.5..207.5; a clip around it keeps it.
    BoxTerms t{};
    t.r[0] = 10, t.r[1] = 0;
    t.s0[0] = 0, t.s0[1] = -2.5;
    t.s1[0] = 0, t.s1[1] = 7.5;
    t.y0[0] = 0, t.y0[1] = -2.5;
    t.y1[0] = 0, t.y1[1] = 7.5;
    t.clipLo[0] = -1, t.clipLo[1] = -1, t.clipHi[0] = 613, t.clipHi[1] = 793;
    t.clipEmpty = false;
    Glyph g;
    const bool cut = HorizontalBox(t, 0.5, 100, 200, 0, g);
    RAYOPDF_CHECK(!cut && g.u0 == 100 && g.u1 == 105 && g.vb == 197.5f && g.vt == 207.5f,
                  747);
}

// layout/path_box.h: the SSE2 path bounds have the scalar reference's bits, and the same answer
// whether any point was finite, on random CTMs and points with ±0, equal values, overflow to
// infinity, infinities and NaN mixed in, from an empty box and from a grown one.
void TestPathBox() {
    uint64_t state = 7;
    const auto next = [&state]() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(state >> 33);
    };
    const auto value = [&]() -> double {
        switch (next() % 10) {
        case 0: return (next() & 1) ? 0.0 : -0.0;
        case 1: return static_cast<double>(static_cast<int>(next() % 5) - 2);
        case 2: return ((next() & 1) ? 1 : -1) * 1e308 * (1 + (next() % 7) / 8.0);
        case 3: return (next() & 1) ? INFINITY : -INFINITY;
        case 4: return (next() % 4 == 0) ? NAN : 1.5;
        default: return (static_cast<double>(next()) - 2147483648.0) / 4194304.0;
        }
    };
    size_t skipped = 0, grown = 0;
    for (int i = 0; i < 200000; ++i) {
        double m[6], xy[6], a[4], b[4];
        for (double& v : m) v = value();
        for (double& v : xy) v = value();
        if (next() & 1) {
            a[0] = a[1] = INFINITY, a[2] = a[3] = -INFINITY;
        } else {
            for (double& v : a) v = static_cast<double>(static_cast<int>(next() % 9) - 4);
        }
        std::memcpy(b, a, sizeof a);
        const int count = 1 + static_cast<int>(next() % 3);
        const bool anyScalar = PathScalar(m, xy, count, a);
#if defined(RAYOPDF_PATH_BOX_SSE2)
        const bool anySimd = PathSse2(m, xy, count, b);
#else
        const bool anySimd = PathScalar(m, xy, count, b);
#endif
        RAYOPDF_CHECK(anyScalar == anySimd && std::memcmp(a, b, sizeof a) == 0, 748);
        (anyScalar ? grown : skipped)++;
    }
    // [2 0 0 3 10 20]: (1, 1) and (-1, 2) give (12, 23) and (8, 26); an infinite point leaves.
    const double m[6] = {2, 0, 0, 3, 10, 20}, xy[6] = {1, 1, INFINITY, 0, -1, 2};
    double box[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    const bool any = PathBounds(m, xy, 3, box);
    RAYOPDF_CHECK(any && grown > 0 && skipped > 0 && box[0] == 8 && box[1] == 23 && box[2] == 12 && box[3] == 26, 749);
}

// --- Output features: front matter, page markers, JSON (roadmap D6) -------------------------------

std::string ConvertPdfWith(const std::string& pdf, const ConvertOptions& options) {
    std::unique_ptr<Document> doc;
    RAYOPDF_CHECK(Document::Open(pdf, "", doc) == OpenStatus::Ok, 450);
    std::string out;
    ConvertReport report;
    Convert(*doc, options, out, report);
    return out;
}

std::string RunWith(std::vector<PageData>& pages, const OutputSettings& output) {
    std::string out;
    ConvertReport report;
    std::vector<PageTextQuality> quality(pages.size());
    ConvertPages(pages, quality, {}, false, out, report, nullptr, nullptr, MathMode::Unicode, nullptr, nullptr, &output);
    return out;
}

// The values of the "markdown" members of a JSON text, unescaped.
std::vector<std::string> MarkdownValues(const std::string& json) {
    std::vector<std::string> values;
    const std::string key = "\"markdown\":\"";
    for (size_t at = json.find(key); at != std::string::npos; at = json.find(key, at)) {
        at += key.size();
        std::string value;
        while (at < json.size() && json[at] != '"') {
            char c = json[at++];
            if (c == '\\' && at < json.size()) {
                const char e = json[at++];
                c = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e;
                if (e == 'u' && at + 4 <= json.size()) {
                    c = static_cast<char>(std::strtol(json.substr(at, 4).c_str(), nullptr, 16));
                    at += 4;
                }
            }
            value.push_back(c);
        }
        values.push_back(value);
    }
    return values;
}

// The document information as YAML front matter: escaped strings, the date in ISO 8601 with its
// offset, the page count; the same fields as the JSON output's metadata.
void TestFrontMatter() {
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    const int content = b.AddFlateStream("", "BT /F1 12 Tf 72 700 Td (Hello world) Tj ET");
    const int page = b.Add("<< /Type /Page /Parent " + std::to_string(pages) +
                           " 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 "
                           "/BaseFont /Helvetica >> >> >> /Contents " + std::to_string(content) + " 0 R >>");
    const int info = b.Add("<< /Title (A \"quoted\" title ) /Author (Ann Author) /CreationDate (D:20210304102030+01'00') "
                           "/Producer 42 >>");
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    const std::string pdf = b.Build(catalog, "/Info " + std::to_string(info) + " 0 R");
    ConvertOptions options;
    options.frontMatter = true;
    const std::string md = ConvertPdfWith(pdf, options);
    Show("front matter", md);
    RAYOPDF_CHECK(md == "---\ntitle: \"A \\\"quoted\\\" title\"\nauthor: \"Ann Author\"\n"
                        "created: \"2021-03-04T10:20:30+01:00\"\npages: 1\n---\n\nHello world\n",
                  1909);
    options.format = OutputFormat::Json;
    const std::string json = ConvertPdfWith(pdf, options);
    RAYOPDF_CHECK(Contains(json, ",\"metadata\":{\"title\":\"A \\\"quoted\\\" title\",\"author\":\"Ann Author\","
                                 "\"created\":\"2021-03-04T10:20:30+01:00\"},") &&
                      json.compare(0, 4, "{\"ra") == 0 && !Contains(json, "---"),
                  1917);
}

void TestPdfDates() {
    std::string iso;
    RAYOPDF_CHECK(PdfDateToIso("D:2021", iso) && iso == "2021-01-01T00:00:00", 1910);
    RAYOPDF_CHECK(PdfDateToIso("D:20211231235959Z", iso) && iso == "2021-12-31T23:59:59Z", 1911);
    RAYOPDF_CHECK(!PdfDateToIso("garbage", iso) && !PdfDateToIso("D:20211301", iso) &&
                      !PdfDateToIso("D:2021123", iso) && PdfDateToIso("20210304-05'30", iso) &&
                      iso == "2021-03-04T00:00:00-05:30",
                  1912);
}

// A marker before each page's first block; a page whose text only continues a paragraph of the
// page before still has its marker, after that paragraph.
void TestPageMarkers() {
    OutputSettings markers;
    markers.pageMarkers = true;
    std::vector<PageData> two{NewPage(1), NewPage(2)};
    AddText(two[0], "First page text ends here.", 72, 700, 10);
    AddText(two[1], "Second page text ends here.", 72, 700, 10);
    const std::string md = RunWith(two, markers);
    Show("page markers", md);
    RAYOPDF_CHECK(md == "<!-- page 1 -->\n\nFirst page text ends here.\n\n<!-- page 2 -->\n\nSecond page text ends here.\n",
                  1913);
    std::vector<PageData> three{NewPage(1), NewPage(2), NewPage(3)};
    AddText(three[0], "The first page ends in the middle of a", 72, 60, 10);
    AddText(three[1], "sentence that the second page ends.", 72, 740, 10);
    AddText(three[2], "Third page text.", 72, 740, 10);
    const std::string runOn = RunWith(three, markers);
    Show("page markers, run-on page", runOn);
    RAYOPDF_CHECK(Contains(runOn, "<!-- page 1 -->\n\nThe first page ends in the middle of a sentence that the second "
                                  "page ends.\n\n<!-- page 2 -->\n\n<!-- page 3 -->\n\nThird page text.\n"),
                  1914);
}

// JSON: every block with its type and page, a table's cells, and its Markdown as the Markdown
// output writes it, in the same order.
void TestJsonOutput() {
    const auto build = [] {
        std::vector<PageData> pages{NewPage(1), NewPage(2)};
        PageData& page = pages[0];
        AddText(page, "Big Title", 72, 700, 20);
        AddText(page, "Body text that is long enough to be a paragraph line.", 72, 660, 10);
        AddText(page, "Second line of the same paragraph goes here and ends.", 72, 648, 10);
        float x = AddText(page, "\xE2\x80\xA2", 72, 620, 10);
        AddText(page, "first item", x + 8, 620, 10);
        x = AddText(page, "\xE2\x80\xA2", 72, 606, 10);
        AddText(page, "second item", x + 8, 606, 10);
        for (float y : {560.0f, 540.0f, 520.0f}) page.rulings.push_back(Ruling{72, y - 0.25f, 300, y + 0.25f, kRulingStroke});
        for (float rx : {72.0f, 180.0f, 300.0f}) page.rulings.push_back(Ruling{rx - 0.25f, 520, rx + 0.25f, 560, kRulingStroke});
        AddText(page, "Key", 76, 546, 10);
        AddText(page, "Value", 184, 546, 10);
        AddText(page, "alpha", 76, 526, 10);
        AddText(page, "42", 184, 526, 10);
        AddText(page, "A closing paragraph after the table ends the page.", 72, 480, 10);
        AddText(pages[1], "Second page paragraph ends here.", 72, 700, 10);
        return pages;
    };
    std::vector<PageData> forMarkdown = build(), forJson = build();
    const std::string md = Run(forMarkdown);
    OutputSettings output;
    output.format = OutputFormat::Json;
    const std::string json = RunWith(forJson, output);
    Show("json", json);
    const std::vector<std::string> blocks = MarkdownValues(json);
    size_t at = 0;
    bool ordered = !blocks.empty();
    for (const std::string& block : blocks) {
        const size_t found = md.find(block, at);
        ordered = ordered && found != std::string::npos;
        if (found != std::string::npos) at = found + block.size();
    }
    RAYOPDF_CHECK(json.compare(0, 12, "{\"rayopdf\":\"") == 0 && Contains(json, "\"schema\":1,\"repaired\":false,") &&
                      Contains(json, "\"type\":\"heading\",\"page\":1,") && Contains(json, "\"level\":1,") &&
                      Contains(json, "\"type\":\"list_item\",\"page\":1,") &&
                      Contains(json, "\"type\":\"paragraph\",\"page\":2,") &&
                      Contains(json, "\"rows\":2,\"cols\":2,\"header_rows\":1,\"cells\":[{\"row\":0,\"col\":0,"
                                     "\"row_span\":1,\"col_span\":1,\"text\":\"Key\"},") &&
                      Contains(json, "{\"row\":1,\"col\":1,\"row_span\":1,\"col_span\":1,\"text\":\"42\"}],") &&
                      json.compare(json.size() - 3, 3, "]}\n") == 0 && blocks.size() == 7 && ordered,
                  1915);
}

// A turned line's box is on the page: its frame's box turned back upright, taller than wide.
void TestJsonTurnedBox() {
    ConvertOptions options;
    options.format = OutputFormat::Json;
    const std::string json = ConvertPdfWith(
        Test::OnePage("BT /F1 12 Tf 72 700 Td (A line of upright text on the page.) Tj ET\n"
                      "BT /F1 12 Tf 0 1 -1 0 300 200 Tm (Turned label text) Tj ET\n"),
        options);
    Show("json turned", json);
    bool inside = true, turned = false;
    int boxes = 0;
    for (size_t at = json.find("\"bbox\":["); at != std::string::npos; at = json.find("\"bbox\":[", at + 1)) {
        double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        inside = inside && std::sscanf(json.c_str() + at + 8, "%lf,%lf,%lf,%lf", &x0, &y0, &x1, &y1) == 4 && 0 <= x0 &&
                 x0 < x1 && x1 <= 612 && 0 <= y0 && y0 < y1 && y1 <= 792;
        turned = turned || (x1 - x0 < y1 - y0 && x0 > 280 && x1 < 310 && y0 > 190);
        ++boxes;
    }
    RAYOPDF_CHECK(inside && turned && boxes == 2, 1916);
}

// A glyph of `text` in `font`, its advance [x, x + width] on the baseline y.
void AddGlyph(PageData& page, std::string_view text, float x, float width, float y, float size, uint16_t font = 0) {
    Glyph g;
    g.u0 = x, g.u1 = x + width, g.vb = y - 0.2f * size, g.vt = y + 0.8f * size, g.v = y;
    g.size = size;
    g.text = static_cast<uint32_t>(page.text.size());
    page.text.append(text);
    g.textLength = static_cast<uint16_t>(text.size());
    g.font = font;
    page.glyphs.push_back(g);
}

std::string FirstLineText(PageData& page, bool mathScripts = false) {
    BuildLines(page, mathScripts);
    std::string text;
    if (!page.lines.empty()) LineText(page, page.lines[0], text);
    return text;
}

// LineView gives LineText's bytes for every line of `page` (BuildLines run, or lines built by
// hand) from every glyph on, past the line's end too.
bool ViewsMatch(const PageData& page) {
    std::string expected, scratch;
    for (const Line& line : page.lines)
        for (uint32_t skip = 0; skip <= line.count + 1; ++skip) {
            LineText(page, line, expected, skip);
            if (LineView(page, line, scratch, skip) != expected) return false;
        }
    return !page.lines.empty();
}

// Whether `view` lies in the page's text (read in place, not built).
bool InPageText(const PageData& page, std::string_view view) {
    return view.data() >= page.text.data() && view.data() + view.size() <= page.text.data() + page.text.size();
}

// A line's text read in place where its glyph texts follow each other with one ' ' at each word
// break, and built where they do not; the bytes are LineText's either way.
void TestLineViews() {
    std::string scratch, text;
    {
        // Space glyphs between the words: one ' ' at each break in the page text.
        PageData page = NewPage(1);
        AddText(page, "Hello world again", 72, 700, 10);
        BuildLines(page);
        const std::string_view view = page.lines.empty() ? std::string_view() : LineView(page, page.lines[0], scratch);
        RAYOPDF_CHECK(ViewsMatch(page) && view == "Hello world again" && InPageText(page, view), 2450);
    }
    {
        // A geometric word break, no space glyph: the ' ' is not in the page text.
        PageData page = NewPage(1);
        AddText(page, "Hello", 72, 700, 10);
        AddText(page, "world", 102, 700, 10);
        BuildLines(page);
        const std::string_view view = page.lines.empty() ? std::string_view() : LineView(page, page.lines[0], scratch);
        RAYOPDF_CHECK(ViewsMatch(page) && view == "Hello world" && !InPageText(page, view), 2451);
    }
    {
        // A no-break space glyph between the words: the break is one ' ', not the NBSP's bytes.
        PageData page = NewPage(1);
        AddText(page, "one", 72, 700, 10);
        AddGlyph(page, "\xC2\xA0", 87, 5, 700, 10);
        page.glyphs.back().flags |= kGlyphSpace;
        AddText(page, "two", 92, 700, 10);
        BuildLines(page);
        if (!page.lines.empty()) LineText(page, page.lines[0], text);
        RAYOPDF_CHECK(ViewsMatch(page) && text == "one two", 2452);
    }
    {
        // Two space glyphs between the words.
        PageData page = NewPage(1);
        AddText(page, "one  two", 72, 700, 10);
        BuildLines(page);
        RAYOPDF_CHECK(ViewsMatch(page), 2453);
    }
    {
        // An overprinted duplicate dropped at a word's end: its text lies between the words.
        PageData page = NewPage(1);
        AddText(page, "ab", 72, 700, 10);
        AddGlyph(page, "b", 77, 5, 700, 10);
        AddText(page, " cd", 82, 700, 10);
        BuildLines(page);
        RAYOPDF_CHECK(ViewsMatch(page) && ((page.glyphs[1].flags | page.glyphs[2].flags) & kGlyphDropped), 2454);
    }
    {
        // A combining mark after a space glyph.
        PageData page = NewPage(1);
        const float x = AddText(page, "a ", 72, 700, 10);
        AddGlyph(page, "\xCC\x81", x, 0, 700, 10);  // U+0301
        AddText(page, "b c", x, 700, 10);
        BuildLines(page);
        RAYOPDF_CHECK(ViewsMatch(page), 2455);
    }
    {
        // Right-to-left lines turned to logical order, brackets mirrored, beside an English line.
        PageData page = NewPage(1);
        const float right = AddText(page, "This English line sets the width of the text on the page.", 72, 720, 10);
        AddText(page, "\xD7\x9D\xD7\x9C\xD7\x95\xD7\xA2 \xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9", 72, 700, 10);
        AddText(page, "(\xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9)", right - 6 * 5, 650, 10);
        BuildLines(page);
        RAYOPDF_CHECK(ViewsMatch(page) && page.lines.size() == 3, 2456);
    }
    {
        // From a glyph past the first: the rest of the line in place; past the end, nothing.
        PageData page = NewPage(1);
        AddText(page, "Hello world again", 72, 700, 10);
        BuildLines(page);
        const Line line = page.lines.empty() ? Line() : page.lines[0];
        const std::string_view rest = LineView(page, line, scratch, 5);
        RAYOPDF_CHECK(rest == "world again" && InPageText(page, rest) && LineView(page, line, scratch, line.count).empty() &&
                          LineView(page, line, scratch, line.count + 3).empty(),
                      2457);
    }
    // Lines built by hand over "ab cd![](p1-1.png)": glyphs a b c d (c after a word break), an image
    // glyph (its Markdown link), and a glyph at the text's end that runs past it.
    PageData page = NewPage(1);
    page.text = "ab cd![](p1-1.png)";
    const uint32_t offsets[] = {0, 1, 3, 4, 5, 18};
    const uint16_t lengths[] = {1, 1, 1, 1, 13, 4};
    const uint16_t flags[] = {0, 0, kGlyphSpaceBefore, 0, kGlyphImage | kGlyphSpaceBefore, 0};
    for (uint32_t i = 0; i < 6; ++i) {
        Glyph g;
        g.text = offsets[i];
        g.textLength = lengths[i];
        g.flags = flags[i];
        page.glyphs.push_back(g);
    }
    const auto addLine = [&](std::initializer_list<uint32_t> glyphs) {
        Line line;
        line.first = static_cast<uint32_t>(page.lineGlyphs.size());
        line.count = static_cast<uint32_t>(glyphs.size());
        page.lineGlyphs.insert(page.lineGlyphs.end(), glyphs);
        page.lines.push_back(line);
    };
    {
        // A line whose text ends the page text (in place up to its last byte), and one whose last
        // glyph runs past the text's end (a run of its own, cut at the end).
        addLine({0, 1, 2, 3});
        addLine({4});
        addLine({2, 3, 5});
        const std::string_view last = LineView(page, page.lines[1], scratch);
        RAYOPDF_CHECK(ViewsMatch(page) && LineView(page, page.lines[0], scratch) == "ab cd" && last == "![](p1-1.png)" &&
                          last.data() + last.size() == page.text.data() + page.text.size(),
                      2458);
    }
    {
        // An image glyph inside a line (no ' ' before its link in the page text), and at its end.
        page.lines.clear(), page.lineGlyphs.clear();
        addLine({0, 1, 4, 2, 3});
        addLine({0, 1, 2, 3, 4});
        const std::string_view inside = LineView(page, page.lines[0], scratch);
        RAYOPDF_CHECK(ViewsMatch(page) && inside == "ab ![](p1-1.png) cd" && !InPageText(page, inside), 2459);
    }
}

// A spacing accent drawn over (or under) a letter of its font becomes one character with it.
void TestSpacingAccents() {
    {
        // TeX: the accent first, then a dotless ı under it (\'{\i}); the accent is wider.
        PageData page = NewPage(1);
        const float x = AddText(page, "Santamar", 72, 700, 10);
        AddGlyph(page, "\xC2\xB4", x - 1.1f, 5, 700, 10);  // ´
        AddGlyph(page, "\xC4\xB1", x, 2.8f, 700, 10);       // ı
        AddText(page, "a word", x + 2.8f, 700, 10);
        const std::string text = FirstLineText(page);
        RAYOPDF_CHECK(text == "Santamar\xC3\xAD" "a word", 1925);  // í
        // The letter keeps its advance; the accent is no glyph of the line (8 + 1 + 5 glyphs).
        const Glyph& i = page.glyphs[9];
        RAYOPDF_CHECK(page.lines.size() == 1 && page.lines[0].count == 14 && i.u0 == x && i.u1 == x + 2.8f &&
                          (page.glyphs[8].flags & kGlyphDropped) != 0,
                      1926);
    }
    {
        // The word gap after an accented letter is measured from the letter, not from its wider
        // accent: on a line with space glyphs (a word break past 0.3 em), 0.33 em after an ı under an
        // acute that reaches all but 0.02 em of that gap ("Jiří Sgall").
        PageData page = NewPage(1);
        const float x = AddText(page, "Pavel and Ji", 72, 700, 10);
        AddGlyph(page, "\xC2\xB4", x - 1.1f, 7, 700, 10);  // ´
        AddGlyph(page, "\xC4\xB1", x, 2.8f, 700, 10);       // ı
        AddText(page, "Sgall", x + 2.8f + 3.3f, 700, 10);
        RAYOPDF_CHECK(FirstLineText(page) == "Pavel and Ji\xC3\xAD Sgall", 1933);
    }
    {
        // A word processor: the accent after its letter, over it; the raised ring over a capital.
        PageData page = NewPage(1);
        float x = AddText(page, "Herna", 72, 700, 10);
        AddGlyph(page, "\xC2\xB4", x - 4.0f, 3, 700, 10);  // ´ over the a
        x = AddText(page, "ndez ", x, 700, 10);
        AddGlyph(page, "\xCB\x9A", x + 1, 3, 702.5f, 10);  // ˚ raised a quarter em
        AddGlyph(page, "A", x, 5, 700, 10);
        AddText(page, "ngstr", x + 5, 700, 10);
        RAYOPDF_CHECK(FirstLineText(page) == "Hern\xC3\xA1ndez \xC3\x85ngstr", 1927);  // á Å
    }
    {
        // The cedilla under its letter; a letter Unicode has no precomposed form of keeps the mark.
        PageData page = NewPage(1);
        float x = AddText(page, "avanc", 72, 700, 10);
        AddGlyph(page, "\xC2\xB8", x - 4.0f, 3, 700, 10);  // ¸ under the c
        x = AddText(page, "o q", x, 700, 10);
        AddGlyph(page, "\xC2\xA8", x - 4.0f, 3, 700, 10);  // ¨ over the q
        RAYOPDF_CHECK(FirstLineText(page) == "avan\xC3\xA7o q\xCC\x88", 1928);  // ç, q + U+0308
    }
    {
        // An accent over no letter stays: between words, and beside a letter it is not over.
        PageData page = NewPage(1);
        float x = AddText(page, "the ", 72, 700, 10);
        AddGlyph(page, "\xC2\xB4", x, 3, 700, 10);
        x = AddText(page, " key n", x + 3, 700, 10);
        AddGlyph(page, "\xC2\xB4", x + 0.5f, 3, 700, 10);
        AddText(page, "t", x + 3.5f, 700, 10);
        RAYOPDF_CHECK(FirstLineText(page) == "the \xC2\xB4 key n\xC2\xB4t", 1929);
    }
    {
        // Math's accents stay apart: an accent of a math font over its letter, and a text font's
        // accent over a math font's letter (TeX's \hat{x}).
        PageData page = NewPage(1);
        page.fontMath = {static_cast<uint8_t>(MathFont::None), static_cast<uint8_t>(MathFont::Italic)};
        float x = AddText(page, "with ", 72, 700, 10);
        AddGlyph(page, "\xCB\x86", x, 5, 700, 10, 1);  // ˆ of the math font
        AddGlyph(page, "y", x, 5, 700, 10, 1);
        x = AddText(page, " and ", x + 5, 700, 10);
        AddGlyph(page, "\xCB\x86", x, 5, 700, 10, 0);  // ˆ of the text font
        AddGlyph(page, "x", x, 5, 700, 10, 1);
        RAYOPDF_CHECK(FirstLineText(page) == "with \xCB\x86y and \xCB\x86x", 1930);
    }
    // With --math=latex a lone bold letter keeps its accent for the formula's rebuild (TeX's
    // \tilde{\mathbf{u}}: both of one bold font); a letter of a word, or of regular weight (the
    // unit Å), takes its accent all the same.
    const auto lone = [](bool mathScripts) {
        PageData page = NewPage(1);
        float x = AddText(page, "Gr", 72, 700, 10);
        AddGlyph(page, "\xC2\xA8", x, 5, 700, 10);  // ¨ over the o
        x = AddText(page, "obner ", x, 700, 10);
        AddGlyph(page, "\xCB\x9C", x, 5, 700, 10, 1);  // ˜ over a lone bold u
        AddGlyph(page, "u", x, 5, 700, 10, 1);
        page.glyphs[page.glyphs.size() - 2].flags = page.glyphs.back().flags = kGlyphBold;
        x = AddText(page, " = 10 ", x + 5, 700, 10);
        AddGlyph(page, "\xCB\x9A", x + 1, 3, 702.5f, 10);  // ˚ over a lone A
        AddGlyph(page, "A", x, 5, 700, 10);
        return FirstLineText(page, mathScripts);
    };
    RAYOPDF_CHECK(lone(true) == "Gr\xC3\xB6" "bner \xCB\x9Cu = 10 \xC3\x85" &&
                      lone(false) == "Gr\xC3\xB6" "bner \xC5\xA9 = 10 \xC3\x85",
                  1932);
}

// The text of the line of `page` that holds `needle` (BuildLines run already), else empty.
std::string LineHolding(const PageData& page, std::string_view needle) {
    std::string text;
    for (const Line& line : page.lines) {
        text.clear();
        LineText(page, line, text);
        if (text.find(needle) != std::string::npos) return text;
    }
    return std::string();
}

// Spacing accents that content order sets apart from the glyph they sit over are seated before it,
// or composed with a letter of their font.
void TestStrayAccents() {
    {
        // TeX's \hat over a formula's first glyph at a line start: the accent drawn first, the F
        // 0.72 em back to its left. Math's accent stays apart, just before its letter.
        for (bool mathScripts : {false, true}) {
            PageData page = NewPage(1);
            page.fontMath = {static_cast<uint8_t>(MathFont::None), static_cast<uint8_t>(MathFont::Italic)};
            AddGlyph(page, "\xCB\x86", 74.2f, 5, 700, 10, 0);  // ˆ
            AddGlyph(page, "F", 72, 6.4f, 700, 10, 1);
            AddText(page, " = 1 holds", 78.4f, 700, 10);
            RAYOPDF_CHECK(FirstLineText(page, mathScripts) == "\xCB\x86" "F = 1 holds" && page.lines.size() == 1, 1945);
        }
    }
    {
        // An acute drawn after the line, over the a of its font: composed. An acute after the line
        // over the space between two words has no letter and stays where it was drawn.
        PageData page = NewPage(1);
        const float x = AddText(page, "Herna", 72, 700, 10);
        AddText(page, "ndez wrote", x, 700, 10);
        AddGlyph(page, "\xC2\xB4", x - 4.0f, 3, 700, 10);    // ´ over the a
        AddGlyph(page, "\xC2\xB4", x + 21.0f, 3, 700, 10);   // ´ over the space
        RAYOPDF_CHECK(FirstLineText(page) == "Hern\xC3\xA1ndez wrote\xC2\xB4", 1946);
    }
    {
        // A tilde raised over a capital past the baseline tolerance, drawn after the line above:
        // a line of its own until it joins the line of the Ψ it sits over.
        PageData page = NewPage(1);
        AddText(page, "atom-", 72, 714, 10);
        AddGlyph(page, "\xCB\x9C", 103, 5, 703.5f, 10);  // ˜
        page.glyphs.back().vb = 709, page.glyphs.back().vt = 712;
        const float x = AddText(page, "where ", 72, 700, 10);
        AddGlyph(page, "\xCE\xA8", x, 7, 700, 10);  // Ψ
        AddText(page, " is", x + 7, 700, 10);
        BuildLines(page);
        RAYOPDF_CHECK(page.lines.size() == 2 && LineHolding(page, "where") == "where \xCB\x9C\xCE\xA8 is", 1947);
    }
}

// The same through whole conversions: Helvetica's acute (StandardEncoding \302) kerned over the
// letter before it, over a dotless i after it, and the cedilla (\313) under a c.
void TestPdfSpacingAccents() {
    const std::string md = ConvertPdf(Test::OnePage("BT /F1 12 Tf 72 700 Td [(Herna) 444.5 (\\302) -111.5 (ndez and Santamar)"
                                                    " 0 (\\302) 305.5 (\\365a avanc) 416.5 (\\313) -83.5 (o.)] TJ ET\n"));
    Show("pdf accents", md);
    RAYOPDF_CHECK(Contains(md, "Hern\xC3\xA1ndez and Santamar\xC3\xAD" "a avan\xC3\xA7o."), 1931);
}

// MeasurePage (layout/ocr_route.cpp) as it was before its one-load test of the common glyph, copied
// with the helpers it used: the reference the function is compared with.
namespace before {

constexpr float kJunkShare = 0.03f;
constexpr uint32_t kAccentedMinLetters = 50;
constexpr float kAccentedShare = 0.5f;
constexpr uint32_t kVowelMinLetters = 200;
constexpr float kVowelShareMax = 0.25f;
constexpr uint32_t kWordMin = 3, kWordMax = 20;
constexpr uint64_t kUnreliableMinGlyphs = 20;
constexpr float kGlyphShapeMin = 2.0f, kGlyphShapeMax = 40.0f;

bool LatinLetter(uint32_t cp) {
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
           (cp >= 0xC0 && cp <= 0x24F && cp != 0xD7 && cp != 0xF7);
}

bool Vowel(uint32_t cp) {
    if (cp < 0x80) {
        const uint32_t c = cp | 0x20;
        return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' || c == 'y';
    }
    if (cp >= 0xE0) cp -= 0x20;
    return (cp >= 0xC0 && cp <= 0xC5) || (cp >= 0xC8 && cp <= 0xCF) || (cp >= 0xD2 && cp <= 0xD6) ||
           (cp >= 0xD8 && cp <= 0xDD) || cp == 0xDF;
}

uint32_t NextCodePoint(std::string_view text, size_t& at) {
    const unsigned char b = static_cast<unsigned char>(text[at++]);
    if (b < 0x80) return b;
    int extra = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : -1;
    if (extra < 0) return 0xFFFD;
    uint32_t cp = b & (0x3F >> extra);
    for (; extra > 0; --extra) {
        if (at >= text.size() || (static_cast<unsigned char>(text[at]) & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | (static_cast<unsigned char>(text[at++]) & 0x3F);
    }
    return cp;
}

bool Space(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == 0xA0 || cp == 0x3000 ||
           (cp >= 0x2000 && cp <= 0x200A);
}

float Area(const ImageBox& image) {
    return std::max(0.0f, image.x1 - image.x0) * std::max(0.0f, image.y1 - image.y0);
}

enum : uint8_t { kAsciiSpace = 1, kAsciiJunk = 2, kAsciiLetter = 4, kAsciiVowel = 8 };
struct AsciiClasses {
    uint8_t of[128];
    constexpr AsciiClasses() : of() {
        for (int c = 0; c < 128; ++c) {
            uint8_t k = 0;
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') k |= kAsciiSpace;
            if ((c < 0x20 && c != '\t' && c != '\n' && c != '\f') || c == 0x7F) k |= kAsciiJunk;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) k |= kAsciiLetter;
            const int lower = c | 0x20;
            if ((k & kAsciiLetter) &&
                (lower == 'a' || lower == 'e' || lower == 'i' || lower == 'o' || lower == 'u' || lower == 'y'))
                k |= kAsciiVowel;
            of[c] = k;
        }
    }
};
constexpr AsciiClasses kAscii;

constexpr uint64_t kLetter = 1, kVowel = uint64_t(1) << 32;
struct AsciiLetters {
    uint64_t of[256];
    constexpr AsciiLetters() : of() {
        for (int c = 0; c < 128; ++c)
            of[c] = (kAscii.of[c] & kAsciiLetter) ? kLetter | ((kAscii.of[c] & kAsciiVowel) ? kVowel : 0) : 0;
    }
};
constexpr AsciiLetters kAsciiLetters;

void MeasurePage(const PageData& page, uint64_t glyphs, uint64_t unreliable, PageSignals& signals) {
    signals = PageSignals();
    uint64_t tally = 0;
    uint32_t others = 0, junk = 0, accented = 0, wordLetters = 0, wordVowels = 0;
    uint64_t letters = 0, wordStart = 0;
    const auto endWord = [&] {
        const uint64_t word = letters - wordStart;
        const uint32_t length = static_cast<uint32_t>(word);
        if (length >= kWordMin && length <= kWordMax) wordLetters += length, wordVowels += static_cast<uint32_t>(word >> 32);
        wordStart = letters;
    };
    const unsigned char* const base = reinterpret_cast<const unsigned char*>(page.text.data());
    const size_t textSize = page.text.size();
    const Glyph* const all = page.glyphs.data();
    const uint32_t count = static_cast<uint32_t>(page.glyphs.size());
    const bool drawn = page.annotationEnd > page.annotationFirst && page.annotationEnd <= count;
    const uint32_t skipFrom = drawn ? page.annotationFirst : count, skipTo = drawn ? page.annotationEnd : count;
    for (int part = 0; part < 2; ++part)
    for (const Glyph *gp = all + (part ? skipTo : 0), *const gend = all + (part ? count : skipFrom); gp != gend; ++gp) {
        const Glyph& g = *gp;
        const uint16_t flags = g.flags;
        if (flags & (kGlyphSpace | kGlyphDropped | kGlyphClipped | kGlyphImage)) {
            if (flags & kGlyphSpace) endWord();
            continue;
        }
        if (!(g.size >= 1.0f)) continue;
        const size_t start = g.text, length = g.textLength;
        if (length == 1) {
            if (start >= textSize) continue;
            tally += 1 + (uint64_t(flags & kGlyphInvisible) << 29);
            const unsigned char c = base[start];
            const uint64_t letter = kAsciiLetters.of[c];
            if (letter != 0) {
                letters += letter;
                continue;
            }
            if (c < 0x80) {
                const uint8_t k = kAscii.of[c];
                if (!(k & kAsciiSpace)) others++;
                junk += (k & kAsciiJunk) ? 1 : 0;
                endWord();
                continue;
            }
        } else {
            if (length == 0 || start + length > textSize) continue;
            tally += 1 + (uint64_t(flags & kGlyphInvisible) << 29);
        }
        const unsigned char* p = base + start;
        const unsigned char* const end = p + length;
        while (p < end) {
            if (*p < 0x80) {
                const uint64_t letter = kAsciiLetters.of[*p];
                const uint8_t k = kAscii.of[*p++];
                if (letter != 0) {
                    letters += letter;
                    continue;
                }
                if (!(k & kAsciiSpace)) others++;
                junk += (k & kAsciiJunk) ? 1 : 0;
                endWord();
                continue;
            }
            size_t at = size_t(p - base);
            const uint32_t cp = NextCodePoint(std::string_view(page.text.data(), size_t(end - base)), at);
            p = base + at;
            if (Space(cp)) {
                endWord();
                continue;
            }
            if (Text::Repair::IsJunk(cp)) junk++;
            if (!LatinLetter(cp)) {
                others++;
                endWord();
                continue;
            }
            if (cp >= 0xC0) accented++;
            letters += Vowel(cp) ? kLetter | kVowel : kLetter;
        }
    }
    endWord();
    const uint32_t latin = static_cast<uint32_t>(letters);
    const uint32_t chars = latin + others;
    const uint32_t counted = static_cast<uint32_t>(tally), invisible = static_cast<uint32_t>(tally >> 32);
    signals.visibleChars = counted - invisible;
    signals.invisibleChars = invisible;
    signals.chars = chars, signals.junk = junk, signals.latin = latin, signals.accented = accented;
    signals.wordLetters = wordLetters, signals.wordVowels = wordVowels;
    uint8_t checks = 0;
    if (chars > 0 && junk >= kJunkShare * chars) checks |= kCheckJunk;
    if (latin >= kAccentedMinLetters && accented >= kAccentedShare * latin) checks |= kCheckAccented;
    if (wordLetters >= kVowelMinLetters && wordVowels < kVowelShareMax * wordLetters) checks |= kCheckVowels;
    if (glyphs >= kUnreliableMinGlyphs && unreliable * 2 > glyphs) checks |= kCheckUnreliable;
    signals.checks = checks;
    signals.broken = checks != 0;

    const float pageArea = page.width * page.height;
    float largest = 0;
    if (pageArea > 0) {
        float covered = 0;
        for (const ImageBox& image : page.images) {
            const float area = Area(image);
            covered += area;
            largest = std::max(largest, area);
        }
        signals.coverage = std::min(1.0f, covered / pageArea);
        largest /= pageArea;
    }
    if (counted > 0 && largest >= kPageMinCoverage) {
        const float bandLow = page.height * kRunningBand, bandHigh = page.height * (1 - kRunningBand);
        const float sideLow = page.width * kRunningBand, sideHigh = page.width * (1 - kRunningBand);
        bool inside = false;
        for (int part = 0; part < 2 && !inside; ++part)
            for (const Glyph *gp = all + (part ? skipTo : 0), *const gend = all + (part ? count : skipFrom);
                 gp != gend && !inside; ++gp) {
                const Glyph& g = *gp;
                if ((g.flags & (kGlyphSpace | kGlyphDropped | kGlyphClipped | kGlyphImage)) || !(g.size >= 1.0f) ||
                    g.textLength == 0 || size_t(g.text) + g.textLength > textSize)
                    continue;
                if (g.dir == 0) {
                    const float cy = 0.5f * (g.vb + g.vt);
                    inside = cy > bandLow && cy < bandHigh;
                } else {
                    const UprightBox box = GlyphPageBox(g);
                    const float cx = 0.5f * (box.x0 + box.x1);
                    inside = cx > sideLow && cx < sideHigh;
                }
            }
        if (!inside) signals.stampChars = counted;
    }
    if (signals.visibleChars + signals.invisibleChars < kPageMinChars) {
        uint32_t shapes = 0;
        for (const Shape& s : page.shapes) {
            const float h = s.y1 - s.y0, w = s.x1 - s.x0;
            if (s.kind == ShapeKind::Other && s.filled && s.curved && h >= kGlyphShapeMin && h <= kGlyphShapeMax &&
                w <= 4 * h)
                shapes++;
        }
        signals.vectorText = shapes >= kVectorTextMinShapes;
    }
}

} // namespace before

bool SameSignals(const PageSignals& a, const PageSignals& b) {
    return a.visibleChars == b.visibleChars && a.invisibleChars == b.invisibleChars && a.stampChars == b.stampChars &&
           std::memcmp(&a.coverage, &b.coverage, sizeof a.coverage) == 0 && a.broken == b.broken &&
           a.vectorText == b.vectorText && a.checks == b.checks && a.chars == b.chars && a.junk == b.junk &&
           a.latin == b.latin && a.accented == b.accented && a.wordLetters == b.wordLetters &&
           a.wordVowels == b.wordVowels;
}

// MeasurePage and its copy above give the same signals for `page`, with `unreliable` of its glyphs
// unmapped.
bool MeasuresAsBefore(const PageData& page, uint64_t unreliable = 0) {
    PageSignals now, then;
    MeasurePage(page, page.glyphs.size(), unreliable, now);
    before::MeasurePage(page, page.glyphs.size(), unreliable, then);
    return SameSignals(now, then);
}

// MeasurePage's one-load test of a glyph of one byte of text gives the signals it gave before.
void TestMeasureFastPath() {
    // A text layer of ASCII words, Latin-1 and other multi-byte letters, junk and spaces, among
    // invisible, space, dropped, clipped and image glyphs.
    PageData page = NewPage(1);
    float x = AddText(page, "Plain words, and caf\xC3\xA9 \xE2\x88\x8F na\xC3\xAFve \x01 tab\tend.", 72, 700, 10);
    x = AddText(page, "hidden layer text", x, 700, 10, kGlyphInvisible);
    x = AddText(page, "dropped", x, 700, 10, kGlyphDropped);
    x = AddText(page, "clipped", x, 700, 10, kGlyphClipped | kGlyphInvisible);
    x = AddText(page, "image", x, 700, 10, kGlyphImage);
    AddText(page, "bold italic", x, 700, 10, kGlyphBold | kGlyphItalic | kGlyphOcr | kGlyphStrike);
    RAYOPDF_CHECK(MeasuresAsBefore(page) && MeasuresAsBefore(page, page.glyphs.size()), 2460);
    // Sizes NaN, infinite, negative and under 1; texts out of range, of no byte, of several glyphs'
    // bytes, or of a stray continuation byte; every flag bit.
    PageData odd = NewPage(1);
    AddText(odd, "abcdefgh\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80 xyz", 72, 700, 10);
    odd.text += "\x80\xBF\xFF";
    const float sizes[] = {NAN, INFINITY, -INFINITY, -1.0f, 0.0f, 0.999f, 1.0f, 1e-30f, 12.0f};
    const uint32_t texts[] = {0, 3, 7, 8, 10, 13, 18, 22, 23, 24, 25, 0xFFFFFFFFu, 0x80000000u};
    const uint16_t lengths[] = {0, 1, 2, 3, 4, 0xFFFF};
    for (uint32_t i = 0; i < 9 * 13 * 6; ++i) {
        Glyph g = odd.glyphs[i % 12];
        g.size = sizes[i % 9];
        g.text = texts[(i / 9) % 13];
        g.textLength = lengths[(i / 117) % 6];
        g.flags = static_cast<uint16_t>(1u << (i % 17)) | static_cast<uint16_t>(i * 0x9E37u & 0x0F08u);
        odd.glyphs.push_back(g);
    }
    RAYOPDF_CHECK(MeasuresAsBefore(odd), 2461);
    // Pseudo-random pages: annotation ranges, valid or not, and scans whose text sits at their
    // edges, upright or turned, or between them.
    uint32_t seed = 2462;
    const auto next = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    const char* const pieces[] = {"a", "E", " ", ".", "\x02", "\xC3\xA0", "\xC3\x97", "\xE2\x80\x83", "\xE2\x88\x8F",
                                  "\xC2", "\x9F", "\xF0\x9F\x98", "Zq", "\t", "\xEF\xBF\xBD"};
    for (int round = 0; round < 400; ++round) {
        PageData p = NewPage(1);
        if (next() % 2) p.images.push_back(ImageBox{});
        if (!p.images.empty()) p.images[0].x1 = 612, p.images[0].y1 = next() % 2 ? 792 : 300;
        const uint32_t n = next() % 200;
        for (uint32_t i = 0; i < n; ++i) {
            Glyph g;
            g.text = static_cast<uint32_t>(p.text.size());
            const char* piece = pieces[next() % 15];
            p.text += piece;
            g.textLength = static_cast<uint16_t>(next() % 8 == 0 ? next() % 4 : std::strlen(piece));
            if (next() % 16 == 0) g.text += next() % 8;
            static const uint16_t kFlags[] = {0, 0, 0, 0, kGlyphInvisible, kGlyphSpace, kGlyphDropped,
                                              kGlyphClipped, kGlyphImage, kGlyphBold, kGlyphSpaceBefore};
            g.flags = kFlags[next() % 11];
            g.size = next() % 32 == 0 ? NAN : float(next() % 20) * 0.5f;
            g.dir = static_cast<uint8_t>(next() % 8 == 0 ? next() % 4 : 0);
            g.u0 = float(next() % 612), g.u1 = g.u0 + 5;
            g.vb = float(next() % 2 ? next() % 60 : next() % 792), g.vt = g.vb + 8, g.v = g.vb + 2;
            p.glyphs.push_back(g);
        }
        if (next() % 3 == 0) p.annotationFirst = next() % (n + 2), p.annotationEnd = next() % (n + 2);
        RAYOPDF_CHECK(MeasuresAsBefore(p, next() % (n + 1)), 2462);
    }
}

} // namespace

int main() {
    TestWordGaps();
    TestDropCap();
    TestHeadingParagraph();
    TestTwoColumns();
    TestLists();
    TestRunningHeaders();
    TestDehyphenation();
    TestHyphenBreaks();
    TestLineEndJoins();
    TestSoftHyphenWordBreak();
    TestCodeBlock();
    TestDuplicateBold();
    TestDuplicateCells();
    TestNonFiniteGlyph();
    TestEmptyPage();
    TestLinkAnnotation();
    TestEscaping();
    TestEmphasisEscapes();
    TestBlanksAndUrlLinks();
    TestSuperscript();
    TestOutlineHeading();
    TestHeadingLevels();
    TestFootnotes();
    TestFootnoteKinds();
    TestAffiliations();
    TestRightToLeft();
    TestPdfTjTj();
    TestPdfTextState();
    TestPdfDroppedSpaces();
    TestPdfStencilRules();
    TestPdfForm();
    TestPdfNestedShortForm();
    TestPdfRotation();
    TestPdfTurnedLabels();
    TestPdfColumnsAndHeading();
    TestPdfActualText();
    TestPdfLinkAndEmptyPage();
    TestPdfMalformed();
    TestPdfTurnedRightToLeft();
    TestPdfOcrLayer();
    TestPdfImages();
    TestSinglePageEdges();
    TestCjkLineJoin();
    TestPdfBoldFontNames();
    TestHeadingCues();
    TestQuoteBarsAndHeadings();
    TestAffiliationNotes();
    TestTitleNotes();
    TestNotesInFlow();
    TestFigureObstacle();
    TestNumberedListing();
    TestSpacingAccents();
    TestPdfSpacingAccents();
    TestStrayAccents();
    TestMathIsNoHeading();
    TestJustifiedLineStaysWhole();
    TestSmallTitle();
    TestRunInHeading();
    TestRunInLabelParagraph();
    TestContentsAndChapterNumbers();
    TestWrappedListingLine();
    TestVerbatimEnumerators();
    TestListMarkerText();
    TestInlineStyles();
    TestGlyphTextRuns();
    TestLineViews();
    TestAlertAndListings();
    TestLinksMathAndNumbering();
    TestQuotesTasksAndFormulas();
    TestShadingMathAndGutters();
    TestTitleBlockAndRtlStop();
    TestMarkers();
    TestMonospaceDocument();
    TestGlyphBox();
    TestPathBox();
    TestFrontMatter();
    TestPdfDates();
    TestPageMarkers();
    TestJsonOutput();
    TestJsonTurnedBox();
    TestMeasureFastPath();
    std::puts("test_layout: all checks passed");
    return 0;
}
