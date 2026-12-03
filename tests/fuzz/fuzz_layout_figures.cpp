// SPDX-License-Identifier: Apache-2.0
// libFuzzer target: vector figures written as images (--figures=png, layout/figure_render.h). The
// input is the content of a page that also holds a fixed captioned plot (ticks, a curve, labels in
// a Type 3 font whose glyph procedure is the input again), with an ExtGState and a Form XObject
// that draws the input. The page is interpreted, its lines built and its figures added; each
// figure, and one over the whole page, is painted (PaintFigure) and written as a PNG into memory
// (RenderFigure).
#include "../pdf_builder.h"

#include "image/image.h"
#include "layout/convert.h"
#include "layout/figure_render.h"
#include "layout/interpreter.h"
#include "layout/lines.h"
#include "text/font.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

// A PNG made in memory.
class MemorySink final : public RayoPdf::Image::Sink {
public:
    bool Open(const char*) override {
        bytes.clear();
        return true;
    }
    bool Append(const uint8_t* data, size_t size) override {
        bytes.append(reinterpret_cast<const char*>(data), size);
        return true;
    }
    bool Patch(uint64_t offset, const uint8_t* data, size_t size) override {
        if (offset > bytes.size() || size > bytes.size() - offset) return false;
        std::memcpy(&bytes[static_cast<size_t>(offset)], data, size);
        return true;
    }
    std::string bytes;
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace RayoPdf;
    const std::string input(reinterpret_cast<const char*>(data), size);
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    const int form = b.Reserve();
    const int glyph = b.AddStream("", "1000 0 0 0 800 800 d1 " + input);
    const int type3 = b.Add("<< /Type /Font /Subtype /Type3 /FontBBox [0 0 800 800] /FontMatrix [0.001 0 0 0.001 0 0] "
                            "/CharProcs << /one " + std::to_string(glyph) + " 0 R >> /Encoding << /Differences [49 /one] >> "
                            "/FirstChar 49 /LastChar 49 /Widths [1000] >>");
    const std::string resources =
        "<< /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> /F2 " + std::to_string(type3) +
        " 0 R >> /ExtGState << /G1 << /ca 0.5 /CA 0.25 /LW 3 >> >> /XObject << /X1 " + std::to_string(form) + " 0 R >> >>";
    b.Set(form, "<< /Type /XObject /Subtype /Form /BBox [0 0 612 792] /Resources " + resources + " /Length " +
                    std::to_string(input.size()) + " >>\nstream\n" + input + "\nendstream");
    std::string content = "0 G 1 w 100 400 m 400 400 l S 100 400 m 100 600 l S\n";
    for (int i = 1; i <= 10; ++i) {
        const std::string x = std::to_string(100 + 30 * i), y = std::to_string(400 + 20 * i);
        content += x + " 396 m " + x + " 400 l S 96 " + y + " m 100 " + y + " l S\n";
    }
    content += "100 500 m 160 580 l 220 520 l 280 580 l 340 520 l 400 580 l S\n"
               "BT /F2 8 Tf 127 384 Td (1) Tj 57 0 Td (11) Tj ET\n"
               "BT /F1 10 Tf 100 360 Td (Figure 1: A plot.) Tj ET\n"
               "q /G1 gs /X1 Do Q\n";
    content += input;
    const int contents = b.AddStream("", content);
    const int page = b.Add("<< /Type /Page /Parent " + std::to_string(pages) + " 0 R /MediaBox [0 0 612 792] /Resources " +
                           resources + " /Contents " + std::to_string(contents) + " 0 R >>");
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    const std::string pdf = b.Build(catalog);
    std::unique_ptr<Document> document;
    if (Document::Open(pdf, "", document) != OpenStatus::Ok) return 0;
    std::vector<Layout::PageData> pageData(1);
    {
        Text::FontCache fonts(*document);
        Layout::PageStats stats;
        Layout::InterpretPage(*document, fonts, 0, Layout::AnnotationMode::All, nullptr, pageData[0], stats);
    }
    Layout::BuildLines(pageData[0]);
    Layout::ConvertReport report;
    Layout::AddFigureImages(pageData, false, nullptr, report);
    Layout::PageData& p = pageData[0];
    Layout::ImageBox whole;
    whole.x0 = 0, whole.y0 = 0, whole.x1 = 612, whole.y1 = 792;
    whole.figure = true;
    p.images.push_back(whole);
    MemorySink sink;
    for (const Layout::ImageBox& image : p.images) {
        if (!image.figure) continue;
        Layout::OcrCanvas canvas;
        Layout::ColourPlanes colour;
        Layout::PaintFigure(*document, p, image, canvas, colour);
        Image::Encoded encoded;
        Layout::RenderFigure(*document, p, image, encoded, &sink);
    }
    return 0;
}
