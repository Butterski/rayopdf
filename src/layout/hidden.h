// SPDX-License-Identifier: Apache-2.0
// Text a reader cannot see (--hidden-text, roadmap D7): glyphs whose fill colour is the colour of
// what is painted under them (white on bare paper included), glyphs an opaque fill painted after
// them covers, and glyphs drawn in optional content that is off (layout/optional_content.h). With
// HiddenTextMode::Drop the interpreter (layout/interpreter.h) records, for the page it reads, every
// paint in paint order and the fill colour of its glyphs by segments, in the calling thread's
// HiddenScratch; MarkHiddenText, run once the page's content and annotations are read, flags the
// hidden glyphs kGlyphDropped (they stay in place: glyph i is glyph i) and counts them in
// PageData::hiddenBackground, hiddenCovered and hiddenLayer, with their runs (PageData::hiddenRuns).
// Hidden text is never written anywhere.
//
// Boxes are on the upright page, in points. A glyph's box is its frame box (u0..u1, vb..vt) turned
// back by its direction; its core is the frame box less a fifth of its height at the top and the
// bottom and a tenth of its width at each end, turned back alike.
// - Tested glyphs: not dropped, clipped, invisible, an image or a space; size at least 1; not drawn
//   by an annotation; a finite box.
// - Background of glyph i: the last record painted before it (glyphMark <= i) whose box meets the
//   glyph's box; with none, white paper. A Fill whose box contains the core gives its colour;
//   anything else leaves the background unknown. A glyph whose colour segment is tested, painted
//   below paintCappedAt, is hidden when its colour is within kHiddenColourTolerance (the largest
//   difference of a channel, 0-255) of a known background.
// - Covered: a Fill painted after the glyph (glyphMark > i) contains its core. Images, shadings
//   and other paint never cover (an OCR'd scan may draw its image over its own text).
// - Twins: a hidden glyph with a visible twin (a glyph that stays, of the same text, each centre
//   within the other's box) stays; its text shows (bold, emboss and knockout copies).
// A Fill is an opaque fill (alpha 1, blend mode Normal or Compatible, no soft mask, outside Form
// XObjects drawn translucently) of one axis-aligned rectangle in a known colour under a clip that
// is a rectangle; every other paint (strokes, curves, images, shadings) is Other. A run of hidden
// glyphs goes on over glyphs that are not tested (the spaces between hidden words).
//
// Cost: the glyphs of a page are read only where a Fill that could hold a core was painted after
// them, or where their colour is near white or near such a Fill's; a Fill lower and narrower than
// every tested glyph's core (rules, underlines) holds none. Glyphs near white are compared one by
// one; the others are reached from the Fills, through a grid of the glyph cores' centres. The
// background is found scanning back from the glyph's mark, and through a grid of the records past
// kHiddenScanSteps records.
//
// Bounded: kMaxPaintRecordsPerPage records (past them, and past the interpreter's operator budget,
// glyphs from paintCappedAt on are not compared with their background), kMaxHiddenGridEntries
// entries in the grid (past them nothing more is dropped on the page), kMaxHiddenRunsPerPage runs.
#pragma once

#include "layout/page.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace RayoPdf::Layout {

constexpr int kHiddenColourTolerance = 12;
constexpr uint32_t kHiddenGridSide = 32;
constexpr uint32_t kMaxHiddenGridEntries = 1u << 20;
constexpr uint32_t kMaxHiddenRunsPerPage = 256;
constexpr uint32_t kMaxPaintRecordsPerPage = 1u << 16;
constexpr uint32_t kHiddenScanSteps = 64;

enum class PaintKind : uint8_t { Fill, Other };

// A box on the upright page, in points.
struct HiddenBox {
    float x0, y0, x1, y1;
};

// One paint of the page: its box within the clip, what it is painted under (the glyphs from
// glyphMark on are drawn after it) and a Fill's colour (0xRRGGBB).
struct PaintRecord {
    float x0, y0, x1, y1;
    uint32_t glyphMark;
    uint32_t rgb;
    PaintKind kind;
};

// Glyphs from firstGlyph to the next segment's first share a fill colour (0xRRGGBB); `test`: the
// colour is known and the glyphs are filled only (render mode 0 or 4) and visible. Glyphs of a
// Type 3 font are left out of the comparison one by one (`type3`). `layer`: the glyphs are drawn
// in optional content that is off (layout/optional_content.h) and all go.
struct ColourSegment {
    uint32_t firstGlyph;
    uint32_t rgb;
    bool test;
    bool layer;
};

struct HiddenScratch {
    // The page's paint records in paint order: a store of paintCapacity records, grown by doubling
    // from the page's first paint up to kMaxPaintRecordsPerPage and kept for the thread's later
    // pages; paintCount of them used.
    std::unique_ptr<PaintRecord[]> paints;
    uint32_t paintCapacity = 0, paintCount = 0;
    std::vector<ColourSegment> segments;
    // Per page-local font (Glyph::font): a Type 3 font, whose glyphs' procedures may paint in
    // colours of their own (not compared with their background).
    std::vector<uint8_t> type3;
    uint32_t paintCappedAt = UINT32_MAX;
    bool layers = false;  // some segment is a hidden layer
    // Lower bounds of the core of a tested glyph: its height on the page for glyphs turned 0 or 2,
    // its width on the page for glyphs turned 1 or 3 (infinity while the page has none).
    float coreHeight = std::numeric_limits<float>::infinity();
    float coreWidth = std::numeric_limits<float>::infinity();
    // MarkHiddenText's working storage; `cores`: the core of each glyph in the Fills' grid;
    // `cellCover` and `cellNear`: per cell, the marks of the Fills over it.
    std::vector<uint32_t> candidates, cellStart, cells, glyphHead, glyphNext, cellCover, cellNear;
    std::vector<HiddenBox> cores;
    std::vector<std::pair<uint32_t, uint32_t>> colours;
    std::vector<std::pair<uint32_t, HiddenReason>> hidden;

    void Clear() {
        paintCount = 0;
        segments.clear();
        type3.clear();
        paintCappedAt = UINT32_MAX;
        layers = false;
        coreHeight = coreWidth = std::numeric_limits<float>::infinity();
    }
};

// The calling thread's scratch (common/per_thread.h), made at its first use.
HiddenScratch& ThreadHiddenScratch();

// Flags the hidden glyphs of `page` from what `scratch` recorded of it (see above).
void MarkHiddenText(PageData& page, HiddenScratch& scratch);

// Frees the calling thread's scratch (a one-shot conversion, once its pages are read).
void ReleaseHiddenScratch();

} // namespace RayoPdf::Layout
