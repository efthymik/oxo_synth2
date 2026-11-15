#include "LinuxText.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <cairo/cairo-ft.h>
#include <fontconfig/fontconfig.h>

namespace oxo::text {

namespace {

// The desktop's Xft settings, as the X server publishes them.
struct Settings {
    enum class Hint { None, Slight, Medium, Full } hint = Hint::Slight;
    enum class Subpixel { None, RGB, BGR, VRGB, VBGR } subpixel = Subpixel::None;
    bool antialias = true;
};

Settings gSettings;
bool gReady = false;
bool gInitialised = false;
std::mutex gMutex;

// Hinting / subpixel for every scaled font cairo creates (the same knobs Xft
// sets on its own font configs).
cairo_font_options_t *gOptions = nullptr;
// Measurement happens on a 1x1 scratch surface: text extents do not need a
// real target.
cairo_surface_t *gScratchSurface = nullptr;
cairo_t *gScratch = nullptr;

struct Face {
    FcPattern *pattern = nullptr;        // owned, kept for the font face's lifetime
    cairo_font_face_t *fontFace = nullptr;
    bool primary = false;                // one of the four base faces
    bool bold = false;
};

// The four base faces, then per-codepoint fallbacks. The panel draws bold
// text (as the mac / Windows panels do) except in the menus and the tooltip,
// which are regular like the native UI they stand in for.
enum : size_t { kSansBold = 0, kSansRegular = 1, kMonoBold = 2, kMonoRegular = 3, kFirstFallback = 4 };
std::vector<Face> gFaces;

size_t primaryFace(bool mono, bool bold) {
    if (mono) return bold ? kMonoBold : kMonoRegular;
    return bold ? kSansBold : kSansRegular;
}

uint32_t codepointAt(const std::string &s, size_t &at) {
    if (at >= s.size()) return 0;
    const auto byte = [&](size_t i) { return static_cast<unsigned char>(s[i]); };
    const unsigned char first = byte(at);
    if (first < 0x80) {
        ++at;
        return first;
    }
    int length = 0;
    uint32_t value = 0;
    if ((first & 0xE0) == 0xC0) {
        length = 2;
        value = first & 0x1F;
    } else if ((first & 0xF0) == 0xE0) {
        length = 3;
        value = first & 0x0F;
    } else if ((first & 0xF8) == 0xF0) {
        length = 4;
        value = first & 0x07;
    } else {
        ++at;
        return 0;
    }
    if (at + size_t(length) > s.size()) {
        at = s.size();
        return 0;
    }
    for (int i = 1; i < length; ++i) {
        const unsigned char b = byte(at + size_t(i));
        if ((b & 0xC0) != 0x80) {
            at += size_t(i);
            return 0;
        }
        value = (value << 6) | (b & 0x3F);
    }
    at += size_t(length);
    return value;
}

bool isControl(uint32_t code) { return code < 0x20 || code == 0x7F || (code >= 0x80 && code <= 0x9F); }

std::string trimmed(std::string text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

// Reads Xft.hintstyle / Xft.rgba / Xft.antialias from RESOURCE_MANAGER.
void readXftSettings(xcb_connection_t *connection) {
    if (!connection) return;
    xcb_screen_iterator_t screens = xcb_setup_roots_iterator(xcb_get_setup(connection));
    if (!screens.rem) return;
    const xcb_window_t root = screens.data->root;
    xcb_get_property_cookie_t cookie =
        xcb_get_property(connection, 0, root, XCB_ATOM_RESOURCE_MANAGER, XCB_ATOM_STRING, 0, 1u << 20);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(connection, cookie, nullptr);
    if (!reply) return;
    const int length = xcb_get_property_value_length(reply);
    std::string text(static_cast<const char *>(xcb_get_property_value(reply)), size_t(std::max(0, length)));
    free(reply);
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = trimmed(line.substr(0, colon));
        const std::string value = trimmed(line.substr(colon + 1));
        if (key == "Xft.hintstyle") {
            if (value == "hintnone") gSettings.hint = Settings::Hint::None;
            else if (value == "hintslight") gSettings.hint = Settings::Hint::Slight;
            else if (value == "hintmedium") gSettings.hint = Settings::Hint::Medium;
            else if (value == "hintfull") gSettings.hint = Settings::Hint::Full;
        } else if (key == "Xft.rgba") {
            if (value == "rgb") gSettings.subpixel = Settings::Subpixel::RGB;
            else if (value == "bgr") gSettings.subpixel = Settings::Subpixel::BGR;
            else if (value == "vrgb") gSettings.subpixel = Settings::Subpixel::VRGB;
            else if (value == "vbgr") gSettings.subpixel = Settings::Subpixel::VBGR;
            else gSettings.subpixel = Settings::Subpixel::None;
        } else if (key == "Xft.antialias") {
            gSettings.antialias = value != "0";
        }
    }
    // Under a Wayland session the compositor may scale the X11 surface
    // (fractional scaling: this desktop reports Xft.dpi 144, i.e. 1.5x), and
    // resampling LCD triplets turns them into colour fringes — measured on
    // such a desktop, grayscale is the sane default there. A plain X11 session
    // honours Xft.rgba exactly as the desktop sets it.
    if (std::getenv("WAYLAND_DISPLAY")) gSettings.subpixel = Settings::Subpixel::None;
}

// The cairo font options that mirror those settings. Hint metrics stay off:
// advances come from the scaled glyphs, not from a grid-fitted integer, so a
// label's width follows the design at every zoom level.
void buildOptions() {
    gOptions = cairo_font_options_create();
    switch (gSettings.hint) {
    case Settings::Hint::None: cairo_font_options_set_hint_style(gOptions, CAIRO_HINT_STYLE_NONE); break;
    case Settings::Hint::Slight: cairo_font_options_set_hint_style(gOptions, CAIRO_HINT_STYLE_SLIGHT); break;
    case Settings::Hint::Medium: cairo_font_options_set_hint_style(gOptions, CAIRO_HINT_STYLE_MEDIUM); break;
    case Settings::Hint::Full: cairo_font_options_set_hint_style(gOptions, CAIRO_HINT_STYLE_FULL); break;
    }
    cairo_font_options_set_hint_metrics(gOptions, CAIRO_HINT_METRICS_OFF);
    if (!gSettings.antialias) {
        cairo_font_options_set_antialias(gOptions, CAIRO_ANTIALIAS_NONE);
        return;
    }
    if (gSettings.subpixel == Settings::Subpixel::None) {
        cairo_font_options_set_antialias(gOptions, CAIRO_ANTIALIAS_GRAY);
        return;
    }
    cairo_font_options_set_antialias(gOptions, CAIRO_ANTIALIAS_SUBPIXEL);
    cairo_subpixel_order_t order = CAIRO_SUBPIXEL_ORDER_RGB;
    switch (gSettings.subpixel) {
    case Settings::Subpixel::RGB: order = CAIRO_SUBPIXEL_ORDER_RGB; break;
    case Settings::Subpixel::BGR: order = CAIRO_SUBPIXEL_ORDER_BGR; break;
    case Settings::Subpixel::VRGB: order = CAIRO_SUBPIXEL_ORDER_VRGB; break;
    case Settings::Subpixel::VBGR: order = CAIRO_SUBPIXEL_ORDER_VBGR; break;
    case Settings::Subpixel::None: break;
    }
    cairo_font_options_set_subpixel_order(gOptions, order);
}

// fontconfig lookup: a family name, or the font that covers `codepoint`.
// Returns a matched pattern the caller owns.
FcPattern *findFont(const char *family, uint32_t codepoint, bool bold) {
    FcPattern *pattern = FcPatternCreate();
    if (!pattern) return nullptr;
    if (family) {
        FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8 *>(family));
        FcPatternAddInteger(pattern, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
        FcPatternAddInteger(pattern, FC_SLANT, FC_SLANT_ROMAN);
    }
    if (codepoint) {
        FcCharSet *set = FcCharSetCreate();
        if (set) {
            FcCharSetAddChar(set, codepoint);
            FcPatternAddCharSet(pattern, FC_CHARSET, set);
            FcCharSetDestroy(set);
        }
    }
    FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult result = FcResultNoMatch;
    FcPattern *match = FcFontMatch(nullptr, pattern, &result);
    FcPatternDestroy(pattern);
    return match;
}

// Takes ownership of `pattern`; the pattern must outlive the font face, so it
// stays in the face table for the life of the process.
bool openFace(FcPattern *pattern, Face &face, bool bold, bool primary) {
    if (!pattern) return false;
    face.pattern = pattern;
    face.bold = bold;
    face.primary = primary;
    face.fontFace = cairo_ft_font_face_create_for_pattern(pattern);
    if (cairo_font_face_status(face.fontFace) != CAIRO_STATUS_SUCCESS) {
        cairo_font_face_destroy(face.fontFace);
        face.fontFace = nullptr;
        return false;
    }
    return true;
}

// Does this face carry the glyph? fontconfig's charset is what the fallback
// search used to ask FreeType. A base face whose pattern carries no charset
// (unusual) is taken to cover everything, so the panel still draws text.
bool covers(const Face &face, uint32_t codepoint) {
    if (!face.pattern) return false;
    FcCharSet *set = nullptr;
    if (FcPatternGetCharSet(face.pattern, FC_CHARSET, 0, &set) != FcResultMatch || !set) return face.primary;
    return FcCharSetHasChar(set, codepoint) != 0;
}

int faceFor(uint32_t codepoint, bool mono, bool bold) {
    const size_t primary = primaryFace(mono, bold);
    if (covers(gFaces[primary], codepoint)) return int(primary);
    // A fallback of the same weight already opened for this codepoint?
    for (size_t i = kFirstFallback; i < gFaces.size(); ++i)
        if (gFaces[i].bold == bold && covers(gFaces[i], codepoint)) return int(i);
    Face face;
    if (!openFace(findFont(nullptr, codepoint, bold), face, bold, false)) return -1;
    gFaces.push_back(std::move(face));
    return int(gFaces.size() - 1);
}

} // namespace

bool init(xcb_connection_t *connection) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (gInitialised) return gReady;
    gInitialised = true;
    readXftSettings(connection);
    if (!FcInit()) {
        std::fprintf(stderr, "Oxo Synth2: fontconfig is unavailable; the panel has no text\n");
        return false;
    }
    buildOptions();
    gScratchSurface = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    if (cairo_surface_status(gScratchSurface) != CAIRO_STATUS_SUCCESS) {
        std::fprintf(stderr, "Oxo Synth2: cairo is unavailable; the panel has no text\n");
        cairo_surface_destroy(gScratchSurface);
        gScratchSurface = nullptr;
        return false;
    }
    gScratch = cairo_create(gScratchSurface);
    gFaces.resize(kFirstFallback);
    openFace(findFont("sans-serif", 0, true), gFaces[kSansBold], true, true);
    openFace(findFont("sans-serif", 0, false), gFaces[kSansRegular], false, true);
    openFace(findFont("monospace", 0, true), gFaces[kMonoBold], true, true);
    openFace(findFont("monospace", 0, false), gFaces[kMonoRegular], false, true);
    // A missing weight borrows the other one rather than losing the text.
    if (!gFaces[kSansRegular].fontFace) gFaces[kSansRegular] = gFaces[kSansBold];
    if (!gFaces[kSansBold].fontFace) gFaces[kSansBold] = gFaces[kSansRegular];
    if (!gFaces[kMonoRegular].fontFace) gFaces[kMonoRegular] = gFaces[kMonoBold];
    if (!gFaces[kMonoBold].fontFace) gFaces[kMonoBold] = gFaces[kMonoRegular];
    if (!gFaces[kSansBold].fontFace && gFaces[kMonoBold].fontFace) gFaces[kSansBold] = gFaces[kMonoBold];
    if (!gFaces[kMonoBold].fontFace && gFaces[kSansBold].fontFace) gFaces[kMonoBold] = gFaces[kSansBold];
    if (!gFaces[kSansRegular].fontFace) gFaces[kSansRegular] = gFaces[kSansBold];
    if (!gFaces[kMonoRegular].fontFace) gFaces[kMonoRegular] = gFaces[kMonoBold];
    gReady = gFaces[kSansBold].fontFace != nullptr;
    if (!gReady) std::fprintf(stderr, "Oxo Synth2: no font found; the panel has no text\n");
    return gReady;
}

Extents measure(const std::string &utf8, double pixelSize, bool mono, bool bold) {
    Extents extents;
    if (!gReady || !gScratch) return extents;
    std::lock_guard<std::mutex> lock(gMutex);
    const double size = std::max(1.0, std::floor(pixelSize + 0.5));
    cairo_set_font_options(gScratch, gOptions);
    cairo_set_font_size(gScratch, size);
    const size_t primary = primaryFace(mono, bold);
    int face = int(primary);
    cairo_set_font_face(gScratch, gFaces[primary].fontFace);
    cairo_font_extents_t metrics{};
    cairo_font_extents(gScratch, &metrics);
    extents.ascent = metrics.ascent;
    extents.descent = metrics.descent;
    size_t at = 0;
    while (at < utf8.size()) {
        const size_t start = at;
        const uint32_t code = codepointAt(utf8, at);
        if (code == 0 || isControl(code)) continue;
        const int index = faceFor(code, mono, bold);
        if (index < 0) {
            extents.width += size * 0.65; // the fallback box
            continue;
        }
        if (index != face) {
            cairo_set_font_face(gScratch, gFaces[size_t(index)].fontFace);
            face = index;
        }
        cairo_text_extents_t glyph{};
        const std::string one = utf8.substr(start, at - start);
        cairo_text_extents(gScratch, one.c_str(), &glyph);
        extents.width += glyph.x_advance;
    }
    return extents;
}

double draw(cairo_t *cr, const std::string &utf8, double x, double baseline, double pixelSize, bool mono,
            bool bold, uint32_t rgb, double alpha) {
    if (!cr || !gReady) return 0;
    std::lock_guard<std::mutex> lock(gMutex);
    const double size = std::max(1.0, std::floor(pixelSize + 0.5));
    const double red = double((rgb >> 16) & 0xFF) / 255.0;
    const double green = double((rgb >> 8) & 0xFF) / 255.0;
    const double blue = double(rgb & 0xFF) / 255.0;
    cairo_save(cr);
    cairo_set_font_options(cr, gOptions);
    cairo_set_font_size(cr, size);
    cairo_set_source_rgba(cr, red, green, blue, alpha);
    double penX = x;
    int face = -1;
    size_t at = 0;
    while (at < utf8.size()) {
        const size_t start = at;
        const uint32_t code = codepointAt(utf8, at);
        if (code == 0 || isControl(code)) continue;
        const int index = faceFor(code, mono, bold);
        if (index < 0) {
            // A hollow box: an uncovered character is visible, never a gap.
            cairo_set_line_width(cr, 1.0);
            cairo_new_path(cr);
            cairo_rectangle(cr, penX + size * 0.08, baseline - size * 0.62, size * 0.5, size * 0.62);
            cairo_stroke(cr);
            penX += size * 0.65;
            continue;
        }
        if (index != face) {
            cairo_set_font_face(cr, gFaces[size_t(index)].fontFace);
            face = index;
        }
        // One glyph at a time, as this panel always drew: the advance is the
        // scaled font's, so measure() and draw() agree exactly.
        const std::string one = utf8.substr(start, at - start);
        cairo_move_to(cr, penX, baseline);
        cairo_show_text(cr, one.c_str());
        double cx = penX, cy = baseline;
        cairo_get_current_point(cr, &cx, &cy);
        penX = cx;
    }
    cairo_restore(cr);
    return penX - x;
}

const char *hintMode() {
    switch (gSettings.hint) {
    case Settings::Hint::None: return "none";
    case Settings::Hint::Slight: return "slight";
    case Settings::Hint::Medium: return "medium";
    case Settings::Hint::Full: return "full";
    }
    return "slight";
}

const char *subpixelMode() {
    if (!gSettings.antialias) return "mono";
    switch (gSettings.subpixel) {
    case Settings::Subpixel::None: return "grayscale";
    case Settings::Subpixel::RGB: return "rgb";
    case Settings::Subpixel::BGR: return "bgr";
    case Settings::Subpixel::VRGB: return "vrgb";
    case Settings::Subpixel::VBGR: return "vbgr";
    }
    return "grayscale";
}

} // namespace oxo::text
