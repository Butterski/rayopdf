// SPDX-License-Identifier: Apache-2.0
// Core tests of the output options (layout/convert.h, layout/markdown_writer.h WriteSettings):
// plain text without inline markup, emphasis delimiters a CommonMark reader takes as such, every
// table as HTML or as a pipe table, page furniture kept, ASCII quotes, small-capitals headings as
// printed, the exact recovery they turn off, chunks for retrieval (WriteChunks), the layout
// inspector (WriteInspect), the JSON output's lines and words and their spans, plain text
// (WriteText), HTML (WriteHtml) and internal links (layout/anchors.h). Exit codes 2000-2049,
// 2650-2699, 2900-2949 and 2950-2999.
#include "check.h"
#include "exact_builder.h"
#include "pdf_builder.h"
#include "test_files.h"

#include "common/file.h"
#include "common/utf8.h"
#include "layout/convert.h"
#include "layout/inspect_writer.h"
#include "layout/page.h"
#include "layout/pipeline.h"
#include "pdf/document.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace RayoPdf;
using namespace RayoPdf::Layout;

namespace {

// Appends `text` to `page` as glyphs of `size` points from (x, y), each half an em wide; a space
// is a space glyph. Returns the x after the text.
float AddText(PageData& page, std::string_view text, float x, float y, float size, uint16_t flags = 0) {
    size_t at = 0;
    uint32_t cp = 0;
    size_t length = 0;
    while (Utf8::Decode(text, at, cp, length)) {
        Glyph g;
        const float w = 0.5f * size;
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

// A link annotation over [x0, x1] x [y0, y1] to `uri`.
void AddLink(PageData& page, float x0, float y0, float x1, float y1, std::string_view uri) {
    LinkArea link;
    link.x0 = x0, link.y0 = y0, link.x1 = x1, link.y1 = y1;
    link.uri = static_cast<uint32_t>(page.text.size());
    link.uriLength = static_cast<uint32_t>(uri.size());
    page.text.append(uri);
    page.links.push_back(link);
}

void HLine(PageData& page, float x0, float x1, float y) {
    page.rulings.push_back(Ruling{x0, y - 0.25f, x1, y + 0.25f, kRulingStroke});
}

void VLine(PageData& page, float x, float y0, float y1) {
    page.rulings.push_back(Ruling{x - 0.25f, y0, x + 0.25f, y1, kRulingStroke});
}

PageData NewPage(int number) {
    PageData page;
    page.number = number;
    page.width = 612;
    page.height = 792;
    return page;
}

// The pages after ConvertPages with `output` (the pages are built again for each run: the
// stages change them).
template <typename Build>
std::string Run(Build build, const OutputSettings& output) {
    std::vector<PageData> pages = build();
    std::string md;
    ConvertReport report;
    std::vector<PageTextQuality> quality(pages.size());
    ConvertPages(pages, quality, {}, false, md, report, nullptr, nullptr, MathMode::Unicode, nullptr, nullptr, &output);
    return md;
}

bool Contains(const std::string& haystack, std::string_view needle) {
    return haystack.find(needle) != std::string::npos;
}

int Count(const std::string& haystack, std::string_view needle) {
    int n = 0;
    for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + needle.size())) ++n;
    return n;
}

void Show(const char* name, const std::string& md) {
    if (std::getenv("RAYOPDF_TEST_VERBOSE")) std::fprintf(stderr, "--- %s\n%s", name, md.c_str());
}

// A paragraph with a bold word, an italic word, a word under a link, an ordinal's raised suffix
// and a footnote reference, and the footnote at the foot of the page.
std::vector<PageData> StyledPage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    float x = AddText(page, "Plain words with ", 72, 700, 10);
    x = AddText(page, "strong", x, 700, 10, kGlyphBold);
    x = AddText(page, " and ", x, 700, 10);
    x = AddText(page, "slanted", x, 700, 10, kGlyphItalic);
    x = AddText(page, " text on the ", x, 700, 10);
    const float link = x;
    x = AddText(page, "website", x, 700, 10);
    AddLink(page, link, 697, x, 709, "https://example.org/");
    x = AddText(page, " of the 1", x, 700, 10);
    x = AddText(page, "st", x, 704, 6);
    x = AddText(page, " edition.", x, 700, 10);
    AddText(page, "1", x, 704, 6);
    x = AddText(page, "1", 72, 104, 5);
    AddText(page, "Smith, Collected Essays, 2020.", x, 100, 8);
    return pages;
}

void TestPlain() {
    const std::string marked = Run(StyledPage, OutputSettings());
    OutputSettings settings;
    settings.plain = true;
    const std::string plain = Run(StyledPage, settings);
    Show("styled", marked);
    Show("plain", plain);
    // The default output has the markup the plain output leaves out.
    RAYOPDF_CHECK(Contains(marked, "**strong**") && Contains(marked, "*slanted*") &&
                      Contains(marked, "[website](https://example.org/)") && Contains(marked, "1<sup>st</sup>") &&
                      Contains(marked, "edition.[^1]") && Contains(marked, "[^1]: Smith"),
                  2005);
    RAYOPDF_CHECK(!Contains(plain, "*") && !Contains(plain, "[") && !Contains(plain, "](") && !Contains(plain, "<sup>") &&
                      !Contains(plain, "[^") &&
                      Contains(plain, "Plain words with strong and slanted text on the website of the 1st edition.1"),
                  2000);
    RAYOPDF_CHECK(Contains(plain, "\n\n1 Smith, Collected Essays, 2020.\n"), 2001);
}

// The `*` and `~` of one line of inline Markdown that a CommonMark reader leaves as text: delimiter
// runs by the flanking rules (0.31 §6.2), paired by its process-emphasis procedure (the rule of
// three included), strike-through as GFM pairs it (runs of two). A backslash escape is text. Byte
// classes: ASCII as CommonMark's, U+00A0 whitespace, any other byte a letter.
int StrayDelimiters(std::string_view s) {
    struct Run {
        char c;
        bool open, close;
        int length, left;
    };
    std::vector<Run> runs;
    // 0 whitespace, 1 punctuation, 2 other.
    const auto kind = [&](size_t at, bool before) {
        if (before ? at == 0 : at >= s.size()) return 0;
        if (before && at >= 2 && s.substr(at - 2, 2) == "\xC2\xA0") return 0;
        if (!before && s.substr(at, 2) == "\xC2\xA0") return 0;
        const unsigned char c = static_cast<unsigned char>(s[before ? at - 1 : at]);
        if (c == ' ' || c == '\n') return 0;
        if (c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return 2;
        return 1;
    };
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '\\' && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) < 0x80 && kind(i + 1, false) == 1) {
            i += 2;
            continue;
        }
        if (s[i] != '*' && s[i] != '~') {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < s.size() && s[j] == s[i]) ++j;
        const int b = kind(i, true), a = kind(j, false);
        const int length = static_cast<int>(j - i);
        runs.push_back(Run{s[i], a != 0 && (a != 1 || b != 2), b != 0 && (b != 1 || a != 2), length, length});
        i = j;
    }
    std::vector<size_t> stack;
    for (size_t r = 0; r < runs.size(); ++r) stack.push_back(r);
    for (size_t pos = 0; pos < stack.size();) {
        Run& closer = runs[stack[pos]];
        if (!closer.close || closer.left == 0) {
            ++pos;
            continue;
        }
        size_t found = SIZE_MAX;
        for (size_t q = pos; q-- > 0;) {
            const Run& opener = runs[stack[q]];
            if (opener.c != closer.c || !opener.open || opener.left == 0) continue;
            if (closer.c == '~') {
                if (opener.length != closer.length || opener.length > 2) continue;
            } else if ((opener.close || closer.open) && (opener.length + closer.length) % 3 == 0 &&
                       !(opener.length % 3 == 0 && closer.length % 3 == 0)) {
                continue;
            }
            found = q;
            break;
        }
        if (found == SIZE_MAX) {
            if (closer.open)
                ++pos;
            else
                stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(pos));
            continue;
        }
        Run& opener = runs[stack[found]];
        const int use = closer.c == '~' ? opener.length : opener.left >= 2 && closer.left >= 2 ? 2 : 1;
        opener.left -= use;
        closer.left -= use;
        stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(found) + 1, stack.begin() + static_cast<std::ptrdiff_t>(pos));
        pos = found + 1;
        if (opener.left == 0) stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(--pos));
        if (closer.left == 0) stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(pos));
    }
    int left = 0;
    for (const Run& run : runs) left += run.left;
    return left;
}

// Styled runs whose delimiters would not flank as the source styles them: a bold volume ending in
// a colon before the page numbers, a bold run opening with a hyphen inside a word, a bold letter
// before an italic run opening with a hyphen, a bold letter and its bold superscript before an
// upright letter, an italic word with a no-break space; italic variables with subscripts between
// upright brackets and commas; and a table cell with the bold volume.
std::vector<PageData> FlankingPage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    struct Piece {
        const char* text;
        uint16_t flags;
        float rise;
    };
    const auto line = [&](float x, float y, std::initializer_list<Piece> pieces) {
        for (const Piece& p : pieces) x = AddText(page, p.text, x, y + p.rise, p.rise != 0 ? 6.0f : 10.0f, p.flags);
    };
    line(72, 740, {{"Structural basis of fusion. Mol. Cell ", 0, 0}, {"3:", kGlyphBold, 0}, {"309-319.", 0, 0}});
    line(72, 700, {{"We prove a perverse t", 0, 0}, {"-exactness", kGlyphBold, 0}, {" result for Hecke operators.", 0, 0}});
    line(72, 660, {{"Let M be an ", 0, 0}, {"R", kGlyphBold, 0}, {"-module", kGlyphItalic, 0}, {" of finite length.", 0, 0}});
    line(72, 620, {{"The area is ", 0, 0}, {"x", kGlyphBold, 0}, {"2", kGlyphBold, 4}, {"y in square units.", 0, 0}});
    line(72, 580, {{"The proof is ", 0, 0}, {"done\xC2\xA0", kGlyphItalic, 0}});
    line(72, 540, {{"Each block has a box (", 0, 0}, {"x", kGlyphItalic, 0}, {"0", 0, -2}, {",", 0, 0}, {"y", kGlyphItalic, 0},
                   {"0", 0, -2}, {",", 0, 0}, {"x", kGlyphItalic, 0}, {"1", 0, -2}, {",", 0, 0}, {"y", kGlyphItalic, 0},
                   {"1", 0, -2}, {") on the page.", 0, 0}});
    const float xs[] = {72, 200, 320};
    const float ys[] = {500, 480, 460};
    for (float y : ys) HLine(page, xs[0], xs[2], y);
    for (float x : xs) VLine(page, x, ys[2], ys[0]);
    line(xs[0] + 6, ys[0] - 14, {{"Journal", 0, 0}});
    line(xs[1] + 6, ys[0] - 14, {{"Pages", 0, 0}});
    line(xs[0] + 6, ys[1] - 14, {{"Mol. Cell", 0, 0}});
    line(xs[1] + 6, ys[1] - 14, {{"3:", kGlyphBold, 0}, {"309", 0, 0}});
    AddText(page, "Closing text after the table.", 72, 420, 10);
    return pages;
}

// Every delimiter the writer opens is left-flanking and every one it closes right-flanking: a
// punctuation mark or space at a style's edge beside text outside it stays out of the style, a
// script in tags too; a CommonMark reader shows no delimiter as text.
void TestFlanking() {
    const std::string md = Run(FlankingPage, OutputSettings());
    Show("flanking", md);
    RAYOPDF_CHECK(Contains(md, "Mol. Cell **3**:309-319.") && Contains(md, "perverse t-**exactness** result") &&
                      Contains(md, "an **R**-*module* of") && Contains(md, "is **x**<sup>2</sup>y in") &&
                      Contains(md, "is *done*"),
                  2035);
    int stray = 0;
    for (size_t at = 0; at < md.size();) {
        const size_t end = std::min(md.find('\n', at), md.size());
        stray += StrayDelimiters(std::string_view(md).substr(at, end - at));
        at = end + 1;
    }
    RAYOPDF_CHECK(stray == 0, 2036);
    RAYOPDF_CHECK(Contains(md, "| Mol. Cell | **3**:309 |"), 2037);
    // Italic letters one by one between brackets and scripts are math, no emphasis.
    RAYOPDF_CHECK(Contains(md, "a box (x₀,y₀,x₁,y₁) on"), 2038);
}

// A ruled table of three rows and two columns, no spans.
std::vector<PageData> TablePage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    AddText(page, "Intro text before the table.", 72, 740, 10);
    const float xs[] = {72, 200, 320};
    const float ys[] = {720, 700, 680, 660};
    for (float y : ys) HLine(page, xs[0], xs[2], y);
    for (float x : xs) VLine(page, x, ys[3], ys[0]);
    const char* const cells[3][2] = {{"Name", "Value"}, {"Alpha", "12"}, {"Beta", "34"}};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 2; ++c) AddText(page, cells[r][c], xs[c] + 6, ys[r] - 14, 10);
    AddText(page, "Closing text after the table.", 72, 630, 10);
    return pages;
}

void TestHtmlTables() {
    const std::string gfm = Run(TablePage, OutputSettings());
    OutputSettings settings;
    settings.tables = TableFormat::Html;
    const std::string html = Run(TablePage, settings);
    Show("table auto", gfm);
    Show("table html", html);
    RAYOPDF_CHECK(Contains(gfm, "| --- |") && !Contains(gfm, "<table>"), 2006);
    RAYOPDF_CHECK(Contains(html, "<table>") && !Contains(html, "| --- |") && Contains(html, "<th> Name </th>") &&
                      Contains(html, "<td> 34 </td>"),
                  2002);
    // One row a line, a space between its tags and around each cell's text.
    RAYOPDF_CHECK(Contains(html, "<table>\n<tr> <th> Name </th> <th> Value </th> </tr>\n<tr> <td> Alpha </td> <td> 12 </td> </tr>\n"
                                 "<tr> <td> Beta </td> <td> 34 </td> </tr>\n</table>"),
                  2019);
}

// A lattice of three columns under a header of two rows: "Method" spans both header rows,
// "Results" the two columns over "Mean" and "Max"; "Group A" spans the first two body rows (by
// default the table is HTML).
std::vector<PageData> RowSpanPage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    for (float y : {720.0f, 680.0f, 640.0f, 620.0f}) HLine(page, 72, 440, y);
    HLine(page, 200, 440, 660);
    HLine(page, 200, 440, 700);
    VLine(page, 72, 620, 720);
    VLine(page, 200, 620, 720);
    VLine(page, 440, 620, 720);
    VLine(page, 320, 620, 700);
    AddText(page, "Method", 76, 696, 10);
    AddText(page, "Results", 204, 706, 10);
    AddText(page, "Mean", 204, 686, 10);
    AddText(page, "Max", 324, 686, 10);
    AddText(page, "Group A", 76, 656, 10);
    AddText(page, "12", 204, 666, 10);
    AddText(page, "56", 204, 646, 10);
    AddText(page, "Gamma", 76, 626, 10);
    AddText(page, "90", 204, 626, 10);
    AddText(page, "34", 324, 666, 10);
    AddText(page, "78", 324, 646, 10);
    AddText(page, "11", 324, 626, 10);
    return pages;
}

// --tables=pipe: every table a pipe table, a spanning cell's text in its first row and column
// only, the header's second row a body row; a table without spans as by default.
void TestPipeTables() {
    const std::string spans = Run(RowSpanPage, OutputSettings());
    OutputSettings settings;
    settings.tables = TableFormat::Pipe;
    const std::string pipe = Run(RowSpanPage, settings);
    Show("row spans auto", spans);
    Show("row spans pipe", pipe);
    RAYOPDF_CHECK(Contains(spans, "<td rowspan=\"2\">Group A</td>"), 2009);
    RAYOPDF_CHECK(Contains(pipe, "|\n| Group A | 12 | 34 |\n|  | 56 | 78 |\n| Gamma | 90 | 11 |"), 2022);
    RAYOPDF_CHECK(Contains(pipe, "| Method | Results |  |\n| --- | --- | --- |\n|  | Mean | Max |\n| Group A |"), 2023);
    RAYOPDF_CHECK(!Contains(pipe, "<t") && Run(TablePage, settings) == Run(TablePage, OutputSettings()), 2024);
}

// A ruled table whose cells hold `%`, `#` and `&`.
std::vector<PageData> LatexCellPage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    const float xs[] = {72, 200, 320};
    const float ys[] = {720, 700, 680, 660};
    for (float y : ys) HLine(page, xs[0], xs[2], y);
    for (float x : xs) VLine(page, x, ys[3], ys[0]);
    const char* const cells[3][2] = {{"Item", "R&D #2"}, {"Alpha", "12%"}, {"Beta", "34"}};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 2; ++c) AddText(page, cells[r][c], xs[c] + 6, ys[r] - 14, 10);
    return pages;
}

// A ruled table whose second column is code, set in a monospace font, holding `%`.
std::vector<PageData> LatexCodeCellPage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    const float xs[] = {72, 200, 320};
    const float ys[] = {720, 700, 680};
    for (float y : ys) HLine(page, xs[0], xs[2], y);
    for (float x : xs) VLine(page, x, ys[2], ys[0]);
    AddText(page, "Test", xs[0] + 6, ys[0] - 14, 10);
    AddText(page, "Code", xs[1] + 6, ys[0] - 14, 10);
    AddText(page, "Odd 5%", xs[0] + 6, ys[1] - 14, 10);
    AddText(page, "x % 2", xs[1] + 6, ys[1] - 14, 10, kGlyphMonospace);
    return pages;
}

// --tables=pipe-latex: the pipe table of --tables=pipe, its cells' `%`, `#` and `&` written as the
// text `\%`, `\#`, `\&` (Markdown `\\%`) for a reader that takes cells through LaTeX; --tables=pipe
// writes them as printed. A code span's text stays as printed: Markdown takes it literally.
void TestPipeLatexTables() {
    OutputSettings settings;
    settings.tables = TableFormat::Pipe;
    const std::string pipe = Run(LatexCellPage, settings);
    settings.tables = TableFormat::PipeLatex;
    const std::string latex = Run(LatexCellPage, settings);
    Show("pipe", pipe);
    Show("pipe-latex", latex);
    RAYOPDF_CHECK(Contains(pipe, "| Item | R&D #2 |\n| --- | --- |\n| Alpha | 12% |"), 2027);
    RAYOPDF_CHECK(Contains(latex, "| Item | R\\\\&D \\\\#2 |\n| --- | --- |\n| Alpha | 12\\\\% |\n| Beta | 34 |"), 2028);
    RAYOPDF_CHECK(Run(TablePage, settings) == Run(TablePage, OutputSettings()), 2029);
    const std::string code = Run(LatexCodeCellPage, settings);
    Show("pipe-latex code", code);
    RAYOPDF_CHECK(Contains(code, "| Odd 5\\\\% | `x % 2` |"), 2034);
}

// Three pages under one running header and over page numbers.
std::vector<PageData> RunningPages() {
    std::vector<PageData> pages;
    for (int p = 1; p <= 3; ++p) {
        pages.push_back(NewPage(p));
        AddText(pages.back(), "ACME Quarterly Report 2026", 72, 760, 9);
        AddText(pages.back(), "Body text of page " + std::to_string(p) + " stays.", 72, 600, 10);
        AddText(pages.back(), std::to_string(p), 300, 40, 9);
    }
    return pages;
}

void TestFurniture() {
    const std::string dropped = Run(RunningPages, OutputSettings());
    OutputSettings settings;
    settings.furniture = Furniture::Keep;
    const std::string kept = Run(RunningPages, settings);
    Show("furniture drop", dropped);
    Show("furniture keep", kept);
    RAYOPDF_CHECK(Count(dropped, "ACME Quarterly Report 2026") == 0 && Count(kept, "ACME Quarterly Report 2026") == 3 &&
                      Contains(kept, "Body text of page 3 stays."),
                  2003);
}

// Three pages under a bold running head in about the body's size, the first opening with a title.
std::vector<PageData> BoldRunningPages() {
    std::vector<PageData> pages;
    for (int p = 1; p <= 3; ++p) {
        pages.push_back(NewPage(p));
        PageData& page = pages.back();
        AddText(page, "Jailed for Doing Business", 72, 760, 10, kGlyphBold);
        float y = 700;
        if (p == 1) {
            AddText(page, "Executive Summary", 72, y, 24);
            y = 650;
        }
        for (int i = 0; i < 4; ++i, y -= 13)
            AddText(page, "Rules of trade weigh on firms in line " + std::to_string(i) + " of page " + std::to_string(p) + ",",
                    72, y, 10.5f);
    }
    return pages;
}

// One page under a head the producer marked as an artifact, larger than the body.
std::vector<PageData> MarkedHeadPage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    AddText(page, "MOHAVE COMMUNITY COLLEGE BIO181", 72, 745, 14, kGlyphArtifact);
    float y = 700;
    for (int i = 1; i <= 6; ++i, y -= 24)
        AddText(page, std::to_string(i) + ". Place the tubes in the rack and spin them for three minutes.", 72, y, 10);
    return pages;
}

// Kept furniture is text, never a heading, and no block with the text under it.
void TestKeptFurnitureText() {
    OutputSettings settings;
    settings.furniture = Furniture::Keep;
    const std::string dropped = Run(MarkedHeadPage, OutputSettings());
    const std::string marked = Run(MarkedHeadPage, settings);
    Show("marked head dropped", dropped);
    Show("marked head kept", marked);
    RAYOPDF_CHECK(!Contains(dropped, "MOHAVE") && !Contains(marked, "# MOHAVE") &&
                      Contains(marked, "MOHAVE COMMUNITY COLLEGE BIO181\n\n1. Place the tubes"),
                  2016);
    const std::string running = Run(BoldRunningPages, settings);
    Show("kept bold running head", running);
    RAYOPDF_CHECK(Count(running, "Jailed for Doing Business") == 3 && !Contains(running, "# Jailed") &&
                      Contains(running, "# Executive Summary"),
                  2015);
}

// Three two-column pages under a running head over the right column and over a page number
// under the left one.
std::vector<PageData> ColumnHeadPages() {
    std::vector<PageData> pages;
    for (int p = 1; p <= 3; ++p) {
        pages.push_back(NewPage(p));
        PageData& page = pages.back();
        AddText(page, "Studies in Rivers", 420, 765, 9);
        for (int i = 0; i < 12; ++i) {
            const std::string n = std::to_string(i);
            AddText(page, "Left column line " + n + " runs on here,", 72, 740 - 13.0f * i, 10);
            AddText(page, "Right column line " + n + " runs on too,", 320, 740 - 13.0f * i, 10);
        }
        AddText(page, std::to_string(16 + p), 72, 40, 9);
    }
    return pages;
}

// Kept furniture is read apart from the text: a head before it, a foot after it.
void TestKeptFurnitureOrder() {
    const std::string dropped = Run(ColumnHeadPages, OutputSettings());
    OutputSettings settings;
    settings.furniture = Furniture::Keep;
    const std::string kept = Run(ColumnHeadPages, settings);
    Show("column head dropped", dropped);
    Show("column head kept", kept);
    const size_t head = kept.find("Studies in Rivers"), left = kept.find("Left column line 0"),
                 right = kept.find("Right column line 11"), number = kept.find("17");
    RAYOPDF_CHECK(!Contains(dropped, "Studies in Rivers") && Count(kept, "Studies in Rivers") == 3 && head < left &&
                      right < number && number != std::string::npos,
                  2017);
}

// Three pages over a running footer, the last with a footnote printed above its footer.
std::vector<PageData> FootnoteFooterPages() {
    std::vector<PageData> pages;
    for (int p = 1; p <= 3; ++p) {
        pages.push_back(NewPage(p));
        PageData& page = pages.back();
        float x = AddText(page, "Body text of page " + std::to_string(p) + " stays.", 72, 600, 10);
        if (p == 3) {
            AddText(page, "1", x, 604, 6);
            x = AddText(page, "1", 72, 104, 5);
            AddText(page, "Smith, Collected Essays, 2020.", x, 100, 8);
        }
        AddText(page, "ACME Quarterly Report 2026", 72, 40, 9);
    }
    return pages;
}

// Kept furniture at a page's foot is read after the page's notes, as printed.
void TestKeptFootUnderNotes() {
    OutputSettings settings;
    settings.furniture = Furniture::Keep;
    const std::string kept = Run(FootnoteFooterPages, settings);
    Show("footer under a note", kept);
    const size_t note = kept.find("[^1]: Smith"), footer = kept.rfind("ACME Quarterly Report 2026");
    RAYOPDF_CHECK(Count(kept, "ACME Quarterly Report 2026") == 3 && note != std::string::npos && note < footer &&
                      Contains(kept, "Body text of page 3 stays.[^1]"),
                  2018);
}

// A paragraph with curly, low and straight quotation marks, an apostrophe and dashes.
std::vector<PageData> QuotesPage() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "He said \xE2\x80\x9C" "fine\xE2\x80\x9D and \xE2\x80\x98" "so\xE2\x80\x99 \xE2\x80\x94 it\xE2\x80\x99s "
            "\xE2\x80\x9E" "gut\xE2\x80\x9C, 1990\xE2\x80\x93" "99, \"plain\".", 72, 700, 10);
    return pages;
}

// --quotes=ascii: typographic quotation marks as ' and ", dashes and straight quotes as printed.
void TestAsciiQuotes() {
    const std::string kept = Run(QuotesPage, OutputSettings());
    OutputSettings settings;
    settings.quotes = Quotes::Ascii;
    const std::string ascii = Run(QuotesPage, settings);
    Show("quotes keep", kept);
    Show("quotes ascii", ascii);
    RAYOPDF_CHECK(Contains(kept, "He said \xE2\x80\x9C" "fine\xE2\x80\x9D and \xE2\x80\x98" "so\xE2\x80\x99"), 2020);
    RAYOPDF_CHECK(Contains(ascii, "He said \"fine\" and 'so' \xE2\x80\x94 it's \"gut\", 1990\xE2\x80\x93" "99, \"plain\"."),
                  2021);
}

// A title set in small capitals made by scaling (a lower-case letter of the source as its capital
// in 16 points, the rest in 20) over a paragraph, and the same words in capitals of one size in
// the paragraph.
std::vector<PageData> SmallCapsPage() {
    std::vector<PageData> pages{NewPage(1)};
    float x = 72;
    for (const char c : std::string_view("Results of the Survey")) {
        const bool lower = c >= 'a' && c <= 'z';
        const char upper = lower ? static_cast<char>(c - 0x20) : c;
        x = AddText(pages[0], std::string_view(&upper, 1), x, 700, lower ? 16 : 20);
    }
    AddText(pages[0], "The SURVEY asked every reader of the journal what they read and why they read it.", 72, 670, 10);
    AddText(pages[0], "Most of them answered within a week, and nearly all of them answered every question.", 72, 658, 10);
    return pages;
}

// --small-caps=keep: a heading in small capitals as printed; by default in the source's case.
// Capitals elsewhere are written as printed either way.
void TestSmallCapsKept() {
    const std::string lower = Run(SmallCapsPage, OutputSettings());
    OutputSettings settings;
    settings.smallCaps = SmallCaps::Keep;
    const std::string kept = Run(SmallCapsPage, settings);
    Show("small capitals lower", lower);
    Show("small capitals kept", kept);
    RAYOPDF_CHECK(Contains(lower, "# Results of the Survey\n") && Contains(lower, "The SURVEY asked"), 2025);
    RAYOPDF_CHECK(Contains(kept, "# RESULTS OF THE SURVEY\n") && Contains(kept, "The SURVEY asked"), 2026);
}

// A RayoMD PDF with its source: the output options need the pages, so the payload is not used.
void TestExactFormat() {
    Test::ProfilePdf spec;
    spec.source = "# Quarterly note\n\nRevenue grew in every region during the third quarter.\n";
    spec.lines = {"Quarterly note", "Revenue grew in every region during the third quarter."};
    const std::string pdf = Test::BuildProfilePdf(spec);
    std::unique_ptr<Document> document;
    RAYOPDF_CHECK(Document::Open(pdf, "", document) == OpenStatus::Ok, 2007);
    ConvertOptions options;
    options.ocr.mode = OcrMode::Off;
    std::string markdown;
    ConvertReport report;
    Convert(*document, options, markdown, report);
    RAYOPDF_CHECK(report.exact == ExactUse::Used, 2008);
    bool format = true;
    for (int variant = 0; variant < 7; ++variant) {
        ConvertOptions changed = options;
        if (variant == 0) changed.plain = true;
        if (variant == 1) changed.tables = TableFormat::Html;
        if (variant == 2) changed.furniture = Furniture::Keep;
        if (variant == 3) changed.quotes = Quotes::Ascii;
        if (variant == 4) changed.tables = TableFormat::Pipe;
        if (variant == 5) changed.smallCaps = SmallCaps::Keep;
        if (variant == 6) changed.tables = TableFormat::PipeLatex;
        Convert(*document, changed, markdown, report);
        format = format && report.exact == ExactUse::Format && Contains(markdown, "Revenue grew");
    }
    RAYOPDF_CHECK(format, 2004);
}

// The values of `key` (a JSON string member) in the lines of `jsonl`, one a line, unescaped
// (\n, \", \\ and \uXXXX below U+0080: what the tests' text needs).
std::vector<std::string> Strings(const std::string& jsonl, std::string_view key) {
    std::vector<std::string> values;
    const std::string marker = "\"" + std::string(key) + "\":\"";
    for (size_t at = jsonl.find(marker); at != std::string::npos; at = jsonl.find(marker, at)) {
        at += marker.size();
        std::string value;
        for (; at < jsonl.size() && jsonl[at] != '"'; ++at) {
            if (jsonl[at] != '\\' || at + 1 >= jsonl.size()) {
                value.push_back(jsonl[at]);
                continue;
            }
            const char e = jsonl[++at];
            if (e == 'n') {
                value.push_back('\n');
            } else if (e == 'u' && at + 4 < jsonl.size()) {
                value.push_back(static_cast<char>(std::strtol(jsonl.substr(at + 1, 4).c_str(), nullptr, 16)));
                at += 4;
            } else {
                value.push_back(e);
            }
        }
        values.push_back(value);
    }
    return values;
}

// The text inside the brackets of `"key":[...]` on each line of `jsonl` (arrays of numbers or
// strings without brackets).
std::vector<std::string> Arrays(const std::string& jsonl, std::string_view key) {
    std::vector<std::string> values;
    const std::string marker = "\"" + std::string(key) + "\":[";
    for (size_t at = jsonl.find(marker); at != std::string::npos; at = jsonl.find(marker, at)) {
        at += marker.size();
        const size_t end = jsonl.find(']', at);
        values.push_back(jsonl.substr(at, end - at));
    }
    return values;
}

// The values of `"key":N` (an integer member) in the lines of `jsonl`, in order.
std::vector<size_t> Numbers(const std::string& jsonl, std::string_view key) {
    std::vector<size_t> values;
    const std::string marker = "\"" + std::string(key) + "\":";
    for (size_t at = jsonl.find(marker); at != std::string::npos; at = jsonl.find(marker, at)) {
        at += marker.size();
        values.push_back(static_cast<size_t>(std::strtoul(jsonl.c_str() + at, nullptr, 10)));
    }
    return values;
}

OutputSettings ChunkSettings(uint32_t chars) {
    OutputSettings settings;
    settings.format = OutputFormat::Chunks;
    settings.chunkChars = chars;
    return settings;
}

// A title, a paragraph, a section of two paragraphs and a section of one.
std::vector<PageData> SectionsPage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    AddText(page, "Annual Review", 72, 740, 24);
    AddText(page, "The year brought steady growth across every region.", 72, 700, 10);
    AddText(page, "Results", 72, 660, 16);
    AddText(page, "Sales rose by a tenth in the first half.", 72, 630, 10);
    AddText(page, "Costs fell slightly over the same period.", 72, 600, 10);
    AddText(page, "Outlook", 72, 560, 16);
    AddText(page, "The next year should bring more of the same.", 72, 530, 10);
    return pages;
}

// One paragraph of about 1,000 bytes: sentences of about 50 bytes on lines of at most 90.
std::string LongParagraph() {
    std::string text;
    for (int i = 1; text.size() < 1000; ++i) {
        if (!text.empty()) text.push_back(' ');
        text += "Clause " + std::to_string(i) + " describes the quiet river near the old mill.";
    }
    return text;
}

std::vector<PageData> LongParagraphPage() {
    std::vector<PageData> pages{NewPage(1)};
    const std::string text = LongParagraph();
    float y = 740;
    for (size_t at = 0; at < text.size(); y -= 12) {
        size_t end = std::min(text.size(), at + 90);
        if (end < text.size()) end = text.rfind(' ', end);
        AddText(pages[0], std::string_view(text).substr(at, end - at), 72, y, 10);
        at = end + 1;
    }
    return pages;
}

// A ruled table of a header row and 40 rows, two columns.
std::vector<PageData> LongTablePage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    const float xs[] = {72, 200, 320};
    const int rows = 41;
    for (int r = 0; r <= rows; ++r) HLine(page, xs[0], xs[2], 760 - 16.0f * r);
    for (float x : xs) VLine(page, x, 760 - 16.0f * rows, 760);
    for (int r = 0; r < rows; ++r) {
        const float y = 760 - 16.0f * r - 12;
        AddText(page, r == 0 ? std::string("Item") : "Item " + std::to_string(r), xs[0] + 6, y, 10);
        AddText(page, r == 0 ? std::string("Amount") : std::to_string(100 + r), xs[1] + 6, y, 10);
    }
    return pages;
}

void TestChunks() {
    const std::string sections = Run(SectionsPage, ChunkSettings(kDefaultChunkChars));
    Show("chunks", sections);
    const std::vector<std::string> paths = Arrays(sections, "heading_path");
    const std::vector<std::string> texts = Strings(sections, "markdown");
    RAYOPDF_CHECK(Count(sections, "\n") == 3 && paths.size() == 3 && texts.size() == 3 &&
                      paths[0] == "\"Annual Review\"" && paths[1] == "\"Annual Review\",\"Results\"" &&
                      paths[2] == "\"Annual Review\",\"Outlook\"" && texts[1].compare(0, 11, "## Results\n") == 0 &&
                      texts[2].compare(0, 11, "## Outlook\n") == 0,
                  2010);
    RAYOPDF_CHECK(texts.size() == 3 && texts[1] == "## Results\n\nSales rose by a tenth in the first half.\n\n"
                                                   "Costs fell slightly over the same period.",
                  2011);

    const std::string paragraph = Run(LongParagraphPage, ChunkSettings(300));
    Show("chunks of a paragraph", paragraph);
    const std::vector<std::string> pieces = Strings(paragraph, "markdown");
    bool split = pieces.size() >= 4;
    std::string joined;
    for (size_t p = 0; p < pieces.size(); ++p) {
        split = split && pieces[p].size() <= 300 && pieces[p].back() == '.';
        joined += (p > 0 ? " " : "") + pieces[p];
    }
    RAYOPDF_CHECK(split && joined == LongParagraph() && Arrays(paragraph, "blocks") ==
                                                            std::vector<std::string>(pieces.size(), "0"),
                  2012);

    const std::string table = Run(LongTablePage, ChunkSettings(300));
    Show("chunks of a table", table);
    const std::vector<std::string> parts = Strings(table, "markdown");
    bool repeated = parts.size() >= 3;
    int rows = 0;
    for (const std::string& part : parts) {
        repeated = repeated && part.compare(0, 34, "| Item | Amount |\n| --- | --- |\n| ") == 0;
        rows += Count(part, "\n| Item ");
    }
    RAYOPDF_CHECK(repeated && rows == 40 && Count(table, "| 140 |") == 1, 2013);

    // Unsplit blocks: the chunks' Markdown joined is the Markdown output, block by block in order;
    // with overlap too, once each chunk's first "overlap" bytes are left out.
    bool whole = true;
    for (auto build : {SectionsPage, LongTablePage}) {
        const std::string markdown = Run(build, OutputSettings());
        for (const uint32_t overlap : {0u, 40u}) {
            OutputSettings settings = ChunkSettings(kDefaultChunkChars);
            settings.chunkOverlap = overlap;
            const std::string chunks = Run(build, settings);
            const std::vector<std::string> parts = Strings(chunks, "markdown");
            const std::vector<size_t> skips = Numbers(chunks, "overlap");
            std::string text, order, expected;
            for (size_t p = 0; p < parts.size() && (overlap == 0 || p < skips.size()); ++p)
                text += (p == 0 ? "" : "\n\n") + parts[p].substr(overlap == 0 ? 0 : skips[p]);
            for (const std::string& list : Arrays(chunks, "blocks")) order += (order.empty() ? "" : ",") + list;
            for (int b = 0, n = Count(markdown, "\n\n") + 1; b < n; ++b) expected += (b > 0 ? "," : "") + std::to_string(b);
            whole = whole && text + "\n" == markdown && order == expected &&
                    skips.size() == (overlap == 0 ? 0 : parts.size());
        }
    }
    RAYOPDF_CHECK(whole, 2014);
}

// --chunk-overlap: each chunk begins with the end of the one before, from a word start, and what
// stood between them; without its first "overlap" bytes it is the chunk written without overlap.
// A later piece of a table takes none. --chunk-by=page: a chunk ends at every page.
void TestChunkOverlapAndPages() {
    OutputSettings settings = ChunkSettings(kDefaultChunkChars);
    const std::vector<std::string> plain = Strings(Run(SectionsPage, settings), "markdown");
    settings.chunkOverlap = 30;
    const std::string sections = Run(SectionsPage, settings);
    Show("chunks with overlap", sections);
    const std::vector<std::string> texts = Strings(sections, "markdown");
    const std::vector<size_t> skips = Numbers(sections, "overlap");
    RAYOPDF_CHECK(texts.size() == 3 && plain.size() == 3 && skips.size() == 3 && skips[0] == 0 && skips[1] == 29 &&
                      texts[1].compare(0, 29, "growth across every region.\n\n") == 0 && texts[1].substr(29) == plain[1] &&
                      skips[2] > 2 && skips[2] <= 32 && texts[2].substr(skips[2]) == plain[2] &&
                      plain[1].size() >= skips[2] - 2 &&
                      plain[1].compare(plain[1].size() - (skips[2] - 2), skips[2] - 2, texts[2], 0, skips[2] - 2) == 0,
                  2680);
    // A paragraph cut at sentence ends: the space the cut left out joins the overlap to the piece.
    OutputSettings cut = ChunkSettings(300);
    const std::vector<std::string> pieces = Strings(Run(LongParagraphPage, cut), "markdown");
    cut.chunkOverlap = 60;
    const std::string overlapped = Run(LongParagraphPage, cut);
    const std::vector<std::string> joined = Strings(overlapped, "markdown");
    const std::vector<size_t> lead = Numbers(overlapped, "overlap");
    bool rejoined = pieces.size() >= 4 && joined.size() == pieces.size() && lead.size() == pieces.size() && lead[0] == 0;
    for (size_t p = 1; rejoined && p < pieces.size(); ++p) {
        const size_t k = lead[p];
        rejoined = k >= 2 && k <= 61 && joined[p].substr(k) == pieces[p] && joined[p][k - 1] == ' ' &&
                   pieces[p - 1].compare(pieces[p - 1].size() - (k - 1), k - 1, joined[p], 0, k - 1) == 0;
    }
    RAYOPDF_CHECK(rejoined, 2681);
    OutputSettings rows = ChunkSettings(300);
    rows.chunkOverlap = 60;
    const std::vector<size_t> table = Numbers(Run(LongTablePage, rows), "overlap");
    RAYOPDF_CHECK(table.size() >= 3 &&
                      std::count(table.begin(), table.end(), size_t(0)) == static_cast<std::ptrdiff_t>(table.size()),
                  2682);
    OutputSettings pages = ChunkSettings(kDefaultChunkChars);
    const std::string one = Run(RunningPages, pages);
    pages.chunkBy = ChunkBy::Page;
    const std::string each = Run(RunningPages, pages);
    Show("page chunks", each);
    RAYOPDF_CHECK(Arrays(one, "pages") == std::vector<std::string>({"1,3"}) &&
                      Arrays(each, "pages") == std::vector<std::string>({"1,1", "2,2", "3,3"}) && !Contains(each, "\"overlap\""),
                  2683);
}

// A title and a paragraph.
std::vector<PageData> HeadingPage() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Annual Review", 72, 740, 24);
    AddText(pages[0], "The year brought steady growth across every region.", 72, 700, 10);
    return pages;
}

void TestInspect() {
    OutputSettings settings;
    settings.format = OutputFormat::Inspect;
    const std::string heading = Run(HeadingPage, settings);
    Show("inspect", heading);
    RAYOPDF_CHECK(Count(heading, "<rect class=\"t-heading\"") == 1 && Count(heading, "<rect class=\"t-paragraph\"") == 1 &&
                      Contains(heading, "<title>#1 heading 1&#10;# Annual Review</title>") &&
                      Contains(heading, "<title>#2 paragraph&#10;The year brought") &&
                      Contains(heading, "\">1</text>") && Contains(heading, "\">2</text>") &&
                      Count(heading, "<polyline class=\"order\"") == 1 && Contains(heading, "<section id=\"page-1\">") &&
                      Contains(heading, ">Annual Review</text>"),
                  2030);
    // The running header: drawn on each of the three pages, struck through as removed.
    const std::string running = Run(RunningPages, settings);
    int removed = 0;
    for (size_t at = running.find(">ACME Quarterly Report 2026</text>"); at != std::string::npos;
         at = running.find(">ACME Quarterly Report 2026</text>", at + 1)) {
        const size_t open = running.rfind("<text", at);
        removed += running.compare(open, 21, "<text class=\"removed\"") == 0 ? 1 : 0;
    }
    RAYOPDF_CHECK(removed == 3 && Contains(running, ">Body text of page 2 stays.</text>"), 2031);
    const std::string table = Run(TablePage, settings);
    Show("inspect table", table);
    RAYOPDF_CHECK(Count(table, "<rect class=\"cell\"") == 6 && Count(table, "<rect class=\"t-table\"") == 1, 2032);
    RAYOPDF_CHECK(!Contains(heading, "<script") && !Contains(running, "<script") && !Contains(table, "<script") &&
                      heading.compare(0, 15, "<!DOCTYPE html>") == 0 && Contains(heading, "<style>"),
                  2033);

    // The rail: one link and one thumbnail of the page's drawing a page; one page drawing a page.
    RAYOPDF_CHECK(Count(running, "<a href=\"#page-") == 3 && Count(running, "<use href=\"#pg-") == 3 &&
                      Contains(running, "<use href=\"#pg-2\"/>") && Contains(running, "<g id=\"pg-2\"") &&
                      Count(running, "<svg class=\"page\"") == 3 && Count(heading, "<svg class=\"page\"") == 1,
                  3170);
    bool toggles = true;
    for (const char* toggle : {"heading", "paragraph", "list_item", "code", "table", "image", "footnote", "comment",
                               "text", "order", "cells", "removed", "md"})
        toggles = toggles && Contains(heading, std::string("<input type=\"checkbox\" class=\"v\" id=\"v-") + toggle +
                                                   "\" checked>") &&
                  Contains(heading, std::string("<label for=\"v-") + toggle + "\"");
    RAYOPDF_CHECK(toggles, 3171);
    // Box and pane entry link each other.
    RAYOPDF_CHECK(Contains(heading, "<a href=\"#b-1-1\"><rect class=\"t-heading\" id=\"r-1-1\"") &&
                      Contains(heading, "<a href=\"#b-2-1\"><rect class=\"t-paragraph\" id=\"r-2-1\"") &&
                      Contains(heading, "<div class=\"blk t-heading\" id=\"b-1-1\"><a class=\"num\" href=\"#r-1-1\">1</a>"
                                        "<span>heading 1</span><pre># Annual Review</pre></div>") &&
                      Contains(heading, "id=\"b-2-1\"><a class=\"num\" href=\"#r-2-1\">2</a>") &&
                      Contains(heading, "<text class=\"num t-heading\""),
                  3172);
    // The legend counts the blocks of each type; the header counts pages and blocks.
    RAYOPDF_CHECK(Contains(heading, "class=\"t-heading\">heading <b>1</b></label>") &&
                      Contains(heading, "class=\"t-paragraph\">paragraph <b>1</b></label>") &&
                      Contains(heading, "class=\"t-table\">table <b>0</b></label>") &&
                      Contains(heading, "1 page \xC2\xB7 2 blocks in reading order") &&
                      Contains(heading, "<small>612 \xC3\x97 792 pt \xC2\xB7 2 blocks</small>"),
                  3173);
    // A block's pane entry on each page; the table's one.
    RAYOPDF_CHECK(Count(table, "<div class=\"blk t-table\"") == 1 && Count(running, "<aside class=\"md\">") == 3,
                  3174);

    // The pane budget: with room for two blocks' Markdown the panes stop at the third.
    std::vector<PageData> pages{NewPage(1)};
    BlockList list;
    const std::string markdown = "<!-- one -->\n<!-- two -->\n<!-- three -->\n";
    std::vector<WrittenBlock> written;
    size_t at = 0;
    for (uint32_t b = 0; b < 3; ++b) {
        Block block;
        block.kind = BlockKind::Comment;
        block.number = 1;
        list.blocks.push_back(block);
        WrittenBlock entry;
        entry.block = b;
        entry.begin = at;
        at = markdown.find('\n', at) + 1;
        entry.end = at;
        written.push_back(entry);
    }
    std::string small, full;
    WriteInspect(pages, list, markdown, written, small, 30);
    WriteInspect(pages, list, markdown, written, full);
    Show("inspect budget", small);
    RAYOPDF_CHECK(Contains(small, "id=\"b-2-1\"") && !Contains(small, "id=\"b-3-1\"") &&
                      Count(small, "The Markdown panes stop here") == 1 && Contains(full, "id=\"b-3-1\"") &&
                      !Contains(full, "The Markdown panes stop here") && Contains(full, "<a class=\"num\">3</a>"),
                  3175);
    // A long block's pane text stops after 600 bytes with an ellipsis; markup is escaped.
    const std::string longText = "<b>" + std::string(700, 'x') + "\n";
    WrittenBlock one;
    one.block = 0;
    one.end = longText.size();
    std::string cut;
    WriteInspect(pages, list, longText, {one}, cut);
    RAYOPDF_CHECK(Contains(cut, "<pre>&lt;b&gt;" + std::string(597, 'x') + "\xE2\x80\xA6</pre>"), 3176);
}

// Two bullet items.
std::vector<PageData> BulletPage() {
    std::vector<PageData> pages{NewPage(1)};
    float x = AddText(pages[0], "\xE2\x80\xA2", 72, 700, 10);
    AddText(pages[0], "first item", x + 8, 700, 10);
    x = AddText(pages[0], "\xE2\x80\xA2", 72, 686, 10);
    AddText(pages[0], "second item", x + 8, 686, 10);
    return pages;
}

OutputSettings JsonSettings(JsonDetail detail) {
    OutputSettings settings;
    settings.format = OutputFormat::Json;
    settings.jsonDetail = detail;
    return settings;
}

void TestJsonDetail() {
    // Blocks (the default): no lines; each detail keeps the blocks' Markdown.
    const std::string blocks = Run(HeadingPage, JsonSettings(JsonDetail::Blocks));
    const std::string lines = Run(HeadingPage, JsonSettings(JsonDetail::Lines));
    const std::string words = Run(HeadingPage, JsonSettings(JsonDetail::Words));
    Show("json lines", lines);
    Show("json words", words);
    RAYOPDF_CHECK(!Contains(blocks, "\"lines\"") && Count(lines, "\"lines\":[") == 2 && !Contains(lines, "\"words\"") &&
                      Count(words, "\"words\":[") == 2 && Strings(blocks, "markdown") == Strings(lines, "markdown") &&
                      Strings(blocks, "markdown") == Strings(words, "markdown"),
                  2650);
    // A line's page, box (the heading at 24 points from x 72 on baseline 740), text and span in the
    // block's Markdown (after "# "), before the block's Markdown.
    const std::vector<std::string> lineTexts{"Annual Review", "The year brought steady growth across every region."};
    RAYOPDF_CHECK(Contains(lines, "\"lines\":[{\"page\":1,\"box\":[72.00,735.20,228.00,759.20],"
                                  "\"text\":\"Annual Review\",\"span\":[2,15]}],\"markdown\":\"# Annual Review\"") &&
                      Strings(lines, "text") == lineTexts,
                  2651);
    // Words: split at the word breaks, each with its box.
    const std::vector<std::string> texts = Strings(words, "text");
    RAYOPDF_CHECK(texts.size() == 12 && texts[0] == "Annual Review" && texts[1] == "Annual" && texts[2] == "Review" &&
                      texts[4] == "The" && texts[11] == "region." &&
                      Contains(words, "\"words\":[{\"box\":[72.00,735.20,144.00,759.20],\"text\":\"Annual\",\"span\":[2,8]},"
                                      "{\"box\":[156.00,735.20,228.00,759.20],\"text\":\"Review\",\"span\":[9,15]}]"),
                  2652);
    // A table's lines are its cells' lines, cell by cell.
    const std::vector<std::string> table = Strings(Run(TablePage, JsonSettings(JsonDetail::Lines)), "text");
    const std::vector<std::string> cells{"Name", "Value", "Alpha", "12", "Beta", "34"};
    RAYOPDF_CHECK(table.size() == 14 && std::vector<std::string>(table.begin() + 7, table.begin() + 13) == cells, 2653);
    // A list item's line without its marker.
    const std::vector<std::string> items{"first item", "second item"};
    RAYOPDF_CHECK(Strings(Run(BulletPage, JsonSettings(JsonDetail::Lines)), "text") == items, 2654);
}

// A PDF of `count` pages (at most 6), each with a sentence of its own in the middle of the page
// (page 1: "Alpha is the first page."): the catalog is object 1, the page tree 2, page N object
// N + 2; `extra` bodies follow as objects 2 * count + 3 on. `catalog` adds entries to the catalog,
// `trailer` to the trailer, `firstPage` to page 1's dictionary.
std::string PagesPdf(int count, const std::string& catalog, const std::vector<std::string>& extra = {},
                     const std::string& trailer = "", const std::string& firstPage = "") {
    static const char* const kWords[] = {"Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot"};
    static const char* const kOrdinals[] = {"first", "second", "third", "fourth", "fifth", "sixth"};
    Test::PdfBuilder b;
    const int root = b.Reserve();
    const int tree = b.Reserve();
    std::string kids;
    for (int n = 1; n <= count; ++n) kids += std::to_string(b.Reserve()) + " 0 R ";
    for (int n = 1; n <= count; ++n) {
        const int content = b.AddFlateStream("", std::string("BT /F1 12 Tf 72 ") + std::to_string(500 - 40 * n) + " Td (" +
                                                     kWords[n - 1] + " is the " + kOrdinals[n - 1] + " page.) Tj ET");
        b.Set(n + 2, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 << /Type /Font "
                     "/Subtype /Type1 /BaseFont /Helvetica >> >> >> " + (n == 1 ? firstPage + " " : std::string()) +
                     "/Contents " + std::to_string(content) + " 0 R >>");
    }
    for (const std::string& body : extra) b.Add(body);
    b.Set(root, "<< /Type /Catalog /Pages 2 0 R " + catalog + " >>");
    b.Set(tree, "<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(count) + " >>");
    return b.Build(root, trailer);
}

std::string ConvertPdf(const std::string& pdf, const ConvertOptions& options) {
    std::unique_ptr<Document> document;
    RAYOPDF_CHECK(Document::Open(pdf, "", document) == OpenStatus::Ok, 2659);
    std::string out;
    ConvertReport report;
    Convert(*document, options, out, report);
    return out;
}

// The outline with each item's page: an explicit destination, a GoTo action to a string in the
// /Names /Dests name tree (two kids with /Limits; one value a dictionary with /D), a name in the
// catalog's /Dests, and a destination that leads nowhere.
void TestOutlineTargets() {
    // Pages 3, 4, 5; outline items 9-12, the outline root 13, the name tree 14-16.
    const std::vector<std::string> extra = {
        "<< /Title (Intro) /Parent 13 0 R /Next 10 0 R /Dest [3 0 R /Fit] >>",
        "<< /Title (Methods) /Parent 13 0 R /Prev 9 0 R /Next 12 0 R /First 11 0 R /Last 11 0 R /Count 1 "
        "/A << /S /GoTo /D (sec2) >> >>",
        "<< /Title (Results) /Parent 10 0 R /Dest /results >>",
        "<< /Title (Nowhere) /Parent 13 0 R /Prev 10 0 R /Dest (missing) >>",
        "<< /Type /Outlines /First 9 0 R /Last 12 0 R /Count 4 >>",
        "<< /Kids [15 0 R 16 0 R] >>",
        "<< /Limits [(intro) (intro)] /Names [(intro) [3 0 R /Fit]] >>",
        "<< /Limits [(sec2) (sec3)] /Names [(sec2) << /D [4 0 R /XYZ 0 792 0] >> (sec3) [5 0 R /Fit]] >>",
    };
    const std::string pdf =
        PagesPdf(3, "/Outlines 13 0 R /Names << /Dests 14 0 R >> /Dests << /results [5 0 R /FitH 700] >>", extra);
    ConvertOptions options;
    options.ocr.mode = OcrMode::Off;
    options.format = OutputFormat::Json;
    const std::string json = ConvertPdf(pdf, options);
    Show("outline", json);
    RAYOPDF_CHECK(Contains(json, "}],\"outline\":[{\"level\":1,\"title\":\"Intro\",\"page\":1},"
                                 "{\"level\":1,\"title\":\"Methods\",\"page\":2},"
                                 "{\"level\":2,\"title\":\"Results\",\"page\":3},"
                                 "{\"level\":1,\"title\":\"Nowhere\",\"page\":null}],\"blocks\":["),
                  2656);
    // A document without an outline has no "outline" key.
    RAYOPDF_CHECK(!Contains(ConvertPdf(PagesPdf(1, ""), options), "\"outline\""), 2657);
}

// Page labels in every style (Roman, decimal with a prefix and a start, a prefix alone, letters,
// numbers past the Roman and letter limits in decimal) and the catalog's /Lang, in the JSON and
// in the front matter.
void TestLabelsAndLanguage() {
    ConvertOptions options;
    options.ocr.mode = OcrMode::Off;
    options.format = OutputFormat::Json;
    const std::string pdf =
        PagesPdf(6, "/Lang (en-GB) /PageLabels << /Nums [0 << /S /r >> 2 << /S /D /P (A-) /St 7 >> 4 << /P (Index) >> "
                    "5 << /S /A /St 27 >>] >>");
    const std::string json = ConvertPdf(pdf, options);
    Show("labels", json);
    RAYOPDF_CHECK(Strings(json, "label") == std::vector<std::string>({"i", "ii", "A-7", "A-8", "Index", "AA"}), 2660);
    RAYOPDF_CHECK(Contains(json, ",\"metadata\":{\"language\":\"en-GB\"},") &&
                      Contains(json, "{\"page\":1,\"width\":612.00,\"height\":792.00,\"label\":\"i\"}"),
                  2661);
    const std::string large =
        ConvertPdf(PagesPdf(3, "/PageLabels << /Nums [0 << /S /R /St 1994 >> 1 << /S /a /St 100000 >> "
                               "2 << /S /R /St 99999999 >>] >>"),
                   options);
    RAYOPDF_CHECK(Strings(large, "label") == std::vector<std::string>({"MCMXCIV", "100000", "99999999"}), 2662);
    // No /PageLabels: no "label"; the front matter has the language.
    RAYOPDF_CHECK(!Contains(ConvertPdf(PagesPdf(1, "/Lang (de)"), options), "\"label\""), 2663);
    options.format = OutputFormat::Markdown;
    options.frontMatter = true;
    RAYOPDF_CHECK(ConvertPdf(PagesPdf(1, "/Lang (de)"), options) ==
                      "---\nlanguage: \"de\"\npages: 1\n---\n\nAlpha is the first page.\n",
                  2664);
}

// The JSON output's page links: a URI link (its URI percent-encoded as the Markdown's), GoTo links
// to an explicit destination, a name in the catalog's /Dests and nothing, in /Annots order; a
// Launch link and a link without a rectangle left out; none with --annotations=none; a target
// outside --pages still resolved; the Markdown as without the GoTo links.
void TestJsonLinks() {
    const std::string goTo = "/Annots [<< /Subtype /Link /Rect [72 600 100 610] /Dest [5 0 R /Fit] >> "
                             "<< /Subtype /Link /Rect [72 580 100 590] /A << /S /GoTo /D /results >> >> "
                             "<< /Subtype /Link /Rect [72 560 100 570] /Dest (missing) >> "
                             "<< /Subtype /Link /Rect [72 540 100 550] /A << /S /Launch /F (x.pdf) >> >> "
                             "<< /Subtype /Link /Dest [4 0 R /Fit] >>";
    const std::string uri = "<< /Subtype /Link /Rect [200 720 72 700] /A << /S /URI /URI (https://example.org/a b) >> >>";
    const std::string catalog = "/Dests << /results [4 0 R /FitH 700] >>";
    const std::string pdf = PagesPdf(3, catalog, {}, "", goTo + " " + uri + "]");
    ConvertOptions options;
    options.ocr.mode = OcrMode::Off;
    options.format = OutputFormat::Json;
    const std::string json = ConvertPdf(pdf, options);
    Show("links", json);
    RAYOPDF_CHECK(Contains(json, "\"pages\":[{\"page\":1,\"width\":612.00,\"height\":792.00,\"links\":["
                                 "{\"box\":[72.00,600.00,100.00,610.00],\"page\":3},"
                                 "{\"box\":[72.00,580.00,100.00,590.00],\"page\":2},"
                                 "{\"box\":[72.00,560.00,100.00,570.00],\"page\":null},"
                                 "{\"box\":[72.00,700.00,200.00,720.00],\"uri\":\"https://example.org/a%20b\"}]},"
                                 "{\"page\":2,\"width\":612.00,\"height\":792.00},"),
                  2684);
    options.firstPage = options.lastPage = 1;
    RAYOPDF_CHECK(Contains(ConvertPdf(pdf, options), "{\"box\":[72.00,600.00,100.00,610.00],\"page\":3}"), 2685);
    options.firstPage = options.lastPage = 0;
    options.annotations = AnnotationMode::None;
    RAYOPDF_CHECK(!Contains(ConvertPdf(pdf, options), "\"links\""), 2686);
    options.annotations = AnnotationMode::All;
    options.format = OutputFormat::Markdown;
    RAYOPDF_CHECK(ConvertPdf(PagesPdf(3, catalog, {}, "", goTo + "]"), options) ==
                      ConvertPdf(PagesPdf(3, catalog), options),
                  2687);
}

// A figure's caption and a sentence that names a table.
std::vector<PageData> CaptionPage() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "The measured values rose steadily over the whole year.", 72, 700, 10);
    AddText(pages[0], "Figure 1: Values by month.", 72, 660, 10);
    AddText(pages[0], "Table 2 shows the same values by region.", 72, 620, 10);
    return pages;
}

// The JSON output's roles: a caption (not the sentence naming a table), kept furniture's running
// header and page number, none by default.
void TestRoles() {
    OutputSettings settings = JsonSettings(JsonDetail::Blocks);
    const std::string captions = Run(CaptionPage, settings);
    Show("roles", captions);
    RAYOPDF_CHECK(Count(captions, "\"role\":") == 1 &&
                      Contains(captions, "\"role\":\"caption\",\"markdown\":\"Figure 1: Values by month.\""),
                  2665);
    RAYOPDF_CHECK(!Contains(Run(RunningPages, settings), "\"role\""), 2666);
    settings.furniture = Furniture::Keep;
    const std::string kept = Run(RunningPages, settings);
    Show("roles kept", kept);
    RAYOPDF_CHECK(Count(kept, "\"role\":\"page_header\",\"markdown\":\"ACME Quarterly Report 2026\"") == 3 &&
                      Count(kept, "\"role\":\"page_number\"") == 3 && !Contains(kept, "\"role\":\"page_footer\""),
                  2667);
}

OutputSettings TextSettings() {
    OutputSettings settings;
    settings.format = OutputFormat::Text;
    return settings;
}

// A paragraph with the characters Markdown escapes, and a paragraph on a page after a page
// without text, and a page without text at the end.
std::vector<PageData> RawTextPages() {
    std::vector<PageData> pages{NewPage(1), NewPage(2), NewPage(3), NewPage(4)};
    AddText(pages[0], "Costs * 3 rose by 5_000 <now> & [a](b) at `noon`.", 72, 700, 10);
    AddText(pages[2], "Charlie is the third page.", 72, 700, 10);
    return pages;
}

// --format=text: no markup, footnotes "[n] text" at the end, tables a row a line with tab-separated
// cells, list markers kept, no escapes, pages separated by form feeds.
void TestText() {
    const std::string styled = Run(StyledPage, TextSettings());
    Show("text", styled);
    RAYOPDF_CHECK(styled == "Plain words with strong and slanted text on the website of the 1st edition.[1]\n\n"
                            "[1] Smith, Collected Essays, 2020.\n",
                  2668);
    const std::string table = Run(TablePage, TextSettings());
    Show("text table", table);
    RAYOPDF_CHECK(table == "Intro text before the table.\n\nName\tValue\nAlpha\t12\nBeta\t34\n\nClosing text after the table.\n",
                  2669);
    RAYOPDF_CHECK(Run(BulletPage, TextSettings()) == "- first item\n- second item\n" &&
                      Run(HeadingPage, TextSettings()) == "Annual Review\n\nThe year brought steady growth across every region.\n",
                  2670);
    RAYOPDF_CHECK(Run(RunningPages, TextSettings()) ==
                      "Body text of page 1 stays.\n\fBody text of page 2 stays.\n\fBody text of page 3 stays.\n",
                  2671);
    const std::string raw = Run(RawTextPages, TextSettings());
    Show("text raw", raw);
    RAYOPDF_CHECK(raw == "Costs * 3 rose by 5_000 <now> & [a](b) at `noon`.\n\f\fCharlie is the third page.\n\f", 2672);
}

OutputSettings HtmlSettings() {
    OutputSettings settings;
    settings.format = OutputFormat::Html;
    return settings;
}

// A word under a link to a script.
std::vector<PageData> ScriptLinkPage() {
    std::vector<PageData> pages{NewPage(1)};
    const float x = AddText(pages[0], "Please ", 72, 700, 10);
    const float end = AddText(pages[0], "click", x, 700, 10);
    AddText(pages[0], " here.", end, 700, 10);
    AddLink(pages[0], x, 697, end, 709, "javascript:alert(1)");
    return pages;
}

// --format=html: one HTML5 document, the Markdown's words with tags, HTML tables as --tables=html
// writes them, lists, footnotes last, language and title from the PDF, no script links.
void TestHtml() {
    const std::string styled = Run(StyledPage, HtmlSettings());
    Show("html", styled);
    const size_t style = styled.find("<style>\n"), styleEnd = styled.find("</style>\n");
    RAYOPDF_CHECK(style != std::string::npos && styleEnd != std::string::npos &&
                      styled.substr(0, style) ==
                          "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title></title>\n"
                          "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
                          "<meta name=\"color-scheme\" content=\"light dark\">\n<meta name=\"generator\" content=\"RayoPDF\">\n" &&
                      styled.substr(styleEnd) ==
                          "</style>\n</head>\n<body>\n<main>\n<article>\n"
                          "<p>Plain words with <strong>strong</strong> and <em>slanted</em> text on the "
                          "<a href=\"https://example.org/\">website</a> of the 1<sup>st</sup> "
                          "edition.<sup><a id=\"fnref-1\"></a><a href=\"#fn-1\">1</a></sup></p>\n"
                          "<section class=\"footnotes\">\n<ol>\n<li value=\"1\" id=\"fn-1\">Smith, Collected Essays, "
                          "2020. <a class=\"back\" href=\"#fnref-1\" aria-label=\"Back to the text\">\xE2\x86\xA9</a></li>\n"
                          "</ol>\n</section>\n</article>\n</main>\n</body>\n</html>\n",
                  2674);
    OutputSettings html = HtmlSettings();
    html.tables = TableFormat::Html;
    OutputSettings markdown;
    markdown.tables = TableFormat::Html;
    const std::string page = Run(TablePage, html), md = Run(TablePage, markdown);
    Show("html table", page);
    const auto table = [](const std::string& s) {
        const size_t at = s.find("<table>");
        return at == std::string::npos ? std::string() : s.substr(at, s.find("</table>") + 8 - at);
    };
    RAYOPDF_CHECK(!table(md).empty() && table(page) == table(md) &&
                      Contains(page, "<p>Intro text before the table.</p>\n<div class=\"table-wrap\">\n<table>"),
                  2675);
    RAYOPDF_CHECK(Contains(Run(BulletPage, HtmlSettings()), "<article>\n<ul>\n<li>first item</li>\n<li>second item</li>\n</ul>\n</article>"),
                  2676);
    RAYOPDF_CHECK(Contains(Run(RawTextPages, HtmlSettings()), "<p>Costs * 3 rose by 5_000 &lt;now&gt; &amp; [a](b) at `noon`.</p>"),
                  2677);
    ConvertOptions options;
    options.ocr.mode = OcrMode::Off;
    options.format = OutputFormat::Html;
    const std::string titled = ConvertPdf(PagesPdf(1, "/Lang (de)", {"<< /Title (Q&A <1>) >>"}, "/Info 5 0 R"), options);
    Show("html title", titled);
    RAYOPDF_CHECK(Contains(titled, "<html lang=\"de\">\n<head>\n<meta charset=\"utf-8\">\n<title>Q&amp;A &lt;1&gt;</title>") &&
                      Contains(titled, "<p>Alpha is the first page.</p>"),
                  2678);
    const std::string script = Run(ScriptLinkPage, HtmlSettings());
    RAYOPDF_CHECK(Contains(script, "<p>Please <a>click</a> here.</p>") && !Contains(script, "javascript"), 2679);
}

// A one-page PDF showing `content` with Helvetica as /F1 and the Form XObjects `forms` as /X0,
// /X1, ... in the page's resources (the forms have none of their own: they draw with the page's).
std::string FormsPdf(const std::string& content, const std::vector<std::string>& forms) {
    Test::PdfBuilder b;
    const int root = b.Reserve();
    const int tree = b.Reserve();
    std::string xobjects;
    for (size_t i = 0; i < forms.size(); ++i)
        xobjects += "/X" + std::to_string(i) + " " +
                    std::to_string(b.AddFlateStream("/Type /XObject /Subtype /Form /BBox [0 0 612 792]", forms[i])) +
                    " 0 R ";
    const int stream = b.AddFlateStream("", content);
    const int page = b.Add("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 << /Type "
                           "/Font /Subtype /Type1 /BaseFont /Helvetica >> >> /XObject << " + xobjects + ">> >> "
                           "/Contents " + std::to_string(stream) + " 0 R >>");
    b.Set(root, "<< /Type /Catalog /Pages 2 0 R >>");
    b.Set(tree, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    return b.Build(root);
}

std::string ConvertReported(const std::string& pdf, ConvertReport& report) {
    std::unique_ptr<Document> document;
    RAYOPDF_CHECK(Document::Open(pdf, "", document) == OpenStatus::Ok, 2039);
    ConvertOptions options;
    options.ocr.mode = OcrMode::Off;
    std::string out;
    Convert(*document, options, out, report);
    return out;
}

// Interpreter limits keep the text and reach the report (ConvertReport::limitHits, `--report`'s
// limit_hits). Past the operator budget only text and state operators run: a figure of 4.3 Mi
// path operators (/X0 places /X1 700 times, 2,048 strokes each) leaves the sentence after it,
// where the budget ended the page before. A form past kMaxFormDepth is skipped, not the rest of
// the page. Marked content in a 255th form (past kMaxMarkStreams) keeps its text and counts.
void TestLimitsReported() {
    std::string strokes, places;
    for (int i = 0; i < 2048; ++i) strokes += "0 0 m 1 1 l S\n";
    for (int i = 0; i < 700; ++i) places += "/X1 Do\n";
    const std::string sentence = " BT /F1 12 Tf 72 700 Td (After the figure.) Tj ET";
    ConvertReport report;
    const std::string figure = ConvertReported(FormsPdf("/X0 Do" + sentence, {places, strokes}), report);
    Show("operator budget", figure);
    RAYOPDF_CHECK(Contains(figure, "After the figure.") && report.limitHits == 1, 2040);

    std::vector<std::string> nested;
    for (int i = 0; i < 44; ++i) nested.push_back("/X" + std::to_string(i + 1) + " Do");
    nested.push_back("BT /F1 12 Tf 72 600 Td (Too deep.) Tj ET");
    const std::string deep = ConvertReported(FormsPdf("/X0 Do" + sentence, nested), report);
    Show("form depth", deep);
    RAYOPDF_CHECK(Contains(deep, "After the figure.") && !Contains(deep, "Too deep.") && report.limitHits == 1, 2041);

    std::vector<std::string> marked;
    std::string places255;
    for (int i = 0; i < 255; ++i) {
        // Five columns of 51 lines.
        marked.push_back("/P << /MCID 0 >> BDC BT /F1 10 Tf " + std::to_string(40 + 110 * (i / 51)) + " " +
                         std::to_string(760 - 14 * (i % 51)) + " Td (Form " + std::to_string(i) + ") Tj ET EMC");
        places255 += "/X" + std::to_string(i) + " Do\n";
    }
    const std::string many = ConvertReported(FormsPdf(places255, marked), report);
    RAYOPDF_CHECK(Contains(many, "Form 254") && report.limitHits == 1, 2042);
}

// The JSON output's markup text (MarkedText) is bounded over the document: each markup is charged
// its page's glyphs times its boxes, and past kMarkedTextTests (2^27) its text is null and counted.
// 800 highlights of 64 boxes over about 8,000 glyphs ask for 4 x 10^8 tests: the first get their
// text, the last are null, each counted as a limit hit.
std::vector<PageData> MarkedPage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    const std::string words = "words that a reader marks with a highlight on line ";
    for (int line = 0; line < 80; ++line)
        AddText(page, words + words + std::to_string(line), 72, 700 - 7.5f * float(line), 6);
    page.markupBoxes.push_back(MarkupBox{0, 0, 612, 792});
    for (int i = 1; i < 64; ++i) page.markupBoxes.push_back(MarkupBox{0, 0, 1, 1});
    for (int i = 0; i < 800; ++i) {
        MarkupArea m;
        m.boxCount = 64;
        page.markups.push_back(m);
    }
    return pages;
}

void TestMarkedTextBudget() {
    std::vector<PageData> pages = MarkedPage();
    std::string json;
    ConvertReport report;
    std::vector<PageTextQuality> quality(pages.size());
    const OutputSettings output = JsonSettings(JsonDetail::Blocks);
    ConvertPages(pages, quality, {}, false, json, report, nullptr, nullptr, MathMode::Unicode, nullptr, nullptr, &output);
    const int nulls = Count(json, "\"text\":null");
    RAYOPDF_CHECK(Contains(json, "\"text\":\"words that a reader marks") && nulls > 0 && nulls < 800 &&
                      report.limitHits == nulls,
                  2043);
}

// A GoTo link over [x0, x1] x [y0, y1] to page `page` (1-based), at the point (`left`, `top`) when
// given, as ResolveLinkTargets leaves it.
PageLink GoTo(float x0, float y0, float x1, float y1, int page, float top = NAN, float left = NAN) {
    PageLink link;
    link.x0 = x0, link.y0 = y0, link.x1 = x1, link.y1 = y1;
    link.page = page;
    link.top = top, link.left = left;
    return link;
}

// Page 1: "Please see 2 for details." (a link over "see 2" to page 2 without a point) and "Cited in
// [12, 13]." (links over "12" and "13" to the points above page 2's two paragraphs); page 2:
// the heading "Results" and two paragraphs.
std::vector<PageData> CrossPages() {
    std::vector<PageData> pages{NewPage(1), NewPage(2)};
    AddText(pages[0], "Please see 2 for details.", 72, 700, 10);
    AddText(pages[0], "Cited in [12, 13].", 72, 600, 10);
    AddText(pages[1], "Results", 72, 740, 24);
    AddText(pages[1], "The first finding holds.", 72, 700, 10);
    AddText(pages[1], "The second finding holds too.", 72, 500, 10);
    return pages;
}

const std::vector<std::vector<PageLink>> kCrossLinks = {
    {GoTo(107, 697, 132, 709, 2), GoTo(122, 597, 132, 609, 2, 712, 72), GoTo(142, 597, 152, 609, 2, 512)},
    {},
};

OutputSettings LinkSettings(OutputFormat format, InternalLinks mode = InternalLinks::Keep,
                            const std::vector<std::vector<PageLink>>* links = &kCrossLinks) {
    OutputSettings settings;
    settings.format = format;
    settings.internalLinks = mode;
    settings.links = links;
    return settings;
}

// Every Markdown link to an anchor of `out` ("](#ID)") has its anchor `<a id="ID"></a>` in `out`,
// and so has every HTML link to one (`href="#ID"`).
bool AnchorsFound(const std::string& out) {
    for (const std::string_view open : {std::string_view("](#"), std::string_view("href=\"#")}) {
        for (size_t at = out.find(open); at != std::string::npos; at = out.find(open, at + 1)) {
            const size_t from = at + open.size();
            const size_t end = out.find_first_of(")\"", from);
            if (end == std::string::npos || !Contains(out, "<a id=\"" + out.substr(from, end - from) + "\"></a>"))
                return false;
        }
    }
    return true;
}

// A body paragraph with a footnote reference and its footnote at the foot of the page, on page 2;
// page 1 links to the footnote's place.
std::vector<PageData> NotePages() {
    std::vector<PageData> pages{NewPage(1), NewPage(2)};
    AddText(pages[0], "Look at the note.", 72, 700, 10);
    float x = AddText(pages[1], "A claim that needs its source.", 72, 700, 10);
    AddText(pages[1], "1", x, 704, 6);
    x = AddText(pages[1], "1", 72, 104, 5);
    AddText(pages[1], "Smith, Collected Essays, 2020.", x, 100, 8);
    return pages;
}

// A PDF of three pages: page 1 shows "Go to alpha.", "Go to gamma." and "Go to delta." at y 700,
// 660 and 620, each line under the link annotation of `annots` in order (their bodies' entries
// after /Rect); page 2 "Alpha block text.", "Beta block text." and "Gamma block text." at y 700,
// 500 and 300; page 3, turned by /Rotate 90 with `rotate`, "Delta first block." and "Delta second
// block." at y 700 and 400. Pages are objects 3, 4 and 5.
std::string LinkedPdf(const std::vector<std::string>& annots, bool rotate) {
    static const char* const kLines[3][3] = {{"Go to alpha.", "Go to gamma.", "Go to delta."},
                                             {"Alpha block text.", "Beta block text.", "Gamma block text."},
                                             {"Delta first block.", "Delta second block.", nullptr}};
    static const int kY[3][3] = {{700, 660, 620}, {700, 500, 300}, {700, 400, 0}};
    Test::PdfBuilder b;
    const int root = b.Reserve();
    const int tree = b.Reserve();
    for (int p = 0; p < 3; ++p) b.Reserve();
    std::string list;
    for (size_t i = 0; i < annots.size(); ++i) {
        const int y = kY[0][i];
        list += "<< /Subtype /Link /Rect [72 " + std::to_string(y - 4) + " 160 " + std::to_string(y + 12) + "] " +
                annots[i] + " >> ";
    }
    for (int p = 0; p < 3; ++p) {
        std::string content;
        for (int l = 0; l < 3 && kLines[p][l]; ++l)
            content += "BT /F1 12 Tf 72 " + std::to_string(kY[p][l]) + " Td (" + kLines[p][l] + ") Tj ET ";
        const int stream = b.AddFlateStream("", content);
        b.Set(3 + p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 << /Type /Font "
                     "/Subtype /Type1 /BaseFont /Helvetica >> >> >> " +
                         std::string(p == 0 ? "/Annots [" + list + "] " : "") + (p == 2 && rotate ? "/Rotate 90 " : "") +
                         "/Contents " + std::to_string(stream) + " 0 R >>");
    }
    b.Set(root, "<< /Type /Catalog /Pages 2 0 R >>");
    b.Set(tree, "<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>");
    return b.Build(root);
}

void TestInternalLinks() {
    // Keep: the link's words link to the anchor of the block its target leads to, a page's first
    // block without a point.
    const std::string keep = Run(CrossPages, LinkSettings(OutputFormat::Markdown));
    Show("internal links", keep);
    RAYOPDF_CHECK(Contains(keep, "Please [see 2](#p2-1) for details.") && Contains(keep, "# <a id=\"p2-1\"></a>Results\n"),
                  2900);
    // Drop, and Keep without link lists: as without links.
    const std::string none = Run(CrossPages, OutputSettings());
    RAYOPDF_CHECK(Run(CrossPages, LinkSettings(OutputFormat::Markdown, InternalLinks::Drop)) == none &&
                      Run(CrossPages, LinkSettings(OutputFormat::Markdown, InternalLinks::Keep, nullptr)) == none &&
                      !Contains(none, "<a id") && !Contains(none, "]("),
                  2901);
    // A citation linked number by number: the closing bracket and the full stop stand outside the
    // last link, the opening bracket inside the first is escaped; the points pick the paragraph
    // below each.
    RAYOPDF_CHECK(Contains(keep, "Cited in [\\[12](#p2-2), [13](#p2-3)].") && !Contains(keep, "]](") &&
                      Contains(keep, "<a id=\"p2-2\"></a>The first finding") &&
                      Contains(keep, "<a id=\"p2-3\"></a>The second finding") && AnchorsFound(keep),
                  2904);
    // A footnote is never a target: a point at it finds no block, and the link stays text.
    const std::vector<std::vector<PageLink>> toNote = {{GoTo(72, 697, 160, 709, 2, 111)}, {}};
    const std::string note = Run(NotePages, LinkSettings(OutputFormat::Markdown, InternalLinks::Keep, &toNote));
    Show("internal link to a footnote", note);
    RAYOPDF_CHECK(Contains(note, "[^1]: Smith") && !Contains(note, "<a id") && !Contains(note, "](#"), 2905);
    // HTML: <a href> and the anchor inside the heading.
    const std::string html = Run(CrossPages, LinkSettings(OutputFormat::Html));
    Show("internal links html", html);
    RAYOPDF_CHECK(Contains(html, "<a href=\"#p2-1\">see 2</a>") && Contains(html, "<h1><a id=\"p2-1\"></a>Results</h1>") &&
                      AnchorsFound(html),
                  2906);
    // JSON: the block's "anchor", and its Markdown with the anchor and the links.
    const std::string json = Run(CrossPages, LinkSettings(OutputFormat::Json));
    Show("internal links json", json);
    const std::vector<std::string> markdown = Strings(json, "markdown");
    RAYOPDF_CHECK(Strings(json, "anchor") == std::vector<std::string>({"p2-1", "p2-2", "p2-3"}) &&
                      Contains(json, "\"anchor\":\"p2-1\",\"markdown\":\"# <a id=\\\"p2-1\\\"></a>Results\"") &&
                      markdown.size() == 5 && markdown[0] == "Please [see 2](#p2-1) for details.",
                  2907);
    // Chunks: the heading path without the anchor.
    const std::string chunks = Run(CrossPages, LinkSettings(OutputFormat::Chunks));
    Show("internal links chunks", chunks);
    RAYOPDF_CHECK(Contains(chunks, "\"heading_path\":[\"Results\"]") && Contains(chunks, "(#p2-1)"), 2908);
    // Plain text: neither links nor anchors.
    OutputSettings plain = LinkSettings(OutputFormat::Markdown);
    plain.plain = true;
    const std::string flat = Run(CrossPages, plain);
    RAYOPDF_CHECK(!Contains(flat, "<a id") && !Contains(flat, "](") && Contains(flat, "Please see 2 for details."), 2909);
    // Every link written has its anchor in the same output: the chunks' Markdown, the JSON blocks'.
    std::string pieces;
    for (const std::string& md : Strings(chunks, "markdown")) pieces += md + "\n";
    std::string blocks;
    for (const std::string& md : markdown) blocks += md + "\n";
    RAYOPDF_CHECK(AnchorsFound(pieces) && Contains(pieces, "(#p2-3)") && AnchorsFound(blocks), 2910);

    // Through a PDF: /Fit leads to page 2's first block, /XYZ to the block below its point (left
    // given), a GoTo action's /XYZ on page 3 to the block below it; on a page turned by /Rotate,
    // to its first block.
    const std::vector<std::string> annots = {"/Dest [4 0 R /Fit]", "/Dest [4 0 R /XYZ 72 315 0]",
                                             "/A << /S /GoTo /D [5 0 R /XYZ null 420 null] >>"};
    ConvertOptions options;
    options.ocr.mode = OcrMode::Off;
    options.internalLinks = InternalLinks::Keep;
    const std::string upright = ConvertPdf(LinkedPdf(annots, false), options);
    Show("internal links pdf", upright);
    RAYOPDF_CHECK(Contains(upright, "(#p2-1)") && Contains(upright, "<a id=\"p2-1\"></a>Alpha") &&
                      Contains(upright, "(#p2-3)") && Contains(upright, "<a id=\"p2-3\"></a>Gamma") &&
                      Contains(upright, "(#p3-2)") && Contains(upright, "<a id=\"p3-2\"></a>Delta second") &&
                      !Contains(upright, "p2-2") && AnchorsFound(upright),
                  2902);
    // A target outside --pages stays text.
    options.firstPage = options.lastPage = 1;
    const std::string first = ConvertPdf(LinkedPdf(annots, false), options);
    RAYOPDF_CHECK(Contains(first, "Go to alpha.") && !Contains(first, "](") && !Contains(first, "<a id"), 2903);
    options.firstPage = options.lastPage = 0;
    const std::string turned = ConvertPdf(LinkedPdf(annots, true), options);
    Show("internal links rotated", turned);
    RAYOPDF_CHECK(Contains(turned, "(#p3-1)") && !Contains(turned, "p3-2") && AnchorsFound(turned), 2911);
}

// The bytes of its block's Markdown that the first line or word of `json` whose text is `text`
// spans: "" for a null span, "?" when there is no such line or word.
std::string SpanText(const std::string& json, std::string_view text) {
    const std::string marker = "\"text\":\"" + std::string(text) + "\",\"span\":";
    size_t at = json.find(marker);
    if (at == std::string::npos) return "?";
    at += marker.size();
    if (json.compare(at, 4, "null") == 0) return "";
    char* next = nullptr;
    const size_t start = std::strtoul(json.c_str() + at + 1, &next, 10);
    const size_t end = std::strtoul(next + 1, nullptr, 10);
    const size_t md = json.find("\"markdown\":\"", at);
    const std::vector<std::string> markdown = Strings(json.substr(md), "markdown");
    return markdown.empty() || end > markdown[0].size() || start > end ? "?" : markdown[0].substr(start, end - start);
}

// A word with an escaped star, a word broken at the end of a line ("exam-" / "ple"), a variable
// with a raised digit (a formula's script, "x²"), and a footnote whose back link the Markdown
// leaves out.
std::vector<PageData> SpanPage() {
    std::vector<PageData> pages{NewPage(1)};
    PageData& page = pages[0];
    AddText(page, "The price is 5*3 in total.", 72, 700, 10);
    AddText(page, "Here we see an exam-", 72, 650, 10);
    AddText(page, "ple of a joined word.", 72, 638, 10);
    float x = AddText(page, "The area is ", 72, 600, 10);
    x = AddText(page, "x", x, 600, 10, kGlyphItalic);
    x = AddText(page, "2", x, 604, 6);
    x = AddText(page, " here, as the note says.", x, 600, 10);
    AddText(page, "1", x, 604, 6);
    x = AddText(page, "1", 72, 104, 5);
    AddText(page, "Smith, Collected Essays, 2020. \xE2\x86\xA9", x, 100, 8);
    return pages;
}

void TestJsonSpans() {
    // A heading's line after its "## ".
    const std::string sections = Run(SectionsPage, JsonSettings(JsonDetail::Lines));
    Show("spans of sections", sections);
    RAYOPDF_CHECK(Contains(sections, "\"text\":\"Results\",\"span\":[3,10]}],\"markdown\":\"## Results\""), 2950);
    const std::string words = Run(SpanPage, JsonSettings(JsonDetail::Words));
    Show("spans", words);
    // A word with an escaped star spans the escape.
    RAYOPDF_CHECK(SpanText(words, "5*3") == "5\\*3", 2951);
    // A word broken at the end of a line: "exam-" spans "exam", "ple" the rest of the word.
    RAYOPDF_CHECK(SpanText(words, "exam-") == "exam" && SpanText(words, "ple") == "ple" &&
                      Contains(words, "\"markdown\":\"Here we see an example of a joined word.\""),
                  2952);
    // A list item's line after its marker.
    RAYOPDF_CHECK(SpanText(Run(BulletPage, JsonSettings(JsonDetail::Lines)), "first item") == "first item", 2953);
    // A pipe table's cells.
    const std::string table = Run(TablePage, JsonSettings(JsonDetail::Words));
    Show("spans of a table", table);
    RAYOPDF_CHECK(SpanText(table, "Alpha") == "Alpha" && SpanText(table, "34") == "34", 2954);
    // A formula's script in its Unicode form.
    RAYOPDF_CHECK(SpanText(words, "x2") == "x\xC2\xB2", 2955);
    // A footnote reference takes the word's mark.
    RAYOPDF_CHECK(SpanText(words, "says.1") == "says.[^1]", 2956);
    // An anchor (internal links) before a heading's text.
    OutputSettings anchored = LinkSettings(OutputFormat::Json);
    anchored.jsonDetail = JsonDetail::Words;
    const std::string links = Run(CrossPages, anchored);
    Show("spans with internal links", links);
    RAYOPDF_CHECK(SpanText(links, "Results") == "Results" && Contains(links, "\"text\":\"Results\",\"span\":[19,26]") &&
                      SpanText(links, "see") == "see" && SpanText(links, "[12,") == "[\\[12](#p2-2)," &&
                      SpanText(links, "13].") == "13](#p2-3)].",
                  2957);
    // A word the Markdown leaves out has no span.
    RAYOPDF_CHECK(SpanText(words, "\xE2\x86\xA9") == "" && SpanText(words, "Smith,") == "Smith,", 2958);
}

// Two headings, each with a paragraph.
std::vector<PageData> TwoHeadingPage() {
    std::vector<PageData> pages{NewPage(1)};
    AddText(pages[0], "Annual Review", 72, 740, 24);
    AddText(pages[0], "The year brought steady growth across every region.", 72, 700, 10);
    AddText(pages[0], "Regional Results", 72, 640, 24);
    AddText(pages[0], "Every region grew faster than the year before.", 72, 600, 10);
    return pages;
}

// --format=html of a one-page PDF: a paragraph, a grey 40-pixel image drawn 200 points wide, the
// caption "Figure 1. Growth of the series." under it (`above` false) or over it, and a paragraph
// after; the image written to a temporary folder (removed) and linked as media/p1-1.png.
std::string FigureHtml(bool above) {
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    const int photo = b.AddStream("/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /BitsPerComponent 8 /Width 40 "
                                  "/Height 40",
                                  std::string(1600, '\x70'));
    const std::string caption = std::string("BT /F1 10 Tf 150 ") + (above ? "665" : "435") +
                                " Td (Figure 1. Growth of the series.) Tj ET\n";
    const int content = b.AddFlateStream("", "BT /F1 12 Tf 72 720 Td (The figure shows the growth of the series.) Tj ET\n"
                                             "q 200 0 0 200 150 450 cm /Ph Do Q\n" +
                                                 caption + "BT /F1 12 Tf 72 380 Td (The text goes on after it.) Tj ET");
    const int page = b.Add("<< /Type /Page /Parent " + std::to_string(pages) + " 0 R /MediaBox [0 0 612 792] /Resources "
                           "<< /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> /XObject << /Ph " +
                           std::to_string(photo) + " 0 R >> >> /Contents " + std::to_string(content) + " 0 R >>");
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    std::unique_ptr<Document> doc;
    const std::string pdf = b.Build(catalog);
    RAYOPDF_CHECK(Document::Open(pdf, "", doc) == OpenStatus::Ok, 3153);
    std::string directory;
    RAYOPDF_CHECK(TestFiles::MakeTemporaryDirectory("rayopdf-test-reader-", directory), 3153);
    ConvertOptions options;
    options.ocr.mode = OcrMode::Off;
    options.format = OutputFormat::Html;
    options.imageDirectory = directory + "/images";
    options.imageLinkPrefix = "media/";
    std::string html;
    ConvertReport report;
    Convert(*doc, options, html, report);
    TestFiles::RemoveFile(options.imageDirectory + "/p1-1.png");
    File::RemoveEmptyDirectory(options.imageDirectory);
    File::RemoveEmptyDirectory(directory);
    return html;
}

// The ruled table of TablePage moved down 40 points, with the caption "Table 1. Values of the
// test." over it, set apart from the paragraph before.
std::vector<PageData> CaptionedTablePage() {
    std::vector<PageData> pages = TablePage();
    PageData& page = pages[0];
    const size_t intro = std::string_view("Intro text before the table.").size();
    for (size_t i = intro; i < page.glyphs.size(); ++i) page.glyphs[i].vb -= 40, page.glyphs[i].vt -= 40, page.glyphs[i].v -= 40;
    for (Ruling& r : page.rulings) r.y0 -= 40, r.y1 -= 40;
    AddText(page, "Table 1. Values of the test.", 72, 690, 9);
    return pages;
}

// --format=html as a reading page: contents for two or more headings (their internal-link anchor
// ids reused), figures and tables with their captions, footnote back links, a style block, no
// script and no version.
void TestHtmlReader() {
    const std::string two = Run(TwoHeadingPage, HtmlSettings());
    Show("html contents", two);
    RAYOPDF_CHECK(Contains(two, "<body class=\"toc\">\n<details class=\"toc\" open>\n<summary>Contents</summary>\n"
                                "<nav class=\"toc\" aria-label=\"Contents\">\n<ol>\n<li class=\"l2\"><a href=\"#s1\">Annual "
                                "Review</a></li>\n<li class=\"l2\"><a href=\"#s2\">Regional Results</a></li>\n</ol>\n</nav>\n"
                                "</details>\n<main>\n<article>\n<h2><a id=\"s1\"></a>Annual Review</h2>\n") &&
                      Contains(two, "<h2><a id=\"s2\"></a>Regional Results</h2>") &&
                      Contains(two, "<title>Annual Review</title>") && AnchorsFound(two),
                  3150);
    const std::string one = Run(HeadingPage, HtmlSettings());
    RAYOPDF_CHECK(Contains(one, "<body>\n<main>\n<article>\n<h1>Annual Review</h1>\n") && !Contains(one, "<details") &&
                      !Contains(one, "<nav") && Contains(one, "<title>Annual Review</title>"),
                  3151);
    const auto crossHeadings = [] {
        std::vector<PageData> pages = CrossPages();
        AddText(pages[0], "Overview", 72, 760, 24);
        return pages;
    };
    const std::string cross = Run(crossHeadings, LinkSettings(OutputFormat::Html));
    Show("html contents with anchors", cross);
    RAYOPDF_CHECK(Contains(cross, "<a href=\"#s1\">Overview</a></li>\n") && Contains(cross, "<a href=\"#p2-1\">Results</a></li>\n") &&
                      Contains(cross, "<h2><a id=\"p2-1\"></a>Results</h2>") && Contains(cross, "<a id=\"s1\"></a>Overview") &&
                      !Contains(cross, "id=\"s2\"") && AnchorsFound(cross),
                  3152);
    // The <img> as AppendImageTag writes it (python/rayopdf/integrations/_images.py matches it).
    const std::string below = FigureHtml(false);
    Show("html figure", below);
    RAYOPDF_CHECK(Contains(below, "<figure>\n<p><img src=\"media/p1-1.png\" alt=\"\"></p>\n<figcaption>Figure 1. Growth "
                                  "of the series.</figcaption>\n</figure>\n"),
                  3153);
    const std::string above = FigureHtml(true);
    Show("html figure caption first", above);
    RAYOPDF_CHECK(Contains(above, "<figure>\n<figcaption>Figure 1. Growth of the series.</figcaption>\n"
                                  "<p><img src=\"media/p1-1.png\" alt=\"\"></p>\n</figure>\n"),
                  3154);
    const std::string table = Run(TablePage, HtmlSettings());
    RAYOPDF_CHECK(Contains(table, "</p>\n<div class=\"table-wrap\">\n<table>") &&
                      Contains(table, "</table>\n</div>\n<p>Closing text after the table.</p>") && !Contains(table, "<figure"),
                  3155);
    const std::string captioned = Run(CaptionedTablePage, HtmlSettings());
    Show("html table figure", captioned);
    RAYOPDF_CHECK(Contains(captioned, "<figure class=\"table\">\n<figcaption>Table 1. Values of the test.</figcaption>\n"
                                      "<div class=\"table-wrap\">\n<table>") &&
                      Contains(captioned, "</table>\n</div>\n</figure>\n"),
                  3156);
    const std::string notes = Run(NotePages, HtmlSettings());
    Show("html footnote back link", notes);
    RAYOPDF_CHECK(Count(notes, "<a id=\"fnref-1\"></a>") == 1 &&
                      Contains(notes, "<a class=\"back\" href=\"#fnref-1\" aria-label=\"Back to the text\">") &&
                      Contains(notes, "<a href=\"#fn-1\">1</a>") && Contains(notes, "<li value=\"1\" id=\"fn-1\">"),
                  3157);
    const std::string styled = Run(StyledPage, HtmlSettings());
    RAYOPDF_CHECK(Count(styled, "<style>\n") == 1 && Contains(styled, "@media (prefers-color-scheme:dark)") &&
                      Contains(styled, "@media print") && !Contains(styled, "<script") && !Contains(two, "<script"),
                  3158);
    RAYOPDF_CHECK(!Contains(styled, RAYOPDF_VERSION) && !Contains(two, RAYOPDF_VERSION) && !Contains(cross, RAYOPDF_VERSION),
                  3159);
}

} // namespace

int main() {
    TestPlain();
    TestFlanking();
    TestHtmlTables();
    TestPipeTables();
    TestPipeLatexTables();
    TestFurniture();
    TestKeptFurnitureText();
    TestKeptFurnitureOrder();
    TestKeptFootUnderNotes();
    TestAsciiQuotes();
    TestSmallCapsKept();
    TestExactFormat();
    TestChunks();
    TestChunkOverlapAndPages();
    TestInspect();
    TestJsonDetail();
    TestOutlineTargets();
    TestLabelsAndLanguage();
    TestJsonLinks();
    TestRoles();
    TestText();
    TestHtml();
    TestHtmlReader();
    TestLimitsReported();
    TestMarkedTextBudget();
    TestInternalLinks();
    TestJsonSpans();
    std::puts("layout output tests passed");
    return 0;
}
