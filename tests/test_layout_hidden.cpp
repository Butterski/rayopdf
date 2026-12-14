// SPDX-License-Identifier: Apache-2.0
// Core tests of text a reader cannot see (src/layout/hidden.cpp, --hidden-text): text in the colour
// of what lies under it and text under an opaque rectangle painted after it are left out and
// counted in drop mode (the default); look-alikes stay (strokes, curves, shadings, images,
// translucent paint, Type 3 glyphs, annotations, OCR text layers, clips that are no rectangle,
// shaded table rows, edges, copies of visible text); what optional content that is off draws is
// left out too (marked content, membership dictionaries, forms, images, annotations); keep mode
// reads all of it as 1.3 did. PDFs are built in memory (tests/pdf_builder.h). Exit codes
// 3050-3079, 3091 and 3092.
#include "check.h"
#include "pdf_builder.h"

#include "layout/convert.h"
#include "layout/interpreter.h"
#include "layout/ocr.h"
#include "layout/optional_content.h"
#include "pdf/document.h"
#include "text/font.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

using namespace RayoPdf;
using namespace RayoPdf::Layout;
using RayoPdf::Test::PdfBuilder;

namespace {

bool Has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

// A line of Helvetica 12 at (x, y) showing `text` (a PDF string's bytes).
std::string Text(double x, double y, const std::string& text) {
    return "BT /F1 12 Tf " + std::to_string(x) + " " + std::to_string(y) + " Td (" + text + ") Tj ET\n";
}

// A visible line above the content of every page, so that no page is without text.
const std::string kVisible = Text(72, 740, "Visible line of text");

// One page (US Letter) showing kVisible and then `content`, with `resources` added to the page's
// /Resources (Helvetica is /F1), `annots` as its /Annots entries and `catalog` added to the
// catalog; objects the caller adds to `b` first (Add returns their numbers) are referenced by
// number.
struct HiddenDoc {
    PdfBuilder b;
    std::string Build(const std::string& content, const std::string& resources = "", const std::string& annots = "",
                      const std::string& catalogExtra = "") {
        const int catalog = b.Reserve();
        const int pages = b.Reserve();
        const int stream = b.AddFlateStream("", kVisible + content);
        const int page =
            b.Add("<< /Type /Page /Parent " + std::to_string(pages) +
                  " 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont "
                  "/Helvetica >> >> " +
                  resources + " >> /Contents " + std::to_string(stream) + " 0 R" +
                  (annots.empty() ? std::string() : " /Annots [" + annots + "]") + " >>");
        b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R " + catalogExtra + " >>");
        b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
        return b.Build(catalog);
    }
};

std::string Page(const std::string& content, const std::string& resources = "") {
    return HiddenDoc().Build(content, resources);
}

// The conversion of `pdf` in `mode` and `format`; the report in `out` when given.
std::string Convert(const std::string& pdf, HiddenTextMode mode = HiddenTextMode::Drop, ConvertReport* out = nullptr,
                    OutputFormat format = OutputFormat::Markdown) {
    std::unique_ptr<Document> document;
    RAYOPDF_CHECK(Document::Open(pdf, "", document) == OpenStatus::Ok, 3091);
    ConvertOptions options;
    options.hiddenText = mode;
    options.format = format;
    options.ocr.mode = OcrMode::Off;
    std::string md;
    ConvertReport report;
    Layout::Convert(*document, options, md, report);
    if (out) *out = report;
    if (std::getenv("RAYOPDF_TEST_VERBOSE")) std::fprintf(stderr, "---\n%s", md.c_str());
    return md;
}

// Drop mode keeps `kept` and the visible line, and leaves out `dropped` (none when empty).
bool Reads(const std::string& pdf, const std::string& kept, const std::string& dropped = "") {
    const std::string md = Convert(pdf);
    return Has(md, "Visible line of text") && (kept.empty() || Has(md, kept)) && (dropped.empty() || !Has(md, dropped));
}

// Every page of the tests that drop text, with the text they drop: keep mode reads it.
struct Dropping {
    std::string pdf, text;
    int code = 3069;  // the keep check's code
};
std::vector<Dropping> dropping;

// 3050, 3068: white text on bare paper.
void TestWhiteOnPaper() {
    const std::string pdf = Page("1 g\n" + Text(72, 650, "Hidden words"));
    ConvertReport report;
    const std::string md = Convert(pdf, HiddenTextMode::Drop, &report);
    RAYOPDF_CHECK(Has(md, "Visible line of text") && !Has(md, "Hidden") && report.hiddenBackground == 11 &&
                      report.hiddenCovered == 0 && report.hiddenLayer == 0,
                  3050);
    // The report's counters and the page's one run: the space between the words is no glyph of it.
    const std::string json = Convert(pdf, HiddenTextMode::Drop, nullptr, OutputFormat::Json);
    RAYOPDF_CHECK(report.hiddenTextReported && Has(json, ",\"hidden\":[{\"reason\":\"background\",\"box\":[") &&
                      Has(json, "],\"glyphs\":11}]") && !Has(json, "Hidden words"),
                  3068);
    dropping.push_back({pdf, "Hidden words"});
}

// 3051, 3052: white on an opaque black rectangle stays; text in the colour of the rectangle under
// it does not.
void TestColourOfFill() {
    RAYOPDF_CHECK(Reads(Page("0 g 60 640 300 30 re f\n1 g\n" + Text(72, 650, "White on black")), "White on black"),
                  3051);
    const std::string same = Page("0.2 0.4 0.6 rg 60 640 300 30 re f\n" + Text(72, 650, "Same colour"));
    ConvertReport report;
    const std::string md = Convert(same, HiddenTextMode::Drop, &report);
    RAYOPDF_CHECK(!Has(md, "Same colour") && report.hiddenBackground == 10, 3052);
    dropping.push_back({same, "Same colour"});
}

// 3053-3055: black text under an opaque white rectangle painted after it is covered; the same
// rectangle at /ca 0.5, or over half the glyphs only, leaves it.
void TestCovered() {
    const std::string covered = Page(Text(72, 650, "Covered words") + "1 g 60 640 300 30 re f\n");
    ConvertReport report;
    const std::string md = Convert(covered, HiddenTextMode::Drop, &report);
    RAYOPDF_CHECK(!Has(md, "Covered") && report.hiddenCovered == 12 && report.hiddenBackground == 0, 3053);
    dropping.push_back({covered, "Covered words"});
    RAYOPDF_CHECK(Reads(Page(Text(72, 650, "Under glass") + "/GS1 gs 1 g 60 640 300 30 re f\n",
                             "/ExtGState << /GS1 << /ca 0.5 >> >>"),
                        "Under glass"),
                  3054);
    RAYOPDF_CHECK(Reads(Page(Text(72, 650, "Half covered") + "1 g 60 653 300 30 re f\n"), "Half covered"), 3055);
}

// 3056-3058: a filled QED box beside the text and a 3-point bar through it, text filled white and
// stroked black (render mode 2), and white text on a black rounded rectangle all stay.
void TestLookAlikes() {
    RAYOPDF_CHECK(Reads(Page(Text(72, 650, "Proof ends here") + "0 g 200 648 8 8 re f 72 651 100 3 re f\n"),
                        "Proof ends here"),
                  3056);
    RAYOPDF_CHECK(Reads(Page("2 Tr 1 g 0 G\n" + Text(72, 650, "Outlined text")), "Outlined text"), 3057);
    const std::string rounded = "0 g 60 645 m 60 642 62 640 65 640 c 355 640 l 358 640 360 642 360 645 c 360 665 l "
                                "360 668 358 670 355 670 c 65 670 l 62 670 60 668 60 665 c h f\n";
    RAYOPDF_CHECK(Reads(Page(rounded + "1 g\n" + Text(72, 650, "On a rounded box")), "On a rounded box"), 3058);
}

// 3059, 3060: white text over a shading painted under a rectangular clip, and over an image.
void TestShadingAndImage() {
    const std::string shading = "/Shading << /Sh0 << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [60 0 360 0] "
                                "/Function << /FunctionType 2 /Domain [0 1] /C0 [0 0 0] /C1 [0 0 0.5] /N 1 >> >> >>";
    RAYOPDF_CHECK(
        Reads(Page("q 60 640 300 30 re W n /Sh0 sh Q\n1 g\n" + Text(72, 650, "On a shading"), shading), "On a shading"),
        3059);
    HiddenDoc doc;
    const int image = doc.b.AddStream("/Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace /DeviceGray "
                                      "/BitsPerComponent 8",
                                      std::string(4, '\x10'));
    const std::string pdf = doc.Build("q 300 0 0 30 60 640 cm /Im1 Do Q\n1 g\n" + Text(72, 650, "On an image"),
                                      "/XObject << /Im1 " + std::to_string(image) + " 0 R >>");
    RAYOPDF_CHECK(Reads(pdf, "On an image"), 3060);
}

// 3061: black text under a white rectangle painted by a Form XObject run at /ca 0.5.
void TestTranslucentForm() {
    HiddenDoc doc;
    const int form = doc.b.AddStream("/Type /XObject /Subtype /Form /BBox [0 0 612 792]", "1 g 60 640 300 30 re f");
    const std::string pdf = doc.Build(Text(72, 650, "Under a form") + "q /GS1 gs /Fm1 Do Q\n",
                                      "/ExtGState << /GS1 << /ca 0.5 >> >> /XObject << /Fm1 " + std::to_string(form) +
                                          " 0 R >>");
    RAYOPDF_CHECK(Reads(pdf, "Under a form"), 3061);
}

// 3062: white glyphs of a Type 3 font (their glyph procedures paint them; the fill colour may not).
void TestType3() {
    HiddenDoc doc;
    const int glyph = doc.b.AddStream("", "600 0 0 0 500 700 d1 0 0 500 700 re f");
    const std::string font = "/T3 << /Type /Font /Subtype /Type3 /FontBBox [0 0 500 700] /FontMatrix [0.001 0 0 0.001 "
                             "0 0] /CharProcs << /A " +
                             std::to_string(glyph) +
                             " 0 R >> /Encoding << /Type /Encoding /Differences [65 /A] >> /FirstChar 65 /LastChar 65 "
                             "/Widths [600] /Resources << >> >>";
    // The page by hand: the font goes into /Font beside /F1, which HiddenDoc::Build closes.
    const int catalog = doc.b.Reserve();
    const int pages = doc.b.Reserve();
    const int stream = doc.b.AddFlateStream("", kVisible + "1 g BT /T3 12 Tf 72 650 Td (AAAA) Tj ET\n");
    const int page = doc.b.Add("<< /Type /Page /Parent " + std::to_string(pages) +
                               " 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 "
                               "/BaseFont /Helvetica >> " +
                               font + " >> >> /Contents " + std::to_string(stream) + " 0 R >>");
    doc.b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    doc.b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    RAYOPDF_CHECK(Reads(doc.b.Build(catalog), "AAAA"), 3062);
}

// 3063: a FreeText annotation's text over its own white appearance.
void TestFreeText() {
    HiddenDoc doc;
    const int appearance = doc.b.AddStream(
        "/Type /XObject /Subtype /Form /BBox [0 0 240 30] /Resources << /Font << /Helv << /Type /Font /Subtype /Type1 "
        "/BaseFont /Helvetica >> >> >>",
        "1 g 0 0 240 30 re f 0 g BT /Helv 10 Tf 4 10 Td (Note on the page) Tj ET");
    const int annot = doc.b.Add("<< /Type /Annot /Subtype /FreeText /Rect [60 600 300 630] /Contents (Note on the page) "
                                "/DA (/Helv 10 Tf 0 g) /AP << /N " +
                                std::to_string(appearance) + " 0 R >> >>");
    RAYOPDF_CHECK(Reads(doc.Build(Text(72, 650, "Body text"), "", std::to_string(annot) + " 0 R"), "Note on the page"),
                  3063);
}

// 3064: an OCR'd scan: an invisible text layer (render mode 3) and the page image drawn over it.
void TestTextLayer() {
    HiddenDoc doc;
    const int image = doc.b.AddStream("/Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace /DeviceGray "
                                      "/BitsPerComponent 8",
                                      std::string(4, '\xF0'));
    const int catalog = doc.b.Reserve();
    const int pages = doc.b.Reserve();
    const int stream = doc.b.AddFlateStream(
        "", "3 Tr BT /F1 12 Tf 72 650 Td (Scanned words) Tj ET q 612 0 0 792 0 0 cm /Im1 Do Q");
    const int page = doc.b.Add("<< /Type /Page /Parent " + std::to_string(pages) +
                               " 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 "
                               "/BaseFont /Helvetica >> >> /XObject << /Im1 " +
                               std::to_string(image) + " 0 R >> >> /Contents " + std::to_string(stream) + " 0 R >>");
    doc.b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    doc.b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    RAYOPDF_CHECK(Has(Convert(doc.b.Build(catalog)), "Scanned words"), 3064);
}

// 3065: white text over a black rectangle painted under a circular clip.
void TestCircularClip() {
    // A circle of radius 60 around (165, 655) from four Béziers; the text lies inside its box.
    const std::string circle = "225 655 m 225 688 198 715 165 715 c 132 715 105 688 105 655 c 105 622 132 595 165 595 c "
                               "198 595 225 622 225 655 c h W n\n";
    RAYOPDF_CHECK(Reads(Page("q " + circle + "0 g 60 640 300 30 re f Q\n1 g\n" + Text(130, 650, "Clip")), "Clip"),
                  3065);
}

// 3066: table rows, each shaded after the text of the row above it.
void TestShadedRows() {
    std::string content;
    for (int row = 0; row < 4; ++row) {
        const double y = 700 - 30 * row;
        content += "0.9 g 60 " + std::to_string(y - 6) + " 300 24 re f 0 g\n" +
                   Text(72, y, "Row " + std::to_string(row + 1) + " value");
    }
    ConvertReport report;
    const std::string md = Convert(Page(content), HiddenTextMode::Drop, &report);
    RAYOPDF_CHECK(Has(md, "Row 1 value") && Has(md, "Row 2 value") && Has(md, "Row 3 value") && Has(md, "Row 4 value") &&
                      report.hiddenBackground + report.hiddenCovered == 0,
                  3066);
}

// 3092: copies of visible text stay: a white copy 0.3 points under black text on paper, and black
// text drawn again over the opaque white rectangle that covers its first copy.
void TestTwins() {
    ConvertReport report;
    const std::string white = Page("1 g\n" + Text(72.3, 649.7, "Twin words") + "0 g\n" + Text(72, 650, "Twin words"));
    const std::string md = Convert(white, HiddenTextMode::Drop, &report);
    const std::string keep = Convert(white, HiddenTextMode::Keep);
    ConvertReport covered;
    const std::string again = Convert(Page(Text(72, 650, "Drawn again") + "1 g 60 640 300 30 re f 0 g\n" +
                                           Text(72, 650, "Drawn again")),
                                      HiddenTextMode::Drop, &covered);
    RAYOPDF_CHECK(md == keep && Has(md, "Twin words") && report.hiddenBackground == 0 && Has(again, "Drawn again") &&
                      covered.hiddenCovered == 0,
                  3092);
}

// 3067: a white glyph on paper beside a black rectangle goes; one over the rectangle's edge stays.
void TestEdge() {
    const std::string pdf = Page("0 g 200 640 100 30 re f\n1 g\n" + Text(100, 650, "Q") + Text(196, 650, "Z"));
    ConvertReport report;
    const std::string md = Convert(pdf, HiddenTextMode::Drop, &report);
    RAYOPDF_CHECK(Has(md, "Z") && !Has(md, "Q") && report.hiddenBackground == 1, 3067);
    dropping.push_back({pdf, "Q"});
}

// A page with an optional content group /L1 (object `group`, named in /Properties with
// `properties`) and the configuration `config` (`%` stands for the group's reference) drawing
// `content` after the visible line. A content stream holds no references: a membership dictionary
// that names groups is named in /Properties too.
struct LayerDoc {
    HiddenDoc doc;
    int group = doc.b.Add("<< /Type /OCG /Name (Layer one) >>");
    std::string Ref() const { return std::to_string(group) + " 0 R"; }
    std::string Build(const std::string& content, std::string config, const std::string& resources = "",
                      const std::string& annots = "", const std::string& properties = "") {
        for (size_t at; (at = config.find('%')) != std::string::npos;) config.replace(at, 1, Ref());
        return doc.Build(content, "/Properties << /L1 " + Ref() + " " + properties + " >> " + resources, annots,
                         "/OCProperties << /OCGs [" + Ref() + "] /D << " + config + " >> >>");
    }
};

// 3070-3074: a marked-content sequence of a group that is off (in /OFF; not in /ON under
// /BaseState /OFF; a membership dictionary /AllOff of a group that is on; /VE [/Not g] of one)
// goes as a hidden layer; one that is on stays.
void TestLayers() {
    const std::string marked = "/OC /L1 BDC\n" + Text(72, 650, "Layer words") + "EMC\n";
    {
        LayerDoc layer;
        const std::string pdf = layer.Build(marked, "/OFF [%]");
        ConvertReport report;
        const std::string md = Convert(pdf, HiddenTextMode::Drop, &report);
        const std::string json = Convert(pdf, HiddenTextMode::Drop, nullptr, OutputFormat::Json);
        RAYOPDF_CHECK(!Has(md, "Layer") && Has(md, "Visible line of text") && report.hiddenLayer == 10 &&
                          Has(json, "{\"reason\":\"layer\",\"box\":[") && Has(json, "],\"glyphs\":10}]"),
                      3070);
        dropping.push_back({pdf, "Layer words", 3079});
    }
    {
        LayerDoc layer;
        RAYOPDF_CHECK(Reads(layer.Build(marked, "/ON [%]"), "Layer words"), 3071);
    }
    {
        LayerDoc layer;
        RAYOPDF_CHECK(Reads(layer.Build(marked, "/BaseState /OFF /ON [%]"), "Layer words"), 3072);
    }
    {
        LayerDoc layer;
        const std::string pdf =
            layer.Build("/OC /M1 BDC\n" + Text(72, 650, "Member words") + "EMC\n", "/ON [%]", "", "",
                        "/M1 << /Type /OCMD /OCGs [" + layer.Ref() + "] /P /AllOff >>");
        ConvertReport report;
        const std::string md = Convert(pdf, HiddenTextMode::Drop, &report);
        RAYOPDF_CHECK(!Has(md, "Member") && report.hiddenLayer == 11, 3073);
        dropping.push_back({pdf, "Member words", 3079});
    }
    {
        LayerDoc layer;
        const std::string pdf =
            layer.Build("/OC /M1 BDC\n" + Text(72, 650, "Negated words") + "EMC\n", "/ON [%]", "", "",
                        "/M1 << /Type /OCMD /VE [/Not " + layer.Ref() + "] >>");
        ConvertReport report;
        const std::string md = Convert(pdf, HiddenTextMode::Drop, &report);
        RAYOPDF_CHECK(!Has(md, "Negated") && report.hiddenLayer == 12, 3074);
        dropping.push_back({pdf, "Negated words", 3079});
    }
}

// 3075-3078: a Form XObject and an image XObject with /OC off, an annotation with /OC off, and a
// ruled table inside a sequence that is off draw nothing.
void TestLayerObjects() {
    {
        LayerDoc layer;
        const int form = layer.doc.b.AddStream("/Type /XObject /Subtype /Form /BBox [0 0 612 792] /OC " + layer.Ref() +
                                                   " /Resources << /Font << /F1 << /Type /Font /Subtype /Type1 "
                                                   "/BaseFont /Helvetica >> >> >>",
                                               Text(72, 650, "Form words"));
        const std::string pdf =
            layer.Build("/Fm1 Do\n", "/OFF [%]", "/XObject << /Fm1 " + std::to_string(form) + " 0 R >>");
        ConvertReport report;
        const std::string md = Convert(pdf, HiddenTextMode::Drop, &report);
        RAYOPDF_CHECK(!Has(md, "Form words") && report.hiddenLayer == 9, 3075);
        dropping.push_back({pdf, "Form words", 3079});
    }
    {
        LayerDoc layer;
        const int image = layer.doc.b.AddStream("/Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace "
                                                "/DeviceGray /BitsPerComponent 8 /OC " +
                                                    layer.Ref(),
                                                std::string(4, '\x40'));
        const std::string pdf = layer.Build("q 200 0 0 200 72 400 cm /Im1 Do Q\n", "/OFF [%]",
                                            "/XObject << /Im1 " + std::to_string(image) + " 0 R >>");
        std::unique_ptr<Document> document;
        RAYOPDF_CHECK(Document::Open(pdf, "", document) == OpenStatus::Ok, 3091);
        const OptionalContent oc = ReadOptionalContent(*document);
        Text::FontCache fonts(*document);
        PageData drop, keep;
        PageStats stats;
        InterpretPage(*document, fonts, 0, AnnotationMode::All, nullptr, drop, stats, HiddenTextMode::Drop, &oc);
        InterpretPage(*document, fonts, 0, AnnotationMode::All, nullptr, keep, stats, HiddenTextMode::Keep, &oc);
        RAYOPDF_CHECK(oc.present && drop.images.empty() && keep.images.size() == 1, 3076);
    }
    {
        LayerDoc layer;
        const int appearance = layer.doc.b.AddStream(
            "/Type /XObject /Subtype /Form /BBox [0 0 240 30] /Resources << /Font << /Helv << /Type /Font /Subtype "
            "/Type1 /BaseFont /Helvetica >> >> >>",
            "0 g BT /Helv 10 Tf 4 10 Td (Note in a layer) Tj ET");
        const int annot = layer.doc.b.Add("<< /Type /Annot /Subtype /FreeText /Rect [60 600 300 630] /OC " + layer.Ref() +
                                          " /Contents (Note in a layer) /DA (/Helv 10 Tf 0 g) /AP << /N " +
                                          std::to_string(appearance) + " 0 R >> >>");
        const std::string pdf = layer.Build(Text(72, 650, "Body text"), "/OFF [%]", "", std::to_string(annot) + " 0 R");
        RAYOPDF_CHECK(Reads(pdf, "Body text", "Note in a layer"), 3077);
        dropping.push_back({pdf, "Note in a layer", 3079});
    }
    {
        // A ruled 3 by 3 table of numbers.
        std::string table = "0 G 0.5 w\n";
        for (int k = 0; k <= 3; ++k) {
            table += "72 " + std::to_string(700 - 20 * k) + " m 372 " + std::to_string(700 - 20 * k) + " l S\n";
            table += std::to_string(72 + 100 * k) + " 700 m " + std::to_string(72 + 100 * k) + " 640 l S\n";
        }
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col)
                table += Text(80 + 100 * col, 686 - 20 * row, "c" + std::to_string(row) + std::to_string(col));
        LayerDoc on, off;
        ConvertReport shown, hidden;
        Convert(on.Build(table, "/ON [%]"), HiddenTextMode::Drop, &shown);
        const std::string pdf = off.Build("/OC /L1 BDC\n" + table + "EMC\n", "/OFF [%]");
        Convert(pdf, HiddenTextMode::Drop, &hidden);
        RAYOPDF_CHECK(shown.tables == 1 && hidden.tables == 0 && hidden.hiddenLayer == 27, 3078);
        dropping.push_back({pdf, "c11", 3079});
    }
}

// 3069, 3079: keep mode reads every page above as 1.3 did, and reports and writes nothing new.
void TestKeep() {
    for (const Dropping& page : dropping) {
        ConvertReport report;
        const std::string md = Convert(page.pdf, HiddenTextMode::Keep, &report);
        const std::string json = Convert(page.pdf, HiddenTextMode::Keep, nullptr, OutputFormat::Json);
        RAYOPDF_CHECK(Has(md, page.text) && !report.hiddenTextReported && report.hiddenBackground == 0 &&
                          report.hiddenCovered == 0 && report.hiddenLayer == 0 && !Has(json, "\"hidden\""),
                      page.code);
    }
}

} // namespace

int main() {
    TestWhiteOnPaper();
    TestColourOfFill();
    TestCovered();
    TestLookAlikes();
    TestShadingAndImage();
    TestTranslucentForm();
    TestType3();
    TestFreeText();
    TestTextLayer();
    TestCircularClip();
    TestShadedRows();
    TestEdge();
    TestTwins();
    TestLayers();
    TestLayerObjects();
    TestKeep();
    std::puts("layout hidden text: all checks passed");
    return 0;
}
