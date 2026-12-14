// SPDX-License-Identifier: Apache-2.0
// Core tests of src/api, the C++ API of include/rayopdf/rayopdf.h (codes 1950-1999), the
// --annotations (2626) and --hidden-text (3090) flags, and the values of the flags for the
// command line's hints (3120-3121).
#include "check.h"
#include "pdf_builder.h"
#include "test_files.h"
#include "api/flags.h"
#include "common/file.h"
#include "rayopdf/rayopdf.h"

#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <string>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using namespace RayoPdf;

const std::string& OnePagePdf() {
    static const std::string pdf = Test::OnePage("BT /F1 12 Tf 72 700 Td (Hello from the API) Tj ET");
    return pdf;
}

void TestMarkdown() {
    std::string out;
    const Api::Result result = Api::ConvertMemory(OnePagePdf(), Api::Options(), out);
    RAYOPDF_CHECK(result.status == Api::Status::Ok && result.pages == 1 &&
                      out.find("Hello from the API") != std::string::npos,
                  1950);
}

void TestJson() {
    Api::Options options;
    options.format = Api::Format::Json;
    std::string out;
    const Api::Result result = Api::ConvertMemory(OnePagePdf(), options, out);
    RAYOPDF_CHECK(result.status == Api::Status::Ok && out.compare(0, 12, "{\"rayopdf\":\"") == 0 &&
                      out.find("Hello from the API") != std::string::npos,
                  1951);
    // The JSON output's lines and words (an output format's check: code from 2650-2699).
    options.jsonDetail = Api::JsonDetail::Words;
    Api::ConvertMemory(OnePagePdf(), options, out);
    RAYOPDF_CHECK(out.find("\"lines\":[{\"page\":1,\"box\":[") != std::string::npos &&
                      out.find("\"text\":\"Hello\"") != std::string::npos,
                  2655);
    // Plain text (an output format's check: code from 2650-2699).
    options = Api::Options();
    options.format = Api::Format::Text;
    Api::ConvertMemory(OnePagePdf(), options, out);
    RAYOPDF_CHECK(out == "Hello from the API\n", 2673);
}

void TestFailures() {
    std::string out = "left over";
    Api::Result result = Api::ConvertMemory("not a pdf", Api::Options(), out);
    RAYOPDF_CHECK(result.status == Api::Status::Corrupt && !result.error.empty() && out.empty(), 1952);
    result = Api::ConvertFile("no-such-folder/missing.pdf", Api::Options(), out);
    RAYOPDF_CHECK(result.status == Api::Status::Unreadable && !result.error.empty() && out.empty(), 1953);
}

void TestReport() {
    std::string out;
    const Api::Result result = Api::ConvertMemory(OnePagePdf(), Api::Options(), out);
    RAYOPDF_CHECK(result.report.compare(0, 22, "{\"pages_without_text\":") == 0 && result.report.back() == '}' &&
                      result.report.find("\"glyphs\":") != std::string::npos,
                  1954);
}

void TestUnwritableImages() {
#ifndef _WIN32
    // An image folder whose parent cannot be made: status 12, and the output complete all the
    // same. chmod stops no write of root's (nor any on Windows).
    if (geteuid() == 0) return;
    std::string folder;
    RAYOPDF_CHECK(TestFiles::MakeTemporaryDirectory("rayopdf-api-", folder) && chmod(folder.c_str(), 0555) == 0,
                  1963);
    Api::Options options;
    options.imageDirectory = folder + "/missing/images";
    options.imageLinkPrefix = "images/";
    std::string out;
    const Api::Result result = Api::ConvertMemory(Test::PicturePage("Text above a picture"), options, out);
    RAYOPDF_CHECK(result.status == Api::Status::Unwritable && !result.error.empty(), 1963);
    RAYOPDF_CHECK(out.find("Text above a picture") != std::string::npos &&
                      out.find("not extracted") != std::string::npos,
                  1964);
    chmod(folder.c_str(), 0755);
    File::RemoveEmptyDirectory(folder);
#endif
}

// A page whose multiline text field has no appearance: its value is drawn from /V in the font
// and size of /DA (9.5 points).
std::string FieldPdf() {
    Test::PdfBuilder b;
    const int catalog = b.Reserve();
    const int pages = b.Reserve();
    const std::string helvetica = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>";
    const int field = b.Add("<< /Type /Annot /Subtype /Widget /FT /Tx /Ff 4096 /T (notes) "
                            "/V (First line\\rSecond line) /DA (/Helv 9.5 Tf 0 g) /Rect [72 560 300 680] >>");
    const int stream = b.AddFlateStream("", "BT /F1 12 Tf 72 700 Td (Notes:) Tj ET");
    const int page = b.Add("<< /Type /Page /Parent " + std::to_string(pages) +
                           " 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 " + helvetica +
                           " >> >> /Contents " + std::to_string(stream) + " 0 R /Annots [" + std::to_string(field) +
                           " 0 R] >>");
    b.Set(catalog, "<< /Type /Catalog /Pages " + std::to_string(pages) + " 0 R /AcroForm << /Fields [" +
                       std::to_string(field) + " 0 R] /DR << /Font << /Helv " + helvetica + " >> >> >> >>");
    b.Set(pages, "<< /Type /Pages /Kids [" + std::to_string(page) + " 0 R] /Count 1 >>");
    return b.Build(catalog);
}

void TestNumericLocale() {
    // An embedder's setlocale (GTK, Qt, Python's locale.setlocale(LC_ALL, "")) changes no number
    // the engine reads or writes: a field's synthesized value and the JSON boxes are the same
    // under a locale with a decimal comma. Skipped where no such locale is installed.
    const std::string pdf = FieldPdf();
    Api::Options options;
    options.format = Api::Format::Json;
    options.jsonDetail = Api::JsonDetail::Words;
    std::string expected;
    Api::ConvertMemory(pdf, options, expected);
    RAYOPDF_CHECK(expected.find("Second line") != std::string::npos, 1966);
    bool comma = false;
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "pl_PL.UTF-8"}) {
        if (std::setlocale(LC_NUMERIC, name) && std::localeconv()->decimal_point[0] == ',') {
            comma = true;
            break;
        }
    }
    if (!comma) {
        std::setlocale(LC_NUMERIC, "C");
        std::fputs("test_api: no locale with a decimal comma, check 1966 skipped\n", stderr);
        return;
    }
    std::string out;
    Api::ConvertMemory(pdf, options, out);
    std::setlocale(LC_NUMERIC, "C");
    RAYOPDF_CHECK(out == expected && out.find("Second line") != std::string::npos, 1966);
}

void TestAnnotationsFlag() {
    // --annotations=all|links|none, --no-annotations as none; anything else is invalid.
    Api::DocumentOptions options;
    std::string error;
    const auto parse = [&](const char* arg) { return Api::ParseDocumentFlag(arg, options, error); };
    using Layout::AnnotationMode;
    RAYOPDF_CHECK(options.convert.annotations == AnnotationMode::All && parse("--annotations=links") == Api::FlagStatus::Taken &&
                      options.convert.annotations == AnnotationMode::Links &&
                      parse("--no-annotations") == Api::FlagStatus::Taken &&
                      options.convert.annotations == AnnotationMode::None &&
                      parse("--annotations=all") == Api::FlagStatus::Taken &&
                      options.convert.annotations == AnnotationMode::All &&
                      parse("--annotations=some") == Api::FlagStatus::Invalid,
                  2626);
}

void TestHiddenTextFlag() {
    // --hidden-text=drop|keep, drop by default; anything else is invalid.
    Api::DocumentOptions options;
    std::string error;
    const auto parse = [&](const char* arg) { return Api::ParseDocumentFlag(arg, options, error); };
    using Layout::HiddenTextMode;
    RAYOPDF_CHECK(options.convert.hiddenText == HiddenTextMode::Drop && parse("--hidden-text=keep") == Api::FlagStatus::Taken &&
                      options.convert.hiddenText == HiddenTextMode::Keep &&
                      parse("--hidden-text=drop") == Api::FlagStatus::Taken &&
                      options.convert.hiddenText == HiddenTextMode::Drop &&
                      parse("--hidden-text=maybe") == Api::FlagStatus::Invalid &&
                      error.find("--hidden-text takes drop or keep") != std::string::npos,
                  3090);
}

void TestFlagValues() {
    // Every value FlagValues gives is taken, and the error of a bad value names each of them.
    for (const char* flag : {"--images", "--annotations", "--ocr", "--math", "--format", "--chunk-by", "--json-detail",
                             "--furniture", "--tables", "--quotes", "--small-caps", "--figure-text", "--figures",
                             "--internal-links", "--hidden-text"}) {
        Api::DocumentOptions options;
        std::string error;
        const std::vector<std::string_view> values = Api::FlagValues(flag);
        const Api::FlagStatus bad = Api::ParseDocumentFlag(std::string(flag) + "=", options, error);
        bool named = bad == Api::FlagStatus::Invalid && !values.empty();
        for (const std::string_view value : values) {
            std::string ignored;
            named = named && error.find(value) != std::string::npos &&
                    Api::ParseDocumentFlag(std::string(flag) + "=" + std::string(value), options, ignored) ==
                        Api::FlagStatus::Taken;
        }
        RAYOPDF_CHECK(named, 3120);
    }
    RAYOPDF_CHECK(Api::FlagValues("--pages").empty() && Api::FlagValues("--chunk-chars").empty(), 3121);
}

} // namespace

int main() {
    TestMarkdown();
    TestJson();
    TestFailures();
    TestReport();
    TestUnwritableImages();
    TestNumericLocale();
    TestAnnotationsFlag();
    TestHiddenTextFlag();
    TestFlagValues();
    return 0;
}
