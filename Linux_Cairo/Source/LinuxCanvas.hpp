#pragma once

// The panel's drawing surface: cairo behind a small API in design
// coordinates.
//
// cairo is the system library the upstream Linux editor (Linux_Build/,
// DesktopEditor on LinuxGdiplus.hpp) draws through too, so both Linux panels
// need the same runtime: xcb for the window, cairo for the pixels, fontconfig
// for the faces. Nothing is vendored.
//
// This class adds what the panel needs on top of cairo: the design -> device
// scale, the panel's shape helpers (rounded faces, rings, gradients, LEDs),
// and text through LinuxText. Drawing happens in device pixels (the design
// coordinate is rounded once, as before), so axis-aligned fills stay exact
// and the look of the panel does not move with the zoom.
//
// Colours are 0xRRGGBB like the themes.

#include "LinuxText.hpp"

#include <cairo/cairo.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace oxo {

inline int colourRed(uint32_t v) { return int((v >> 16) & 0xFF); }
inline int colourGreen(uint32_t v) { return int((v >> 8) & 0xFF); }
inline int colourBlue(uint32_t v) { return int(v & 0xFF); }

// The current source colour of a cairo context, from a theme colour.
inline void setSourceRgba(cairo_t *cr, uint32_t rgb, double alpha = 1.0) {
    cairo_set_source_rgba(cr, colourRed(rgb) / 255.0, colourGreen(rgb) / 255.0, colourBlue(rgb) / 255.0, alpha);
}

// Text size rule: below 13 px the font is drawn at 1.08x, never smaller than
// 10.8, so small labels stay legible.
inline double designFontSize(float size) {
    return size < 13.f ? std::max(10.8, double(size) * 1.08) : double(size);
}
// The device pixel size a design size becomes at `scale`.
inline double pixelSizeForScale(float designSize, double scale) {
    return std::max(1.0, std::floor(designFontSize(designSize) * scale + 0.5));
}

class Canvas {
public:
    Canvas() = default;
    explicit Canvas(cairo_surface_t *target, double scale = 1.0) { setTarget(target, scale); }
    ~Canvas();
    Canvas(const Canvas &) = delete;
    Canvas &operator=(const Canvas &) = delete;

    // The surface stays owned by the caller (the editor's static / back
    // buffers); the Canvas owns the cairo context drawn through.
    void setTarget(cairo_surface_t *target, double scale);
    cairo_surface_t *target() const { return target_; }
    cairo_t *context() const { return cr_; }
    double scale() const { return scale_; }
    bool valid() const { return cr_ != nullptr; }

    void setColor(uint32_t rgb, double alpha = 1.0) {
        colour_ = rgb;
        alpha_ = alpha;
    }

    void fillRect(float x, float y, float w, float h);
    void fillRect(uint32_t rgb, float x, float y, float w, float h);
    void rectOutline(uint32_t rgb, float x, float y, float w, float h, float width = 1);
    void roundedFill(uint32_t rgb, float x, float y, float w, float h, float radius);
    // A vertical gradient inside a rounded rect.
    void roundedGradient(uint32_t top, uint32_t bottom, float x, float y, float w, float h, float radius);
    // A rounded outline of `width` design pixels, drawn INSIDE the box.
    void roundedRing(uint32_t rgb, float x, float y, float w, float h, float radius, float width = 1,
                     double alpha = 1.0);
    void linearGradient(uint32_t top, uint32_t bottom, float x, float y, float w, float h);
    // A radial gradient whose bright centre can sit off the knob's centre
    // (the SwiftUI knob highlight), clipped to the disc.
    void radialGradient(uint32_t inner, uint32_t outer, float cx, float cy, float radius, float innerCx, float innerCy);
    void line(uint32_t rgb, float x1, float y1, float x2, float y2, bool aa = true);
    // With the current colour and alpha (faint grid lines).
    void lineAt(float x1, float y1, float x2, float y2, bool aa = true);
    void thickLine(uint32_t rgb, float x1, float y1, float x2, float y2, float width);
    void circle(uint32_t rgb, float cx, float cy, float radius);
    // The current colour (setColor), for the LED helpers.
    void circleAt(float cx, float cy, float radius);
    void ringAt(float cx, float cy, float radius);
    void roundedFillAt(float x, float y, float w, float h, float radius);
    void ring(uint32_t rgb, float cx, float cy, float radius);
    void arc(uint32_t rgb, float cx, float cy, float radius, float a0, float a1);
    void bezier(uint32_t rgb, float x0, float y0, float cx, float cy, float x1, float y1);
    // Text in design coordinates (`size` is the design pixel size; the panel's
    // rule for small sizes is applied here).
    void text(const std::string &utf8, float x, float y, float w, float h, float size, uint32_t rgb,
              bool bold = false, bool centred = false, bool mono = false);
    double textWidth(const std::string &utf8, float size, bool mono, bool bold = true) const;

private:
    int deviceX(float x) const { return int(x * scale_ + 0.5); }
    int deviceY(float y) const { return int(y * scale_ + 0.5); }
    int deviceSize(float v) const { return int(v * scale_ + 0.5); }
    double pixelSizeFor(float designSize) const;
    // A rounded-rect subpath in device pixels (the current path is kept).
    void addRoundedPath(double x, double y, double w, double h, double radius);
    // A stroked 1-device-pixel line.
    void strokeLine(double x1, double y1, double x2, double y2, double width, bool aa);

    cairo_surface_t *target_ = nullptr;
    cairo_t *cr_ = nullptr;
    double scale_ = 1.0;
    uint32_t colour_ = 0;
    double alpha_ = 1.0;
};

} // namespace oxo
