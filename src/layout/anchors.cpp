// SPDX-License-Identifier: Apache-2.0
#include "layout/anchors.h"

#include "layout/interpreter.h"
#include "layout/markdown_writer.h"

#include <cmath>
#include <string>

namespace RayoPdf::Layout {

namespace {

constexpr uint32_t kNone = UINT32_MAX;
constexpr float kAnchorSlack = 3;  // points a destination's point may lie outside its block's box

// A block a link may lead to: its index, the page (an index into the pages) it starts on and its
// ordinal among the candidates that start there.
struct Candidate {
    uint32_t block, page, ordinal;
};

// A candidate's box on one page.
struct Target {
    float x0, y0, x1, y1;
    uint32_t candidate;
};

bool IsCandidate(const std::vector<PageData>& pages, const BlockList& list, const Block& block) {
    if (block.count == 0) return false;
    switch (block.kind) {
    case BlockKind::Comment:
    case BlockKind::Footnote: return false;
    case BlockKind::Image: {
        const BlockLine& anchor = list.lines[block.first];
        const PageData& page = pages[anchor.page];
        return page.images[page.lines[anchor.line].first].state == ImageState::Written;
    }
    case BlockKind::Table:
        for (uint32_t bl = block.first; bl < block.first + block.count; ++bl)
            if (pages[list.lines[bl].page].lines[list.lines[bl].line].flags & kLineTableAnchor) return true;
        return false;
    default: return true;
    }
}

} // namespace

void AnchorInternalLinks(std::vector<PageData>& pages, const BlockList& list,
                         const std::vector<std::vector<PageLink>>& links, std::vector<BlockAnchor>& anchors,
                         ConvertReport& report) {
    anchors.clear();
    const size_t slots = pages.size();
    bool any = false;
    for (size_t s = 0; s < links.size() && s < slots && !any; ++s)
        for (const PageLink& link : links[s]) any = any || (link.uriLength == 0 && link.page > 0);
    if (!any) return;
    // The candidates in block order, the first to start on each page, and their boxes by page.
    std::vector<Candidate> candidates;
    std::vector<uint32_t> firstOn(slots, kNone), counts(slots, 0);
    std::vector<PageBox> boxes;
    std::vector<std::pair<uint32_t, Target>> found;  // page, box
    for (size_t b = 0; b < list.blocks.size(); ++b) {
        const Block& block = list.blocks[b];
        if (!IsCandidate(pages, list, block)) continue;
        const uint32_t start = list.lines[block.first].page;
        const uint32_t index = static_cast<uint32_t>(candidates.size());
        candidates.push_back(Candidate{static_cast<uint32_t>(b), start, ++counts[start]});
        if (firstOn[start] == kNone) firstOn[start] = index;
        BlockBoxes(pages, list, block, boxes);
        for (const PageBox& box : boxes) found.emplace_back(box.page, Target{box.x0, box.y0, box.x1, box.y1, index});
    }
    // The boxes grouped by page, each page's in block order: page p's are targets[begin[p], begin[p + 1]).
    std::vector<size_t> begin(slots + 1, 0);
    for (const auto& f : found) begin[f.first + 1]++;
    for (size_t p = 0; p < slots; ++p) begin[p + 1] += begin[p];
    std::vector<Target> targets(found.size());
    {
        std::vector<size_t> at(begin.begin(), begin.end() - 1);
        for (const auto& f : found) targets[at[f.first]++] = f.second;
    }
    std::vector<uint8_t> anchored(candidates.size(), 0);
    const int firstNumber = pages.front().number;
    uint64_t tests = 0;
    bool spent = false;
    std::string uri;
    for (size_t s = 0; s < links.size() && s < slots && !spent; ++s) {
        PageData& page = pages[s];
        for (const PageLink& link : links[s]) {
            if (link.uriLength != 0 || link.page <= 0) continue;
            if (page.links.size() >= kMaxLinksPerPage || page.text.size() >= (size_t(1) << 31)) break;
            const int64_t slot = int64_t(link.page) - firstNumber;
            if (slot < 0 || slot >= int64_t(slots) || pages[size_t(slot)].number != link.page) continue;
            const size_t t = static_cast<size_t>(slot);
            uint32_t hit = kNone;
            if (std::isnan(link.top)) {
                hit = firstOn[t];
            } else {
                const size_t n = begin[t + 1] - begin[t];
                const bool column = !std::isnan(link.left);
                if (n * (column ? 2 : 1) > kAnchorTests - tests) {
                    spent = true;
                    break;
                }
                tests += n * (column ? 2 : 1);
                for (int pass = column ? 0 : 1; pass < 2 && hit == kNone; ++pass) {
                    float best = -INFINITY;
                    for (size_t i = begin[t]; i < begin[t + 1]; ++i) {
                        const Target& box = targets[i];
                        if (!(box.y1 <= link.top + kAnchorSlack)) continue;
                        if (pass == 0 && !(box.x0 - kAnchorSlack <= link.left && link.left <= box.x1 + kAnchorSlack)) continue;
                        // Higher wins; of equal tops the first in block order.
                        if (box.y1 > best || (box.y1 == best && box.candidate < hit)) best = box.y1, hit = box.candidate;
                    }
                }
            }
            if (hit == kNone && t + 1 < slots) hit = firstOn[t + 1];
            if (hit == kNone) continue;
            const Candidate& target = candidates[hit];
            anchored[hit] = 1;
            uri = "#p" + std::to_string(pages[target.page].number) + "-" + std::to_string(target.ordinal);
            LinkArea area;
            area.x0 = link.x0, area.y0 = link.y0, area.x1 = link.x1, area.y1 = link.y1;
            area.uri = static_cast<uint32_t>(page.text.size());
            area.uriLength = static_cast<uint32_t>(uri.size());
            page.text += uri;
            page.links.push_back(area);
        }
    }
    if (spent) report.limitHits++;
    for (size_t c = 0; c < candidates.size(); ++c)
        if (anchored[c])
            anchors.push_back(BlockAnchor{candidates[c].block, static_cast<uint32_t>(pages[candidates[c].page].number),
                                          candidates[c].ordinal});
}

} // namespace RayoPdf::Layout
