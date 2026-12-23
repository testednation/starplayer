#pragma once
// WicFont.h - dependency-free TrueType/OpenType font engine for StarPlayer.
//
// Pure C++17 (windows.h is used only inside WicFont.cpp under _WIN32 for
// system-font discovery; the parser/shaper themselves are platform-free and
// unit-testable on Linux).
//
// Supported:
//   * SFNT containers: TTF (glyf simple + composite), OTF (CFF Type2
//     charstrings, incl. CID-keyed FDArray/FDSelect), TTC collections,
//     and bare CFF (PDF /FontFile3 /Type1C) programs.
//   * WOFF (zlib tables, own inflate) and WOFF2 containers, incl. the
//     transformed glyf/loca (triplet points, composite/bbox/instruction
//     streams, overlap-simple bitmap) and transformed hmtx tables.
//     WOFF2's Brotli stream is decoded through a dynamically loaded
//     Brotli decoder (see woff2BrotliAvailable below): the bundled
//     FFmpeg DLLs do not export Brotli symbols, so on Windows a
//     brotlidec.dll / libbrotlidec.dll beside the executable (or
//     STARPLAYER_BROTLI_DLL) is required; on Linux libbrotlidec.so.1
//     is dlopen()ed. Without it WOFF2 loads fail cleanly.
//   * CFF2 (variable fonts at the default instance: blend/vsindex with
//     zero deltas, FDArray/FDSelect incl. format 4, no charset).
//   * Color glyphs: COLR v0 layers + CPAL palettes (colorLayers()),
//     and sbix / CBDT+CBLC embedded-PNG bitmap glyphs (bitmapGlyph()).
//     COLR v1 paint graphs and SVG-in-OpenType are not supported;
//     outline() flattens COLR v0 layers into one silhouette so plain
//     outline callers still draw the glyph.
//   * cmap formats 0/4/6/12, hmtx/hhea/maxp/head, name table, post format 2
//     glyph names, kern table (format 0).
//   * OpenType layout (basic): GPOS 'kern' PairPos (format 1 + class-based
//     format 2), GSUB 'liga' ligatures, GSUB 'init'/'medi'/'fina' single
//     substitutions for Arabic joining.
//   * Shaping: cluster segmentation, combining marks (zero advance),
//     basic bidi visual ordering (strong LTR/RTL + European/Arabic numbers,
//     neutrals), Arabic joining-form selection (GSUB when present, else
//     Arabic Presentation Forms-B codepoints when the font has them).
//   * System font discovery: Windows Fonts directory + registry Fonts key
//     (best effort), Linux /usr/share/fonts + ~/.fonts, and the
//     STARPLAYER_FONT_DIR / STARPLAYER_FONT_FILE environment overrides.
//
// Outlines are reported in font design units, y-up, origin at the glyph
// origin on the baseline. Callers scale by fontSize / unitsPerEm and flip y
// for screen space. The built-in stroke font in WicSvgPdf.cpp remains the
// fallback when no real font can be found.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace starfont {

// Sink for glyph outlines (design units, y-up).
struct OutlineSink {
    virtual ~OutlineSink() = default;
    virtual void moveTo(double x, double y) = 0;
    virtual void lineTo(double x, double y) = 0;
    virtual void quadTo(double cx, double cy, double x, double y) = 0;
    virtual void cubicTo(double c1x, double c1y, double c2x, double c2y,
                         double x, double y) = 0;
    virtual void closePath() = 0;
};

// RGBA color (CPAL palette entry / bitmap pixel), straight alpha.
struct Rgba {
    uint8_t r = 0, g = 0, b = 0, a = 255;
};
// One COLR v0 layer: draw outline(gid) filled with `color`.
// paletteIndex 0xFFFF means "use the current text/foreground color"
// (useForeground is then true and `color` is opaque black).
struct ColorLayer {
    uint32_t gid = 0;
    int paletteIndex = 0xFFFF;
    Rgba color;
    bool useForeground = true;
};
// Decoded sbix/CBDT bitmap glyph, RGBA8 row-major top-to-bottom.
// left/top are the bitmap's top-left corner in design units (y-up,
// origin at the glyph origin on the baseline); width/height in pixels
// at `ppem`. Scale pixels to design units by unitsPerEm()/ppem.
struct BitmapGlyph {
    int width = 0, height = 0;
    int ppem = 0;
    double left = 0, top = 0;  // design units
    std::vector<uint8_t> rgba;  // width*height*4
};

class Font {
public:
    Font();
    ~Font();
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    // Load from memory (copies the bytes). faceIndex selects a TTC face.
    // Also accepts a bare CFF program (no SFNT wrapper, no cmap).
    bool loadFromMemory(const uint8_t* data, size_t size, int faceIndex = 0);
    bool loadFromFile(const std::string& path, int faceIndex = 0);

    bool valid() const { return valid_; }
    const std::string& familyName() const { return family_; }
    const std::string& subfamilyName() const { return subfamily_; }
    const std::string& fullName() const { return fullName_; }
    const std::string& sourcePath() const { return sourcePath_; }
    bool bold() const { return bold_; }
    bool italic() const { return italic_; }
    int unitsPerEm() const { return unitsPerEm_; }
    int ascent() const { return ascent_; }    // design units, y-up
    int descent() const { return descent_; }  // negative
    int numGlyphs() const { return numGlyphs_; }
    bool isCff() const { return isCff_; }
    bool isCff2() const { return isCff2_; }
    // Container the font was loaded from: "sfnt", "ttc", "woff",
    // "woff2", or "cff" (bare CFF program).
    const std::string& container() const { return container_; }
    bool hasColorLayers() const;   // COLR v0 base-glyph records present
    bool hasBitmapGlyphs() const;  // sbix or CBDT strikes present
    int paletteCount() const;      // CPAL palettes (0 = no CPAL)
    int paletteEntryCount() const; // colors per CPAL palette

    // Unicode codepoint -> glyph id (0 = .notdef / unmapped).
    uint32_t glyphId(uint32_t codepoint) const;
    bool hasCodepoint(uint32_t codepoint) const { return glyphId(codepoint) != 0; }
    // PostScript glyph name -> glyph id (post fmt2 / CFF charset), 0 if none.
    uint32_t glyphIdByName(const std::string& name) const;
    std::string glyphName(uint32_t gid) const;

    // Advance width in design units.
    double advance(uint32_t gid) const;
    // Kerning adjustment in design units (negative = tighter), from the
    // kern table and/or GPOS 'kern'. 0 when the pair is not kerned.
    double kern(uint32_t gidLeft, uint32_t gidRight) const;

    // Emit the glyph outline. Returns false for empty/unknown glyphs
    // (space, .notdef without outline, out of range). For a COLR v0
    // color glyph this emits every layer outline concatenated (one
    // silhouette); use colorLayers() for the colored rendering.
    bool outline(uint32_t gid, OutlineSink& sink) const;

    // COLR v0 layers for `gid` in paint order (back to front), colors
    // resolved from CPAL palette `palette` (clamped to range). Returns
    // false when the glyph has no COLR v0 record (draw outline() /
    // bitmapGlyph() instead). Coordinator wiring: for each layer, build
    // the path from outline(layer.gid) at the glyph position and fill
    // with layer.useForeground ? textColor : layer.color.
    bool colorLayers(uint32_t gid, std::vector<ColorLayer>& out,
                     int palette = 0) const;
    // Single CPAL color; false when palette/index is out of range.
    bool paletteColor(int palette, int index, Rgba& out) const;
    // sbix/CBDT bitmap for `gid`, choosing the strike closest to
    // targetPpem (largest strike when targetPpem <= 0). Only embedded
    // PNG strikes are decoded. Returns false when none exists.
    bool bitmapGlyph(uint32_t gid, int targetPpem, BitmapGlyph& out) const;

    struct Impl;
private:
    std::unique_ptr<Impl> impl_;
    bool valid_ = false;
    bool isCff_ = false;
    bool isCff2_ = false;
    std::string container_ = "sfnt";
    bool bold_ = false;
    bool italic_ = false;
    int unitsPerEm_ = 1000;
    int ascent_ = 800;
    int descent_ = -200;
    int numGlyphs_ = 0;
    std::string family_, subfamily_, fullName_, sourcePath_;
    friend struct FontAccess;
};

// One shaped glyph, in visual (left-to-right drawing) order.
struct ShapedGlyph {
    uint32_t gid = 0;
    uint32_t codepoint = 0;   // first codepoint of the cluster (logical)
    double xAdvance = 0;      // design units
    double xOffset = 0;       // design units (combining-mark positioning)
    double yOffset = 0;
    int cluster = 0;          // index into the input codepoint array
    bool rtl = false;         // glyph belongs to a right-to-left run
    int joinForm = 0;         // Arabic: 0 isolated/none, 1 initial, 2 medial, 3 final
};

// Shape UTF-32 text. Applies, in order: Arabic joining-form selection,
// GSUB ligatures (Latin 'liga'), combining-mark zero advance, kerning
// (folded into xAdvance of the left glyph), and basic bidi reordering so
// the result is in visual order. `baseRtl` sets the paragraph direction
// when the text has no strong character (default: first strong wins).
std::vector<ShapedGlyph> shape(const Font& font,
                               const std::vector<uint32_t>& codepoints,
                               bool baseRtl = false);
std::vector<ShapedGlyph> shapeUtf8(const Font& font, const std::string& utf8,
                                   bool baseRtl = false);

// Total advance of shaped text in design units.
double shapedWidth(const std::vector<ShapedGlyph>& glyphs);

// Unicode helpers (also used by the self-test).
std::vector<uint32_t> utf8ToUtf32(const std::string& s);
std::string utf32ToUtf8(const std::vector<uint32_t>& cps);
bool isCombiningMark(uint32_t cp);
bool isStrongRtl(uint32_t cp);
bool isStrongLtr(uint32_t cp);
// Visual-order codepoints for a logical-order string (bidi only, no font).
std::vector<uint32_t> bidiVisualOrder(const std::vector<uint32_t>& logical,
                                      bool baseRtl = false);

// System font discovery. familyHint is a CSS-like family list
// ("Arial, Helvetica, sans-serif"); generic families (sans-serif, serif,
// monospace, cursive, fantasy) map to platform defaults. Results are
// cached process-wide. Returns nullptr when nothing usable is found.
std::shared_ptr<Font> findSystemFont(const std::string& familyHint,
                                     bool bold = false, bool italic = false);
// Any usable system font (for last-resort text rendering / self-tests).
std::shared_ptr<Font> findAnyFont();
// Register an in-memory font (e.g. SVG @font-face data URI) under a family
// name so findSystemFont() can return it.
void registerFontData(const std::string& family, const uint8_t* data, size_t size);
// Paths searched for system fonts (for diagnostics / self-test reports).
std::vector<std::string> fontSearchDirs();
// True when a Brotli decoder could be dynamically loaded, i.e. WOFF2
// fonts can be opened. Windows: brotlidec.dll / libbrotlidec.dll next
// to the executable or on the DLL search path, avformat-63.dll exports
// (future-proofing; current bundled FFmpeg exports none), or the path
// in STARPLAYER_BROTLI_DLL. Linux: libbrotlidec.so.1 via dlopen.
bool woff2BrotliAvailable();

}  // namespace starfont
