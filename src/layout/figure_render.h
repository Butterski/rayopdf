// SPDX-License-Identifier: Apache-2.0
// Vector figures as images (--figures=png, roadmap D6): a captioned figure drawn with paths (a
// plot, a diagram) is written as a PNG beside the file's own images, painted from the page's
// content. Its region is a drawing of layout/figures.h (DrawingRegions) grown by the labels set
// around it (tick labels, axis titles; not a caption), padded by 2 points; it joins the page's
// images as an ImageBox with `figure` set, which PlaceImages names, writes and anchors as any
// other image.
//
// Painted at 150 dpi (lower for a large region) in the figure modes of layout/ocr_paint.h: paths
// in their colours with rectangle clips and constant alpha, images in gray, and the glyphs whose
// origin lies within two sizes of the region in black: through their outlines (TrueType, CFF,
// Type 1) or their procedures (Type 3); a font without a program in the file is not drawn. Not
// drawn: shadings and patterns (mid gray), soft masks, blend modes, non-rectangular clips (their
// bounding box clips), dashes, colour images (gray) and text colours.
//
// Bounded: kMaxFigurePixels a figure (its scale lowered to fit), kMaxFigurePagePixels a page,
// kMaxFigureDocumentPixels and kMaxFiguresPerDocument a document (further regions are not added,
// and limitHits counts once), and the painter's own bounds.
#pragma once

#include "image/image.h"
#include "layout/convert.h"
#include "layout/ocr_paint.h"
#include "layout/page.h"
#include "pdf/document.h"

#include <cstdint>
#include <vector>

namespace RayoPdf::Layout {

class PagePool;
struct BlockList;

constexpr float kFigureScale = 150.0f / 72.0f;                // 150 dpi
constexpr uint64_t kMaxFigurePixels = uint64_t(1) << 22;      // per figure; the scale is lowered to fit
constexpr uint32_t kMaxFigureSide = 8192;
constexpr uint64_t kMaxFigurePagePixels = uint64_t(1) << 24;
constexpr uint64_t kMaxFigureDocumentPixels = uint64_t(1) << 28;
constexpr uint32_t kMaxFiguresPerDocument = 1024;

// The canvas of a figure over x0..y1 (points): `scale` pixels per point (kFigureScale, lowered
// until the canvas holds at most kMaxFigurePixels and kMaxFigureSide a side) and its `w` x `h`
// pixels. False for an empty or non-finite region.
bool FigureCanvasSize(float x0, float y0, float x1, float y1, float& scale, uint32_t& w, uint32_t& h);

// Adds each page's figures to its images (after its other images; identities even, the file's
// odd). On a page whose structure tree is used (`tagged`), a figure takes the marked content most
// of its glyphs have, and a figure whose glyphs have none is not added. Pages on `pool`'s threads
// when there is one.
void AddFigureImages(std::vector<PageData>& pages, bool tagged, PagePool* pool, ConvertReport& report);

// The blocks of the figures PlaceImages wrote (or failed to) on pages whose structure tree is not
// used, added to `list` once the text's blocks stand (each with an anchor line appended to its
// page, outside page.order), so that the text's order and blocks are those without figures: before
// the caption below the figure (a line IsCaption reads, across the figure's columns), else after the
// caption above it, else before the first block below its top in its columns, else after the
// page's blocks; never between two list items or quoted blocks.
void PlaceFigureBlocks(std::vector<PageData>& pages, BlockList& list);

// Paints figure `figure` (an ImageBox AddFigureImages added) of `page` onto `canvas` (its size
// FigureCanvasSize's) and `colour`. False when the page's content cannot be read.
bool PaintFigure(const Document& document, const PageData& page, const ImageBox& figure, OcrCanvas& canvas,
                 ColourPlanes& colour);

// The figure as a PNG (gray, or RGB once a colour is painted), into `out` or `sink`.
Image::Status RenderFigure(const Document& document, const PageData& page, const ImageBox& figure,
                           Image::Encoded& out, Image::Sink* sink);

} // namespace RayoPdf::Layout
