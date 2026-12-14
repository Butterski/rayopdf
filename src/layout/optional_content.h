// SPDX-License-Identifier: Apache-2.0
// Optional content that is off (ISO 32000-1 §8.11, --hidden-text): the default configuration of
// the catalog's /OCProperties (/D), read once per document in HiddenTextMode::Drop. The
// interpreter (layout/interpreter.h) asks it whether the group or membership dictionary of a
// marked-content sequence (BDC /OC), a Form or image XObject's /OC or an annotation's /OC is
// visible; what is not is left out as a hidden layer (layout/hidden.h, HiddenReason::Layer).
//
// A group (an indirect dictionary of /Type /OCG) is visible unless it is in /OFF when /BaseState is
// /ON or /Unchanged (the default), or not in /ON when /BaseState is /OFF. A membership dictionary
// (/Type /OCMD) uses its visibility expression /VE when it has one ([/And ...], [/Or ...] and
// [/Not e] of groups and expressions, kMaxOptionalContentDepth deep, kMaxOptionalContentOperands
// operands each; anything malformed is visible), else its /OCGs (one group or an array) under its
// policy /P: /AllOn, /AnyOn (the default), /AnyOff or /AllOff; one without groups is visible. Any
// other value, a direct group dictionary included, is visible.
//
// Bounded: kMaxOptionalContentGroups object numbers in each of /ON and /OFF (those past it are
// read as absent).
#pragma once

#include "pdf/document.h"

#include <cstdint>
#include <vector>

namespace RayoPdf::Layout {

constexpr size_t kMaxOptionalContentGroups = 4096;
constexpr int kMaxOptionalContentDepth = 16;
constexpr size_t kMaxOptionalContentOperands = 64;

struct OptionalContent {
    bool present = false;  // the catalog has /OCProperties with a /D dictionary
    bool baseOff = false;  // /BaseState /OFF
    std::vector<uint32_t> on, off;  // object numbers of /ON and /OFF, sorted

    // Whether `value` (unresolved: a reference names its group) is visible.
    bool Visible(const Document& document, const PdfValue& value, int depth = 0) const;
};

OptionalContent ReadOptionalContent(const Document& document);

} // namespace RayoPdf::Layout
