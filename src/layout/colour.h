// SPDX-License-Identifier: Apache-2.0
// The colours of a content stream as the painter (layout/ocr_paint.h) and the interpreter
// (layout/interpreter.h) read them: the family of a colour space, from its name or from the
// page's /ColorSpace resources, and the operands of a colour as a luminance or as red, green and
// blue bytes. Gray, RGB and CMYK convert by the device formulas (CMYK without a profile);
// a separation's tint darkens from white; every other family has no conversion of its own.
#pragma once

#include "pdf/document.h"

#include <cstdint>
#include <string_view>

namespace RayoPdf::Layout {

enum class ColourFamily : uint8_t { Gray, Rgb, Cmyk, Lab, Separation, Pattern, Indexed, Other };

// The family of the colour space `name` of a `cs` or `CS` operator: DeviceGray, G and CalGray are
// Gray, DeviceRGB, RGB and CalRGB Rgb, DeviceCMYK and CMYK Cmyk, Pattern Pattern; any other name
// is looked up in `resources`' /ColorSpace and classified by its family name (an array's first
// item): ICCBased by its /N (1 Gray, 3 Rgb, 4 Cmyk, else Other), DeviceGray and CalGray Gray,
// DeviceRGB and CalRGB Rgb, DeviceCMYK Cmyk, Lab Lab, Separation and DeviceN Separation, Indexed
// Indexed, Pattern Pattern; anything else, a missing entry too, is Other.
ColourFamily ClassifyColourSpace(const Document& doc, const PdfValue& resources, std::string_view name);

// The luminance (0 to 255) of red, green and blue in 0 to 1.
uint8_t Luminance(double r, double g, double b);

// The colour of `n` operands of a colour space with `components` components (1 gray, 3 RGB, 4
// CMYK; a separation's tint darkens) as its luminance.
uint8_t ColourOf(const double* v, int n, int components, bool separation);

// The same colour as red, green and blue bytes.
void RgbOf(const double* v, int n, int components, bool separation, uint8_t out[3]);

} // namespace RayoPdf::Layout
