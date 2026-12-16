// SPDX-License-Identifier: Apache-2.0
#include "layout/hidden.h"

#include "common/per_thread.h"

#include <algorithm>
#include <array>
#include <string_view>

namespace RayoPdf::Layout {

namespace {

constexpr uint32_t kWhite = 0xFFFFFF;
constexpr uint16_t kUntested = kGlyphDropped | kGlyphClipped | kGlyphInvisible | kGlyphImage | kGlyphSpace;
constexpr uint32_t kCells = kHiddenGridSide * kHiddenGridSide;
constexpr uint32_t kNone = UINT32_MAX;

using Rect = HiddenBox;

bool Near(uint32_t a, uint32_t b) {
    for (int shift = 0; shift < 24; shift += 8) {
        const int d = static_cast<int>((a >> shift) & 0xFF) - static_cast<int>((b >> shift) & 0xFF);
        if (d > kHiddenColourTolerance || d < -kHiddenColourTolerance) return false;
    }
    return true;
}

bool Meets(const PaintRecord& r, const Rect& b) {
    return r.x0 < b.x1 && b.x0 < r.x1 && r.y0 < b.y1 && b.y0 < r.y1;
}

bool Holds(const PaintRecord& r, const Rect& c) {
    return r.x0 <= c.x0 && c.x1 <= r.x1 && r.y0 <= c.y0 && c.y1 <= r.y1;
}

// The cell (0 to kHiddenGridSide - 1) of coordinate `v` at `scale` cells a point.
uint32_t Cell(float v, float scale) {
    const float c = v * scale;
    if (!(c >= 0)) return 0;
    if (c >= static_cast<float>(kHiddenGridSide)) return kHiddenGridSide - 1;
    return static_cast<uint32_t>(c);
}

// A glyph's box and core on the upright page; false when the box is not finite.
bool BoxCore(const Glyph& g, Rect& box, Rect& core) {
    const float w = g.u1 - g.u0, h = g.vt - g.vb;
    box = Rect{g.u0, g.vb, g.u1, g.vt};
    core = Rect{g.u0 + 0.1f * w, g.vb + 0.2f * h, g.u1 - 0.1f * w, g.vt - 0.2f * h};
    if (g.dir != 0) {
        RectFromFrame(g.dir, box.x0, box.y0, box.x1, box.y1);
        RectFromFrame(g.dir, core.x0, core.y0, core.x1, core.y1);
    }
    return box.x0 <= box.x1 && box.y0 <= box.y1;  // finite
}

// A tested glyph's box and core on the upright page; false for a glyph that is not tested.
bool BoxAndCore(const Glyph& g, Rect& box, Rect& core) {
    if ((g.flags & kUntested) || !(g.size >= 1.0f)) return false;
    return BoxCore(g, box, core);
}

// The grid of the records: each cell lists the records whose cell ranges include it, in paint
// order. Built only for a background a short scan back did not find.
class RecordGrid {
public:
    RecordGrid(HiddenScratch& s, float sx, float sy) : s_(s), paints_(s.paints.get()), sx_(sx), sy_(sy) {}

    // False past kMaxHiddenGridEntries entries.
    bool Build() {
        std::vector<uint32_t>& start = s_.cellStart;
        start.assign(kCells + 1, 0);
        uint64_t total = 0;
        for (uint32_t j = 0; j < s_.paintCount; ++j) {
            const PaintRecord& r = paints_[j];
            const uint32_t cx0 = Cell(r.x0, sx_), cx1 = Cell(r.x1, sx_), cy0 = Cell(r.y0, sy_), cy1 = Cell(r.y1, sy_);
            total += uint64_t(cx1 - cx0 + 1) * (cy1 - cy0 + 1);
            if (total > kMaxHiddenGridEntries) return false;
            for (uint32_t y = cy0; y <= cy1; ++y)
                for (uint32_t x = cx0; x <= cx1; ++x) start[y * kHiddenGridSide + x + 1]++;
        }
        for (uint32_t k = 0; k < kCells; ++k) start[k + 1] += start[k];
        s_.cells.resize(start[kCells]);
        std::array<uint32_t, kCells> next;
        std::copy(start.begin(), start.end() - 1, next.begin());
        for (uint32_t j = 0; j < s_.paintCount; ++j) {
            const PaintRecord& r = paints_[j];
            const uint32_t cx0 = Cell(r.x0, sx_), cx1 = Cell(r.x1, sx_), cy0 = Cell(r.y0, sy_), cy1 = Cell(r.y1, sy_);
            for (uint32_t y = cy0; y <= cy1; ++y)
                for (uint32_t x = cx0; x <= cx1; ++x) s_.cells[next[y * kHiddenGridSide + x]++] = j;
        }
        return true;
    }

    // The last record of [0, before) that meets `box`; -1 for none.
    int64_t LastMeeting(uint32_t before, const Rect& box) const {
        int64_t best = -1;
        const uint32_t cx0 = Cell(box.x0, sx_), cx1 = Cell(box.x1, sx_), cy0 = Cell(box.y0, sy_), cy1 = Cell(box.y1, sy_);
        for (uint32_t y = cy0; y <= cy1; ++y) {
            for (uint32_t x = cx0; x <= cx1; ++x) {
                const uint32_t* const cells = s_.cells.data();
                const uint32_t* first = cells + s_.cellStart[y * kHiddenGridSide + x];
                const uint32_t* at = std::lower_bound(first, cells + s_.cellStart[y * kHiddenGridSide + x + 1], before);
                while (at != first) {
                    --at;
                    if (static_cast<int64_t>(*at) <= best) break;
                    if (Meets(paints_[*at], box)) {
                        best = *at;
                        break;
                    }
                }
            }
        }
        return best;
    }

private:
    HiddenScratch& s_;
    const PaintRecord* paints_;
    float sx_, sy_;
};

// The glyph's text, none when it points past the page's text.
std::string_view TextOf(std::string_view text, const Glyph& g) {
    return g.text <= text.size() ? text.substr(g.text, g.textLength) : std::string_view();
}

// The glyph's box on the upright page.
Rect BoxOf(const Glyph& g) {
    Rect box{g.u0, g.vb, g.u1, g.vt};
    if (g.dir != 0) RectFromFrame(g.dir, box.x0, box.y0, box.x1, box.y1);
    return box;
}

// The hidden glyphs of `hidden` that have a visible twin (a glyph that stays, of the same text,
// each centre within the other's box) stay, and leave `hidden`: their text shows. Writers draw
// such copies for bold, emboss and knockout effects, and the duplicate rule of the lines reads
// them as 1.3 did. Only pages with hidden glyphs pay for it: their glyphs that stay with a centre
// in the hidden glyphs' union go into a grid of their centres, which each hidden glyph reads over
// its box.
void KeepTwins(PageData& page, uint32_t count, std::vector<std::pair<uint32_t, HiddenReason>>& hidden,
               HiddenScratch& s) {
    constexpr float kInfinity = std::numeric_limits<float>::infinity();
    Rect u{kInfinity, kInfinity, -kInfinity, -kInfinity};
    for (const auto& entry : hidden) {
        const Rect box = BoxOf(page.glyphs[entry.first]);
        u.x0 = std::min(u.x0, box.x0), u.y0 = std::min(u.y0, box.y0);
        u.x1 = std::max(u.x1, box.x1), u.y1 = std::max(u.y1, box.y1);
    }
    const float sx = page.width > 0 ? static_cast<float>(kHiddenGridSide) / page.width : 0.0f;
    const float sy = page.height > 0 ? static_cast<float>(kHiddenGridSide) / page.height : 0.0f;
    std::vector<uint32_t>& head = s.glyphHead;  // the last glyph of a cell, kNone for none
    std::vector<uint32_t>& next = s.glyphNext;  // the glyph before in its cell
    if (head.size() != kCells) head.assign(kCells, kNone);
    if (next.size() < count) next.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        const Glyph& g = page.glyphs[i];
        if (g.flags & (kGlyphDropped | kGlyphClipped | kGlyphInvisible | kGlyphImage | kGlyphSpace)) continue;
        const Rect box = BoxOf(g);
        const float cx = (box.x0 + box.x1) / 2, cy = (box.y0 + box.y1) / 2;
        if (!(cx >= u.x0 && cx <= u.x1 && cy >= u.y0 && cy <= u.y1)) continue;
        const uint32_t cell = Cell(cy, sy) * kHiddenGridSide + Cell(cx, sx);
        next[i] = head[cell];
        head[cell] = i;
    }
    const std::string_view text(page.text);
    size_t kept = 0;
    for (const auto& entry : hidden) {
        Glyph& g = page.glyphs[entry.first];
        const Rect box = BoxOf(g);
        const float cx = (box.x0 + box.x1) / 2, cy = (box.y0 + box.y1) / 2;
        const std::string_view own = TextOf(text, g);
        bool twin = false;
        const uint32_t cx0 = Cell(box.x0, sx), cx1 = Cell(box.x1, sx), cy0 = Cell(box.y0, sy), cy1 = Cell(box.y1, sy);
        for (uint32_t y = cy0; !twin && y <= cy1; ++y) {
            for (uint32_t x = cx0; !twin && x <= cx1; ++x) {
                for (uint32_t j = head[y * kHiddenGridSide + x]; !twin && j != kNone; j = next[j]) {
                    const Glyph& other = page.glyphs[j];
                    const Rect b = BoxOf(other);
                    const float ox = (b.x0 + b.x1) / 2, oy = (b.y0 + b.y1) / 2;
                    twin = ox >= box.x0 && ox <= box.x1 && oy >= box.y0 && oy <= box.y1 && cx >= b.x0 && cx <= b.x1 &&
                           cy >= b.y0 && cy <= b.y1 && TextOf(text, other) == own;
                }
            }
        }
        if (twin)
            g.flags &= static_cast<uint16_t>(~kGlyphDropped);
        else
            hidden[kept++] = entry;
    }
    hidden.resize(kept);
    for (uint32_t y = Cell(u.y0, sy), y1 = Cell(u.y1, sy); y <= y1; ++y)
        std::fill_n(head.begin() + y * kHiddenGridSide + Cell(u.x0, sx), Cell(u.x1, sx) - Cell(u.x0, sx) + 1, kNone);
}

// Counts the glyphs of `hidden` (glyph, reason) by reason and makes their runs, in glyph order. A
// run goes on over glyphs that are not tested (the spaces between hidden words) and ends at a
// tested glyph that stays.
void CountRuns(PageData& page, std::vector<std::pair<uint32_t, HiddenReason>>& hidden) {
    if (hidden.empty()) return;
    std::sort(hidden.begin(), hidden.end());
    std::vector<HiddenRun>& runs = page.hiddenRuns;
    uint32_t last = kNone;  // the last glyph of the last run
    for (const auto& [i, reason] : hidden) {
        (reason == HiddenReason::Background ? page.hiddenBackground
         : reason == HiddenReason::Covered  ? page.hiddenCovered
                                            : page.hiddenLayer)++;
        const Glyph& g = page.glyphs[i];
        Rect box{g.u0, g.vb, g.u1, g.vt};
        if (g.dir != 0) RectFromFrame(g.dir, box.x0, box.y0, box.x1, box.y1);
        bool join = last != kNone && !runs.empty() && runs.back().reason == reason;
        for (uint32_t k = last + 1; join && k < i; ++k) {
            Rect gapBox, gapCore;
            join = !BoxAndCore(page.glyphs[k], gapBox, gapCore);
        }
        if (join) {
            HiddenRun& run = runs.back();
            run.x0 = std::min(run.x0, box.x0), run.y0 = std::min(run.y0, box.y0);
            run.x1 = std::max(run.x1, box.x1), run.y1 = std::max(run.y1, box.y1);
            run.glyphs++;
            last = i;
        } else if (runs.size() < kMaxHiddenRunsPerPage) {
            runs.push_back(HiddenRun{box.x0, box.y0, box.x1, box.y1, 1, reason});
            last = i;
        } else {
            last = kNone;
        }
    }
}

} // namespace

// Behind a pointer, made at a thread's first drop-mode page: as a thread_local object the scratch
// grew the static TLS block by 256 bytes, which moved the main thread's descriptor (after that
// block) so that the kernel's first write to its rseq area touched a page of its own: one page
// fault more for every fresh conversion, in keep mode too.
HiddenScratch& ThreadHiddenScratch() {
    std::unique_ptr<HiddenScratch>& scratch = PerThread<std::unique_ptr<HiddenScratch>>();
    if (!scratch) scratch.reset(new HiddenScratch());
    return *scratch;
}

void ReleaseHiddenScratch() {
    PerThread<std::unique_ptr<HiddenScratch>>().reset();
}

void MarkHiddenText(PageData& page, HiddenScratch& s) {
    // The content's glyphs: those annotations drew come after them, and are never tested.
    const uint32_t count = page.annotationEnd > page.annotationFirst ? page.annotationFirst
                                                                     : static_cast<uint32_t>(page.glyphs.size());
    const std::vector<ColourSegment>& segments = s.segments;
    if (count == 0 || segments.empty()) return;
    std::vector<std::pair<uint32_t, HiddenReason>>& hidden = s.hidden;
    hidden.clear();
    // Hidden layers first: every glyph of their segments goes; those a reader would see else count.
    for (size_t k = 0; s.layers && k < segments.size(); ++k) {
        if (!segments[k].layer) continue;
        const uint32_t end = std::min(k + 1 < segments.size() ? segments[k + 1].firstGlyph : count, count);
        for (uint32_t i = segments[k].firstGlyph; i < end; ++i) {
            Glyph& g = page.glyphs[i];
            if (g.flags & kGlyphDropped) continue;
            const bool shown = !(g.flags & kUntested);
            g.flags |= kGlyphDropped;
            if (shown) hidden.emplace_back(i, HiddenReason::Layer);
        }
    }
    const PaintRecord* paints = s.paints.get();
    const uint32_t paintCount = s.paintCount;
    // Colour segments compared with their background: near white (bare paper is white), or near the
    // colour of a Fill painted before one of their glyphs. The colours of the latter, each with the
    // end of its last segment, sorted (red first), so that a Fill finds the near ones by search.
    const auto segmentEnd = [&](size_t k) {
        return std::min({k + 1 < segments.size() ? segments[k + 1].firstGlyph : count, count, s.paintCappedAt});
    };
    bool white = false;
    std::vector<std::pair<uint32_t, uint32_t>>& colours = s.colours;
    colours.clear();
    for (size_t k = 0; k < segments.size(); ++k) {
        const ColourSegment& segment = segments[k];
        const uint32_t end = segmentEnd(k);
        if (!segment.test || segment.firstGlyph >= end) continue;
        if (Near(segment.rgb, kWhite))
            white = true;
        else
            colours.emplace_back(segment.rgb, end);
    }
    std::sort(colours.begin(), colours.end());
    size_t distinct = 0;  // the last end of each colour (sorted, it comes last)
    for (const auto& c : colours) {
        if (distinct > 0 && colours[distinct - 1].first == c.first)
            colours[distinct - 1].second = c.second;
        else
            colours[distinct++] = c;
    }
    colours.resize(distinct);
    // The Fills that may hold a core (lower and narrower ones hold none) and either cover glyphs
    // (painted after one: those before coverEnd) or are near the colour of glyphs painted after
    // them (kNearFill set; those before nearEnd), in paint order.
    constexpr uint32_t kNearFill = 0x80000000u;
    std::vector<uint32_t>& fills = s.candidates;
    fills.clear();
    uint32_t coverEnd = 0, nearEnd = 0;
    for (uint32_t j = 0; j < paintCount; ++j) {
        const PaintRecord& r = paints[j];
        if (r.kind != PaintKind::Fill || !(r.y1 - r.y0 >= s.coreHeight || r.x1 - r.x0 >= s.coreWidth)) continue;
        bool near = false;
        const uint32_t red = r.rgb >> 16;
        const uint32_t low = red > kHiddenColourTolerance ? (red - kHiddenColourTolerance) << 16 : 0;
        for (auto c = std::lower_bound(colours.begin(), colours.end(), std::make_pair(low, 0u));
             c != colours.end() && (c->first >> 16) <= red + kHiddenColourTolerance; ++c) {
            if (c->second > r.glyphMark && Near(c->first, r.rgb)) {
                near = true;
                nearEnd = std::max(nearEnd, c->second);
            }
        }
        if (r.glyphMark == 0 && !near) continue;
        if (r.glyphMark > 0) coverEnd = std::min(r.glyphMark, count);
        fills.push_back(near ? j | kNearFill : j);
    }
    if (!white && fills.empty()) {
        if (!hidden.empty()) KeepTwins(page, count, hidden, s);
        return CountRuns(page, hidden);
    }

    const float sx = page.width > 0 ? static_cast<float>(kHiddenGridSide) / page.width : 0.0f;
    const float sy = page.height > 0 ? static_cast<float>(kHiddenGridSide) / page.height : 0.0f;
    RecordGrid grid(s, sx, sy);
    bool built = false, failed = false;
    // The records painted before glyph `glyph`: those of [0, beforeOf(glyph)).
    const auto beforeOf = [&](uint32_t glyph) {
        return static_cast<uint32_t>(std::upper_bound(paints, paints + paintCount, glyph,
                                                      [](uint32_t g, const PaintRecord& r) { return g < r.glyphMark; }) -
                                     paints);
    };
    // The last record of [0, before) that meets `box`, -1 for none: scanned back, through the grid
    // past kHiddenScanSteps records.
    const auto lastMeeting = [&](uint32_t before, const Rect& box) -> int64_t {
        const uint32_t stop = before > kHiddenScanSteps ? before - kHiddenScanSteps : 0;
        for (uint32_t j = before; j > stop; --j)
            if (Meets(paints[j - 1], box)) return j - 1;
        if (stop == 0) return -1;
        if (!built && !failed) {
            built = grid.Build();
            failed = !built;
        }
        return built ? grid.LastMeeting(before, box) : -1;
    };
    // Whether a glyph of colour `rgb`, painted after the records of [0, before), matches its
    // background.
    const auto onBackground = [&](uint32_t before, uint32_t rgb, const Rect& box, const Rect& core) {
        const int64_t j = lastMeeting(before, box);
        if (failed) return false;
        if (j < 0) return Near(rgb, kWhite);
        const PaintRecord& r = paints[static_cast<size_t>(j)];
        return r.kind == PaintKind::Fill && Holds(r, core) && Near(rgb, r.rgb);
    };
    const auto type3 = [&](const Glyph& g) { return g.font < s.type3.size() && s.type3[g.font] != 0; };

    // Near white: every glyph is compared (bare paper is white).
    for (size_t k = 0; white && k < segments.size() && !failed; ++k) {
        const ColourSegment& segment = segments[k];
        if (!segment.test || !Near(segment.rgb, kWhite)) continue;
        const uint32_t end = segmentEnd(k);
        uint32_t before = beforeOf(segment.firstGlyph);
        for (uint32_t i = segment.firstGlyph; i < end && !failed; ++i) {
            while (before < paintCount && paints[before].glyphMark <= i) ++before;
            Glyph& g = page.glyphs[i];
            Rect box, core;
            if (!BoxAndCore(g, box, core) || type3(g)) continue;
            if (onBackground(before, segment.rgb, box, core)) {
                g.flags |= kGlyphDropped;
                hidden.emplace_back(i, HiddenReason::Background);
            }
        }
    }

    // Other colours and covers, from the Fills: the tested glyphs before glyphEnd in a grid of
    // their cores' centres, each Fill then reading the cells it spans.
    const uint32_t glyphEnd = std::max(coverEnd, nearEnd);
    if (glyphEnd > 0 && !failed && !fills.empty()) {
        // A core in a Fill has its centre in the Fills' union: glyphs whose centre is outside it
        // stay out of the grid.
        Rect u{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity(),
               -std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()};
        for (uint32_t entry : fills) {
            const PaintRecord& r = paints[entry & ~kNearFill];
            u.x0 = std::min(u.x0, r.x0), u.y0 = std::min(u.y0, r.y0), u.x1 = std::max(u.x1, r.x1), u.y1 = std::max(u.y1, r.y1);
        }
        // Per cell of the grid, what a glyph with its centre there must be to be dropped by a Fill
        // over the cell: below the latest mark of a covering Fill (`cover`, 0 for none), or from
        // the earliest mark of a near Fill (`nearFrom`, kNone for none) up to nearEnd. Other glyphs
        // stay out of the grid: no Fill can drop them. Both start empty and are left so.
        std::vector<uint32_t>& cover = s.cellCover;
        std::vector<uint32_t>& nearFrom = s.cellNear;
        if (cover.size() != kCells) cover.assign(kCells, 0), nearFrom.assign(kCells, kNone);
        for (uint32_t entry : fills) {
            const PaintRecord& f = paints[entry & ~kNearFill];
            const bool near = (entry & kNearFill) != 0;
            const uint32_t cx0 = Cell(f.x0, sx), cx1 = Cell(f.x1, sx), cy0 = Cell(f.y0, sy), cy1 = Cell(f.y1, sy);
            for (uint32_t y = cy0; y <= cy1; ++y) {
                for (uint32_t x = cx0; x <= cx1; ++x) {
                    const uint32_t c = y * kHiddenGridSide + x;
                    cover[c] = std::max(cover[c], f.glyphMark);
                    if (near) nearFrom[c] = std::min(nearFrom[c], f.glyphMark);
                }
            }
        }
        // The grid starts empty (every cell kNone) and is left so. Each glyph in it has its core in
        // `cores`, made NaN when a Fill drops the glyph, so that no Fill holds it again.
        std::vector<uint32_t>& head = s.glyphHead;  // the last glyph of a cell, kNone for none
        std::vector<uint32_t>& next = s.glyphNext;  // the glyph before in its cell
        std::vector<Rect>& cores = s.cores;
        if (head.size() != kCells) head.assign(kCells, kNone);
        if (next.size() < glyphEnd) next.resize(glyphEnd);
        if (cores.size() < glyphEnd) cores.resize(glyphEnd);
        for (uint32_t i = 0; i < glyphEnd; ++i) {
            const Glyph& g = page.glyphs[i];
            if ((g.flags & kUntested) || !(g.size >= 1.0f)) continue;
            float cx, cy;
            if (RAYOPDF_LIKELY(g.dir == 0))
                cx = (g.u0 + g.u1) / 2, cy = (g.vb + g.vt) / 2;
            else
                FromFrame(g.dir, (g.u0 + g.u1) / 2, (g.vb + g.vt) / 2, cx, cy);
            if (!(cx >= u.x0 && cx <= u.x1 && cy >= u.y0 && cy <= u.y1)) continue;
            const uint32_t cell = Cell(cy, sy) * kHiddenGridSide + Cell(cx, sx);
            if (i >= cover[cell] && (i < nearFrom[cell] || i >= nearEnd)) continue;
            Rect box;
            if (!BoxCore(g, box, cores[i])) continue;
            next[i] = head[cell];
            head[cell] = i;
        }
        // The segment of each glyph, for the colour tests: found by search, segments are few.
        const auto segmentOf = [&](uint32_t i) {
            return static_cast<size_t>(std::upper_bound(segments.begin(), segments.end(), i,
                                                        [](uint32_t g, const ColourSegment& c) { return g < c.firstGlyph; }) -
                                       segments.begin()) -
                   1;
        };
        const auto drop = [&](uint32_t i, HiddenReason reason) {
            page.glyphs[i].flags |= kGlyphDropped;
            cores[i].x0 = std::numeric_limits<float>::quiet_NaN();
            hidden.emplace_back(i, reason);
        };
        for (uint32_t entry : fills) {
            const PaintRecord& f = paints[entry & ~kNearFill];
            // The glyphs the Fill may drop: those painted before it (it covers them) and, near in
            // colour, those painted after it up to nearEnd.
            const uint32_t mark = f.glyphMark, colourEnd = (entry & kNearFill) != 0 ? nearEnd : 0;
            const uint32_t cx0 = Cell(f.x0, sx), cx1 = Cell(f.x1, sx), cy0 = Cell(f.y0, sy), cy1 = Cell(f.y1, sy);
            for (uint32_t y = cy0; y <= cy1 && !failed; ++y) {
                for (uint32_t x = cx0; x <= cx1 && !failed; ++x) {
                    for (uint32_t i = head[y * kHiddenGridSide + x]; i != kNone; i = next[i]) {
                        if ((i >= mark && i >= colourEnd) || !Holds(f, cores[i])) continue;
                        const Glyph& g = page.glyphs[i];
                        const ColourSegment& segment = segments[segmentOf(i)];
                        if (i < mark) {
                            // Background first: a covered glyph matching its background counts so.
                            const bool background = segment.test && i < s.paintCappedAt && !type3(g) &&
                                                    !Near(segment.rgb, kWhite) &&
                                                    onBackground(beforeOf(i), segment.rgb, BoxOf(g), cores[i]);
                            drop(i, background ? HiddenReason::Background : HiddenReason::Covered);
                        } else if (segment.test && i < s.paintCappedAt && !type3(g) && !Near(segment.rgb, kWhite) &&
                                   Near(segment.rgb, f.rgb) && onBackground(beforeOf(i), segment.rgb, BoxOf(g), cores[i])) {
                            drop(i, HiddenReason::Background);
                        }
                    }
                }
            }
        }
        for (uint32_t y = Cell(u.y0, sy), y1 = Cell(u.y1, sy); y <= y1; ++y) {
            const uint32_t first = y * kHiddenGridSide + Cell(u.x0, sx), n = Cell(u.x1, sx) - Cell(u.x0, sx) + 1;
            std::fill_n(head.begin() + first, n, kNone);
            std::fill_n(cover.begin() + first, n, 0);
            std::fill_n(nearFrom.begin() + first, n, kNone);
        }
    }
    // A hidden glyph with a visible twin stays: its text shows (KeepTwins).
    if (!hidden.empty()) KeepTwins(page, count, hidden, s);
    CountRuns(page, hidden);
}

} // namespace RayoPdf::Layout
