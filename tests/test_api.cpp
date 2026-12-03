// SPDX-License-Identifier: Apache-2.0
// Core tests of src/api, the C++ API of include/rayopdf/rayopdf.h (codes 1950-1999), and the
// --annotations flag (2626).
#include "check.h"
#include "pdf_builder.h"
#include "test_files.h"
#include "api/flags.h"
#include "common/file.h"
#include "rayopdf/rayopdf.h"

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

} // namespace

int main() {
    TestMarkdown();
    TestJson();
    TestFailures();
    TestReport();
    TestUnwritableImages();
    TestAnnotationsFlag();
    return 0;
}
