#pragma once

// Text for the panel: the system font engine, through cairo.
//
// Faces come from fontconfig ("sans-serif" / "monospace", bold), the same
// way every Linux UI picks them; a codepoint the primary face lacks (a
// Japanese patch name, say) is looked up in whatever font fontconfig finds
// for it and drawn with that face. Hinting and subpixel rendering follow the
// X server's Xft resources (RESOURCE_MANAGER): hintstyle none/slight/medium/
// full -> cairo's hint styles, rgba none/rgb/bgr/vrgb/vbgr -> grayscale or
// subpixel antialiasing. Under Wayland (WAYLAND_DISPLAY set) the compositor
// may scale the surface, so grayscale is used there, as GTK does.
//
// cairo is the rasterizer the upstream Linux editor uses too (see
// LinuxCanvas.hpp); the glyph cache cairo keeps in its scaled fonts replaces
// the per-glyph bitmaps this port used to composite itself.

#include <cairo/cairo.h>
#include <xcb/xcb.h>

#include <cstdint>
#include <string>

namespace oxo::text {

// Opens fontconfig / cairo and reads the Xft settings from `connection`
// (may be null: defaults are grayscale + slight hinting). Idempotent.
bool init(xcb_connection_t *connection);

struct Extents {
    double width = 0;   // the advance width, in device pixels
    double ascent = 0;  // of the face, at that size
    double descent = 0;
};

Extents measure(const std::string &utf8, double pixelSize, bool mono, bool bold);

// Draws with the first glyph's origin at (x, baseline) in device pixels of
// `cr` (an untransformed context). Returns the advance width. Control
// characters are never drawn.
double draw(cairo_t *cr, const std::string &utf8, double x, double baseline, double pixelSize, bool mono,
            bool bold, uint32_t rgb, double alpha = 1.0);

// Which hinting / subpixel mode was picked (for the log and the docs).
const char *hintMode();
const char *subpixelMode();

} // namespace oxo::text
