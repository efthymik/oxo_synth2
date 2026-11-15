#include "LinuxCanvas.hpp"

#include <algorithm>
#include <cmath>

namespace oxo {

namespace {
constexpr double kPi = 3.14159265358979323846;

// The gradient of a vertical fill, as a linear pattern: row 0 = `top`,
// the last row = `bottom` (cairo's pixel centres fall between the stops).
cairo_pattern_t *verticalPattern(double y0, double y1, uint32_t top, uint32_t bottom) {
    cairo_pattern_t *pattern = cairo_pattern_create_linear(0, y0, 0, y1);
    cairo_pattern_add_color_stop_rgb(pattern, 0.0, colourRed(top) / 255.0, colourGreen(top) / 255.0,
                                     colourBlue(top) / 255.0);
    cairo_pattern_add_color_stop_rgb(pattern, 1.0, colourRed(bottom) / 255.0, colourGreen(bottom) / 255.0,
                                     colourBlue(bottom) / 255.0);
    cairo_pattern_set_extend(pattern, CAIRO_EXTEND_PAD);
    return pattern;
}
} // namespace

Canvas::~Canvas() {
    if (cr_) cairo_destroy(cr_);
}

void Canvas::setTarget(cairo_surface_t *target, double scale) {
    if (cr_) {
        cairo_destroy(cr_);
        cr_ = nullptr;
    }
    target_ = target;
    scale_ = scale > 0 ? scale : 1.0;
    if (!target_) return;
    cr_ = cairo_create(target_);
    if (cairo_status(cr_) != CAIRO_STATUS_SUCCESS) {
        cairo_destroy(cr_);
        cr_ = nullptr;
    }
}

double Canvas::pixelSizeFor(float designSize) const { return pixelSizeForScale(designSize, scale_); }

void Canvas::addRoundedPath(double x, double y, double w, double h, double radius) {
    if (w <= 0 || h <= 0) return;
    const double r = std::min(radius, std::min(w, h) * 0.5);
    if (r <= 0.0) {
        cairo_rectangle(cr_, x, y, w, h);
        return;
    }
    cairo_new_sub_path(cr_);
    cairo_arc(cr_, x + w - r, y + r, r, -kPi / 2, 0);
    cairo_arc(cr_, x + w - r, y + h - r, r, 0, kPi / 2);
    cairo_arc(cr_, x + r, y + h - r, r, kPi / 2, kPi);
    cairo_arc(cr_, x + r, y + r, r, kPi, 3 * kPi / 2);
    cairo_close_path(cr_);
}

void Canvas::strokeLine(double x1, double y1, double x2, double y2, double width, bool aa) {
    cairo_save(cr_);
    if (!aa) cairo_set_antialias(cr_, CAIRO_ANTIALIAS_NONE);
    cairo_set_line_width(cr_, width);
    cairo_set_line_cap(cr_, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr_, CAIRO_LINE_JOIN_ROUND);
    cairo_new_path(cr_);
    cairo_move_to(cr_, x1, y1);
    cairo_line_to(cr_, x2, y2);
    cairo_stroke(cr_);
    cairo_restore(cr_);
}

void Canvas::fillRect(float x, float y, float w, float h) {
    if (!cr_ || w <= 0 || h <= 0) return;
    setSourceRgba(cr_, colour_, alpha_);
    cairo_new_path(cr_);
    cairo_rectangle(cr_, deviceX(x), deviceY(y), deviceSize(w), deviceSize(h));
    cairo_fill(cr_);
}

void Canvas::fillRect(uint32_t rgb, float x, float y, float w, float h) {
    if (!cr_ || w <= 0 || h <= 0) return;
    setSourceRgba(cr_, rgb);
    cairo_new_path(cr_);
    cairo_rectangle(cr_, deviceX(x), deviceY(y), deviceSize(w), deviceSize(h));
    cairo_fill(cr_);
}

// Four exact fills rather than a stroked path: a 1 px border stays 1 px at
// every zoom level (no half-pixel blur), as it did before.
void Canvas::rectOutline(uint32_t rgb, float x, float y, float w, float h, float width) {
    if (!cr_ || w <= 0 || h <= 0) return;
    const int px = deviceX(x), py = deviceY(y), pw = std::max(1, deviceSize(w)), ph = std::max(1, deviceSize(h));
    const int t = std::max(1, deviceSize(width));
    setSourceRgba(cr_, rgb);
    cairo_new_path(cr_);
    cairo_rectangle(cr_, px, py, pw, t);
    cairo_rectangle(cr_, px, py + ph - t, pw, t);
    cairo_rectangle(cr_, px, py, t, ph);
    cairo_rectangle(cr_, px + pw - t, py, t, ph);
    cairo_fill(cr_);
}

void Canvas::roundedFill(uint32_t rgb, float x, float y, float w, float h, float radius) {
    if (!cr_ || w <= 0 || h <= 0) return;
    cairo_new_path(cr_);
    addRoundedPath(deviceX(x), deviceY(y), deviceSize(w), deviceSize(h), double(deviceSize(radius)));
    setSourceRgba(cr_, rgb);
    cairo_fill(cr_);
}

void Canvas::roundedFillAt(float x, float y, float w, float h, float radius) {
    if (!cr_) return;
    cairo_new_path(cr_);
    addRoundedPath(deviceX(x), deviceY(y), deviceSize(w), deviceSize(h), double(deviceSize(radius)));
    setSourceRgba(cr_, colour_, alpha_);
    cairo_fill(cr_);
}

void Canvas::roundedGradient(uint32_t top, uint32_t bottom, float x, float y, float w, float h, float radius) {
    if (!cr_ || w <= 0 || h <= 0) return;
    const double px = deviceX(x), py = deviceY(y), pw = deviceSize(w), ph = deviceSize(h);
    if (pw <= 0 || ph <= 0) return;
    cairo_new_path(cr_);
    addRoundedPath(px, py, pw, ph, double(deviceSize(radius)));
    cairo_pattern_t *pattern = verticalPattern(py, py + std::max(1.0, ph - 1), top, bottom);
    cairo_set_source(cr_, pattern);
    cairo_fill(cr_);
    cairo_pattern_destroy(pattern);
}

// The ring band is the area between two nested rounded rects, filled as one
// even-odd path: exact, no corner notches, works over any background and
// with alpha, and anti-aliased at the corners.
void Canvas::roundedRing(uint32_t rgb, float x, float y, float w, float h, float radius, float width, double alpha) {
    if (!cr_ || w <= 0 || h <= 0) return;
    const double px = deviceX(x), py = deviceY(y), pw = deviceSize(w), ph = deviceSize(h);
    if (pw <= 0 || ph <= 0) return;
    const double t = std::max(1, deviceSize(width));
    const double r = std::max(0, deviceSize(radius));
    cairo_new_path(cr_);
    addRoundedPath(px, py, pw, ph, r);
    if (pw - 2 * t > 0 && ph - 2 * t > 0) addRoundedPath(px + t, py + t, pw - 2 * t, ph - 2 * t, std::max(0.0, r - t));
    cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_EVEN_ODD);
    setSourceRgba(cr_, rgb, alpha);
    cairo_fill(cr_);
    cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_WINDING);
}

void Canvas::linearGradient(uint32_t top, uint32_t bottom, float x, float y, float w, float h) {
    if (!cr_ || w <= 0 || h <= 0) return;
    const double px = deviceX(x), py = deviceY(y), pw = std::max(1, deviceSize(w)), ph = std::max(1, deviceSize(h));
    cairo_new_path(cr_);
    cairo_rectangle(cr_, px, py, pw, ph);
    cairo_pattern_t *pattern = verticalPattern(py, py + std::max(1.0, ph - 1), top, bottom);
    cairo_set_source(cr_, pattern);
    cairo_fill(cr_);
    cairo_pattern_destroy(pattern);
}

void Canvas::radialGradient(uint32_t inner, uint32_t outer, float cx, float cy, float radius, float innerCx,
                            float innerCy) {
    if (!cr_ || radius <= 0) return;
    const double centreX = deviceX(cx), centreY = deviceY(cy);
    const double r = double(deviceSize(radius));
    if (r <= 0) return;
    const double brightX = deviceX(innerCx), brightY = deviceY(innerCy);
    // The highlight's gradient runs to the far side of the disc, so the disc
    // is fully covered (the SwiftUI knob face).
    const double far = std::max(1.0, r + std::hypot(brightX - centreX, brightY - centreY));
    cairo_save(cr_);
    cairo_new_path(cr_);
    cairo_arc(cr_, centreX, centreY, r, 0, 2 * kPi);
    cairo_clip(cr_);
    cairo_pattern_t *pattern = cairo_pattern_create_radial(brightX, brightY, 0, brightX, brightY, far);
    // PAD: the far rim of the disc sits exactly on the gradient's end, and a
    // rounding error must not leave a transparent pixel there.
    cairo_pattern_set_extend(pattern, CAIRO_EXTEND_PAD);
    cairo_pattern_add_color_stop_rgb(pattern, 0.0, colourRed(inner) / 255.0, colourGreen(inner) / 255.0,
                                     colourBlue(inner) / 255.0);
    cairo_pattern_add_color_stop_rgb(pattern, 1.0, colourRed(outer) / 255.0, colourGreen(outer) / 255.0,
                                     colourBlue(outer) / 255.0);
    cairo_set_source(cr_, pattern);
    cairo_paint_with_alpha(cr_, alpha_);
    cairo_pattern_destroy(pattern);
    cairo_restore(cr_);
}

void Canvas::line(uint32_t rgb, float x1, float y1, float x2, float y2, bool aa) {
    if (!cr_) return;
    setSourceRgba(cr_, rgb);
    strokeLine(deviceX(x1), deviceY(y1), deviceX(x2), deviceY(y2), 1.0, aa);
}

void Canvas::lineAt(float x1, float y1, float x2, float y2, bool aa) {
    if (!cr_) return;
    setSourceRgba(cr_, colour_, alpha_);
    strokeLine(deviceX(x1), deviceY(y1), deviceX(x2), deviceY(y2), 1.0, aa);
}

void Canvas::thickLine(uint32_t rgb, float x1, float y1, float x2, float y2, float width) {
    if (!cr_) return;
    setSourceRgba(cr_, rgb);
    strokeLine(deviceX(x1), deviceY(y1), deviceX(x2), deviceY(y2), std::max(1, deviceSize(width)), true);
}

void Canvas::circle(uint32_t rgb, float cx, float cy, float radius) {
    if (!cr_ || radius <= 0) return;
    const double r = deviceSize(radius);
    if (r <= 0) return;
    setSourceRgba(cr_, rgb);
    cairo_new_path(cr_);
    cairo_arc(cr_, deviceX(cx), deviceY(cy), r, 0, 2 * kPi);
    cairo_fill(cr_);
}

void Canvas::circleAt(float cx, float cy, float radius) {
    if (!cr_ || radius <= 0) return;
    const double r = deviceSize(radius);
    if (r <= 0) return;
    setSourceRgba(cr_, colour_, alpha_);
    cairo_new_path(cr_);
    cairo_arc(cr_, deviceX(cx), deviceY(cy), r, 0, 2 * kPi);
    cairo_fill(cr_);
}

void Canvas::ringAt(float cx, float cy, float radius) {
    if (!cr_ || radius <= 0) return;
    const double r = deviceSize(radius);
    if (r <= 0) return;
    setSourceRgba(cr_, colour_, alpha_);
    cairo_new_path(cr_);
    cairo_arc(cr_, deviceX(cx), deviceY(cy), r, 0, 2 * kPi);
    cairo_set_line_width(cr_, 1.0);
    cairo_stroke(cr_);
}

void Canvas::ring(uint32_t rgb, float cx, float cy, float radius) {
    if (!cr_ || radius <= 0) return;
    const double r = deviceSize(radius);
    if (r <= 0) return;
    setSourceRgba(cr_, rgb);
    cairo_new_path(cr_);
    cairo_arc(cr_, deviceX(cx), deviceY(cy), r, 0, 2 * kPi);
    cairo_set_line_width(cr_, 1.0);
    cairo_stroke(cr_);
}

// Radians, counter-clockwise (cairo's convention).
void Canvas::arc(uint32_t rgb, float cx, float cy, float radius, float a0, float a1) {
    if (!cr_ || radius <= 0) return;
    const double r = deviceSize(radius);
    if (r <= 0) return;
    setSourceRgba(cr_, rgb);
    cairo_new_path(cr_);
    cairo_arc(cr_, deviceX(cx), deviceY(cy), r, a0, a1);
    cairo_set_line_width(cr_, 1.0);
    cairo_stroke(cr_);
}

void Canvas::bezier(uint32_t rgb, float x0, float y0, float cx, float cy, float x1, float y1) {
    if (!cr_) return;
    setSourceRgba(cr_, rgb);
    // The panel's curve is QUADRATIC (one control point); cairo only draws
    // cubics, so the control points are the standard 2/3 conversion.
    const double ax = deviceX(x0), ay = deviceY(y0);
    const double bx = deviceX(cx), by = deviceY(cy);
    const double ex = deviceX(x1), ey = deviceY(y1);
    const double c1x = ax + 2.0 / 3.0 * (bx - ax), c1y = ay + 2.0 / 3.0 * (by - ay);
    const double c2x = ex + 2.0 / 3.0 * (bx - ex), c2y = ey + 2.0 / 3.0 * (by - ey);
    cairo_save(cr_);
    cairo_set_line_width(cr_, 1.0);
    cairo_set_line_cap(cr_, CAIRO_LINE_CAP_ROUND);
    cairo_new_path(cr_);
    cairo_move_to(cr_, ax, ay);
    cairo_curve_to(cr_, c1x, c1y, c2x, c2y, ex, ey);
    cairo_stroke(cr_);
    cairo_restore(cr_);
}

double Canvas::textWidth(const std::string &utf8, float size, bool mono, bool bold) const {
    if (!target_) return 0;
    return text::measure(utf8, pixelSizeFor(size), mono, bold).width / std::max(1.0, scale_);
}

void Canvas::text(const std::string &utf8, float x, float y, float w, float h, float size, uint32_t rgb, bool bold,
                  bool centred, bool mono) {
    if (!cr_ || utf8.empty() || w <= 2.f || h <= 1.f) return;
    const double pixelSize = pixelSizeFor(size);
    const double boxLeft = x * scale_, boxTop = y * scale_, boxWidth = w * scale_, boxHeight = h * scale_;
    std::string shown = utf8;
    text::Extents extents = text::measure(shown, pixelSize, mono, bold);
    if (extents.width > boxWidth - 2 * scale_) {
        // Long text is ellipsized: the longest prefix that fits plus U+2026.
        static const std::string ellipsis = "\xE2\x80\xA6";
        const double dots = text::measure(ellipsis, pixelSize, mono, bold).width;
        if (dots > boxWidth) return;
        size_t low = 0, high = utf8.size();
        while (low < high) {
            const size_t mid = low + (high - low + 1) / 2;
            size_t cut = mid;
            while (cut > 0 && (static_cast<unsigned char>(utf8[cut]) & 0xC0) == 0x80) --cut;
            if (text::measure(utf8.substr(0, cut) + ellipsis, pixelSize, mono, bold).width <= boxWidth - 2 * scale_)
                low = mid;
            else
                high = cut ? cut - 1 : 0;
        }
        size_t cut = low;
        while (cut > 0 && (static_cast<unsigned char>(utf8[cut]) & 0xC0) == 0x80) --cut;
        shown = utf8.substr(0, cut) + ellipsis;
        extents = text::measure(shown, pixelSize, mono, bold);
    }
    const double left = centred ? boxLeft + (boxWidth - extents.width) * 0.5 : boxLeft + scale_;
    const double baseline = boxTop + (boxHeight - (extents.ascent + extents.descent)) * 0.5 + extents.ascent;
    text::draw(cr_, shown, left, baseline, pixelSize, mono, bold, rgb, 1.0);
}

} // namespace oxo
