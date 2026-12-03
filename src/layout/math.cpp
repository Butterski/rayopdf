// SPDX-License-Identifier: Apache-2.0
#include "layout/math.h"

#include "common/minmax.h"
#include "common/per_thread.h"
#include "common/utf8.h"
#include "layout/lines.h"
#include "layout/math_tables.h"
#include "layout/math_tree.h"

#include <algorithm>
#include <cmath>

#if defined(__SSE2__)
#include <xmmintrin.h>
#endif

namespace RayoPdf::Layout {
namespace {

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Whether `name` starts with `prefix` (lowercase), case-insensitively.
bool Starts(std::string_view name, std::string_view prefix) {
    if (name.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i)
        if (Lower(name[i]) != prefix[i]) return false;
    return true;
}

bool Finite(float x) { return x == x && x - x == 0; }
// Finite() of four values at once: x - x is 0 for a finite x and NaN for an infinite or NaN one,
// and a NaN term makes the sum NaN.
bool Finite4(float a, float b, float c, float d) { return (a - a) + (b - b) + (c - c) + (d - d) == 0; }

// ---------------------------------------------------------------------------------------------
// Unicode facts.

bool IsAsciiLetter(uint32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

RAYOPDF_HOT_INLINE bool IsGreek(uint32_t c) {
    if (c < 0x391 || c > 0x3F5) return false;
    return (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) || (c >= 0x3B1 && c <= 0x3C9) || c == 0x3D1 || c == 0x3D5 ||
           c == 0x3D6 || c == 0x3F0 || c == 0x3F1 || c == 0x3F5 || c == 0x3DD;
}

// A letter of the Greek script: the Greek and Coptic block (accented letters with tonos too) and
// Greek Extended (polytonic letters and their spacing accents).
bool IsGreekScript(uint32_t c) { return (c >= 0x370 && c <= 0x3FF) || (c >= 0x1F00 && c <= 0x1FFF); }

// Operators, relations and arrows: Arrows, Mathematical Operators, Miscellaneous Mathematical
// Symbols-A and -B, Supplemental Arrows, Supplemental Mathematical Operators, and ±, ×, ÷, ¬.
bool IsMathSymbol(uint32_t c) {
    return (c >= 0x2190 && c <= 0x22FF) || (c >= 0x27C0 && c <= 0x27FF) || (c >= 0x2900 && c <= 0x2AFF) ||
           c == 0xB1 || c == 0xD7 || c == 0xF7 || c == 0xAC || c == 0x2032 || c == 0x2033;
}

// Mathematical alphabets.
enum Alphabet : uint8_t {
    kAlphaNone,
    kAlphaBold,        // \mathbf
    kAlphaBoldItalic,  // \boldsymbol
    kAlphaCal,         // \mathcal (Unicode script, CMSY capitals, Euler script)
    kAlphaScr,         // \mathscr (RSFS)
    kAlphaFrak,        // \mathfrak
    kAlphaBb,          // \mathbb
    kAlphaSans,        // \mathsf
    kAlphaMono,        // \mathtt
};

constexpr std::string_view kAlphabetCommands[] = {"",          "\\mathbf",   "\\boldsymbol", "\\mathcal", "\\mathscr",
                                                  "\\mathfrak", "\\mathbb",  "\\mathsf",     "\\mathtt"};

// Letterlike symbols that stand in the holes of the Mathematical Alphanumeric Symbols block.
struct Letterlike {
    uint32_t cp;
    char letter;
    Alphabet alphabet;
};
constexpr Letterlike kLetterlike[] = {
    {0x2102, 'C', kAlphaBb},   {0x210A, 'g', kAlphaCal},  {0x210B, 'H', kAlphaCal},  {0x210C, 'H', kAlphaFrak},
    {0x210D, 'H', kAlphaBb},   {0x210E, 'h', kAlphaNone}, {0x2110, 'I', kAlphaCal},  {0x2111, 'I', kAlphaFrak},
    {0x2112, 'L', kAlphaCal},  {0x2115, 'N', kAlphaBb},   {0x2119, 'P', kAlphaBb},   {0x211A, 'Q', kAlphaBb},
    {0x211B, 'R', kAlphaCal},  {0x211C, 'R', kAlphaFrak}, {0x211D, 'R', kAlphaBb},   {0x2124, 'Z', kAlphaBb},
    {0x2128, 'Z', kAlphaFrak}, {0x212C, 'B', kAlphaCal},  {0x212D, 'C', kAlphaFrak}, {0x212F, 'e', kAlphaCal},
    {0x2130, 'E', kAlphaCal},  {0x2131, 'F', kAlphaCal},  {0x2133, 'M', kAlphaCal},  {0x2134, 'o', kAlphaCal},
};

// The Greek letters of the Mathematical Alphanumeric Symbols' Greek alphabets, in their order.
constexpr uint32_t kMathGreek[58] = {
    0x391, 0x392, 0x393, 0x394, 0x395, 0x396, 0x397, 0x398, 0x399, 0x39A, 0x39B, 0x39C,  0x39D,  0x39E, 0x39F,
    0x3A0, 0x3A1, 0x3F4, 0x3A3, 0x3A4, 0x3A5, 0x3A6, 0x3A7, 0x3A8, 0x3A9, 0x2207, 0x3B1, 0x3B2, 0x3B3, 0x3B4,
    0x3B5, 0x3B6, 0x3B7, 0x3B8, 0x3B9, 0x3BA, 0x3BB, 0x3BC, 0x3BD, 0x3BE, 0x3BF, 0x3C0,  0x3C1,  0x3C2, 0x3C3,
    0x3C4, 0x3C5, 0x3C6, 0x3C7, 0x3C8, 0x3C9, 0x2202, 0x3F5, 0x3D1, 0x3F0, 0x3D5, 0x3F1,  0x3D6,
};

// A mathematical alphanumeric (or letterlike stand-in) as its plain letter, digit or Greek letter
// and its alphabet. False for anything else.
bool MathAlphanumeric(uint32_t cp, uint32_t& base, Alphabet& alphabet) {
    // Neither a letterlike stand-in (U+2102-U+2134) nor in the block: most characters.
    if (cp < 0x2102 || (cp > 0x2134 && cp < 0x1D400) || cp > 0x1D7FF) return false;
    for (const Letterlike& l : kLetterlike) {
        if (l.cp == cp) {
            base = static_cast<unsigned char>(l.letter);
            alphabet = l.alphabet;
            return true;
        }
    }
    if (cp < 0x1D400 || cp > 0x1D7FF) return false;
    if (cp < 0x1D6A4) {
        // Thirteen Latin alphabets of 52 letters: bold, italic, bold italic, script, bold script,
        // fraktur, double-struck, bold fraktur, sans, sans bold, sans italic, sans bold italic, mono.
        static constexpr Alphabet kLatin[13] = {kAlphaBold, kAlphaNone, kAlphaBoldItalic, kAlphaCal,  kAlphaCal,
                                                kAlphaFrak, kAlphaBb,   kAlphaFrak,       kAlphaSans, kAlphaSans,
                                                kAlphaSans, kAlphaSans, kAlphaMono};
        const uint32_t i = cp - 0x1D400;
        const uint32_t letter = i % 52;
        base = letter < 26 ? 'A' + letter : 'a' + (letter - 26);
        alphabet = kLatin[i / 52];
        return true;
    }
    if (cp == 0x1D6A4 || cp == 0x1D6A5) {
        base = cp == 0x1D6A4 ? 0x131 : 0x237;
        alphabet = kAlphaNone;
        return true;
    }
    if (cp >= 0x1D6A8 && cp < 0x1D7CA) {
        // Five Greek alphabets of 58: bold, italic, bold italic, sans bold, sans bold italic.
        static constexpr Alphabet kGreek[5] = {kAlphaBoldItalic, kAlphaNone, kAlphaBoldItalic, kAlphaBoldItalic,
                                               kAlphaBoldItalic};
        const uint32_t i = cp - 0x1D6A8;
        base = kMathGreek[i % 58];
        alphabet = kGreek[i / 58];
        return true;
    }
    if (cp >= 0x1D7CE) {
        static constexpr Alphabet kDigits[5] = {kAlphaBold, kAlphaBb, kAlphaSans, kAlphaSans, kAlphaMono};
        const uint32_t i = cp - 0x1D7CE;
        base = '0' + i % 10;
        alphabet = kDigits[i / 10];
        return true;
    }
    return false;
}

// Greek capitals KaTeX writes as Latin letters.
uint32_t LatinLookalike(uint32_t cp) {
    switch (cp) {
    case 0x391: return 'A';
    case 0x392: return 'B';
    case 0x395: return 'E';
    case 0x396: return 'Z';
    case 0x397: return 'H';
    case 0x399: return 'I';
    case 0x39A: return 'K';
    case 0x39C: return 'M';
    case 0x39D: return 'N';
    case 0x39F: return 'O';
    case 0x3A1: return 'P';
    case 0x3A4: return 'T';
    case 0x3A7: return 'X';
    case 0x3BF: return 'o';
    default: return 0;
    }
}

// Commands chosen over KaTeX's first name, and characters KaTeX names nothing for; empty for the
// rest. Where LaTeX has two spellings, the one arXiv sources use most (READoc's ground truth:
// `\to` over `\rightarrow`, `\dagger` over `\dag`).
std::string_view OverrideOf(uint32_t cp) {
    switch (cp) {
    case 0x00B7: return "\\cdot";
    case 0x2016: return "\\|";
    case 0x2022: return "\\bullet";
    case 0x2024: return ".";
    case 0x2020: return "\\dagger";
    case 0x2021: return "\\ddagger";
    case 0x2026: return "\\ldots";
    case 0x2032: return "\\prime";
    case 0x2033: return "\\prime\\prime";
    case 0x2034: return "\\prime\\prime\\prime";
    case 0x2192: return "\\to";
    case 0x2212: return "-";
    case 0x2215: return "/";
    case 0x2223: return "|";
    case 0x2225: return "\\|";
    case 0x22C5: return "\\cdot";
    case 0x22EF: return "\\cdots";
    case 0x22F1: return "\\ddots";
    case 0x2236: return ":";
    case 0x2044: return "/";
    case 0x00A0: return "~";
    case 0x2018: return "`";
    case 0x2019: return "'";
    case 0x201C: return "``";
    case 0x201D: return "''";
    case 0x2013: return "-";
    case 0x2014: return "-";
    case 0x2010: return "-";
    case 0x2011: return "-";
    case 0x02C6: return "\\hat{}";
    case 0x02DC: return "\\tilde{}";
    case 0x2329: return "\\langle";
    case 0x232A: return "\\rangle";
    case 0x3008: return "\\langle";
    case 0x3009: return "\\rangle";
    case 0x2307: return "\\wr";
    case 0x2205: return "\\emptyset";
    case 0x00F8: return "\\emptyset";
    default: return {};
    }
}

// KaTeX's command for `cp`, or empty.
std::string_view CommandOf(uint32_t cp) {
    const std::string_view chosen = OverrideOf(cp);
    if (!chosen.empty()) return chosen;
    size_t lo = 0, hi = MathTables::kCommandCount;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (MathTables::kCommands[mid].cp < cp)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < MathTables::kCommandCount && MathTables::kCommands[lo].cp == cp)
        return std::string_view(MathTables::kCommandNames + MathTables::kCommands[lo].name, MathTables::kCommands[lo].length);
    return {};
}

// The accent command of an accent character (spacing or combining), or empty.
std::string_view AccentOf(uint32_t cp) {
    switch (cp) {
    case 0x02C6: case 0x0302: case '^': return "\\hat";
    case 0x02DC: case 0x0303: case '~': return "\\tilde";
    case 0x00AF: case 0x02C9: case 0x0304: case 0x0305: return "\\bar";
    case 0x02D9: case 0x0307: return "\\dot";
    case 0x00A8: case 0x0308: return "\\ddot";
    case 0x02C7: case 0x030C: return "\\check";
    case 0x02D8: case 0x0306: return "\\breve";
    case 0x00B4: case 0x02CA: case 0x0301: return "\\acute";
    case 0x02CB: case 0x0300: return "\\grave";
    case 0x20D7: case 0x20D1: return "\\vec";
    case 0x02DA: case 0x030A: return "\\mathring";
    default: return {};
    }
}

bool IsCombining(uint32_t cp) { return (cp >= 0x300 && cp <= 0x36F) || (cp >= 0x20D0 && cp <= 0x20FF); }

// n-ary operators that take limits.
bool IsBigOperator(uint32_t cp) {
    switch (cp) {
    case 0x2211: case 0x220F: case 0x2210: case 0x22C3: case 0x22C2: case 0x22C0: case 0x22C1:
    case 0x2A00: case 0x2A01: case 0x2A02: case 0x2A04: case 0x2A06:
    case 0x222B: case 0x222C: case 0x222D: case 0x222E: case 0x222F: case 0x2230: case 0x2A0C:
        return true;
    default:
        return false;
    }
}

bool IsIntegral(uint32_t cp) { return (cp >= 0x222B && cp <= 0x2230) || cp == 0x2A0C; }

bool IsRelation(uint32_t cp) {
    switch (cp) {
    case '=': case '<': case '>': case 0x2264: case 0x2265: case 0x2260: case 0x2261: case 0x2248: case 0x223C:
    case 0x2243: case 0x2245: case 0x2208: case 0x2209: case 0x2282: case 0x2283: case 0x2286: case 0x2287:
    case 0x2192: case 0x2190: case 0x21D2: case 0x21D0: case 0x21D4: case 0x2194: case 0x21A6: case 0x21AA: case 0x21A9:
    case 0x226A: case 0x226B: case 0x227A: case 0x227B: case 0x2AAF: case 0x2AB0: case 0x221D: case 0x2254:
    case 0x2A7D: case 0x2A7E: case 0x2266: case 0x2267: case 0x22A2: case 0x2250: case 0x225C: case 0x2223:
        return true;
    default:
        return false;
    }
}

// A symbol set between two operands: relations, arrows and binary operators (±, ×, ∈, ⊂, ∪, ≤,
// ⇒, ⩽), not the operands, quantifiers, n-ary operators, integrals and dots of the same blocks.
bool IsInfixSymbol(uint32_t cp) {
    if (cp == 0xB1 || cp == 0xD7 || cp == 0xF7) return true;
    if ((cp >= 0x2190 && cp <= 0x21FF) || (cp >= 0x27F0 && cp <= 0x27FF) || (cp >= 0x2A7D && cp <= 0x2AFF)) return true;
    if (cp < 0x2208 || cp > 0x22FF) return false;
    return !((cp >= 0x220E && cp <= 0x2211) || (cp >= 0x221A && cp <= 0x2222 && cp != 0x221D) ||
             (cp >= 0x222B && cp <= 0x2235) || cp == 0x22A4 || cp == 0x22A5 || (cp >= 0x22C0 && cp <= 0x22C3) ||
             (cp >= 0x22EE && cp <= 0x22F1));
}

// Delimiters: 1 opening, 2 closing, 3 either (bars).
int DelimiterSide(uint32_t cp) {
    switch (cp) {
    case '(': case '[': case '{': case 0x27E8: case 0x2308: case 0x230A: case 0x2329: case 0x27E6: return 1;
    case ')': case ']': case '}': case 0x27E9: case 0x2309: case 0x230B: case 0x232A: case 0x27E7: return 2;
    case '|': case 0x2223: case 0x2225: case 0x2016: return 3;
    default: return 0;
    }
}

// Delimiter pieces (U+239B-23AD, U+23B7 radical bottom, U+23D0 vertical line extension): which
// stack they belong to, 0 for none: 1 ( 2 ) 3 [ 4 ] 5 { 6 } 7 √ 8 | 10 ‖ (9: either brace).
int PieceFamily(uint32_t cp) {
    if (cp >= 0x239B && cp <= 0x239D) return 1;
    if (cp >= 0x239E && cp <= 0x23A0) return 2;
    if (cp >= 0x23A1 && cp <= 0x23A3) return 3;
    if (cp >= 0x23A4 && cp <= 0x23A6) return 4;
    if (cp >= 0x23A7 && cp <= 0x23A9) return 5;
    if (cp >= 0x23AB && cp <= 0x23AD) return 6;
    if (cp == 0x23AA) return 9;  // brace extension: either side
    if (cp == 0x23B7 || cp == 0xE000 || cp == 0xE001) return 7;
    if (cp == 0x23D0) return 8;
    return 0;
}

// TeX's extension font draws \big| and taller bars (\| too) as pieces 0.6 em high stacked on one
// another (cmex10's 0x0C ∣, 0x0D ∥): their stack (PieceFamily) when `cp` is one, else 0.
int BarPieceFamily(uint32_t cp) {
    if (cp == '|' || cp == 0x2223 || cp == 0x23D0) return 8;
    if (cp == 0x2225 || cp == 0x2016) return 10;
    return 0;
}

// KaTeX's function names (\sin), written as commands.
constexpr std::string_view kFunctions[] = {
    "arccos", "arcsin", "arctan", "arg", "cos",  "cosh", "cot", "coth", "csc", "deg",    "det",    "dim", "exp",
    "gcd",    "hom",    "inf",    "ker", "lg",   "lim",  "ln",  "log",  "max", "min",    "Pr",     "sec", "sin",
    "sinh",   "sup",    "tan",    "tanh", "liminf", "limsup",
};

// Operator names without a KaTeX command, which papers declare (\DeclareMathOperator) or write
// as \operatorname: written \operatorname{…}. Only names prose rarely uses as words.
constexpr std::string_view kOperatorNames[] = {"tr",    "Tr",   "diag", "diam", "supp", "sgn", "span", "Hom",
                                               "Aut",   "Var",  "Cov",  "codim", "grad", "curl", "Spec", "Ker"};

// A word of up to 8 bytes as one integer (its first byte lowest), to compare with a name at once.
constexpr uint64_t Pack(std::string_view word) {
    uint64_t key = 0;
    for (size_t i = 0; i < word.size() && i < 8; ++i) key |= uint64_t(static_cast<uint8_t>(word[i])) << (8 * i);
    return key;
}

constexpr size_t kFunctionCount = sizeof(kFunctions) / sizeof(kFunctions[0]);
constexpr size_t kOperatorNameCount = sizeof(kOperatorNames) / sizeof(kOperatorNames[0]);
// A name's key: its bytes with the length in the top byte (every name is shorter than 8).
constexpr uint64_t NameKey(std::string_view word) { return Pack(word) | uint64_t(word.size()) << 56; }
// The names' keys, each in its slot of 64 by a multiplicative hash under which no two of one list
// collide (checked at compile time); an empty slot holds 0, which no key is.
constexpr uint64_t kFunctionHash = 0x0e780da6a9f0c4b1;
constexpr size_t FunctionSlot(uint64_t key) { return static_cast<size_t>((key * kFunctionHash) >> 58); }
struct NameKeys {
    uint64_t key[64] = {};
    bool unique = true;
    constexpr NameKeys(const std::string_view* names, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            const uint64_t k = NameKey(names[i]);
            uint64_t& slot = key[FunctionSlot(k)];
            unique = unique && slot == 0;
            slot = k;
        }
    }
};
constexpr NameKeys kFunctionKeys(kFunctions, kFunctionCount);
static_assert(kFunctionKeys.unique, "two function names share a slot: choose another kFunctionHash");
constexpr NameKeys kOperatorKeys(kOperatorNames, kOperatorNameCount);
static_assert(kOperatorKeys.unique, "two operator names share a slot: choose another kFunctionHash");

bool IsFunctionName(std::string_view word) {
    if (word.size() < 2 || word.size() > 6) return false;  // every name has 2 to 6 letters
    const uint64_t key = NameKey(word);
    return kFunctionKeys.key[FunctionSlot(key)] == key;
}

bool IsOperatorName(std::string_view word) {
    if (word.size() < 2 || word.size() > 5) return false;  // every name has 2 to 5 letters
    const uint64_t key = NameKey(word);
    return kOperatorKeys.key[FunctionSlot(key)] == key;
}

// Short English words set upright in formulas ("for", "if", "and"): \text, not \mathrm.
bool IsConnective(std::string_view word) {
    static constexpr std::string_view kWords[] = {"if", "for", "and", "or", "of", "in", "on", "at", "as",
                                                  "is", "to", "all", "any", "but", "not", "so", "s.t", "iff"};
    for (std::string_view w : kWords)
        if (w == word) return true;
    return false;
}

// The WinAnsi code of a character (the font module's last guess reads a code as WinAnsi), or -1.
int WinAnsiCode(uint32_t cp) {
    if (cp < 0x80 || (cp >= 0xA0 && cp <= 0xFF)) return static_cast<int>(cp);
    static constexpr uint16_t kHigh[32] = {0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                           0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
                                           0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                           0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};
    for (int i = 0; i < 32; ++i)
        if (kHigh[i] == cp) return 0x80 + i;
    return -1;
}

// The symbol of code `code` of a TeX math font, through the font's encoding (KaTeX's tables).
// False when the font has no known encoding or the code means nothing.
bool TexCodeSymbol(MathFont font, int code, uint32_t& cp, uint8_t& family) {
    int table = -1;
    switch (font) {
    case MathFont::Italic: table = MathTables::kOml; break;
    case MathFont::Symbol: table = MathTables::kOms; break;
    case MathFont::Extension: table = MathTables::kOmx; break;
    case MathFont::AmsSymbol: table = MathTables::kMsam; break;
    case MathFont::Blackboard: table = MathTables::kMsbm; break;
    default: return false;
    }
    // Type 1 versions of TeX's fonts repeat codes 0-32 at 0xA1-0xC4 (0xAD skipped).
    if (code >= 0xA1 && code <= 0xAC) code -= 0xA1;
    else if (code >= 0xAE && code <= 0xC4) code = code - 0xAE + 12;
    if (code < 0 || code >= 128) return false;
    // Codes KaTeX's tables leave out: cmsy10's \mapstochar (0x37), drawn over the arrow after it
    // (\mapsto), and cmmi10's hooks (0x2C \lhook, 0x2D \rhook), set against an arrow
    // (\hookrightarrow, \hookleftarrow), read as the arrows they make; Row joins them.
    if ((font == MathFont::Symbol && code == 0x37) || (font == MathFont::Italic && (code == 0x2C || code == 0x2D))) {
        cp = code == 0x37 ? 0x21A6 : code == 0x2C ? 0x21AA : 0x21A9;
        family = 0;
        return true;
    }
    const uint32_t entry = MathTables::kTexCodes[table][code];
    if ((entry & 0x1FFFFF) == 0) return false;
    cp = entry & 0x1FFFFF;
    family = static_cast<uint8_t>(entry >> 24);
    return true;
}

// The symbol behind a WinAnsi guess `guess` of a glyph of a TeX math font (the font named the
// glyph nothing the Adobe Glyph List knows): the code back from WinAnsi, then the font's encoding.
bool TexSymbol(MathFont font, uint32_t guess, uint32_t& cp, uint8_t& family) {
    return TexCodeSymbol(font, WinAnsiCode(guess), cp, family);
}

// The symbol of code `code` of a kMathFontCoded font: TeX's encoding of its class (OAMathSymbols
// follows cmsy10), and for newtx's txexs (the extension font of class Extension) its own codes
// past 0x7F: parenthesis pieces at 0xA9-0xAE (left and right top, bottom, extension) and the
// large operators of cmex10's 0x48-0x61 at 125 codes up (∑ at 0xD5, ∏ at 0xD6).
bool CodedSymbol(MathFont font, int code, uint32_t& cp, uint8_t& family) {
    if (code < 0 || code > 0xFF) return false;
    if (code < 0x80) return TexCodeSymbol(font, code, cp, family);
    if (font != MathFont::Extension) return false;
    static constexpr uint8_t kPieces[6] = {0x30, 0x31, 0x40, 0x41, 0x42, 0x43};
    if (code >= 0xA9 && code <= 0xAE) return TexCodeSymbol(font, kPieces[code - 0xA9], cp, family);
    if (code >= 0x48 + 125 && code <= 0x61 + 125) return TexCodeSymbol(font, code - 125, cp, family);
    return false;
}

// mathabx's encodings (mathabx.dcl, Anthony Phan): per code, the character the T1 (Cork) text
// encoding gives it (what a ToUnicode built from the fonts' glyph names reads), its symbol, and
// for TeX-mathx's delimiters their TexFamily by size (Size1, \big, for the first of each).
// Display operators of TeX-mathx follow their text ones (∑ 0xB0 and 0xB8). Sorted by code.
struct AbxCode {
    uint8_t code;
    uint16_t cork;
    uint16_t cp;
    uint8_t family;
};
constexpr AbxCode kAbxA[] = {
    {0x00, 0x0060, 0x002B, 0}, {0x01, 0x00B4, 0x2212, 0}, {0x02, 0x02C6, 0x00D7, 0}, {0x03, 0x02DC, 0x00F7, 0},
    {0x04, 0x00A8, 0x22C5, 0}, {0x05, 0x02DD, 0x2218, 0}, {0x06, 0x02DA, 0x2217, 0}, {0x08, 0x02D8, 0x00B1, 0},
    {0x09, 0x00AF, 0x2213, 0}, {0x0A, 0x02D9, 0x22C9, 0}, {0x0B, 0x00B8, 0x22CA, 0}, {0x0C, 0x02DB, 0x22C4, 0},
    {0x0D, 0x201A, 0x2219, 0}, {0x0E, 0x2039, 0x22C6, 0}, {0x10, 0x201C, 0x003D, 0}, {0x11, 0x201D, 0x2261, 0},
    {0x12, 0x201E, 0x223C, 0}, {0x13, 0x00AB, 0x2248, 0}, {0x14, 0x00BB, 0x2243, 0}, {0x15, 0x2013, 0x2245, 0},
    {0x16, 0x2014, 0x224D, 0}, {0x18, 0x2030, 0x2260, 0}, {0x1A, 0x0237, 0x2241, 0}, {0x20, 0x2423, 0x00AC, 0},
    {0x21, 0x0021, 0x226A, 0}, {0x22, 0x0022, 0x226B, 0}, {0x24, 0x0024, 0x22A2, 0}, {0x25, 0x0025, 0x22A3, 0},
    {0x26, 0x0026, 0x22AC, 0}, {0x28, 0x0028, 0x22A8, 0}, {0x2A, 0x002A, 0x22AD, 0}, {0x2C, 0x002C, 0x22A9, 0},
    {0x2E, 0x002E, 0x22AE, 0}, {0x30, 0x0030, 0x00B0, 0}, {0x31, 0x0031, 0x2032, 0}, {0x35, 0x0035, 0x266D, 0},
    {0x36, 0x0036, 0x266E, 0}, {0x37, 0x0037, 0x266F, 0}, {0x38, 0x0038, 0x221E, 0}, {0x39, 0x0039, 0x221D, 0},
    {0x3E, 0x003E, 0x2A3F, 0}, {0x3F, 0x003F, 0x221A, 0}, {0x40, 0x0040, 0x2200, 0}, {0x41, 0x0041, 0x2201, 0},
    {0x42, 0x0042, 0x2202, 0}, {0x44, 0x0044, 0x2203, 0}, {0x45, 0x0045, 0x2204, 0}, {0x46, 0x0046, 0x2132, 0},
    {0x47, 0x0047, 0x2141, 0}, {0x48, 0x0048, 0x2205, 0}, {0x4A, 0x004A, 0x22A4, 0}, {0x4B, 0x004B, 0x22A5, 0},
    {0x4E, 0x004E, 0x22CF, 0}, {0x4F, 0x004F, 0x22CE, 0}, {0x50, 0x0050, 0x2208, 0}, {0x52, 0x0052, 0x2209, 0},
    {0x58, 0x0058, 0x2229, 0}, {0x59, 0x0059, 0x222A, 0}, {0x5A, 0x005A, 0x228E, 0}, {0x5B, 0x005B, 0x2293, 0},
    {0x5C, 0x005C, 0x2294, 0}, {0x5E, 0x005E, 0x2227, 0}, {0x5F, 0x005F, 0x2228, 0}, {0x60, 0x2018, 0x2295, 0},
    {0x61, 0x0061, 0x2296, 0}, {0x62, 0x0062, 0x2297, 0}, {0x64, 0x0064, 0x2299, 0}, {0x6D, 0x006D, 0x2298, 0},
    {0x70, 0x0070, 0x0028, 0}, {0x71, 0x0071, 0x0029, 0}, {0x72, 0x0072, 0x005B, 0}, {0x73, 0x0073, 0x005D, 0},
    {0x74, 0x0074, 0x007B, 0}, {0x75, 0x0075, 0x007D, 0}, {0x78, 0x0078, 0x27E8, 0}, {0x79, 0x0079, 0x27E9, 0},
    {0x7A, 0x007A, 0x2216, 0}, {0x7B, 0x007B, 0x002F, 0}, {0x7C, 0x007C, 0x007C, 0}, {0x7D, 0x007D, 0x2016, 0},
    {0x80, 0x0102, 0x2282, 0}, {0x81, 0x0104, 0x2283, 0}, {0x84, 0x010E, 0x2286, 0}, {0x85, 0x011A, 0x2287, 0},
    {0x86, 0x0118, 0x2288, 0}, {0x87, 0x011E, 0x2289, 0}, {0x88, 0x0139, 0x228A, 0}, {0x89, 0x013D, 0x228B, 0},
    {0x8C, 0x0147, 0x2AC5, 0}, {0x8D, 0x014A, 0x2AC6, 0}, {0x90, 0x0158, 0x2ACB, 0}, {0x91, 0x015A, 0x2ACC, 0},
    {0x94, 0x0164, 0x22D0, 0}, {0x95, 0x0162, 0x22D1, 0}, {0x98, 0x0178, 0x25C3, 0}, {0x99, 0x0179, 0x25B9, 0},
    {0x9A, 0x017D, 0x22EA, 0}, {0x9B, 0x017B, 0x22EB, 0}, {0x9E, 0x0111, 0x22EC, 0}, {0x9F, 0x00A7, 0x22ED, 0},
    {0xA0, 0x0103, 0x003C, 0}, {0xA1, 0x0105, 0x003E, 0}, {0xA2, 0x0107, 0x226E, 0}, {0xA3, 0x010D, 0x226F, 0},
    {0xA4, 0x010F, 0x2264, 0}, {0xA5, 0x011B, 0x2265, 0}, {0xA6, 0x0119, 0x2270, 0}, {0xA7, 0x011F, 0x2271, 0},
    {0xAC, 0x0148, 0x2A87, 0}, {0xAD, 0x014B, 0x2A88, 0}, {0xAE, 0x0151, 0x2266, 0}, {0xAF, 0x0155, 0x2267, 0},
    {0xB2, 0x0161, 0x2268, 0}, {0xB3, 0x015F, 0x2269, 0}, {0xB6, 0x0171, 0x2A95, 0}, {0xB7, 0x016F, 0x2A96, 0},
    {0xBA, 0x017E, 0x2276, 0}, {0xBB, 0x017C, 0x2277, 0}, {0xBC, 0x0133, 0x22DA, 0}, {0xBD, 0x00A1, 0x22DB, 0},
    {0xBE, 0x00BF, 0x2A8B, 0}, {0xBF, 0x00A3, 0x2A8C, 0}, {0xC0, 0x00C0, 0x2272, 0}, {0xC1, 0x00C1, 0x2273, 0},
    {0xC4, 0x00C4, 0x22E6, 0}, {0xC5, 0x00C5, 0x22E7, 0}, {0xC6, 0x00C6, 0x2A85, 0}, {0xC7, 0x00C7, 0x2A86, 0},
    {0xCA, 0x00CA, 0x2A89, 0}, {0xCB, 0x00CB, 0x2A8A, 0}, {0xCC, 0x00CC, 0x22D6, 0}, {0xCD, 0x00CD, 0x22D7, 0},
    {0xCE, 0x00CE, 0x22D8, 0}, {0xCF, 0x00CF, 0x22D9, 0}, {0xD0, 0x00D0, 0x2190, 0}, {0xD1, 0x00D1, 0x2192, 0},
    {0xD2, 0x00D2, 0x2191, 0}, {0xD3, 0x00D3, 0x2193, 0}, {0xD4, 0x00D4, 0x2196, 0}, {0xD5, 0x00D5, 0x2197, 0},
    {0xD6, 0x00D6, 0x2199, 0}, {0xD7, 0x0152, 0x2198, 0}, {0xD8, 0x00D8, 0x2194, 0}, {0xD9, 0x00D9, 0x2195, 0},
    {0xDA, 0x00DA, 0x219A, 0}, {0xDB, 0x00DB, 0x219B, 0}, {0xDC, 0x00DC, 0x21AE, 0}, {0xDD, 0x00DD, 0x2212, 0},
    {0xDE, 0x00DE, 0x21A6, 0}, {0xE0, 0x00E0, 0x21BC, 0}, {0xE1, 0x00E1, 0x21C0, 0}, {0xE2, 0x00E2, 0x21BD, 0},
    {0xE3, 0x00E3, 0x21C1, 0}, {0xE4, 0x00E4, 0x21BF, 0}, {0xE5, 0x00E5, 0x21C3, 0}, {0xE6, 0x00E6, 0x21BE, 0},
    {0xE7, 0x00E7, 0x21C2, 0}, {0xE8, 0x00E8, 0x21CB, 0}, {0xE9, 0x00E9, 0x21CC, 0}, {0xF0, 0x00F0, 0x21D0, 0},
    {0xF1, 0x00F1, 0x21D2, 0}, {0xF2, 0x00F2, 0x21D1, 0}, {0xF3, 0x00F3, 0x21D3, 0}, {0xF4, 0x00F4, 0x21D4, 0},
    {0xF5, 0x00F5, 0x21D5, 0}, {0xF6, 0x00F6, 0x21CD, 0}, {0xF7, 0x0153, 0x21CF, 0}, {0xF8, 0x00F8, 0x21CE, 0}
};
constexpr AbxCode kAbxB[] = {
    {0x00, 0x0060, 0x2214, 0}, {0x05, 0x02DD, 0x25A1, 0}, {0x0B, 0x00B8, 0x22C7, 0}, {0x0E, 0x2039, 0x2605, 0},
    {0x13, 0x00AB, 0x2253, 0}, {0x14, 0x00BB, 0x2252, 0}, {0x16, 0x2014, 0x2239, 0}, {0x1A, 0x0237, 0x2257, 0},
    {0x20, 0x2423, 0x226C, 0}, {0x21, 0x0021, 0x2323, 0}, {0x22, 0x0022, 0x2322, 0}, {0x24, 0x0024, 0x22CB, 0},
    {0x25, 0x0025, 0x22CC, 0}, {0x26, 0x0026, 0x22D4, 0}, {0x27, 0x2019, 0x22C8, 0}, {0x2A, 0x002A, 0x22AF, 0},
    {0x2C, 0x002C, 0x22AA, 0}, {0x36, 0x0036, 0x2234, 0}, {0x37, 0x0037, 0x2235, 0}, {0x3D, 0x003D, 0x2220, 0},
    {0x3E, 0x003E, 0x2221, 0}, {0x3F, 0x003F, 0x2222, 0}, {0x58, 0x0058, 0x22BC, 0}, {0x59, 0x0059, 0x22BB, 0},
    {0x5A, 0x005A, 0x2A5E, 0}, {0x60, 0x2018, 0x229E, 0}, {0x61, 0x0061, 0x229F, 0}, {0x62, 0x0062, 0x22A0, 0},
    {0x64, 0x0064, 0x22A1, 0}, {0x70, 0x0070, 0x27EE, 0}, {0x71, 0x0071, 0x27EF, 0}, {0x72, 0x0072, 0x2308, 0},
    {0x73, 0x0073, 0x2309, 0}, {0x74, 0x0074, 0x230A, 0}, {0x75, 0x0075, 0x230B, 0}, {0x78, 0x0078, 0x231C, 0},
    {0x79, 0x0079, 0x231D, 0}, {0x7A, 0x007A, 0x231E, 0}, {0x7B, 0x007B, 0x231F, 0}, {0x80, 0x0102, 0x228F, 0},
    {0x81, 0x0104, 0x2290, 0}, {0x84, 0x010E, 0x2291, 0}, {0x85, 0x011A, 0x2292, 0}, {0x9D, 0x0130, 0x25BC, 0},
    {0x9E, 0x0111, 0x25C0, 0}, {0x9F, 0x00A7, 0x25B6, 0}, {0xA0, 0x0103, 0x227A, 0}, {0xA1, 0x0105, 0x227B, 0},
    {0xA2, 0x0107, 0x2280, 0}, {0xA3, 0x010D, 0x2281, 0}, {0xA4, 0x010F, 0x227C, 0}, {0xA5, 0x011B, 0x227D, 0},
    {0xA8, 0x013A, 0x2AAF, 0}, {0xA9, 0x013E, 0x2AB0, 0}, {0xAA, 0x0142, 0x22E0, 0}, {0xAB, 0x0144, 0x22E1, 0},
    {0xB6, 0x0171, 0x22DE, 0}, {0xB7, 0x016F, 0x22DF, 0}, {0xC0, 0x00C0, 0x227E, 0}, {0xC1, 0x00C1, 0x227F, 0},
    {0xC4, 0x00C4, 0x22E8, 0}, {0xC5, 0x00C5, 0x22E9, 0}, {0xC6, 0x00C6, 0x2AB7, 0}, {0xC7, 0x00C7, 0x2AB8, 0},
    {0xCA, 0x00CA, 0x2AB9, 0}, {0xCB, 0x00CB, 0x2ABA, 0}, {0xD0, 0x00D0, 0x21C7, 0}, {0xD1, 0x00D1, 0x21C9, 0},
    {0xD2, 0x00D2, 0x21C8, 0}, {0xD3, 0x00D3, 0x21CA, 0}, {0xD4, 0x00D4, 0x21C6, 0}, {0xD5, 0x00D5, 0x21C4, 0},
    {0xE2, 0x00E2, 0x21A9, 0}, {0xE3, 0x00E3, 0x21AA, 0}, {0xE4, 0x00E4, 0x2571, 0}, {0xE5, 0x00E5, 0x2572, 0},
    {0xE8, 0x00E8, 0x21B0, 0}, {0xE9, 0x00E9, 0x21B1, 0}, {0xEC, 0x00EC, 0x21AB, 0}, {0xED, 0x00ED, 0x21AC, 0},
    {0xF0, 0x00F0, 0x21B6, 0}, {0xF1, 0x00F1, 0x21B7, 0}, {0xF6, 0x00F6, 0x21BA, 0}, {0xF7, 0x0153, 0x21BB, 0},
    {0xF9, 0x00F9, 0x21DD, 0}, {0xFA, 0x00FA, 0x21AD, 0}
};
constexpr AbxCode kAbxX[] = {
    {0x00, 0x0060, 0x0028, 3}, {0x01, 0x00B4, 0x0028, 4}, {0x02, 0x02C6, 0x0028, 5}, {0x03, 0x02DC, 0x0028, 6},
    {0x04, 0x00A8, 0x0028, 6}, {0x05, 0x02DD, 0x0028, 6}, {0x06, 0x02DA, 0x0028, 6}, {0x07, 0x02C7, 0x007C, 0},
    {0x08, 0x02D8, 0x0029, 3}, {0x09, 0x00AF, 0x0029, 4}, {0x0A, 0x02D9, 0x0029, 5}, {0x0B, 0x00B8, 0x0029, 6},
    {0x0C, 0x02DB, 0x0029, 6}, {0x0D, 0x201A, 0x0029, 6}, {0x0E, 0x2039, 0x0029, 6}, {0x0F, 0x203A, 0x2016, 0},
    {0x10, 0x201C, 0x005B, 3}, {0x11, 0x201D, 0x005B, 4}, {0x12, 0x201E, 0x005B, 5}, {0x13, 0x00AB, 0x005B, 6},
    {0x14, 0x00BB, 0x005B, 6}, {0x15, 0x2013, 0x005B, 6}, {0x16, 0x2014, 0x005B, 6}, {0x18, 0x2030, 0x005D, 3},
    {0x19, 0x0131, 0x005D, 4}, {0x1A, 0x0237, 0x005D, 5}, {0x20, 0x2423, 0x007B, 3}, {0x21, 0x0021, 0x007B, 4},
    {0x22, 0x0022, 0x007B, 5}, {0x23, 0x0023, 0x007B, 6}, {0x24, 0x0024, 0x007B, 6}, {0x25, 0x0025, 0x007B, 6},
    {0x26, 0x0026, 0x007B, 6}, {0x28, 0x0028, 0x007D, 3}, {0x29, 0x0029, 0x007D, 4}, {0x2A, 0x002A, 0x007D, 5},
    {0x2B, 0x002B, 0x007D, 6}, {0x2C, 0x002C, 0x007D, 6}, {0x2D, 0x002D, 0x007D, 6}, {0x2E, 0x002E, 0x007D, 6},
    {0x40, 0x0040, 0x27E8, 3}, {0x41, 0x0041, 0x27E8, 4}, {0x42, 0x0042, 0x27E8, 5}, {0x43, 0x0043, 0x27E8, 6},
    {0x44, 0x0044, 0x27E9, 3}, {0x45, 0x0045, 0x27E9, 4}, {0x46, 0x0046, 0x27E9, 5}, {0x47, 0x0047, 0x27E9, 6},
    {0x48, 0x0048, 0x005C, 3}, {0x49, 0x0049, 0x005C, 4}, {0x4A, 0x004A, 0x005C, 5}, {0x4B, 0x004B, 0x005C, 6},
    {0x4C, 0x004C, 0x002F, 3}, {0x4D, 0x004D, 0x002F, 4}, {0x4E, 0x004E, 0x002F, 5}, {0x4F, 0x004F, 0x002F, 6},
    {0x50, 0x0050, 0x2308, 3}, {0x51, 0x0051, 0x2308, 4}, {0x52, 0x0052, 0x2308, 5}, {0x53, 0x0053, 0x2308, 6},
    {0x54, 0x0054, 0x2309, 3}, {0x55, 0x0055, 0x2309, 4}, {0x56, 0x0056, 0x2309, 5}, {0x57, 0x0057, 0x2309, 6},
    {0x58, 0x0058, 0x230A, 3}, {0x59, 0x0059, 0x230A, 4}, {0x5A, 0x005A, 0x230A, 5}, {0x5B, 0x005B, 0x230A, 6},
    {0x5C, 0x005C, 0x230B, 3}, {0x5D, 0x005D, 0x230B, 4}, {0x5E, 0x005E, 0x230B, 5}, {0x5F, 0x005F, 0x230B, 6},
    {0x93, 0x015E, 0x22C2, 0}, {0x94, 0x0164, 0x22C3, 0}, {0x95, 0x0162, 0x2A04, 0}, {0x97, 0x016E, 0x2A06, 0},
    {0x99, 0x0179, 0x22C0, 0}, {0x9A, 0x017D, 0x22C1, 0}, {0x9D, 0x0130, 0x2191, 0}, {0x9E, 0x0111, 0x2193, 0},
    {0x9F, 0x00A7, 0x2195, 0}, {0xA3, 0x010D, 0x22C2, 0}, {0xA4, 0x010F, 0x22C3, 0}, {0xA5, 0x011B, 0x2A04, 0},
    {0xA7, 0x011F, 0x2A06, 0}, {0xA9, 0x013E, 0x22C0, 0}, {0xAA, 0x0142, 0x22C1, 0}, {0xAD, 0x014B, 0x21D1, 0},
    {0xAE, 0x0151, 0x21D3, 0}, {0xAF, 0x0155, 0x21D5, 0}, {0xB0, 0x0159, 0x2211, 0}, {0xB1, 0x015B, 0x220F, 0},
    {0xB2, 0x0161, 0x2210, 0}, {0xB3, 0x015F, 0x222B, 0}, {0xB4, 0x0165, 0x222C, 0}, {0xB5, 0x0163, 0x222D, 0},
    {0xB6, 0x0171, 0x222E, 0}, {0xB8, 0x00FF, 0x2211, 0}, {0xB9, 0x017A, 0x220F, 0}, {0xBA, 0x017E, 0x2210, 0},
    {0xBB, 0x017C, 0x222B, 0}, {0xBC, 0x0133, 0x222C, 0}, {0xBD, 0x00A1, 0x222D, 0}, {0xBE, 0x00BF, 0x222E, 0},
    {0xC0, 0x00C0, 0x2A01, 0}, {0xC2, 0x00C2, 0x2A02, 0}, {0xC4, 0x00C4, 0x2A00, 0}, {0xE0, 0x00E0, 0x2A01, 0},
    {0xE2, 0x00E2, 0x2A02, 0}, {0xE4, 0x00E4, 0x2A00, 0}
};

// The mathabx symbol of `code` in the font of mathabx bits `abx` (kMathFontAbx), with its cork
// character; null when the code means nothing known.
const AbxCode* AbxSymbol(uint8_t abx, uint8_t code) {
    const AbxCode* begin = kAbxA;
    const AbxCode* end = kAbxA + sizeof(kAbxA) / sizeof(kAbxA[0]);
    if (abx == kMathFontAbxB) begin = kAbxB, end = kAbxB + sizeof(kAbxB) / sizeof(kAbxB[0]);
    if (abx == kMathFontAbxX) begin = kAbxX, end = kAbxX + sizeof(kAbxX) / sizeof(kAbxX[0]);
    const AbxCode* at = std::lower_bound(begin, end, code, [](const AbxCode& e, uint8_t c) { return e.code < c; });
    return at != end && at->code == code ? at : nullptr;
}

// The ink of a glyph that hangs from its origin: the large glyphs of TeX's extension fonts and
// radical signs of its symbol font, `h` em deep (by cmex10's size family when known, else by the
// glyph's width) under their top at the origin. False for other glyphs.
bool HangingInk(MathFont font, uint32_t cp, uint8_t family, float size, float width, float v, float& bottom, float& top,
                uint8_t& delimSize) {
    delimSize = 0;
    const bool extension = font == MathFont::Extension;
    if (!extension && !(font == MathFont::Symbol && cp == 0x221A)) return false;
    if (AccentOf(cp).size() > 0 || cp == 0x2C6 || cp == 0x2DC) return false;  // wide accents sit above
    const float w = size > 0 ? width / size : 0;
    float h = 1.0f;
    if (extension && BarPieceFamily(cp) != 0) {
        h = 0.6f;  // a bar piece, whatever size family its code says
    } else if (family >= MathTables::kFamilySize1 && family <= MathTables::kFamilySize4) {
        delimSize = static_cast<uint8_t>(family - MathTables::kFamilySize1 + 1);
        static constexpr float kHeights[4] = {1.2f, 1.8f, 2.4f, 3.0f};
        h = kHeights[delimSize - 1];
        if (IsBigOperator(cp)) h = IsIntegral(cp) ? (delimSize == 1 ? 1.1f : 2.2f) : (delimSize == 1 ? 1.0f : 1.4f);
    } else if (IsBigOperator(cp)) {
        h = IsIntegral(cp) ? (w > 0.5f ? 2.2f : 1.1f) : (w > 1.25f ? 1.4f : 1.0f);
    } else if (PieceFamily(cp) != 0 && cp != 0x221A) {
        h = 0.9f;
    } else if (extension) {
        // Sized delimiters by their width (cmex10's \big, \Big, \bigg, \Bigg): parentheses (and
        // what reads about as wide) are 0.46, 0.6, 0.74 and 0.79 em wide, brackets 0.42, 0.47, 0.53
        // and 0.58.
        const bool bracket = cp == '[' || cp == ']';
        h = bracket ? (w >= 0.555f ? 3.0f : w >= 0.5f ? 2.4f : w >= 0.445f ? 1.8f : 1.2f)
                    : (w >= 0.77f ? 3.0f : w >= 0.7f ? 2.4f : w >= 0.55f ? 1.8f : 1.2f);
    }
    top = v + 0.04f * size;
    bottom = top - h * size;
    return true;
}

// Characters that stand for others in math: compatibility forms (∆ U+2206, µ U+00B5, Ω U+2126)
// and math fonts' symbols that text fonts read differently (◦ and MnSymbol's ○ are ∘, \ is ∖, ǫ
// is ϵ, and the hooks pdfTeX's glyph names map to U+0592 and U+0593 are \lhook and \rhook, read as
// the arrows they make); with `named`, a math italic font's Greek through the Adobe Glyph List (φ
// is TeX's \phi ϕ), and so is the φ of a Symbol font (kMathFontNamed of a text font: Adobe
// Symbol draws its "phi" as TeX's \phi ϕ, its "phi1" as \varphi φ).
uint32_t MathCharacter(uint32_t cp, MathFont font, bool named) {
    switch (cp) {
    case 0x2206: return 0x394;
    case 0xB5: return 0x3BC;
    case 0x2126: return 0x3A9;
    case 0xE020: return 0x338;  // KaTeX's private-use \not of cmsy10
    default: break;
    }
    if (font != MathFont::None) {
        if (cp == 0x25E6 || (cp == 0x25CB && font == MathFont::Symbol)) return 0x2218;
        if (cp == '\\') return 0x2216;
        if (cp == 0x1EB) return 0x3F5;
        if (cp == 0x592) return 0x21AA;
        if (cp == 0x593) return 0x21A9;
    }
    if (named && (font == MathFont::Italic || font == MathFont::None)) {
        if (cp == 0x3C6) return 0x3D5;
        if (cp == 0x3D5) return 0x3C6;
        if (cp == 0x3B5 && font == MathFont::Italic) return 0x3F5;
    }
    return cp;
}

// ---------------------------------------------------------------------------------------------
// Atoms: formula glyphs read into symbols.

enum class Kind : uint8_t {
    Ord,       // letters, digits, symbols
    Relation,  // =, ≤, →
    Binary,    // +, −, ×
    Punct,     // , ;
    BigOp,     // ∑, ∫
    Open,
    Close,
    Bar,       // | or ‖: opening or closing by place
    Accent,
    Radical,
    Piece,     // a delimiter piece
    Prime,
    Brace,     // a horizontal brace over or under a run (⏞, ⏟)
};

struct Atom {
    float u0 = 0, u1 = 0, v = 0, size = 0;
    float bottom = 0, top = 0;  // estimated ink
    uint32_t cp = 0;            // the symbol (0: `latex` holds several characters)
    std::string latex;          // the symbol in LaTeX, with its alphabet
    std::string word;           // letters of an upright letter (for function names)
    Kind kind = Kind::Ord;
    uint8_t delimSize = 0;      // 1-4: \big .. \Bigg (from cmex10's code), 0 unknown
    uint8_t family = 0;         // PieceFamily
    uint8_t font = 0;           // MathFont
    bool upright = false;       // an upright letter of a text font
    bool letter = false;
    bool lineStart = false;
};

// A placed part of a formula: an atom or a built structure.
struct Item {
    float u0 = 0, u1 = 0, v = 0, size = 0, bottom = 0, top = 0;
    std::string latex;
    Kind kind = Kind::Ord;
    int32_t atom = -1;     // its atom, or -1 for a structure
    bool structure = false;
    bool lined = false;    // an over- or underline: on its content's baseline, ordinary ink for the row
    bool tall = false;     // a delimiter or operator that spans more than a line
    std::string accent;    // an accent command over it
};

// Whether JoinMathSymbols may join a and b: a negation slash or a slash on either side, or a bar,
// an arrow, an equals sign, \mapstochar or a hook first (keep in step with JoinMathSymbols).
bool MayJoin(uint32_t a, uint32_t b) {
    return a == 0x338 || b == 0x338 || a == '/' || b == '/' || a == '-' || a == 0x2212 || a == 0x2190 || a == '=' ||
           a == 0x21D0 || a == 0x21A6 || a == 0x21AA;
}

// Whether `cp` is one of the symbols every pair JoinMathSymbols joins, and Row's \mapsto and
// \longmapsto, holds: a negation slash, a slash, or the arrow →, ←, ⇒ or ⇐ (keep in step with
// JoinMathSymbols). A row without one joins nothing.
bool JoinPart(uint32_t cp) {
    return cp == 0x338 || cp == '/' || cp == 0x2192 || cp == 0x2190 || cp == 0x21D2 || cp == 0x21D0;
}

void AppendToken(std::string& out, std::string_view token) {
    if (token.empty()) return;
    // A command name ending in a letter runs into a following letter: a space between (only a
    // token starting with a letter can run into one). Before a digit the space is the sources'
    // habit (\leq 1, READoc's ground truth), not a need.
    const unsigned char first = static_cast<unsigned char>(token[0]);
    if (!out.empty() && (IsAsciiLetter(first) || (first >= '0' && first <= '9'))) {
        size_t i = out.size();
        while (i > 0 && IsAsciiLetter(static_cast<unsigned char>(out[i - 1]))) --i;
        if (i > 0 && i < out.size() && out[i - 1] == '\\') out.push_back(' ');
    }
    out.append(token);
}

// A row's sort order: its items' position and their index.
struct SortKey {
    float u0, v;
    uint32_t index;
};

// Rows: clusters of the baselines of the set's ordinary-size items.
struct RowBand {
    float v = 0, bottom = 0, top = 0;
    float weight = 0;
};

// Working storage of Expr, Layout and Row per formula depth (a nested call of each is always one
// level deeper): kept across calls, so a formula allocates only what outgrows them.
struct DepthScratch {
    std::vector<uint8_t> used;     // Expr's
    std::vector<Item> items;       // Expr's
    std::vector<RowBand> rows;     // Layout's
    std::vector<uint8_t> marks;    // Row's
    std::vector<uint32_t> scripted;
    std::vector<std::string> texts;
    std::vector<Item> sup, sub;
    std::string supText, subText;
};

// The builder's storage, kept by each thread from formula to formula (every use clears it first).
struct BuilderScratch {
    std::vector<Atom> atoms;
    std::vector<uint8_t> ruleUsed;
    std::vector<uint32_t> all, byU, rules, part;  // Run's
    std::vector<const Item*> full;               // FindRows'
    std::vector<SortKey> sortKeys;
    std::vector<Item> sortItems;
    std::vector<float> baseV, baseW;
    std::vector<SortKey> stack;  // Connected's: a fraction part's ink, nearest the bar first
    DepthScratch depths[kMaxFormulaDepth + 1];
};

class Builder {
public:
    explicit Builder(const MathInput& in) : in_(in) {}
    MathStatus Run(bool display, std::string& out, std::string& tag);
    // ReadMathSymbols; `resolved`: the thread's atoms already hold this input's (BuildLatex).
    bool Symbols(bool display, bool resolved, std::vector<MathSymbol>& symbols, std::vector<uint32_t>& glyphs,
                 std::string& tag);
    // Whether the rebuild's first failure was Row's attachment (an accent with no base under it, a
    // second accent on one base): the only Unsure the arborescence is tried on.
    bool UnsureAttaching() const { return attaching_; }

private:
    bool Resolve();
    void SplitTag(std::vector<uint32_t>& all, std::string& tag) const;
    bool ResolveAtom(const MathGlyph& g, Atom& a);
    bool Expr(const std::vector<uint32_t>& atoms, const std::vector<uint32_t>& rules, int depth, std::string& out);
    bool Layout(std::vector<Item>& items, int depth, std::string& out);
    // `em`: EmOf(items).
    bool Row(std::vector<Item>& items, int depth, std::string& out, float em);
    bool Matrix(std::vector<Item>& items, const Item& open, const Item* close, int depth, std::string& out);
    void ItemOf(uint32_t atom, Item& item) const;
    void Connected(const std::vector<uint32_t>& atoms, std::vector<uint32_t>& part, std::vector<uint32_t>& partRules,
                   float edge, bool up, float em);
    bool Spend(uint64_t n) {
        if (budget_ < n) {
            status_ = MathStatus::TooLarge;
            return false;
        }
        budget_ -= n;
        return true;
    }
    bool Fail(MathStatus s) {
        if (status_ == MathStatus::Ok) status_ = s;
        return false;
    }
    bool FailAttaching() {
        if (status_ == MathStatus::Ok) attaching_ = true;
        return Fail(MathStatus::Unsure);
    }

    const MathInput& in_;
    BuilderScratch& scratch_ = PerThread<BuilderScratch>();
    std::vector<Atom>& atoms_ = scratch_.atoms;
    std::vector<uint8_t>& ruleUsed_ = scratch_.ruleUsed;
    uint64_t budget_ = uint64_t(1) << 24;
    MathStatus status_ = MathStatus::Ok;
    bool attaching_ = false;
    // The formula's text size: its largest glyph outside the extension fonts (Resolve). TeX sets
    // the spaces around binary operators and after punctuation only at that size, not in scripts.
    float baseSize_ = 0;
    bool display_ = false;  // Run's: the formula is displayed
    // Row's scratch, used before it recurses.
    std::vector<SortKey>& sortKeys_ = scratch_.sortKeys;
    std::vector<Item>& sortItems_ = scratch_.sortItems;
    std::vector<float>& baseV_ = scratch_.baseV;
    std::vector<float>& baseW_ = scratch_.baseW;
};

bool Builder::ResolveAtom(const MathGlyph& g, Atom& a) {
    // The thread's atom from an earlier formula, made a new one.
    a.bottom = a.top = 0, a.cp = 0;
    a.latex.clear(), a.word.clear();
    a.kind = Kind::Ord;
    a.delimSize = a.family = 0;
    a.upright = a.letter = false;
    a.u0 = g.u0, a.u1 = g.u1, a.v = g.v, a.size = g.size, a.font = g.font;
    a.lineStart = (g.flags & kMathLineStart) != 0;
    if (!Finite4(g.u0, g.u1, g.v, g.size) || g.size <= 0 || g.u1 < g.u0)
        return false;
    if (g.flags & kMathUnmapped) return false;
    if (size_t(g.text) + g.length > in_.text.size()) return false;
    const std::string_view text(in_.text.data() + g.text, g.length);
    const MathFont font = static_cast<MathFont>(g.font);
    uint32_t cps[8];
    size_t count = 0;
    for (size_t at = 0; at < text.size();) {
        uint32_t cp = 0;
        size_t length = 0;
        if (!Utf8::Decode(text, at, cp, length)) break;
        at += length;
        if (cp == Utf8::kReplacement || (cp < 0x20 && cp != '\t') || count == 8) return false;
        if (cp == ' ' || cp == 0xA0 || cp == '\t') continue;
        cps[count++] = cp;
    }
    if (count == 0) return false;
    uint8_t family = 0;
    // A TeX math font's glyph the font gave no Unicode: its code read as WinAnsi; back to the code
    // and through the font's encoding to the symbol.
    if ((g.flags & kMathGuessed) && count == 1) {
        uint32_t symbol = 0;
        if (TexSymbol(font, cps[0], symbol, family)) {
            cps[0] = symbol;
        } else if (font != MathFont::None && font != MathFont::Fraktur && font != MathFont::Script &&
                   font != MathFont::Calligraphic) {
            return false;  // a guess in a math font of no known encoding, or a code meaning nothing
        }
    }
    for (size_t i = 0; i < count; ++i) cps[i] = MathCharacter(cps[i], font, (g.flags & kMathNamed) != 0);
    const float em = g.size;
    a.bottom = g.v - 0.25f * em;
    a.top = g.v + 0.72f * em;
    if (count > 1) {
        // Several characters in one glyph: a ligature, ActualText, a combining accent.
        if (count == 2 && IsCombining(cps[1]) && !AccentOf(cps[1]).empty()) {
            Atom base;
            const std::string_view accent = AccentOf(cps[1]);
            a.cp = cps[0];
            std::string inner;
            uint32_t letter = cps[0];
            Alphabet alpha = kAlphaNone;
            if (MathAlphanumeric(cps[0], letter, alpha)) {}
            std::string_view cmd = IsAsciiLetter(letter) || (letter >= '0' && letter <= '9') ? std::string_view() : CommandOf(letter);
            if (!cmd.empty()) inner.append(cmd);
            else if (letter < 0x80) inner.push_back(static_cast<char>(letter));
            else Utf8::Append(inner, letter);
            a.latex.append(accent);
            a.latex.push_back('{');
            a.latex.append(inner);
            a.latex.push_back('}');
            return true;
        }
        bool letters = true;
        for (size_t i = 0; i < count; ++i) letters = letters && IsAsciiLetter(cps[i]);
        if (letters) {
            for (size_t i = 0; i < count; ++i) a.word.push_back(static_cast<char>(cps[i]));
            a.letter = true;
            a.upright = !(g.flags & kMathItalic) && (font == MathFont::None || font == MathFont::Unicode);
            a.latex = a.word;
            return true;
        }
        for (size_t i = 0; i < count; ++i) {
            std::string_view cmd = CommandOf(cps[i]);
            if (!cmd.empty()) {
                AppendToken(a.latex, cmd);
            } else if (cps[i] < 0x80) {
                a.latex.push_back(static_cast<char>(cps[i]));
            } else {
                Utf8::Append(a.latex, cps[i]);
            }
        }
        return true;
    }
    uint32_t cp = cps[0];
    a.cp = cp;
    // Large glyphs hanging from their origin: their ink as PrepareMathGlyphs placed it (the glyph's
    // baseline moved), else measured from the origin.
    {
        float bottom = 0, top = 0;
        uint8_t delimSize = 0;
        // HangingInk's first test, made here so that other glyphs skip the call.
        if ((font == MathFont::Extension || (font == MathFont::Symbol && cp == 0x221A)) &&
            HangingInk(font, cp, family, em, g.u1 - g.u0, g.v, bottom, top, delimSize)) {
            if (g.top > g.bottom) bottom = g.bottom, top = g.top;
            a.bottom = bottom, a.top = top, a.delimSize = delimSize;
        }
    }
    // KaTeX's tables give the radical's extension and top private-use code points: only a cmex10
    // code means them.
    if ((cp == 0xE000 || cp == 0xE001) && family < MathTables::kFamilySize1) return false;
    a.family = static_cast<uint8_t>(font == MathFont::Extension && BarPieceFamily(cp) != 0 ? BarPieceFamily(cp) : PieceFamily(cp));
    if (a.family != 0) {
        a.kind = a.family == 7 ? Kind::Radical : Kind::Piece;
        if (a.family == 7) a.latex = "\\surd";
        return true;
    }
    if (cp == 0x221A) {
        a.kind = Kind::Radical;
        a.latex = "\\surd";
        return true;
    }
    // Every accent past ^ and ~ is U+00A8 or above.
    const std::string_view accent = cp >= 0xA8 ? AccentOf(cp) : std::string_view();
    if (!accent.empty()) {
        a.kind = Kind::Accent;
        a.latex.assign(accent);
        return true;
    }
    if (cp == 0x2032 || cp == 0x2033 || cp == 0x2034 || ((cp == 0x2019 || cp == '\'') && font != MathFont::None)) {
        a.kind = Kind::Prime;
        a.latex.assign(cp == 0x2033 ? "\\prime\\prime" : cp == 0x2034 ? "\\prime\\prime\\prime" : "\\prime");
        return true;
    }
    // TeX's \Re and \Im are cmsy10 symbols (ℜ, ℑ); a Fraktur font's R and I are \mathfrak letters.
    if ((cp == 0x211C || cp == 0x2111) && font == MathFont::Symbol) {
        a.latex.assign(cp == 0x211C ? "\\Re" : "\\Im");
        return true;
    }
    uint32_t letter = cp;
    Alphabet alpha = kAlphaNone;
    const bool alnum = MathAlphanumeric(cp, letter, alpha);
    if (!alnum) {
        // Font alphabets: MSBM capitals are blackboard bold, CMSY capitals calligraphic.
        if (IsAsciiLetter(cp)) {
            if (family == MathTables::kFamilyBlackboard || (font == MathFont::Blackboard && cp >= 'A' && cp <= 'Z'))
                alpha = kAlphaBb;
            else if (family == MathTables::kFamilyCaligraphic || (font == MathFont::Symbol && cp >= 'A' && cp <= 'Z') ||
                     font == MathFont::Calligraphic)
                alpha = kAlphaCal;
            else if (font == MathFont::Fraktur)
                alpha = kAlphaFrak;
            else if (font == MathFont::Script)
                alpha = kAlphaScr;
            else if (g.flags & kMathBold)
                alpha = (g.flags & kMathItalic) || font == MathFont::Italic ? kAlphaBoldItalic : kAlphaBold;
        } else if ((cp >= '0' && cp <= '9') && (g.flags & kMathBold)) {
            alpha = kAlphaBold;
        } else if (IsGreek(cp) && (g.flags & kMathBold)) {
            alpha = kAlphaBoldItalic;
        }
    }
    if (const uint32_t latin = LatinLookalike(letter)) letter = latin;
    std::string symbol;
    if (IsAsciiLetter(letter) || (letter >= '0' && letter <= '9')) {
        symbol.push_back(static_cast<char>(letter));
        if (IsAsciiLetter(letter)) {
            a.letter = true;
            a.upright = alpha == kAlphaNone && !alnum && !(g.flags & kMathItalic) &&
                        (font == MathFont::None || font == MathFont::Unicode);
            if (a.upright) a.word = symbol;
        }
    } else if (letter < 0x80) {
        switch (letter) {
        case '{': symbol = "\\{"; break;
        case '}': symbol = "\\}"; break;
        case '#': symbol = "\\#"; break;
        case '%': symbol = "\\%"; break;
        case '&': symbol = "\\&"; break;
        case '$': symbol = "\\$"; break;
        case '_': symbol = "\\_"; break;
        case '\\': symbol = "\\backslash"; break;
        case '~': symbol = "\\sim"; break;
        case '^': symbol = "\\hat{}"; break;
        case '"': symbol = "''"; break;
        default: symbol.push_back(static_cast<char>(letter)); break;
        }
    } else {
        const std::string_view cmd = CommandOf(letter);
        if (!cmd.empty()) {
            symbol.assign(cmd);
        } else if ((letter >= 0xE000 && letter <= 0xF8FF) || letter >= 0xF0000) {
            return false;  // private use: no symbol known
        } else {
            Utf8::Append(symbol, letter);
        }
    }
    if (alpha != kAlphaNone && !symbol.empty()) {
        a.latex.assign(kAlphabetCommands[alpha]);
        a.latex.push_back('{');
        a.latex.append(symbol);
        a.latex.push_back('}');
    } else {
        a.latex = std::move(symbol);
    }
    // Roles.
    if (IsBigOperator(letter)) {
        a.kind = Kind::BigOp;
    } else if (const int side = DelimiterSide(letter)) {
        a.kind = side == 1 ? Kind::Open : side == 2 ? Kind::Close : Kind::Bar;
    } else if (IsRelation(letter)) {
        a.kind = Kind::Relation;
    } else if (letter == '+' || letter == '-' || letter == 0x2212 || letter == 0xB1 || letter == 0x2213 ||
               letter == 0xD7 || letter == 0x22C5 || letter == 0x2217 || letter == 0x2218 || letter == 0xB7 ||
               letter == 0x2295 || letter == 0x2297 || letter == 0x222A || letter == 0x2229) {
        a.kind = Kind::Binary;
    } else if (letter == ',' || letter == ';') {
        a.kind = Kind::Punct;
    } else if (letter == 0x23DE || letter == 0x23DF) {
        a.kind = Kind::Brace;
    }
    return true;
}

bool Builder::Resolve() {
    // Kept from formula to formula: ResolveAtom makes each atom anew.
    atoms_.resize(in_.glyphs.size());
    for (size_t i = 0; i < in_.glyphs.size(); ++i) {
        if (!ResolveAtom(in_.glyphs[i], atoms_[i])) return Fail(MathStatus::Unreadable);
        const Atom& a = atoms_[i];
        if (in_.glyphs[i].font != static_cast<uint8_t>(MathFont::Extension) && (a.letter || (a.cp >= '0' && a.cp <= '9') || IsGreek(a.cp)))
            baseSize_ = Fmax(baseSize_, a.size);
    }
    for (const MathRule& r : in_.rules)
        if (!Finite4(r.u0, r.u1, r.v0, r.v1) || r.u1 < r.u0 || r.v1 < r.v0)
            return Fail(MathStatus::Unreadable);
    return true;
}

void Builder::ItemOf(uint32_t index, Item& item) const {
    const Atom& a = atoms_[index];
    item.u0 = a.u0, item.u1 = a.u1, item.v = a.v, item.size = a.size, item.bottom = a.bottom, item.top = a.top;
    item.latex = a.latex;
    item.kind = a.kind;
    item.atom = static_cast<int32_t>(index);
    item.tall = a.delimSize >= 2 || (a.font == static_cast<uint8_t>(MathFont::Extension) && a.top - a.bottom > 1.5f * a.size);
}

// The size of a set's ordinary glyphs: its largest outside large operators and delimiters.
float EmOf(const std::vector<Item>& items) {
    float em = 0, any = 0;
    for (const Item& it : items) {
        any = Fmax(any, it.size);
        if ((it.structure && !it.lined) || it.tall || it.kind == Kind::BigOp || it.kind == Kind::Piece || it.kind == Kind::Radical) continue;
        em = Fmax(em, it.size);
    }
    return em > 0 ? em : any;
}

// Whether `cp` is a lowercase letter without an ascender (u, x, α, γ: its ink ends at the
// x-height), plain or as a mathematical alphanumeric.
bool XHeightLetter(uint32_t cp) {
    uint32_t letter = cp;
    Alphabet alpha = kAlphaNone;
    MathAlphanumeric(cp, letter, alpha);
    switch (letter) {
    case 'a': case 'c': case 'e': case 'g': case 'j': case 'm': case 'n': case 'o': case 'p': case 'q': case 'r':
    case 's': case 'u': case 'v': case 'w': case 'x': case 'y': case 'z':
    case 0x3B1: case 0x3B3: case 0x3B5: case 0x3B7: case 0x3B9: case 0x3BA: case 0x3BC: case 0x3BD: case 0x3BF:
    case 0x3C0: case 0x3C1: case 0x3C2: case 0x3C3: case 0x3C4: case 0x3C5: case 0x3C7: case 0x3C9: case 0x3D6:
    case 0x3F5:
        return true;
    default:
        return false;
    }
}

// Keeps the glyphs of a fraction's part (`part`: indices into `atoms`) that one stack of ink joins
// to the bar's edge `edge`, going up (a numerator) or down: by their near edge, each starts within
// 0.45 em of the ink reached so far, or within 0.7 em of the bar. The bars of fractions nested in
// the part (`partRules`) carry the stack across them.
void Builder::Connected(const std::vector<uint32_t>& atoms, std::vector<uint32_t>& part, std::vector<uint32_t>& partRules,
                        float edge, bool up, float em) {
    if (part.empty()) return;
    std::vector<SortKey>& stack = scratch_.stack;
    stack.clear();
    // SortKey here: u0 the near edge's distance from the bar, v the far edge's.
    for (size_t k = 0; k < part.size(); ++k) {
        const Atom& a = atoms_[atoms[part[k]]];
        stack.push_back(up ? SortKey{a.bottom - edge, a.top - edge, 0} : SortKey{edge - a.top, edge - a.bottom, 0});
    }
    for (uint32_t s : partRules) {
        const MathRule& o = in_.rules[s];
        stack.push_back(up ? SortKey{o.v0 - edge, o.v1 - edge, 1} : SortKey{edge - o.v1, edge - o.v0, 1});
    }
    std::sort(stack.begin(), stack.end(),
              [](const SortKey& a, const SortKey& b) { return a.u0 != b.u0 ? a.u0 < b.u0 : a.v < b.v; });
    float reach = 0, cutoff = INFINITY;
    for (const SortKey& s : stack) {
        if (s.u0 > Fmax(reach + 0.45f * em, 0.7f * em)) {
            cutoff = s.u0;
            break;
        }
        reach = Fmax(reach, s.v);
    }
    if (cutoff == INFINITY) return;
    size_t kept = 0;
    for (const uint32_t k : part) {
        const Atom& a = atoms_[atoms[k]];
        if ((up ? a.bottom - edge : edge - a.top) < cutoff) part[kept++] = k;
    }
    part.resize(kept);
    kept = 0;
    for (const uint32_t s : partRules) {
        const MathRule& o = in_.rules[s];
        if ((up ? o.v0 - edge : edge - o.v1) < cutoff) partRules[kept++] = s;
    }
    partRules.resize(kept);
}

bool Builder::Expr(const std::vector<uint32_t>& atoms, const std::vector<uint32_t>& rules, int depth, std::string& out) {
    if (depth > kMaxFormulaDepth) return Fail(MathStatus::TooLarge);
    if (atoms.empty()) return true;
    if (!Spend(atoms.size() * (rules.size() + 4))) return false;
    float em = 0;
    for (uint32_t a : atoms)
        if (atoms_[a].font != static_cast<uint8_t>(MathFont::Extension)) em = Fmax(em, atoms_[a].size);
    if (em <= 0)
        for (uint32_t a : atoms) em = Fmax(em, atoms_[a].size);
    DepthScratch& own = scratch_.depths[depth];
    std::vector<uint8_t>& used = own.used;
    used.assign(atoms.size(), 0);
    std::vector<Item>& items = own.items;
    items.clear();
    items.reserve(atoms.size() + rules.size());  // a fraction per rule at most, else an item per atom

    // Fraction bars (longest first: an outer bar before the bars of its numerator), over- and
    // underlines.
    std::vector<uint32_t> order = rules;
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        const float wa = in_.rules[a].u1 - in_.rules[a].u0, wb = in_.rules[b].u1 - in_.rules[b].u0;
        return wa != wb ? wa > wb : a < b;
    });
    std::vector<uint32_t> num, den, numRules, denRules, low, walls;
    // A rule that starts where a radical sign ends is its vinculum, no fraction bar or overline.
    const auto vinculum = [&](const MathRule& rule) {
        for (uint32_t a : atoms) {
            const Atom& sign = atoms_[a];
            if (sign.kind != Kind::Radical) continue;
            if (std::fabs(rule.u0 - sign.u1) <= 0.4f * em && rule.v0 >= sign.bottom - 0.1f * em &&
                rule.v0 <= sign.top + 0.4f * sign.size)
                return true;
        }
        return false;
    };
    for (uint32_t r : order) {
        if (ruleUsed_[r] || vinculum(in_.rules[r])) continue;
        const MathRule& rule = in_.rules[r];
        const float mid = (rule.v0 + rule.v1) / 2;
        if (rule.v1 - rule.v0 > 0.3f * em || rule.u1 - rule.u0 < 0.25f * em) continue;
        num.clear(), den.clear(), numRules.clear(), denRules.clear(), low.clear(), walls.clear();
        // The stack's reach above and below, widened by the bars of nested fractions in it. TeX sets
        // a fraction between null delimiters (\nulldelimiterspace, 1.2 pt a side), so the bar of a
        // fraction nested in a part is shorter than the bar over it; a bar about as long is another
        // fraction set above or below this one (rows of cases or of a matrix): a wall, when it has
        // parts of its own on its far side, whose glyphs nearer to it than to this bar are its own.
        float above = 1.6f * em, below = 1.6f * em;
        const float slack = 0.08f * em;
        const float width = rule.u1 - rule.u0;
        for (uint32_t s : rules) {
            if (s == r || ruleUsed_[s]) continue;
            const MathRule& o = in_.rules[s];
            const float omid = (o.v0 + o.v1) / 2;
            if (o.u0 >= rule.u0 - slack && o.u1 <= rule.u1 + slack && width - (o.u1 - o.u0) >= 0.08f * em) {
                if (omid > mid && omid - mid < above) above = Fmax(above, omid - mid + 1.6f * em), numRules.push_back(s);
                if (omid < mid && mid - omid < below) below = Fmax(below, mid - omid + 1.6f * em), denRules.push_back(s);
                continue;
            }
            if (o.u0 >= rule.u1 || o.u1 <= rule.u0 || std::fabs(omid - mid) >= 1.6f * em || std::fabs(omid - mid) < 0.3f * em) continue;
            bool far = false;
            for (size_t i = 0; i < atoms.size() && !far; ++i) {
                const Atom& a = atoms_[atoms[i]];
                const float cx = (a.u0 + a.u1) / 2;
                const float cy = (a.bottom + a.top) / 2;
                far = cx >= o.u0 - slack && cx <= o.u1 + slack && (omid > mid ? cy > omid : cy < omid) &&
                      std::fabs(cy - omid) <= 1.6f * em;
            }
            if (far) walls.push_back(s);
        }
        for (size_t i = 0; i < atoms.size(); ++i) {
            if (used[i]) continue;
            const Atom& a = atoms_[atoms[i]];
            const float cx = (a.u0 + a.u1) / 2;
            if (cx < rule.u0 - slack || cx > rule.u1 + slack) continue;
            const float cy = (a.bottom + a.top) / 2;
            bool walled = false;
            for (uint32_t s : walls) {
                const MathRule& o = in_.rules[s];
                const float omid = (o.v0 + o.v1) / 2;
                walled = walled || (cx >= o.u0 - slack && cx <= o.u1 + slack && std::fabs(cy - omid) < std::fabs(cy - mid) &&
                                    (omid > mid) == (cy > mid));
            }
            if (walled) continue;
            if (a.v > mid && a.v - mid <= above)
                num.push_back(static_cast<uint32_t>(i));
            else if (a.v + 0.6f * a.size < mid && mid - a.v <= below)
                den.push_back(static_cast<uint32_t>(i));
            else if (a.v + 0.4f * a.size <= mid && a.v < mid)
                low.push_back(static_cast<uint32_t>(i));
        }
        // Each part is one stack of ink from the bar outwards (through the bars nested in it): a
        // glyph past a gap of more than 0.45 em (0.7 em next to the bar) belongs to something else,
        // such as the row of a case above or below a fraction set in a row of its own.
        Connected(atoms, num, numRules, rule.v1, true, em);
        Connected(atoms, den, denRules, rule.v0, false, em);
        // TeX sets an overline 3 rule widths over its content: over x-height letters (\overline{u})
        // that is closer than a fraction's bar to its denominator, so they join the content of a
        // bar with nothing over it.
        if (num.empty() && !low.empty()) {
            bool letters = true;
            for (uint32_t i : low) letters = letters && XHeightLetter(atoms_[atoms[i]].cp);
            if (letters) den.insert(den.end(), low.begin(), low.end());
        }
        if (num.empty() && den.empty()) continue;
        Item item;
        item.structure = true;
        item.u0 = rule.u0, item.u1 = rule.u1;
        item.top = mid, item.bottom = mid;
        std::vector<uint32_t> part;
        std::string numText, denText;
        float partSize = 0;  // a fraction is as large as its parts (small in an exponent)
        for (const std::vector<uint32_t>* side : {&num, &den}) {
            part.clear();
            for (uint32_t i : *side) {
                part.push_back(atoms[i]);
                item.top = Fmax(item.top, atoms_[atoms[i]].top);
                item.bottom = Fmin(item.bottom, atoms_[atoms[i]].bottom);
                partSize = Fmax(partSize, atoms_[atoms[i]].size);
            }
            std::vector<uint32_t>& sideRules = side == &num ? numRules : denRules;
            if (!Expr(part, sideRules, depth + 1, side == &num ? numText : denText)) return false;
        }
        item.size = partSize > 0 ? partSize : em;
        item.v = mid - 0.25f * item.size;
        if (num.empty() || den.empty()) {
            // A bar over or under text alone: an over- or underline when it hugs it.
            const std::vector<uint32_t>& side = num.empty() ? den : num;
            float nearest = INFINITY;
            for (uint32_t i : side) {
                const Atom& a = atoms_[atoms[i]];
                nearest = Fmin(nearest, num.empty() ? mid - a.top : a.bottom - mid);
            }
            if (nearest > 0.5f * em) continue;
            item.latex = num.empty() ? "\\overline{" + denText + "}" : "\\underline{" + numText + "}";
            item.v = atoms_[atoms[side[0]]].v;
            item.lined = true;
        } else {
            // A fraction of a display whose parts are set at script size (0.6 to 0.8 of the text
            // size: a text-style fraction, as \tfrac sets one) is \tfrac; Matrix makes its cells'
            // \frac again (an array's cells are in text style).
            const bool text = display_ && partSize >= 0.6f * baseSize_ && partSize <= 0.8f * baseSize_;
            item.latex = (text ? "\\tfrac{" : "\\frac{") + numText + "}{" + denText + "}";
        }
        ruleUsed_[r] = 1;
        for (uint32_t s : numRules) ruleUsed_[s] = 1;
        for (uint32_t s : denRules) ruleUsed_[s] = 1;
        for (uint32_t i : num) used[i] = 1;
        for (uint32_t i : den) used[i] = 1;
        items.push_back(std::move(item));
    }

    // Radicals: the sign, the rule over the radicand that starts at its right, an index set small
    // above its left.
    std::vector<uint32_t> radicand, index, sideRules;
    for (size_t i = 0; i < atoms.size(); ++i) {
        if (used[i] || atoms_[atoms[i]].kind != Kind::Radical) continue;
        const Atom& sign = atoms_[atoms[i]];
        // Pieces of one built-up sign stand above each other: the lowest is the sign. Its vinculum
        // is the highest rule starting where it ends (a fraction's bar under it may start there too).
        int32_t best = -1;
        float bestTop = -INFINITY;
        for (uint32_t r : rules) {
            if (ruleUsed_[r]) continue;
            const MathRule& rule = in_.rules[r];
            const float gap = std::fabs(rule.u0 - sign.u1);
            if (gap > 0.4f * em || rule.v0 < sign.bottom - 0.1f * em || rule.v0 > sign.top + 0.4f * sign.size) continue;
            if (rule.v0 > bestTop) bestTop = rule.v0, best = static_cast<int32_t>(r);
        }
        if (best < 0) {
            used[i] = 1;
            ItemOf(atoms[i], items.emplace_back());
            continue;
        }
        const MathRule& rule = in_.rules[static_cast<uint32_t>(best)];
        radicand.clear(), index.clear(), sideRules.clear();
        used[i] = 1;
        float bottom = sign.bottom;
        for (size_t k = 0; k < atoms.size(); ++k) {
            if (used[k]) continue;
            const Atom& a = atoms_[atoms[k]];
            const float cx = (a.u0 + a.u1) / 2;
            if (a.kind == Kind::Radical && cx >= sign.u0 && cx <= sign.u1 && std::fabs(a.u0 - sign.u0) < 0.5f * em) {
                used[k] = 1;  // another piece of the same sign
                bottom = Fmin(bottom, a.bottom);
                continue;
            }
            if (cx > rule.u0 && cx <= rule.u1 + 0.05f * em && a.v < rule.v1 && a.v >= Fmin(bottom, rule.v0 - 3 * em) - 0.2f * em)
                radicand.push_back(static_cast<uint32_t>(k));
            else if (cx < sign.u0 + 0.7f * (sign.u1 - sign.u0) && cx >= sign.u0 - 0.8f * em && a.size < 0.9f * em &&
                     a.v > sign.bottom + 0.3f * em && a.v < rule.v1 + 0.2f * em)
                index.push_back(static_cast<uint32_t>(k));
        }
        for (uint32_t r : rules) {
            if (ruleUsed_[r] || r == static_cast<uint32_t>(best)) continue;
            const MathRule& o = in_.rules[r];
            if (o.u0 >= rule.u0 - 0.05f * em && o.u1 <= rule.u1 + 0.05f * em && o.v1 < rule.v0) sideRules.push_back(r);
        }
        ruleUsed_[static_cast<uint32_t>(best)] = 1;
        Item item;
        item.structure = true;
        item.u0 = Fmin(sign.u0, rule.u0), item.u1 = Fmax(sign.u1, rule.u1);
        // A radical is as large as its sign and radicand: one set small (in a limit, an exponent)
        // is a script. A sign of an extension font keeps its font's size in larger text (cmex10 in
        // 12 pt text): the radicand tells.
        float size = sign.size;
        for (uint32_t k : radicand) size = Fmax(size, atoms_[atoms[k]].size);
        item.size = Fmin(em, size), item.top = rule.v1, item.bottom = bottom;
        std::vector<uint32_t> part;
        std::string text, indexText;
        for (uint32_t k : radicand) part.push_back(atoms[k]), used[k] = 1;
        float lowest = INFINITY;
        for (uint32_t k : radicand) lowest = Fmin(lowest, atoms_[atoms[k]].v);
        item.v = lowest < INFINITY ? lowest : sign.v;
        if (!Expr(part, sideRules, depth + 1, text)) return false;
        part.clear();
        for (uint32_t k : index) part.push_back(atoms[k]), used[k] = 1;
        if (!Expr(part, {}, depth + 1, indexText)) return false;
        item.latex = indexText.empty() ? "\\sqrt{" + text + "}" : "\\sqrt[" + indexText + "]{" + text + "}";
        items.push_back(std::move(item));
    }

    // Delimiter pieces stacked into one tall delimiter.
    for (size_t i = 0; i < atoms.size(); ++i) {
        if (used[i] || atoms_[atoms[i]].kind != Kind::Piece) continue;
        const Atom& first = atoms_[atoms[i]];
        int family = first.family;
        Item& item = items.emplace_back();
        ItemOf(atoms[i], item);
        used[i] = 1;
        for (size_t k = i + 1; k < atoms.size(); ++k) {
            const Atom& a = atoms_[atoms[k]];
            if (used[k] || a.kind != Kind::Piece) continue;
            if (std::fabs((a.u0 + a.u1) - (first.u0 + first.u1)) > 0.6f * em) continue;
            if (family == 9) family = a.family;
            if (a.family != family && a.family != 9) continue;
            used[k] = 1;
            item.top = Fmax(item.top, a.top), item.bottom = Fmin(item.bottom, a.bottom);
            item.u0 = Fmin(item.u0, a.u0), item.u1 = Fmax(item.u1, a.u1);
        }
        static constexpr std::string_view kStacks[] = {"", "(", ")", "[", "]", "\\{", "\\}", "", "|", "\\{", "\\|"};
        item.latex.assign(kStacks[family > 10 ? 0 : family]);
        item.kind = family == 1 || family == 3 || family == 5 || family == 9 ? Kind::Open
                    : family == 8 || family == 10                          ? Kind::Bar
                                                                           : Kind::Close;
        item.tall = true;
        item.v = item.bottom + 0.3f * em;
    }

    for (size_t i = 0; i < atoms.size(); ++i) {
        if (used[i]) continue;
        ItemOf(atoms[i], items.emplace_back());
    }
    return Layout(items, depth, out);
}

void FindRows(const std::vector<Item>& items, float em, std::vector<RowBand>& rows) {
    rows.clear();
    std::vector<const Item*>& full = PerThread<BuilderScratch>().full;
    full.clear();
    for (const Item& it : items) {
        if (it.tall || it.kind == Kind::BigOp || it.kind == Kind::Accent || it.kind == Kind::Piece || it.kind == Kind::Radical ||
            it.kind == Kind::Brace)
            continue;
        if (it.size < 0.85f * em) continue;
        full.push_back(&it);
    }
    // On equal centres the lowest ink first: a row started by a taller neighbour's higher bottom
    // would leave the others out.
    std::sort(full.begin(), full.end(), [](const Item* a, const Item* b) {
        if (a->v != b->v) return a->v > b->v;
        return a->bottom != b->bottom ? a->bottom < b->bottom : a < b;
    });
    for (const Item* it : full) {
        if (!rows.empty() && rows.back().v - it->v <= 0.35f * em && it->top >= rows.back().bottom) {
            RowBand& r = rows.back();
            r.bottom = Fmin(r.bottom, it->bottom), r.top = Fmax(r.top, it->top);
            r.weight += it->u1 - it->u0;
            continue;
        }
        RowBand r;
        r.v = it->v, r.bottom = it->bottom, r.top = it->top, r.weight = it->u1 - it->u0;
        rows.push_back(r);
    }
    // Rows whose ink overlaps are one row (a fraction beside a symbol).
    size_t kept = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (kept > 0 && rows[i].top > rows[kept - 1].bottom + 0.1f * em) {
            RowBand& r = rows[kept - 1];
            if (rows[i].weight > r.weight) r.v = rows[i].v;
            r.bottom = Fmin(r.bottom, rows[i].bottom), r.top = Fmax(r.top, rows[i].top), r.weight += rows[i].weight;
            continue;
        }
        rows[kept++] = rows[i];
    }
    rows.resize(kept);
}

bool Builder::Layout(std::vector<Item>& items, int depth, std::string& out) {
    if (depth > kMaxFormulaDepth) return Fail(MathStatus::TooLarge);
    if (items.empty()) return true;
    if (!Spend(items.size() * items.size() + 8)) return false;
    float em = EmOf(items);
    // Matrices and cases: a tall delimiter with two rows or more between it and its partner. Each
    // found becomes one item and the search runs again at this depth: matrices side by side are
    // not nested, so they do not count towards kMaxFormulaDepth.
    bool tall = false;
    for (const Item& it : items) tall = tall || (it.tall && (it.kind == Kind::Open || it.kind == Kind::Bar));
    while (tall) {
        tall = false;
        std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.u0 < b.u0; });
        std::vector<RowBand> bodyRows;
        std::vector<Item> body, rest;
        for (size_t i = 0; i < items.size(); ++i) {
            const Item& open = items[i];
            if (!open.tall || (open.kind != Kind::Open && open.kind != Kind::Bar)) continue;
            // Its partner: the nearest tall closing delimiter to its right of about its height.
            size_t close = items.size();
            for (size_t k = i + 1; k < items.size(); ++k) {
                const Item& c = items[k];
                if (!c.tall || (c.kind != Kind::Close && c.kind != Kind::Bar)) continue;
                if (std::fabs(c.top - open.top) > 0.8f * em || std::fabs(c.bottom - open.bottom) > 0.8f * em) continue;
                close = k;
                break;
            }
            const bool cases = close == items.size() && open.latex == "\\{";
            if (close == items.size() && !cases) continue;
            const float right = close < items.size() ? items[close].u0 : INFINITY;
            const auto inside = [&](const Item& it) {
                const float cy = (it.v + it.top) / 2;
                return it.u0 >= open.u1 - 0.1f * em && it.u1 <= right + 0.1f * em && cy <= open.top + 0.5f * em &&
                       cy >= open.bottom - 0.5f * em;
            };
            body.clear();
            for (size_t k = 0; k < items.size(); ++k)
                if (k != i && k != close && inside(items[k])) body.push_back(items[k]);
            FindRows(body, EmOf(body), bodyRows);
            if (bodyRows.size() < 2) continue;
            Item m;
            m.structure = true;
            m.u0 = open.u0, m.u1 = close < items.size() ? items[close].u1 : open.u1;
            m.top = open.top, m.bottom = open.bottom, m.size = em, m.v = open.bottom + (open.top - open.bottom) / 2 - 0.25f * em;
            for (const Item& b : body) m.u1 = Fmax(m.u1, b.u1);
            std::string text;
            if (!Matrix(body, open, close < items.size() ? &items[close] : nullptr, depth + 1, text)) return false;
            m.latex = std::move(text);
            rest.clear();
            for (size_t k = 0; k < items.size(); ++k)
                if (k != i && k != close && !inside(items[k])) rest.push_back(std::move(items[k]));
            rest.push_back(std::move(m));
            items = std::move(rest);
            if (!Spend(items.size() * items.size() + 8)) return false;
            em = EmOf(items);
            tall = true;
            break;
        }
    }
    std::vector<RowBand>& rows = scratch_.depths[depth].rows;
    FindRows(items, em, rows);
    if (rows.size() >= 2) {
        // Rows one under the other: aligned equations.
        std::vector<std::vector<Item>> parts(rows.size());
        for (Item& it : items) {
            size_t best = 0;
            float bestDistance = INFINITY;
            const float cy = (it.bottom + it.top) / 2;
            for (size_t r = 0; r < rows.size(); ++r) {
                const float d = cy > rows[r].top ? cy - rows[r].top : cy < rows[r].bottom ? rows[r].bottom - cy : 0;
                if (d < bestDistance) bestDistance = d, best = r;
            }
            parts[best].push_back(std::move(it));
        }
        // Alignment: each row's first relation, when they line up (or a row starts with it).
        std::vector<float> rel(rows.size(), NAN);
        std::vector<float> start(rows.size(), INFINITY);
        for (size_t r = 0; r < parts.size(); ++r) {
            float first = INFINITY;
            for (const Item& it : parts[r]) {
                start[r] = Fmin(start[r], it.u0);
                if (it.kind == Kind::Relation && it.u0 < first) first = it.u0;
            }
            if (first < INFINITY) rel[r] = first;
        }
        bool align = true;
        float axis = NAN;
        for (size_t r = 0; r < parts.size() && align; ++r) {
            if (rel[r] != rel[r]) {
                align = false;
                break;
            }
            if (axis != axis) axis = rel[r];
            align = std::fabs(rel[r] - axis) <= 0.6f * em;
        }
        out.append("\\begin{aligned}");
        for (size_t r = 0; r < parts.size(); ++r) {
            if (r > 0) out.append("\\\\");
            std::vector<Item> left, right;
            for (Item& it : parts[r]) {
                if (align && it.u0 >= rel[r] - 0.01f) right.push_back(std::move(it));
                else left.push_back(std::move(it));
            }
            std::string text;
            if (!Row(left, depth + 1, text, EmOf(left))) return false;
            out.append(text);
            if (align) {
                out.push_back('&');
                text.clear();
                if (!Row(right, depth + 1, text, EmOf(right))) return false;
                out.append(text);
            }
        }
        out.append("\\end{aligned}");
        return true;
    }
    return Row(items, depth, out, em);
}

bool Builder::Matrix(std::vector<Item>& body, const Item& open, const Item* close, int depth, std::string& out) {
    if (depth > kMaxFormulaDepth) return Fail(MathStatus::TooLarge);
    const float em = EmOf(body);
    std::vector<RowBand> rows;
    FindRows(body, em, rows);
    if (rows.empty()) return Fail(MathStatus::Unsure);
    // Columns: the body's items projected on the baseline, merged where they overlap or nearly.
    std::vector<std::pair<float, float>> spans;
    for (const Item& it : body) spans.emplace_back(it.u0, it.u1);
    std::sort(spans.begin(), spans.end());
    std::vector<std::pair<float, float>> columns;
    for (const auto& s : spans) {
        if (!columns.empty() && s.first <= columns.back().second + 0.6f * em)
            columns.back().second = Fmax(columns.back().second, s.second);
        else
            columns.push_back(s);
    }
    if (columns.size() > 64 || rows.size() > 64) return Fail(MathStatus::TooLarge);
    std::vector<std::vector<std::vector<Item>>> cells(rows.size(), std::vector<std::vector<Item>>(columns.size()));
    for (Item& it : body) {
        size_t best = 0;
        float bestDistance = INFINITY;
        const float cy = (it.bottom + it.top) / 2;
        for (size_t r = 0; r < rows.size(); ++r) {
            const float d = cy > rows[r].top ? cy - rows[r].top : cy < rows[r].bottom ? rows[r].bottom - cy : 0;
            if (d < bestDistance) bestDistance = d, best = r;
        }
        size_t col = 0;
        for (size_t c = 0; c < columns.size(); ++c)
            if (it.u0 >= columns[c].first - 0.01f) col = c;
        cells[best][col].push_back(std::move(it));
    }
    std::string_view env = "matrix";
    const std::string& o = open.latex;
    const std::string c = close ? close->latex : std::string();
    if (!close) env = "cases";
    else if (o == "(" && c == ")") env = "pmatrix";
    else if (o == "[" && c == "]") env = "bmatrix";
    else if (o == "\\{" && c == "\\}") env = "Bmatrix";
    else if (o == "|" && c == "|") env = "vmatrix";
    else if (o == "\\|" && c == "\\|") env = "Vmatrix";
    else return Fail(MathStatus::Unsure);
    // A binomial coefficient: one column of two rows inside parentheses, close together (their ink
    // 0.6 em apart at most) with no rule between them, their baselines as far apart as TeX sets a
    // display binomial's (numerator and denominator shifts σ8 + σ11 = 0.677 + 0.686 = 1.363 em),
    // 1.3 to 1.45 em; a matrix's rows stand a \baselineskip apart, 1.2 em.
    const float baselines = rows.size() == 2 ? rows[0].v - rows[1].v : 0;
    if (env == "pmatrix" && columns.size() == 1 && rows.size() == 2 && rows[0].bottom - rows[1].top <= 0.6f * em &&
        baselines >= 1.3f * em && baselines <= 1.45f * em) {
        bool rule = false;
        for (const MathRule& r : in_.rules)
            rule = rule || (r.u1 > columns[0].first && r.u0 < columns[0].second && r.v1 > rows[1].top - 0.1f * em &&
                            r.v0 < rows[0].bottom + 0.1f * em);
        if (!rule) {
            std::string top, bottom;
            if (!Layout(cells[0][0], depth + 1, top) || !Layout(cells[1][0], depth + 1, bottom)) return false;
            out.append("\\binom{");
            out.append(top);
            out.append("}{");
            out.append(bottom);
            out.push_back('}');
            return true;
        }
    }
    out.append("\\begin{");
    out.append(env);
    out.push_back('}');
    for (size_t r = 0; r < rows.size(); ++r) {
        if (r > 0) out.append("\\\\");
        for (size_t col = 0; col < columns.size(); ++col) {
            if (col > 0) out.push_back('&');
            std::string text;
            if (!Layout(cells[r][col], depth + 1, text)) return false;
            // A cell is in text style: its fractions are plain \frac.
            for (size_t at = text.find("\\tfrac{"); at != std::string::npos; at = text.find("\\tfrac{", at)) text.erase(at + 1, 1);
            out.append(text);
        }
    }
    out.append("\\end{");
    out.append(env);
    out.push_back('}');
    return true;
}

// Delimiter size commands by height in em.
std::string_view SizePrefix(float height) {
    if (height >= 2.7f) return "\\Bigg";
    if (height >= 2.1f) return "\\bigg";
    if (height >= 1.5f) return "\\Big";
    return "\\big";
}

bool Builder::Row(std::vector<Item>& items, int depth, std::string& out, float em) {
    if (depth > kMaxFormulaDepth) return Fail(MathStatus::TooLarge);
    if (items.empty()) return true;
    if (!Spend(items.size() * items.size() + 8)) return false;
    // Sorted by proxy: the same comparisons on the same order give std::sort's same permutation,
    // without moving the items' strings at each step. Items each before the next by the order
    // (no two equal, nothing NaN between them) are the only permutation std::sort can give: they
    // stay as they are, unsorted.
    const auto before = [](float u0a, float va, float u0b, float vb) { return u0a != u0b ? u0a < u0b : va > vb; };
    // What the searches below for \cong, extensible arrows, dots, joined symbols and backslashes need
    // the row to hold, counted on the way: a ∼ and an =; a bar and an arrowhead (→ after bars, ←
    // before them); three dots; a JoinPart; a backslash. Nothing below gives an item another atom, so
    // a search the row cannot serve finds nothing. So do the passes over accents, horizontal braces
    // and upright letters: no item becomes one.
    bool tilde = false, equals = false, arrowhead = false, join = false, slash = false;
    bool hasAccent = false, hasBrace = false, hasUpright = false;
    bool ordered = true;
    size_t barCount = 0, dotCount = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) ordered = ordered && before(items[i - 1].u0, items[i - 1].v, items[i].u0, items[i].v);
        hasAccent = hasAccent || items[i].kind == Kind::Accent;
        if (items[i].atom < 0) continue;
        hasBrace = hasBrace || items[i].kind == Kind::Brace;
        const Atom& a = atoms_[static_cast<uint32_t>(items[i].atom)];
        const uint32_t cp = a.cp;
        hasUpright = hasUpright || a.upright;
        tilde = tilde || cp == 0x223C;
        equals = equals || cp == '=';
        arrowhead = arrowhead || cp == 0x2192 || cp == 0x2190;
        barCount += cp == '-' || cp == 0x2212;
        dotCount += !DotsOf(cp).empty();
        join = join || JoinPart(cp);
        slash = slash || cp == '\\' || cp == 0x2216;
    }
    if (!ordered) {
        sortKeys_.clear();
        for (size_t i = 0; i < items.size(); ++i) sortKeys_.push_back({items[i].u0, items[i].v, static_cast<uint32_t>(i)});
        std::sort(sortKeys_.begin(), sortKeys_.end(), [&](const SortKey& a, const SortKey& b) {
            if (before(a.u0, a.v, b.u0, b.v)) return true;
            if (before(b.u0, b.v, a.u0, a.v)) return false;
            const bool za = items[a.index].u1 <= items[a.index].u0, zb = items[b.index].u1 <= items[b.index].u0;
            return za != zb ? zb : a.index < b.index;
        });
        // Items already in order (the permutation is the identity) stay where they are.
        bool moved = false;
        for (size_t i = 0; i < sortKeys_.size() && !moved; ++i) moved = sortKeys_[i].index != i;
        if (moved) {
            sortItems_.clear();
            for (const SortKey& k : sortKeys_) sortItems_.push_back(std::move(items[k.index]));
            items.swap(sortItems_);
        }
    }
    // `em`: EmOf(items), which the order leaves as it is.
    // \cong: TeX stacks a ∼ over an = (centred on it, about as wide, raised up to 0.6 em), one
    // relation.
    for (size_t i = 0; tilde && equals && i < items.size(); ++i) {
        if (items[i].atom < 0 || atoms_[static_cast<uint32_t>(items[i].atom)].cp != 0x223C) continue;
        const float width = items[i].u1 - items[i].u0, centre = (items[i].u0 + items[i].u1) / 2;
        for (size_t k = 0; k < items.size(); ++k) {
            Item& e = items[k];
            if (k == i || e.atom < 0 || atoms_[static_cast<uint32_t>(e.atom)].cp != '=') continue;
            const float w = e.u1 - e.u0, dv = items[i].v - e.v;
            if (std::fabs((e.u0 + e.u1) / 2 - centre) > 0.15f * em || w < 0.7f * width || w > 1.4f * width ||
                dv < 0.05f * em || dv > 0.6f * em)
                continue;
            e.latex = "\\cong";
            e.atom = -1;
            e.top = Fmax(e.top, items[i].top);
            items.erase(items.begin() + static_cast<std::ptrdiff_t>(i));
            --i;
            break;
        }
    }
    // The main baseline: the baseline most ordinary-size ink sits on. The ink that counts is listed
    // once (in item order, so each sum adds in the same order); a weight depends only on a.v, so
    // an item on the baseline of the one before it repeats that weight, which never beats it.
    baseV_.clear(), baseW_.clear();
    for (const Item& b : items)
        if ((!b.structure || b.lined) && !b.tall && b.size >= 0.85f * em) baseV_.push_back(b.v), baseW_.push_back(b.u1 - b.u0 + 0.01f);
    float mainV = items[0].v, best = -1;
    bool any = false;
    float lastV = 0;
    for (const Item& a : items) {
        if ((a.structure && !a.lined) || a.tall || a.kind == Kind::BigOp || a.kind == Kind::Accent || a.kind == Kind::Brace ||
            a.size < 0.85f * em)
            continue;
        if (any && a.v == lastV) continue;
        any = true, lastV = a.v;
        float weight = 0;
        for (size_t k = 0; k < baseV_.size(); ++k)
            if (std::fabs(baseV_[k] - a.v) <= 0.1f * em) weight += baseW_[k];
        if (weight > best) best = weight, mainV = a.v;
    }
    if (best < 0) {
        // Only structures and large symbols: their middle.
        for (const Item& a : items)
            if (a.structure || a.tall) {
                mainV = a.v;
                break;
            }
    }
    // Nothing of a row's own size stands raised before its base: a first glyph of ordinary size
    // over the main baseline by more than a script's shift is the base, and its baseline the
    // row's (at scriptscript size a script is as large as its base: r_{0} in a subscript's
    // subscript, whose wider 0 outweighs the r).
    const Item& first = items[0];
    if (best >= 0 && first.atom >= 0 && first.kind != Kind::Accent && first.kind != Kind::Prime && first.kind != Kind::BigOp &&
        !first.tall && first.size >= 0.92f * em && first.v - mainV > 0.3f * em)
        mainV = first.v;
    const size_t n = items.size();
    // 0 base, 1 superscript, 2 subscript, 3 consumed (an accent, a limit).
    // role and wordPart, and the limits and words below, in this depth's storage.
    DepthScratch& own = scratch_.depths[depth];
    std::vector<uint8_t>& marks = own.marks;
    marks.assign(2 * n, 0);
    uint8_t* const role = marks.data();
    for (size_t i = 0; i < n; ++i) {
        const Item& it = items[i];
        const bool small = it.size < 0.92f * em;
        // Structures set small (a fraction in an exponent) are scripts like glyphs.
        if ((it.structure && !small) || it.tall || it.kind == Kind::BigOp || it.kind == Kind::Radical || it.kind == Kind::Piece)
            continue;
        const float d = it.v - mainV;
        if (it.kind == Kind::Prime && small) {
            // A prime right after a subscript and not raised over the baseline as a superscript is
            // (TeX lifts one at least 0.29 em) is the subscript's own: x_{i'}.
            role[i] = i > 0 && role[i - 1] == 2 && d < 0.17f * em && it.u0 - items[i - 1].u1 < 0.3f * em ? 2 : 1;
            continue;
        }
        if (it.kind == Kind::Accent) continue;
        if ((small && d > 0.12f * em) || d > 0.3f * em) role[i] = 1;
        else if ((small && d < -0.08f * em) || d < -0.3f * em) role[i] = 2;
    }
    // A small glyph next to a script, on neither side of the baseline (a subscript's own raised
    // script), goes with it. A structure is no such glyph: a text-style fraction set on the
    // baseline after a script (c_{i}\frac{t^{i}}{i!}) is small too, and the script's sibling.
    for (size_t i = 1; i < n; ++i) {
        if (role[i] != 0 || items[i].size >= 0.92f * em || items[i].kind == Kind::Accent || items[i].tall ||
            items[i].kind == Kind::BigOp || (items[i].structure && !items[i].lined))
            continue;
        if ((role[i - 1] == 1 || role[i - 1] == 2) && items[i].u0 - items[i - 1].u1 < 0.3f * em) role[i] = role[i - 1];
    }
    // Accents over a base glyph (or, for wide ones, over several).
    for (size_t i = 0; hasAccent && i < n; ++i) {
        Item& acc = items[i];
        if (acc.kind != Kind::Accent || role[i] == 3) continue;
        const float cx = (acc.u0 + acc.u1) / 2;
        size_t target = n;
        float overlap = 0;
        for (size_t k = 0; k < n; ++k) {
            if (k == i || role[k] == 3 || items[k].kind == Kind::Accent) continue;
            const Item& b = items[k];
            if (cx < b.u0 - 0.05f * em || cx > b.u1 + 0.05f * em || acc.v < b.v - 0.15f * em) continue;
            const float o = Fmin(acc.u1, b.u1) - Fmax(acc.u0, b.u0);
            if (target == n || o > overlap) target = k, overlap = o;
        }
        if (target == n) return FailAttaching();
        Item& b = items[target];
        // A wide accent over several glyphs.
        std::vector<size_t> under;
        for (size_t k = 0; k < n; ++k) {
            if (k == i || role[k] != role[target] || items[k].kind == Kind::Accent) continue;
            const float bx = (items[k].u0 + items[k].u1) / 2;
            if (bx >= acc.u0 && bx <= acc.u1 && std::fabs(items[k].v - b.v) < 0.2f * em) under.push_back(k);
        }
        role[i] = 3;
        if (under.size() >= 2) {
            std::string inner;
            for (size_t k : under) {
                AppendToken(inner, items[k].latex);
                if (k != under[0]) role[k] = 3;
            }
            const std::string cmd = acc.latex == "\\hat" ? "\\widehat" : acc.latex == "\\tilde" ? "\\widetilde" : acc.latex;
            Item& head = items[under[0]];
            head.latex = std::string(cmd) + "{" + inner + "}";
            head.u1 = Fmax(head.u1, items[under.back()].u1);
            head.atom = -1;
            continue;
        }
        if (!b.accent.empty()) return FailAttaching();
        b.accent = acc.latex;
    }
    // Limits, function words and joined symbols, each per item.
    std::vector<std::string>& texts = own.texts;
    if (texts.size() < 3 * n) texts.resize(3 * n);
    for (size_t k = 0; k < 3 * n; ++k) texts[k].clear();
    std::string* const lower = texts.data();
    std::string* const upper = lower + n;
    std::string* const words = upper + n;
    uint8_t* const wordPart = role + n;
    // Horizontal braces (⏞ U+23DE, ⏟ U+23DF) spanning 80 % of the run they stand over (under), with
    // a smaller label beyond them: \overbrace{run}^{label}, \underbrace{run}_{label}.
    for (size_t i = 0; hasBrace && i < n; ++i) {
        const Item& brace = items[i];
        if (role[i] == 3 || brace.kind != Kind::Brace || brace.atom < 0) continue;
        const uint32_t cp = atoms_[static_cast<uint32_t>(brace.atom)].cp;
        const bool over = cp == 0x23DE;
        // 1: in the run, 2: in the label, 0: neither.
        const auto side = [&](size_t k) {
            const Item& it = items[k];
            if (k == i || role[k] == 3 || Fmin(it.u1, brace.u1) - Fmax(it.u0, brace.u0) <= 0.1f * em) return 0;
            if (over ? it.v < brace.v - 0.2f * em : it.v > brace.v + 0.2f * em) return 1;
            if (over ? it.v > brace.v + 0.2f * em : it.v < brace.v - 0.2f * em) return 2;
            return 0;
        };
        float u0 = INFINITY, u1 = -INFINITY, size = 0, labelSize = 0;
        size_t first = n, labels = 0;
        for (size_t k = 0; k < n; ++k) {
            const int s = side(k);
            if (s == 1) {
                u0 = Fmin(u0, items[k].u0), u1 = Fmax(u1, items[k].u1), size = Fmax(size, items[k].size);
                if (first == n) first = k;
            } else if (s == 2) {
                ++labels;
                labelSize = Fmax(labelSize, items[k].size);
            }
        }
        if (first == n || labels == 0 || labelSize >= 0.9f * size || brace.u1 - brace.u0 < 0.8f * (u1 - u0)) continue;
        std::vector<Item> run, label;
        for (size_t k = 0; k < n; ++k) {
            const int s = side(k);
            if (s == 0) continue;
            if (k == first) {
                run.push_back(items[k]);
                continue;
            }
            (s == 1 ? run : label).push_back(std::move(items[k]));
            role[k] = 3;
        }
        role[i] = 3;
        std::string runText, labelText;
        if (!Layout(run, depth + 1, runText) || !Layout(label, depth + 1, labelText)) return false;
        Item& head = items[first];
        words[first] = (over ? "\\overbrace{" : "\\underbrace{") + runText + (over ? "}^{" : "}_{") + labelText + "}";
        role[first] = 0;
        head.atom = -1;
        head.accent.clear();
        head.kind = Kind::Ord;
        head.tall = false;
        head.u0 = Fmin(u0, brace.u0), head.u1 = Fmax(u1, brace.u1);
    }
    // Extensible arrows: bars set end to end with an arrowhead at one end (amsmath's
    // \xrightarrow draws \relbar's overlapping up to its \rightarrow), with a smaller label
    // centred over it and or under it: \xrightarrow[below]{above}, \xleftarrow. Two bars or more
    // without a label are a long arrow.
    for (size_t i = 0; arrowhead && barCount != 0 && i < n; ++i) {
        if (role[i] != 0 || items[i].atom < 0 || !words[i].empty()) continue;
        const auto cp = [&](size_t k) { return atoms_[static_cast<uint32_t>(items[k].atom)].cp; };
        const auto isBar = [&](size_t k) { return cp(k) == '-' || cp(k) == 0x2212; };
        if (!isBar(i) && cp(i) != 0x2190) continue;
        const bool left = cp(i) == 0x2190;
        size_t last = i, bars = left ? 0 : 1;
        bool head = left;
        for (size_t k = i + 1; k < n; ++k) {
            if (role[k] != 0) continue;  // the label's glyphs come between
            if (items[k].atom < 0 || !words[k].empty() || items[k].u0 > items[last].u1 + 0.05f * em ||
                std::fabs(items[k].v - items[i].v) > 0.1f * em)
                break;
            if (isBar(k)) {
                ++bars, last = k;
            } else if (!left && cp(k) == 0x2192) {
                head = true, last = k;
                break;
            } else {
                break;
            }
        }
        if (!head || bars == 0) continue;
        const Item& arrow = items[i];
        const float u0 = arrow.u0, u1 = items[last].u1;
        // The label: smaller scripts centred within the arrow's span.
        const auto label = [&](size_t k) {
            const Item& it = items[k];
            const float cx = (it.u0 + it.u1) / 2;
            return (role[k] == 1 || role[k] == 2) && cx >= u0 && cx <= u1 && it.size <= 0.9f * arrow.size &&
                   it.u0 >= u0 - 0.2f * em && it.u1 <= u1 + 0.2f * em;
        };
        std::vector<Item> above, below;
        for (size_t k = i + 1; k < n; ++k)
            if (label(k)) (items[k].v > arrow.v ? above : below).push_back(items[k]);
        if (above.empty() && below.empty() && bars < 2) continue;  // one bar: the joins below
        std::string aboveText, belowText;
        if (!Layout(above, depth + 1, aboveText) || !Layout(below, depth + 1, belowText)) return false;
        std::string& w = words[i];
        if (above.empty() && below.empty()) {
            w = left ? "\\longleftarrow" : "\\longrightarrow";
        } else {
            w = left ? "\\xleftarrow" : "\\xrightarrow";
            if (!belowText.empty()) w += "[" + belowText + "]";
            w += "{" + aboveText + "}";
        }
        for (size_t k = i + 1; k < n; ++k)
            if ((k <= last && role[k] == 0) || label(k)) role[k] = 3;
        items[i].u1 = u1;
        items[i].kind = Kind::Relation;
        items[i].atom = -1;
        i = last;
    }
    // Large operators and function names with limits centred above and below them; a relation or
    // an arrow with a smaller run (0.8 of its size at most) centred over or under it (\overset,
    // \underset). Limits are scripts (role 1 or 2), and none becomes one here: the searches visit
    // the row's scripts as they were before, in order, passing over those taken since.
    std::vector<uint32_t>& scripted = own.scripted;
    scripted.clear();
    for (size_t k = 0; k < n; ++k)
        if (role[k] == 1 || role[k] == 2) scripted.push_back(static_cast<uint32_t>(k));
    for (size_t i = 0; !scripted.empty() && i < n; ++i) {
        const Item& op = items[i];
        const bool word = op.atom >= 0 && atoms_[static_cast<uint32_t>(op.atom)].upright;
        const bool relation = op.kind == Kind::Relation && op.atom >= 0;
        if (role[i] != 0 || (op.kind != Kind::BigOp && !word && !relation)) continue;
        std::vector<Item> below, above;
        for (int side = 0; side < 2; ++side) {
            std::vector<Item>& part = side == 0 ? below : above;
            std::vector<size_t> picked;
            for (const uint32_t k : scripted) {
                if (k == i || role[k] == 0 || role[k] == 3) continue;
                const Item& it = items[k];
                const float cx = (it.u0 + it.u1) / 2;
                if (cx < op.u0 - 0.1f * em || cx > op.u1 + 0.1f * em) continue;
                if (relation ? role[k] == (side == 0 ? 2 : 1) && it.size <= 0.8f * op.size
                             : side == 0 ? it.v < Fmin(mainV - 0.45f * em, op.bottom + 0.1f * em)
                                         : it.v > Fmax(mainV + 0.65f * em, op.top - 0.2f * em))
                    picked.push_back(k);
            }
            // Grown along the limit's baseline to the glyphs beside it, short of those of another
            // large operator of the row: under or over it, or, when both are large operators,
            // nearer its middle (\sum_{n=1}^{N}\sum_{m=1}^{N}). A word's limit is as wide as TeX
            // makes the word's box, so the operator after it starts past its end (\max_{s\in[0,1]}\int).
            const float opMiddle = (op.u0 + op.u1) / 2;
            const bool bigOp = op.kind == Kind::BigOp;
            const auto otherOperator = [&](const Item& it) {
                const float cx = (it.u0 + it.u1) / 2;
                for (size_t j = 0; j < n; ++j) {
                    const Item& o = items[j];
                    if (j == i || role[j] != 0 || o.kind != Kind::BigOp) continue;
                    if (cx >= o.u0 - 0.1f * em && cx <= o.u1 + 0.1f * em) return true;
                    if (bigOp && std::fabs(cx - (o.u0 + o.u1) / 2) < std::fabs(cx - opMiddle)) return true;
                }
                return false;
            };
            for (size_t grow = 0; grow < picked.size() && grow < n; ++grow) {
                const Item& seed = items[picked[grow]];
                for (const uint32_t k : scripted) {
                    if (k == i || role[k] == 0 || role[k] == 3) continue;
                    if (relation && (role[k] != (side == 0 ? 2 : 1) || items[k].size > 0.8f * op.size)) continue;
                    if (std::find(picked.begin(), picked.end(), k) != picked.end()) continue;
                    const Item& it = items[k];
                    if (std::fabs(it.v - seed.v) > 0.5f * seed.size + 0.1f * em) continue;
                    if (it.u0 > seed.u1 + 0.35f * em || it.u1 < seed.u0 - 0.35f * em) continue;
                    if (!relation && otherOperator(it)) continue;
                    picked.push_back(k);
                }
            }
            if (picked.empty()) continue;
            // Limits are centred on the operator; scripts beside it are not.
            float u0 = INFINITY, u1 = -INFINITY;
            for (size_t k : picked) u0 = Fmin(u0, items[k].u0), u1 = Fmax(u1, items[k].u1);
            const float centre = (u0 + u1) / 2, opCentre = (op.u0 + op.u1) / 2;
            if (relation) {
                // Centred within 0.3 em, with no rule between the run and the relation.
                if (std::fabs(centre - opCentre) > 0.3f * em) continue;
                float near = side == 0 ? -INFINITY : INFINITY;
                for (size_t k : picked) near = side == 0 ? Fmax(near, items[k].v) : Fmin(near, items[k].v);
                bool rule = false;
                for (const MathRule& r : in_.rules)
                    rule = rule || (r.u1 > op.u0 && r.u0 < op.u1 &&
                                    (side == 0 ? r.v1 > near && r.v0 < op.v : r.v0 < near && r.v1 > op.v + 0.25f * op.size));
                if (rule) continue;
            } else if (std::fabs(centre - opCentre) > 0.25f * Fmax(u1 - u0, op.u1 - op.u0) + 0.2f * em) {
                continue;
            }
            for (size_t k : picked) {
                part.push_back(std::move(items[k]));  // consumed: no later step reads its texts
                role[k] = 3;
            }
        }
        if (!below.empty() && !Layout(below, depth + 1, lower[i])) return false;
        if (!above.empty() && !Layout(above, depth + 1, upper[i])) return false;
        if (word && below.empty() && above.empty()) continue;
    }
    // Upright letter runs: function names and text.
    for (size_t i = 0; hasUpright && i < n; ++i) {
        if (role[i] != 0 || items[i].atom < 0 || !atoms_[static_cast<uint32_t>(items[i].atom)].upright) continue;
        // The run of upright letters from `start` (its letters 0.12 em apart at most): its word, its
        // end and its last letter.
        const auto run = [&](size_t start, std::string& word, size_t& end, size_t& prev) {
            end = start + 1, prev = start;
            word = atoms_[static_cast<uint32_t>(items[start].atom)].word;
            while (true) {
                size_t next = end;
                while (next < n && role[next] == 3) ++next;  // limits already taken
                if (next >= n || role[next] != 0 || items[next].atom < 0 ||
                    !atoms_[static_cast<uint32_t>(items[next].atom)].upright || items[next].u0 - items[prev].u1 >= 0.12f * em ||
                    !items[next].accent.empty() || !items[prev].accent.empty())
                    break;
                word += atoms_[static_cast<uint32_t>(items[next].atom)].word;
                prev = next;
                end = next + 1;
            }
        };
        std::string word;
        size_t end = 0, prev = 0;
        run(i, word, end, prev);
        // Operators of two words set a space apart (arg min, lim inf): one operator, whose limits
        // stand under both.
        if (word == "arg" || word == "lim") {
            size_t next = end;
            while (next < n && role[next] == 3) ++next;
            if (next < n && role[next] == 0 && items[next].atom >= 0 && atoms_[static_cast<uint32_t>(items[next].atom)].upright &&
                items[next].u0 - items[prev].u1 < 0.5f * em) {
                std::string second;
                size_t end2 = 0, prev2 = 0;
                run(next, second, end2, prev2);
                if (word == "arg" ? second == "min" || second == "max" : second == "inf" || second == "sup")
                    word += second, end = end2;
            }
        }
        if (end - i < 2 && word.size() < 2) continue;
        // Limits found on the run's letters belong to the run.
        for (size_t k = i + 1; k < end; ++k) {
            if (lower[i].empty()) lower[i].swap(lower[k]);
            if (upper[i].empty()) upper[i].swap(upper[k]);
            wordPart[k] = 1;
        }
        words[i].clear();
        AppendUprightWord(word, end < n && items[end].u0 - items[end - 1].u1 >= 0.2f * em, words[i]);
        i = end - 1;
    }
    // TeX's \setminus is \backslash as a binary operator: set with a medium space (4/18 em) on
    // either side, where \backslash (an ordinary symbol) touches its neighbours. Scripts get no
    // such space: there the glyph keeps its own reading.
    for (size_t i = 0; slash && i < n; ++i) {
        if (role[i] != 0 || items[i].atom < 0) continue;
        const uint32_t cp = atoms_[static_cast<uint32_t>(items[i].atom)].cp;
        if ((cp != '\\' && cp != 0x2216) || items[i].size < 0.9f * baseSize_) continue;
        float left = -INFINITY, right = INFINITY;
        for (size_t k = 0; k < n; ++k) {
            if (k == i || role[k] == 3) continue;
            if (items[k].u1 <= items[i].u0 + 0.05f * em) left = Fmax(left, items[k].u1);
            if (items[k].u0 >= items[i].u1 - 0.05f * em) right = Fmin(right, items[k].u0);
        }
        const float gapL = items[i].u0 - left, gapR = right - items[i].u1;
        if (gapL < 0.08f * em && gapR < 0.08f * em) items[i].latex = "\\backslash";
        else if (gapL > 0.15f * em && gapR > 0.15f * em) items[i].latex = "\\setminus";
    }
    // Three dots in a row, close together on one baseline: \ldots or \cdots.
    for (size_t i = 0; dotCount >= 3 && i + 2 < n; ++i) {
        if (role[i] != 0 || wordPart[i] || items[i].atom < 0) continue;
        const uint32_t cp = atoms_[static_cast<uint32_t>(items[i].atom)].cp;
        const std::string_view dots = DotsOf(cp);
        if (dots.empty()) continue;
        size_t at = i, count = 1;
        float widest = 0;
        for (size_t k = i + 1; k < n && count < 3; ++k) {
            if (role[k] == 3) continue;
            const Item& d = items[k];
            if (role[k] != 0 || d.atom < 0 || atoms_[static_cast<uint32_t>(d.atom)].cp != cp ||
                d.u0 - items[at].u1 > 0.4f * em || std::fabs(d.v - items[i].v) > 0.1f * em)
                break;
            widest = Fmax(widest, d.u0 - items[at].u1);
            at = k;
            ++count;
        }
        if (count < 3) continue;
        // \ldots sets a thin space (1/6 em) after each period; periods typed one after the other
        // ("...") touch. In scripts TeX sets no thin space: there the dots stay \ldots.
        words[i] = cp == '.' && widest < 0.06f * em && items[i].size >= 0.9f * baseSize_ ? std::string_view("...") : dots;
        for (size_t k = i + 1; k <= at; ++k)
            if (role[k] == 0) wordPart[k] = 1;
        items[i].u1 = items[at].u1;
        i = at;
    }
    // A negation slash over the relation after it (≠, ∉), and long arrows set from a bar and an
    // arrow (\longrightarrow is \relbar\joinrel\rightarrow). \mapstochar (read as ↦, set with no
    // width at the start of an arrow, drawn before or after it) makes \mapsto, and with the bar of
    // a long arrow \longmapsto.
    const auto cpOf = [&](size_t k) { return atoms_[static_cast<uint32_t>(items[k].atom)].cp; };
    for (size_t i = 0; join && i + 1 < n; ++i) {
        if (role[i] != 0 || wordPart[i] || items[i].atom < 0 || !words[i].empty()) continue;
        size_t k = i + 1;
        while (k < n && role[k] == 3) ++k;
        if (k >= n || role[k] != 0 || wordPart[k] || items[k].atom < 0 || !words[k].empty()) continue;
        const uint32_t a = cpOf(i), b = cpOf(k);
        const bool charFirst = a == 0x21A6 && items[i].u1 - items[i].u0 < 0.2f * em && items[k].u0 - items[i].u1 < 0.15f * em;
        const bool charSecond =
            b == 0x21A6 && items[k].u1 - items[k].u0 < 0.2f * em && std::fabs(items[k].u0 - items[i].u0) < 0.2f * em;
        if (charFirst || charSecond) {
            const size_t stem = charFirst ? k : i;
            const uint32_t c = charFirst ? b : a;
            size_t end = k;
            if (c == '-' || c == 0x2212) {
                // The bar of a long arrow: its arrow next.
                size_t m = k + 1;
                while (m < n && role[m] == 3) ++m;
                if (m < n && role[m] == 0 && !wordPart[m] && items[m].atom >= 0 && words[m].empty() && cpOf(m) == 0x2192 &&
                    items[m].u0 - items[stem].u1 < 0.15f * em)
                    end = m;
            }
            if (c == 0x2192 || end != k) {
                words[i] = end != k ? "\\longmapsto" : "\\mapsto";
                for (size_t m = i + 1; m <= end; ++m)
                    if (role[m] == 0) wordPart[m] = 1;
                items[i].u1 = Fmax(items[i].u1, items[end].u1);
                i = end;
                continue;
            }
        }
        if (!MayJoin(a, b)) continue;
        std::string joined;
        if (!JoinMathSymbols(a, b, items[i].latex, items[k].latex, items[k].u0 - items[i].u1, em, joined)) continue;
        words[i] = std::move(joined);
        wordPart[k] = 1;
        // \not's slash has no width: the pair ends where the wider of the two does.
        items[i].u1 = Fmax(items[i].u1, items[k].u1);
        i = k;
    }
    // Emission: each base with the scripts after it (up to the next base); scripts before the
    // first base are prescripts.
    std::vector<Item>& sup = own.sup;
    std::vector<Item>& sub = own.sub;
    std::string& supText = own.supText;
    std::string& subText = own.subText;
    float lastU1 = -INFINITY;
    size_t i = 0;
    const auto scripts = [&](size_t from, size_t to) -> bool {
        sup.clear(), sub.clear(), supText.clear(), subText.clear();
        for (size_t k = from; k < to; ++k) {
            // The scripts' texts are read only here: moved.
            if (role[k] == 1) sup.push_back(std::move(items[k]));
            else if (role[k] == 2) sub.push_back(std::move(items[k]));
        }
        if (!sup.empty()) {
            // Primes alone are \prime each (x^{\prime\prime}, as LaTeX reads x'').
            bool primes = true;
            for (const Item& s : sup) primes = primes && s.kind == Kind::Prime;
            if (primes) {
                for (const Item& s : sup) supText += s.latex;
            } else if (!Layout(sup, depth + 1, supText)) {
                return false;
            }
        }
        if (!sub.empty() && !Layout(sub, depth + 1, subText)) return false;
        return true;
    };
    const auto writeScripts = [&]() {
        if (!subText.empty()) {
            out.append("_{");
            out.append(subText);
            out.push_back('}');
        }
        if (!supText.empty()) {
            out.append("^{");
            out.append(supText);
            out.push_back('}');
        }
    };
    // Prescripts.
    while (i < n && role[i] != 0) ++i;
    if (i > 0) {
        if (!scripts(0, i)) return false;
        if (!sup.empty() || !sub.empty()) {
            out.append("{}");
            writeScripts();
        }
    }
    while (i < n) {
        if (role[i] != 0 || wordPart[i]) {
            ++i;
            continue;
        }
        Item& b = items[i];
        size_t next = i + 1;
        while (next < n && (role[next] != 0 || wordPart[next])) ++next;
        // Space: a wide gap in a displayed row.
        if (lastU1 > -INFINITY) {
            const float gap = b.u0 - lastU1;
            if (gap >= 1.8f * em) AppendToken(out, "\\qquad");
            else if (gap >= 0.8f * em) AppendToken(out, "\\quad");
        }
        std::string_view token = !words[i].empty() ? std::string_view(words[i]) : std::string_view(b.latex);
        std::string built;
        if (b.kind == Kind::Prime) {
            // A prime of the row's own size is still a superscript.
            built.assign(out.empty() || out.back() == '{' ? "{}^{" : "^{");
            built += b.latex;
            built.push_back('}');
            token = built;
        }
        if (words[i].empty() && b.tall && (b.kind == Kind::Open || b.kind == Kind::Close || b.kind == Kind::Bar)) {
            built.assign(SizePrefix((b.top - b.bottom) / em));
            built += b.kind == Kind::Open ? "l" : b.kind == Kind::Close ? "r" : "";
            if (b.latex.empty() || IsAsciiLetter(static_cast<unsigned char>(b.latex[0]))) built.push_back(' ');
            built += b.latex;
            token = built;
        }
        if (!b.accent.empty()) {
            std::string accented = b.accent + "{";
            accented.append(token);
            accented.push_back('}');
            built = std::move(accented);
            token = built;
        }
        if (b.kind == Kind::Relation && (!lower[i].empty() || !upper[i].empty())) {
            // \underset{below}{\overset{above}{R}}: the relation keeps its spacing.
            std::string stacked;
            if (!lower[i].empty()) stacked += "\\underset{" + lower[i] + "}{";
            if (!upper[i].empty()) stacked += "\\overset{" + upper[i] + "}{";
            stacked.append(token);
            if (!upper[i].empty()) stacked.push_back('}');
            if (!lower[i].empty()) stacked.push_back('}');
            built = std::move(stacked);
            token = built;
            lower[i].clear(), upper[i].clear();
        }
        AppendToken(out, token);
        lastU1 = b.u1;
        for (size_t k = i + 1; k < next; ++k)
            if (role[k] != 3) lastU1 = Fmax(lastU1, items[k].u1);
        if (!lower[i].empty() || !upper[i].empty()) {
            if (b.kind == Kind::BigOp && IsIntegral(b.atom >= 0 ? atoms_[static_cast<uint32_t>(b.atom)].cp : 0))
                out.append("\\limits");
            if (!lower[i].empty()) {
                out.append("_{");
                out.append(lower[i]);
                out.push_back('}');
            }
            if (!upper[i].empty()) {
                out.append("^{");
                out.append(upper[i]);
                out.push_back('}');
            }
        }
        if (!scripts(i + 1, next)) return false;
        if (!sup.empty() || !sub.empty()) {
            if ((!lower[i].empty() && !subText.empty()) || (!upper[i].empty() && !supText.empty())) out.append("{}");
            writeScripts();
        }
        i = next;
    }
    return true;
}

MathStatus Builder::Run(bool display, std::string& out, std::string& tag) {
    if (in_.glyphs.empty()) return MathStatus::Empty;
    display_ = display;
    if (in_.glyphs.size() > kMaxFormulaGlyphs || in_.rules.size() > kMaxFormulaRules) return MathStatus::TooLarge;
    if (!Resolve()) return status_;
    ruleUsed_.assign(in_.rules.size(), 0);
    std::vector<uint32_t>& all = scratch_.all;
    all.resize(atoms_.size());
    for (uint32_t i = 0; i < atoms_.size(); ++i) all[i] = i;
    std::string tagText;
    if (display) SplitTag(all, tagText);
    std::vector<uint32_t>& rules = scratch_.rules;
    rules.resize(in_.rules.size());
    for (uint32_t r = 0; r < in_.rules.size(); ++r) rules[r] = r;
    std::string text;
    // An inline formula broken over lines: line by line.
    std::vector<uint32_t>& part = scratch_.part;
    bool ok = true;
    for (size_t at = 0; at < all.size() && ok;) {
        size_t end = at + 1;
        while (end < all.size() && !atoms_[all[end]].lineStart) ++end;
        part.assign(all.begin() + static_cast<std::ptrdiff_t>(at), all.begin() + static_cast<std::ptrdiff_t>(end));
        if (at > 0) text.push_back(' ');
        ok = Expr(part, rules, 0, text);
        at = end;
    }
    if (!ok) return status_ == MathStatus::Ok ? MathStatus::Unsure : status_;
    if (text.empty()) return MathStatus::Unsure;
    out.append(text);
    tag = std::move(tagText);
    return MathStatus::Ok;
}

// An equation number: "(", digits, letters and dots, ")" set apart at the right end, out of
// `all` (its text to `tag`).
void Builder::SplitTag(std::vector<uint32_t>& all, std::string& tag) const {
    std::vector<uint32_t>& byU = scratch_.byU;
    byU.assign(all.begin(), all.end());
    std::sort(byU.begin(), byU.end(),
              [&](uint32_t a, uint32_t b) { return atoms_[a].u0 != atoms_[b].u0 ? atoms_[a].u0 < atoms_[b].u0 : a < b; });
    const size_t m = byU.size();
    if (m < 4 || atoms_[byU[m - 1]].cp != ')') return;
    size_t k = m - 1;
    while (k > 0 && m - k < 10 && atoms_[byU[k - 1]].cp != '(') --k;
    if (k == 0 || atoms_[byU[k - 1]].cp != '(' || k + 1 >= m) return;
    const size_t openAt = k - 1;
    const Atom& open = atoms_[byU[openAt]];
    bool plain = true;
    for (size_t j = openAt + 1; j + 1 < m && plain; ++j) {
        const uint32_t cp = atoms_[byU[j]].cp;
        plain = (cp >= '0' && cp <= '9') || IsAsciiLetter(cp) || cp == '.' || cp == '-' || cp == 0x2032 || cp == '*';
        plain = plain && std::fabs(atoms_[byU[j]].v - open.v) < 0.2f * open.size;
    }
    float before = -INFINITY;
    for (size_t j = 0; j < openAt; ++j) before = Fmax(before, atoms_[byU[j]].u1);
    for (const MathRule& r : in_.rules) before = Fmax(before, r.u1);
    if (!plain || openAt == 0 || open.u0 - before < 1.5f * open.size) return;
    for (size_t j = openAt + 1; j + 1 < m; ++j) tag += atoms_[byU[j]].latex;
    all.clear();
    for (size_t j = 0; j < openAt; ++j) all.push_back(byU[j]);
    std::sort(all.begin(), all.end());
}

bool Builder::Symbols(bool display, bool resolved, std::vector<MathSymbol>& symbols, std::vector<uint32_t>& glyphs,
                      std::string& tag) {
    if (!resolved && !Resolve()) return false;
    glyphs.resize(atoms_.size());
    for (uint32_t i = 0; i < atoms_.size(); ++i) glyphs[i] = i;
    if (display) SplitTag(glyphs, tag);
    float em = 0;
    for (const Atom& a : atoms_)
        if (a.font != static_cast<uint8_t>(MathFont::Extension)) em = Fmax(em, a.size);
    symbols.resize(atoms_.size());
    for (size_t i = 0; i < atoms_.size(); ++i) {
        const Atom& a = atoms_[i];
        MathSymbol& s = symbols[i];
        s.latex = a.latex;
        s.word = a.word;
        s.bottom = a.bottom, s.top = a.top, s.cp = a.cp;
        s.role = 0;
        if (a.upright) s.role |= kSymbolUpright;
        if (a.kind == Kind::Radical) s.role |= kSymbolRadical;
        if (a.kind == Kind::Prime) s.role |= kSymbolPrime;
        if (a.kind == Kind::Accent) s.role |= kSymbolAccent;
        if (a.kind == Kind::Piece || a.kind == Kind::Brace) s.role |= kSymbolStructure;
        if (a.kind == Kind::BigOp) s.role |= kSymbolBigOp;
        // A tall delimiter at a fixed size (\bigl( … \Bigr)), as Row writes it.
        Item item;
        ItemOf(static_cast<uint32_t>(i), item);
        if (item.tall && (a.kind == Kind::Open || a.kind == Kind::Close || a.kind == Kind::Bar) && em > 0) {
            s.latex.assign(SizePrefix((a.top - a.bottom) / em));
            s.latex += a.kind == Kind::Open ? "l" : a.kind == Kind::Close ? "r" : "";
            if (a.latex.empty() || IsAsciiLetter(static_cast<unsigned char>(a.latex[0]))) s.latex.push_back(' ');
            s.latex += a.latex;
        }
    }
    return true;
}

} // namespace

bool ReadMathSymbols(const MathInput& in, bool display, std::vector<MathSymbol>& symbols, std::vector<uint32_t>& glyphs,
                     std::string& tag, bool resolved) {
    tag.clear();
    Builder builder(in);
    return builder.Symbols(display, resolved, symbols, glyphs, tag);
}

void AppendLatexToken(std::string& out, std::string_view token) { AppendToken(out, token); }

std::string_view DotsOf(uint32_t cp) {
    if (cp == '.') return "\\ldots";
    if (cp == 0x22C5 || cp == 0xB7 || cp == 0x2219) return "\\cdots";
    return {};
}

bool JoinMathSymbols(uint32_t a, uint32_t b, std::string_view latexA, std::string_view latexB, float gap, float em,
                     std::string& joined) {
    // TeX sets \not (a negation slash) before the relation it strikes: \not\in, \not\equiv; \neq
    // too is \not=. \notin is a slash ("/") over the ∈, drawn before or after it.
    if (a == 0x338 && gap < 0.3f * em) {
        joined = b == '=' ? "\\neq" : "\\not" + std::string(latexB);
    } else if (b == 0x338 && gap < 0) {
        joined = a == '=' ? "\\neq" : "\\not" + std::string(latexA);
    } else if ((a == '/' || b == '/') && gap < -0.3f * em && IsRelation(a == '/' ? b : a)) {
        const uint32_t relation = a == '/' ? b : a;
        joined = relation == '=' ? "\\neq" : relation == 0x2208 ? "\\notin" : "\\not" + std::string(a == '/' ? latexB : latexA);
    } else if (gap < 0.15f * em) {
        const bool bar = a == '-' || a == 0x2212;
        if (bar && b == 0x2192) joined = "\\longrightarrow";
        else if (a == 0x2190 && (b == '-' || b == 0x2212)) joined = "\\longleftarrow";
        else if (a == '=' && b == 0x21D2) joined = "\\Longrightarrow";
        else if (a == 0x21D0 && b == '=') joined = "\\Longleftarrow";
        else if (a == 0x2190 && b == 0x2192) joined = "\\longleftrightarrow";
        else if (a == 0x21D0 && b == 0x21D2) joined = "\\Longleftrightarrow";
        // \mapsto is \mapstochar (read as ↦) over the start of \rightarrow; hooks join their arrow.
        else if (a == 0x21A6 && b == 0x2192) joined = "\\mapsto";
        else if (a == 0x21AA && b == 0x2192) joined = "\\hookrightarrow";
        else if (a == 0x2190 && b == 0x21A9) joined = "\\hookleftarrow";
    }
    return !joined.empty();
}

void AppendUprightWord(const std::string& word, bool spaceAfter, std::string& out) {
    if (IsFunctionName(word)) {
        out.push_back('\\');
        out.append(word);
    } else if (word == "argmax" || word == "argmin") {
        out.append("\\operatorname*{");
        out.append(word);
        out.push_back('}');
    } else if (IsOperatorName(word)) {
        out.append("\\operatorname{");
        out.append(word);
        out.push_back('}');
    } else if (word.size() <= 3 && !IsConnective(word)) {
        out.append("\\mathrm{");
        out.append(word);
        out.push_back('}');
    } else {
        // Text, with the space after it kept when the formula goes on after a gap.
        out.append("\\text{");
        out.append(word);
        if (spaceAfter) out.push_back(' ');
        out.push_back('}');
    }
}

MathFont MathFontOf(std::string_view name) {
    if (name.size() > 128) return MathFont::None;
    // The name lowercased once: the prefixes and parts below are lowercase.
    char buffer[128];
    for (size_t i = 0; i < name.size(); ++i) buffer[i] = Lower(name[i]);
    const std::string_view lower(buffer, name.size());
    // TeX's own fonts and their clones, by the prefixes their families share.
    struct Prefix {
        std::string_view prefix;
        MathFont font;
    };
    static constexpr Prefix kPrefixes[] = {
        {"cmmi", MathFont::Italic},         {"cmbsy", MathFont::Symbol},       {"cmsy", MathFont::Symbol},
        {"cmex", MathFont::Extension},      {"msbm", MathFont::Blackboard},    {"msam", MathFont::AmsSymbol},
        {"eufm", MathFont::Fraktur},        {"eufb", MathFont::Fraktur},       {"rsfs", MathFont::Script},
        {"eusm", MathFont::Calligraphic},   {"eusb", MathFont::Calligraphic},  {"eurm", MathFont::Italic},
        {"eurb", MathFont::Italic},         {"lmmathitalic", MathFont::Italic}, {"lmmathsymbols", MathFont::Symbol},
        {"lmmathextension", MathFont::Extension}, {"rtxmi", MathFont::Italic}, {"txmi", MathFont::Italic},
        {"ntxmi", MathFont::Italic},        {"newtxmi", MathFont::Italic},     {"rpxmi", MathFont::Italic},
        {"pxmi", MathFont::Italic},         {"txsyb", MathFont::Blackboard},   {"ntxsyb", MathFont::Blackboard},
        {"pxsyb", MathFont::Blackboard},    {"txsy", MathFont::Symbol},        {"ntxsy", MathFont::Symbol},
        {"pxsy", MathFont::Symbol},         {"txex", MathFont::Extension},     {"ntxex", MathFont::Extension},
        {"pxex", MathFont::Extension},      {"mnsymbol", MathFont::Symbol},    {"esint", MathFont::Extension},
        {"stmary", MathFont::Symbol},       {"wasy", MathFont::Symbol},        {"tex-matha", MathFont::Symbol},
        {"tex-mathb", MathFont::Symbol},    {"tex-mathx", MathFont::Extension}, {"bbold", MathFont::Blackboard},
        {"dsrom", MathFont::Blackboard},    {"bbm", MathFont::Blackboard},     {"mtextra", MathFont::Symbol},
        {"mt extra", MathFont::Symbol},     {"oamathsymbols", MathFont::Symbol},
    };
    // The first bytes of the prefixes: a name starting with none of them is passed over at once, and
    // a prefix whose first byte is not the name's is passed over before it is compared.
    struct Leads {
        bool is[256] = {};
        constexpr Leads() {
            for (const Prefix& p : kPrefixes) is[static_cast<unsigned char>(p.prefix[0])] = true;
        }
    };
    static constexpr Leads kLeads;
    const char first = lower.empty() ? 0 : lower[0];
    if (kLeads.is[static_cast<unsigned char>(first)])
        for (const Prefix& p : kPrefixes)
            if (p.prefix[0] == first && lower.substr(0, p.prefix.size()) == p.prefix) return p.font;
    // OpenType math fonts ("LatinModernMath-Regular", "STIXTwoMath", "CambriaMath"), MathDesign's
    // "...-MathItalic-10" and other "Math" names; double-struck alphabets ("BoondoxDoubleStruck"):
    // the name's "math", "mathitalic" and "doublestruck" found in one pass.
    bool math = false, mathItalic = false, doubleStruck = false;
    for (size_t at = 0; at < lower.size(); ++at) {
        if (lower[at] == 'm' && lower.substr(at, 4) == "math") {
            math = true;
            mathItalic = mathItalic || lower.substr(at, 10) == "mathitalic";
        } else if (lower[at] == 'd' && lower.substr(at, 12) == "doublestruck") {
            doubleStruck = true;
        }
    }
    if (mathItalic) return MathFont::Italic;
    if (doubleStruck) return MathFont::Blackboard;
    if (math) return MathFont::Unicode;
    return MathFont::None;
}

uint8_t MathFontByte(std::string_view name) {
    const uint8_t font = static_cast<uint8_t>(MathFontOf(name));
    // Adobe Symbol and its clones (StandardSymL, mathptmx's slanted psyro): text fonts whose φ is
    // TeX's \phi.
    if (font == 0)
        return Starts(name, "symbol") || Starts(name, "standardsym") || Starts(name, "psyr") ? kMathFontNamed : 0;
    if (Starts(name, "oamathsymbols") || Starts(name, "txexs")) return static_cast<uint8_t>(font | kMathFontCoded);
    if (!Starts(name, "tex-math") || name.size() < 9) return font;
    const char which = Lower(name[8]);
    return static_cast<uint8_t>(font | (which == 'a' ? kMathFontAbxA : which == 'b' ? kMathFontAbxB : which == 'x' ? kMathFontAbxX : 0));
}

MathStatus BuildLatex(const MathInput& in, bool display, std::string& out, std::string& tag, bool tree) {
    tag.clear();
    Builder builder(in);
    const MathStatus status = builder.Run(display, out, tag);
    // A structure the greedy rebuild cannot attach in a row: the arborescence of the formula's glyphs,
    // read from the atoms the rebuild resolved (an attaching failure comes after every glyph read).
    if (!tree || status != MathStatus::Unsure || !builder.UnsureAttaching() || in.glyphs.size() > kMaxTreeGlyphs) return status;
    return BuildLatexTree(in, display, out, tag, true) == MathStatus::Ok ? MathStatus::Ok : status;
}

bool LatexAlt(std::string_view alt) {
    if (alt.empty() || alt.size() >= 4096) return false;
    bool latex = false;
    int depth = 0;
    for (size_t i = 0; i < alt.size(); ++i) {
        const char c = alt[i];
        if (c == '$') return false;
        if (c == '^' || c == '_') latex = true;
        if (c == '\\' && i + 1 < alt.size()) {
            const char next = alt[i + 1];
            if (IsAsciiLetter(static_cast<unsigned char>(next))) latex = true;
            ++i;  // an escaped character (\{, \}, \\) counts as no brace
            continue;
        }
        if (c == '{') ++depth;
        if (c == '}' && --depth < 0) return false;
    }
    return latex && depth == 0;
}

void AddMathGlyph(const PageData& page, const Glyph& g, MathInput& in) {
    // Spaces and what is not drawn are no part of a formula.
    if (g.flags & (kGlyphSpace | kGlyphInvisible | kGlyphDropped)) return;
    MathGlyph m;
    m.u0 = g.u0, m.u1 = g.u1, m.v = g.v, m.size = g.size;
    m.bottom = g.vb, m.top = g.vt;  // read only for glyphs that hang from their origin
    const uint8_t font = g.font < page.fontMath.size() ? page.fontMath[g.font] : 0;
    m.font = font & kMathFontClass;
    m.flags = static_cast<uint8_t>(((g.flags & kGlyphItalic) ? kMathItalic : 0) | ((g.flags & kGlyphBold) ? kMathBold : 0) |
                                   ((g.flags & kGlyphGuessed) ? kMathGuessed : 0) |
                                   ((g.flags & (kGlyphUnmapped | kGlyphImage)) ? kMathUnmapped : 0) |
                                   ((font & kMathFontNamed) ? kMathNamed : 0));
    const std::string_view text = page.GlyphText(g);
    m.text = static_cast<uint32_t>(in.text.size());
    m.length = static_cast<uint16_t>(text.size() < 64 ? text.size() : 64);
    if (m.length == 1)
        in.text.push_back(text[0]);
    else
        in.text.append(text.data(), m.length);
    in.glyphs.push_back(m);
}

void AddMathRules(const PageData& page, float u0, float u1, float vb, float vt, MathInput& in) {
    // A radical's vinculum stands at the top of its sign's ink, which a large sign (of an
    // extension font) lifts above the line's band: the band reaches the ink of such glyphs.
    for (const MathGlyph& g : in.glyphs)
        if (g.top > g.bottom && g.top + 0.15f * g.size > vt) vt = g.top + 0.15f * g.size;
    // The bars up to one past kMaxFormulaRules (the limit tested as each is added).
    if (in.rules.size() > kMaxFormulaRules) return;
    for (const Ruling& r : page.rulings) {
        // Pure tests, the vertical band first: it leaves out most of a page's rulings.
        if (r.y0 < vb || r.y1 > vt) continue;
        if (r.x1 - r.x0 <= r.y1 - r.y0) continue;  // horizontal bars only
        if (r.x0 < u0 - 1 || r.x1 > u1 + 1) continue;
        in.rules.push_back(MathRule{r.x0, r.x1, r.y0, r.y1});
        if (in.rules.size() > kMaxFormulaRules) return;
    }
    for (const ImageBox& i : page.images) {
        const float h = i.y1 - i.y0;
        if (!(h >= 0 && h <= 2.0f && i.x1 - i.x0 >= 3 * h && (i.height == 1 || h <= 1.0f))) continue;
        if (i.x0 < u0 - 1 || i.x1 > u1 + 1 || i.y0 < vb || i.y1 > vt) continue;
        in.rules.push_back(MathRule{i.x0, i.x1, i.y0, i.y1});
        if (in.rules.size() > kMaxFormulaRules) return;
    }
}

#if defined(__SSE2__)
namespace {

// The index of the lowest set bit of m (m != 0): the SSE2 accent walk's matches.
int LowestBit(unsigned m) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctz(m);
#else
    int n = 0;
    for (; !(m & 1); m >>= 1) n++;
    return n;
#endif
}

} // namespace
#endif

void PrepareMathGlyphs(PageData& page) {
    // Math font glyphs without text whose code TeX's encodings know get its symbol as their text,
    // and so do mathabx glyphs whose text is nothing, a guess, or their code's Cork character,
    // glyphs of kMathFontCoded fonts whose text is their code's WinAnsi character, and code 0x20
    // that WinAnsi guessed as a space (cmex10's \Bigg(, cmsy10's ←, cmmi10's ψ), which then is no
    // space. A math italic font's φ, ϕ,
    // ε and ϵ from ToUnicode take the form of their code (TeX's "phi" at 0x1E is \phi ϕ, "phi1" at
    // 0x27 \varphi φ, which ToUnicode maps built on the Adobe Glyph List swap).
    // The size families of the glyphs read from a guessed space or a coded font (cmex10's \Bigg(
    // is 3 em high), by glyph, in page order: their ink below takes it as a guessed glyph's does.
    std::vector<std::pair<uint32_t, uint8_t>> codeFamilies;
    for (const MathCode& c : page.mathCodes) {
        if (c.glyph >= page.glyphs.size() || page.text.size() >= (size_t(1) << 31)) continue;
        Glyph& g = page.glyphs[c.glyph];
        if (g.font >= page.fontMath.size()) continue;
        uint32_t cp = 0;
        // A guessed space is a symbol once read by its code: no space (and drawn).
        const bool spaceGuess = (g.flags & (kGlyphGuessed | kGlyphSpace)) == (kGlyphGuessed | kGlyphSpace);
        if (const uint8_t abx = page.fontMath[g.font] & kMathFontAbx) {
            const AbxCode* e = AbxSymbol(abx, c.code);
            if (e == nullptr) continue;
            if (g.textLength != 0 && !(g.flags & (kGlyphUnmapped | kGlyphGuessed))) {
                const std::string_view t = page.GlyphText(g);
                uint32_t have = 0;
                size_t length = 0;
                if (!Utf8::Decode(t, 0, have, length) || length != t.size() || have != e->cork) continue;
            }
            cp = e->cp;
        } else if (spaceGuess) {
            uint8_t family = 0;
            if (c.code != 0x20 ||
                !TexCodeSymbol(static_cast<MathFont>(page.fontMath[g.font] & kMathFontClass), c.code, cp, family))
                continue;
            cp = MathCharacter(cp, MathFont::Symbol, false);
            if (cp >= 0xE000 && cp <= 0xF8FF) continue;
            if (family != 0) codeFamilies.emplace_back(c.glyph, family);
        } else if (page.fontMath[g.font] & kMathFontCoded) {
            if (g.textLength != 0 && !(g.flags & kGlyphUnmapped)) {
                const std::string_view t = page.GlyphText(g);
                uint32_t have = 0;
                size_t length = 0;
                if (!Utf8::Decode(t, 0, have, length) || length != t.size() || WinAnsiCode(have) != c.code) continue;
            }
            uint8_t family = 0;
            if (!CodedSymbol(static_cast<MathFont>(page.fontMath[g.font] & kMathFontClass), c.code, cp, family)) continue;
            cp = MathCharacter(cp, MathFont::Symbol, false);
            if (cp >= 0xE000 && cp <= 0xF8FF) continue;
            if (family != 0) codeFamilies.emplace_back(c.glyph, family);
        } else if (g.textLength != 0 && !(g.flags & kGlyphUnmapped)) {
            const uint8_t font = page.fontMath[g.font];
            if ((font & kMathFontClass) != static_cast<uint8_t>(MathFont::Italic) || (font & kMathFontNamed)) continue;
            const std::string_view t = page.GlyphText(g);
            if (!IsGreekVariantText(t)) continue;
            uint32_t have = 0;
            size_t length = 0;
            uint8_t family = 0;
            if (!Utf8::Decode(t, 0, have, length) || !TexCodeSymbol(MathFont::Italic, c.code, cp, family) || cp == have) continue;
            const bool phi = have == 0x3C6 || have == 0x3D5;
            if (phi ? (cp != 0x3C6 && cp != 0x3D5) : (cp != 0x3B5 && cp != 0x3F5)) continue;  // a code of another letter
        } else {
            if (!(g.flags & kGlyphUnmapped) || g.textLength != 0) continue;
            uint8_t family = 0;
            if (!TexCodeSymbol(static_cast<MathFont>(page.fontMath[g.font] & kMathFontClass), c.code, cp, family)) continue;
            cp = MathCharacter(cp, MathFont::Symbol, false);
            if (cp >= 0xE000 && cp <= 0xF8FF) continue;  // private use: no symbol to write
        }
        g.text = static_cast<uint32_t>(page.text.size());
        Utf8::Append(page.text, cp);
        g.textLength = static_cast<uint16_t>(page.text.size() - g.text);
        g.flags = static_cast<uint16_t>(g.flags & ~(kGlyphUnmapped | kGlyphGuessed));
        if (spaceGuess) g.flags = static_cast<uint16_t>(g.flags & ~(kGlyphSpace | kGlyphDropped));
    }
    // Glyphs that may be accents, listed in this pass (in order); the accent pass below reads
    // their v after this one moved it. No ASCII character is an accent there (^ and ~ are not
    // taken).
    std::vector<uint32_t> maybeAccents;
    // A glyph's ink when it hangs from its origin (HangingInk), with its symbol.
    const auto hanging = [&](const Glyph& g, size_t gi, uint32_t& cp, float& bottom, float& top) {
        if (g.dir != 0 || g.font >= page.fontMath.size() || (g.flags & (kGlyphInvisible | kGlyphUnmapped))) return false;
        const MathFont font = static_cast<MathFont>(page.fontMath[g.font] & kMathFontClass);
        if (font != MathFont::Extension && font != MathFont::Symbol) return false;
        const std::string_view text = page.GlyphText(g);
        size_t length = 0;
        if (!Utf8::Decode(text, 0, cp, length) || length != text.size()) return false;
        uint8_t family = 0;
        if (g.flags & kGlyphGuessed) {
            uint32_t symbol = 0;
            if (!TexSymbol(font, cp, symbol, family)) return false;
            cp = symbol;
        }
        const auto at = std::lower_bound(codeFamilies.begin(), codeFamilies.end(), gi,
                                         [](const std::pair<uint32_t, uint8_t>& e, size_t i) { return e.first < i; });
        if (at != codeFamilies.end() && at->first == gi) family = at->second;
        uint8_t size = 0;
        return Finite(g.v) && Finite(g.size) && HangingInk(font, cp, family, g.size, g.u1 - g.u0, g.v, bottom, top, size);
    };
    // Bar pieces drawn one under the other (TeX's \Big| is three) take the baseline of their
    // stack's middle, so that they stay on the line of the formula they stand in.
    size_t stackEnd = 0;
    float stackV = 0;
    for (size_t gi = 0; gi < page.glyphs.size(); ++gi) {
        Glyph& g = page.glyphs[gi];
        const uint8_t mathFont = g.font < page.fontMath.size() ? static_cast<uint8_t>(page.fontMath[g.font] & kMathFontClass) : 0;
        // ToUnicode maps of TeX's extension fonts (pdfTeX's for cmex10, newtx's txexs) tell a symbol's
        // sizes apart by a variation selector (∑ as U+2211 U+FE01): the symbol alone.
        if (g.textLength > 3 && mathFont != 0) {
            const std::string_view t = page.GlyphText(g);
            const unsigned char last = static_cast<unsigned char>(t.back());
            if (t[t.size() - 3] == '\xEF' && t[t.size() - 2] == '\xB8' && last >= 0x80 && last <= 0x8F) g.textLength -= 3;
        }
        if (g.dir == 0 && g.textLength != 0 && !(g.flags & (kGlyphInvisible | kGlyphSpace))) {
            const std::string_view t = page.GlyphText(g);
            if (!(t.size() == 1 && static_cast<unsigned char>(t[0]) < 0x80)) maybeAccents.push_back(static_cast<uint32_t>(gi));
        }
        // Only glyphs of extension and symbol fonts hang from their origin (the lambda's first
        // tests, made here so that other glyphs skip the call).
        if (mathFont != static_cast<uint8_t>(MathFont::Extension) && mathFont != static_cast<uint8_t>(MathFont::Symbol)) continue;
        uint32_t cp = 0;
        float bottom = 0, top = 0;
        if (!hanging(g, gi, cp, bottom, top)) continue;
        g.v = (bottom + top) / 2 - 0.25f * g.size;
        if (gi < stackEnd) {
            g.v = stackV;
        } else if ((page.fontMath[g.font] & kMathFontClass) == static_cast<uint8_t>(MathFont::Extension) &&
                   BarPieceFamily(cp) != 0) {
            // The pieces after it of the same bar, each touching the one before it.
            float low = bottom, high = top, last0 = bottom, last1 = top;
            size_t end = gi + 1;
            for (; end < page.glyphs.size() && end - gi < 64; ++end) {
                const Glyph& p = page.glyphs[end];
                uint32_t pcp = 0;
                float pb = 0, pt = 0;
                if (p.font != g.font || std::fabs(p.u0 - g.u0) > 0.1f * g.size || !hanging(p, end, pcp, pb, pt) ||
                    BarPieceFamily(pcp) != BarPieceFamily(cp) ||
                    !(std::fabs(pt - last0) <= 0.15f * g.size || std::fabs(pb - last1) <= 0.15f * g.size))
                    break;
                low = Fmin(low, pb), high = Fmax(high, pt), last0 = pb, last1 = pt;
            }
            if (end > gi + 1) {
                stackEnd = end;
                stackV = (low + high) / 2 - 0.25f * g.size;
                g.v = stackV;
            }
        }
        g.vb = bottom;
        g.vt = top;
    }
    // Accents float over the letter they mark, often far enough for a line of their own: each
    // accent glyph goes down onto the baseline of the glyph under it.
    uint64_t budget = uint64_t(1) << 22;
    const size_t n = page.glyphs.size();
    // The glyphs an accent may sit on: visible text glyphs of direction 0 whose text starts with no
    // accent. Nothing below changes which glyphs they are or their boxes (only accents move), so
    // they are listed once, when the first accent needs them, as the left and right ends of their
    // reach and their glyph in three arrays (walked four reaches a test with SSE2), and after 64
    // accents copied and sorted by the left end of their reach, with the furthest right end up to
    // each. With every box finite the glyph under an accent is the nearest by `d`, the first of
    // equal ones, in any order; otherwise all glyphs are walked in order as they always were.
    struct Reach {
        float lo, hi;  // the glyph's reach: u0 - 0.1 size to u1 + 0.1 size
        uint32_t glyph;
    };
    std::vector<float> reachLo, reachUp;  // sized once for every glyph, written by index
    std::vector<uint32_t> reachGlyph;
    size_t reaches = 0;
    std::vector<Reach> reach;  // sorted
    std::vector<float> reachHi;
    bool listed = false, finite = true, sorted = false;
    uint32_t accents = 0;
    for (size_t m = 0; m < maybeAccents.size() && budget > n; ++m) {
        const size_t i = maybeAccents[m];
        Glyph& a = page.glyphs[i];
        if (!Finite(a.v)) continue;
        const std::string_view text = page.GlyphText(a);
        uint32_t cp = 0;
        size_t length = 0;
        if (!Utf8::Decode(text, 0, cp, length) || length != text.size() || AccentOf(cp).empty() || cp == '^' || cp == '~')
            continue;
        budget -= n;
        if (!listed) {
            listed = true;
            reachLo.resize(n), reachUp.resize(n), reachGlyph.resize(n);
            for (size_t k = 0; k < n; ++k) {
                const Glyph& b = page.glyphs[k];
                if (b.dir != 0 || b.textLength == 0 || (b.flags & (kGlyphInvisible | kGlyphSpace))) continue;
                const std::string_view bt = page.GlyphText(b);
                const unsigned char lead = bt.empty() ? 0 : static_cast<unsigned char>(bt[0]);
                uint32_t bcp = 0;
                if (lead < 0x80 ? lead == '^' || lead == '~' : Utf8::Decode(bt, 0, bcp, length) && !AccentOf(bcp).empty())
                    continue;
                finite = finite && Finite4(b.u0, b.u1, b.v, b.size);
                reachLo[reaches] = b.u0 - 0.1f * b.size;
                reachUp[reaches] = b.u1 + 0.1f * b.size;
                reachGlyph[reaches++] = static_cast<uint32_t>(k);
            }
        }
        // Many accents: the list sorted once pays for itself.
        if (finite && !sorted && ++accents > 64) {
            sorted = true;
            reach.resize(reaches);
            for (size_t r = 0; r < reach.size(); ++r) reach[r] = Reach{reachLo[r], reachUp[r], reachGlyph[r]};
            std::sort(reach.begin(), reach.end(),
                      [](const Reach& x, const Reach& y) { return x.lo != y.lo ? x.lo < y.lo : x.glyph < y.glyph; });
            reachHi.resize(reach.size());
            float hi = -INFINITY;
            for (size_t r = 0; r < reach.size(); ++r) {
                hi = Fmax(hi, reach[r].hi);
                reachHi[r] = hi;
            }
        }
        const float cx = (a.u0 + a.u1) / 2;
        float best = INFINITY;
        size_t under = n;
        if (finite) {
            // A glyph whose reach holds cx.
            const auto consider = [&](uint32_t glyph) {
                if (glyph == i) return;
                const Glyph& b = page.glyphs[glyph];
                const float d = a.v - b.v;
                if (d < -0.05f * b.size || d > 1.0f * b.size) return;
                if (d < best || (d == best && glyph < under)) best = d, under = glyph;
            };
            if (!sorted || cx != cx) {
                const size_t count = reaches;
                const float* lo = reachLo.data();
                const float* up = reachUp.data();
                size_t k = 0;
#if defined(__SSE2__)
                // cmplt and cmpgt are false with a NaN, as the scalar tests are.
                const __m128 x = _mm_set1_ps(cx);
                for (; k + 8 <= count; k += 8) {
                    const __m128 out0 = _mm_or_ps(_mm_cmplt_ps(x, _mm_loadu_ps(lo + k)), _mm_cmpgt_ps(x, _mm_loadu_ps(up + k)));
                    const __m128 out1 =
                        _mm_or_ps(_mm_cmplt_ps(x, _mm_loadu_ps(lo + k + 4)), _mm_cmpgt_ps(x, _mm_loadu_ps(up + k + 4)));
                    unsigned in = ~static_cast<unsigned>(_mm_movemask_ps(out0) | _mm_movemask_ps(out1) << 4) & 0xFFu;
                    for (; in != 0; in &= in - 1) consider(reachGlyph[k + static_cast<size_t>(LowestBit(in))]);
                }
#endif
                for (; k < count; ++k)
                    if (!(cx < lo[k] || cx > up[k])) consider(reachGlyph[k]);
            } else {
                // Glyphs whose reach starts left of cx, back to where none reaches it any more.
                size_t end = std::upper_bound(reach.begin(), reach.end(), cx, [](float x, const Reach& r) { return x < r.lo; }) -
                             reach.begin();
                while (end > 0 && !(reachHi[end - 1] < cx)) {
                    const Reach& r = reach[--end];
                    if (!(cx < r.lo || cx > r.hi)) consider(r.glyph);
                }
            }
        } else {
            for (size_t k = 0; k < n; ++k) {
                const Glyph& b = page.glyphs[k];
                if (k == i || b.dir != 0 || b.textLength == 0 || (b.flags & (kGlyphInvisible | kGlyphSpace))) continue;
                if (cx < b.u0 - 0.1f * b.size || cx > b.u1 + 0.1f * b.size) continue;
                const float d = a.v - b.v;
                if (d < -0.05f * b.size || d > 1.0f * b.size || d >= best) continue;
                const std::string_view bt = page.GlyphText(b);
                uint32_t bcp = 0;
                if (Utf8::Decode(bt, 0, bcp, length) && !AccentOf(bcp).empty()) continue;
                best = d, under = k;
            }
        }
        if (under == n || best <= 0.05f * a.size) continue;
        // Only math: an accent of a math font, or over a glyph of one (text accents are diacritics).
        const auto math = [&](const Glyph& g) { return g.font < page.fontMath.size() && (page.fontMath[g.font] & kMathFontClass) != 0; };
        if (!math(a) && !math(page.glyphs[under])) continue;
        a.v -= best, a.vb -= best, a.vt -= best;
    }
}


namespace {

// What a glyph says about math, for finding formulas.
enum GlyphClass : uint8_t {
    kClassText,     // a letter of a text font, or anything else that is not math
    kClassNeutral,  // digits, brackets, ASCII operators and punctuation: math beside math
    kClassStrong,   // a math font's glyph, a math symbol, a mathematical alphanumeric, an italic letter alone
};

RAYOPDF_HOT_INLINE uint32_t FirstCp(std::string_view t) {
    if (!t.empty() && static_cast<unsigned char>(t[0]) < 0x80) return static_cast<unsigned char>(t[0]);
    uint32_t cp = 0;
    size_t length = 0;
    return Utf8::Decode(t, 0, cp, length) ? cp : 0;
}

// The ASCII characters IsNeutral takes: digits, the accents ^ and ~, operators and punctuation,
// and # (a count: #S, a connected sum: X_1 # X_2).
struct NeutralAscii {
    bool is[128] = {};
    constexpr NeutralAscii() {
        constexpr char kChars[] = "0123456789^~=+-<>()[]{}/*|!'.,:;_#";
        for (size_t i = 0; i + 1 < sizeof(kChars); ++i) is[static_cast<unsigned char>(kChars[i])] = true;
    }
};
constexpr NeutralAscii kNeutralAscii;

bool IsNeutral(uint32_t cp) {
    if (cp < 0x80) return kNeutralAscii.is[cp];
    if (!AccentOf(cp).empty()) return true;  // an accent over a math letter
    switch (cp) {
    case 0x2212: case 0x2032: case 0x2033: case 0x2013: case 0xB7: case 0x2026:
        return true;
    default:
        return false;
    }
}

// A glyph's text appended; most are one byte.
RAYOPDF_HOT_INLINE void AppendText(std::string& out, std::string_view t) {
    if (t.size() == 1)
        out.push_back(t[0]);
    else
        out.append(t.data(), t.size());
}

// Symbols of math fonts that text uses too: footnote and section marks, bullets, check and
// cross marks (a table's ✓ is \checkmark of AMS's font but text in the source).
bool IsTextMark(uint32_t cp) {
    return cp == 0x2020 || cp == 0x2021 || cp == 0xA7 || cp == 0xB6 || cp == 0x2022 || cp == 0xA9 || cp == 0x25E6 ||
           cp == 0x2023 || cp == 0x2219 || cp == 0x25A1 || cp == 0x2610 || cp == 0x2611 || cp == 0x2612 ||
           (cp >= 0x2713 && cp <= 0x2718);
}

RAYOPDF_HOT_INLINE bool IsLetterCp(uint32_t cp) {
    if (cp < 0x80) return IsAsciiLetter(cp);
    return cp >= 0xC0 && cp != 0xD7 && cp != 0xF7 && !(cp >= 0x2000 && cp <= 0x2BFF) && !(cp >= 0x3000 && cp <= 0x303F) &&
           !(cp >= 0xE000 && cp <= 0xF8FF) && !(cp >= 0x1D400 && cp <= 0x1D7FF) && cp != 0xFFFD;
}

uint8_t ClassOfOther(uint8_t font, uint16_t flags, std::string_view text, bool alone);

// A glyph's class from its font, text and face; `alone` says it is a word of one letter.
RAYOPDF_HOT_INLINE uint8_t ClassOf(uint8_t font, uint16_t flags, std::string_view text, bool alone) {
    const unsigned char lead = text.empty() ? 0 : static_cast<unsigned char>(text[0]);
    if (lead >= 0x80) return ClassOfOther(font, flags, text, alone);
    // ASCII, as below: no text mark, math symbol, alphanumeric or Greek letter is ASCII, and
    // MathCharacter keeps it.
    if (lead == 0) return kClassText;
    if (font != static_cast<uint8_t>(MathFont::None) && !(flags & kGlyphUnmapped)) return kClassStrong;
    if (kNeutralAscii.is[lead]) return kClassNeutral;
    if (alone && (flags & kGlyphItalic) && IsAsciiLetter(lead) && lead != 'a' && lead != 'A' && lead != 'I')
        return kClassNeutral;
    return kClassText;
}

// ClassOf of a glyph whose text starts with a byte past ASCII.
uint8_t ClassOfOther(uint8_t font, uint16_t flags, std::string_view text, bool alone) {
    const uint32_t cp = MathCharacter(FirstCp(text), MathFont::None, false);  // ∆ is Δ, µ is μ
    if (cp == 0) return kClassText;
    // Footnote, check and cross marks are text in any font; bullets and the like only in text fonts.
    if (IsTextMark(cp) && (font == static_cast<uint8_t>(MathFont::None) || cp == 0x2020 || cp == 0x2021 || cp == 0xA7 ||
                           cp == 0xB6 || cp >= 0x2713))
        return kClassText;
    uint32_t base = 0;
    Alphabet alphabet = kAlphaNone;
    if (font != static_cast<uint8_t>(MathFont::None) && !(flags & kGlyphUnmapped)) return kClassStrong;
    if (IsMathSymbol(cp) || MathAlphanumeric(cp, base, alphabet)) return kClassStrong;
    if (IsNeutral(cp)) return kClassNeutral;
    // A letter alone in italic (a variable set in a text font) goes with math beside it but
    // starts none: prose names things in italics too ("R and L are").
    if (alone && (flags & kGlyphItalic) && IsAsciiLetter(cp) && cp != 'a' && cp != 'A' && cp != 'I') return kClassNeutral;
    if (IsGreek(cp)) return kClassStrong;  // a Greek word is text: FindInlineFormulas decides
    return kClassText;
}

// The first bytes of the function words: the names', the operator names' and those of Re, Im,
// mod, argmax, argmin.
struct FunctionLeads {
    bool is[256] = {};
    constexpr FunctionLeads() {
        for (size_t i = 0; i < kFunctionCount; ++i) is[static_cast<unsigned char>(kFunctions[i][0])] = true;
        for (std::string_view name : kOperatorNames) is[static_cast<unsigned char>(name[0])] = true;
        is[static_cast<unsigned char>('R')] = is[static_cast<unsigned char>('I')] = true;
        is[static_cast<unsigned char>('m')] = is[static_cast<unsigned char>('a')] = true;
    }
};
constexpr FunctionLeads kFunctionLeads;

bool IsFunctionWord(std::string_view word) {
    if (word.size() < 2 || word.size() > 6) return false;  // every one has 2 to 6 letters
    if (!kFunctionLeads.is[static_cast<unsigned char>(word[0])]) return false;
    const uint64_t key = NameKey(word);  // the whole word: at most 6 bytes
    if (kFunctionKeys.key[FunctionSlot(key)] == key || kOperatorKeys.key[FunctionSlot(key)] == key) return true;
    return key == NameKey("Re") || key == NameKey("Im") || key == NameKey("mod") || key == NameKey("argmax") ||
           key == NameKey("argmin");
}

} // namespace

bool MayBeFormulaOther(uint8_t font, uint16_t flags, std::string_view text) {
    // ClassOf's strong class does not depend on `alone`; FindInlineFormulas only lowers it.
    return ClassOf(font, flags, text, false) == kClassStrong;
}

void FindInlineFormulas(const std::vector<InlineGlyph>& glyphs, std::vector<uint32_t>& run) {
    const uint32_t n = static_cast<uint32_t>(glyphs.size());
    run.assign(n, 0);
    if (n == 0) return;
    // Words.
    std::vector<uint32_t> wordStart;
    wordStart.reserve(size_t(n) + 1);
    for (uint32_t i = 0; i < n; ++i)
        if (i == 0 || glyphs[i].wordStart) wordStart.push_back(i);
    wordStart.push_back(n);
    const size_t words = wordStart.size() - 1;
    std::vector<uint8_t> cls(n, kClassText);
    bool any = false;
    for (size_t w = 0; w < words; ++w) {
        const uint32_t b = wordStart[w], e = wordStart[w + 1];
        // Letters of the word, and those on its baseline: a letter alone there ("x", "d" of "dᵢ")
        // is a variable when italic. Counted when a glyph first asks (UINT32_MAX before): `alone`
        // changes only the class of an italic glyph ClassOf takes for text without it (to neutral),
        // and the Greek test reads them.
        uint32_t letters = UINT32_MAX, baseLetters = 0;
        const auto countLetters = [&]() {
            if (letters != UINT32_MAX) return;
            letters = 0;
            for (uint32_t k = b; k < e; ++k) {
                const uint32_t letter = IsLetterCp(FirstCp(glyphs[k].text)) ? 1 : 0;
                letters += letter;
                baseLetters += glyphs[k].script ? 0 : letter;
            }
        };
        bool scripted = false;  // a raised or lowered glyph in the word
        // The word's glyphs of the Greek script, counted when a glyph first asks (UINT32_MAX before).
        uint32_t greek = UINT32_MAX;
        bool strongWord = false;  // a strong glyph in the word: its class is final once set
        // The class of each glyph is worked out in `c` and stored once (a byte store may alias
        // anything the loop reads); `before` is the glyph before's (text for one passed over).
        uint8_t before = kClassText;
        for (uint32_t i = b; i < e; ++i) {
            const InlineGlyph& g = glyphs[i];
            scripted = scripted || g.script;
            if (g.note || !g.glyph || (g.glyph->flags & (kGlyphImage | kGlyphInvisible))) {
                before = kClassText;
                continue;
            }
            const uint16_t flags = g.glyph->flags;
            uint8_t c = ClassOf(g.font, flags, g.text, false);
            if (c == kClassText && (flags & kGlyphItalic)) {
                countLetters();
                if (letters == 1 || baseLetters == 1) c = ClassOf(g.font, flags, g.text, true);
            }
            // Greek in a word of Greek letters (Greek prose, accented or polytonic too) is text.
            if (c == kClassStrong && g.font == static_cast<uint8_t>(MathFont::None) && IsGreek(FirstCp(g.text))) {
                countLetters();
                if (letters > 1) {
                    if (greek == UINT32_MAX) {
                        greek = 0;
                        for (uint32_t k = b; k < e; ++k) greek += IsGreekScript(FirstCp(glyphs[k].text)) ? 1 : 0;
                    }
                    if (greek == letters) c = kClassText;
                }
            }
            // Raised or lowered glyphs next to math are its scripts.
            if (c == kClassText && g.script && i > b && before != kClassText) c = kClassNeutral;
            cls[i] = c;
            before = c;
            strongWord = strongWord || c == kClassStrong;
        }
        any = any || strongWord;
        // A letter of a text font's italics with a raised or lowered glyph right after it, at the
        // word's start or after a bracket or another script, is a variable with its scripts (math
        // set in Times Italic: "S_n", "I^-_n", "X^{work}_n", "u^L_nX^{Work}_n"), not the end of an
        // italic word with a mark; the scripts go with it.
        for (uint32_t i = b; scripted && i + 1 < e; ++i) {
            const InlineGlyph& g = glyphs[i];
            if (g.script || g.note || !glyphs[i + 1].script || glyphs[i + 1].note || !g.glyph || cls[i] == kClassStrong ||
                !(g.glyph->flags & kGlyphItalic) || g.font != static_cast<uint8_t>(MathFont::None) || !IsAsciiLetter(FirstCp(g.text)))
                continue;
            if (i > b && !glyphs[i - 1].script && IsLetterCp(FirstCp(glyphs[i - 1].text))) continue;
            cls[i] = kClassStrong;
            any = strongWord = true;
            for (uint32_t k = i + 1; k < e && glyphs[k].script; ++k)
                if (cls[k] == kClassText && !glyphs[k].note) cls[k] = kClassNeutral;
        }
        // A bold letter alone (but a, A and I), with its scripts and before sentence punctuation,
        // is a vector or a matrix (\mathbf{x}): prose sets no single letter in bold (READoc's
        // ground truth: 9 in 10 such words are \mathbf in the source). Not a panel's label at the
        // block's start or after a sentence ("b Gene sets", "[50]. b Measured", "B. Results of"),
        // nor an initial among bold words ("J. Moon").
        if (b > 0 && glyphs[b].bold && !glyphs[b - 1].bold && (e == n || !glyphs[e].bold) && !glyphs[b].script &&
            !glyphs[b].note && cls[b] == kClassText) {
            const uint32_t lead = FirstCp(glyphs[b].text);
            const uint32_t before = FirstCp(glyphs[b - 1].text);
            bool alone = IsAsciiLetter(lead) && lead != 'a' && lead != 'A' && lead != 'I' && before != '.' && before != ':' &&
                         before != '?' && before != '!';
            bool punctuation = false;
            for (uint32_t k = b + 1; k < e && alone; ++k) {
                const uint32_t c = FirstCp(glyphs[k].text);
                if (glyphs[k].note) alone = false;
                else if (c == '.' || c == ',' || c == ';' || c == ':')
                    punctuation = true, alone = !((c == '.' || c == ':') && lead >= 'A' && lead <= 'Z');
                else alone = glyphs[k].script && !punctuation;
            }
            if (alone) {
                cls[b] = kClassStrong;
                any = strongWord = true;
                for (uint32_t k = b + 1; k < e && glyphs[k].script; ++k)
                    if (cls[k] == kClassText) cls[k] = kClassNeutral;
            }
        }
        // Letters of a text font in a word with math: a function name ("max_j", "log x"), up to
        // four letters right before a script or a math glyph ("GoE_m", "h_1"), up to eight before
        // the bracket of an argument at the word's start or after math ("GELU(x)", "π(conv(w))",
        // "Bdiag{A_1"), or up to three italic or bold letters (the v of "α_{i+1}(v)", the t of
        // "Δx/Δt", math set in Times Italic: "κ(BS_{n−1})", a bold vector: "σ(u)") are math too,
        // unless a hyphen joins them to the math ("i-th").
        if (!strongWord) continue;
        for (uint32_t s = b; s < e;) {
            if (cls[s] != kClassText || !IsLetterCp(FirstCp(glyphs[s].text))) {
                ++s;
                continue;
            }
            uint32_t t = s;
            std::string word;
            uint16_t face = kGlyphItalic | kGlyphBold;
            bool ascii = true;
            while (t < e && cls[t] == kClassText && IsLetterCp(FirstCp(glyphs[t].text)) && word.size() < 16) {
                face &= glyphs[t].glyph != nullptr ? glyphs[t].glyph->flags : 0;
                ascii = ascii && IsAsciiLetter(FirstCp(glyphs[t].text));
                AppendText(word, glyphs[t].text), ++t;
            }
            const uint32_t next = t < e ? FirstCp(glyphs[t].text) : 0;
            const uint32_t prev = s > b ? FirstCp(glyphs[s - 1].text) : 0;
            // A name after a hyphen is a compound word's ("Val-Clash(↑)"), not an operator.
            const bool opens = s == b || cls[s - 1] == kClassStrong || prev == '(' || prev == '[' || prev == '{' || prev == '|';
            const bool before = t < e && ((t - s <= 4 && (glyphs[t].script || cls[t] == kClassStrong)) ||
                                          (t - s <= 8 && (next == '(' || next == '{') && opens));
            const bool styled = t - s <= 3 && ascii && (face & (kGlyphItalic | kGlyphBold)) != 0 && prev != '-' && prev != 0x2013;
            if (before || styled || IsFunctionWord(word))
                for (uint32_t i = s; i < t; ++i) cls[i] = kClassNeutral;
            s = t;
        }
    }
    if (!any) return;
    // Per word: the math segment touching its start and the one touching its end, as runs of
    // glyphs without text letters around a strong glyph.
    const auto wordText = [&](size_t w, std::string& out) {
        out.clear();
        for (uint32_t i = wordStart[w]; i < wordStart[w + 1]; ++i) AppendText(out, glyphs[i].text);
    };
    std::string text;
    uint32_t start = UINT32_MAX;  // the open run's first glyph
    uint32_t last = 0;            // its last glyph so far (exclusive)
    uint32_t closedEnd = 0;       // the end of the last run marked
    const auto close = [&]() {
        if (start == UINT32_MAX) return;
        uint32_t b = start, e = last;
        // Sentence punctuation and unmatched brackets at the ends stay text.
        for (int pass = 0; pass < 8 && b < e; ++pass) {
            const uint32_t lastCp = FirstCp(glyphs[e - 1].text);
            const uint32_t firstCp = FirstCp(glyphs[b].text);
            int depth = 0, minDepth = 0;
            for (uint32_t i = b; i < e; ++i) {
                const uint32_t c = FirstCp(glyphs[i].text);
                if (c == '(' || c == '[') depth++;
                if (c == ')' || c == ']') depth--, minDepth = std::min(minDepth, depth);
            }
            if (lastCp == '.' || lastCp == ',' || lastCp == ';' || lastCp == ':' || lastCp == '-' || lastCp == 0x2013) {
                --e;
            } else if ((lastCp == ')' || lastCp == ']') && minDepth < 0) {
                --e;
            } else if ((firstCp == '(' || firstCp == '[') && depth > 0) {
                ++b;
            } else {
                break;
            }
        }
        // "0.85 ± 0.06", spaces around the sign: the sources write the numbers as text and only the
        // sign as math ($\pm$, READoc's ground truth, far more often than $0.85\pm0.06$).
        uint32_t sign = UINT32_MAX;
        bool numbers = e - b >= 3;
        for (uint32_t i = b; i < e && numbers; ++i) {
            const uint32_t c = FirstCp(glyphs[i].text);
            if (c == 0xB1 || c == 0x2213) numbers = sign == UINT32_MAX, sign = i;
            else numbers = !glyphs[i].script && ((c >= '0' && c <= '9') || c == '.' || c == ',');
        }
        if (numbers && sign != UINT32_MAX && sign > b && sign + 1 < e && glyphs[sign].wordStart && glyphs[sign + 1].wordStart)
            b = sign, e = sign + 1;
        bool strong = false;
        for (uint32_t i = b; i < e; ++i) strong = strong || (cls[i] == kClassStrong && !glyphs[i].script);
        if (strong && e > b) run[b] = e, closedEnd = e;
        start = UINT32_MAX;
    };
    // A run that opens with an operator or a relation at the start of word `w` ("u ∈ ℝᵐ", "x = 2")
    // takes the operand before it: a word of one bold or italic letter on its baseline (with its
    // scripts and primes), or such a letter with its argument in brackets, single letters, digits
    // and commas ("T(u) ≡", "f(x,1) ="), outside any run. Returns the run's first glyph.
    const auto operandBefore = [&](size_t w) -> uint32_t {
        const uint32_t s = wordStart[w];
        const uint32_t cp = FirstCp(glyphs[s].text);
        if (w == 0 || !(IsInfixSymbol(cp) || cp == '=' || cp == '<' || cp == '>')) return s;
        const uint32_t pb = wordStart[w - 1];
        if (pb < closedEnd) return s;
        uint32_t letter = UINT32_MAX;
        int argument = 0;  // 1 inside the argument's brackets, 2 after them
        bool afterLetter = false;
        for (uint32_t i = pb; i < s; ++i) {
            const InlineGlyph& g = glyphs[i];
            if (g.note || !g.glyph || (g.glyph->flags & (kGlyphImage | kGlyphInvisible)) || cls[i] == kClassStrong) return s;
            if (g.script) continue;
            const uint32_t c = FirstCp(g.text);
            if (c == 0x2032 || c == '\'' || c == 0x2019) continue;
            if (IsAsciiLetter(c)) {
                if (letter == UINT32_MAX) letter = i;
                else if (argument != 1 || afterLetter) return s;  // a word, not a letter and its argument
                afterLetter = true;
                continue;
            }
            afterLetter = false;
            if (c == '(' && letter != UINT32_MAX && argument == 0) argument = 1;
            else if (c == ')' && argument == 1) argument = 2;
            else if (argument != 1 || !(c == ',' || (c >= '0' && c <= '9'))) return s;
        }
        if (letter == UINT32_MAX || argument == 1) return s;
        const uint16_t flags = glyphs[letter].glyph->flags;
        const uint32_t c = FirstCp(glyphs[letter].text);
        if (flags & kGlyphBold) return pb;
        return (flags & kGlyphItalic) && c != 'a' && c != 'A' && c != 'I' ? pb : s;
    };
    for (size_t w = 0; w < words; ++w) {
        const uint32_t b = wordStart[w], e = wordStart[w + 1];
        bool strong = false, textLetter = false;
        for (uint32_t i = b; i < e; ++i) {
            strong = strong || cls[i] == kClassStrong;
            textLetter = textLetter || cls[i] == kClassText;
        }
        if (!strong) {
            // A word of neutral glyphs ("=", "2", "(a,"), or a function name, continues an open run
            // when math follows it (through further neutral words) or it is an operator.
            bool neutral = !textLetter;
            // A function word has 2 to 6 bytes: the word's text is put together only then.
            bool function = false;
            if (!neutral) {
                size_t bytes = 0;
                for (uint32_t i = b; i < e; ++i) bytes += glyphs[i].text.size();
                if (bytes >= 2 && bytes <= 6) {
                    wordText(w, text);
                    function = IsFunctionWord(text);
                }
            }
            if (!neutral && !function) {
                // A run that ends in an operator or a relation right before this word ("T ≃ N",
                // "u : X → R", "x ⋠ b.") takes it when it is the operand, one letter on its baseline
                // (bold, or another face but not a, A or I; an italic one alone is neutral already)
                // before sentence punctuation, as operandBefore takes one before.
                const uint32_t end = start != UINT32_MAX && last == b && b > start ? FirstCp(glyphs[b - 1].text) : 0;
                if (end == '=' || end == '<' || end == '>' || end == '+' || end == 0x2212 || end == '/' ||
                    (end >= 0x80 && IsInfixSymbol(end))) {
                    uint32_t letter = UINT32_MAX;
                    bool operand = true, punctuation = false;
                    for (uint32_t i = b; i < e && operand; ++i) {
                        const InlineGlyph& g = glyphs[i];
                        const uint32_t c = FirstCp(g.text);
                        if (g.note || !g.glyph || (g.glyph->flags & (kGlyphImage | kGlyphInvisible))) operand = false;
                        else if (letter != UINT32_MAX && (c == '.' || c == ',' || c == ';' || c == ':')) punctuation = true;
                        else if (punctuation) operand = false;
                        else if (g.script || c == 0x2032 || c == '\'') continue;
                        else if (letter != UINT32_MAX || !IsAsciiLetter(c)) operand = false;
                        else letter = i;
                    }
                    const uint32_t c = letter != UINT32_MAX ? FirstCp(glyphs[letter].text) : 0;
                    if (operand && letter != UINT32_MAX &&
                        ((glyphs[letter].glyph->flags & kGlyphBold) || (c != 'a' && c != 'A' && c != 'I'))) {
                        last = e;
                        continue;
                    }
                }
                close();
                continue;
            }
            size_t ahead = w + 1;
            bool mathAhead = false;
            while (ahead < words && ahead - w < 8) {
                bool s = false, t = false;
                for (uint32_t i = wordStart[ahead]; i < wordStart[ahead + 1]; ++i) {
                    s = s || cls[i] == kClassStrong;
                    t = t || cls[i] == kClassText;
                }
                if (s) {
                    mathAhead = cls[wordStart[ahead]] != kClassText;
                    break;
                }
                if (t) break;
                ++ahead;
            }
            bool op = false;
            for (uint32_t i = b; i < e; ++i) {
                const uint32_t c = FirstCp(glyphs[i].text);
                op = op || c == '=' || c == '+' || c == '<' || c == '>' || c == 0x2212 || c == '/' || c == '*';
            }
            if (mathAhead) {
                if (start == UINT32_MAX) start = operandBefore(w);
                last = e;
            } else if (start != UINT32_MAX && neutral && (op || last == b)) {
                // "x = 2": an operator and the numbers after it; anything without letters after a
                // formula that is not done ("[0," before "1]").
                bool digits = true;
                for (uint32_t i = b; i < e; ++i) {
                    const uint32_t c = FirstCp(glyphs[i].text);
                    digits = digits && ((c >= '0' && c <= '9') || c == '.' || c == ',' || c == ')' || c == '(');
                }
                int depth = 0;
                for (uint32_t i = start; i < last; ++i) {
                    const uint32_t c = FirstCp(glyphs[i].text);
                    depth += c == '(' || c == '[' || c == '{' ? 1 : c == ')' || c == ']' || c == '}' ? -1 : 0;
                }
                const uint32_t end = last > start ? FirstCp(glyphs[last - 1].text) : 0;
                // A run that ends in an operator or a relation ("x ∈", "f : X →") wants the operand after it.
                const bool unfinished = depth > 0 || end == ',' || end == '=' || end == '+' || end == '-' || end == 0x2212 ||
                                        end == '(' || end == '[' || end == '<' || end == '>' || end == '/' ||
                                        (end >= 0x80 && IsInfixSymbol(end));
                if (op || digits || unfinished) last = e;
                else close();
            } else {
                close();
            }
            continue;
        }
        // A word with math: its segments between text letters.
        uint32_t i = b;
        while (i < e) {
            if (cls[i] == kClassText) {
                close();
                ++i;
                continue;
            }
            uint32_t s = i;
            bool segStrong = false;
            while (i < e && cls[i] != kClassText) segStrong = segStrong || cls[i] == kClassStrong, ++i;
            if (!segStrong) {
                // Neutral glyphs beside text letters ("2nd", "(see"): text, unless they go on a run.
                if (start != UINT32_MAX && s == b && last == b) last = i;
                close();
                continue;
            }
            if (start == UINT32_MAX || !(s == b && last == b)) {
                close();
                start = s == b ? operandBefore(w) : s;
            }
            last = i;
            if (i < e) close();
        }
        // The run goes on into the next word only if it reached this word's end.
        if (start != UINT32_MAX && last != e) close();
        if (start != UINT32_MAX && w + 1 < words) last = e;
        // `last == wordStart[w + 1]` lets the next word continue the run.
        if (start != UINT32_MAX) last = wordStart[w + 1];
    }
    close();
}

void KeepNumbersText(const std::vector<InlineGlyph>& glyphs, std::vector<uint32_t>& run) {
    const uint32_t n = static_cast<uint32_t>(glyphs.size());
    for (uint32_t k = 0; k < n; ++k) {
        const uint32_t to = run[k];
        if (to == 0 || to > n) continue;
        bool number = true, digit = false;
        for (uint32_t i = k; i < to && number; ++i) {
            number = !glyphs[i].script;
            const std::string_view t = glyphs[i].text;
            for (size_t at = 0; at < t.size() && number;) {
                uint32_t cp = static_cast<unsigned char>(t[at]);
                size_t length = 1;
                if (cp >= 0x80 && !Utf8::Decode(t, at, cp, length)) cp = 0, length = 1;
                at += length;
                // Digits as text or as mathematical alphanumerics (bold, sans-serif and the like).
                const bool isDigit = (cp >= '0' && cp <= '9') || (cp >= 0x1D7CE && cp <= 0x1D7FF);
                digit = digit || isDigit;
                number = isDigit || cp == '.' || cp == ',' || cp == '+' || cp == '-' || cp == '%' || cp == ' ' ||
                         cp == 0x2212 || cp == 0xB1 || cp == 0x2213 || cp == 0xA0 || (cp >= 0x2002 && cp <= 0x200A) ||
                         cp == 0x202F;
            }
        }
        // A sign alone between numbers (FindInlineFormulas's $\pm$ of "0.85 ± 0.06") is the number's.
        const auto digitAt = [&](uint32_t i) {
            const uint32_t cp = i < n ? FirstCp(glyphs[i].text) : 0;
            return cp >= '0' && cp <= '9';
        };
        digit = digit || (k > 0 && digitAt(k - 1) && digitAt(to));
        if (number && digit) run[k] = 0;
    }
}

namespace {

// Facts of one ordered line for display formulas.
struct LineFacts {
    float u0 = 0, u1 = 0, bottom = 0, top = 0, size = 0;
    uint32_t glyphs = 0, math = 0, words = 0;
    bool usable = false, number = false;
};

void FactsOf(const PageData& page, const Line& line, LineFacts& f) {
    f = LineFacts();
    if (line.dir != 0 || line.count == 0 || (line.flags & (kLineAnchor | kLineTable | kLineTableCell | kLineInvisible | kLineRemoved)))
        return;
    f.usable = true;
    f.u0 = line.u0, f.u1 = line.u1, f.size = line.size;
    f.bottom = INFINITY, f.top = -INFINITY;
    // The equation number test reads the text of a line of 3 to 10 glyphs ("(12)", "(2.3a)"): its
    // bytes streamed as they come, the first '(' and the second a digit, those between letters,
    // digits or periods, the last ')'. `prev` is the byte before the one read (-1 before the first).
    uint32_t bytes = 0;
    int prev = -1;
    bool number = true;
    for (uint32_t k = 0; k < line.count; ++k) {
        const Glyph& g = page.glyphs[page.lineGlyphs[line.first + k]];
        if (g.flags & (kGlyphSpace | kGlyphInvisible | kGlyphDropped)) continue;
        const std::string_view t = page.GlyphText(g);
        const uint8_t font = g.font < page.fontMath.size() ? (page.fontMath[g.font] & kMathFontClass) : 0;
        f.glyphs++;
        if (f.glyphs <= 10 && number)
            for (const char ch : t) {
                const unsigned char c = static_cast<unsigned char>(ch);
                if (bytes == 0) number = c == '(';
                else if (bytes == 1) number = c >= '0' && c <= '9';
                else number = (prev >= '0' && prev <= '9') || (prev >= 'a' && prev <= 'z') || (prev >= 'A' && prev <= 'Z') || prev == '.';
                prev = c, ++bytes;
                if (!number) break;
            }
        f.bottom = Fmin(f.bottom, g.v - 0.25f * g.size);
        f.top = Fmax(f.top, g.v + 0.72f * g.size);
        if (ClassOf(font, g.flags, t, false) == kClassStrong || (!t.empty() && t[0] == '=')) f.math++;
    }
    // Words of text: MarkDisplayFormulas reads them only of a line with math or of 3 glyphs or
    // fewer (else 0 stays). Of a line of more glyphs it reads only whether it is a candidate (no
    // word, one with 5 math glyphs or more, two with 8 or more): the count stops at `enough`, the
    // fewest words that make it none. A spacing accent (TeX's \hat, set before or after the glyph
    // under it) neither ends a word nor counts in one: a word break before it holds for the glyph
    // after it only when a space stood before it or that glyph starts a word gap (kWordGap) past
    // the ink before the accent ("‖ˆS" reads as ‖S, "Given ˆS" as two words).
    if (f.math > 0 || f.glyphs <= 3) {
        const uint32_t enough = f.glyphs <= 3 ? UINT32_MAX : f.math >= 8 ? 3 : f.math >= 5 ? 2 : 1;
        uint32_t wordLetters = 0;
        bool textWord = true;
        // The word's first 8 bytes and its length (counted on to 16 and past by the last glyph, as
        // a string of it would be): a function word has 2 to 6, all in the buffer.
        char word[8] = {};
        size_t wordSize = 0;
        const auto endWord = [&]() {
            if (wordLetters >= 2 && textWord && !(wordSize <= 6 && IsFunctionWord(std::string_view(word, wordSize)))) f.words++;
            wordLetters = 0, textWord = true;
            wordSize = 0;
        };
        bool accentBreak = false, spaceSeen = false;  // since the ink before
        float inkU1 = -INFINITY;                      // the right end of the ink before
        for (uint32_t k = 0; k < line.count && f.words < enough; ++k) {
            const Glyph& g = page.glyphs[page.lineGlyphs[line.first + k]];
            if (g.flags & (kGlyphInvisible | kGlyphDropped)) continue;
            if (g.flags & kGlyphSpace) {
                spaceSeen = true;
                continue;
            }
            const std::string_view t = page.GlyphText(g);
            const uint32_t cp = FirstCp(t);
            if (cp >= 0xA8 && !IsCombining(cp) && !AccentOf(cp).empty() && t.size() == 2) {
                accentBreak = accentBreak || (k > 0 && (g.flags & kGlyphSpaceBefore));
                continue;
            }
            if (k > 0 && ((g.flags & kGlyphSpaceBefore) || (accentBreak && (spaceSeen || g.u0 - inkU1 > kWordGap * g.size))))
                endWord();
            accentBreak = spaceSeen = false;
            inkU1 = g.u1;
            const uint8_t font = g.font < page.fontMath.size() ? (page.fontMath[g.font] & kMathFontClass) : 0;
            if (IsLetterCp(cp)) {
                wordLetters++;
                if (font != static_cast<uint8_t>(MathFont::None)) textWord = false;
                if (wordSize < 16)
                    for (const char ch : t) {
                        if (wordSize < sizeof(word)) word[wordSize] = ch;
                        ++wordSize;
                    }
            } else if (cp != '-' && cp != 0x2019 && cp != '\'') {
                endWord();
            }
        }
        endWord();
    }
    if (f.glyphs == 0) {
        f.usable = false;
        return;
    }
    f.number = f.glyphs >= 3 && f.glyphs <= 10 && number && bytes >= 2 && prev == ')';
}

} // namespace

int MarkDisplayFormulas(PageData& page) {
    const size_t n = page.order.size();
    if (n == 0 || n > 20000) return 0;
    std::vector<LineFacts> facts(n);
    bool any = false;
    for (size_t i = 0; i < n; ++i) {
        FactsOf(page, page.lines[page.order[i]], facts[i]);
        any = any || (facts[i].usable && facts[i].math > 0);
    }
    if (!any) return 0;
    const auto candidate = [&](size_t i) {
        const LineFacts& f = facts[i];
        return f.usable && f.math >= 1 && (f.words == 0 || (f.words <= 2 && f.math >= 3 * f.words + 2));
    };
    // A line indented from the lines before and after it by `indent` sizes or more. Lines of a few
    // math glyphs close above or below it (an operator's limits, a script set on a line of its
    // own) are passed over: they belong to the formula, not to the text around it.
    const auto limitsOf = [&](size_t j, size_t i) {
        const LineFacts &f = facts[j], &s = facts[i];
        return f.usable && f.glyphs <= 3 && f.words == 0 && f.math > 0 && f.top > s.bottom - 0.6f * s.size &&
               f.bottom < s.top + 0.6f * s.size;
    };
    const auto setOff = [&](size_t i, float indent) {
        bool seen = false;
        for (const bool up : {true, false}) {
            size_t j = up ? i - 1 : i + 1;
            for (int skipped = 0; j < n && limitsOf(j, i) && skipped < 8; ++skipped) j = up ? j - 1 : j + 1;
            if (j >= n || !facts[j].usable) continue;
            if (facts[i].u0 < facts[j].u0 + indent * facts[i].size) return false;
            seen = true;
        }
        return seen;
    };
    std::vector<int32_t> region(n, -1);
    std::vector<std::vector<uint32_t>> regions;
    uint64_t budget = uint64_t(1) << 22;
    for (size_t seed = 0; seed < n; ++seed) {
        if (region[seed] >= 0 || !candidate(seed)) continue;
        // A formula with a word or two ("and", "for all") seeds a display only when set apart: well
        // indented, as TeX centres one (a paragraph's first line is indented less), or indented at
        // all when it is mostly math.
        const LineFacts& sf = facts[seed];
        if (sf.words > 0 && !setOff(seed, 2.5f) && !(sf.math >= 6 * sf.words + 6 && setOff(seed, 0.5f))) continue;
        std::vector<uint32_t> members{static_cast<uint32_t>(seed)};
        region[seed] = static_cast<int32_t>(regions.size());
        LineFacts box = facts[seed];
        float em = box.size;
        bool grown = true;
        while (grown && members.size() < kMaxFormulaLines && budget > n) {
            grown = false;
            budget -= n;
            for (size_t i = 0; i < n && members.size() < kMaxFormulaLines; ++i) {
                if (region[i] >= 0 || !facts[i].usable) continue;
                const LineFacts& f = facts[i];
                em = Fmax(em, Fmin(f.size, 2 * box.size));
                const bool tiny = f.glyphs <= 3 && f.words == 0;
                const bool beside = f.top > box.bottom && f.bottom < box.top;  // on a row of the formula
                bool join = false;
                if (f.number) {
                    const float cy = (f.bottom + f.top) / 2;
                    join = cy >= box.bottom && cy <= box.top && f.u0 > box.u1;
                } else if (candidate(i) && f.words == 0) {
                    join = f.top > box.bottom - 0.6f * em && f.bottom < box.top + 0.6f * em && f.u1 > box.u0 - 1.5f * em &&
                           f.u0 < box.u1 + 1.5f * em;
                } else if (tiny) {
                    join = f.top > box.bottom - 0.3f * em && f.bottom < box.top + 0.3f * em && f.u1 > box.u0 - 0.5f * em &&
                           f.u0 < box.u1 + 0.5f * em;
                } else if (candidate(i)) {
                    // Words ("for all", "if") only beside a row of the formula.
                    join = beside && f.u1 > box.u0 - 3 * em && f.u0 < box.u1 + 3 * em;
                }
                // A join past kMaxFormulaGlyphs would fail the whole display: the next starts here.
                if (!join || box.glyphs + f.glyphs > kMaxFormulaGlyphs) continue;
                region[i] = static_cast<int32_t>(regions.size());
                members.push_back(static_cast<uint32_t>(i));
                box.u0 = Fmin(box.u0, f.u0), box.u1 = Fmax(box.u1, f.u1);
                box.bottom = Fmin(box.bottom, f.bottom), box.top = Fmax(box.top, f.top);
                box.math += f.math, box.glyphs += f.glyphs;
                grown = true;
            }
        }
        // One line alone is a display only when set off from the text around it: indented from
        // the lines before and after it in reading order (a seed with words was tested above).
        bool keep = box.math >= 2;
        if (keep && members.size() == 1) {
            const LineFacts& f = facts[seed];
            bool indented = true;
            for (const size_t j : {seed - 1, seed + 1}) {
                if (f.words > 0 || j >= n || !facts[j].usable) continue;
                if (f.u0 < facts[j].u0 + 1.0f * f.size) indented = false;
            }
            keep = indented && f.glyphs >= 3;
        }
        if (!keep) {
            for (uint32_t m : members) region[m] = -2;  // looked at: not a display formula
            region[seed] = -2;
            continue;
        }
        std::sort(members.begin(), members.end());
        regions.push_back(std::move(members));
    }
    for (int32_t& r : region)
        if (r == -2) r = -1;
    if (regions.empty()) return 0;
    // One line per formula, where its first line was in reading order.
    std::vector<uint32_t> order;
    order.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        if (region[i] < 0) {
            order.push_back(page.order[i]);
            continue;
        }
        const std::vector<uint32_t>& members = regions[static_cast<size_t>(region[i])];
        if (members[0] != i) continue;
        Line merged;
        merged.first = static_cast<uint32_t>(page.lineGlyphs.size());
        merged.flags = kLineFormula;
        merged.u0 = INFINITY, merged.u1 = -INFINITY, merged.vb = INFINITY, merged.vt = -INFINITY;
        uint32_t most = 0;
        for (uint32_t m : members) {
            const Line& l = page.lines[page.order[m]];
            for (uint32_t k = 0; k < l.count; ++k) {
                const uint32_t gi = page.lineGlyphs[l.first + k];
                if (k == 0 && merged.count > 0) page.glyphs[gi].flags |= kGlyphSpaceBefore;
                page.lineGlyphs.push_back(gi);
            }
            merged.count += l.count;
            merged.chars += l.chars;
            merged.u0 = Fmin(merged.u0, l.u0), merged.u1 = Fmax(merged.u1, l.u1);
            merged.vb = Fmin(merged.vb, l.vb), merged.vt = Fmax(merged.vt, l.vt);
            if (l.count > most) most = l.count, merged.baseline = l.baseline, merged.size = l.size;
        }
        order.push_back(static_cast<uint32_t>(page.lines.size()));
        page.lines.push_back(merged);
    }
    page.order.swap(order);
    return static_cast<int>(regions.size());
}

} // namespace RayoPdf::Layout
