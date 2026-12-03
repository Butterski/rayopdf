// SPDX-License-Identifier: Apache-2.0
// Internal links (--internal-links=keep, layout/convert.h InternalLinks): a GoTo link annotation
// whose destination is a converted page becomes a link to an anchor at the block the destination
// points to. Each block a link leads to gets the id `p<page>-<n>`: the page it starts on
// (PageData::number) and its place among the blocks that start on that page, counted from 1. The
// writer (layout/markdown_writer.h WriteSettings::anchors) puts `<a id="pN-K"></a>` at the start of
// that block, and the link's words become `[text](#pN-K)`.
#pragma once

#include "layout/convert.h"
#include "layout/page.h"
#include "layout/semantics.h"

#include <cstdint>
#include <vector>

namespace RayoPdf::Layout {

// A block internal links lead to: its index in BlockList::blocks, and its id's page number
// (PageData::number of the page it starts on) and ordinal.
struct BlockAnchor {
    uint32_t block = 0, page = 0, ordinal = 0;
};

// Box tests (a target's block boxes on its page) the links of one document may take; past it the
// links left stay text and ConvertReport::limitHits counts one.
constexpr uint64_t kAnchorTests = uint64_t(1) << 24;

// Anchors the GoTo links of `links` (one list a page of `pages`, resolved by ResolveLinkTargets:
// PageLink::page, left and top) at the blocks of `list` they lead to, and adds each such link to its
// page as a link area to `#pN-K` (its URI appended to PageData::text) after the page's URI link
// areas, which win where they overlap, within kMaxLinksPerPage. The blocks a link may lead to
// (candidates) are those with lines, but comments, footnotes, images not written and tables
// without a part; their boxes are BlockBoxes'. A link whose page is not converted stays text. On
// its page, a destination without a point leads to the first candidate that starts there. With a
// point (`top`, and `left` when known): among the candidates' boxes on that page whose top is at
// most 3 points above it, and whose sides are within 3 points of `left` when known, the highest
// box's block (the first in block order of equal tops); without one, the same without `left`.
// When neither finds one, the first candidate that starts on the next converted page, else none.
// `anchors` (replaced) receives the blocks anchored, by block, one entry each.
void AnchorInternalLinks(std::vector<PageData>& pages, const BlockList& list,
                         const std::vector<std::vector<PageLink>>& links, std::vector<BlockAnchor>& anchors,
                         ConvertReport& report);

} // namespace RayoPdf::Layout
