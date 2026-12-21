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
    // (space, .notdef without outline, out of range).
    bool outline(uint32_t gid, OutlineSink& sink) const;

    struct Impl;
private:
    std::unique_ptr<Impl> impl_;
    bool valid_ = false;
    bool isCff_ = false;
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

}  // namespace starfont
