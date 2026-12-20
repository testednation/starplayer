#pragma once
// WicSvgPdf.h - dependency-free SVG / SVGZ / PDF / EPS rasterizer for StarPlayer.
//
// Pure C++17. No COM, no FFmpeg, no windows.h, no zlib: DEFLATE/gzip
// decompression, CRC32 and Adler32 are implemented in WicSvgPdf.cpp, so this
// translation unit links standalone on every toolchain (incl. mingw without
// a libz import library).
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

// Number of pages, or -1 when the document is unsupported (encrypted,
// object streams required, no page tree) with `err` explaining why.
int StarPdfPageCount(const uint8_t* d, size_t n, std::string& err);

// reqW/reqH: requested output size in pixels. 0 means "intrinsic" (SVG
// viewBox/width/height, PDF MediaBox at 72dpi, EPS BoundingBox at 72dpi,
// defaulting to 512px wide). If exactly one is 0 the other is scaled to
// preserve aspect. Each dimension is capped at 8192.
bool StarRenderSvg(const uint8_t* d, size_t n, int reqW, int reqH, StarRasterImage& out);
bool StarRenderPdfPage(const uint8_t* d, size_t n, int page, int reqW, int reqH, StarRasterImage& out);
bool StarRenderEps(const uint8_t* d, size_t n, int reqW, int reqH, StarRasterImage& out);
