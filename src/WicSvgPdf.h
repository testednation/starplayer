#pragma once
// WicSvgPdf.h - SVG / SVGZ / PDF / EPS rasterizer for StarPlayer.
//
// Pure C++17, no COM, no windows.h, no zlib: DEFLATE/gzip decompression,
// CRC32/Adler32, MD5/SHA-2/RC4/AES (PDF Standard security handler R2-R6),
// PNG/GIF/BMP decoding and the TTF/OTF font engine (WicFont) are implemented
// in-tree. FFmpeg libavcodec/libswscale are used when their headers are on
// the include path (DCTDecode/JPXDecode/CCITTFaxDecode PDF images and JPEG
// SVG <image>); without them those images are skipped with a warning and
// everything else still links standalone.
//
// v2.9.0: real font rendering (system + embedded + @font-face, shaping with
// bidi/Arabic joining), PDF xref streams + object streams, encrypted PDFs
// Color fonts (COLR v0/CPAL layers, sbix/CBDT bitmap glyphs) paint in
// their own colors in SVG, PDF and EPS text; foreground COLR layers and
// plain outlines use the current fill. WOFF/WOFF2/CFF2 fonts load through
// WicFont (WOFF2 needs brotlidec.dll beside the exe, see deps/brotli).
// (RC4/AES-128/AES-256), DCT/JPX/CCITT images, Type3 fonts, tiling +
// shading patterns, SVG filters/markers/patterns/<image>/mask.
//
// Output is always top-down BGRA (blue, green, red, alpha byte order) with
// straight (non-premultiplied) alpha. SVG/EPS render on a transparent
// background; PDF pages render on opaque white, like a printed page.
//
// On success, StarRasterImage::error may still contain non-fatal warnings
// (e.g. a PDF image using DCTDecode/JPEG that was skipped). On failure it
// contains the reason and width/height/bgra are cleared.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct StarRasterImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;  // width*height*4 bytes, top-down
    std::string error;          // fatal reason on failure, warnings on success
};

// Sniffers. StarIsSvg also returns true for .svgz? No: gzip data is reported
// by StarIsSvgz only, so callers can distinguish. StarRenderSvg accepts both.
bool StarIsSvg(const uint8_t* d, size_t n);
bool StarIsSvgz(const uint8_t* d, size_t n);
bool StarIsPdf(const uint8_t* d, size_t n);

// Number of pages, or -1 when the document is unsupported (encrypted with
// an unknown password, no page tree) with `err` explaining why.
int StarPdfPageCount(const uint8_t* d, size_t n, std::string& err);

// reqW/reqH: requested output size in pixels. 0 means "intrinsic" (SVG
// viewBox/width/height, PDF MediaBox at 72dpi, EPS BoundingBox at 72dpi,
// defaulting to 512px wide). If exactly one is 0 the other is scaled to
// preserve aspect. Each dimension is capped at 8192.
bool StarRenderSvg(const uint8_t* d, size_t n, int reqW, int reqH, StarRasterImage& out);
bool StarRenderPdfPage(const uint8_t* d, size_t n, int page, int reqW, int reqH, StarRasterImage& out);
bool StarRenderEps(const uint8_t* d, size_t n, int reqW, int reqH, StarRasterImage& out);

// Process-wide default password for encrypted PDFs (Standard security
// handler R2-R6). Empty/null clears it. When no password is set here, the
// STARPLAYER_PDF_PASSWORD environment variable is consulted. The empty
// password is always tried first (owner-locked files open without one).
void StarSvgPdfSetPassword(const wchar_t* password);

// In-memory self-test for the v2.9.0 feature set: SVG filter primitives,
// <image>/<marker>/<pattern>, PDF object+xref streams, encrypted PDFs
// (R3/R4/R5/R6 generated in-test; correct password renders, wrong fails),
// DCTDecode/JPXDecode/CCITTFaxDecode images, Type3 + tiling/shading
// patterns, real-font rendering vs the stroke font, Hebrew RTL ordering.
// Appends PASS/FAIL/SKIP lines to `report`; returns true when nothing FAILs.
bool StarSvgPdf29SelfTest(std::wstring& report);
