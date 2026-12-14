// SPDX-License-Identifier: Apache-2.0
#include "layout/inspect_writer.h"

#include "common/minmax.h"
#include "common/utf8.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <iterator>

#ifdef __APPLE__
#include <xlocale.h>
#endif

#ifndef RAYOPDF_VERSION
#define RAYOPDF_VERSION "0.0.0"
#endif

namespace RayoPdf::Layout {
namespace {

// The page's style sheet (roadmap D6): light and dark colours, the toggles' rules.
constexpr const char* kStyle =
    ":root{color-scheme:light dark;--bg:#f2f1ed;--panel:#ffffff;--fg:#1d2026;--muted:#5b6370;--rule:#dcd8ce;--accent:#e3241b}\n"
    "@media (prefers-color-scheme:dark){:root{--bg:#0f1115;--panel:#181b21;--fg:#e8e5de;--muted:#9aa2ad;--rule:#2b3038;--accent:#ff6b5e}}\n"
    "*{box-sizing:border-box}\n"
    "svg.defs{position:absolute}\n"
    "body{margin:0;background:var(--bg);color:var(--fg);font:14px/1.5 system-ui,-apple-system,\"Segoe UI\",Roboto,\"Helvetica Neue\",Arial,sans-serif}\n"
    ".v{position:absolute;opacity:0;pointer-events:none}\n"
    "header{position:sticky;top:0;z-index:2;background:var(--panel);border-bottom:1px solid var(--rule);padding:.8rem 1.2rem .6rem 6.5rem}\n"
    "header h1{font-size:1rem;margin:0 0 .2rem}\n"
    "header p{margin:.2rem 0;color:var(--muted)}\n"
    ".legend label{display:inline-block;margin:.15rem .5rem .15rem 0;padding:.05rem .5rem;border:1px solid var(--rule);border-radius:999px;cursor:pointer;user-select:none;color:var(--fg)}\n"
    ".legend label b{font-weight:600;color:var(--muted)}\n"
    ".rail{position:fixed;top:0;bottom:0;left:0;width:5.5rem;overflow:auto;background:var(--panel);border-right:1px solid var(--rule);padding:.6rem .5rem;z-index:3}\n"
    ".rail a{display:block;margin:0 0 .6rem;text-align:center;color:var(--muted);text-decoration:none;font-size:12px}\n"
    ".rail svg.thumb{display:block;width:100%;height:auto;background:#fff;border:1px solid var(--rule);border-radius:3px}\n"
    "main{margin-left:5.5rem;padding:1.2rem}\n"
    "section{margin:0 0 2.5rem}\n"
    "section h2{font-size:15px;margin:0 0 .6rem}\n"
    "section h2 small{font-weight:400;color:var(--muted)}\n"
    ".spread{display:flex;gap:1.2rem;align-items:flex-start}\n"
    "svg.page{flex:0 1 auto;display:block;background:#fff;box-shadow:0 1px 4px rgba(0,0,0,.25);max-width:min(100%,900px);height:auto}\n"
    "aside.md{flex:1 1 22rem;max-height:90vh;overflow:auto;position:sticky;top:6rem;background:var(--panel);border:1px solid var(--rule);border-radius:8px;padding:.4rem}\n"
    ".blk{border-left:3px solid var(--rule);padding:.3rem .5rem;margin:.3rem 0;border-radius:0 6px 6px 0}\n"
    ".blk:target{background:color-mix(in srgb,var(--accent) 10%,transparent);outline:1px solid var(--accent)}\n"
    ".blk a.num{font-weight:700;margin-right:.4rem;color:var(--fg);text-decoration:none}\n"
    ".blk span{color:var(--muted);font-size:12px}\n"
    ".blk pre{margin:.2rem 0 0;white-space:pre-wrap;word-break:break-word;font:12px/1.45 ui-monospace,SFMono-Regular,Menlo,Consolas,monospace}\n"
    "svg text{font-family:system-ui,sans-serif;fill:#222;white-space:pre}\n"
    "svg text.removed{fill:#999;text-decoration:line-through}\n"
    "svg text.num{fill:#000;font-weight:700}\n"
    "svg text.name{fill:#555}\n"
    "rect{fill:none;stroke-width:.8}\n"
    "section,.blk,rect{scroll-margin-top:7rem}\n"
    "svg a rect{cursor:pointer}\n"
    "svg a:hover rect{stroke-width:2}\n"
    "rect:target{stroke-width:2.6}\n"
    "rect.cell{stroke:#aaa;stroke-dasharray:2 1.5;stroke-width:.5}\n"
    "rect.image{stroke:#777;fill:rgba(120,120,120,.12)}\n"
    ".t-heading{--c:#c62828}.t-paragraph{--c:#1565c0}.t-list_item{--c:#2e7d32}.t-code{--c:#6a1b9a}.t-table{--c:#ef6c00}.t-image{--c:#00838f}.t-footnote{--c:#795548}.t-comment{--c:#888}\n"
    "rect[class^=t-]{stroke:var(--c);fill:color-mix(in srgb,var(--c) 8%,transparent)}\n"
    ".blk[class*=t-]{border-left-color:var(--c)}\n"
    ".legend label[class^=t-]{border-color:var(--c)}\n"
    "polyline.order{fill:none;stroke:#0d47a1;stroke-width:.7;stroke-opacity:.65;marker-mid:url(#arrow);marker-end:url(#arrow)}\n"
    "#arrow path{fill:#0d47a1;fill-opacity:.75}\n"
    "p.note{color:#a00}\n"
    "#v-heading:not(:checked)~main .t-heading,#v-paragraph:not(:checked)~main .t-paragraph,#v-list_item:not(:checked)~main .t-list_item,#v-code:not(:checked)~main .t-code,#v-table:not(:checked)~main .t-table,#v-image:not(:checked)~main .t-image,#v-footnote:not(:checked)~main .t-footnote,#v-comment:not(:checked)~main .t-comment{display:none}\n"
    "#v-text:not(:checked)~main svg.page text:not(.num){display:none}\n"
    "#v-order:not(:checked)~main polyline.order{display:none}\n"
    "#v-cells:not(:checked)~main rect.cell{display:none}\n"
    "#v-removed:not(:checked)~main text.removed{display:none}\n"
    "#v-md:not(:checked)~main aside.md{display:none}\n"
    "#v-heading:not(:checked)~header label[for=v-heading],#v-paragraph:not(:checked)~header label[for=v-paragraph],#v-list_item:not(:checked)~header label[for=v-list_item],#v-code:not(:checked)~header label[for=v-code],#v-table:not(:checked)~header label[for=v-table],#v-image:not(:checked)~header label[for=v-image],#v-footnote:not(:checked)~header label[for=v-footnote],#v-comment:not(:checked)~header label[for=v-comment],#v-text:not(:checked)~header label[for=v-text],#v-order:not(:checked)~header label[for=v-order],#v-cells:not(:checked)~header label[for=v-cells],#v-removed:not(:checked)~header label[for=v-removed],#v-md:not(:checked)~header label[for=v-md]{opacity:.45;text-decoration:line-through}\n"
    "@media (max-width:60rem){.spread{display:block}aside.md{position:static;max-height:none;margin-top:.8rem}header{position:static;padding-left:1.2rem}.rail{display:none}main{margin-left:0}}\n";

// A number as `%.2f` writes it in the C locale (0 for a value that is not finite; -0 as 0).
// Apple's libc++ has no floating-point std::to_chars before macOS 13.3; its snprintf_l rounds as
// correctly, with the C locale whatever the process's (an embedder may call setlocale).
void AppendNumber(std::string& out, float value) {
    char buf[48];
    const double number = std::isfinite(value) ? static_cast<double>(value) + 0.0 : 0.0;
#ifdef __APPLE__
    static const locale_t c = newlocale(LC_ALL_MASK, "C", nullptr);
    out.append(buf, static_cast<size_t>(snprintf_l(buf, sizeof buf, c, "%.2f", number)));
#else
    out.append(buf, std::to_chars(buf, buf + sizeof buf, number, std::chars_format::fixed, 2).ptr);
#endif
}

// Appends `text` escaped for HTML text and attribute values, at most `limit` characters (then
// "…"): control characters as spaces (line feeds kept when `newlines`), malformed UTF-8 as U+FFFD.
void AppendEscaped(std::string& out, std::string_view text, size_t limit = SIZE_MAX, bool newlines = false) {
    size_t at = 0, length = 0, count = 0;
    uint32_t cp = 0;
    while (Utf8::Decode(text, at, cp, length)) {
        if (count++ == limit) {
            out += "\xE2\x80\xA6";
            break;
        }
        switch (cp) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default:
            if (cp == '\n' && newlines)
                out.push_back('\n');
            else if (cp < 0x20 || cp == 0x7F)
                out.push_back(' ');
            else
                Utf8::Append(out, cp);
        }
        at += length;
    }
}

// x, y, width and height attributes of a box.
void AppendBox(std::string& out, float x0, float y0, float x1, float y1) {
    out += " x=\"";
    AppendNumber(out, x0);
    out += "\" y=\"";
    AppendNumber(out, y0);
    out += "\" width=\"";
    AppendNumber(out, Fmax(0.0f, x1 - x0));
    out += "\" height=\"";
    AppendNumber(out, Fmax(0.0f, y1 - y0));
    out.push_back('"');
}

// The start of a <text> element whose text runs from (x, y) along the frame of `dir`, upright on
// the screen inside the flipped page (its local y axis points down the frame's v axis).
void OpenText(std::string& out, const char* cls, uint8_t dir, float x, float y, float size) {
    float ux, uy, vx, vy;
    FromFrame(dir, 1, 0, ux, uy);
    FromFrame(dir, 0, 1, vx, vy);
    out += "<text";
    if (cls) {
        out += " class=\"";
        out += cls;
        out.push_back('"');
    }
    out += " transform=\"matrix(";
    const float matrix[6] = {ux, uy, -vx, -vy, x, y};
    for (int i = 0; i < 6; ++i) {
        AppendNumber(out, matrix[i]);
        out.push_back(i < 5 ? ' ' : ')');
    }
    out += "\" font-size=\"";
    AppendNumber(out, size);
    out.push_back('"');
}

// A block box of the inspector: block `index` (from 0, output order), on page `page`.
struct DrawnBox {
    uint32_t page;
    uint32_t index;
    float x0, y0, x1, y1;
};

// A block in a page's Markdown pane: block `index` (from 0, output order) on page `page`.
struct PaneEntry {
    uint32_t page;
    uint32_t index;
};

// Block types in the legend's order, as BlockTypeName names them.
constexpr BlockKind kKinds[] = {BlockKind::Heading,  BlockKind::Paragraph, BlockKind::ListItem, BlockKind::Code,
                                BlockKind::Table,    BlockKind::Image,     BlockKind::Footnote, BlockKind::Comment};

// The Markdown of one block shown in a pane at most; then "…".
constexpr size_t kInspectMaxBlockBytes = 600;

// Appends "N word" or "N words".
void AppendCount(std::string& out, size_t n, const char* one, const char* many) {
    out += std::to_string(n);
    out.push_back(' ');
    out += n == 1 ? one : many;
}

// The pane state across pages: bytes of Markdown still allowed, and whether the note was written.
struct Pane {
    size_t budget;
    bool stopped = false;
};

// One page: its lines, table cells, images, block boxes, the reading-order polyline and the pane.
void WritePage(const PageData& page, const DrawnBox* boxes, size_t boxCount, const PaneEntry* entries,
               size_t entryCount, const BlockList& list, std::string_view markdown,
               const std::vector<WrittenBlock>& written, std::string& text, Pane& pane, std::string& out) {
    const std::string number = std::to_string(page.number);
    out += "<section id=\"page-";
    out += number;
    out += "\">\n<h2>Page ";
    out += number;
    out += " <small>";
    out += std::to_string(std::lround(std::isfinite(page.width) ? page.width : 0.0f));
    out += " \xC3\x97 ";
    out += std::to_string(std::lround(std::isfinite(page.height) ? page.height : 0.0f));
    out += " pt \xC2\xB7 ";
    AppendCount(out, entryCount, "block", "blocks");
    out += "</small></h2>\n<div class=\"spread\">\n<svg class=\"page\" xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 ";
    AppendNumber(out, page.width);
    out.push_back(' ');
    AppendNumber(out, page.height);
    out += "\" width=\"";
    AppendNumber(out, page.width);
    out += "\" height=\"";
    AppendNumber(out, page.height);
    out += "\">\n<g id=\"pg-";
    out += number;
    out += "\" transform=\"matrix(1 0 0 -1 0 ";
    AppendNumber(out, page.height);
    out += ")\">\n";

    // Table cells: the union of their lines' boxes.
    for (const Table& table : page.tables) {
        for (uint32_t c = 0; c < table.cellCount && table.firstCell + c < page.tableCells.size(); ++c) {
            const TableCell& cell = page.tableCells[table.firstCell + c];
            bool any = false;
            float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            for (uint32_t l = cell.first; l < cell.first + cell.count && l < page.lines.size(); ++l) {
                const Line& line = page.lines[l];
                float a0 = line.u0, b0 = line.vb, a1 = line.u1, b1 = line.vt;
                RectFromFrame(line.dir, a0, b0, a1, b1);
                x0 = any ? Fmin(x0, a0) : a0, y0 = any ? Fmin(y0, b0) : b0;
                x1 = any ? Fmax(x1, a1) : a1, y1 = any ? Fmax(y1, b1) : b1;
                any = true;
            }
            if (!any) continue;
            out += "<rect class=\"cell\"";
            AppendBox(out, x0, y0, x1, y1);
            out += "/>\n";
        }
    }

    // Images, with their file names.
    for (const ImageBox& image : page.images) {
        out += "<rect class=\"image\"";
        AppendBox(out, image.x0, image.y0, image.x1, image.y1);
        out += "/>\n";
        if (image.nameLength == 0) continue;
        OpenText(out, "name", 0, image.x0 + 2, image.y1 - 9, 7);
        out.push_back('>');
        AppendEscaped(out, page.ImageName(image));
        out += "</text>\n";
    }

    // Lines: their text at their baseline, as wide as their box.
    uint32_t drawn = 0, skipped = 0;
    for (const Line& line : page.lines) {
        if (line.count == 0) continue;
        if (drawn == kInspectMaxLines) {
            ++skipped;
            continue;
        }
        ++drawn;
        text.clear();
        const Glyph* previous = nullptr;
        for (uint32_t k = 0; k < line.count && line.first + k < page.lineGlyphs.size(); ++k) {
            const Glyph& g = page.glyphs[page.lineGlyphs[line.first + k]];
            if (g.flags & kGlyphImage) continue;
            // A space where the glyphs leave a gap (lines may hold no space glyphs).
            if (previous && !((previous->flags | g.flags) & kGlyphSpace) &&
                Fmax(g.u0 - previous->u1, previous->u0 - g.u1) > 0.15f * line.size)
                text.push_back(' ');
            text += page.GlyphText(g);
            previous = &g;
        }
        float x, y;
        FromFrame(line.dir, line.u0, line.baseline, x, y);
        OpenText(out, (line.flags & kLineRemoved) ? "removed" : nullptr, line.dir, x, y, Fmax(1.0f, line.size));
        out += " textLength=\"";
        AppendNumber(out, Fmax(0.0f, line.u1 - line.u0));
        out += "\" lengthAdjust=\"spacingAndGlyphs\">";
        AppendEscaped(out, text);
        out += "</text>\n";
    }

    // Blocks: boxes by type linked to their pane entry, numbered in reading order, and the
    // polyline through their centres. A block's first box on the page carries its id.
    for (size_t b = 0; b < boxCount; ++b) {
        const DrawnBox& box = boxes[b];
        const WrittenBlock& entry = written[box.index];
        const Block& block = list.blocks[entry.block];
        const char* type = BlockTypeName(block.kind);
        const std::string k = std::to_string(box.index + 1);
        out += "<a href=\"#b-";
        out += k;
        out.push_back('-');
        out += number;
        out += "\"><rect class=\"t-";
        out += type;
        out.push_back('"');
        if (b == 0 || boxes[b - 1].index != box.index) {
            out += " id=\"r-";
            out += k;
            out.push_back('-');
            out += number;
            out.push_back('"');
        }
        AppendBox(out, box.x0, box.y0, box.x1, box.y1);
        out += "><title>#";
        out += k;
        out.push_back(' ');
        out += type;
        if (block.kind == BlockKind::Heading) {
            out.push_back(' ');
            out += std::to_string(std::max(1, std::min<int>(6, block.level)));
        }
        out += "&#10;";
        AppendEscaped(out, markdown.substr(entry.begin, entry.end - entry.begin), 120);
        out += "</title></rect></a>\n";
        const std::string numClass = std::string("num t-") + type;
        OpenText(out, numClass.c_str(), 0, box.x0 + 1, box.y1 - 7, 7);
        out.push_back('>');
        out += k;
        out += "</text>\n";
    }
    if (boxCount > 1) {
        out += "<polyline class=\"order\" points=\"";
        for (size_t b = 0; b < boxCount; ++b) {
            if (b > 0) out.push_back(' ');
            AppendNumber(out, 0.5f * (boxes[b].x0 + boxes[b].x1));
            out.push_back(',');
            AppendNumber(out, 0.5f * (boxes[b].y0 + boxes[b].y1));
        }
        out += "\"/>\n";
    }
    out += "</g>\n</svg>\n";

    // The pane: each block's Markdown, linked back to its box.
    if (!pane.stopped) {
        out += "<aside class=\"md\">";
        for (size_t e = 0; e < entryCount; ++e) {
            const uint32_t index = entries[e].index;
            const WrittenBlock& entry = written[index];
            const Block& block = list.blocks[entry.block];
            std::string_view md = markdown.substr(entry.begin, entry.end - entry.begin);
            const bool cut = md.size() > kInspectMaxBlockBytes;
            if (cut) {
                size_t end = kInspectMaxBlockBytes;
                while (end > 0 && (static_cast<unsigned char>(md[end]) & 0xC0) == 0x80) --end;
                md = md.substr(0, end);
            }
            if (md.size() > pane.budget) {
                out += "<p class=\"note\">The Markdown panes stop here: the document's 4 MiB budget is spent.</p>";
                pane.stopped = true;
                break;
            }
            pane.budget -= md.size();
            const char* type = BlockTypeName(block.kind);
            const std::string k = std::to_string(index + 1);
            out += "<div class=\"blk t-";
            out += type;
            out += "\" id=\"b-";
            out += k;
            out.push_back('-');
            out += number;
            out += "\"><a class=\"num\"";
            if (block.kind != BlockKind::Comment) {
                out += " href=\"#r-";
                out += k;
                out.push_back('-');
                out += number;
                out.push_back('"');
            }
            out.push_back('>');
            out += k;
            out += "</a><span>";
            out += type;
            if (block.kind == BlockKind::Heading) {
                out.push_back(' ');
                out += std::to_string(std::max(1, std::min<int>(6, block.level)));
            }
            out += "</span><pre>";
            AppendEscaped(out, md, SIZE_MAX, true);
            if (cut) out += "\xE2\x80\xA6";
            out += "</pre></div>";
        }
        out += "</aside>\n";
    }
    out += "</div>\n";
    if (skipped > 0) {
        out += "<p class=\"note\">";
        out += std::to_string(skipped);
        out += " more lines not drawn (at most ";
        out += std::to_string(kInspectMaxLines);
        out += " a page).</p>\n";
    }
    out += "</section>\n";
}

} // namespace

void WriteInspect(const std::vector<PageData>& pages, const BlockList& list, std::string_view markdown,
                  const std::vector<WrittenBlock>& written, std::string& out, size_t paneBudget) {
    // Every block's boxes grouped by page in output order, the pages each block's pane entry
    // appears on (a comment: the page its number names), and the blocks of each type.
    std::vector<DrawnBox> drawn;
    std::vector<PaneEntry> entries;
    std::vector<PageBox> boxes;
    size_t counts[std::size(kKinds)] = {};
    for (size_t w = 0; w < written.size(); ++w) {
        const Block& block = list.blocks[written[w].block];
        for (size_t t = 0; t < std::size(kKinds); ++t) counts[t] += kKinds[t] == block.kind ? 1 : 0;
        const uint32_t index = static_cast<uint32_t>(w);
        if (block.kind == BlockKind::Comment) {
            for (size_t p = 0; p < pages.size(); ++p) {
                if (static_cast<uint32_t>(pages[p].number) != block.number) continue;
                entries.push_back(PaneEntry{static_cast<uint32_t>(p), index});
                break;
            }
            continue;
        }
        BlockBoxes(pages, list, block, boxes);
        const size_t first = entries.size();
        for (const PageBox& box : boxes) {
            drawn.push_back(DrawnBox{box.page, index, box.x0, box.y0, box.x1, box.y1});
            bool seen = false;
            for (size_t e = first; e < entries.size() && !seen; ++e) seen = entries[e].page == box.page;
            if (!seen) entries.push_back(PaneEntry{box.page, index});
        }
    }
    std::stable_sort(drawn.begin(), drawn.end(),
                     [](const DrawnBox& a, const DrawnBox& b) { return a.page < b.page; });
    std::stable_sort(entries.begin(), entries.end(),
                     [](const PaneEntry& a, const PaneEntry& b) { return a.page < b.page; });

    out += "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
           "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
           "<meta name=\"color-scheme\" content=\"light dark\">\n"
           "<title>RayoPDF layout inspector</title>\n<style>\n";
    out += kStyle;
    out += "</style>\n</head>\n<body>\n";
    static constexpr const char* kToggles[] = {"heading", "paragraph", "list_item", "code",    "table",
                                               "image",   "footnote",  "comment",   "text",    "order",
                                               "cells",   "removed",   "md"};
    for (const char* toggle : kToggles) {
        out += "<input type=\"checkbox\" class=\"v\" id=\"v-";
        out += toggle;
        out += "\" checked>\n";
    }
    out += "<svg class=\"defs\" width=\"0\" height=\"0\" aria-hidden=\"true\"><defs><marker id=\"arrow\" "
           "viewBox=\"0 0 6 6\" refX=\"5\" refY=\"3\" markerWidth=\"5\" markerHeight=\"5\" "
           "orient=\"auto-start-reverse\"><path d=\"M0,0L6,3L0,6z\"/></marker></defs></svg>\n"
           "<header>\n<h1>RayoPDF layout inspector</h1>\n<p>rayopdf " RAYOPDF_VERSION " \xC2\xB7 ";
    AppendCount(out, pages.size(), "page", "pages");
    out += " \xC2\xB7 ";
    AppendCount(out, written.size(), "block", "blocks");
    out += " in reading order. Click a box or a number to jump between the page and its Markdown.</p>\n"
           "<p class=\"legend\">";
    for (size_t t = 0; t < std::size(kKinds); ++t) {
        const char* type = BlockTypeName(kKinds[t]);
        out += "<label for=\"v-";
        out += type;
        out += "\" class=\"t-";
        out += type;
        out += "\">";
        out += kKinds[t] == BlockKind::ListItem ? "list item" : type;
        out += " <b>";
        out += std::to_string(counts[t]);
        out += "</b></label> ";
    }
    out += "<label for=\"v-text\">text</label> <label for=\"v-order\">order</label> "
           "<label for=\"v-cells\">cells</label> <label for=\"v-removed\">removed lines</label> "
           "<label for=\"v-md\">Markdown</label></p>\n</header>\n<nav class=\"rail\" aria-label=\"Pages\">";
    for (const PageData& page : pages) {
        const std::string number = std::to_string(page.number);
        out += "<a href=\"#page-";
        out += number;
        out += "\"><svg class=\"thumb\" viewBox=\"0 0 ";
        AppendNumber(out, page.width);
        out.push_back(' ');
        AppendNumber(out, page.height);
        out += "\"><use href=\"#pg-";
        out += number;
        out += "\"/></svg><span>";
        out += number;
        out += "</span></a>";
    }
    out += "</nav>\n<main>\n";
    std::string text;
    Pane pane{paneBudget};
    size_t at = 0, entry = 0;
    for (size_t p = 0; p < pages.size(); ++p) {
        const size_t from = at, entryFrom = entry;
        while (at < drawn.size() && drawn[at].page == p) ++at;
        while (entry < entries.size() && entries[entry].page == p) ++entry;
        WritePage(pages[p], drawn.data() + from, at - from, entries.data() + entryFrom, entry - entryFrom, list,
                  markdown, written, text, pane, out);
    }
    out += "</main>\n</body>\n</html>\n";
}

} // namespace RayoPdf::Layout
