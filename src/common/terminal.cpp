// SPDX-License-Identifier: Apache-2.0
#include "common/terminal.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING  // older MinGW headers
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#else
#include <unistd.h>
#endif

namespace RayoPdf::Terminal {

namespace {

bool Set(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0';
}

#ifdef _WIN32
HANDLE StandardHandle(int stream) {
    return GetStdHandle(stream == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
}
#else
// Whether a locale name names UTF-8 ("en_US.UTF-8", "C.utf8"), in any case.
bool NamesUtf8(const char* name) {
    for (const char* at = name; *at != '\0'; ++at) {
        if ((at[0] | 0x20) != 'u' || (at[1] | 0x20) != 't' || (at[2] | 0x20) != 'f') continue;
        if (at[3] == '8' || (at[3] == '-' && at[4] == '8')) return true;
    }
    return false;
}
#endif

void AppendCount(std::string& out, uint64_t count, const char* one, const char* many) {
    out += std::to_string(count);
    out += ' ';
    out += count == 1 ? one : many;
}

void AppendTime(std::string& out, double milliseconds) {
    char buf[48];
    if (milliseconds < 1000) {
        std::snprintf(buf, sizeof buf, "%.1f ms", milliseconds);
    } else {
        std::snprintf(buf, sizeof buf, "%.2f s", milliseconds / 1000);
    }
    out += buf;
}

const char* Separator(const TermStyle& style) {
    return style.unicode ? " \xC2\xB7 " : ", ";  // U+00B7 middle dot
}

// "✓ FROM → TO" or "FROM -> TO".
void AppendHead(std::string& out, std::string_view from, std::string_view to, const TermStyle& style) {
    if (style.unicode) {
        out += Paint(style, "32", "\xE2\x9C\x93");  // U+2713 check mark
        out += ' ';
    }
    out += from;
    out += style.unicode ? " \xE2\x86\x92 " : " -> ";  // U+2192 rightwards arrow
    out += to;
}

} // namespace

bool IsTerminal(int stream) {
#ifdef _WIN32
    DWORD mode = 0;
    return GetConsoleMode(StandardHandle(stream), &mode) != 0;
#else
    return isatty(stream) == 1;
#endif
}

TermStyle StyleFor(int stream) {
    TermStyle style;
    if (!IsTerminal(stream)) return style;
    const char* term = std::getenv("TERM");
    style.colour = !Set("NO_COLOR") && !(term != nullptr && std::strcmp(term, "dumb") == 0);
#ifdef _WIN32
    if (style.colour) {
        const HANDLE handle = StandardHandle(stream);
        DWORD mode = 0;
        style.colour = GetConsoleMode(handle, &mode) != 0 &&
                       ((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0 ||
                        SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0);
    }
    style.unicode = GetConsoleOutputCP() == 65001;
#else
    for (const char* name : {"LC_ALL", "LC_CTYPE", "LANG"}) {
        if (!Set(name)) continue;
        style.unicode = NamesUtf8(std::getenv(name));
        break;
    }
#endif
    return style;
}

std::string Paint(const TermStyle& style, std::string_view sgr, std::string_view text) {
    if (!style.colour) return std::string(text);
    std::string out = "\x1b[";
    out += sgr;
    out += 'm';
    out += text;
    out += "\x1b[0m";
    return out;
}

std::string Suggest(std::string_view word, const std::vector<std::string_view>& candidates) {
    const size_t limit = std::min<size_t>(2, word.size() / 3);
    std::vector<size_t> row(word.size() + 1);
    std::string_view best;
    size_t bestDistance = limit + 1;
    for (const std::string_view candidate : candidates) {
        // The distance is at least the difference of the lengths.
        const size_t gap = std::max(candidate.size(), word.size()) - std::min(candidate.size(), word.size());
        if (gap >= bestDistance) continue;
        for (size_t i = 0; i <= word.size(); ++i) row[i] = i;
        for (size_t j = 1; j <= candidate.size(); ++j) {
            size_t diagonal = row[0];
            row[0] = j;
            for (size_t i = 1; i <= word.size(); ++i) {
                const size_t up = row[i];
                row[i] = std::min({row[i] + 1, row[i - 1] + 1, diagonal + (word[i - 1] == candidate[j - 1] ? 0 : 1)});
                diagonal = up;
            }
        }
        if (row[word.size()] < bestDistance) {
            bestDistance = row[word.size()];
            best = candidate;
        }
    }
    return std::string(best);
}

std::string FormatSummary(const SummaryData& data, const TermStyle& style) {
    const char* separator = Separator(style);
    std::string out;
    AppendHead(out, data.input, data.output, style);
    out += separator;
    AppendCount(out, data.pages, "page", "pages");
    out += separator;
    AppendTime(out, data.milliseconds);
    if (data.images != 0) {
        out += separator;
        AppendCount(out, data.images, "image", "images");
    }
    if (data.pagesWithoutText != 0) {
        std::string segment;
        AppendCount(segment, data.pagesWithoutText, "page without text", "pages without text");
        if (data.ocrMissing) segment += " (install the OCR add-on)";
        out += separator;
        out += Paint(style, "33", segment);
    }
    if (data.hiddenText != 0) {
        std::string segment;
        AppendCount(segment, data.hiddenText, "hidden character left out", "hidden characters left out");
        out += separator;
        out += Paint(style, "33", segment);
    }
    out += '\n';
    return out;
}

std::string FormatBatchSummary(uint64_t files, std::string_view folder, uint64_t pages, double milliseconds,
                               uint64_t failed, const TermStyle& style) {
    const char* separator = Separator(style);
    std::string from;
    AppendCount(from, files, "file", "files");
    std::string to(folder);
    if (to.empty() || (to.back() != '/' && to.back() != '\\')) to += '/';
    std::string out;
    AppendHead(out, from, to, style);
    out += separator;
    AppendCount(out, pages, "page", "pages");
    out += separator;
    AppendTime(out, milliseconds);
    if (failed != 0) {
        out += separator;
        out += Paint(style, "31", std::to_string(failed) + " failed");
    }
    out += '\n';
    return out;
}

} // namespace RayoPdf::Terminal
