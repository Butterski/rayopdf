// SPDX-License-Identifier: Apache-2.0
#include "layout/colour.h"

namespace RayoPdf::Layout {

ColourFamily ClassifyColourSpace(const Document& doc, const PdfValue& resources, std::string_view name) {
    if (name == "DeviceGray" || name == "G" || name == "CalGray") return ColourFamily::Gray;
    if (name == "DeviceRGB" || name == "RGB" || name == "CalRGB") return ColourFamily::Rgb;
    if (name == "DeviceCMYK" || name == "CMYK") return ColourFamily::Cmyk;
    if (name == "Pattern") return ColourFamily::Pattern;
    const PdfValue& space = doc.Get(doc.Get(resources, "ColorSpace"), name);
    const PdfSpan<PdfValue> items = space.Array();
    const std::string_view family = items.size() > 0 ? doc.Resolve(items[0]).Name() : space.Name();
    if (family == "ICCBased" && items.size() > 1) {
        const int64_t n = doc.Get(items[1], "N").Int(1);
        return n == 1 ? ColourFamily::Gray : n == 3 ? ColourFamily::Rgb : n == 4 ? ColourFamily::Cmyk : ColourFamily::Other;
    }
    if (family == "DeviceGray" || family == "CalGray") return ColourFamily::Gray;
    if (family == "DeviceRGB" || family == "CalRGB") return ColourFamily::Rgb;
    if (family == "DeviceCMYK") return ColourFamily::Cmyk;
    if (family == "Lab") return ColourFamily::Lab;
    if (family == "Separation" || family == "DeviceN") return ColourFamily::Separation;
    if (family == "Indexed") return ColourFamily::Indexed;
    if (family == "Pattern") return ColourFamily::Pattern;
    return ColourFamily::Other;
}

uint8_t Luminance(double r, double g, double b) {
    const double v = (77 * r + 150 * g + 29 * b) / 256 * 255;
    return static_cast<uint8_t>(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5);
}

uint8_t ColourOf(const double* v, int n, int components, bool separation) {
    const auto unit = [](double x) { return x < 0 ? 0.0 : x > 1 ? 1.0 : x; };
    if (separation && n >= 1) return Luminance(1 - unit(v[0]), 1 - unit(v[0]), 1 - unit(v[0]));
    if (components == 3 && n >= 3) return Luminance(unit(v[0]), unit(v[1]), unit(v[2]));
    if (components == 4 && n >= 4) {
        const double k = unit(v[3]);
        return Luminance((1 - unit(v[0])) * (1 - k), (1 - unit(v[1])) * (1 - k), (1 - unit(v[2])) * (1 - k));
    }
    if (n >= 1) return Luminance(unit(v[0]), unit(v[0]), unit(v[0]));
    return 0;
}

void RgbOf(const double* v, int n, int components, bool separation, uint8_t out[3]) {
    const auto unit = [](double x) { return x < 0 ? 0.0 : x > 1 ? 1.0 : x; };
    const auto byte = [](double x) { return static_cast<uint8_t>(x * 255 + 0.5); };
    double r = 0, g = 0, b = 0;
    if (separation && n >= 1) {
        r = g = b = 1 - unit(v[0]);
    } else if (components == 3 && n >= 3) {
        r = unit(v[0]), g = unit(v[1]), b = unit(v[2]);
    } else if (components == 4 && n >= 4) {
        const double k = unit(v[3]);
        r = (1 - unit(v[0])) * (1 - k), g = (1 - unit(v[1])) * (1 - k), b = (1 - unit(v[2])) * (1 - k);
    } else if (n >= 1) {
        r = g = b = unit(v[0]);
    }
    out[0] = byte(r), out[1] = byte(g), out[2] = byte(b);
}

} // namespace RayoPdf::Layout
