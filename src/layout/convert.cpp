// SPDX-License-Identifier: Apache-2.0
#include "layout/convert.h"

#include "common/batch.h"
#include "layout/exact.h"
#include "layout/hidden.h"
#include "layout/interpreter.h"
#include "layout/metadata.h"
#include "layout/optional_content.h"
#include "layout/ocr.h"
#include "layout/page_pool.h"
#include "layout/pipeline.h"
#include "layout/structure.h"
#include "text/font.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace RayoPdf::Layout {

namespace {

// The threads for `pages` pages (ConvertOptions::pageWorkers): the CPUs are counted only for a
// document of several pages.
unsigned PageWorkers(unsigned asked, size_t pages) {
    if (pages < 2) return 1;
    if (asked == 0) asked = std::min(Batch::UsableCpus(), kDefaultPageWorkers);
    return Batch::WorkerCount(asked, pages);
}

// Internal links are written (InternalLinks::Keep): Markdown, JSON, chunks or HTML, not plain, with
// link annotations read.
bool Anchored(const ConvertOptions& options) {
    return options.internalLinks == InternalLinks::Keep && !options.plain && options.annotations != AnnotationMode::None &&
           (options.format == OutputFormat::Markdown || options.format == OutputFormat::Json ||
            options.format == OutputFormat::Chunks || options.format == OutputFormat::Html);
}

// What one conversion holds from its first stage to its last, in the order it is made (the
// pool's threads end before the pages they read go).
struct Conversion {
    explicit Conversion(const Document& document) : fonts(document) {}

    std::vector<PageData> pages;
    std::vector<PageTextQuality> quality;
    std::vector<PageRoute> routes;   // each page's OCR route (layout/ocr.h), unless OCR is off
    std::unique_ptr<PagePool> pool;  // one document's threads, from the first page-local phase to the last
    Text::FontCache fonts;
    std::vector<OutlineEntry> outline;
    Structure structure;
    // The JSON output's, and the GoTo links internal links anchor: a list a page (empty otherwise).
    std::vector<std::vector<PageLink>> links;
    // Drop mode: the optional content's default configuration (layout/optional_content.h).
    OptionalContent oc;
};

// A page just interpreted: its counters into its quality, and its OCR route. They read the page
// only, so the thread that interpreted the page takes them while the page is in its cache.
void Measure(const PageStats& stats, OcrMode ocr, size_t slot, Conversion& conversion) {
    PageTextQuality& quality = conversion.quality[slot];
    quality.glyphs = stats.glyphs;
    quality.unreliable = stats.unmapped + stats.guessed;
    if (ocr != OcrMode::Off) RoutePage(conversion.pages[slot], quality, ocr, conversion.routes[slot]);
}

// One page's counters into the report: the glyphs of its content and of its annotations.
void Tally(const PageStats& stats, ConvertReport& report) {
    report.glyphs += stats.glyphs + stats.annotationGlyphs;
    report.unmappedGlyphs += stats.unmapped + stats.annotationUnmapped;
    report.guessedGlyphs += stats.guessed + stats.annotationGuessed;
}

// When the page threads start. A thread is not free (its start, and the first touch of its
// buffers): a document of nearly empty pages was 47 % slower with three threads than with none
// (6 pages, 58 glyphs: 0.48 against 0.71 ms). So the calling thread starts one thread for every
// kPageThreadBytes of content it has read itself, as long as pages are left for them; pages too
// small for that are read by the calling thread alone. Measured over 27 documents of 4 to 39
// pages, fresh process on four cores: 146.0 ms in all with every thread started at once, 146.7
// at 16 KiB a thread, 151.4 at 32 KiB, 157.6 at 64 KiB; the small document 0.48 ms at each.
constexpr size_t kPageThreadBytes = 16 * 1024;

struct ThreadStart {
    PagePool* pool = nullptr;
    size_t pages = 0;  // of the round
    size_t slot = 0;   // the page the calling thread reads now
    size_t bytes = 0;  // the content the calling thread has read

    // PageStats::contentRead of the calling thread's pages.
    static void ContentRead(void* context, size_t bytes) {
        ThreadStart& start = *static_cast<ThreadStart*>(context);
        if (start.pool->Started() + 1 >= start.pool->Workers()) return;
        start.bytes += bytes;
        size_t threads = start.bytes / kPageThreadBytes;
        const size_t left = start.pages - start.slot - 1;  // pages after this one
        if (threads > left) threads = left;
        if (threads > start.pool->Started()) start.pool->Start(static_cast<unsigned>(threads));
    }
};

// Pages `first` (0-based) on into the pages of `conversion` (with their quality and OCR routes,
// and their counters into `report`), on the threads of its pool sharing the document and the fonts
// when the document allows it (Document::BeginShared): what a thread reads cannot depend on the
// others, unless the document says it might have, and then the pages are read again on this
// thread in page order (roadmap D4: the output never depends on the number of threads). True:
// read; false: left to the caller.
bool InterpretShared(const Document& document, const ConvertOptions& options, int first, Conversion& conversion,
                     ConvertReport& report) {
    if (!document.BeginShared()) return false;
    PagePool& pool = *conversion.pool;
    Text::FontCache& fonts = conversion.fonts;
    const size_t count = conversion.pages.size();
    std::vector<PageStats> stats(count);
    {
        std::vector<std::unique_ptr<Text::FontCache>> caches;  // workers 1 on; worker 0 uses `fonts`
        caches.reserve(pool.Workers() - 1);
        for (unsigned worker = 1; worker < pool.Workers(); ++worker) caches.emplace_back(new Text::FontCache(fonts));
        ThreadStart start;
        start.pool = &pool;
        start.pages = count;
        pool.Run(count, [&](unsigned worker, size_t slot) {
            if (!document.SharedIntact()) return;  // read again by the caller
            Text::FontCache& cache = worker == 0 ? fonts : *caches[worker - 1];
            if (worker == 0) {
                start.slot = slot;
                stats[slot].contentRead = &ThreadStart::ContentRead;
                stats[slot].contentContext = &start;
            }
            InterpretPage(document, cache, first + static_cast<int>(slot), options.annotations,
                          conversion.links.empty() ? nullptr : &conversion.links[slot], conversion.pages[slot],
                          stats[slot], options.hiddenText, &conversion.oc, options.oneShot);
            Measure(stats[slot], options.ocr.mode, slot, conversion);
        });
    }
    if (!document.EndShared()) {
        fonts.Clear();
        return false;
    }
    for (size_t slot = 0; slot < count; ++slot) Tally(stats[slot], report);
    return true;
}

// The end of a conversion. A process that converts this document only is about to end
// (ConvertOptions::oneShot): the conversion is not taken apart. Its threads stay waiting and its
// pages, fonts and structure allocated until the kernel takes the address space back whole.
void Finish(std::unique_ptr<Conversion>& conversion, const ConvertOptions& options) {
    if (options.oneShot) (void)conversion.release();
}

// The document's outline (with its targets for JSON) and structure tree for pages `first` to
// `last` (0-based), read while the pages' lines are built (DocumentRead, layout/pipeline.h).
struct DocumentParts {
    const Document* document;
    Conversion* conversion;
    int first;
    int last;
    bool structure;                // ConvertOptions::structure
    DocumentMetadata* metadata;    // the JSON or HTML output's, or null
    bool json;                     // the JSON output: outline targets and page labels too
    bool links;                    // the link lists exist (JSON, or internal links): their targets resolved
    std::vector<FormField>* fields;  // the JSON output's form fields (--annotations=all only), or null

    static bool Read(void* context) {
        const DocumentParts& parts = *static_cast<const DocumentParts*>(context);
        ReadOutline(*parts.document, parts.conversion->outline, parts.json);
        if (parts.links) ResolveLinkTargets(*parts.document, parts.conversion->links);
        if (parts.structure && parts.first <= parts.last)
            ReadStructure(*parts.document, parts.first, parts.last, parts.conversion->structure);
        if (parts.metadata) ReadMetadata(*parts.document, *parts.metadata);
        if (parts.json) ReadPageLabels(*parts.document, parts.first, parts.last, parts.metadata->labels);
        if (parts.fields) ReadFields(*parts.document, parts.first, parts.last, *parts.fields);
        return parts.document->Report().repaired;
    }
};

// The pages of `document` to Markdown (D4 steps 2-8); what it held is the caller's to end.
std::unique_ptr<Conversion> ConvertDocument(const Document& document, const ConvertOptions& options, std::string& markdown,
                                            ConvertReport& report) {
    markdown.clear();
    report = ConvertReport();
    report.hiddenTextReported = options.hiddenText == HiddenTextMode::Drop;
    const int count = document.PageCount();
    const int first = std::max(1, options.firstPage);
    const int last = options.lastPage <= 0 ? count : std::min(count, options.lastPage);
    std::unique_ptr<Conversion> conversion(new Conversion(document));
    std::vector<PageData>& pages = conversion->pages;
    std::vector<PageTextQuality>& quality = conversion->quality;
    std::unique_ptr<PagePool>& pool = conversion->pool;
    Text::FontCache& fonts = conversion->fonts;
    if (first <= last) {
        pages.resize(static_cast<size_t>(last - first + 1));
        quality.resize(pages.size());
        if (options.ocr.mode != OcrMode::Off) conversion->routes.resize(pages.size());
        if (options.format == OutputFormat::Json || Anchored(options)) conversion->links.resize(pages.size());
    }
    if (options.hiddenText == HiddenTextMode::Drop) conversion->oc = ReadOptionalContent(document);
    const unsigned workers = PageWorkers(options.pageWorkers, pages.size());
    if (workers > 1) {
        pool.reset(new PagePool(workers));
        // A count that was asked for starts its threads at once; the automatic count starts them
        // by the content read (ThreadStart).
        if (options.pageWorkers != 0) pool->Start(workers - 1);
    }
    if (!pool || !InterpretShared(document, options, first - 1, *conversion, report)) {
        for (int index = first - 1; index < last; ++index) {
            const size_t slot = static_cast<size_t>(index - (first - 1));
            PageStats stats;
            InterpretPage(document, fonts, index, options.annotations,
                          conversion->links.empty() ? nullptr : &conversion->links[slot], pages[slot], stats,
                          options.hiddenText, &conversion->oc, options.oneShot);
            Measure(stats, options.ocr.mode, slot, *conversion);
            Tally(stats, report);
        }
    }
    // The pages' content is read: its buffer and the hidden text's records (this thread's) go back
    // to the heap for what follows.
    if (options.oneShot) {
        Document::ReleasePageContent();
        ReleaseHiddenScratch();
    }
    report.pages = static_cast<int>(pages.size());
    RecognisePages(document, fonts, options.ocr, options.annotations, pages, quality, conversion->routes, report,
                   !options.imageDirectory.empty());
    // The fonts are done with once the pages are read and recognised (the glyphs hold their texts
    // and a page-local font number): in a process of its own their memory goes back to the heap
    // for the stages that follow.
    if (options.oneShot) fonts.Clear();
    ImageOutput images;
    images.document = &document;
    images.directory = options.imageDirectory;
    images.linkPrefix = options.imageLinkPrefix;
    images.pool = pool.get();
    images.pageWorkers = options.pageWorkers;
    images.figures = options.figures;
    // JSON, page markers, plain text, HTML tables, kept furniture, ASCII quotes, small capitals as
    // printed and figure text left out: what the writer writes instead of the default Markdown.
    const bool json = options.format == OutputFormat::Json;
    DocumentMetadata metadata;
    std::vector<FormField> fields;
    OutputSettings output;
    output.format = options.format;
    output.pageMarkers = options.pageMarkers;
    output.furniture = options.furniture;
    output.plain = options.plain;
    output.tables = options.tables;
    output.quotes = options.quotes;
    output.smallCaps = options.smallCaps;
    output.figureText = options.figureText;
    output.chunkChars = options.chunkChars;
    output.chunkOverlap = options.chunkOverlap;
    output.chunkBy = options.chunkBy;
    output.jsonDetail = options.jsonDetail;
    output.internalLinks = Anchored(options) ? InternalLinks::Keep : InternalLinks::Drop;
    output.features = options.features;
    output.metadata = &metadata;
    output.fields = &fields;
    output.links = &conversion->links;
    output.oneShot = options.oneShot;
    const bool html = options.format == OutputFormat::Html;
    // An XFA form whose fields are not read says so (the Markdown only; links-only reads as 1.1).
    output.xfa = options.format == OutputFormat::Markdown && options.annotations == AnnotationMode::All &&
                 first <= last && XfaForm(document, first - 1, last - 1);
    // Form fields with the annotations' text only: --annotations=links reads as 1.1 did.
    DocumentParts parts{&document, conversion.get(), first - 1, last - 1, options.structure,
                        json || html ? &metadata : nullptr, json, !conversion->links.empty(),
                        json && options.annotations == AnnotationMode::All ? &fields : nullptr};
    const DocumentRead read{&DocumentParts::Read, &parts};
    ConvertPages(pages, quality, conversion->outline, false, markdown, report, &images, &conversion->structure,
                 options.math, pool.get(), &read, &output);
    return conversion;
}

} // namespace

void Convert(const Document& document, const ConvertOptions& options, std::string& markdown, ConvertReport& report) {
    std::string_view source;
    ExactUse use = options.exact ? FindExactSource(document, source) : ExactUse::Off;
    if (use == ExactUse::Used) {
        const int count = document.PageCount();
        if (options.firstPage > 1 || (options.lastPage > 0 && options.lastPage < count)) use = ExactUse::Pages;
    }
    // JSON, page markers, plain text, HTML or pipe tables, kept furniture, ASCII quotes, small
    // capitals as printed, figure text left out and figures written as images need the pages'
    // layout.
    if (use == ExactUse::Used && (options.format != OutputFormat::Markdown || options.pageMarkers || options.plain ||
                                  options.tables != TableFormat::Auto || options.furniture == Furniture::Keep ||
                                  options.quotes == Quotes::Ascii || options.smallCaps == SmallCaps::Keep ||
                                  options.figureText == FigureText::Drop ||
                                  (options.figures != FigureFormat::None && !options.imageDirectory.empty())))
        use = ExactUse::Format;
    std::unique_ptr<Conversion> conversion;
    if (use == ExactUse::Used) {
        // The check converts the pages without writing images, running OCR or anchoring internal
        // links, with Unicode math; when the caller asked for none of these, that conversion is
        // also the fallback.
        ConvertOptions check = options;
        check.imageDirectory.clear();
        check.imageLinkPrefix.clear();
        check.ocr.mode = OcrMode::Off;
        check.math = MathMode::Unicode;
        check.internalLinks = InternalLinks::Drop;
        conversion = ConvertDocument(document, check, markdown, report);
        ExactMatch match;
        if (SourceMatchesPages(source, markdown, match)) {
            markdown.assign(source.data(), source.size());
        } else {
            use = ExactUse::Mismatch;
            if (!options.imageDirectory.empty() || options.ocr.mode != OcrMode::Off || options.math != MathMode::Unicode ||
                options.internalLinks == InternalLinks::Keep)
                conversion.reset();
        }
    }
    if (!conversion) conversion = ConvertDocument(document, options, markdown, report);
    report.exact = use;
    // Front matter (Markdown only), unless the payload written brings its own.
    if (options.frontMatter && options.format == OutputFormat::Markdown &&
        !(use == ExactUse::Used && markdown.compare(0, 4, "---\n") == 0)) {
        DocumentMetadata metadata;
        ReadMetadata(document, metadata);
        std::string front;
        AppendFrontMatter(metadata, report.pages, front);
        markdown.insert(0, front);
    }
    Finish(conversion, options);
}

} // namespace RayoPdf::Layout
