// SPDX-License-Identifier: Apache-2.0
#include "layout/figure_render.h"

#include "common/minmax.h"
#include "layout/figures.h"
#include "layout/interpreter.h"
#include "layout/lines.h"
#include "layout/page_pool.h"
#include "layout/semantics.h"
#include "raster/raster.h"
#include "text/font.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

namespace RayoPdf::Layout {
namespace {

constexpr float kLabelReach = 2.0f;  // ems around a drawing its labels stand in
constexpr float kFigurePad = 2.0f;   // points around a figure
constexpr float kGlyphReach = 2.0f;  // sizes around a figure the origin of a glyph drawn in it may stand

bool Finite(float x0, float y0, float x1, float y1) {
    return std::isfinite(x0) && std::isfinite(y0) && std::isfinite(x1) && std::isfinite(y1);
}

bool Overlap(const FigureRegion& a, const FigureRegion& b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

// The marked content (mcStream << 32 | mcid) most of the glyphs in `r` have, the first in that
// order on a tie; UINT64_MAX when none has any.
uint64_t CommonMark(const PageData& page, const FigureRegion& r, std::vector<uint64_t>& keys) {
    keys.clear();
    for (const Glyph& g : page.glyphs) {
        if (g.mcid < 0 || (g.flags & kGlyphDropped)) continue;
        const UprightBox b = GlyphPageBox(g);
        const float cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2;
        if (cx >= r.x0 && cx <= r.x1 && cy >= r.y0 && cy <= r.y1)
            keys.push_back(uint64_t(g.mcStream) << 32 | uint32_t(g.mcid));
    }
    std::sort(keys.begin(), keys.end());
    uint64_t best = UINT64_MAX;
    size_t bestRun = 0;
    for (size_t i = 0; i < keys.size();) {
        size_t j = i;
        while (j < keys.size() && keys[j] == keys[i]) ++j;
        if (j - i > bestRun) best = keys[i], bestRun = j - i;
        i = j;
    }
    return best;
}

// The figures of one page, without their identities.
void PageFigures(PageData& page, bool tagged, std::vector<ImageBox>& out) {
    out.clear();
    std::vector<FigureRegion> regions;
    DrawingRegions(page, regions);
    if (regions.empty()) return;
    // Labels: lines around a drawing (tick labels, axis titles, a legend beside it), upright or
    // turned, no wider than half the drawing, and no caption.
    const std::vector<FigureRegion> drawings = regions;
    std::string text;
    for (const Line& l : page.lines) {
        if (l.count == 0 || (l.flags & (kLineRemoved | kLineFurniture | kLineImage)) || !(l.size > 0)) continue;
        float x0 = l.u0, y0 = l.vb, x1 = l.u1, y1 = l.vt;
        if (l.dir != 0) RectFromFrame(l.dir, x0, y0, x1, y1);
        if (!Finite(x0, y0, x1, y1)) continue;
        const float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, reach = kLabelReach * l.size;
        bool read = false, caption = false;
        for (size_t k = 0; k < drawings.size() && !caption; ++k) {
            const FigureRegion& d = drawings[k];
            if (!(cx >= d.x0 - reach && cx <= d.x1 + reach && cy >= d.y0 - reach && cy <= d.y1 + reach)) continue;
            if (x1 - x0 > (d.x1 - d.x0) / 2) continue;
            if (!read) {
                read = true;
                LineText(page, l, text);
                caption = IsCaption(text);
                if (caption) break;
            }
            FigureRegion& r = regions[k];
            r.x0 = Fmin(r.x0, x0), r.y0 = Fmin(r.y0, y0), r.x1 = Fmax(r.x1, x1), r.y1 = Fmax(r.y1, y1);
        }
    }
    // Padded, and those that overlap merged.
    for (FigureRegion& r : regions) r.x0 -= kFigurePad, r.y0 -= kFigurePad, r.x1 += kFigurePad, r.y1 += kFigurePad;
    for (bool merged = true; merged;) {
        merged = false;
        for (size_t i = 0; i < regions.size() && !merged; ++i)
            for (size_t j = i + 1; j < regions.size(); ++j) {
                if (!Overlap(regions[i], regions[j])) continue;
                FigureRegion& a = regions[i];
                const FigureRegion& b = regions[j];
                a.x0 = Fmin(a.x0, b.x0), a.y0 = Fmin(a.y0, b.y0), a.x1 = Fmax(a.x1, b.x1), a.y1 = Fmax(a.y1, b.y1);
                regions.erase(regions.begin() + static_cast<std::ptrdiff_t>(j));
                merged = true;
                break;
            }
    }
    std::vector<uint64_t> keys;
    for (FigureRegion r : regions) {
        r.x0 = Fmax(r.x0, 0.0f), r.y0 = Fmax(r.y0, 0.0f), r.x1 = Fmin(r.x1, page.width), r.y1 = Fmin(r.y1, page.height);
        ImageBox box;
        float scale = 0;
        if (!FigureCanvasSize(r.x0, r.y0, r.x1, r.y1, scale, box.width, box.height)) continue;
        if (tagged) {
            const uint64_t mark = CommonMark(page, r, keys);
            if (mark == UINT64_MAX) continue;
            box.mcid = static_cast<int32_t>(static_cast<uint32_t>(mark));
            box.mcStream = static_cast<uint8_t>(mark >> 32);
        }
        box.x0 = r.x0, box.y0 = r.y0, box.x1 = r.x1, box.y1 = r.y1;
        box.matrix[0] = r.x1 - r.x0, box.matrix[1] = 0, box.matrix[2] = 0;
        box.matrix[3] = r.y1 - r.y0, box.matrix[4] = r.x0, box.matrix[5] = r.y0;
        box.figure = true;
        out.push_back(box);
    }
}

// The outlines and Type 3 procedures of the fonts drawn in one figure, each read once.
struct LoadedFont {
    const Text::Font* font;
    std::unique_ptr<Text::FontGlyphs> glyphs;
    Text::FontGlyphs::Kind kind;
};

} // namespace

bool FigureCanvasSize(float x0, float y0, float x1, float y1, float& scale, uint32_t& w, uint32_t& h) {
    const double width = double(x1) - double(x0), height = double(y1) - double(y0);
    if (!(width > 0 && height > 0) || !std::isfinite(width) || !std::isfinite(height)) return false;
    double s = kFigureScale;
    s = std::min(s, std::sqrt(double(kMaxFigurePixels) / (width * height)));
    s = std::min(s, kMaxFigureSide / width);
    s = std::min(s, kMaxFigureSide / height);
    // Rounding up may take a canvas just past a bound: a little smaller then.
    for (int attempt = 0; attempt < 16; ++attempt, s *= 0.999) {
        const float f = static_cast<float>(s);
        const double cw = std::ceil(width * f - 1e-3), ch = std::ceil(height * f - 1e-3);
        if (!(cw >= 1 && ch >= 1)) return false;
        if (cw * ch > double(kMaxFigurePixels) || cw > kMaxFigureSide || ch > kMaxFigureSide) continue;
        scale = f;
        w = static_cast<uint32_t>(cw);
        h = static_cast<uint32_t>(ch);
        return true;
    }
    return false;
}

void AddFigureImages(std::vector<PageData>& pages, bool tagged, PagePool* pool, ConvertReport& report) {
    std::vector<std::vector<ImageBox>> found(pages.size());
    if (pool && pages.size() > 1) {
        pool->Run(pages.size(), [&](unsigned, size_t p) { PageFigures(pages[p], tagged, found[p]); });
    } else {
        for (size_t p = 0; p < pages.size(); ++p) PageFigures(pages[p], tagged, found[p]);
    }
    // The document's bounds, in page order.
    uint64_t documentPixels = 0;
    uint32_t figures = 0;
    bool limited = false;
    for (size_t p = 0; p < pages.size(); ++p) {
        PageData& page = pages[p];
        uint64_t pagePixels = 0;
        uint32_t k = 0;
        for (ImageBox& box : found[p]) {
            const uint64_t pixels = uint64_t(box.width) * box.height;
            if (figures >= kMaxFiguresPerDocument || pagePixels + pixels > kMaxFigurePagePixels ||
                documentPixels + pixels > kMaxFigureDocumentPixels) {
                limited = true;
                continue;
            }
            box.identity = ((uint64_t(page.number) << 32) | k++) << 1;
            pagePixels += pixels;
            documentPixels += pixels;
            figures++;
            page.images.push_back(box);
        }
    }
    if (limited) report.limitHits++;
}

void PlaceFigureBlocks(std::vector<PageData>& pages, BlockList& list) {
    constexpr float kCaptionSlack = 4.0f;  // points a caption may reach into its figure's box
    struct Insert {
        size_t at;
        Block block;
    };
    std::vector<Insert> inserts;
    std::string text;
    const auto pageOf = [&](const Block& b) { return b.count > 0 ? list.lines[b.first].page : UINT32_MAX; };
    // Blocks a figure does not come between: two list items, or two quoted blocks.
    const auto joined = [](const Block& b) { return b.kind == BlockKind::ListItem || b.listParagraph || b.quote > 0; };
    for (uint32_t p = 0; p < pages.size(); ++p) {
        PageData& page = pages[p];
        for (uint32_t i = 0; i < page.images.size(); ++i) {
            const ImageBox& figure = page.images[i];
            if (!figure.figure || (figure.state != ImageState::Written && figure.state != ImageState::Failed)) continue;
            // The page's blocks, and where the blocks of the pages after it begin.
            size_t begin = SIZE_MAX, end = 0, after = 0;
            for (size_t k = 0; k < list.blocks.size(); ++k) {
                const uint32_t bp = pageOf(list.blocks[k]);
                if (bp == UINT32_MAX) continue;
                if (bp <= p) after = k + 1;
                if (bp == p) begin = std::min(begin, k), end = k + 1;
            }
            size_t at = after;
            if (begin != SIZE_MAX) {
                float below = -INFINITY, above = INFINITY;
                size_t belowAt = SIZE_MAX, aboveAt = SIZE_MAX, nextAt = SIZE_MAX;
                for (size_t k = begin; k < end; ++k) {
                    const Block& b = list.blocks[k];
                    if (pageOf(b) != p || b.kind == BlockKind::Image) continue;
                    const BlockLine& first = list.lines[b.first];
                    if (first.line >= page.lines.size()) continue;
                    const Line& l = page.lines[first.line];
                    if (l.count == 0) continue;
                    float x0 = l.u0, y0 = l.vb, x1 = l.u1, y1 = l.vt;
                    if (l.dir != 0) RectFromFrame(l.dir, x0, y0, x1, y1);
                    if (!(x1 > figure.x0 && x0 < figure.x1)) continue;
                    if (nextAt == SIZE_MAX && y1 <= figure.y1) nextAt = k;
                    LineText(page, l, text, first.skip);
                    if (!IsCaption(text)) continue;
                    if (y1 <= figure.y0 + kCaptionSlack) {
                        if (y1 > below) below = y1, belowAt = k;
                    } else if (y0 >= figure.y1 - kCaptionSlack && y0 < above) {
                        above = y0, aboveAt = k;
                    }
                }
                at = belowAt != SIZE_MAX ? belowAt : aboveAt != SIZE_MAX ? aboveAt + 1 : nextAt != SIZE_MAX ? nextAt : end;
            }
            while (at > 0 && at < list.blocks.size() && joined(list.blocks[at - 1]) && joined(list.blocks[at])) ++at;
            Line anchor;
            anchor.u0 = figure.x0, anchor.u1 = figure.x1, anchor.vb = figure.y0, anchor.vt = figure.y1;
            anchor.baseline = figure.y0;
            anchor.first = i;
            anchor.flags = kLineImage;
            Block block;
            block.kind = BlockKind::Image;
            block.first = static_cast<uint32_t>(list.lines.size());
            block.count = 1;
            list.lines.push_back(BlockLine{p, static_cast<uint32_t>(page.lines.size()), 0});
            page.lines.push_back(anchor);
            inserts.push_back(Insert{at, block});
        }
    }
    if (inserts.empty()) return;
    std::stable_sort(inserts.begin(), inserts.end(), [](const Insert& a, const Insert& b) { return a.at < b.at; });
    std::vector<Block> blocks;
    blocks.reserve(list.blocks.size() + inserts.size());
    size_t k = 0;
    for (size_t b = 0; b <= list.blocks.size(); ++b) {
        while (k < inserts.size() && inserts[k].at == b) blocks.push_back(inserts[k++].block);
        if (b < list.blocks.size()) blocks.push_back(list.blocks[b]);
    }
    list.blocks.swap(blocks);
}

bool PaintFigure(const Document& document, const PageData& page, const ImageBox& figure, OcrCanvas& canvas,
                 ColourPlanes& colour) {
    colour.green.clear();
    colour.blue.clear();
    canvas.pixels.clear();
    canvas.width = canvas.height = 0;
    float scale = 0;
    uint32_t width = 0, height = 0;
    if (!FigureCanvasSize(figure.x0, figure.y0, figure.x1, figure.y1, scale, width, height)) return false;
    const int index = static_cast<int>(page.number) - 1;
    if (index < 0 || index >= document.PageCount()) return false;
    // The glyphs, when one shows in the figure: the page interpreted again for their fonts, codes
    // and placements. First, as interpreting reuses the thread's buffer PageContent gives.
    bool text = false;
    for (size_t i = 0; i < page.glyphs.size() && !text; ++i) {
        const Glyph& g = page.glyphs[i];
        if (g.flags & (kGlyphInvisible | kGlyphClipped | kGlyphDropped | kGlyphSpace | kGlyphImage)) continue;
        const UprightBox b = GlyphPageBox(g);
        const float cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2;
        text = cx >= figure.x0 && cx <= figure.x1 && cy >= figure.y0 && cy <= figure.y1;
    }
    std::unique_ptr<Text::FontCache> fonts;
    PageData scratch;
    std::vector<GlyphUse> uses;
    if (text) {
        fonts.reset(new Text::FontCache(document));
        PageStats stats;
        stats.uses = &uses;
        InterpretPage(document, *fonts, index, AnnotationMode::None, nullptr, scratch, stats);
    }
    std::string_view content;
    if (document.PageContent(index, content) == StreamStatus::NotStream) return false;
    canvas.x0 = figure.x0, canvas.y0 = figure.y0, canvas.x1 = figure.x1, canvas.y1 = figure.y1;
    canvas.scale = scale;
    canvas.width = width, canvas.height = height;
    canvas.pixels.assign(size_t(width) * height, static_cast<char>(0xFF));
    Raster::Rasterizer raster;
    PaintStats stats;
    PaintContent(document, content, document.Resources(index), PageMatrix(document, index), PaintMode::Figure, canvas,
                 raster, stats, &colour);

    // The glyphs in black on every plane, through their outlines or Type 3 procedures; the
    // procedures together run at most kMaxPaintOperators operators.
    const Raster::Matrix toPixels{canvas.scale, 0, 0, -canvas.scale, -double(canvas.x0) * canvas.scale,
                                  double(canvas.y1) * canvas.scale};
    std::vector<LoadedFont> loaded;
    Raster::Path path;
    std::string procedure;
    PaintStats glyphStats;
    for (const GlyphUse& use : uses) {
        if (use.glyph >= scratch.glyphs.size() || !use.font) continue;
        const Glyph& g = scratch.glyphs[use.glyph];
        if (g.flags & (kGlyphInvisible | kGlyphClipped | kGlyphDropped)) continue;
        const float reach = kGlyphReach * g.size, ox = use.matrix[4], oy = use.matrix[5];
        if (!(ox >= figure.x0 - reach && ox <= figure.x1 + reach && oy >= figure.y0 - reach && oy <= figure.y1 + reach))
            continue;
        auto it = std::find_if(loaded.begin(), loaded.end(), [&](const LoadedFont& f) { return f.font == use.font; });
        if (it == loaded.end()) {
            LoadedFont f{use.font, std::unique_ptr<Text::FontGlyphs>(new Text::FontGlyphs), Text::FontGlyphs::Kind::None};
            f.kind = f.glyphs->Load(document, *use.font);
            loaded.push_back(std::move(f));
            it = loaded.end() - 1;
        }
        uint32_t id = 0;
        if (it->kind == Text::FontGlyphs::Kind::None || !it->glyphs->GlyphOf(use.code, use.bytes, id)) continue;
        const Raster::Matrix trm{use.matrix[0], use.matrix[1], use.matrix[2], use.matrix[3], use.matrix[4], use.matrix[5]};
        if (it->kind == Text::FontGlyphs::Kind::Type3) {
            if (glyphStats.operators >= kMaxPaintOperators) continue;
            const PdfValue* proc = it->glyphs->Procedure(id);
            if (!proc) continue;
            const StreamStatus read = document.StreamData(*proc, procedure);
            if (read == StreamStatus::NotStream || read == StreamStatus::Corrupt) continue;
            // The run's y axis is in ems of the font (Text::Font::EmScale): text space again.
            const double em = use.font->EmScale();
            if (!(std::fabs(em) > 1e-12) || !std::isfinite(em)) continue;
            Raster::Matrix space = trm;
            space.c /= em, space.d /= em;
            const double* fm = use.font->Matrix();
            const Raster::Matrix ctm = Raster::Matrix{fm[0], fm[1], fm[2], fm[3], fm[4], fm[5]}.Then(space);
            PaintContent(document, procedure, it->glyphs->Resources(), ctm, PaintMode::FigureGlyph, canvas, raster,
                         glyphStats, &colour);
        } else {
            path.Clear();
            if (!it->glyphs->Outline(id, path)) continue;
            const Raster::Matrix m = trm.Then(toPixels);
            for (std::string* plane : {&canvas.pixels, &colour.green, &colour.blue})
                if (!plane->empty())
                    raster.Fill(path, m, Raster::FillRule::NonZero, reinterpret_cast<uint8_t*>(&(*plane)[0]), width,
                                height);
        }
    }
    return true;
}

Image::Status RenderFigure(const Document& document, const PageData& page, const ImageBox& figure,
                           Image::Encoded& out, Image::Sink* sink) {
    OcrCanvas canvas;
    ColourPlanes colour;
    if (!PaintFigure(document, page, figure, canvas, colour)) {
        out = Image::Encoded();
        return Image::Status::Corrupt;
    }
    const uint8_t* planes[3] = {reinterpret_cast<const uint8_t*>(canvas.pixels.data()),
                                reinterpret_cast<const uint8_t*>(colour.green.data()),
                                reinterpret_cast<const uint8_t*>(colour.blue.data())};
    return Image::EncodePlanes(planes, colour.green.empty() ? 1 : 3, canvas.width, canvas.height, out, sink);
}

} // namespace RayoPdf::Layout
