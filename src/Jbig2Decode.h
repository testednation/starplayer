// Jbig2Decode.h -- native JBIG2 (ITU-T T.88) decoder subset for PDF
// JBIG2Decode images. Bundled FFmpeg has no JBIG2 decoder, so StarPlayer
// decodes these itself.
//
// Supported (arithmetic-coded paths, the common OCR/Acrobat/jbig2enc
// output): page information, generic regions (templates 0-3, TPGDON),
// symbol dictionaries (direct + refinement/aggregation, retained
// contexts, export flags), text regions (strips, reference corners,
// transposed, refinement instances template 0/1), pattern dictionaries,
// halftone regions (Gray-coded bitplanes, skip mask), generic refinement
// regions (TPGRON), intermediate regions, end of page/stripe/file,
// JBIG2Globals streams, standalone sequential file header.
//
// Not supported (reported via error string, image skipped by caller):
// Huffman-coded symbol dictionaries / text regions, MMR-coded generic /
// pattern / halftone data, EXTTEMPLATE generic regions, random-access
// standalone files, custom Huffman table segments (only needed by the
// Huffman paths above).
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
