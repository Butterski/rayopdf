// SPDX-License-Identifier: Apache-2.0
// The rayopdf command line (roadmap D7).
//
//   rayopdf --convert IN.pdf OUT.md [options]      one document ("-" for standard input or output)
//   rayopdf --batch IN-FOLDER OUT-FOLDER [options] every *.pdf of a folder
//   rayopdf --serve --json [options]               answer JSON requests, one a line
//   rayopdf --inspect IN.pdf [--password=PW]       the document's structure as JSON
//   rayopdf --version | --help
//   rayopdf --bench IN.pdf TMPDIR N [options]      time N more conversions in one process (developer)
//   rayopdf --features edge-rows IN.pdf OUT.jsonl  write the edge-row model's features (developer)
//
// The options are those of the help (PrintHelp). On a terminal (common/terminal.h) the help has
// colour, a --convert or --batch that ran ends with one summary line on standard error, and the
// error of --convert, --inspect or a usage error is followed by a hint; --quiet leaves out the
// summary and the hints. Through a pipe, into a file or from a script nothing of that is written.
//
// IN.pdf "-" reads the PDF from standard input, to its end (--convert and --inspect; not --bench,
// which reads its input once a run). OUT.md "-" writes the Markdown to standard output. Images go
// to OUT-images/ beside OUT.md unless --images says otherwise (none with "-"). Exit codes: 0
// converted, 2 usage error, 3 unreadable input, 10 corrupt beyond repair, 11 password required,
// 12 unwritable output, 13 unsupported encryption. A batch exits with the code of its last failed
// document in input order. The batch modes' records and files never depend on the number of
// workers: documents are converted independently and records are written in input order.
// --convert (and --bench with --workers) reads the pages of a document of several pages on
// several threads instead, with the same output (layout/convert.h). Each worker keeps its own OCR
// add-on process (started when a document first needs it), and the add-on answers the same
// request the same way, so OCR does not change that.

#include "api/convert.h"
#include "api/flags.h"
#include "common/batch.h"
#include "common/file.h"
#include "common/serve.h"
#include "common/terminal.h"
#include "common/thread.h"
#include "layout/convert.h"
#include "layout/ocr_client.h"
#include "pdf/document.h"
#include "pdf/inflate.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#ifndef RAYOPDF_VERSION
#define RAYOPDF_VERSION "0.0.0"
#endif

namespace {

using namespace RayoPdf;

// Exit codes: 2 for a usage error; the others are the C++ API's Status values (rayopdf/rayopdf.h).
enum Exit : int {
    kExitUsage = 2,
};
constexpr int kExitOk = static_cast<int>(Api::Status::Ok);
constexpr int kExitUnreadable = static_cast<int>(Api::Status::Unreadable);
constexpr int kExitUnwritable = static_cast<int>(Api::Status::Unwritable);

using Api::AppendField;
using Api::DocumentOptions;
using Api::FlagStatus;
using Api::ParseDocumentFlag;
using Api::ParsePage;

// A batch folder tree: at most this deep below the input folder, and at most this many PDFs.
constexpr int kMaxFolderDepth = 64;
constexpr size_t kMaxBatchFiles = size_t(1) << 20;

#ifdef _WIN32
constexpr bool kWindows = true;
#else
constexpr bool kWindows = false;
#endif

bool StartsWith(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
}

bool EndsWith(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

// The help, in three parts: the title, the synopsis (also printed without arguments) and the rest.
constexpr char kHelpTitle[] = "rayopdf " RAYOPDF_VERSION ": PDF to Markdown, JSON, chunks, HTML and text\n\n";
constexpr char kSynopsis[] = R"(Usage:
  rayopdf --convert IN.pdf OUT.md [options]      one document ("-" for standard
                                                 input or output)
  rayopdf --batch IN-FOLDER OUT-FOLDER [options] every *.pdf of a folder
  rayopdf --serve --json [options]               answer JSON requests, one a line
  rayopdf --inspect IN.pdf [--password=PW]       the document's structure as JSON
  rayopdf --version | --help
)";
constexpr char kHelpBody[] = R"(
Examples:
  rayopdf --convert paper.pdf paper.md
  rayopdf --convert paper.pdf - --images=none | less
  rayopdf --convert paper.pdf paper.html --format=html
  rayopdf --convert paper.pdf paper.json --format=json --json-detail=words
  rayopdf --batch pdfs/ markdown/ --recursive --report=records.jsonl

Output:
  --format=FORMAT     markdown (default), json, chunks, html, text, or inspect
                      (a page-by-page view of the layout as HTML)
  --images=DIR|none   where image files go (default: OUT-images/ beside OUT.md,
                      none for standard output; --batch and --serve take only
                      none)
  --figures=MODE      none (default), or png: each captioned vector figure as
                      a PNG image beside the other images (not with
                      --images=none)
  --json-detail=WHAT  json: blocks (default); lines: each block's lines too
                      (page, box, text); words: the lines with their words
  --chunk-chars=N     chunks: at most N bytes each (256 to 1000000, default
                      4000)
  --chunk-overlap=N   chunks: begin with up to N bytes of the one before
                      (default 0, at most half of --chunk-chars)
  --chunk-by=WHAT     chunks: size (default), or page to end one at each page
  --page-markers      write <!-- page N --> before each page's Markdown
  --front-matter      start with YAML front matter: title, author, dates, pages

Markdown style:
  --math=MODE         unicode (default), or latex ($...$ and $$...$$)
  --tables=MODE       auto (default: pipe tables, HTML where a cell spans),
                      html, pipe, or pipe-latex (pipe with % # & escaped)
  --plain             no emphasis, code spans or links; their text stays
  --furniture=MODE    drop (default) running headers, footers and page
                      numbers, or keep them
  --quotes=MODE       keep (default), or ascii for straight quotes
  --small-caps=MODE   lower (default), or keep capitals in small-caps headings
  --figure-text=MODE  keep (default), or drop the labels inside a figure
  --internal-links=MODE
                      drop (default), or keep links to places in the document

Reading the PDF:
  --pages=A-B         convert pages A to B ("A", "A-" and "-B" work too)
  --password=PW       the user or owner password of an encrypted PDF
  --hidden-text=MODE  drop (default) text a reader cannot see: the colour of
                      what is under it, covered, or in a hidden layer; keep it
  --annotations=MODE  all (default), links, or none (also --no-annotations)
  --hidden-text=MODE  drop (default): leave out text a reader cannot see (in
                      the colour of what is under it, covered by opaque
                      paint, or in a layer that is off); keep: read it
  --no-structure      ignore the structure tree of a tagged PDF
  --no-exact          convert the pages even when the PDF carries its RayoMD
                      source

Scanned pages (with the rayopdf-ocr add-on):
  --ocr=MODE          auto (default), off, or force (also replace an existing
                      invisible text layer)
  --ocr-addon=PATH    the add-on to run (default: $RAYOPDF_OCR, then beside
                      rayopdf, then on PATH)

Batch:
  --recursive         include subfolders, except hidden ones
  --skip-unchanged    keep outputs at least as new as their PDF

Running:
  --workers=N         1 to 64 threads; never changes the output (default: one
                      a CPU, at most 4 pages at once for --convert and 6
                      documents for --batch; 1 for --serve and --bench)
  --report[=FILE]     one JSON record a document (FILE only with --batch)
  --quiet             no summary line on a terminal and no hints after errors
  -h, --help          this help
  -V, --version       the version

For developers:
  --bench IN.pdf TMPDIR N [options]      time N more conversions in one process
  --features edge-rows IN.pdf OUT.jsonl  write the edge-row model's features

The --serve protocol and the --batch file names:
  https://github.com/Butterski/rayopdf/blob/v)" RAYOPDF_VERSION R"(/docs/guide/cli.md
Exit codes: 0 converted, 2 usage, 3 unreadable input, 10 corrupt beyond
repair, 11 password required, 12 unwritable output, 13 unsupported encryption.
)";

// Help text with colour: titles (a line at the margin that ends with ':') bold cyan, and option
// names (an indented line's first word that starts with '-', up to two spaces) bold.
std::string Styled(std::string_view text, const Terminal::TermStyle& style) {
    if (!style.colour) return std::string(text);
    std::string out;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        const std::string_view line = text.substr(at, end - at);
        if (!line.empty() && line[0] != ' ' && line.back() == ':') {
            out += Terminal::Paint(style, "1;36", line);
        } else if (StartsWith(line, "  -")) {
            const size_t name = std::min(line.find("  ", 2), line.size());
            out += "  ";
            out += Terminal::Paint(style, "1", line.substr(2, name - 2));
            out += line.substr(name);
        } else {
            out += line;
        }
        if (end < text.size()) out += '\n';
        at = end + 1;
    }
    return out;
}

void PrintHelp() {
    std::string help = kHelpTitle;
    help += kSynopsis;
    help += kHelpBody;
    std::fputs(Styled(help, Terminal::StyleFor(1)).c_str(), stdout);
}

// The options the help names ("--format", "--no-annotations", ...), for a mistyped one's hint.
std::vector<std::string_view> HelpOptionNames() {
    std::vector<std::string_view> names;
    for (const std::string_view text : {std::string_view(kSynopsis), std::string_view(kHelpBody)}) {
        for (size_t at = text.find("--"); at != std::string_view::npos; at = text.find("--", at + 2)) {
            if (at > 0 && (text[at - 1] == '-' || (text[at - 1] >= 'a' && text[at - 1] <= 'z'))) continue;
            size_t end = at + 2;
            while (end < text.size() && ((text[end] >= 'a' && text[end] <= 'z') || text[end] == '-')) ++end;
            const std::string_view name = text.substr(at, end - at);
            if (name.size() > 2 && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        }
    }
    return names;
}

const Terminal::TermStyle& ErrorStyle() {
    static const Terminal::TermStyle style = Terminal::StyleFor(2);
    return style;
}

void PrintError(const std::string& message) {
    File::WriteStandardError(Terminal::Paint(ErrorStyle(), "1;31", "rayopdf:") + " " + message + "\n");
}

// "rayopdf: hint: TEXT" after an error; nothing for an empty hint.
void PrintHint(std::string_view hint) {
    if (hint.empty()) return;
    File::WriteStandardError("rayopdf: " + Terminal::Paint(ErrorStyle(), "36", "hint:") + " " + std::string(hint) +
                             "\n");
}

// A usage error: its message, then `hint` when there is one, then where the options are.
int Usage(std::string_view message, std::string_view detail = {}, std::string_view hint = {}) {
    PrintError(std::string(message) + std::string(detail));
    PrintHint(hint);
    File::WriteStandardError("Try 'rayopdf --help'.\n");
    return kExitUsage;
}

// No arguments: the synopsis and where the options are.
int PrintSynopsis() {
    File::WriteStandardError(Styled(kSynopsis, ErrorStyle()) + "\nTry 'rayopdf --help' for every option.\n");
    return kExitUsage;
}

// The hint after the error of a document that did not convert (`code` and `error` as its record's;
// the messages are those of Api::ReadInput and Api::OpenDocument), "" when there is none.
std::string_view HintFor(int code, std::string_view error, bool passwordGiven) {
    switch (static_cast<Api::Status>(code)) {
        case Api::Status::Unreadable:
            if (StartsWith(error, "cannot open ")) {
                return "check the path; a relative path starts from the current folder";
            }
            if (EndsWith(error, " is not a regular file")) {
                return "give a file, not a folder; \"-\" reads standard input";
            }
            if (EndsWith(error, " is too large")) return "RayoPDF reads files of up to 4 GiB";
            if (StartsWith(error, "cannot read ")) return "check that you can read the file";
            return {};
        case Api::Status::Corrupt:
            if (EndsWith(error, " is not a PDF file")) {
                return "the file does not start like a PDF; it may be HTML or an image saved as .pdf";
            }
            if (EndsWith(error, " is corrupt beyond repair")) {
                return "the file is damaged past repair; a viewer that rebuilds files may still open it";
            }
            if (EndsWith(error, " exceeds a document limit")) {
                return "the file goes past one of RayoPDF's safety limits, as damaged and hostile files do";
            }
            return {};
        // Without --password the message already names it.
        case Api::Status::PasswordRequired: return passwordGiven ? "the password given does not open the file" : "";
        case Api::Status::Unwritable: return "check that the folder exists and that you can write to it";
        case Api::Status::UnsupportedEncryption:
            return "only the standard password encryption is supported; decrypt the file with another tool first";
        default: return {};
    }
}

// The hint of a usage error about `arg`: for an unknown option the nearest option of the help,
// its value kept; for a flag's bad value (`badValue`) the nearest value the flag takes.
std::string SuggestionHint(std::string_view arg, bool badValue) {
    const size_t equals = arg.find('=');
    const std::string_view name = arg.substr(0, equals);
    std::string suggestion;
    if (badValue) {
        if (equals == std::string_view::npos) return {};
        const std::string value = Terminal::Suggest(arg.substr(equals + 1), Api::FlagValues(name));
        if (value.empty()) return {};
        suggestion = std::string(name) + "=" + value;
    } else {
        suggestion = Terminal::Suggest(name, HelpOptionNames());
        if (suggestion.empty()) return {};
        if (equals != std::string_view::npos) suggestion += arg.substr(equals);
    }
    return "did you mean " + suggestion + "?";
}

// An option where an operand belongs ("-" alone is standard input or output).
bool IsOption(std::string_view arg) {
    return arg.size() > 1 && arg[0] == '-';
}

// The directory part of an absolute path ("/a/b" for "/a/b/c.md", "C:/" for "C:/c.md").
std::string Parent(const std::string& absolute) {
    const size_t root = absolute.size() >= 3 && absolute[1] == ':' && absolute[2] == '/' ? 3 : 1;
    const size_t slash = absolute.rfind('/');
    return slash == std::string::npos || slash < root ? absolute.substr(0, root) : absolute.substr(0, slash);
}

bool SamePart(std::string_view a, std::string_view b) {
    if (!kWindows) return a == b;
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

// `target` relative to the directory `from` (both absolute, '/'-separated), "" when they are the
// same, with a trailing '/'. On another root (a Windows drive) `target` itself.
std::string Relative(const std::string& from, const std::string& target) {
    std::vector<std::string_view> a, b;
    for (const std::string* path : {&from, &target}) {
        std::vector<std::string_view>& parts = path == &from ? a : b;
        size_t at = 0;
        while (at < path->size()) {
            size_t next = path->find('/', at);
            if (next == std::string::npos) next = path->size();
            if (next > at) parts.emplace_back(path->data() + at, next - at);
            at = next + 1;
        }
    }
    const bool rooted = !from.empty() && from[0] == '/';
    if (rooted != (!target.empty() && target[0] == '/') ||
        (!rooted && (a.empty() || b.empty() || !SamePart(a[0], b[0])))) {
        return target.back() == '/' ? target : target + "/";
    }
    size_t common = 0;
    while (common < a.size() && common < b.size() && SamePart(a[common], b[common])) ++common;
    std::string out;
    for (size_t i = common; i < a.size(); ++i) out += "../";
    for (size_t i = common; i < b.size(); ++i) {
        out += b[i];
        out += '/';
    }
    return out;
}

// Where images go and how the Markdown links them (D6): by default OUT-images/ beside OUT.md;
// --images=none or Markdown on standard output, or on a device below /dev/ (not on Windows), or
// in a serve answer (`output` empty): none; --images=DIR: DIR, linked relative to OUT.md (to the
// working directory for "-", a device and "").
void ChooseImageTarget(const std::string& output, const DocumentOptions& document, Layout::ConvertOptions& options) {
    options.imageDirectory.clear();
    options.imageLinkPrefix.clear();
    const bool inline_ = output.empty() || output == "-" || (!kWindows && StartsWith(output, "/dev/"));
    if ((document.imagesGiven && document.images == "none") || (!document.imagesGiven && inline_)) return;
    std::string directory;
    if (document.imagesGiven) {
        directory = document.images;
    } else {
        directory = output;
        const size_t slash = directory.find_last_of(kWindows ? "/\\" : "/");
        const size_t dot = directory.rfind('.');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash + 1)) directory.resize(dot);
        directory += "-images";
    }
    const std::string from = inline_ ? File::AbsolutePath(".") : Parent(File::AbsolutePath(output));
    options.imageDirectory = directory;
    options.imageLinkPrefix = Relative(from, File::AbsolutePath(directory));
}

// Reads standard input to its end into `bytes` (--convert - and --inspect -): at most
// Api::kMaxInputBytes, and a failed read is an error, not the end of a shorter input.
int ReadAllStandardInput(std::string& bytes, std::string& error) {
    const uint64_t limit = std::min<uint64_t>(Api::kMaxInputBytes, SIZE_MAX / 2);
    size_t size = 0;
    bytes.resize(size_t(1) << 16);
    for (;;) {
        if (size == bytes.size()) {
            if (size > limit) {
                error = "standard input is too large";
                return kExitUnreadable;
            }
            bytes.resize(static_cast<size_t>(std::min<uint64_t>(uint64_t(size) * 2, limit + 1)));
        }
        size_t got = 0;
        if (!File::ReadStandardInput(&bytes[size], bytes.size() - size, got)) {
            error = "cannot read standard input";
            return kExitUnreadable;
        }
        if (got == 0) break;
        size += got;
    }
    bytes.resize(size);
    return kExitOk;
}

// What a conversion reads: the input's bytes and the document over them.
struct Source {
    File::InputFile file;
    std::string standardInput;  // the input's bytes when it is standard input
    std::unique_ptr<Document> document;

    std::string_view Bytes() const { return standardInput.empty() ? file.Bytes() : std::string_view(standardInput); }
};

// Reads `input` into `source` and opens the document over it; a code other than kExitOk, with
// `error`, when it cannot. With `standardInput` (--convert and --inspect), the input "-" is
// standard input, read to its end; elsewhere "-" is a path like any other (serve's requests come
// on standard input). `inputBuffer` as ConvertSource's.
int OpenSource(const std::string& input, std::string_view password, bool standardInput, Source& source,
               std::string* inputBuffer, std::string& error) {
    if (standardInput && input == "-") {
        const int code = ReadAllStandardInput(source.standardInput, error);
        if (code != kExitOk) return code;
        return static_cast<int>(Api::OpenDocument("standard input", source.standardInput, password, source.document,
                                                  error));
    }
    const int code = static_cast<int>(Api::ReadInput(input, source.file, error, inputBuffer));
    if (code != kExitOk) return code;
    return static_cast<int>(Api::OpenDocument(input, source.file.Bytes(), password, source.document, error));
}

// --inspect; `quiet`: no hint after an error.
int Inspect(const std::string& input, std::string_view password, bool quiet) {
    Source source;
    std::string error;
    const int code = OpenSource(input, password, true, source, nullptr, error);
    if (code != kExitOk) {
        PrintError(error);
        if (!quiet) PrintHint(HintFor(code, error, !password.empty()));
        return code;
    }
    const std::unique_ptr<Document>& document = source.document;

    const DocumentReport& report = document->Report();
    std::string json = "{";
    AppendField(json, "file", std::string_view(input));
    AppendField(json, "bytes", static_cast<uint64_t>(source.Bytes().size()));
    AppendField(json, "version", document->Version());
    AppendField(json, "pages", static_cast<uint64_t>(document->PageCount()));
    AppendField(json, "objects", static_cast<uint64_t>(document->ObjectCount()));
    AppendField(json, "encrypted", report.encrypted);
    AppendField(json, "repaired", report.repaired);
    AppendField(json, "linearized", report.linearized);
    AppendField(json, "xref_sections", static_cast<uint64_t>(report.xrefSections));
    const PdfValue& info = document->Info();
    for (const char* key : {"Title", "Producer", "Creator"}) {
        const PdfValue& value = document->Get(info, key);
        if (value.IsString()) {
            std::string name = key;
            name[0] = static_cast<char>(name[0] - 'A' + 'a');
            AppendField(json, name.c_str(), value.String());
        }
    }
    const PdfValue& markInfo = document->Get(document->Catalog(), "MarkInfo");
    AppendField(json, "tagged", document->Get(markInfo, "Marked").Bool());
    if (document->PageCount() > 0) {
        const PdfRect box = document->CropBox(0);
        char buf[96];
        std::snprintf(buf, sizeof buf, ",\"first_page\":{\"width\":%.2f,\"height\":%.2f,\"rotate\":%d}", box.Width(),
                      box.Height(), document->Rotate(0));
        json += buf;
    }
    AppendField(json, "broken_objects", static_cast<uint64_t>(report.brokenObjects));
    json += "}\n";
    // One write(2): stdio's first write to stdout would also fstat it and allocate its buffer,
    // which a fresh process pays for (--inspect is timed fresh-process).
    if (!File::WriteAll("-", json)) {
        PrintError("cannot write standard output");
        return kExitUnwritable;
    }
    return kExitOk;
}

using Clock = std::chrono::steady_clock;

double MillisecondsSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// glibc's allocator for one conversion in a process of its own (--convert): blocks of up to 1 MiB
// from the heap rather than each from a mapping of its own (the threshold starts at 128 KiB), so a
// freed block's pages are used again instead of being unmapped and faulted in afresh: 4.3 % fewer
// page faults over odl, 313 -> 263 at the 95th percentile. Larger blocks (decoded images) are
// still mapped and given back when freed, so peak memory stays as it was. The heap grows 8 MiB
// of address space at a time rather than by what each request needs: a page thread's heap, which
// glibc otherwise makes writable a few pages at a time (one mprotect each), is writable from the
// start (a 54-page document at the automatic thread count: 151 -> 8 mprotect calls, 25 -> 6 brk;
// the 27 documents of the pages measurement: 3.7 % fewer page faults, 1 % more on one thread).
// Pages nothing writes to are never resident. --batch, --bench and --serve have settings of their
// own (SetBatchAllocator); --inspect has the C library's.
void SetOneShotAllocator() {
#if defined(__GLIBC__)
    mallopt(M_MMAP_THRESHOLD, 1 << 20);
    mallopt(M_TOP_PAD, 8 << 20);
#endif
}

// Converts `input` into `markdown` and writes it to `output` ("-": standard output; "": not
// written, the caller takes `markdown`). `record` gets the outcome: code, error, pages, bytes and,
// when `counters`, the counters (ms is the caller's); `report` the conversion's counters (left as
// they are when the input does not open). `source` holds the input and the document until the
// caller drops it. `inputBuffer`: a buffer the caller keeps from document to document for small
// inputs (the batch modes' workers), or null. `standardInput`: as OpenSource's.
void ConvertSource(const std::string& input, const std::string& output, std::string_view password,
                   const Layout::ConvertOptions& options, std::string& markdown, Batch::Record& record,
                   bool counters, Source& source, std::string* inputBuffer, bool standardInput,
                   Layout::ConvertReport& report) {
    const int code = OpenSource(input, password, standardInput, source, inputBuffer, record.error);
    if (code != kExitOk) {
        record.status = "error";
        record.code = code;
        return;
    }
    Layout::Convert(*source.document, options, markdown, report);
    if (!output.empty() && !File::WriteAll(output, markdown)) {
        record.status = "error";
        record.code = kExitUnwritable;
        record.error = "cannot write " + output;
        return;
    }
    record.pages = static_cast<uint64_t>(report.pages);
    record.bytes = markdown.size();
    if (counters) Api::AppendCounters(record.counters, report, source.document->Report());
    if (report.imagesUnwritten != 0) {  // the output is written all the same
        record.status = "error";
        record.code = kExitUnwritable;
        record.error = Api::UnwrittenImages(report, options.imageDirectory);
    }
}

// ConvertSource with a source of its own, dropped when the conversion is done.
void ConvertDocument(const std::string& input, const std::string& output, std::string_view password,
                     const Layout::ConvertOptions& options, std::string& markdown, Batch::Record& record,
                     bool counters, std::string* inputBuffer = nullptr) {
    Source source;
    Layout::ConvertReport report;
    ConvertSource(input, output, password, options, markdown, record, counters, source, inputBuffer, false, report);
}

// Whether `output` is a file a person names, for the summary line: not standard output and not a
// device below /dev/ (as ChooseImageTarget tells them).
bool OutputIsFile(const std::string& output) {
    return output != "-" && (kWindows || !StartsWith(output, "/dev/"));
}

// --convert: one conversion in a process of its own, which main ends with _Exit when this
// returns. The input's mapping, the document and the Markdown are never taken apart: the kernel
// takes the address space back whole at the end, so the unmapping of the input and every free
// would be work for nothing. With standard error a terminal and an output file, a conversion that
// succeeded ends with the summary line, unless `quiet`; an error is followed by its hint.
int ConvertFile(const std::string& input, const std::string& output, const DocumentOptions& document,
                const Layout::ConvertOptions& options, bool report, bool quiet) {
    const bool summary = !quiet && OutputIsFile(output) && Terminal::IsTerminal(2);
    const Clock::time_point start = report || summary ? Clock::now() : Clock::time_point();
    std::string& markdown = *new std::string();
    Batch::Record record;
    Layout::ConvertReport counts;
    ConvertSource(input, output, document.password, options, markdown, record, report, *new Source(), nullptr, true,
                  counts);
    if (record.code != kExitOk) {
        PrintError(record.error);
        if (!quiet) PrintHint(HintFor(record.code, record.error, !document.password.empty()));
    }
    const double milliseconds = report || summary ? MillisecondsSince(start) : 0;
    if (report) {
        record.input = input;
        record.output = output;
        record.milliseconds = milliseconds;
        std::string line;
        Batch::AppendRecord(line, record);
        if (output == "-" || output == "/dev/stdout") {
            File::WriteStandardError(line);
        } else {
            File::WriteStandardOutput(line);
        }
    }
    if (summary && record.code == kExitOk) {
        Terminal::SummaryData data;
        data.input = input == "-" ? std::string_view("standard input") : std::string_view(input);
        data.output = output;
        data.pages = static_cast<uint64_t>(counts.pages);
        data.images = static_cast<uint64_t>(counts.images);
        data.pagesWithoutText = static_cast<uint64_t>(counts.pagesWithoutText);
        data.hiddenText = counts.hiddenBackground + counts.hiddenCovered + counts.hiddenLayer;
        data.ocrMissing = counts.ocrAddonMissing;
        data.milliseconds = milliseconds;
        File::WriteStandardError(Terminal::FormatSummary(data, Terminal::StyleFor(2)));
    }
    return record.code;
}

// --bench: the warm loop of the performance campaign. One untimed conversion, then `runs` timed
// ones with the same Markdown and input buffers, as a worker of the batch modes converts one
// document after another (their allocator settings too, SetBatchAllocator), each the whole path
// of a conversion (read, open, convert, write the Markdown and the images). Prints
// `runs=N best_ms=B median_ms=M pages=P`.
int Bench(const std::string& input, const std::string& folder, std::string_view count, const DocumentOptions& document) {
    int runs = 0;
    if (!ParsePage(count, runs)) return Usage("--bench needs a run count of at least 1: ", count);
    if (!File::EnsureDirectory(folder)) {
        PrintError("cannot create the folder " + folder);
        return kExitUnwritable;
    }
    const std::string output = folder + (folder.empty() || folder.back() == '/' ? "out.md" : "/out.md");
    Layout::ConvertOptions options = document.convert;
    ChooseImageTarget(output, document, options);
    std::string markdown;
    std::string inputBuffer;
    std::vector<double> times;
    times.reserve(static_cast<size_t>(runs));
    uint64_t pages = 0;
    for (int run = 0; run <= runs; ++run) {
        const Clock::time_point start = Clock::now();
        Batch::Record record;
        ConvertDocument(input, output, document.password, options, markdown, record, false, &inputBuffer);
        if (record.code != kExitOk) {
            PrintError(record.error);
            return record.code;
        }
        if (run > 0) times.push_back(MillisecondsSince(start));
        pages = record.pages;
    }
    std::sort(times.begin(), times.end());
    char line[160];
    std::snprintf(line, sizeof line, "runs=%d best_ms=%.6f median_ms=%.6f pages=%" PRIu64 "\n", runs, times.front(),
                  times[times.size() / 2], pages);
    File::WriteStandardOutput(line);
    return kExitOk;
}

// One line of --features: {"page":P,"box":[...],"text":"...","f":[...],"rules":0|1}, numbers as
// floats that read back exactly (a non-finite value as 0).
void AppendFeatureLine(std::string& out, uint32_t page, const float* box, int boxCount, const std::string_view* text,
                       const float* features, int count, bool rules) {
    char buf[32];
    const auto number = [&](float v) {
        std::snprintf(buf, sizeof buf, "%.9g", std::isfinite(v) ? double(v) : 0.0);
        out += buf;
    };
    out += "{\"page\":" + std::to_string(page) + ",\"box\":[";
    for (int i = 0; i < boxCount; ++i) {
        if (i) out.push_back(',');
        number(box[i]);
    }
    out += ']';
    if (text) {
        out += ",\"text\":";
        Batch::AppendJsonString(out, *text);
    }
    out += ",\"f\":[";
    for (int i = 0; i < count; ++i) {
        if (i) out.push_back(',');
        number(features[i]);
    }
    out += rules ? "],\"rules\":1}\n" : "],\"rules\":0}\n";
}

// --features: converts IN.pdf with the flags given, on one page thread, and writes the feature
// lines of `kind` (edge-rows; layout/features.h) to OUT.jsonl.
int WriteFeatures(std::string_view kind, const std::string& input, const std::string& output,
                  const DocumentOptions& document) {
    if (kind != "edge-rows") return Usage("--features takes edge-rows: ", kind);
    std::string lines;
    Layout::FeatureSink sink;
    sink.context = &lines;
    sink.edgeRow = [](void* context, uint32_t page, const float* f, float x0, float y0, float x1, float y1,
                      std::string_view text, bool removed) {
        const float box[4] = {x0, y0, x1, y1};
        AppendFeatureLine(*static_cast<std::string*>(context), page, box, 4, &text, f, Layout::kEdgeRowFeatures,
                          removed);
    };
    Layout::ConvertOptions options = document.convert;
    options.imageDirectory.clear();
    options.imageLinkPrefix.clear();
    options.pageWorkers = 1;
    options.features = &sink;
    std::string markdown;
    Batch::Record record;
    ConvertDocument(input, std::string(), document.password, options, markdown, record, false);
    if (record.code != kExitOk) {
        PrintError(record.error);
        return record.code;
    }
    if (!File::WriteAll(output, lines)) {
        PrintError("cannot write " + output);
        return kExitUnwritable;
    }
    return kExitOk;
}

// Flags of the batch modes.
struct BatchOptions {
    bool recursive = false;
    bool skipUnchanged = false;
    bool report = false;
    std::string reportPath = "-";
    unsigned workers = 0;  // 0: automatic
    bool workersGiven = false;
    bool quiet = false;  // no summary line on a terminal
};

std::string Join(const std::string& folder, std::string_view name) {
    std::string out = folder;
    if (!out.empty() && out.back() != '/' && !(kWindows && out.back() == '\\')) out += '/';
    out += name;
    return out;
}

bool IsPdfName(std::string_view name) {
    if (name.size() < 5) return false;
    const std::string_view extension = name.substr(name.size() - 4);
    return extension[0] == '.' && (extension[1] | 0x20) == 'p' && (extension[2] | 0x20) == 'd' &&
           (extension[3] | 0x20) == 'f';
}

std::string Lowered(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

struct BatchJob {
    std::string input;
    std::string output;
    uint64_t modified = 0;
    Batch::Record record;
};

// The PDFs below `folder` as paths relative to it ('/'-separated), sorted by their UTF-8 bytes:
// with `recursive`, subfolders too, except hidden ones and links to folders. A subfolder that
// cannot be read goes into `unreadable` (sorted) and the walk goes on. False, with `error`, when
// `folder` itself cannot be read or the tree is too large.
bool CollectPdfs(const std::string& folder, bool recursive, std::vector<std::string>& files,
                 std::vector<std::string>& unreadable, std::string& error) {
    std::vector<std::pair<std::string, int>> pending{{std::string(), 0}};
    std::vector<File::DirectoryEntry> entries;
    while (!pending.empty()) {
        const std::string relative = pending.back().first;
        const int depth = pending.back().second;
        pending.pop_back();
        const std::string path = relative.empty() ? folder : Join(folder, relative);
        if (!File::ListDirectory(path, entries)) {
            if (!relative.empty()) {
                unreadable.push_back(path);
                continue;
            }
            error = "cannot read the folder " + path;
            return false;
        }
        for (const File::DirectoryEntry& entry : entries) {
            const std::string name = relative.empty() ? entry.name : relative + "/" + entry.name;
            if (entry.type == File::FileType::Directory) {
                if (recursive && !entry.link && entry.name[0] != '.' && depth < kMaxFolderDepth) {
                    pending.emplace_back(name, depth + 1);
                }
            } else if (entry.type == File::FileType::Regular && IsPdfName(entry.name)) {
                if (files.size() == kMaxBatchFiles) {
                    error = "more than " + std::to_string(kMaxBatchFiles) + " PDF files below " + folder;
                    return false;
                }
                files.push_back(name);
            }
        }
    }
    std::sort(files.begin(), files.end());
    std::sort(unreadable.begin(), unreadable.end());
    return true;
}

void BatchDocument(BatchJob& job, const DocumentOptions& document, const BatchOptions& batch, std::string& markdown,
                   std::string& inputBuffer, Layout::OcrSession& ocr) {
    const Clock::time_point start = Clock::now();
    Batch::Record& record = job.record;
    record.input = job.input;
    record.output = job.output;
    if (record.code != kExitOk) return;  // refused before the workers started
    if (batch.skipUnchanged) {
        File::FileInfo in, out;
        if (File::StatusOf(job.input, in) && File::StatusOf(job.output, out) && out.type == File::FileType::Regular &&
            out.modified >= in.modified) {
            record.status = "skipped";
            record.bytes = out.size;
            return;
        }
    }
    Layout::ConvertOptions options = document.convert;
    ChooseImageTarget(job.output, document, options);
    options.ocr.session = &ocr;
    ConvertDocument(job.input, job.output, document.password, options, markdown, record, batch.report, &inputBuffer);
    record.milliseconds = MillisecondsSince(start);
}

// glibc's allocator for a run of documents (--batch, --serve, and --bench, which measures what a
// batch worker does): blocks of up to 32 MiB from the heap rather than each from a mapping of its
// own, and freed memory at the heap's top kept up to 256 MiB rather than given back to the kernel
// after each document, so that the next document does not map and fault the same pages in again
// (odl: 30 % fewer page faults; scanned pages with images written: 71 % less system time). Peak
// memory stays that of the largest document. A --serve session over the 5,886 test documents
// ends holding 566.2 MiB against 566.1 with the C library's settings, peak 579.7 MiB both, with
// 29.4 page faults a request against 32.6 (2026-11-26).
void SetBatchAllocator() {
#if defined(__GLIBC__)
    mallopt(M_MMAP_THRESHOLD, 32 << 20);
    mallopt(M_TRIM_THRESHOLD, 256 << 20);
#endif
}

int RunBatch(const std::string& inputFolder, const std::string& outputFolder, const DocumentOptions& document,
             const BatchOptions& batch) {
    // The summary line, after the documents: on a terminal only.
    const bool summary = !batch.quiet && Terminal::IsTerminal(2);
    const Clock::time_point start = summary ? Clock::now() : Clock::time_point();
    File::FileInfo info;
    if (!File::StatusOf(inputFolder, info) || info.type != File::FileType::Directory) {
        PrintError("the input folder is not a readable directory: " + inputFolder);
        return kExitUnreadable;
    }
    if (!File::EnsureDirectory(outputFolder)) {
        PrintError("cannot create the output folder " + outputFolder);
        return kExitUnwritable;
    }
    std::vector<std::string> files;
    std::vector<std::string> unreadable;
    std::string error;
    if (!CollectPdfs(inputFolder, batch.recursive, files, unreadable, error)) {
        PrintError(error);
        return kExitUnreadable;
    }

    // Jobs in input order. Output subfolders are made here, before the workers start, and two
    // inputs whose Markdown would be the same file (a.pdf, a.PDF) leave the second refused.
    std::vector<BatchJob> jobs(files.size());
    const Layout::OutputFormat format = document.convert.format;
    const char* const extension = format == Layout::OutputFormat::Json     ? ".json"
                                  : format == Layout::OutputFormat::Chunks ? ".jsonl"
                                  : format == Layout::OutputFormat::Text   ? ".txt"
                                  : format == Layout::OutputFormat::Inspect || format == Layout::OutputFormat::Html
                                      ? ".html"
                                      : ".md";
    std::set<std::string> outputs;
    std::set<std::string> folders;
    for (size_t i = 0; i < files.size(); ++i) {
        BatchJob& job = jobs[i];
        const std::string& relative = files[i];
        job.input = Join(inputFolder, relative);
        job.output = Join(outputFolder, std::string_view(relative).substr(0, relative.size() - 4)) + extension;
        if (!outputs.insert(kWindows ? Lowered(job.output) : job.output).second) {
            job.record.status = "error";
            job.record.code = kExitUnwritable;
            job.record.error = "another input has the same output " + job.output;
            continue;
        }
        for (size_t slash = relative.find('/'); slash != std::string::npos; slash = relative.find('/', slash + 1)) {
            const std::string folder = Join(outputFolder, std::string_view(relative).substr(0, slash));
            if (!folders.insert(folder).second) continue;
            if (!File::EnsureDirectory(folder)) {
                job.record.status = "error";
                job.record.code = kExitUnwritable;
                job.record.error = "cannot create the output folder " + folder;
                break;
            }
        }
    }

    Batch::OrderedOutput report;
    if (batch.report && !report.Open(batch.reportPath, false)) {
        PrintError("cannot create the report file " + batch.reportPath);
        return kExitUnwritable;
    }
    const unsigned workers = Batch::WorkerCount(batch.workers, jobs.size());
    // A Markdown buffer, an input buffer and an OCR add-on session per worker, reused from
    // document to document.
    std::vector<std::string> buffers(workers);
    std::vector<std::string> inputBuffers(workers);
    std::vector<std::unique_ptr<Layout::OcrSession>> sessions(workers);
    for (std::unique_ptr<Layout::OcrSession>& s : sessions) s.reset(new Layout::OcrSession(document.convert.ocr));
    Batch::RunJobs(jobs.size(), workers, [&](unsigned worker, size_t index) {
        BatchDocument(jobs[index], document, batch, buffers[worker], inputBuffers[worker], *sessions[worker]);
        if (report.IsOpen()) {
            std::string line;
            Batch::AppendRecord(line, jobs[index].record);
            report.Put(index, std::move(line));
        }
    });
    sessions.clear();  // the add-ons quit
    const bool reported = !batch.report || report.Close();

    size_t failures = 0;
    int last = kExitOk;
    for (const BatchJob& job : jobs) {
        if (job.record.code == kExitOk) continue;
        ++failures;
        last = job.record.code;
        PrintError(job.record.error);
    }
    for (const std::string& folder : unreadable) PrintError("cannot read the folder " + folder);
    if (!reported) PrintError("cannot write the report file " + batch.reportPath);
    if (failures != 0) {
        PrintError("the batch failed for " + std::to_string(failures) + " of " + std::to_string(jobs.size()) +
                   " file(s)");
    }
    if (summary) {
        uint64_t pages = 0;
        for (const BatchJob& job : jobs) pages += job.record.pages;
        const double milliseconds = MillisecondsSince(start);
        File::WriteStandardError(
            Terminal::FormatBatchSummary(jobs.size(), outputFolder, pages, milliseconds, failures, Terminal::StyleFor(2)));
    }
    if (failures != 0) return last;
    return !reported ? kExitUnwritable : unreadable.empty() ? kExitOk : kExitUnreadable;
}

// One serve request into `record`: the session's flags with the request's `args` over them. `ocr`
// is the worker's add-on, used unless the request names another one. The Markdown or HTML of an
// answer moves from `markdown` into the record (ServeAnswer moves it back).
void ServeRequest(const Serve::Request& request, const DocumentOptions& session, std::string& markdown,
                  Batch::Record& record, Layout::OcrSession& ocr) {
    const Clock::time_point start = Clock::now();
    // "output":"-" is the same as no output: the answer carries the text (standard output carries
    // the protocol only).
    const bool hasOutput = request.hasOutput && request.output != "-";
    record.input = request.input;
    record.output = hasOutput ? request.output : std::string("-");
    if (hasOutput && IsPdfName(request.output)) {
        record.status = "error";
        record.code = kExitUsage;
        record.error = "output names a PDF, which the answer would replace: " + request.output;
        return;
    }
    DocumentOptions document = session;
    for (const std::string& arg : request.args) {
        std::string error;
        const FlagStatus status = ParseDocumentFlag(arg, document, error);
        if (status == FlagStatus::Taken) continue;
        record.status = "error";
        record.code = kExitUsage;
        record.error = status == FlagStatus::Invalid ? error : "not a flag of a serve request: " + arg;
        return;
    }
    Layout::ConvertOptions options = document.convert;
    ChooseImageTarget(hasOutput ? request.output : std::string(), document, options);
    if (options.ocr.addon == session.convert.ocr.addon) options.ocr.session = &ocr;
    ConvertDocument(request.input, hasOutput ? request.output : std::string(), document.password, options, markdown,
                    record, true);
    // Code 12 without an output file is an image file not written: the text is complete.
    if ((record.code == kExitOk || record.code == kExitUnwritable) && !hasOutput) {
        if (options.format == Layout::OutputFormat::Json) {
            record.hasJson = true;
            record.json.assign(markdown, 0, markdown.empty() ? 0 : markdown.size() - 1);  // without its line break
        } else if (options.format == Layout::OutputFormat::Chunks) {
            // The chunks as one JSON array: the lines joined by commas.
            record.hasChunks = true;
            record.chunks = "[";
            for (size_t at = 0; at < markdown.size();) {
                const size_t end = std::min(markdown.find('\n', at), markdown.size());
                if (at > 0) record.chunks.push_back(',');
                record.chunks.append(markdown, at, end - at);
                at = end + 1;
            }
            record.chunks.push_back(']');
        } else if (options.format == Layout::OutputFormat::Inspect || options.format == Layout::OutputFormat::Html) {
            record.hasHtml = true;
            record.html.swap(markdown);
        } else if (options.format == Layout::OutputFormat::Text) {
            record.hasText = true;
            record.text.swap(markdown);
        } else {
            record.hasMarkdown = true;
            record.markdown.swap(markdown);
        }
    }
    record.milliseconds = MillisecondsSince(start);
}

// The answer line of one serve request; `markdown`, the worker's buffer, gets its storage back
// from the record once the line is made.
std::string ServeAnswer(const Serve::Request& request, const DocumentOptions& session, std::string& markdown,
                        Layout::OcrSession& ocr) {
    Batch::Record record;
    record.id = request.id;
    ServeRequest(request, session, markdown, record, ocr);
    std::string line;
    Batch::AppendRecord(line, record);
    if (record.hasMarkdown) markdown.swap(record.markdown);
    if (record.hasHtml) markdown.swap(record.html);
    return line;
}

std::string ServeError(const std::string& id, const std::string& error) {
    Batch::Record record;
    record.id = id;
    record.status = "error";
    record.code = kExitUsage;
    record.error = error;
    std::string line;
    Batch::AppendRecord(line, record);
    return line;
}

// A read error ends the requests as the end of the input does.
size_t ReadStandardInput(void*, char* buffer, size_t size) {
    size_t got = 0;
    File::ReadStandardInput(buffer, size, got);
    return got;
}

// Requests waiting for a serve worker, at most `capacity`; the reader waits while it is full.
struct ServeQueue {
    struct Task {
        size_t index;
        Serve::Request request;
    };
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Task> tasks;
    size_t capacity = 1;
    bool closed = false;
};

// --serve --json: protocol 1, one JSON request a line and one record a request, in request order.
// Standard output carries the protocol only.
int RunServe(const DocumentOptions& session, unsigned workers) {
    const std::string hello = "{\"rayopdf\":\"" RAYOPDF_VERSION "\",\"protocol\":" + std::to_string(Serve::kProtocol) +
                              "}\n";
    if (!File::WriteStandardOutput(hello)) return kExitUnwritable;
    Batch::OrderedOutput answers;
    answers.Open("-", true);

    ServeQueue queue;
    queue.capacity = size_t(2) * workers;
    std::vector<Thread> threads;
    const auto work = [&] {
        std::string markdown;
        Layout::OcrSession ocr(session.convert.ocr);
        for (;;) {
            ServeQueue::Task task;
            {
                std::unique_lock<std::mutex> lock(queue.mutex);
                queue.changed.wait(lock, [&] { return queue.closed || !queue.tasks.empty(); });
                if (queue.tasks.empty()) return;
                task = std::move(queue.tasks.front());
                queue.tasks.pop_front();
            }
            queue.changed.notify_all();
            answers.Put(task.index, ServeAnswer(task.request, session, markdown, ocr));
        }
    };
    if (workers > 1) {
        threads.reserve(workers);
        for (unsigned i = 0; i < workers; ++i) threads.emplace_back(work);
    }

    Serve::LineReader lines(ReadStandardInput, nullptr);
    Serve::Request request;
    std::string line;
    std::string error;
    std::string markdown;
    Layout::OcrSession ocr(session.convert.ocr);
    size_t index = 0;
    while (answers.Healthy()) {
        const Serve::LineReader::Status status = lines.Next(line, Serve::kMaxRequestBytes);
        if (status == Serve::LineReader::Status::End) break;
        if (status == Serve::LineReader::Status::TooLong) {
            answers.Put(index++, ServeError(std::string(),
                                            "request line exceeds " + std::to_string(Serve::kMaxRequestBytes) + " bytes"));
            continue;
        }
        const size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        if (line.size() < 16) {
            const size_t last = line.find_last_not_of(" \t");
            const std::string_view word(line.data() + first, last + 1 - first);
            if (word == "quit" || word == "exit") break;
        }
        if (!Serve::ParseRequest(line, request, error)) {
            answers.Put(index++, ServeError(request.id, error));
            continue;
        }
        if (workers <= 1) {
            answers.Put(index++, ServeAnswer(request, session, markdown, ocr));
            continue;
        }
        {
            std::unique_lock<std::mutex> lock(queue.mutex);
            queue.changed.wait(lock, [&] { return queue.tasks.size() < queue.capacity; });
            queue.tasks.push_back({index++, std::move(request)});
        }
        queue.changed.notify_all();
    }
    {
        std::lock_guard<std::mutex> lock(queue.mutex);
        queue.closed = true;
    }
    queue.changed.notify_all();
    for (Thread& thread : threads) thread.Join();
    return answers.Close() ? kExitOk : kExitUnwritable;
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args = File::Arguments(argc, argv);
    if (args.size() < 2) return PrintSynopsis();
    // --quiet is read first, so that it also leaves out the hint of a usage error before it.
    const bool quiet = std::find(args.begin() + 1, args.end(), "--quiet") != args.end();
    enum class Mode { None, Convert, Inspect, Batch, Serve, Bench, Features } mode = Mode::None;
    std::string featureKind;
    std::string input;
    std::string output;
    DocumentOptions document;
    std::string benchCount;
    BatchOptions batch;
    batch.quiet = quiet;
    bool report = false;
    bool documentFlags = false;  // a flag of the conversion other than --password=
    bool json = false;
    const char* kModes = "only one of --convert, --batch, --serve, --inspect, --bench and --features";

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        std::string error;
        if (arg == "--help" || arg == "-h") {
            PrintHelp();
            return kExitOk;
        }
        if (arg == "--version" || arg == "-V") {
            std::fputs("rayopdf " RAYOPDF_VERSION "\n", stdout);
            return kExitOk;
        }
        if (arg == "--convert") {
            if (mode != Mode::None) return Usage(kModes);
            if (i + 2 >= args.size()) return Usage("--convert needs IN.pdf and OUT.md");
            mode = Mode::Convert;
            input = args[++i];
            output = args[++i];
            const char* operands = "--convert needs IN.pdf and OUT.md before the options: ";
            if (IsOption(input)) return Usage(operands, input);
            if (IsOption(output)) return Usage(operands, output);
            if (IsPdfName(output)) return Usage("OUT.md names a PDF, which the output would replace: ", output);
        } else if (arg == "--batch") {
            if (mode != Mode::None) return Usage(kModes);
            if (i + 2 >= args.size()) return Usage("--batch needs IN-FOLDER and OUT-FOLDER");
            mode = Mode::Batch;
            input = args[++i];
            output = args[++i];
            const char* operands = "--batch needs IN-FOLDER and OUT-FOLDER before the options: ";
            if (IsOption(input)) return Usage(operands, input);
            if (IsOption(output)) return Usage(operands, output);
        } else if (arg == "--serve") {
            if (mode != Mode::None) return Usage(kModes);
            mode = Mode::Serve;
        } else if (arg == "--json") {
            json = true;
        } else if (arg == "--inspect") {
            if (mode != Mode::None) return Usage(kModes);
            if (i + 1 >= args.size()) return Usage("--inspect needs IN.pdf");
            mode = Mode::Inspect;
            input = args[++i];
            if (IsOption(input)) return Usage("--inspect needs IN.pdf before the options: ", input);
        } else if (arg == "--features") {
            if (mode != Mode::None) return Usage(kModes);
            if (i + 3 >= args.size()) return Usage("--features needs edge-rows, IN.pdf and OUT.jsonl");
            mode = Mode::Features;
            featureKind = args[++i];
            input = args[++i];
            output = args[++i];
        } else if (arg == "--bench") {
            if (mode != Mode::None) return Usage(kModes);
            if (i + 3 >= args.size()) return Usage("--bench needs IN.pdf, TMPDIR and N");
            mode = Mode::Bench;
            input = args[++i];
            if (input == "-") return Usage("--bench reads its input again for each run: give a file, not -");
            output = args[++i];
            benchCount = args[++i];
        } else if (arg == "--report") {
            report = true;
        } else if (arg == "--quiet") {
            // Read before the loop.
        } else if (StartsWith(arg, "--report=")) {
            report = true;
            batch.reportPath = std::string(arg.substr(9));
            if (batch.reportPath.empty()) return Usage("--report= needs a file name, or - for standard output");
        } else if (StartsWith(arg, "--workers=")) {
            int count = 0;
            if (!ParsePage(arg.substr(10), count) || count > static_cast<int>(Batch::kMaxWorkers)) {
                return Usage("--workers must be between 1 and 64: ", arg.substr(10));
            }
            batch.workers = static_cast<unsigned>(count);
            batch.workersGiven = true;
        } else if (arg == "--recursive") {
            batch.recursive = true;
        } else if (arg == "--skip-unchanged") {
            batch.skipUnchanged = true;
        } else {
            switch (ParseDocumentFlag(arg, document, error)) {
                case FlagStatus::Taken: documentFlags |= !StartsWith(arg, "--password="); break;
                case FlagStatus::Invalid: return Usage(error, {}, quiet ? std::string() : SuggestionHint(arg, true));
                case FlagStatus::Unknown:
                    return Usage("unknown option: ", arg, quiet ? std::string() : SuggestionHint(arg, false));
            }
        }
    }
    if (json && mode != Mode::Serve) return Usage("--json goes with --serve");
    if (mode != Mode::Batch && (batch.recursive || batch.skipUnchanged || batch.reportPath != "-")) {
        return Usage("--recursive, --skip-unchanged and --report=FILE apply to --batch");
    }
    if (mode == Mode::Inspect && (documentFlags || batch.workersGiven || report)) {
        return Usage("--inspect takes --password and --quiet only");
    }
    // --convert: the pages of a document at once; --bench too when asked (layout/convert.h).
    if (mode == Mode::Convert) document.convert.pageWorkers = batch.workersGiven ? batch.workers : 0;
    if (mode == Mode::Bench && batch.workersGiven) document.convert.pageWorkers = batch.workers;
    if ((mode == Mode::Batch || mode == Mode::Serve) && document.imagesGiven && document.images != "none") {
        return Usage("--images=DIR applies to one document: --batch and --serve take --images=none");
    }
    switch (mode) {
        case Mode::Inspect: return Inspect(input, document.password, quiet);
        case Mode::Convert: {
            SetOneShotAllocator();
            Inflate::UseHugePages(true);
            Layout::ConvertOptions options = document.convert;
            options.oneShot = true;
            ChooseImageTarget(output, document, options);
            const int code = ConvertFile(input, output, document, options, report, quiet);
            // No exit handlers, static destructors or frees after the output is written (ConvertFile).
            std::fflush(nullptr);
            std::_Exit(code);
        }
        case Mode::Batch:
            batch.report = report;
            SetBatchAllocator();
            return RunBatch(input, output, document, batch);
        case Mode::Serve:
            if (!json) return Usage("--serve needs --json");
            if (report) return Usage("--serve --json takes no --report: its answers are the records");
            SetBatchAllocator();
            return RunServe(document, batch.workersGiven ? batch.workers : 1);
        case Mode::Features: return WriteFeatures(featureKind, input, output, document);
        case Mode::Bench:
            SetBatchAllocator();
            return Bench(input, output, benchCount, document);
        case Mode::None: break;
    }
    return Usage("nothing to do: give --convert, --batch, --serve --json or --inspect");
}
