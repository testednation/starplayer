#pragma once
// WicMetadataEmbed.h - dependency-free metadata extract/embed for StarPlayer.
//
// Pure C++17, no COM / FFmpeg / windows.h / zlib (DEFLATE + CRC32 are
// implemented in WicMetadataEmbed.cpp).
//
// Blobs are stored in their canonical standalone forms:
//   exif          - raw TIFF stream (starts "II*\0" or "MM\0*"), as found
//                   after the JPEG "Exif\0\0" header / in PNG eXIf / WebP EXIF
//   xmp           - XMP packet XML (UTF-8)
//   icc           - raw ICC profile bytes
//   thumbnailJpeg - embedded JPEG thumbnail when present (TIFF IFD1 / EXIF IFD1)
//   tags          - friendly key/value view (Make, Model, DateTime, Artist,
//                   Copyright, Software, ImageDescription, Orientation,
//                   Title, Author, Description, GPSLatitude, GPSLongitude, ...)
//
// StarEmbedMetadata inserts or replaces metadata in an already-encoded image
// in place. Supported formats: "jpeg" (also "jpg"), "png", "webp", "tiff"
// (also "tif"), "gif". If `exif` is empty but `tags` is not, a minimal EXIF
// blob is built from the tags; likewise an XMP packet is built from tags when
// `xmp` is empty. On failure the buffer is left unmodified and `err` says why
// (we never knowingly corrupt the file).

#include <cstddef>
#include <cstdint>
#include <string>
#include <map>
#include <vector>

struct StarMetadataBlobs {
    std::vector<uint8_t> exif;
    std::vector<uint8_t> xmp;
    std::vector<uint8_t> icc;
    std::vector<uint8_t> thumbnailJpeg;
    std::map<std::string, std::string> tags;
};

// Sniff JPEG / PNG / WebP / TIFF / GIF and extract whatever metadata exists.
// Returns false only when the format is not recognized at all; a recognized
// image with no metadata returns true with empty blobs.
bool StarExtractMetadata(const uint8_t* d, size_t n, StarMetadataBlobs& out);

// Insert/replace metadata in `encoded` (format = "jpeg"/"png"/"webp"/"tiff"/"gif").
// GIF has no standard EXIF/ICC container: XMP and comment are embedded, and
// the call fails honestly if EXIF/ICC are the only things to embed.
bool StarEmbedMetadata(const std::string& format, std::vector<uint8_t>& encoded,
                       const StarMetadataBlobs& blobs, std::string& err);

// Build a minimal little-endian EXIF (TIFF) blob from friendly tags.
// Returns empty when no tag maps to an EXIF field.
std::vector<uint8_t> StarBuildExifBlob(const std::map<std::string, std::string>& tags);

// Build an XMP packet (xpacket) from friendly tags.
std::string StarBuildXmpPacket(const std::map<std::string, std::string>& tags);
