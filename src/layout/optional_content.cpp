// SPDX-License-Identifier: Apache-2.0
#include "layout/optional_content.h"

#include <algorithm>

namespace RayoPdf::Layout {

namespace {

// The object numbers of the references in `array` (resolved when indirect), sorted.
void ReadGroups(const Document& document, const PdfValue& array, std::vector<uint32_t>& out) {
    for (const PdfValue& item : document.Resolve(array).Array()) {
        if (out.size() >= kMaxOptionalContentGroups) break;
        if (item.IsRef()) out.push_back(item.refNum);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

bool Has(const std::vector<uint32_t>& sorted, uint32_t num) {
    return std::binary_search(sorted.begin(), sorted.end(), num);
}

// Whether the group `value` names is on (a direct dictionary is).
bool GroupOn(const OptionalContent& oc, const PdfValue& value) {
    if (!value.IsRef()) return true;
    return oc.baseOff ? Has(oc.on, value.refNum) : !Has(oc.off, value.refNum);
}

bool IsGroup(const Document& document, const PdfValue& resolved) {
    return resolved.IsDict() && document.Get(resolved, "Type").IsName("OCG");
}

// A visibility expression; `valid` turns false when it is malformed (it is then visible).
bool Evaluate(const OptionalContent& oc, const Document& document, const PdfValue& expression, int depth, bool& valid) {
    const PdfSpan<PdfValue> items = expression.Array();
    if (depth > kMaxOptionalContentDepth || items.size() < 2 || items.size() > kMaxOptionalContentOperands + 1) {
        valid = false;
        return true;
    }
    const auto operand = [&](const PdfValue& item) {
        const PdfValue& resolved = document.Resolve(item);
        if (resolved.IsArray()) return Evaluate(oc, document, resolved, depth + 1, valid);
        if (IsGroup(document, resolved)) return GroupOn(oc, item);
        valid = false;
        return true;
    };
    const PdfValue& op = document.Resolve(items[0]);
    if (op.IsName("Not")) {
        if (items.size() != 2) {
            valid = false;
            return true;
        }
        return !operand(items[1]);
    }
    const bool all = op.IsName("And");
    if (!all && !op.IsName("Or")) {
        valid = false;
        return true;
    }
    bool result = all;
    for (size_t i = 1; i < items.size(); ++i) {
        const bool on = operand(items[i]);
        result = all ? result && on : result || on;
    }
    return result;
}

} // namespace

OptionalContent ReadOptionalContent(const Document& document) {
    OptionalContent oc;
    const PdfValue& config = document.Get(document.Get(document.Catalog(), "OCProperties"), "D");
    if (!config.IsDict()) return oc;
    oc.present = true;
    oc.baseOff = document.Get(config, "BaseState").IsName("OFF");
    if (const PdfValue* on = config.Find("ON")) ReadGroups(document, *on, oc.on);
    if (const PdfValue* off = config.Find("OFF")) ReadGroups(document, *off, oc.off);
    return oc;
}

bool OptionalContent::Visible(const Document& document, const PdfValue& value, int depth) const {
    if (!present) return true;
    const PdfValue& dict = document.Resolve(value);
    if (!dict.IsDict()) return true;
    const PdfValue& type = document.Get(dict, "Type");
    if (type.IsName("OCG")) return GroupOn(*this, value);
    if (!type.IsName("OCMD")) return true;
    const PdfValue& expression = document.Get(dict, "VE");
    if (expression.IsArray()) {
        bool valid = true;
        const bool visible = Evaluate(*this, document, expression, depth + 1, valid);
        return !valid || visible;
    }
    const PdfValue* groups = dict.Find("OCGs");
    if (!groups) return true;
    const PdfValue& resolved = document.Resolve(*groups);
    const PdfSpan<PdfValue> list = resolved.IsArray() ? resolved.Array() : PdfSpan<PdfValue>(groups, 1);
    size_t count = 0, on = 0;
    for (const PdfValue& item : list) {
        if (count >= kMaxOptionalContentOperands) break;
        if (!IsGroup(document, document.Resolve(item))) continue;
        count++;
        if (GroupOn(*this, item)) on++;
    }
    if (count == 0) return true;
    const PdfValue& policy = document.Get(dict, "P");
    if (policy.IsName("AllOn")) return on == count;
    if (policy.IsName("AnyOff")) return on < count;
    if (policy.IsName("AllOff")) return on == 0;
    return on > 0;  // AnyOn
}

} // namespace RayoPdf::Layout
