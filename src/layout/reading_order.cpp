// SPDX-License-Identifier: Apache-2.0
#include "layout/reading_order.h"

#include "common/compiler.h"
#include "common/minmax.h"
#include "common/per_thread.h"
#include "layout/features.h"
#include "layout/lines.h"
#include "layout/model.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace RayoPdf::Layout {
namespace {
// The length of a space character at text[i] (a space, a tab, a no-break space, U+2000..U+200A,
// U+202F or U+3000), else 0.
size_t SpaceAt(std::string_view text, size_t i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c == ' ' || c == '\t') return 1;
    if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA0) return 2;
    if (i + 2 >= text.size()) return 0;
    const unsigned char c1 = static_cast<unsigned char>(text[i + 1]), c2 = static_cast<unsigned char>(text[i + 2]);
    if (c == 0xE2 && c1 == 0x80 && (c2 <= 0x8A || c2 == 0xAF)) return 3;
    if (c == 0xE3 && c1 == 0x80 && c2 == 0x80) return 3;
    return 0;
}

// RunningKey's byte classes: a byte that may start a space (SpaceAt), a digit, a letter that may
// start a roman numeral word, and every other byte, copied (ASCII lowercased).
enum : uint8_t { kKeyCopy, kKeySpace, kKeyDigit, kKeyRoman };
struct KeyClasses {
    uint8_t of[256] = {};
    constexpr KeyClasses() {
        of[' '] = of['\t'] = of[0xC2] = of[0xE2] = of[0xE3] = kKeySpace;
        for (int c = '0'; c <= '9'; ++c) of[c] = kKeyDigit;
        of['i'] = of['v'] = of['x'] = of['I'] = of['V'] = of['X'] = kKeyRoman;
    }
};
constexpr KeyClasses kKeyClasses;

// The repetition key of a header or footer line (§5.2): ASCII lowercased, digit runs and lowercase
// roman-numeral words as '#', white space collapsed. Written in place: a key is never longer than
// its text.
void RunningKey(std::string_view text, std::string& key) {
    const auto roman = [](char c) {
        return c == 'i' || c == 'v' || c == 'x' || c == 'l' || c == 'c' || c == 'I' || c == 'V' || c == 'X' ||
               c == 'L' || c == 'C';
    };
    key.resize(text.size());
    char* const out = &key[0];
    size_t n = 0;
    size_t i = 0;
    bool space = false;
    while (i < text.size()) {
        const char c = text[i];
        const uint8_t kind = kKeyClasses.of[static_cast<unsigned char>(c)];
        if (kind == kKeySpace) {
            if (const size_t s = SpaceAt(text, i)) {
                space = n > 0;
                i += s;
                continue;
            }
        }
        if (space) out[n++] = ' ', space = false;
        if (kind == kKeyDigit) {
            while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
            out[n++] = '#';
            continue;
        }
        // A word of roman numerals only.
        if (kind == kKeyRoman && (n == 0 || out[n - 1] == ' ')) {
            size_t j = i;
            while (j < text.size() && roman(text[j])) ++j;
            if (j - i <= 6 && (j == text.size() || text[j] == ' ')) {
                out[n++] = '#';
                i = j;
                continue;
            }
        }
        out[n++] = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        ++i;
    }
    key.resize(n);
}

// A page number line: "#", "- # -", "page #", "# of #", "# / #", "[#]" ...
bool IsPageNumberKey(const std::string& key) {
    bool number = false;
    size_t i = 0;
    while (i < key.size()) {
        const char c = key[i];
        if (c == '#') {
            number = true;
            ++i;
            continue;
        }
        if (key.compare(i, 4, "page") == 0) {
            i += 4;
            continue;
        }
        // The word for page, its abbreviations and the "of" of other languages ("Página 6 de 12",
        // "Seite 3 von 9", "Strona 2 z 5").
        static constexpr std::string_view kWords[] = {"p\xC3\xA1gina", "pagina", "seite", "strona", "strana", "pag.",
                                                      "s.", "de", "von", "sur", "z"};
        size_t word = 0;
        for (const std::string_view w : kWords) {
            const size_t end = i + w.size();
            if (key.compare(i, w.size(), w) == 0 && (end == key.size() || key[end] == ' ' || key[end] == '#')) {
                word = w.size();
                break;
            }
        }
        if (word > 0) {
            i += word;
            continue;
        }
        if (key.compare(i, 2, "of") == 0) {
            i += 2;
            continue;
        }
        if (key.compare(i, 1, "p") == 0 && (i + 1 == key.size() || key[i + 1] == '.' || key[i + 1] == ' ')) {
            ++i;
            continue;
        }
        // A supplement's or an electronic page's number: "S84", "e123".
        if ((c == 's' || c == 'e') && i + 1 < key.size() && key[i + 1] == '#' && (i == 0 || key[i - 1] == ' ')) {
            ++i;
            continue;
        }
        if (std::string_view(" -/|.,:()[]").find(c) != std::string_view::npos) {
            ++i;
            continue;
        }
        // En and em dashes.
        if (key.compare(i, 3, "\xE2\x80\x93") == 0 || key.compare(i, 3, "\xE2\x80\x94") == 0) {
            i += 3;
            continue;
        }
        return false;
    }
    return number;
}

// A folio at either end of a running head or foot: "38 Chapter title", "Journal title 39". A
// leading number must have two digits or be roman, since "3 Methods" is a numbered heading. A
// literal '#' in the text ("# a comment") is no number.
bool HasFolio(const std::string& key, std::string_view text) {
    if (key.size() < 3 || text.empty()) return false;
    if (key.compare(key.size() - 2, 2, " #") == 0) return text.back() != '#';
    if (key.compare(0, 2, "# ") != 0) return false;
    size_t digits = 0;
    while (digits < text.size() && text[digits] >= '0' && text[digits] <= '9') ++digits;
    return digits >= 2 || (digits == 0 && text[0] != '#');
}

// Publication metadata in a running head or foot: a URL, a DOI, a copyright or licence notice, a
// download stamp, an ISSN. ASCII case is folded; the copyright sign is matched as UTF-8. One pass:
// the words are tried where the text has their first two characters (kMetadataSecond).
struct MetadataSecond {
    // Per byte that starts a word (either ASCII case), the word's second byte, lowercase; else 0.
    char of[256] = {};
    constexpr MetadataSecond() {
        const char pairs[][2] = {{'h', 't'}, {'w', 'w'}, {'d', 'o'}, {'c', 'o'}, {'i', 's'}, {'r', 'i'}, {'l', 'i'}};
        for (const auto& p : pairs) {
            of[static_cast<unsigned char>(p[0])] = p[1];
            of[static_cast<unsigned char>(p[0] - 'a' + 'A')] = p[1];
        }
        of[0xC2] = '\xA9';
    }
};
constexpr MetadataSecond kMetadataSecond;

bool IsMetadata(std::string_view text) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    // Whether `word`, whose first character text[i] matches, is at i.
    const auto at = [&](size_t i, std::string_view word) {
        if (word.size() > text.size() - i) return false;
        for (size_t j = 1; j < word.size(); ++j)
            if (lower(text[i + j]) != word[j]) return false;
        return true;
    };
    // Every word has two bytes at least: none starts at the last byte.
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        const char second = kMetadataSecond.of[static_cast<unsigned char>(text[i])];
        if (second == 0 || lower(text[i + 1]) != second) continue;
        bool found = false;
        switch (lower(text[i])) {
        case 'h': found = at(i, "http"); break;
        case 'w': found = at(i, "www."); break;
        case 'd': found = at(i, "doi") || at(i, "downloaded"); break;
        case 'c': found = at(i, "copyright"); break;
        case 'i': found = at(i, "issn"); break;
        case 'r': found = at(i, "rights reserved"); break;
        case 'l': found = at(i, "license") || at(i, "licence"); break;
        case '\xC2': found = at(i, "\xC2\xA9"); break;
        default: break;
        }
        if (found) return true;
    }
    return false;
}

// A patent's running head: "US 2020/0159120 A1  May 21, 2020", "US 9,523,914 B2", "EP 2 000 001 B1"
// (an office's code, the publication number with separators in its digits, a kind code; OCR reads
// "A1" as "Al"), or a drawing sheet's "Patent Application Publication ... Sheet 4 of 6 ..." and
// "U.S. Patent ... Sheet 6 of 24 ...". The bare number under a front page's barcode
// ("US 20200081341A1") has no separator: no head.
bool IsPatentHead(std::string_view text) {
    if (text.compare(0, 30, "Patent Application Publication") == 0 || text.compare(0, 11, "U.S. Patent") == 0)
        return text.find(" Sheet ") != std::string_view::npos;
    if (text.size() < 12 || text[0] < 'A' || text[0] > 'Z' || text[1] < 'A' || text[1] > 'Z' || text[2] != ' ') return false;
    const auto digit = [&](size_t i) { return i < text.size() && text[i] >= '0' && text[i] <= '9'; };
    size_t i = 3, digits = 0, separators = 0;
    for (; i < text.size(); ++i) {
        if (digit(i))
            ++digits;
        else if (digits > 0 && (text[i] == '/' || text[i] == ',' || text[i] == ' ') && digit(i + 1))
            ++separators;
        else
            break;
    }
    if (digits < 7 || separators == 0 || i + 2 >= text.size() || text[i] != ' ') return false;
    const char kind = text[i + 1], code = text[i + 2];
    return (kind == 'A' || kind == 'B' || kind == 'C') && ((code >= '1' && code <= '9') || code == 'l' || code == 'I') &&
           (i + 3 == text.size() || text[i + 3] == ' ');
}

struct KeyCount {
    int total = 0;
    int odd = 0;
    int even = 0;
    int lastPage = -1;
};

// The running keys of a document's band lines with their counts: a key is its side ('T' top, 'B'
// bottom) and its text, whose bytes are copied once into a pool. Open addressing over the keys'
// hashes, at most half the slots full.
class RunningKeys {
public:
    // The index of the key, made on its first sight.
    uint32_t Add(char side, std::string_view key) {
        if ((entries_.size() + 1) * 2 > slots_.size()) Grow();
        const size_t hash = Hash(side, key);
        size_t slot = hash & (slots_.size() - 1);
        for (; slots_[slot] != 0; slot = (slot + 1) & (slots_.size() - 1)) {
            const uint32_t index = slots_[slot] - 1;
            if (Equal(entries_[index], hash, side, key)) return index;
        }
        const auto index = static_cast<uint32_t>(entries_.size());
        entries_.push_back(Entry{hash, static_cast<uint32_t>(pool_.size()), static_cast<uint32_t>(key.size()), side, {}});
        pool_.append(key);
        slots_[slot] = index + 1;
        return index;
    }
    // The key's count, or null for a key never added. Out of line: the edge-row features look a
    // key up only on documents of two pages or more.
    RAYOPDF_NOINLINE const KeyCount* Find(char side, std::string_view key) const {
        if (slots_.empty()) return nullptr;
        const size_t hash = Hash(side, key);
        for (size_t slot = hash & (slots_.size() - 1); slots_[slot] != 0; slot = (slot + 1) & (slots_.size() - 1)) {
            const Entry& entry = entries_[slots_[slot] - 1];
            if (Equal(entry, hash, side, key)) return &entry.count;
        }
        return nullptr;
    }
    KeyCount& Count(uint32_t index) { return entries_[index].count; }

private:
    struct Entry {
        size_t hash;
        uint32_t at, length;  // the key's bytes in pool_
        char side;
        KeyCount count;
    };
    static size_t Hash(char side, std::string_view key) {
        return std::hash<std::string_view>{}(key) * 31 + static_cast<unsigned char>(side);
    }
    bool Equal(const Entry& entry, size_t hash, char side, std::string_view key) const {
        return entry.hash == hash && entry.side == side && std::string_view(pool_.data() + entry.at, entry.length) == key;
    }
    void Grow() {
        slots_.assign(slots_.empty() ? 64 : slots_.size() * 2, 0);
        const size_t mask = slots_.size() - 1;
        for (uint32_t index = 0; index < entries_.size(); ++index) {
            size_t slot = entries_[index].hash & mask;
            while (slots_[slot] != 0) slot = (slot + 1) & mask;
            slots_[slot] = index + 1;
        }
    }
    std::string pool_;
    std::vector<Entry> entries_;
    std::vector<uint32_t> slots_;  // entry index + 1; 0 is a free slot
};

// A horizontal rule of the page: a thin filled rectangle or a stroked horizontal line.
struct Rule {
    float y, x0, x1;
};

// The largest region ordered by Breuel's partial order, whose cost grows with the cube of its
// lines: larger regions are cut row by row instead.
constexpr size_t kTopologicalMax = 200;
constexpr size_t kOverWords = (kTopologicalMax + 63) / 64;
// Line pairs InsetColumns compares at most, candidates against a region's lines and again insets
// against the candidates adjoining them.
constexpr uint64_t kInsetChecks = uint64_t(1) << 18;

// A line of running text rather than a label or a formula's piece: twelve characters and eight
// ems wide at least.
bool RunningText(const Line& l) { return l.chars >= 12 && l.u1 - l.u0 >= 8 * l.size; }

// The index of the lowest set bit of m (m != 0).
int LowestBit(uint64_t m) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctzll(m);
#else
    int n = 0;
    for (; !(m & 1); m >>= 1) n++;
    return n;
#endif
}

// std::sort of [first, last) by `less`, a total order (every caller breaks ties by the index, so
// that every standard library's sort gives the same order), skipped when each element is already
// before the next.
template <class Less>
void SortUnlessOrdered(std::vector<uint32_t>::iterator first, std::vector<uint32_t>::iterator last, Less less) {
    bool ordered = true;
    for (auto it = first; ordered && last - it >= 2; ++it) ordered = less(*it, *(it + 1));
    if (!ordered) std::sort(first, last, less);
}

// Cut's vectors for one depth of its recursion, kept by each thread between pages so that a cut
// allocates none of them anew: a Cut frame uses its depth's only, the cuts it recurses into
// deeper ones.
constexpr int kMaxCutDepth = 48;
struct CutLevel {
    std::vector<size_t> xCuts, yCuts, ruleCuts;
    std::vector<uint32_t> byY, byRule, soft, part;
};
struct CutLevels {
    CutLevel level[kMaxCutDepth + 1];
};

struct Orderer {
    PageData& page;
    std::vector<uint32_t>& out;
    uint32_t obstacleFrom;  // lines from this index on are figures added as obstacles
    std::vector<Rule> rules;
    std::vector<uint32_t> scratch;
    std::vector<float> gaps_;
    // CrossLines' lines in baseline order: what its scan reads of each, and whether it is wide.
    struct Crossing {
        float baseline, u0, u1, size;
        bool wide;
    };
    std::vector<Crossing> crossing_;

    const Line& L(uint32_t i) const { return page.lines[i]; }

    void CollectRules() {
        rules.clear();
        for (const Shape& s : page.shapes) {
            if (s.kind == ShapeKind::Other || s.y1 - s.y0 > 3 || s.x1 - s.x0 < 20) continue;
            if (rules.size() >= 4096) break;
            rules.push_back(Rule{(s.y0 + s.y1) / 2, s.x0, s.x1});
        }
    }

    // Horizontal rules running across a region that also has column gaps make it a ruled table
    // (algorithms §6.7): it is read row by row, cutting at the rules, and its lines are marked.
    bool SplitAtRules(std::vector<uint32_t>& items, std::vector<size_t>& cuts) {
        cuts.clear();
        if (rules.empty() || L(items[0]).dir != 0) return false;
        float u0 = INFINITY, u1 = -INFINITY, vb = INFINITY, vt = -INFINITY;
        for (uint32_t i : items) {
            u0 = Fmin(u0, L(i).u0), u1 = Fmax(u1, L(i).u1);
            vb = Fmin(vb, L(i).vb), vt = Fmax(vt, L(i).vt);
        }
        const float width = u1 - u0;
        SortUnlessOrdered(items.begin(), items.end(), [&](uint32_t a, uint32_t b) {
            if (L(a).vt != L(b).vt) return L(a).vt > L(b).vt;
            return L(a).u0 != L(b).u0 ? L(a).u0 < L(b).u0 : a < b;
        });
        float bottom = L(items[0]).vb;
        for (size_t k = 1; k < items.size(); ++k) {
            const float top = L(items[k]).vt;
            for (const Rule& r : rules) {
                if (r.y <= vb || r.y >= vt) continue;
                if (Fmin(r.x1, u1) - Fmax(r.x0, u0) < 0.6f * width) continue;
                if (r.y >= top - 1 && r.y <= bottom + 1) {
                    cuts.push_back(k);
                    break;
                }
            }
            bottom = Fmin(bottom, L(items[k]).vb);
        }
        if (cuts.empty()) return false;
        for (uint32_t i : items) page.lines[i].flags |= kLineTable;
        return true;
    }

    float MedianSize(const std::vector<uint32_t>& items) {
        scratch.assign(items.begin(), items.end());
        auto mid = scratch.begin() + static_cast<std::ptrdiff_t>(scratch.size() / 2);
        std::nth_element(scratch.begin(), mid, scratch.end(),
                         [&](uint32_t a, uint32_t b) { return L(a).size < L(b).size; });
        return L(*mid).size;
    }

    // Rows top to bottom (baselines within 0.4 em), each left to right.
    void Fallback(std::vector<uint32_t>& items) {
        SortUnlessOrdered(items.begin(), items.end(), [&](uint32_t a, uint32_t b) {
            if (L(a).baseline != L(b).baseline) return L(a).baseline > L(b).baseline;
            return L(a).u0 != L(b).u0 ? L(a).u0 < L(b).u0 : a < b;
        });
        size_t at = 0;
        while (at < items.size()) {
            const Line& head = L(items[at]);
            size_t end = at + 1;
            while (end < items.size() && head.baseline - L(items[end]).baseline <= 0.4f * head.size) ++end;
            SortUnlessOrdered(items.begin() + static_cast<std::ptrdiff_t>(at), items.begin() + static_cast<std::ptrdiff_t>(end),
                              [&](uint32_t a, uint32_t b) { return L(a).u0 != L(b).u0 ? L(a).u0 < L(b).u0 : a < b; });
            at = end;
        }
        out.insert(out.end(), items.begin(), items.end());
    }

    // Groups of `items` split at vertical whitespace gaps of at least `minGap` (x projection).
    void SplitX(std::vector<uint32_t>& items, float minGap, std::vector<size_t>& cuts) {
        cuts.clear();
        SortUnlessOrdered(items.begin(), items.end(),
                          [&](uint32_t a, uint32_t b) { return L(a).u0 != L(b).u0 ? L(a).u0 < L(b).u0 : a < b; });
        float right = L(items[0]).u1;
        for (size_t k = 1; k < items.size(); ++k) {
            if (L(items[k]).u0 - right >= minGap) cuts.push_back(k);
            right = Fmax(right, L(items[k]).u1);
        }
    }

    // Like SplitX, on extents shrunk by up to 0.7 em at both ends: punctuation hanging into a
    // narrow gutter (LaTeX protrudes quotes and hyphens) closes the exact gap.
    void SplitXSoft(std::vector<uint32_t>& items, float size, std::vector<size_t>& cuts) {
        cuts.clear();
        const auto shrink = [&](uint32_t i) { return Fmin(0.7f * size, 0.25f * (L(i).u1 - L(i).u0)); };
        SortUnlessOrdered(items.begin(), items.end(), [&](uint32_t a, uint32_t b) {
            const float ka = L(a).u0 + shrink(a), kb = L(b).u0 + shrink(b);
            return ka != kb ? ka < kb : a < b;
        });
        float right = L(items[0]).u1 - shrink(items[0]);
        for (size_t k = 1; k < items.size(); ++k) {
            if (L(items[k]).u0 + shrink(items[k]) - right >= 1.0f) cuts.push_back(k);
            right = Fmax(right, L(items[k]).u1 - shrink(items[k]));
        }
    }

    // Groups split at horizontal whitespace gaps (y projection), top first. Only the widest gaps
    // (at least half the widest) cut at one level, as XY-cut cuts at the widest valley: cutting at
    // every narrow gap between aligned rows would slice through columns that the next level
    // separates.
    void SplitY(std::vector<uint32_t>& items, std::vector<size_t>& cuts) {
        cuts.clear();
        SortUnlessOrdered(items.begin(), items.end(), [&](uint32_t a, uint32_t b) {
            if (L(a).vt != L(b).vt) return L(a).vt > L(b).vt;
            return L(a).u0 != L(b).u0 ? L(a).u0 < L(b).u0 : a < b;
        });
        gaps_.clear();
        float bottom = L(items[0]).vb;
        float widest = 0;
        for (size_t k = 1; k < items.size(); ++k) {
            const float gap = bottom - L(items[k]).vt;
            if (gap > 0) {
                cuts.push_back(k);
                gaps_.push_back(gap);
                widest = Fmax(widest, gap);
            }
            bottom = Fmin(bottom, L(items[k]).vb);
        }
        size_t kept = 0;
        for (size_t c = 0; c < cuts.size(); ++c)
            if (gaps_[c] >= 0.5f * widest) cuts[kept++] = cuts[c];
        cuts.resize(kept);
    }

    // Columns of running text: at least two groups of several lines that mostly fill their width
    // (Breuel's gutters are bounded by text on both sides); table columns of short cells are not.
    bool ColumnsLike(const std::vector<uint32_t>& items, const std::vector<size_t>& cuts, float size) {
        int texty = 0;
        size_t begin = 0;
        bool previousTexty = false;
        for (size_t c = 0; c <= cuts.size(); ++c) {
            const size_t end = c < cuts.size() ? cuts[c] : items.size();
            // A tall gutter beside a column of text: a column of short lines (a list, a column
            // of headings and items) next to it is a column too, unless its lines sit on the
            // text's baselines like the cells of a table row.
            const bool tall = c > 0 && TallGutter(items, c == 1 ? 0 : cuts[c - 2], cuts[c - 1], end, size);
            bool isTexty = false;
            if (end - begin >= 3) {
                float u0 = L(items[begin]).u0, u1 = L(items[begin]).u1;
                for (size_t k = begin; k < end; ++k) u0 = Fmin(u0, L(items[k]).u0), u1 = Fmax(u1, L(items[k]).u1);
                // Weighted by characters: display formulas and figure labels inside a column are
                // many short lines with few characters.
                // A group of long lines (prose averages 25 characters a line or more, table cells
                // far fewer) is text even when its lines have different widths, as when it holds
                // columns of its own.
                uint32_t chars = 0, full = 0, lines = 0;
                for (size_t k = begin; k < end; ++k) {
                    chars += L(items[k]).chars;
                    lines += L(items[k]).chars > 0;
                    if (L(items[k]).u1 - L(items[k]).u0 >= 0.5f * (u1 - u0)) full += L(items[k]).chars;
                }
                isTexty = u1 - u0 >= 8 * size && chars > 0 && (full * 2 >= chars || chars >= 25 * lines);
                texty += isTexty;
            }
            if (tall && (isTexty || previousTexty)) return true;
            previousTexty = isTexty;
            begin = end;
        }
        return texty >= 2;
    }

    // Two neighbouring groups items[a, b) and items[b, c), each of several lines, side by side
    // over most of the shorter one's height, with few lines of one on a baseline of the other.
    bool TallGutter(const std::vector<uint32_t>& items, size_t a, size_t b, size_t c, float size) {
        if (b - a < 6 || c - b < 6 || b - a > 512 || c - b > 512) return false;
        float lb = INFINITY, lt = -INFINITY, rb = INFINITY, rt = -INFINITY;
        for (size_t k = a; k < b; ++k) lb = Fmin(lb, L(items[k]).vb), lt = Fmax(lt, L(items[k]).vt);
        for (size_t k = b; k < c; ++k) rb = Fmin(rb, L(items[k]).vb), rt = Fmax(rt, L(items[k]).vt);
        if (Fmin(lt, rt) - Fmax(lb, rb) < 0.5f * Fmin(lt - lb, rt - rb)) return false;
        size_t mates = 0;
        for (size_t k = a; k < b; ++k)
            for (size_t j = b; j < c; ++j)
                if (std::fabs(L(items[k]).baseline - L(items[j]).baseline) <= 0.3f * size) {
                    mates++;
                    break;
                }
        return mates * 2 < b - a;
    }


    // A narrow group of short items, each on the baseline of a line of the group to its right,
    // is a column of labels (reference numbers "[12]", line numbers, enumerators set apart by a
    // tab), not a column of text: it is read row by row with the text it labels, so the cut
    // between them goes.
    void DropLabelCuts(const std::vector<uint32_t>& items, std::vector<size_t>& cuts, float size) {
        size_t kept = 0;
        for (size_t c = 0; c < cuts.size(); ++c) {
            const size_t begin = c == 0 ? 0 : cuts[c - 1];
            const size_t end = cuts[c];
            const size_t next = c + 1 < cuts.size() ? cuts[c + 1] : items.size();
            float u0 = INFINITY, u1 = -INFINITY;
            for (size_t k = begin; k < end; ++k) u0 = Fmin(u0, L(items[k]).u0), u1 = Fmax(u1, L(items[k]).u1);
            bool labels = u1 - u0 <= 4 * size && end - begin <= 128 && next - end <= 2048;
            for (size_t k = begin; k < end && labels; ++k) {
                const Line& label = L(items[k]);
                bool mate = false;
                for (size_t j = end; j < next && !mate; ++j) {
                    const Line& l = L(items[j]);
                    mate = std::fabs(l.baseline - label.baseline) <= 0.3f * label.size && l.u0 - label.u1 <= 3 * size;
                }
                labels = mate;
            }
            if (!labels) cuts[kept++] = cuts[c];
        }
        cuts.resize(kept);
    }

    void Cut(std::vector<uint32_t>& items, int depth) {
        if (items.size() <= 1 || depth > kMaxCutDepth) {
            Fallback(items);
            return;
        }
        CutLevel& level = PerThread<CutLevels>().level[depth];
        const float size = MedianSize(items);
        std::vector<size_t>& xCuts = level.xCuts;
        std::vector<size_t>& yCuts = level.yCuts;
        std::vector<uint32_t>& byY = level.byY;
        byY.assign(items.begin(), items.end());
        SplitY(byY, yCuts);
        // LaTeX's 10 pt gutter narrows to 7 pt where hyphens protrude: half an em suffices, since
        // word gaps never reach this stage (lines are whole runs of words).
        SplitX(items, Fmax(3.0f, 0.5f * size), xCuts);
        DropLabelCuts(items, xCuts, size);
        if (!xCuts.empty() && (yCuts.empty() || ColumnsLike(items, xCuts, size))) {
            std::vector<size_t>& ruleCuts = level.ruleCuts;
            std::vector<uint32_t>& byRule = level.byRule;
            byRule.assign(items.begin(), items.end());
            if (SplitAtRules(byRule, ruleCuts)) {
                Recurse(byRule, ruleCuts, depth);
                return;
            }
            Recurse(items, xCuts, depth);
            return;
        }
        // A figure, its caption or a pull quote set into a gutter, with column text wrapped around
        // it, hides the gutter: the columns found without it come first, as a gutter does.
        if (xCuts.empty() && items.size() >= 6 && InsetColumns(items, size, depth)) return;
        if (xCuts.empty() && items.size() >= 6) {
            std::vector<uint32_t>& soft = level.soft;
            soft.assign(items.begin(), items.end());
            SplitXSoft(soft, size, xCuts);
            DropLabelCuts(soft, xCuts, size);
            if (!xCuts.empty() && ColumnsLike(soft, xCuts, size)) {
                Recurse(soft, xCuts, depth);
                return;
            }
        }
        // Whitespace no wider than the space between lines is no paragraph or section break: a
        // y cut there would slice columns into rows, so columns found with their bridging lines
        // set aside come first.
        float widest = 0;
        for (float g : gaps_) widest = Fmax(widest, g);
        if ((yCuts.empty() || widest < size) && MaskedColumns(items, size, depth)) return;
        if (!yCuts.empty() && widest < size && Topological(items)) return;
        if (!yCuts.empty()) {
            Recurse(byY, yCuts, depth);
            return;
        }
        // Figures keep a column's whitespace from reading as a page-wide gap; a region they make
        // uncuttable (text beside and between figures) is cut again without them.
        size_t text = 0;
        for (uint32_t i : items) text += i < obstacleFrom;
        if (text < items.size() && text >= 2) {
            items.erase(std::remove_if(items.begin(), items.end(), [&](uint32_t i) { return i >= obstacleFrom; }),
                        items.end());
            Cut(items, depth + 1);
            return;
        }
        Fallback(items);
    }

    // Breuel's partial order (algorithms §5.1), for a region whose columns no cut separates (text
    // flowing around a figure set into both columns, a box straddling a gutter): a comes before b
    // when they overlap horizontally and a is above b, or when a lies wholly left of b and no line
    // between them vertically overlaps both. Lines are taken in that order, topmost first among
    // those free. Regions without two lines of text side by side (labels beside their entries do not
    // count), or too large for the cubic order, are left to the y cuts.
    bool Topological(const std::vector<uint32_t>& items) {
        const size_t n = items.size();
        if (n < 3 || n > kTopologicalMax) return false;
        bool side = false;
        for (size_t a = 0; a < n && !side; ++a)
            for (size_t b = a + 1; b < n && !side; ++b) {
                const Line& la = L(items[a]);
                const Line& lb = L(items[b]);
                side = la.vb < lb.vt && lb.vb < la.vt && (la.u1 <= lb.u0 || lb.u1 <= la.u0) &&
                       la.u1 - la.u0 >= 6 * la.size && lb.u1 - lb.u0 >= 6 * lb.size;
            }
        if (!side) return false;
        std::vector<uint32_t> v(items);
        SortUnlessOrdered(v.begin(), v.end(), [&](uint32_t a, uint32_t b) {
            if (L(a).baseline != L(b).baseline) return L(a).baseline > L(b).baseline;
            return L(a).u0 != L(b).u0 ? L(a).u0 < L(b).u0 : a < b;
        });
        // The lines' boxes in v's order, read by every pair below.
        struct Box {
            float u0, u1, baseline, size;
        };
        std::vector<Box> box(n);
        for (size_t k = 0; k < n; ++k) {
            const Line& l = L(v[k]);
            box[k] = Box{l.u0, l.u1, l.baseline, l.size};
        }
        // over[a * kOverWords + c / 64] bit c % 64: line v[c] overlaps line v[a] horizontally, built
        // for a line when a pair with lines between them first needs it. A line c between a and b
        // comes between them when it overlaps both and lies between their baselines: the lines set
        // in the bits of both are tested.
        std::vector<uint64_t> over;  // allocated with the first row built
        std::vector<uint8_t> built;
        const auto overlaps = [&](size_t a) {
            if (built.empty()) built.assign(n, 0), over.assign(n * kOverWords, 0);
            if (built[a]) return;
            built[a] = 1;
            const Box& la = box[a];
            for (size_t c = 0; c < n; ++c)
                if (box[c].u0 < la.u1 && box[c].u1 > la.u0) over[a * kOverWords + c / 64] |= uint64_t(1) << (c % 64);
        };
        std::vector<uint8_t> edge(n * n, 0);
        std::vector<uint32_t> indegree(n, 0);
        // Each pair once, both directions: a before b, b before a.
        for (size_t a = 0; a < n; ++a) {
            const Box la = box[a];
            for (size_t b = a + 1; b < n; ++b) {
                const Box lb = box[b];
                const float tolerance = 0.3f * Fmin(la.size, lb.size);
                bool ab = false, ba = false;
                if (la.u0 < lb.u1 && lb.u0 < la.u1) {
                    ab = la.baseline > lb.baseline + tolerance;
                    ba = lb.baseline > la.baseline + tolerance;
                } else {
                    // One wholly left of the other (each, for boxes of no width): it comes first
                    // unless a line between them overlaps both.
                    const bool aLeft = la.u1 <= lb.u0, bLeft = lb.u1 <= la.u0;
                    if (!aLeft && !bLeft) continue;
                    bool clear = true;
                    const size_t from = a + 1, to = b;
                    if (to > from) {
                        const float high = Fmax(la.baseline, lb.baseline) - tolerance;
                        const float low = Fmin(la.baseline, lb.baseline) + tolerance;
                        overlaps(a), overlaps(b);
                        for (size_t w = from / 64; w * 64 < to && clear; ++w) {
                            uint64_t m = over[a * kOverWords + w] & over[b * kOverWords + w];
                            if (w == from / 64) m &= ~uint64_t(0) << (from % 64);
                            if ((w + 1) * 64 > to) m &= (uint64_t(1) << (to % 64)) - 1;
                            for (; m && clear; m &= m - 1) {
                                const float c = box[w * 64 + static_cast<size_t>(LowestBit(m))].baseline;
                                clear = c >= high || c <= low;
                            }
                        }
                    }
                    ab = aLeft && clear;
                    ba = bLeft && clear;
                }
                if (ab) {
                    edge[a * n + b] = 1;
                    indegree[b]++;
                }
                if (ba) {
                    edge[b * n + a] = 1;
                    indegree[a]++;
                }
            }
        }
        // v is sorted top first: the first free line is the topmost. A cycle (possible with
        // overlapping boxes) is broken by taking the topmost line left. Lines before `first` are
        // done or not free.
        std::vector<uint8_t> done(n, 0);
        size_t first = 0;
        for (size_t step = 0; step < n; ++step) {
            size_t pick = n;
            for (size_t k = first; k < n && pick == n; ++k)
                if (!done[k] && indegree[k] == 0) pick = k;
            first = std::min(pick + 1, n);
            for (size_t k = 0; k < n && pick == n; ++k)
                if (!done[k]) pick = k;
            done[pick] = 1;
            out.push_back(v[pick]);
            const uint8_t* const row = edge.data() + pick * n;
            for (size_t b = 0; b < n; ++b)
                if (row[b] && indegree[b] > 0 && --indegree[b] == 0) first = std::min(first, b);
        }
        return true;
    }

    // Lines that bridge a gutter inside a region (XY-Cut++'s cross-layout lines: a line
    // overlapping, near its baseline, two substantial lines that do not overlap each other):
    // headlines over some columns of a newspaper page, a line run across a gutter. Fills `cross`
    // and `rest`.
    void CrossLines(const std::vector<uint32_t>& items, std::vector<uint32_t>& cross, std::vector<uint32_t>& rest) {
        cross.clear();
        rest.clear();
        float left = INFINITY, right = -INFINITY;
        scratch.clear();
        for (uint32_t i : items) {
            left = Fmin(left, L(i).u0), right = Fmax(right, L(i).u1);
            if (L(i).count > 0) scratch.push_back(i);
        }
        float median = 0;
        if (!scratch.empty()) {
            auto mid = scratch.begin() + static_cast<std::ptrdiff_t>(scratch.size() / 2);
            std::nth_element(scratch.begin(), mid, scratch.end(),
                             [&](uint32_t a, uint32_t b) { return L(a).u1 - L(a).u0 < L(b).u1 - L(b).u0; });
            median = L(*mid).u1 - L(*mid).u0;
        }
        // Substantial: a quarter of the region, or most of a typical line when the region holds
        // many narrow columns.
        const float wide = Fmin(0.25f * (right - left), 0.6f * median);
        scratch.assign(items.begin(), items.end());
        std::sort(scratch.begin(), scratch.end(), [&](uint32_t a, uint32_t b) {
            return L(a).baseline != L(b).baseline ? L(a).baseline > L(b).baseline : a < b;
        });
        crossing_.resize(scratch.size());
        for (size_t j = 0; j < scratch.size(); ++j) {
            const Line& l = L(scratch[j]);
            crossing_[j] = Crossing{l.baseline, l.u0, l.u1, l.size, !(l.u1 - l.u0 < wide)};
        }
        const Crossing* const lines = crossing_.data();
        const size_t n = crossing_.size();
        size_t from = 0;
        for (size_t k = 0; k < n; ++k) {
            const Crossing& lf = lines[k];
            const float window = 6 * lf.size;
            while (from < k && lines[from].baseline - lf.baseline > window) ++from;
            float minRight = INFINITY, maxLeft = -INFINITY;
            for (size_t j = from; j < n; ++j) {
                const Crossing& lg = lines[j];
                if (lf.baseline - lg.baseline > window) break;
                if (j == k || !lg.wide || lg.u1 <= lf.u0 || lg.u0 >= lf.u1) continue;
                if (std::fabs(lg.baseline - lf.baseline) > window) continue;
                minRight = Fmin(minRight, lg.u1);
                maxLeft = Fmax(maxLeft, lg.u0);
            }
            (maxLeft > minRight ? cross : rest).push_back(scratch[k]);
        }
    }

    // A region no gutter crosses cleanly: its columns found with the bridging lines set aside,
    // each bridging line then read with the column it starts in. Returns whether it cut.
    bool MaskedColumns(const std::vector<uint32_t>& items, float size, int depth) {
        if (items.size() < 6 || items.size() > 2000) return false;
        std::vector<uint32_t> cross, rest;
        CrossLines(items, cross, rest);
        if (cross.empty() || rest.size() < 6) return false;
        std::vector<size_t> cuts;
        SplitX(rest, Fmax(3.0f, 0.5f * size), cuts);
        DropLabelCuts(rest, cuts, size);
        if (cuts.empty() || !ColumnsLike(rest, cuts, size)) return false;
        // The columns' left edges, to place the bridging lines.
        std::vector<std::vector<uint32_t>> groups(cuts.size() + 1);
        std::vector<float> starts;
        size_t begin = 0;
        for (size_t c = 0; c <= cuts.size(); ++c) {
            const size_t end = c < cuts.size() ? cuts[c] : rest.size();
            groups[c].assign(rest.begin() + static_cast<std::ptrdiff_t>(begin), rest.begin() + static_cast<std::ptrdiff_t>(end));
            starts.push_back(L(rest[begin]).u0);
            begin = end;
        }
        for (uint32_t f : cross) {
            size_t g = 0;
            while (g + 1 < starts.size() && L(f).u0 >= starts[g + 1]) ++g;
            groups[g].push_back(f);
        }
        for (std::vector<uint32_t>& group : groups) Cut(group, depth + 1);
        return true;
    }

    // A line that may be an inset of a region whose body text is set in `size`: a figure, or a line
    // in another size.
    bool InsetCandidate(uint32_t f, float size) const {
        const Line& lf = L(f);
        return f >= obstacleFrom || (lf.count > 0 && std::fabs(lf.size - size) > 0.1f * size);
    }

    // An inset candidate with the region's body text wrapped around it: a figure, or a line of
    // running text (RunningText), with a line of that text, four ems wide at least and no figure's
    // own text, beside it on each side, overlapping its height. A figure set into two columns, its
    // caption and a pull quote are.
    bool Wrapped(uint32_t f, const std::vector<uint32_t>& items, float size) const {
        const Line& lf = L(f);
        if (f < obstacleFrom && !RunningText(lf)) return false;
        const float u0 = lf.u0, u1 = lf.u1, vb = lf.vb, vt = lf.vt;
        bool left = false, right = false;
        for (uint32_t g : items) {
            // The cheap geometric tests first: most lines lie above or below f.
            const Line& lg = L(g);
            if (!(lg.vb < vt && vb < lg.vt)) continue;
            const bool isLeft = lg.u1 <= u0, isRight = lg.u0 >= u1;
            if (!(isLeft || isRight) || g == f || lg.count == 0 || (lg.flags & (kLineAllMono | kLineFigure)) ||
                std::fabs(lg.size - size) > 0.1f * size || lg.u1 - lg.u0 < 4 * lg.size)
                continue;
            left = left || isLeft;
            right = right || isRight;
            if (left && right) return true;
        }
        return false;
    }

    // A region whose gutters its insets cover: the candidates wrapped by its text (Wrapped), with
    // the other candidates that adjoin them above or below (a caption's lines beside a paragraph
    // break). Its columns found without them are read in turn, the insets of each column (those
    // starting in it) after its text, top to bottom. Returns whether it cut. A region whose line
    // pairs to compare exceed kInsetChecks has no insets (fails closed).
    bool InsetColumns(const std::vector<uint32_t>& items, float size, int depth) {
        size_t candidates = 0;
        bool wrapped = false;
        for (uint32_t i : items) candidates += InsetCandidate(i, size);
        if (candidates == 0 || uint64_t(candidates) * items.size() > kInsetChecks) return false;
        for (size_t k = 0; k < items.size() && !wrapped; ++k)
            wrapped = InsetCandidate(items[k], size) && Wrapped(items[k], items, size);
        if (!wrapped) return false;
        std::vector<uint32_t> insets, others, rest;
        for (uint32_t i : items)
            if (InsetCandidate(i, size)) (Wrapped(i, items, size) ? insets : others).push_back(i);
        // Adjoining: overlapping horizontally, at most 1.5 sizes apart vertically.
        uint64_t budget = kInsetChecks;
        for (bool grew = true; grew;) {
            grew = false;
            for (uint32_t& o : others) {
                if (o == UINT32_MAX) continue;
                if (insets.size() > budget) return false;
                budget -= insets.size();
                const Line& lo = L(o);
                for (size_t k = 0; k < insets.size(); ++k) {
                    const Line& li = L(insets[k]);
                    if (lo.u0 < li.u1 && li.u0 < lo.u1 && Fmax(li.vb - lo.vt, lo.vb - li.vt) <= 1.5f * Fmax(lo.size, li.size)) {
                        insets.push_back(o);
                        o = UINT32_MAX;
                        grew = true;
                        break;
                    }
                }
            }
        }
        std::sort(insets.begin(), insets.end());
        for (uint32_t i : items)
            if (!std::binary_search(insets.begin(), insets.end(), i)) rest.push_back(i);
        if (rest.size() < 6) return false;
        std::vector<size_t> cuts;
        SplitX(rest, Fmax(3.0f, 0.5f * size), cuts);
        DropLabelCuts(rest, cuts, size);
        if (cuts.empty() || !ColumnsLike(rest, cuts, size)) return false;
        std::vector<std::vector<uint32_t>> groups(2 * (cuts.size() + 1));
        std::vector<float> starts;
        size_t begin = 0;
        for (size_t c = 0; c <= cuts.size(); ++c) {
            const size_t end = c < cuts.size() ? cuts[c] : rest.size();
            groups[2 * c].assign(rest.begin() + static_cast<std::ptrdiff_t>(begin), rest.begin() + static_cast<std::ptrdiff_t>(end));
            starts.push_back(L(rest[begin]).u0);
            begin = end;
        }
        for (uint32_t f : insets) {
            size_t g = 0;
            while (g + 1 < starts.size() && L(f).u0 >= starts[g + 1]) ++g;
            groups[2 * g + 1].push_back(f);
        }
        for (std::vector<uint32_t>& group : groups)
            if (!group.empty()) Cut(group, depth + 1);
        return true;
    }

    void Recurse(const std::vector<uint32_t>& items, const std::vector<size_t>& cuts, int depth) {
        size_t begin = 0;
        std::vector<uint32_t>& part = PerThread<CutLevels>().level[depth].part;
        for (size_t c = 0; c <= cuts.size(); ++c) {
            const size_t end = c < cuts.size() ? cuts[c] : items.size();
            part.assign(items.begin() + static_cast<std::ptrdiff_t>(begin), items.begin() + static_cast<std::ptrdiff_t>(end));
            Cut(part, depth + 1);
            begin = end;
        }
    }

    // A line of text in another size (four ems wide at least, no figure, neither line monospace:
    // a form's fields) beside `f`: overlapping its height and clear of its extent. A line with
    // text of another size beside it is set inside a column (a caption beside the column it
    // illustrates runs over the columns below it), not across the page's columns.
    bool Beside(uint32_t f, const std::vector<uint32_t>& items) const {
        const Line& lf = L(f);
        if (lf.flags & kLineAllMono) return false;
        for (uint32_t g : items) {
            const Line& lg = L(g);
            if (g != f && lg.count > 0 && !(lg.flags & kLineAllMono) && lg.vb < lf.vt && lf.vb < lg.vt &&
                (lg.u1 <= lf.u0 || lg.u0 >= lf.u1) && lg.u1 - lg.u0 >= 4 * lg.size &&
                std::fabs(lg.size - lf.size) > 0.1f * lf.size)
                return true;
        }
        return false;
    }

    // Cross-layout lines (XY-Cut++ §4 step 2): a line overlapping, along the baseline, two nearby
    // lines that do not overlap each other and are each at least a quarter of the content wide
    // spans a column gutter. Such lines cut the page into bands read one after another.
    void Order(std::vector<uint32_t>& items) {
        if (items.size() <= 1 || items.size() > 4000) {
            Cut(items, 0);
            return;
        }
        float left = L(items[0]).u0, right = L(items[0]).u1;
        for (uint32_t i : items) left = Fmin(left, L(i).u0), right = Fmax(right, L(i).u1);
        const float wide = 0.25f * (right - left);
        const float body = MedianSize(items);
        // XY-Cut++'s length condition: a cross-layout line is longer than β = 1.3 times the
        // median line, so a line of text wrapped around a pull quote or a figure is not one.
        scratch.clear();
        for (uint32_t i : items)
            if (L(i).count > 0) scratch.push_back(i);
        float median = 0;
        if (!scratch.empty()) {
            auto mid = scratch.begin() + static_cast<std::ptrdiff_t>(scratch.size() / 2);
            std::nth_element(scratch.begin(), mid, scratch.end(),
                             [&](uint32_t a, uint32_t b) { return L(a).u1 - L(a).u0 < L(b).u1 - L(b).u0; });
            median = L(*mid).u1 - L(*mid).u0;
        }
        // The lines wide enough to be crossed, in the order of `items` (scratch is free again).
        scratch.clear();
        for (uint32_t g : items)
            if (!(L(g).u1 - L(g).u0 < wide)) scratch.push_back(g);
        std::vector<uint32_t> separators, rest;
        for (uint32_t f : items) {
            const Line& lf = L(f);
            if (lf.u1 - lf.u0 < 1.3f * median) {
                rest.push_back(f);
                continue;
            }
            const float window = 6 * lf.size;
            // A column's line running under a narrow line of its own column, with an inset of
            // another size wrapped by the text beside that line (a caption, a pull quote: Wrapped),
            // bridges no gutter: when f is set in the size of one of the two lines it bridges and the
            // other is such an inset, they must be of one size. (A headline in a size of its own over
            // columns that open with titles and subtitles bridges any two.)
            const auto bridges = [&](float like, uint32_t& right, uint32_t& left) {
                float minRight = INFINITY, maxLeft = -INFINITY;
                for (uint32_t g : scratch) {
                    if (g == f) continue;
                    const Line& lg = L(g);
                    if (lg.u1 <= lf.u0 || lg.u0 >= lf.u1) continue;
                    if (std::fabs(lg.baseline - lf.baseline) > window) continue;
                    if (like > 0 && std::fabs(lg.size - like) > 0.1f * like) continue;
                    if (lg.u1 < minRight) minRight = lg.u1, right = g;
                    if (lg.u0 > maxLeft) maxLeft = lg.u0, left = g;
                }
                return maxLeft > minRight;
            };
            const auto alike = [](float a, float b) { return std::fabs(a - b) <= 0.1f * Fmax(a, b); };
            uint32_t right = f, left = f, a = f, b = f;
            bool crosses = bridges(0, right, left);
            if (crosses) {
                const Line& lr = L(right);
                const Line& ll = L(left);
                if (!alike(lr.size, ll.size) && ((alike(lf.size, lr.size) && Wrapped(left, items, body)) ||
                                                 (alike(lf.size, ll.size) && Wrapped(right, items, body))))
                    crosses = bridges(lr.size, a, b) || bridges(ll.size, a, b);
            }
            if (crosses && !Beside(f, items))
                separators.push_back(f);
            else
                rest.push_back(f);
        }
        if (separators.empty()) {
            Cut(items, 0);
            return;
        }
        SortUnlessOrdered(separators.begin(), separators.end(), [&](uint32_t a, uint32_t b) {
            if (L(a).baseline != L(b).baseline) return L(a).baseline > L(b).baseline;
            return L(a).u0 != L(b).u0 ? L(a).u0 < L(b).u0 : a < b;
        });
        // Band k holds the lines above separator k and below separator k - 1; a line on a
        // separator's baseline follows it.
        std::vector<std::vector<uint32_t>> bands(separators.size() + 1);
        for (uint32_t r : rest) {
            const Line& lr = L(r);
            size_t k = 0;
            while (k < separators.size() && lr.baseline < L(separators[k]).baseline + 0.3f * lr.size) ++k;
            bands[k].push_back(r);
        }
        for (size_t k = 0; k < bands.size(); ++k) {
            Cut(bands[k], 0);
            if (k < separators.size()) out.push_back(separators[k]);
        }
    }
};

// Single-page evidence (§5.2), for documents of any length: the outermost row of text at the top
// or the bottom of a page is a running header, footer or page number when it is set apart from
// the rest by at least an em of the body size, is no larger than the body, is short, starts with
// no footnote marker, and either sits in the page's outer margin (kMarginBand) or reads as a page
// number inside the running band. A second qualification: a short row in the outer tenth set apart
// by a wide gap (kWideGapBand). A second row behind a removed one gets the same tests. Pages
// with fewer than kEdgeMinLines other lines keep everything but publication metadata, page
// numbers and folio rows spread across the text.
// The outer 6 % of the page height: Word's headers and footers at 0.5 in sit at about 5 %, LaTeX's
// page number at 5 %. Body text can start that high too (RayoMD's compact layout at 5 %), hence
// the gap, size and heading conditions.
constexpr float kMarginBand = 0.06f;
constexpr uint32_t kEdgeMinLines = 3;
constexpr uint32_t kEdgeMaxChars = 150;
// Rows of one block at an edge: a journal's masthead (supplement note and URL, ISSN line,
// journal and volume, copyright, citation) runs to six.
constexpr int kEdgeMaxRows = 6;
constexpr float kNumberBand = 0.16f;
constexpr uint32_t kRunningTitleChars = 100;
// The longest row an /Artifact mark alone makes furniture.
constexpr uint32_t kMarkedRowChars = 60;
// The second qualification: the outer 10 % of the page height, a gap of 2.5 body sizes, at most
// 1.35 times the body size but not within 5 % of it, and 80 characters.
constexpr float kWideGapBand = 0.10f;
constexpr float kWideGap = 2.5f;
constexpr float kWideGapMaxSize = 1.35f;
constexpr float kWideGapSizeTolerance = 0.05f;
constexpr uint32_t kWideGapMaxChars = 80;
// The share of a page one picture covers on a scanned page (RemoveEdgeRows).
constexpr float kScanPicture = 0.9f;
// A foot row's largest size as furniture (RemoveEdgeRows' largeFoot), in body sizes.
constexpr float kLargeFootSize = 2.2f;
// The least gap, in body sizes, of a spread row over loosely leaded text (RemoveEdgeRows' loose).
constexpr float kLooseGap = 1.5f;

// The edge rows RemoveEdgeRows examines in the outer kWideGapBand, kept until the page's rules are
// done: a row the rules keep may still be furniture by the edge-row model (layout/model.h), and a
// FeatureSink (layout/features.h, `rayopdf --features`) gets every row with the rules' decision.
// Both read the row's features from one place, RemoveEdgeRows' `features`.
struct EdgeRow {
    uint32_t begin = 0, count = 0;  // the row's lines: lines[begin, begin + count) of RemoveEdgeRows
    uint32_t edge = 0;              // its edge line (an index of page.lines)
    int side = 0;                   // 0 top, 1 bottom
    float wideCenter = 0, gap = 0, largest = 0, rowLeft = 0, rowRight = 0;
    float nextSize = 0;  // the size of the line inside it, across the gap
    uint32_t chars = 0;
    uint32_t rank = 0;  // rows outside it on its side
    // Its text left to right and its running key, as the rules built them: edges.texts[textAt,
    // textAt + textLength), then keyLength bytes of key.
    uint32_t textAt = 0, textLength = 0, keyLength = 0;
    bool bold = false;
    bool rules = false;  // removed by the rules
};

// A line set between two like dashes ("- 12 -", "– Seite 3 von 9 –"): a decorated page number, whose
// first dash, `first`, is no list marker.
bool DashWrapped(const PageData& page, const Line& line, std::string_view first) {
    if (line.count < 3 || (first != "-" && first != "\xE2\x80\x93" && first != "\xE2\x80\x94")) return false;
    const Glyph& last = page.glyphs[page.lineGlyphs[line.first + line.count - 1]];
    return (last.flags & kGlyphSpaceBefore) && page.GlyphText(last) == first;
}

// A line of three or more rule characters and nothing else ("________", "-----", "═══"): a rule
// typed as text under a running head or over a foot, no text of the page.
bool IsRuleLine(const PageData& page, const Line& line) {
    if (line.count < 3) return false;
    for (uint32_t k = 0; k < line.count; ++k) {
        const std::string_view t = page.GlyphText(page.glyphs[page.lineGlyphs[line.first + k]]);
        if (t != "_" && t != "-" && t != "=" && t != "\xE2\x80\x93" && t != "\xE2\x80\x94" && t != "\xE2\x80\x95" &&
            t != "\xE2\x80\x97" && t != "\xE2\x94\x80" && t != "\xE2\x94\x81" && t != "\xE2\x95\x90" && t != "\xC2\xAF" &&
            t != "\xE2\x80\xBE")
            return false;
    }
    return true;
}

struct EdgeRows {
    const FeatureSink* sink = nullptr;  // null: no features reported
    const RunningKeys* counts = nullptr;
    int pages = 0;
    std::vector<EdgeRow> rows;  // the page's, reused from page to page
    std::string texts;          // the rows' texts and keys
};

// An edge row in the outer kWideGapBand lies in kNumberBand, where the rules build its text and key.
static_assert(kWideGapBand < kNumberBand, "edge rows reuse the rules' row text");

int RemoveEdgeRows(PageData& page, float body, std::string& text, std::string& key, EdgeRows& edges) {
    edges.rows.clear();
    edges.texts.clear();
    std::vector<uint32_t> lines;
    lines.reserve(page.lines.size());
    // The upright lines not removed, rules typed as text left out: a running head is set apart
    // from the text by the space past its rule. The rule itself stays (DocLayNet's pages hold
    // such lines as text).
    for (uint32_t i = 0; i < page.lines.size(); ++i) {
        const Line& l = page.lines[i];
        if (l.dir == 0 && l.count > 0 && !(l.flags & kLineRemoved) && !IsRuleLine(page, l)) lines.push_back(i);
    }
    if (lines.empty() || body <= 0) return 0;
    const float h = page.height;
    // The horizontal extent of the page's text, against which a row's spread is measured: that of
    // the lines between the running bands, so that a download stamp reaching into the margin does
    // not widen it (all lines when fewer than kEdgeMinLines lie there).
    float textLeft = INFINITY, textRight = -INFINITY;
    uint32_t inside = 0;
    for (uint32_t i : lines) {
        const Line& l = page.lines[i];
        const float c = (l.vb + l.vt) / 2;
        if (c <= h * kRunningBand || c >= h * (1 - kRunningBand)) continue;
        textLeft = Fmin(textLeft, l.u0), textRight = Fmax(textRight, l.u1);
        inside++;
    }
    // A scanned page (one picture covering kScanPicture of it) without upright text between the
    // running bands: its text is a stamp at the edge of the scan (a repository's or a publisher's
    // line, a licence note), furniture unless a line reads as a caption, is set larger than
    // kWideGapMaxSize times the body or is longer than a head or a foot. The edge rows of such a
    // page are not examined (no FeatureSink records).
    float scan = 0;  // the largest picture's area inside the page
    if (inside == 0)
        for (const ImageBox& image : page.images)
            scan = Fmax(scan, Fmax(0.0f, Fmin(image.x1, page.width) - Fmax(image.x0, 0.0f)) *
                                  Fmax(0.0f, Fmin(image.y1, h) - Fmax(image.y0, 0.0f)));
    if (inside == 0 && scan >= kScanPicture * page.width * h) {
        int removed = 0;
        for (uint32_t i : lines) {
            Line& l = page.lines[i];
            if (l.size > kWideGapMaxSize * body || l.chars > kEdgeMaxChars) continue;
            if (IsCaption(LineView(page, l, text))) continue;
            l.flags |= kLineRemoved;
            removed++;
        }
        return removed;
    }
    // A page whose upright text lies all in its running bands (a figure page's or a blank page's
    // head and foot): its rows are examined down to the last one, each set apart by the rest of
    // the page.
    const bool edgeOnly = inside == 0;
    if (lines.size() < 2 && !edgeOnly) return 0;
    std::sort(lines.begin(), lines.end(), [&](uint32_t a, uint32_t b) {
        const float ka = page.lines[a].vb + page.lines[a].vt, kb = page.lines[b].vb + page.lines[b].vt;
        return ka != kb ? ka > kb : a < b;
    });
    if (inside < kEdgeMinLines) {
        textLeft = INFINITY, textRight = -INFINITY;
        for (uint32_t i : lines) textLeft = Fmin(textLeft, page.lines[i].u0), textRight = Fmax(textRight, page.lines[i].u1);
    }
    // Text the producer marked as an artifact (ISO 32000-1 §14.8.2.2: not authored content) is
    // furniture at the edge of a page whose text is mostly content: artifacts under a quarter of its
    // characters (some producers mark a cover page's every line, or a block of prose, as one).
    uint64_t allChars = 0, artifactChars = 0;
    for (uint32_t i : lines) {
        allChars += page.lines[i].chars;
        if (page.lines[i].flags & kLineArtifact) artifactChars += page.lines[i].chars;
    }
    const bool artifactsTell = artifactChars * 4 < allChars;
    // The text's own line spacing: the median gap from a line to the next line below it in its
    // column, among the 8 lines after those of its own centre (a row of chart labels: their order
    // among themselves would decide which lines below are reached). A header or footer is set
    // apart by more than that, so double-spaced text keeps its first and last lines.
    std::vector<float> gaps;
    gaps.reserve(lines.size());
    for (size_t k = 0; k + 1 < lines.size(); ++k) {
        const Line& a = page.lines[lines[k]];
        size_t j = k + 1;
        while (j < lines.size() && page.lines[lines[j]].vb + page.lines[lines[j]].vt == a.vb + a.vt) ++j;
        for (const size_t end = j + 8; j < lines.size() && j < end; ++j) {
            const Line& b = page.lines[lines[j]];
            if (b.u1 <= a.u0 || b.u0 >= a.u1) continue;
            const float g = a.vb - b.vt;
            if (g > -0.5f * body && g < 3 * body) gaps.push_back(g);
            break;
        }
    }
    float spacing = 0;
    if (!gaps.empty()) {
        std::nth_element(gaps.begin(), gaps.begin() + static_cast<std::ptrdiff_t>(gaps.size() / 2), gaps.end());
        spacing = gaps[gaps.size() / 2];
    }
    const float minGap = Fmax(body, 1.5f * spacing);
    // Text set flush left: most lines start at the text's left edge (a centered cover page or
    // title page is not, and its lines say nothing by being set off that edge).
    size_t atLeft = 0;
    for (uint32_t i : lines) atLeft += page.lines[i].u0 <= textLeft + 2 * body;
    const bool flushLeft = atLeft * 2 >= lines.size();
    int removed = 0;
    std::vector<uint32_t> rowLines;
    size_t first = 0, last = lines.size();  // the lines not removed: lines[first, last)
    for (int side = 0; side < 2; ++side) {
        // Rows set close together at the edge (a two- or three-line journal or licence block)
        // are taken together when each carries furniture evidence and the innermost is set
        // apart: `pending` rows wait for that. A block holding a row of weaker evidence only (a
        // name set off the text's edge over a URL, a folio row) must end in a strong row.
        size_t start = side == 0 ? first : last;
        int pending = 0;
        bool weakPending = false;
        bool tailPending = false;  // the row before waited only as a wrapped stamp's last line
        for (int row = 0; row < kEdgeMaxRows && last - first > (edgeOnly ? 0u : 1u); ++row) {
            const Line& edge = page.lines[lines[side == 0 ? first : last - 1]];
            // The row: lines on the edge line's baseline.
            size_t count = 0;
            float inner = side == 0 ? INFINITY : -INFINITY;  // the row's inner edge
            float rowLeft = INFINITY, rowRight = -INFINITY;
            uint32_t chars = 0;
            float largest = 0;
            bool superscript = false, bold = true, mono = true, anyMono = false, artifact = true, dashed = false;
            for (size_t k = 0; k < last - first; ++k) {
                const Line& l = page.lines[lines[side == 0 ? first + k : last - 1 - k]];
                // On the edge line's baseline, or beside it on an offset one (a folio set a little
                // lower than the running title): boxes overlapping by half the smaller height.
                const float overlap = Fmin(l.vt, edge.vt) - Fmax(l.vb, edge.vb);
                if (std::fabs(l.baseline - edge.baseline) > 0.3f * Fmax(l.size, edge.size) &&
                    !(overlap >= 0.5f * Fmin(l.vt - l.vb, edge.vt - edge.vb) && (l.u1 <= edge.u0 || l.u0 >= edge.u1)))
                    break;
                count++;
                inner = side == 0 ? Fmin(inner, l.vb) : Fmax(inner, l.vt);
                chars += l.chars;
                largest = Fmax(largest, l.size);
                rowLeft = Fmin(rowLeft, l.u0), rowRight = Fmax(rowRight, l.u1);
                bold = bold && (l.flags & kLineAllBold);
                mono = mono && (l.flags & kLineAllMono);
                anyMono = anyMono || (l.flags & kLineAllMono);
                artifact = artifact && (l.flags & kLineArtifact);
                superscript = superscript || IsSuperscript(page.glyphs[page.lineGlyphs[l.first]], l);
                // A row starting with a list marker or enumerator ("5. The last note") is content; a
                // page number set between dashes is not (DashWrapped).
                uint32_t end = 1, value = 0;
                while (end < l.count && end < 8 && !(page.glyphs[page.lineGlyphs[l.first + end]].flags & kGlyphSpaceBefore))
                    ++end;
                if (end < l.count) {
                    text.clear();
                    AppendGlyphTexts(page, l, 0, end, text);
                    if (ParseMarker(text, value) != Marker::None) {
                        if (DashWrapped(page, l, text))
                            dashed = true;
                        else
                            superscript = true;
                    }
                }
            }
            // The row holds the page's last lines: examined only on a page whose text lies all in
            // its running bands (edgeOnly), where it is set apart by the rest of the page.
            if (last - first == count && !edgeOnly) break;
            // A page with few other lines keeps its edge rows unless they are publication
            // metadata (a nearly empty page with a repository stamp or a URL footer), a page
            // number or a folio row spread across the text (a figure page's or a blank page's
            // head and foot).
            const bool sparse = last - first - count < kEdgeMinLines;
            // The rest's outer edge toward this side; the page's other edge when nothing is left.
            float outer = last - first == count ? (side == 0 ? 0 : h) : (side == 0 ? -INFINITY : INFINITY);
            float nextSize = 0;  // the size of the line the gap separates the row from
            for (size_t k = count; k < last - first; ++k) {
                const Line& l = page.lines[lines[side == 0 ? first + k : last - 1 - k]];
                const float e = side == 0 ? l.vt : l.vb;
                if (side == 0 ? e > outer : e < outer) outer = e, nextSize = l.size;
            }
            const float gap = side == 0 ? inner - outer : outer - inner;
            const float center = (edge.vb + edge.vt) / 2;
            const bool margin = side == 0 ? center > h * (1 - kMarginBand) : center < h * kMarginBand;
            const bool band = side == 0 ? center > h * (1 - kRunningBand) : center < h * kRunningBand;
            // A lone page number may sit a little further in (a folio set 1 in from the edge of a
            // short page).
            const bool numberBand = side == 0 ? center > h * (1 - kNumberBand) : center < h * kNumberBand;
            bool number = false, folio = false, note = false, metadata = false, entry = false, caption = false;
            bool deepNumber = false;  // the lowest row, above kNumberBand, holds a number alone
            bool patent = false;      // a patent's running head (IsPatentHead) in the head band
            bool lowFolio = false;    // the lowest row above kNumberBand (lowestFoot) has a folio
            // A spread row reaches both edges of the text: a row with a piece in each column of a
            // two-column page does not.
            const bool spread = count >= 2 && rowLeft <= textLeft + 2 * body && rowRight >= textRight - 2 * body;
            // The page's lowest row as one short line is read wherever it lies: a page number set
            // right under the last line of a page whose text ends high (deepNumber below). So is the
            // lowest row as pieces spread across the text, up to kWideGapMaxSize body sizes: a running
            // foot set there (lowFoot below).
            const bool lowest = side == 1 && row == 0 && count == 1 && chars <= 4;
            const bool lowestFoot = side == 1 && row == 0 && !numberBand && spread && largest <= kWideGapMaxSize * body &&
                                    !bold && !anyMono && !superscript && chars <= kRunningTitleChars;
            // The row's text, left to right.
            std::string_view rowText;  // readRow's: a view of the line, or the lines joined in `text`
            const auto readRow = [&] {
                if (count == 1) {
                    rowText = LineView(page, page.lines[lines[side == 0 ? first : last - 1]], text);
                    return;
                }
                rowLines.assign(lines.begin() + static_cast<std::ptrdiff_t>(side == 0 ? first : last - count),
                           lines.begin() + static_cast<std::ptrdiff_t>(side == 0 ? first + count : last));
                std::sort(rowLines.begin(), rowLines.end(), [&](uint32_t a, uint32_t b) {
                    return page.lines[a].u0 != page.lines[b].u0 ? page.lines[a].u0 < page.lines[b].u0 : a < b;
                });
                text.clear();
                for (uint32_t li : rowLines) {
                    if (!text.empty()) text.push_back(' ');
                    AppendLineText(page, page.lines[li], text);
                }
                rowText = text;
            };
            if (numberBand || lowest) {
                readRow();
                RunningKey(rowText, key);
                number = numberBand && count == 1 && IsPageNumberKey(key);
                deepNumber = !numberBand && key == "#";
                // A folio may sit as deep as a lone page number when it is a piece of its own
                // beside the title ("164   Adam A. Zych" on a page with wide margins); a line of
                // a listing never is one.
                folio = (band || (count >= 2 && !mono)) && !bold && HasFolio(key, rowText);
                metadata = band && IsMetadata(rowText);
                // A row opening with a reference mark ("[29] ...") is an entry of a list run on
                // from the page before, a URL in it or not.
                entry = key.compare(0, 3, "[#]") == 0;
                // A foot row that starts with a number or a reference mark is a footnote.
                note = band && side == 1 && (key.compare(0, 2, "# ") == 0 || key.compare(0, 3, "#. ") == 0 ||
                                     key.compare(0, 3, "#) ") == 0 || rowText.compare(0, 1, "*") == 0 ||
                                     rowText.compare(0, 3, "\xE2\x80\xA0") == 0 || rowText.compare(0, 3, "\xE2\x80\xA1") == 0 ||
                                     rowText.compare(0, 2, "\xC2\xA7") == 0);
                // A row that reads as a caption ("Figure 8-7. ...", two figures' captions side by
                // side) belongs to a figure or a table at the edge of the page, not to its furniture.
                caption = IsCaption(rowText);
                // A patent's head is furniture whatever its gap or size: set close over the
                // columns of a description page, or over a drawing sheet whose few labels set the
                // body size.
                patent = band && side == 0 && chars <= kEdgeMaxChars && IsPatentHead(rowText);
            } else if (lowestFoot) {
                readRow();
                caption = IsCaption(rowText);
                if (largest > 0.9f * body) {
                    RunningKey(rowText, key);
                    lowFolio = HasFolio(key, rowText);
                }
            }
            // A body-size row above a heading is the document's first paragraph, set high on a page
            // with narrow margins: a header must be smaller than the body to be told from it.
            const bool beforeHeading = side == 0 && nextSize >= 1.12f * body && largest > 0.95f * body;
            // Furniture evidence inside the running band (for a folio row, down to kNumberBand):
            // pieces spread across the text width ("Journal 12(3) ... Author et al."), a folio at an
            // end of the row ("38 Chapter title"), or print smaller than the body. Figures between
            // the row and the text count as content: a caption or credit under a figure is not set
            // apart.
            float figureGap = gap;
            for (const ImageBox& image : page.images) {
                if ((image.x1 - image.x0) * (image.y1 - image.y0) < 0.01f * page.width * h) continue;
                if (side == 0 && image.y1 <= inner + 1) figureGap = Fmin(figureGap, inner - image.y1);
                if (side == 1 && image.y0 >= inner - 1) figureGap = Fmin(figureGap, image.y0 - inner);
            }
            // A single row set off the left edge of flush-left text (right-aligned or centered)
            // and not bold: a running title, which body text and its first lines never are.
            const bool offset = flushLeft && count == 1 && !bold && rowLeft > textLeft + 4 * body &&
                                chars <= kRunningTitleChars;
            const bool evidence = (band || folio) && (spread || (!note && (folio || offset || (largest <= 0.9f * body && !mono))));
            // A foot may be set larger than the body ("POWER FINANCIAL CORPORATION 2014 ANNUAL REPORT
            // 15" at twice its size, a lone page number in a display face), where a heading hardly
            // stands: a foot row in the running band, not bold, up to kLargeFootSize body sizes,
            // holding a page number, or a folio or pieces spread across the text and opening with
            // no number or note mark (note: a form's last row, "9805   Date of Issue ...", over a
            // body of fine print).
            const bool largeFoot = side == 1 && band && !bold && largest <= kLargeFootSize * body;
            const bool qualifies = gap >= minGap && !superscript && chars <= kEdgeMaxChars &&
                                   ((number && (largest <= 1.3f * body || largeFoot)) ||
                                    (margin && largest <= 1.02f * body && !beforeHeading) ||
                                    (evidence && figureGap >= minGap && largest <= 1.35f * body) ||
                                    (largeFoot && !note && (spread || folio) && figureGap >= minGap));
            // Publication metadata (a URL, a DOI, a copyright or licence line, a download stamp,
            // an ISSN), a row spread across the text, or small print in the head band: furniture
            // even above a figure or a heading. Small print at the foot is a footnote or a caption.
            const bool strong = band && (!note || spread) && !superscript && chars <= kEdgeMaxChars && largest <= 1.35f * body &&
                                (metadata || spread || (side == 0 && largest <= 0.9f * body && !mono));
            // Metadata in the outer margin needs only half an em of space: a copyright line set
            // just under the last line of text.
            const bool closeMetadata = strong && metadata && margin && gap >= Fmax(0.5f * body, 1.5f * spacing);
            // A page number or a folio row closer than minGap but set apart by more than the line
            // spacing plus a quarter em: a folio row of separate pieces (no piece of a listing)
            // reaching an edge of the text, or a lone page number centred on the text or flush
            // with its right edge. Lines of a paragraph are no further apart than its spacing. A lone
            // number centred under the text needs only half an em (closeGap's floor), at the text's
            // own line spacing or closer: a page number under double-spaced text, where a last line
            // of a paragraph is set flush left.
            const float closeGap = Fmax(0.5f * body, spacing + 0.25f * body);
            const bool reachesEdge = rowLeft <= textLeft + 2 * body || rowRight >= textRight - 2 * body;
            const bool closeFolio = folio && !anyMono && !note && !superscript && largest <= 1.35f * body &&
                                    (spread || offset || (count >= 2 && reachesEdge)) && gap >= closeGap &&
                                    figureGap >= closeGap;
            const bool centred = std::fabs((rowLeft + rowRight) - (textLeft + textRight)) <= 4 * body;
            const bool closeNumber = number && !superscript && largest <= 1.3f * body &&
                                     ((gap >= closeGap && (centred || rowRight >= textRight - body)) ||
                                      (side == 1 && centred && gap >= 0.5f * body && figureGap >= 0.5f * body));
            // A number alone under the last line of a page whose text ends high (filings converted
            // from HTML set the page number right after the page's content): the page's lowest
            // line, centred on the text, set apart from it, in no larger print than a page number.
            const bool lowNumber = deepNumber && centred && !superscript && largest <= 1.3f * body && gap >= minGap &&
                                   figureGap >= minGap;
            // Likewise a running foot of pieces spread across the text, the page's lowest row
            // (lowestFoot), no caption, set apart from the text: by minGap in smaller print ("105
            // JPMorgan Chase & Co./2019 Form 10-K" under a filing's page that ends high), by kWideGap
            // body sizes when it holds a folio, in a size up to kWideGapMaxSize body sizes (the same
            // foot in the body's size). A table's last row reaching both edges, or a footnote's
            // spread pieces, lie closer to the text; a figure's labels under it have no folio.
            const bool lowFoot =
                lowestFoot && !caption &&
                (largest <= 0.9f * body ? gap >= minGap && figureGap >= minGap
                                        : lowFolio && gap >= kWideGap * body && figureGap >= kWideGap * body);
            // A short row the producer marked as an artifact, within kNumberBand and at most twice
            // the body size (not a display heading), whatever its gap. A head or a foot is a few
            // words; a longer marked row (a funding disclaimer, an author list) waits for evidence.
            const bool marked = artifactsTell && artifact && numberBand && largest <= 2 * body && chars <= kMarkedRowChars;
            // A short row in the outer tenth set apart by a wide gap (a journal line or a print
            // stamp 4-9 % from the edge, two and a half ems and more from the text), in another size
            // than the body up to a little larger. A body-size row (a first or last line of text, a
            // caption, a subfigure label), a bold one larger than the body (a heading), a slide's
            // title (larger than the body at the head of a landscape page) or a code line is content.
            const float wideCenter = side == 0 ? h - center : center;
            const bool wide = wideCenter < h * kWideGapBand && gap >= kWideGap * body && largest <= kWideGapMaxSize * body &&
                              chars <= kWideGapMaxChars && std::fabs(largest - body) > kWideGapSizeTolerance * body &&
                              !(largest > body && (bold || (side == 0 && page.width > h))) && !anyMono && !superscript;
            if (wideCenter < h * kWideGapBand) {
                EdgeRow& out = edges.rows.emplace_back();
                out.begin = static_cast<uint32_t>(side == 0 ? first : last - count);
                out.count = static_cast<uint32_t>(count);
                out.edge = lines[side == 0 ? first : last - 1];
                out.side = side;
                out.wideCenter = wideCenter, out.gap = gap, out.largest = largest;
                out.rowLeft = rowLeft, out.rowRight = rowRight;
                out.chars = chars;
                out.nextSize = nextSize;
                out.rank = static_cast<uint32_t>(row);
                out.bold = bold;
                out.textAt = static_cast<uint32_t>(edges.texts.size());
                out.textLength = static_cast<uint32_t>(rowText.size());
                out.keyLength = static_cast<uint32_t>(key.size());
                edges.texts += rowText;
                edges.texts += key;
            }
            // On a sparse page a page number holds one or two numbers ("12", "Page 3 of 9"): a row
            // of more is data ("(3, 6, 192, 192)"); a list entry is no metadata or folio row.
            const bool sparseAllowed = (strong && metadata && !entry) ||
                                       (number && std::count(key.begin(), key.end(), '#') <= 2) ||
                                       (folio && spread && !entry);
            // A row spread across the text over loosely leaded text (a manual's lines 1.6 ems apart,
            // where 1.5 times the spacing exceeds a head's gap) is set apart by more than the
            // spacing plus a quarter em (closeGap) and by kLooseGap body sizes at least.
            const bool loose = strong && spread && gap >= Fmax(kLooseGap * body, closeGap);
            const bool apart = marked || ((!sparse || sparseAllowed) &&
                                          (!weakPending || strong) &&
                                          ((qualifies && (row < 2 || strong)) || (strong && gap >= minGap) || closeMetadata ||
                                           loose || lowNumber || lowFoot || ((closeFolio || closeNumber || wide) && row < 2)));
            // A short row in the running band overlapping the row inside it waits with that row:
            // pieces of one head on offset baselines. Its block must still end in a strong row.
            const bool overlapping = gap < 0 && band && !note && !superscript && chars <= kRunningTitleChars;
            // The last line of a wrapped stamp at the edge ("... Association for Cancer" over
            // "Research."): the page's outermost row, in its outer margin, one line in another size
            // than the body (a paragraph's last line is in the body's) and in the size of the line
            // inside it, no further from it than a paragraph's lines, waits with it when that
            // line's row is publication metadata (tailPending).
            const bool tail = row == 0 && margin && count == 1 && !note && !superscript && chars <= kRunningTitleChars &&
                              std::fabs(largest - body) > kWideGapSizeTolerance * body && gap > -0.5f * body &&
                              gap < closeGap && std::fabs(largest - nextSize) <= 0.05f * largest;
            // A patent's head the other rules do not take is left out as the model's rows are
            // (kLineEdgeModel): its lines take part in every later decision as text, so that the rest
            // of the page (claims read as list items, column numbers) is read as with the head, and
            // only the blocks they alone make are left out.
            if (patent && !apart && pending == 0) {
                for (size_t k = first; k < first + count; ++k) page.lines[lines[k]].flags |= kLineEdgeModel;
                first += count;
                start = first;
                continue;
            }
            if (caption || (tailPending && !metadata) ||
                (!apart && !((strong || evidence || overlapping || tail) && gap > -0.5f * body && pending + 1 < kEdgeMaxRows))) {
                // A caption, a block that does not end set apart, or a wrapped stamp's last line that
                // waited for a row that is no metadata: the pending rows stay.
                if (side == 0)
                    first = start;
                else
                    last = start;
                break;
            }
            if (side == 0)
                first += count;
            else
                last -= count;
            if (!apart) {
                pending++;
                weakPending = weakPending || !strong;
                tailPending = !(strong || evidence || overlapping);
                continue;
            }
            for (size_t k = side == 0 ? start : last; k < (side == 0 ? first : start); ++k) {
                page.lines[lines[k]].flags |= kLineRemoved;
                removed++;
            }
            pending = 0;
            weakPending = false;
            tailPending = false;
            start = side == 0 ? first : last;
            // A page number set between dashes closes its edge's furniture: the rows inside it (a
            // numbered heading, "Buch 2") are content.
            if (dashed) break;
        }
        if (pending > 0) {
            if (side == 0)
                first = start;
            else
                last = start;
        }
    }
    // The features of an examined row (layout/features.h), its box, and its text left to right in
    // `text`.
    const auto features = [&](const EdgeRow& row, float* f, float* box) {
        text.assign(edges.texts, row.textAt, row.textLength);
        key.assign(edges.texts, row.textAt + row.textLength, row.keyLength);
        float y0 = INFINITY, y1 = -INFINITY;
        uint32_t artifactChars = 0;
        bool italic = true;
        for (uint32_t k = row.begin; k < row.begin + row.count; ++k) {
            const Line& l = page.lines[lines[k]];
            y0 = Fmin(y0, l.vb), y1 = Fmax(y1, l.vt);
            if (l.flags & kLineArtifact) artifactChars += l.chars;
            italic = italic && (l.flags & kLineAllItalic);
        }
        float digitShare = 0, capitalShare = 0;
        bool endsInDigit = false;
        TextShares(text, digitShare, capitalShare, endsInDigit);
        float holding = 0;
        if (edges.pages > 1 && !key.empty())
            if (const KeyCount* found = edges.counts->Find(row.side == 0 ? 'T' : 'B', key))
                holding = float(found->total) / float(edges.pages - 1);
        f[0] = row.wideCenter / h;
        f[1] = float(row.side);
        f[2] = row.gap / body;
        f[3] = row.largest / body;
        f[4] = float(row.chars);
        f[5] = digitShare;
        f[6] = row.bold ? 1 : 0;
        f[7] = italic ? 1 : 0;
        f[8] = IsPageNumberKey(key) ? 1 : 0;
        f[9] = row.chars ? float(artifactChars) / float(row.chars) : 0;
        f[10] = ((row.rowLeft + row.rowRight) / 2 - page.width / 2) / page.width;
        f[11] = (row.rowRight - row.rowLeft) / Fmax(textRight - textLeft, 1.0f);
        f[12] = float(lines.size());
        f[13] = holding;
        f[14] = capitalShare;
        f[15] = endsInDigit ? 1 : 0;
        float words = 0, lowerShare = 0;
        bool endsSentence = false;
        TextWords(text, words, lowerShare, endsSentence);
        f[16] = endsSentence ? 1 : 0;
        f[17] = lowerShare;
        f[18] = words;
        f[19] = row.nextSize / body;
        f[20] = (row.gap + body) / (spacing + body);
        f[21] = float(row.rank);
        f[22] = (row.rowLeft - textLeft) / Fmax(textRight - textLeft, 1.0f);
        box[0] = row.rowLeft, box[1] = y0, box[2] = row.rowRight, box[3] = y1;
    };
    // The rules' decisions first (a row's edge line tells), then the sink's records and the
    // edge-row model (layout/model.h): a row the rules kept, at most kEdgeRowSizeLimit body sizes,
    // whose raw score reaches kEdgeRowRawTau (probability kEdgeRowTau) is furniture, unless fewer
    // than kEdgeMinLines other lines would stay on the page (the rules' guard of sparse pages), it
    // ends a sentence (feature 16: a one-line paragraph at the head of a page, which DocLayNet's
    // training pages hardly show, so the model cannot learn it; on doclaynet-dev no row the model
    // would take that ends a sentence is furniture) or it reads as a caption ("Fig. 4. ..."; a
    // figure's caption at the foot is no furniture). Its lines are marked kLineEdgeModel, not
    // removed: they take part in every later decision as text, and only the blocks they alone make
    // are left out of the output (layout/pipeline.cpp), so the model's removals change nothing
    // about the other lines.
    for (EdgeRow& row : edges.rows) row.rules = (page.lines[row.edge].flags & kLineRemoved) != 0;
    size_t staying = 0;  // the page's upright lines not removed
    for (uint32_t i : lines) staying += !(page.lines[i].flags & kLineRemoved);
    float f[kEdgeRowFeatures], box[4];
    for (const EdgeRow& row : edges.rows) {
        size_t rowStaying = 0;
        for (uint32_t k = row.begin; k < row.begin + row.count; ++k) rowStaying += !(page.lines[lines[k]].flags & kLineRemoved);
        const bool candidate = !row.rules && double(row.largest / body) <= kEdgeRowSizeLimit &&
                               staying - rowStaying >= kEdgeMinLines;
        if (!candidate && !edges.sink) continue;
        features(row, f, box);
        if (edges.sink)
            edges.sink->edgeRow(edges.sink->context, static_cast<uint32_t>(page.number), f, box[0], box[1], box[2], box[3],
                                text, row.rules);
        if (!candidate || f[16] != 0 || IsCaption(text) || !ScoreReaches(kEdgeRowModel, f, kEdgeRowRawTau)) continue;
        for (uint32_t k = row.begin; k < row.begin + row.count; ++k) {
            Line& l = page.lines[lines[k]];
            if (!(l.flags & kLineRemoved)) l.flags |= kLineEdgeModel;
        }
        staying -= rowStaying;
    }
    return removed;
}

// Page furniture set sideways in a side margin (§5.2): download stamps ("Downloaded from ... on
// <date>"), repository and licence notes, arXiv identifiers. A line of another direction lying
// wholly left or right of the upright text, on a page with upright text, is removed. Rotated text
// inside the text's width (table headers, figure labels) stays.
int RemoveMarginLines(PageData& page) {
    float left = INFINITY, right = -INFINITY;
    uint32_t upright = 0;
    for (const Line& l : page.lines) {
        if (l.dir != 0 || l.count == 0 || (l.flags & kLineRemoved)) continue;
        left = Fmin(left, l.u0), right = Fmax(right, l.u1);
        upright++;
    }
    if (upright < kEdgeMinLines) return 0;
    int removed = 0;
    for (Line& l : page.lines) {
        if (l.dir == 0 || l.count == 0 || (l.flags & kLineRemoved)) continue;
        float x0 = INFINITY, x1 = -INFINITY;
        for (uint32_t k = 0; k < l.count; ++k) {
            const UprightBox g = GlyphPageBox(page, page.lineGlyphs[l.first + k]);
            x0 = Fmin(x0, g.x0), x1 = Fmax(x1, g.x1);
        }
        if (x1 <= left || x0 >= right) {
            l.flags |= kLineRemoved;
            removed++;
        }
    }
    return removed;
}

// Page numbers counted up from page to page (docs/research/layout-math.md §5): a line of a page's
// top or bottom band that is only a number (LonePageNumber) is a page number when the pages beside
// it hold the numbers before and after it at the same band and row, from the edge in, at the same
// place across the page. The exact-key pass and the outermost-line rule miss such numbers when
// another line (a footer that differs on every page) stands between them and the edge.
struct BandLine {
    uint32_t line;
    uint8_t band;  // 0 top, 1 bottom
    uint8_t rank;  // 0 the outermost row of its band
    float cy, x0, x1;
    int32_t number;  // the value of a line that is only an arabic or roman number, else -1
};

// The value of a page number written alone: 1 to 4 digits, or a roman numeral (of one case) up
// to 4999; -1 for anything else.
int32_t LonePageNumber(std::string_view t) {
    while (!t.empty() && t.front() == ' ') t.remove_prefix(1);
    while (!t.empty() && t.back() == ' ') t.remove_suffix(1);
    if (t.empty() || t.size() > 15) return -1;
    if (t[0] >= '0' && t[0] <= '9') {
        if (t.size() > 4) return -1;
        int32_t value = 0;
        for (char c : t) {
            if (c < '0' || c > '9') return -1;
            value = value * 10 + (c - '0');
        }
        return value;
    }
    const bool lower = t[0] >= 'a';
    int32_t value = 0, previous = 0;
    for (size_t i = t.size(); i-- > 0;) {
        const char c = lower ? t[i] : static_cast<char>(t[i] - 'A' + 'a');
        if ((t[i] >= 'a') != lower) return -1;
        int32_t digit = 0;
        switch (c) {
        case 'i': digit = 1; break;
        case 'v': digit = 5; break;
        case 'x': digit = 10; break;
        case 'l': digit = 50; break;
        case 'c': digit = 100; break;
        case 'd': digit = 500; break;
        case 'm': digit = 1000; break;
        default: return -1;
        }
        value += digit < previous ? -digit : digit;
        previous = std::max(previous, digit);
    }
    return value > 0 && value < 5000 ? value : -1;
}

// Whether band lines `a` and `b` of pages `width` wide stand at one place across the page: their
// centres within a tenth of the width, as they are or mirrored about the page's middle (odd and
// even pages).
bool SameColumnPlace(const BandLine& a, const BandLine& b, float width) {
    const float ca = (a.x0 + a.x1) / 2, cb = (b.x0 + b.x1) / 2;
    return std::fabs(ca - cb) <= 0.1f * width || std::fabs(ca - (width - cb)) <= 0.1f * width;
}

// Page numbers counted up from page to page (BandLine) in the top and bottom bands of `pages`
// (four at least): a band line that is only a number (LonePageNumber), at the place where the pages
// beside it hold the numbers before and after it (or the two after it, or the two before it) at
// the same band and row. Rows are counted from the edge in (lines within a quarter of their size
// of a row's first line share it); a line is compared with the lines of its row on the other page.
// How many lines it removes.
int RemoveCountedPageNumbers(std::vector<PageData>& pages) {
    const int n = static_cast<int>(pages.size());
    std::vector<std::vector<BandLine>> bands(pages.size());
    std::string text;
    for (size_t p = 0; p < pages.size(); ++p) {
        const PageData& page = pages[p];
        const float h = page.height;
        std::vector<BandLine>& lines = bands[p];
        for (uint32_t li = 0; li < page.lines.size(); ++li) {
            const Line& line = page.lines[li];
            if (line.dir != 0 || line.count == 0) continue;
            const float cy = (line.vb + line.vt) / 2;
            const bool top = cy > h * (1 - kRunningBand), bottom = cy < h * kRunningBand;
            if (!top && !bottom) continue;
            lines.push_back(BandLine{li, static_cast<uint8_t>(top ? 0 : 1), 0, cy, line.u0, line.u1,
                                     LonePageNumber(LineView(page, line, text))});
        }
        // Rows from the edge in, per band: the top band's highest line first, a row's lines left
        // to right.
        std::sort(lines.begin(), lines.end(), [](const BandLine& a, const BandLine& b) {
            if (a.band != b.band) return a.band < b.band;
            if (a.cy != b.cy) return a.band == 0 ? a.cy > b.cy : a.cy < b.cy;
            return a.x0 != b.x0 ? a.x0 < b.x0 : a.line < b.line;
        });
        for (size_t i = 0; i < lines.size(); ++i) {
            BandLine& b = lines[i];
            if (i == 0 || lines[i - 1].band != b.band) continue;  // rank 0
            const BandLine& previous = lines[i - 1];
            const float size = page.lines[b.line].size;
            const bool sameRow = std::fabs(previous.cy - b.cy) <= 0.25f * size;
            b.rank = sameRow ? previous.rank : static_cast<uint8_t>(std::min(previous.rank + 1, 255));
        }
    }
    int removed = 0;
    for (int p = 0; p < n; ++p) {
        PageData& page = pages[static_cast<size_t>(p)];
        for (const BandLine& b : bands[static_cast<size_t>(p)]) {
            Line& line = page.lines[b.line];
            if ((line.flags & kLineRemoved) || b.number < 0) continue;
            const auto holds = [&](int q, int32_t value) {
                if (q < 0 || q >= n || value < 0) return false;
                for (const BandLine& o : bands[static_cast<size_t>(q)])
                    if (o.band == b.band && o.rank == b.rank && o.number == value && SameColumnPlace(b, o, page.width))
                        return true;
                return false;
            };
            const int32_t v = b.number;
            if ((holds(p - 1, v - 1) && holds(p + 1, v + 1)) || (holds(p + 1, v + 1) && holds(p + 2, v + 2)) ||
                (holds(p - 1, v - 1) && holds(p - 2, v - 2))) {
                line.flags |= kLineRemoved;
                removed++;
            }
        }
    }
    return removed;
}

} // namespace

int RemoveRunningLines(std::vector<PageData>& pages, const FeatureSink* sink) {
    const int n = static_cast<int>(pages.size());
    RunningKeys counts;
    std::string text, key;
    // Keys of the band lines, per page, to apply the decision afterwards.
    struct Candidate {
        uint32_t page;
        uint32_t line;
        uint32_t key;  // in counts
        bool pageNumber;
        bool artifact;
    };
    std::vector<Candidate> candidates;
    // One page gives no evidence of running lines (every test below needs two pages at least).
    for (int p = 0; p < n && n >= 2; ++p) {
        PageData& page = pages[static_cast<size_t>(p)];
        const float h = page.height;
        // A lone number is a page number only as the page's outermost line.
        float highest = -INFINITY, lowest = INFINITY;
        for (const Line& line : page.lines) {
            if (line.dir != 0) continue;
            highest = Fmax(highest, (line.vb + line.vt) / 2);
            lowest = Fmin(lowest, (line.vb + line.vt) / 2);
        }
        for (uint32_t li = 0; li < page.lines.size(); ++li) {
            const Line& line = page.lines[li];
            if (line.dir != 0) continue;
            const float center = (line.vb + line.vt) / 2;
            const bool top = center > h * (1 - kRunningBand);
            const bool bottom = center < h * kRunningBand;
            if (!top && !bottom) continue;
            RunningKey(LineView(page, line, text), key);
            if (key.empty()) continue;
            const bool outermost = top ? highest - center <= 1.5f * line.size : center - lowest <= 1.5f * line.size;
            Candidate c{static_cast<uint32_t>(p), li, counts.Add(top ? 'T' : 'B', key), outermost && IsPageNumberKey(key),
                        (line.flags & kLineArtifact) != 0};
            KeyCount& kc = counts.Count(c.key);
            if (kc.lastPage != p) {
                kc.lastPage = p;
                kc.total++;
                (p % 2 == 0 ? kc.odd : kc.even)++;
            }
            candidates.push_back(c);
        }
    }
    const int odd = (n + 1) / 2, even = n / 2;
    int removed = 0;
    for (const Candidate& c : candidates) {
        const KeyCount& kc = counts.Count(c.key);
        // A single page gives no evidence that a number or an artifact at its edge is a running
        // header, footer or page number.
        bool running = (c.pageNumber || c.artifact) && n >= 2;
        if (n >= 2 && kc.total >= std::max(2, (n + 1) / 2)) running = true;
        if (n >= 4 && kc.odd >= std::max(2, (odd + 1) / 2) && kc.odd * 2 > kc.total) running = true;
        if (n >= 4 && kc.even >= std::max(2, (even + 1) / 2) && kc.even * 2 > kc.total) running = true;
        if (!running) continue;
        Line& line = pages[c.page].lines[c.line];
        if (!(line.flags & kLineRemoved)) {
            line.flags |= kLineRemoved;
            removed++;
        }
    }
    // Page numbers that count up from page to page off the outermost line
    // (RemoveCountedPageNumbers).
    if (n >= 4) removed += RemoveCountedPageNumbers(pages);
    // The body size (algorithms §6.1: the most common size by characters) for the edge test: the
    // size key with the most characters, the smallest of equal counts (whatever order the keys are
    // weighed in). Keys up to kCountedSizeKeys are counted in place, the rest sorted and summed.
    constexpr int kCountedSizeKeys = 256;
    uint64_t keyChars[kCountedSizeKeys] = {};
    std::vector<std::pair<int, uint64_t>> sizeChars;
    for (const PageData& page : pages)
        for (const Line& line : page.lines) {
            if (line.dir != 0) continue;
            const int size = static_cast<int>(std::lround(line.size * 2));
            if (size >= 0 && size < kCountedSizeKeys)
                keyChars[size] += line.chars;
            else
                sizeChars.emplace_back(size, line.chars);
        }
    int bodyKey = 0;
    uint64_t bodyCount = 0;
    const auto weigh = [&](int size, uint64_t chars) {
        if (chars > bodyCount || (chars == bodyCount && size < bodyKey)) bodyKey = size, bodyCount = chars;
    };
    // A key no line has weighs as one of no characters: it never wins, being no smaller than 0.
    for (int size = 0; size < kCountedSizeKeys; ++size) weigh(size, keyChars[size]);
    std::sort(sizeChars.begin(), sizeChars.end(),
              [](const std::pair<int, uint64_t>& a, const std::pair<int, uint64_t>& b) { return a.first < b.first; });
    for (size_t i = 0; i < sizeChars.size();) {
        const int size = sizeChars[i].first;
        uint64_t chars = 0;
        for (; i < sizeChars.size() && sizeChars[i].first == size; ++i) chars += sizeChars[i].second;
        weigh(size, chars);
    }
    EdgeRows edges;
    edges.sink = sink && sink->edgeRow ? sink : nullptr;
    edges.counts = &counts;
    edges.pages = n;
    for (PageData& page : pages) {
        removed += RemoveEdgeRows(page, float(bodyKey) / 2, text, key, edges);
        removed += RemoveMarginLines(page);
    }
    return removed;
}

BlockRole FurnitureKind(const PageData& page, const Line& line, std::string& text, std::string& key) {
    RunningKey(LineView(page, line, text), key);
    if (!key.empty() && IsPageNumberKey(key)) return BlockRole::PageNumber;
    return line.dir != 0 || line.vb + line.vt >= page.height ? BlockRole::PageHeader : BlockRole::PageFooter;
}

namespace {

// Figures as obstacles (algorithms §5.1, XY-Cut++ pre-masks figures): an image beside a column
// keeps the whitespace above and below it from reading as a page-wide gap, so a column wrapped
// around a figure and its caption is not cut in two. Only images that could be content count,
// judged on the page alone so that the order is the same whether images are written or not: at
// least 1 % and under 90 % of the page, with no text over them (text on an image makes it a
// background).
constexpr float kObstacleMinShare = 0.01f;
constexpr float kObstacleMaxShare = 0.9f;
constexpr uint32_t kMaxObstacles = 64;

void AddObstacles(PageData& page, std::vector<uint32_t>& items) {
    const float pageArea = page.width * page.height;
    std::vector<float> sizes;
    for (uint32_t i : items)
        if (page.lines[i].count > 0) sizes.push_back(page.lines[i].size);
    if (sizes.empty()) return;
    std::nth_element(sizes.begin(), sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() / 2), sizes.end());
    const float size = sizes[sizes.size() / 2];
    uint32_t added = 0;
    for (const ImageBox& image : page.images) {
        if (added >= kMaxObstacles) break;
        const float area = (image.x1 - image.x0) * (image.y1 - image.y0);
        if (!(area >= kObstacleMinShare * pageArea) || area >= kObstacleMaxShare * pageArea || image.figure) continue;
        bool covered = false;
        for (size_t k = 0; k < items.size() && !covered; ++k) {
            const Line& l = page.lines[items[k]];
            const float cu = (l.u0 + l.u1) / 2, cv = (l.vb + l.vt) / 2;
            covered = l.count > 0 && cu > image.x0 + 1 && cu < image.x1 - 1 && cv > image.y0 + 1 && cv < image.y1 - 1;
        }
        if (covered) continue;
        Line obstacle;
        obstacle.u0 = image.x0, obstacle.u1 = image.x1, obstacle.vb = image.y0, obstacle.vt = image.y1;
        obstacle.baseline = image.y0;
        obstacle.size = size;
        items.push_back(static_cast<uint32_t>(page.lines.size()));
        page.lines.push_back(obstacle);
        added++;
    }
}

// Comparisons PlaceTurnedLines makes at most on a page (turned lines times upright ones); a page
// beyond keeps its turned lines after the upright text.
constexpr uint64_t kTurnedChecks = uint64_t(1) << 22;

// Lines of another direction (a chart's turned axis labels, a turned note) join the upright text's
// order where they stand, as images do (OrderLines). A run of them next to each other in their own
// order (each within three sizes of the one before, a row of axis labels) is placed as one: before
// the first upright line read below the run's top edge that shares its horizontal extent, else
// before the first upright line read below its top edge, else at the end; never inside a
// paragraph. Runs placed before the same line keep their order. `order` holds the upright lines
// first, then the turned ones in their own order.
void PlaceTurnedLines(PageData& page) {
    std::vector<uint32_t>& order = page.order;
    size_t upright = 0;
    while (upright < order.size() && page.lines[order[upright]].dir == 0) ++upright;
    const size_t turned = order.size() - upright;
    if (turned == 0 || upright == 0 || uint64_t(turned) * upright > kTurnedChecks) return;
    const auto continues = [&](const Line& a, const Line& b) {
        if (a.count == 0 || b.count == 0 || a.dir != 0 || b.dir != 0) return false;
        const float gap = a.vb - b.vt;
        return gap > -0.3f * a.size && gap < 0.8f * a.size && b.u0 < a.u1 && a.u0 < b.u1 &&
               std::fabs(a.size - b.size) <= 0.15f * a.size;
    };
    // The turned lines' boxes on the page.
    struct Box {
        float x0, y0, x1, y1;
    };
    std::vector<Box> boxes(turned);
    for (size_t t = 0; t < turned; ++t) {
        const Line& line = page.lines[order[upright + t]];
        Box b{INFINITY, INFINITY, -INFINITY, -INFINITY};
        for (uint32_t k = 0; k < line.count; ++k) {
            const UprightBox g = GlyphPageBox(page, page.lineGlyphs[line.first + k]);
            b.x0 = Fmin(b.x0, g.x0), b.y0 = Fmin(b.y0, g.y0), b.x1 = Fmax(b.x1, g.x1), b.y1 = Fmax(b.y1, g.y1);
        }
        boxes[t] = b;
    }
    // before[t]: the upright line the turned line t goes before (`upright` for the end).
    std::vector<uint32_t> before(turned);
    for (size_t first = 0; first < turned;) {
        size_t end = first + 1;
        Box run = boxes[first];
        for (; end < turned; ++end) {
            const Line& a = page.lines[order[upright + end - 1]];
            const Line& b = page.lines[order[upright + end]];
            const Box& p = boxes[end - 1];
            const Box& q = boxes[end];
            const float dx = Fmax(Fmax(p.x0, q.x0) - Fmin(p.x1, q.x1), 0.0f);
            const float dy = Fmax(Fmax(p.y0, q.y0) - Fmin(p.y1, q.y1), 0.0f);
            if (b.dir != a.dir || !(Fmax(dx, dy) <= 3 * Fmax(a.size, b.size))) break;
            run.x0 = Fmin(run.x0, q.x0), run.y0 = Fmin(run.y0, q.y0), run.x1 = Fmax(run.x1, q.x1), run.y1 = Fmax(run.y1, q.y1);
        }
        size_t at = upright, below = upright;
        for (size_t k = 0; k < upright; ++k) {
            const Line& l = page.lines[order[k]];
            if (!(l.vt <= run.y1)) continue;
            if (below == upright) below = k;
            if (l.u1 > run.x0 && l.u0 < run.x1) {
                at = k;
                break;
            }
        }
        if (at == upright) at = below;
        while (at > 0 && at < upright && continues(page.lines[order[at - 1]], page.lines[order[at]])) ++at;
        for (size_t t = first; t < end; ++t) before[t] = static_cast<uint32_t>(at);
        first = end;
    }
    std::vector<uint32_t> turnedAt(turned);  // the turned lines by where they go, each place's in order
    for (size_t t = 0; t < turned; ++t) turnedAt[t] = static_cast<uint32_t>(t);
    std::stable_sort(turnedAt.begin(), turnedAt.end(), [&](uint32_t a, uint32_t b) { return before[a] < before[b]; });
    std::vector<uint32_t> placed;
    placed.reserve(order.size());
    size_t next = 0;
    for (size_t k = 0; k <= upright; ++k) {
        for (; next < turned && before[turnedAt[next]] == k; ++next) placed.push_back(order[upright + turnedAt[next]]);
        if (k < upright) placed.push_back(order[k]);
    }
    order.swap(placed);
}

// Notes at the foot of a page's columns are read after the body of every column: the body runs on
// from one column to the next, its notes come after it. A run of notes is a maximal run of upright
// lines in the order, going down its column, set at most 0.9 times the size of the line read just
// before it, which stands right above the run in its column; the run ends its column (the next
// line in the order starts higher on the page, or the order ends), lies in the page's lower half,
// holds no caption, and has a line that starts with a note number (one to three digits and a
// space) or a note mark (*, †, ‡). The runs move, in their order, after the page's other lines
// when a line that is no note follows the first of them. Notes may well hold more of a page's
// characters than its body (a book's page of scholarly notes).
void DeferNotes(PageData& page) {
    std::vector<uint32_t>& order = page.order;
    if (order.size() < 4) return;
    std::vector<uint8_t> note(order.size(), 0);
    std::string text;
    bool any = false;
    size_t firstRun = order.size();
    for (size_t k = 1; k < order.size();) {
        const Line& start = page.lines[order[k]];
        const Line& before = page.lines[order[k - 1]];
        const float small = 0.9f * before.size;
        if (start.dir != 0 || before.dir != 0 || !(start.size <= small)) {
            ++k;
            continue;
        }
        // The run goes down its column: it ends where the order jumps up the page (a new column).
        size_t end = k + 1;
        while (end < order.size() && page.lines[order[end]].dir == 0 && page.lines[order[end]].size <= small &&
               page.lines[order[end]].vt <= page.lines[order[end - 1]].vt + 0.5f * before.size)
            ++end;
        const Line& last = page.lines[order[end - 1]];
        // Running text above it: at least three lines of its size read down its column before it.
        uint32_t above = 1;
        for (size_t j = k - 1; j > 0 && above < 3; --j) {
            const Line& a = page.lines[order[j - 1]];
            const Line& b = page.lines[order[j]];
            if (a.dir != 0 || std::fabs(a.size - before.size) > 0.05f * before.size || a.vt < b.vt || a.vb - b.vt > 1.5f * before.size ||
                !(a.u0 < b.u1 && b.u0 < a.u1))
                break;
            above++;
        }
        bool qualifies = above >= 3 && before.vb >= start.vt - 2 * before.size && before.u0 < start.u1 && start.u0 < before.u1 &&
                         (end == order.size() || page.lines[order[end]].vt > last.vt) && start.vt < page.height / 2;
        bool numbered = false;
        for (size_t j = k; j < end && qualifies; ++j) {
            const std::string_view t = LineView(page, page.lines[order[j]], text);
            if (IsCaption(t)) qualifies = false;
            size_t digits = 0;
            while (digits < t.size() && digits < 4 && t[digits] >= '0' && t[digits] <= '9') ++digits;
            if ((digits >= 1 && digits <= 3 && digits < t.size() && t[digits] == ' ') || t.rfind("*", 0) == 0 ||
                t.rfind("\xE2\x80\xA0", 0) == 0 || t.rfind("\xE2\x80\xA1", 0) == 0)
                numbered = true;
        }
        if (qualifies && numbered) {
            for (size_t j = k; j < end; ++j) note[j] = 1;
            any = true;
            if (firstRun == order.size()) firstRun = k;
        }
        k = end;
    }
    if (!any) return;
    bool bodyAfter = false;
    for (size_t k = firstRun; k < order.size() && !bodyAfter; ++k) bodyAfter = !note[k];
    if (!bodyAfter) return;
    std::vector<uint32_t> placed;
    placed.reserve(order.size());
    for (size_t k = 0; k < order.size(); ++k)
        if (!note[k]) placed.push_back(order[k]);
    for (size_t k = 0; k < order.size(); ++k)
        if (note[k]) placed.push_back(order[k]);
    order.swap(placed);
}

// Kept page furniture (kLineFurniture, Furniture::Keep) is read apart from the text, which is
// ordered as if it had been removed: lines turned sideways (a margin stamp) and upright lines in
// the page's upper half before the text, top to bottom; the others after it, notes included.
void PlaceKeptFurniture(PageData& page) {
    // 0: not kept furniture (or a table's cell), 1: read before the text, 2: after it.
    const auto place = [&](const Line& l) {
        if ((l.flags & (kLineFurniture | kLineTableCell | kLineImage)) != kLineFurniture) return 0;
        return l.dir != 0 || l.vb + l.vt >= page.height ? 1 : 2;
    };
    size_t head = 0, kept = 0;
    for (const Line& l : page.lines) {
        const int p = place(l);
        head += p == 1;
        kept += p != 0;
    }
    if (kept == 0) return;
    std::vector<uint32_t> placed;
    placed.reserve(page.order.size() + kept);
    for (uint32_t i = 0; i < page.lines.size(); ++i)
        if (place(page.lines[i]) == 1) placed.push_back(i);
    placed.insert(placed.end(), page.order.begin(), page.order.end());
    const size_t footFrom = placed.size();
    for (uint32_t i = 0; i < page.lines.size(); ++i)
        if (place(page.lines[i]) == 2) placed.push_back(i);
    // Turned lines first, then upright lines top to bottom by rows, each row left to right: lines
    // on the first one's baseline or beside it on an offset one (a folio set lower than the title).
    const auto arrange = [&](size_t from, size_t to) {
        const auto begin = placed.begin();
        std::stable_sort(begin + static_cast<std::ptrdiff_t>(from), begin + static_cast<std::ptrdiff_t>(to),
                         [&](uint32_t a, uint32_t b) {
                             const Line& x = page.lines[a];
                             const Line& y = page.lines[b];
                             if ((x.dir != 0) != (y.dir != 0)) return x.dir != 0;
                             return x.dir == 0 && x.baseline > y.baseline;
                         });
        for (size_t r = from; r < to;) {
            const Line& first = page.lines[placed[r]];
            size_t end = r + 1;
            while (first.dir == 0 && end < to) {
                const Line& l = page.lines[placed[end]];
                const float overlap = Fmin(l.vt, first.vt) - Fmax(l.vb, first.vb);
                if (std::fabs(l.baseline - first.baseline) > 0.3f * Fmax(l.size, first.size) &&
                    overlap < 0.5f * Fmin(l.vt - l.vb, first.vt - first.vb))
                    break;
                ++end;
            }
            std::stable_sort(begin + static_cast<std::ptrdiff_t>(r), begin + static_cast<std::ptrdiff_t>(end),
                             [&](uint32_t a, uint32_t b) { return page.lines[a].u0 < page.lines[b].u0; });
            r = end;
        }
    };
    arrange(0, head);
    arrange(footFrom, placed.size());
    page.order.swap(placed);
}

} // namespace

void OrderLines(PageData& page) {
    page.order.clear();
    Orderer orderer{page, page.order, static_cast<uint32_t>(page.lines.size()), {}, {}, {}, {}};
    orderer.CollectRules();
    std::vector<uint32_t> items;
    const size_t lineCount = page.lines.size();
    for (uint8_t dir = 0; dir < 4; ++dir) {
        items.clear();
        for (uint32_t i = 0; i < lineCount; ++i)
            if (page.lines[i].dir == dir &&
                !(page.lines[i].flags & (kLineRemoved | kLineTableCell | kLineImage | kLineFurniture)))
                items.push_back(i);
        if (dir == 0) AddObstacles(page, items);
        if (!items.empty()) orderer.Order(items);
    }
    // The obstacles leave the order and the page again.
    page.order.erase(std::remove_if(page.order.begin(), page.order.end(), [&](uint32_t i) { return i >= lineCount; }),
                     page.order.end());
    page.lines.resize(lineCount);
    PlaceTurnedLines(page);
    DeferNotes(page);
    PlaceKeptFurniture(page);
    // Images join the text's order without changing it: before the first line read below their
    // top edge that shares their horizontal extent (the text after them in their column, or after
    // a full-width figure), else before the first line read below their top edge anywhere, else
    // at the end.
    for (uint32_t i = 0; i < page.lines.size(); ++i) {
        const Line& image = page.lines[i];
        if (!(image.flags & kLineImage)) continue;
        size_t at = SIZE_MAX, below = SIZE_MAX;
        for (size_t k = 0; k < page.order.size(); ++k) {
            const Line& l = page.lines[page.order[k]];
            if (l.dir != 0 || (l.flags & kLineImage) || l.vt > image.vt) continue;
            if (below == SIZE_MAX) below = k;
            if (l.u1 > image.u0 && l.u0 < image.u1) {
                at = k;
                break;
            }
        }
        if (at == SIZE_MAX) at = below != SIZE_MAX ? below : page.order.size();
        // Not inside a paragraph: a line that runs on from the one before it (the next line down
        // in its column, at the paragraph's line spacing) takes the image after the paragraph.
        const auto continues = [&](const Line& a, const Line& b) {
            if (a.count == 0 || b.count == 0 || a.dir != 0 || b.dir != 0) return false;
            const float gap = a.vb - b.vt;
            return gap > -0.3f * a.size && gap < 0.8f * a.size && b.u0 < a.u1 && a.u0 < b.u1 &&
                   std::fabs(a.size - b.size) <= 0.15f * a.size;
        };
        while (at > 0 && at < page.order.size() &&
               continues(page.lines[page.order[at - 1]], page.lines[page.order[at]]))
            ++at;
        // Images placed before the same line stay top to bottom.
        while (at > 0 && (page.lines[page.order[at - 1]].flags & kLineImage) &&
               page.lines[page.order[at - 1]].vt < image.vt)
            --at;
        while (at < page.order.size() && (page.lines[page.order[at]].flags & kLineImage) &&
               page.lines[page.order[at]].vt >= image.vt)
            ++at;
        page.order.insert(page.order.begin() + static_cast<std::ptrdiff_t>(at), i);
    }
}

void ReleaseOrderScratch() {
    PerThread<CutLevels>() = CutLevels();
}

} // namespace RayoPdf::Layout
