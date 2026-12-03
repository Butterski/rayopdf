// SPDX-License-Identifier: Apache-2.0
// Core tests of the C ABI of include/rayopdf/rayopdf_c.h (src/api/c/, codes 1955-1962 and
// 1965).
#include "check.h"
#include "pdf_builder.h"
#include "test_files.h"
#include "rayopdf/rayopdf_c.h"

#include <cstring>
#include <string>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using namespace RayoPdf;

const std::string& OnePagePdf() {
    static const std::string pdf = Test::OnePage("BT /F1 12 Tf 72 700 Td (Hello from the C ABI) Tj ET");
    return pdf;
}

void TestMarkdown() {
    rayopdf_output out;
    const int status = rayopdf_convert(OnePagePdf().data(), OnePagePdf().size(), nullptr, 0, &out);
    RAYOPDF_CHECK(status == 0 && out.status == 0 && out.pages == 1 && out.text != nullptr &&
                      std::strstr(out.text, "Hello from the C ABI") != nullptr &&
                      std::strlen(out.text) == out.text_size && out.error != nullptr && out.error[0] == '\0' &&
                      out.report != nullptr && out.report[0] == '{' && std::strlen(rayopdf_version()) >= 5,
                  1955);
    rayopdf_output_free(&out);
}

void TestJson() {
    const char* args[] = {"--format=json", "--workers=2"};
    rayopdf_output out;
    const int status = rayopdf_convert(OnePagePdf().data(), OnePagePdf().size(), args, 2, &out);
    RAYOPDF_CHECK(status == 0 && std::strncmp(out.text, "{\"rayopdf\":", 11) == 0 &&
                      std::strstr(out.text, "Hello from the C ABI") != nullptr,
                  1956);
    rayopdf_output_free(&out);
}

void TestUnknownFlag() {
    const char* args[] = {"--plain", "--bogus"};
    rayopdf_output out;
    const int status = rayopdf_convert(OnePagePdf().data(), OnePagePdf().size(), args, 2, &out);
    RAYOPDF_CHECK(status == 2 && out.status == 2 && std::strcmp(out.error, "unknown option: --bogus") == 0 &&
                      out.text != nullptr && out.text_size == 0,
                  1957);
    rayopdf_output_free(&out);
}

void TestCorrupt() {
    const char bytes[] = "not a pdf";
    rayopdf_output out;
    const int status = rayopdf_convert(bytes, sizeof bytes - 1, nullptr, 0, &out);
    RAYOPDF_CHECK(status == 10 && out.status == 10 && out.error[0] != '\0' && out.text_size == 0, 1958);
    rayopdf_output_free(&out);
}

void TestFreeTwice() {
    rayopdf_output out;
    rayopdf_convert(OnePagePdf().data(), OnePagePdf().size(), nullptr, 0, &out);
    rayopdf_output_free(&out);
    RAYOPDF_CHECK(out.text == nullptr && out.report == nullptr && out.error == nullptr && out.text_size == 0 &&
                      out.status == 0 && out.pages == 0,
                  1959);
    rayopdf_output_free(&out);  // a no-op: AddressSanitizer would report a double free
    rayopdf_output_free(nullptr);
}

void TestUnwritableImages() {
#ifndef _WIN32
    // As the C++ API's check 1963: status 12 with the output complete (POSIX, not as root).
    if (geteuid() == 0) return;
    std::string folder;
    if (!TestFiles::MakeTemporaryDirectory("rayopdf-capi-", folder) || chmod(folder.c_str(), 0555) != 0) {
        RAYOPDF_CHECK(false, 1965);
        return;
    }
    const std::string pdf = Test::PicturePage("Text above a picture");
    const std::string images = "--images=" + folder + "/missing/images";
    const char* args[] = {images.c_str()};
    rayopdf_output out;
    const int status = rayopdf_convert(pdf.data(), pdf.size(), args, 1, &out);
    RAYOPDF_CHECK(status == 12 && out.status == 12 && out.error[0] != '\0' &&
                      std::strstr(out.text, "Text above a picture") != nullptr &&
                      std::strstr(out.text, "not extracted") != nullptr && std::strlen(out.text) == out.text_size,
                  1965);
    rayopdf_output_free(&out);
    chmod(folder.c_str(), 0755);
    rmdir(folder.c_str());
#endif
}

void TestNullArguments() {
    // No input bytes are no null input: the null argument list is what is wrong.
    rayopdf_output out;
    const int status = rayopdf_convert(nullptr, 0, nullptr, 1, &out);
    RAYOPDF_CHECK(status == 2 && out.status == 2 && std::strcmp(out.error, "the arguments are null") == 0, 1960);
    rayopdf_output_free(&out);
}

void TestWindowsImageLinks() {
#ifdef _WIN32
    // --images=DIR with '\' links DIR's files with '/' (a URL path), the files still in DIR.
    std::string folder;
    RAYOPDF_CHECK(TestFiles::MakeTemporaryDirectory("rayopdf-capi-", folder), 1961);
    const std::string pdf = Test::PicturePage("Text above a picture");
    const std::string images = "--images=" + folder + "\\img";
    const char* args[] = {images.c_str()};
    rayopdf_output out;
    const int status = rayopdf_convert(pdf.data(), pdf.size(), args, 1, &out);
    const std::string text = status == 0 ? std::string(out.text, out.text_size) : std::string();
    rayopdf_output_free(&out);
    RAYOPDF_CHECK(status == 0 && text.find(folder + "/img/p1-1.png)") != std::string::npos &&
                      text.find('\\') == std::string::npos,
                  1961);
    RAYOPDF_CHECK(TestFiles::RemoveFile(folder + "\\img\\p1-1.png"), 1962);
    std::wstring wide;
    if (TestFiles::Widen(folder + "\\img", wide)) RemoveDirectoryW(wide.c_str());
    if (TestFiles::Widen(folder, wide)) RemoveDirectoryW(wide.c_str());
#endif
}

} // namespace

int main() {
    TestMarkdown();
    TestJson();
    TestUnknownFlag();
    TestCorrupt();
    TestFreeTwice();
    TestUnwritableImages();
    TestNullArguments();
    TestWindowsImageLinks();
    return 0;
}
