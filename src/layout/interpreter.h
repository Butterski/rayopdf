// SPDX-License-Identifier: Apache-2.0
// The content-stream interpreter (algorithms §2, roadmap D4 step 2): one page's content and the
// Form XObjects it draws, read into the page model of page.h. Text positions follow ISO 32000-1
// §9.4.4 (algorithms §2.3); marked content follows §14.6 (ActualText, without control characters,
// replaces the glyphs it encloses, Artifact spans are flagged, MCIDs kept on glyphs and images with
// the stream they count in, the page's or a Form XObject's); paths become shapes for rulings, quote
// bars and vector bullets.
//
// Hostile input: q/Q nesting is capped at kMaxStateDepth, Form XObjects at kMaxFormDepth (a deeper
// form is skipped) with a cycle check, and every page has an operator and a glyph budget. Past the
// operator budget only text and state operators run, to the end of the streams open: paths,
// painting, images and forms are skipped, so the text after a heavy drawing stays. The glyph
// budget ends the page. Each of these, and marked content past kMaxMarkStreams, sets
// PageData::limitHit. A broken operand skips its operator; a stream that cannot be decoded or
// interpreted fully counts as a content error.
//
// After the content, the page's annotations (§12.5) in /Annots order: link annotations with a URI
// action become link areas (and, for the JSON output, the page's PageLink list also takes GoTo links);
// with AnnotationMode::All the text of form fields (widgets: not
// pushbuttons or signatures) and FreeText annotations is drawn as glyphs after the content's, as a
// viewer shows it on screen (not Hidden or NoView). An appearance (/AP /N, a state dictionary's
// stream through /AS) is placed on /Rect (§12.5.5) from the state the content left reset, and
// records glyphs only: what it paints or places is no part of the page's drawing. A font its
// resources lack comes from the form's /DR. A check box or radio button is one glyph, ☑ or ☐, over
// its box. A text or choice field without an appearance, or every one when the form sets
// /NeedAppearances, is drawn from its /V in the font and size of its /DA (else Helvetica) when the
// value is WinAnsi text; a password field is never drawn. A comb field's glyphs carry its value as
// one text. Annotations drawn, field parents and field values are capped; past
// kMaxAnnotationsPerPage the page counts a limit hit. With AnnotationMode::All markup annotations
// (Highlight, Underline, StrikeOut, Squiggly, Text and FreeText; not Hidden or NoView) are also
// kept as data (PageData::markups): at most kMaxMarkupsPerPage, kMaxMarkupBoxes quads each, their
// /Contents cut at kMaxMarkupTextBytes.
//
// With HiddenTextMode::Drop the page's paints and the fill colour of its glyphs are recorded and,
// once its annotations are read, its hidden text is flagged (layout/hidden.h): the fill colour
// operators g, rg, k, cs, sc and scn, the opacity of /ca, /BM and /SMask and the shape of the clip
// are followed for it. Keep mode reads the file as 1.3 did.
#pragma once

#include "layout/page.h"
#include "pdf/document.h"
#include "text/font.h"

#include <string>
#include <string_view>
#include <vector>

namespace RayoPdf::Layout {

constexpr int kMaxStateDepth = 256;
constexpr int kMaxFormDepth = 40;
constexpr uint32_t kMaxOperatorsPerPage = 4u << 20;
constexpr uint32_t kMaxGlyphsPerPage = 1u << 19;
constexpr uint32_t kMaxShapesPerPage = 1u << 16;
constexpr uint32_t kMaxLinksPerPage = 1u << 14;
constexpr uint32_t kMaxAnnotationsPerPage = 1u << 12;  // widgets and FreeText annotations drawn
constexpr int kMaxFieldDepth = 32;                     // /Parent hops of a field's inherited entries
constexpr size_t kMaxFieldValueBytes = 4096;           // a field value drawn
constexpr uint32_t kMaxMarkupsPerPage = 1u << 12;      // markup annotations kept
constexpr uint32_t kMaxMarkupBoxes = 1024;             // quads of one markup annotation
constexpr size_t kMaxMarkupTextBytes = 65536;          // a markup annotation's /Contents kept
constexpr size_t kMaxInlineImageBytes = size_t(64) << 20;  // inline image sources kept per page
constexpr uint32_t kMaxRulingsPerPage = 1u << 16;
constexpr uint32_t kMaxPiecesPerPath = 4096;  // straight axis-aligned pieces kept of one path
// Forms with marked content of their own per page (PageData::markStreams); MCIDs in further forms
// are dropped (-1) and the page counts a limit hit (a structure tree is then not trusted).
constexpr size_t kMaxMarkStreams = 254;
constexpr uint8_t kNoMarkStream = 255;

// One glyph as glyph-shape recovery (layout/ocr_glyphs.h) needs it: its font, code and placement.
struct GlyphUse {
    uint32_t glyph = 0;               // index in PageData::glyphs
    uint32_t text = 0;                // its Glyph::text when emitted (ActualText moves it)
    const Text::Font* font = nullptr;
    uint32_t code = 0;
    uint8_t bytes = 1;                // the code's length in the string
    float matrix[6] = {};             // text space at size 1 to the upright page (Trm)
};

struct OptionalContent;  // layout/optional_content.h

// Counters of one page for ConvertReport.
struct PageStats {
    uint64_t glyphs = 0;    // shown codes of the content
    uint64_t unmapped = 0;  // codes with no Unicode text
    uint64_t guessed = 0;   // codes whose Unicode text is a guess
    // The same of the annotations drawn (AnnotationMode::All), apart: the page's text quality is
    // its content's.
    uint64_t annotationGlyphs = 0, annotationUnmapped = 0, annotationGuessed = 0;
    // When set (glyph-shape recovery interprets a page again), every glyph kept on the page.
    std::vector<GlyphUse>* uses = nullptr;
    // When set, called with the size of the page's content once it is read, before it is
    // interpreted (layout/convert.cpp starts its page threads by it).
    void (*contentRead)(void* context, size_t bytes) = nullptr;
    void* contentContext = nullptr;
};

// Interprets page `index` (0-based) of `document` into `page` (cleared first), with its
// annotations as `annotations` asks. `links` (the JSON output's or internal links', else null),
// cleared first, also gets the page's link annotations, URI and GoTo (none when `annotations` is
// None). `hidden` Drop flags the page's hidden text (the conversion's mode), with `oc` the
// document's optional content when it has any (read in drop mode only); glyph-shape recovery,
// figures and tests read pages with Keep. `oneShot` (ConvertOptions::oneShot): the process ends
// with the conversion.
void InterpretPage(const Document& document, Text::FontCache& fonts, int index, AnnotationMode annotations,
                   std::vector<PageLink>* links, PageData& page, PageStats& stats,
                   HiddenTextMode hidden = HiddenTextMode::Keep, const OptionalContent* oc = nullptr,
                   bool oneShot = false);

// The pages the GoTo links of `links` (one list a page) lead to, through the document's
// destinations (an explicit destination, or one named in the catalog's /Dests or /Names /Dests;
// pdf/trees.h), and the point the destination shows on that page (PageLink::left, top).
void ResolveLinkTargets(const Document& document, std::vector<std::vector<PageLink>>& links);

// The document outline (§12.3.3), depth-first, at most kMaxOutlineEntries entries. `targets` also
// resolves each item's destination (its /Dest, or the /D of a GoTo action: an explicit
// destination, or one named in the catalog's /Dests or /Names /Dests; pdf/trees.h) to its page.
constexpr int kMaxOutlineEntries = 20000;
void ReadOutline(const Document& document, std::vector<OutlineEntry>& out, bool targets = false);

// A PDF text string (§7.9.2.2: UTF-16BE or UTF-8 with a byte order mark, else PDFDocEncoding)
// appended to `out` as UTF-8.
void AppendTextString(std::string_view bytes, std::string& out);

} // namespace RayoPdf::Layout
