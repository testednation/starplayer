// Jbig2Decode.h -- native JBIG2 (ITU-T T.88) decoder subset for PDF
// JBIG2Decode images. Bundled FFmpeg has no JBIG2 decoder, so StarPlayer
// decodes these itself.
//
// Supported: page information, generic regions (templates 0-3, TPGDON,
// EXTTEMPLATE 12-AT template 0, MMR), symbol dictionaries (arithmetic
// direct + refinement/aggregation with retained contexts and export
// flags; Huffman with MMR/uncompressed collective bitmaps and Huffman
// refinement/aggregation), text regions (arithmetic and Huffman, strips,
// reference corners, transposed, refinement instances template 0/1,
// run-coded symbol ID table), pattern dictionaries (arithmetic + MMR),
// halftone regions (Gray-coded bitplanes, arithmetic + MMR, skip mask),
// generic refinement regions (TPGRON), standard Huffman tables B.1-B.15
// and custom Huffman table segments (type 53), intermediate regions,
// end of page/stripe/file, JBIG2Globals streams, standalone sequential
// file header.
//
// Not supported (reported via error string, image skipped by caller):
// random-access standalone files.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct StarJbig2Image {
    int width = 0;
    int height = 0;
    // Row-major, one byte per pixel: 1 = black, 0 = white (JBIG2 sense).
    std::vector<uint8_t> bits;
    std::string error; // set when decoding failed / unsupported feature
};

// Decode a JBIG2 segment stream (PDF-embedded form). `globals` may be
// null/empty. expectedWidth/Height are the PDF image dictionary size,
// used only as a sanity hint / fallback page size; pass 0 if unknown.
// Returns true and fills width/height/bits on success.
bool StarDecodeJbig2(const uint8_t* data, size_t size,
                     const uint8_t* globals, size_t globalsSize,
                     int expectedWidth, int expectedHeight,
                     StarJbig2Image& out);
