// WicFont.cpp - see WicFont.h. Dependency-free TTF/OTF/TTC/CFF parser,
// basic OpenType layout (GPOS kern, GSUB liga/init/medi/fina), shaping with
// bidi + Arabic joining, and system font discovery.
#include "WicFont.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#if defined(__linux__)
#include <dlfcn.h>  // dlopen libbrotlidec for WOFF2 (glibc >= 2.34: in libc)
#endif
#endif

namespace starfont {
namespace {

// ------------------------------------------------------------------ reader
struct Reader {
    const uint8_t* d = nullptr;
    size_t n = 0;
    bool ok(size_t off, size_t len) const { return off <= n && len <= n - off; }
    uint8_t u8(size_t off) const { return ok(off, 1) ? d[off] : 0; }
    int8_t i8(size_t off) const { return (int8_t)u8(off); }
    uint16_t u16(size_t off) const {
        return ok(off, 2) ? (uint16_t)((d[off] << 8) | d[off + 1]) : 0;
    }
    int16_t i16(size_t off) const { return (int16_t)u16(off); }
    uint32_t u24(size_t off) const {
        return ok(off, 3) ? ((uint32_t)d[off] << 16) | ((uint32_t)d[off + 1] << 8) | d[off + 2] : 0;
    }
    uint32_t u32(size_t off) const {
        return ok(off, 4) ? ((uint32_t)d[off] << 24) | ((uint32_t)d[off + 1] << 16) |
                                ((uint32_t)d[off + 2] << 8) | d[off + 3]
                          : 0;
    }
    int32_t i32(size_t off) const { return (int32_t)u32(off); }
    uint32_t tag(size_t off) const { return u32(off); }
};
uint32_t makeTag(const char* s) {
    return ((uint32_t)(uint8_t)s[0] << 24) | ((uint32_t)(uint8_t)s[1] << 16) |
           ((uint32_t)(uint8_t)s[2] << 8) | (uint8_t)s[3];
}
std::string lowerStr(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string trimStr(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}
// Family comparison key: lowercase alphanumerics only ("DejaVu Sans" == "dejavusans").
std::string familyKey(const std::string& s) {
    std::string out;
    for (char c : s)
        if (std::isalnum((unsigned char)c)) out += (char)std::tolower((unsigned char)c);
    return out;
}

// ------------------------------------------------------- DEFLATE inflate
// Own inflate (WicSvgPdf.cpp has one too, but in its anonymous namespace;
// WOFF tables and PNG bitmap glyphs need it here). RFC 1951 raw + RFC
// 1950 zlib wrapper.
struct BitReader {
    const uint8_t* d = nullptr;
    size_t n = 0, pos = 0;
    uint32_t bitbuf = 0;
    int bitcnt = 0;
    bool fill() {
        while (bitcnt <= 24) {
            if (pos >= n) return bitcnt > 0;
            bitbuf |= (uint32_t)d[pos++] << bitcnt;
            bitcnt += 8;
        }
        return true;
    }
    int bits(int count) {
        if (count == 0) return 0;
        if (!fill() && bitcnt < count) return -1;
        int v = (int)(bitbuf & ((1u << count) - 1));
        bitbuf >>= count;
        bitcnt -= count;
        return v;
    }
    void alignByte() {
        int drop = bitcnt & 7;
        bitbuf >>= drop;
        bitcnt -= drop;
    }
};
struct Huffman {
    uint16_t counts[16] = {};
    std::vector<uint16_t> symbols;
    bool build(const uint8_t* lengths, int n) {
        std::memset(counts, 0, sizeof(counts));
        for (int i = 0; i < n; ++i) {
            if (lengths[i] > 15) return false;
            counts[lengths[i]]++;
        }
        if (counts[0] == n) return false;  // no codes
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left <<= 1;
            left -= counts[len];
            if (left < 0) return false;  // over-subscribed
        }
        uint16_t offs[16] = {};
        for (int len = 1; len < 15; ++len) offs[len + 1] = offs[len] + counts[len];
        symbols.assign(n, 0);
        int total = 0;
        for (int i = 0; i < n; ++i)
            if (lengths[i]) { symbols[offs[lengths[i]]++] = (uint16_t)i; ++total; }
        symbols.resize(total);
        return true;
    }
    int decode(BitReader& br) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            int bit = br.bits(1);
            if (bit < 0) return -1;
            code |= bit;
            int count = counts[len];
            if (code - first < count) return symbols[index + (code - first)];
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        return -1;
    }
};
bool inflateRaw(const uint8_t* d, size_t n, std::vector<uint8_t>& out,
                size_t maxOut = 256u << 20) {
    static const int kLenBase[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
                                   35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const int kLenExtra[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
                                    3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const int kDistBase[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,
                                    193,257,385,513,769,1025,1537,2049,3073,
                                    4097,6145,8193,12289,16385,24577};
    static const int kDistExtra[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
                                     7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    BitReader br{d, n};
    for (;;) {
        int bfinal = br.bits(1);
        int btype = br.bits(2);
        if (bfinal < 0 || btype < 0 || btype == 3) return false;
        if (btype == 0) {
            br.alignByte();
            // Stored block: LEN/NLEN at byte boundary of the raw stream.
            size_t bytePos = br.pos - (size_t)(br.bitcnt / 8);
            if (bytePos + 4 > n) return false;
            int len = d[bytePos] | (d[bytePos + 1] << 8);
            int nlen = d[bytePos + 2] | (d[bytePos + 3] << 8);
            if (len != (nlen ^ 0xFFFF) || bytePos + 4 + (size_t)len > n)
                return false;
            if (out.size() + (size_t)len > maxOut) return false;
            out.insert(out.end(), d + bytePos + 4, d + bytePos + 4 + len);
            br.pos = bytePos + 4 + (size_t)len;
            br.bitbuf = 0;
            br.bitcnt = 0;
        } else {
            Huffman lit, dist;
            if (btype == 1) {
                uint8_t litLen[288], distLen[32];
                for (int i = 0; i < 288; ++i)
                    litLen[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
                for (int i = 0; i < 32; ++i) distLen[i] = 5;
                if (!lit.build(litLen, 288) || !dist.build(distLen, 32))
                    return false;
            } else {
                int hlit = br.bits(5), hdist = br.bits(5), hclen = br.bits(4);
                if (hlit < 0 || hdist < 0 || hclen < 0) return false;
                hlit += 257; hdist += 1; hclen += 4;
                static const int kOrder[] = {16,17,18,0,8,7,9,6,10,5,11,4,
                                             12,3,13,2,14,1,15};
                uint8_t codeLen[19] = {};
                for (int i = 0; i < hclen; ++i) {
                    int v = br.bits(3);
                    if (v < 0) return false;
                    codeLen[kOrder[i]] = (uint8_t)v;
                }
                Huffman codeHuff;
                if (!codeHuff.build(codeLen, 19)) return false;
                uint8_t lengths[288 + 32] = {};
                int total = hlit + hdist;
                if (total > 288 + 32) return false;
                for (int i = 0; i < total;) {
                    int sym = codeHuff.decode(br);
                    if (sym < 0) return false;
                    if (sym < 16) {
                        lengths[i++] = (uint8_t)sym;
                    } else if (sym == 16) {
                        if (i == 0) return false;
                        int rep = br.bits(2);
                        if (rep < 0) return false;
                        rep += 3;
                        if (i + rep > total) return false;
                        while (rep--) { lengths[i] = lengths[i - 1]; ++i; }
                    } else {
                        int rep = br.bits(sym == 17 ? 3 : 7);
                        if (rep < 0) return false;
                        rep += sym == 17 ? 3 : 11;
                        if (i + rep > total) return false;
                        while (rep--) lengths[i++] = 0;
                    }
                }
                if (!lit.build(lengths, hlit)) return false;
                // A single distance code of length 0/1 is legal-ish; pad.
                if (!dist.build(lengths + hlit, hdist)) {
                    uint8_t one[32] = {};
                    if (hdist == 1 && lengths[hlit] == 0) {
                        one[0] = 1;
                        if (!dist.build(one, 1)) return false;
                    } else return false;
                }
            }
            for (;;) {
                int sym = lit.decode(br);
                if (sym < 0) return false;
                if (sym < 256) {
                    if (out.size() + 1 > maxOut) return false;
                    out.push_back((uint8_t)sym);
                } else if (sym == 256) {
                    break;
                } else {
                    int idx = sym - 257;
                    if (idx >= 29) return false;
                    int len = kLenBase[idx];
                    if (kLenExtra[idx]) {
                        int e = br.bits(kLenExtra[idx]);
                        if (e < 0) return false;
                        len += e;
                    }
                    int dsym = dist.decode(br);
                    if (dsym < 0 || dsym >= 30) return false;
                    int distv = kDistBase[dsym];
                    if (kDistExtra[dsym]) {
                        int e = br.bits(kDistExtra[dsym]);
                        if (e < 0) return false;
                        distv += e;
                    }
                    if ((size_t)distv > out.size() ||
                        out.size() + (size_t)len > maxOut)
                        return false;
                    size_t from = out.size() - (size_t)distv;
                    for (int i = 0; i < len; ++i) out.push_back(out[from + i]);
                }
            }
        }
        if (bfinal) break;
    }
    return true;
}
bool inflateZlib(const uint8_t* d, size_t n, std::vector<uint8_t>& out,
                 size_t expected = 0) {
    if (n < 2) return false;
    // zlib header: CM=8, FCHECK valid; preset dictionary not supported.
    if ((d[0] & 0x0F) != 8 || ((d[0] << 8) | d[1]) % 31 != 0 || (d[1] & 0x20))
        return inflateRaw(d, n, out);  // tolerate raw streams
    if (expected) out.reserve(expected);
    return inflateRaw(d + 2, n - 2, out);
}

// ------------------------------------------------------- Brotli (dynamic)
// The bundled FFmpeg DLLs link Brotli statically into avformat but do
// not export BrotliDecoder* symbols (probed Dec 2026), and no zlib/
// brotli library is linked by CMake. So WOFF2 decoding dynamically
// loads a Brotli decoder when one is available; see header notes.
using BrotliDecompressFn = int (*)(size_t, const uint8_t*, size_t*, uint8_t*);
BrotliDecompressFn brotliDecompressFn() {
    static BrotliDecompressFn fn = []() -> BrotliDecompressFn {
        const char* env = std::getenv("STARPLAYER_BROTLI_DLL");
#if defined(_WIN32)
        auto tryLoad = [](const char* name, bool load) -> BrotliDecompressFn {
            if (!name || !*name) return nullptr;
            HMODULE h = load ? LoadLibraryA(name) : GetModuleHandleA(name);
            if (!h) return nullptr;
            return (BrotliDecompressFn)(void*)GetProcAddress(
                h, "BrotliDecoderDecompress");
        };
        if (auto f = tryLoad(env, true)) return f;
        if (auto f = tryLoad("brotlidec.dll", true)) return f;
        if (auto f = tryLoad("libbrotlidec.dll", true)) return f;
        // Already-loaded FFmpeg (in case a future build exports Brotli);
        // do not LoadLibrary avformat just for this.
        if (auto f = tryLoad("avformat-63.dll", false)) return f;
        if (auto f = tryLoad("avformat-lav-63.dll", false)) return f;
        return nullptr;
#elif defined(__linux__)
        auto tryLoad = [](const char* name) -> BrotliDecompressFn {
            if (!name || !*name) return nullptr;
            void* h = dlopen(name, RTLD_LAZY | RTLD_LOCAL);
            if (!h) return nullptr;
            return (BrotliDecompressFn)dlsym(h, "BrotliDecoderDecompress");
        };
        if (auto f = tryLoad(env)) return f;
        if (auto f = tryLoad("libbrotlidec.so.1")) return f;
        if (auto f = tryLoad("libbrotlidec.so")) return f;
        return nullptr;
#else
        (void)env;
        return nullptr;
#endif
    }();
    return fn;
}
bool brotliDecompress(const uint8_t* d, size_t n, std::vector<uint8_t>& out,
                      size_t expected) {
    BrotliDecompressFn fn = brotliDecompressFn();
    if (!fn || expected == 0 || expected > (256u << 20)) return false;
    out.assign(expected, 0);
    size_t outSize = expected;
    if (fn(n, d, &outSize, out.data()) != 1 || outSize != expected) {
        out.clear();
        return false;
    }
    return true;
}

// ------------------------------------------------------- SFNT assembly
struct SfntTable {
    uint32_t tag = 0;
    std::vector<uint8_t> data;
};
void appendU16(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x >> 8));
    v.push_back((uint8_t)x);
}
void appendI16(std::vector<uint8_t>& v, int x) { appendU16(v, (uint32_t)(uint16_t)x); }
void appendU32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x >> 24));
    v.push_back((uint8_t)(x >> 16));
    v.push_back((uint8_t)(x >> 8));
    v.push_back((uint8_t)x);
}
void setU16(std::vector<uint8_t>& v, size_t off, uint32_t x) {
    if (off + 2 <= v.size()) {
        v[off] = (uint8_t)(x >> 8);
        v[off + 1] = (uint8_t)x;
    }
}
void setU32(std::vector<uint8_t>& v, size_t off, uint32_t x) {
    if (off + 4 <= v.size()) {
        v[off] = (uint8_t)(x >> 24);
        v[off + 1] = (uint8_t)(x >> 16);
        v[off + 2] = (uint8_t)(x >> 8);
        v[off + 3] = (uint8_t)x;
    }
}
uint32_t sfntChecksum(const uint8_t* d, size_t n) {
    uint32_t sum = 0;
    size_t i = 0;
    for (; i + 4 <= n; i += 4)
        sum += ((uint32_t)d[i] << 24) | ((uint32_t)d[i + 1] << 16) |
               ((uint32_t)d[i + 2] << 8) | d[i + 3];
    if (i < n) {
        uint32_t last = 0;
        for (size_t k = 0; i + k < n; ++k) last |= (uint32_t)d[i + k] << (24 - 8 * k);
        sum += last;
    }
    return sum;
}
// Assemble an SFNT from decoded tables (sorted by tag, 4-byte aligned).
bool buildSfnt(uint32_t flavor, std::vector<SfntTable> tables,
               std::vector<uint8_t>& out) {
    std::sort(tables.begin(), tables.end(),
              [](const SfntTable& a, const SfntTable& b) { return a.tag < b.tag; });
    int numTables = (int)tables.size();
    int entrySelector = 0;
    while ((1 << (entrySelector + 1)) <= numTables) ++entrySelector;
    int searchRange = (1 << entrySelector) * 16;
    out.clear();
    appendU32(out, flavor);
    appendU16(out, (uint32_t)numTables);
    appendU16(out, (uint32_t)searchRange);
    appendU16(out, (uint32_t)entrySelector);
    appendU16(out, (uint32_t)(numTables * 16 - searchRange));
    size_t dirOff = out.size();
    out.resize(dirOff + 16 * (size_t)numTables, 0);
    for (int i = 0; i < numTables; ++i) {
        while (out.size() & 3) out.push_back(0);
        size_t off = out.size();
        const SfntTable& t = tables[i];
        uint32_t checksum;
        if (t.tag == makeTag("head") && t.data.size() >= 12) {
            std::vector<uint8_t> copy = t.data;
            setU32(copy, 8, 0);  // checkSumAdjustment excluded
            checksum = sfntChecksum(copy.data(), copy.size());
        } else {
            checksum = sfntChecksum(t.data.data(), t.data.size());
        }
        setU32(out, dirOff + 16 * (size_t)i, t.tag);
        setU32(out, dirOff + 16 * (size_t)i + 4, checksum);
        setU32(out, dirOff + 16 * (size_t)i + 8, (uint32_t)off);
        setU32(out, dirOff + 16 * (size_t)i + 12, (uint32_t)t.data.size());
        out.insert(out.end(), t.data.begin(), t.data.end());
    }
    return numTables > 0;
}
SfntTable* findTable(std::vector<SfntTable>& tables, const char* tag) {
    uint32_t want = makeTag(tag);
    for (auto& t : tables)
        if (t.tag == want) return &t;
    return nullptr;
}
uint16_t tableU16(const SfntTable* t, size_t off) {
    if (!t || off + 2 > t->data.size()) return 0;
    return (uint16_t)((t->data[off] << 8) | t->data[off + 1]);
}
int16_t tableI16(const SfntTable* t, size_t off) { return (int16_t)tableU16(t, off); }

// ------------------------------------------------------- WOFF
bool decodeWoff(const uint8_t* d, size_t n, std::vector<uint8_t>& sfnt) {
    Reader r{d, n};
    if (n < 44 || r.u32(0) != makeTag("wOFF")) return false;
    uint32_t flavor = r.u32(4);
    int numTables = r.u16(12);
    if (numTables <= 0 || numTables > 512) return false;
    std::vector<SfntTable> tables;
    for (int i = 0; i < numTables; ++i) {
        size_t rec = 44 + 20 * (size_t)i;
        if (!r.ok(rec, 20)) return false;
        SfntTable t;
        t.tag = r.tag(rec);
        size_t off = r.u32(rec + 4), compLen = r.u32(rec + 8);
        size_t origLen = r.u32(rec + 12);
        if (!r.ok(off, compLen) || origLen > (256u << 20)) return false;
        if (compLen == origLen) {
            t.data.assign(d + off, d + off + compLen);
        } else if (compLen < origLen) {
            if (!inflateZlib(d + off, compLen, t.data, origLen) ||
                t.data.size() != origLen)
                return false;
        } else {
            return false;
        }
        tables.push_back(std::move(t));
    }
    return buildSfnt(flavor, std::move(tables), sfnt);
}

// ------------------------------------------------------- WOFF2
const char* const kWoff2KnownTags[63] = {
    "cmap","head","hhea","hmtx","maxp","name","OS/2","post","cvt ","fpgm",
    "glyf","loca","prep","CFF ","VORG","EBDT","EBLC","gasp","hdmx","kern",
    "LTSH","PCLT","VDMX","vhea","vmtx","BASE","GDEF","GPOS","GSUB","EBSC",
    "JSTF","MATH","CBDT","CBLC","COLR","CPAL","SVG ","sbix","acnt","avar",
    "bdat","bloc","bsln","cvar","fdsc","feat","fmtx","fvar","gvar","hsty",
    "just","lcar","mort","morx","opbd","prop","trak","Zapf","Silf","Glat",
    "Gloc","Feat","Sill"};
bool readBase128(const uint8_t* d, size_t n, size_t& pos, uint32_t& value) {
    value = 0;
    for (int i = 0; i < 5; ++i) {
        if (pos >= n) return false;
        uint8_t b = d[pos++];
        if (i == 0 && b == 0x80) return false;  // leading zero
        if (value > (0xFFFFFFFFu >> 7)) return false;
        value = (value << 7) | (b & 0x7F);
        if (!(b & 0x80)) return true;
    }
    return false;  // longer than 5 bytes
}
struct StreamCursor {
    const uint8_t* d = nullptr;
    size_t n = 0, pos = 0;
    bool u8(uint8_t& v) {
        if (pos >= n) return false;
        v = d[pos++];
        return true;
    }
    bool bytes(size_t count, const uint8_t*& p) {
        if (count > n - pos) return false;
        p = d + pos;
        pos += count;
        return true;
    }
    // 255UInt16 encoding.
    bool u255(uint32_t& v) {
        uint8_t code;
        if (!u8(code)) return false;
        if (code == 253) {
            uint8_t hi, lo;
            if (!u8(hi) || !u8(lo)) return false;
            v = ((uint32_t)hi << 8) | lo;
        } else if (code == 254) {
            uint8_t b;
            if (!u8(b)) return false;
            v = (uint32_t)b + 506;
        } else if (code == 255) {
            uint8_t b;
            if (!u8(b)) return false;
            v = (uint32_t)b + 253;
        } else {
            v = code;
        }
        return true;
    }
    bool done() const { return pos >= n; }
};
struct Woff2Point { int x, y; bool on; };
// Re-encode one simple glyph in classic glyf form.
void appendSimpleGlyph(std::vector<uint8_t>& glyf, const int bbox[4],
                       const std::vector<int>& endPts,
                       const std::vector<Woff2Point>& points,
                       const uint8_t* instructions, size_t instructionLen,
                       bool overlapSimple) {
    appendI16(glyf, (int)endPts.size());
    for (int i = 0; i < 4; ++i) appendI16(glyf, bbox[i]);
    for (int e : endPts) appendU16(glyf, (uint32_t)e);
    appendU16(glyf, (uint32_t)instructionLen);
    glyf.insert(glyf.end(), instructions, instructions + instructionLen);
    std::vector<uint8_t> flags, xBytes, yBytes;
    int prevX = 0, prevY = 0;
    for (size_t i = 0; i < points.size(); ++i) {
        int dx = points[i].x - prevX, dy = points[i].y - prevY;
        prevX = points[i].x;
        prevY = points[i].y;
        uint8_t flag = points[i].on ? 0x01 : 0;
        if (i == 0 && overlapSimple) flag |= 0x40;
        if (dx == 0) flag |= 0x10;
        else if (dx >= -255 && dx <= 255) {
            flag |= 0x02;
            if (dx > 0) flag |= 0x10;
            xBytes.push_back((uint8_t)std::abs(dx));
        } else {
            xBytes.push_back((uint8_t)((uint16_t)dx >> 8));
            xBytes.push_back((uint8_t)dx);
        }
        if (dy == 0) flag |= 0x20;
        else if (dy >= -255 && dy <= 255) {
            flag |= 0x04;
            if (dy > 0) flag |= 0x20;
            yBytes.push_back((uint8_t)std::abs(dy));
        } else {
            yBytes.push_back((uint8_t)((uint16_t)dy >> 8));
            yBytes.push_back((uint8_t)dy);
        }
        flags.push_back(flag);
    }
    for (size_t i = 0; i < flags.size();) {
        size_t run = 1;
        while (i + run < flags.size() && flags[i + run] == flags[i] && run < 256)
            ++run;
        if (run > 1) {
            glyf.push_back((uint8_t)(flags[i] | 0x08));
            glyf.push_back((uint8_t)(run - 1));
            i += run;
        } else {
            glyf.push_back(flags[i++]);
        }
    }
    glyf.insert(glyf.end(), xBytes.begin(), xBytes.end());
    glyf.insert(glyf.end(), yBytes.begin(), yBytes.end());
}
// Reconstruct transformed glyf (+ loca) per WOFF2 spec section 5.1.
// Fills glyphXMins (for transformed hmtx) and locaFormat.
bool reconstructWoff2Glyf(const std::vector<uint8_t>& data,
                          std::vector<uint8_t>& glyf,
                          std::vector<uint8_t>& loca, int& locaFormat,
                          std::vector<int>& glyphXMins) {
    Reader r{data.data(), data.size()};
    if (data.size() < 36 || r.u16(0) != 0) return false;
    int optionFlags = r.u16(2);
    int numGlyphs = r.u16(4);
    locaFormat = r.u16(6);
    if (locaFormat > 1 || numGlyphs <= 0) return false;
    size_t streamOff[7], streamSize[7];
    size_t pos = 36;
    for (int i = 0; i < 7; ++i) {
        streamSize[i] = r.u32(8 + 4 * (size_t)i);
        streamOff[i] = pos;
        pos += streamSize[i];
        if (pos > data.size()) return false;
    }
    const uint8_t* overlapBitmap = nullptr;
    if (optionFlags & 1) {
        size_t bitmapSize = ((size_t)numGlyphs + 7) >> 3;
        if (pos + bitmapSize > data.size()) return false;
        overlapBitmap = data.data() + pos;
        pos += bitmapSize;
    }
    if (pos != data.size()) return false;
    auto stream = [&](int i) {
        return StreamCursor{data.data() + streamOff[i], streamSize[i], 0};
    };
    StreamCursor nPoints = stream(1), flags = stream(2), glyphStream = stream(3);
    StreamCursor composite = stream(4), bboxStream = stream(5);
    StreamCursor instructions = stream(6);
    // bbox bitmap (padded to 4-byte boundary) heads the bbox stream.
    size_t bboxBitmapSize = (((size_t)numGlyphs + 31) >> 5) << 2;
    const uint8_t* bboxBitmap = nullptr;
    if (!bboxStream.bytes(bboxBitmapSize, bboxBitmap)) return false;
    if (streamSize[0] != 2 * (size_t)numGlyphs) return false;
    Reader nContour{data.data() + streamOff[0], streamSize[0]};
    glyf.clear();
    glyphXMins.assign(numGlyphs, 0);
    std::vector<uint32_t> offsets;
    offsets.reserve((size_t)numGlyphs + 1);
    for (int gid = 0; gid < numGlyphs; ++gid) {
        offsets.push_back((uint32_t)glyf.size());
        int nContours = nContour.i16(2 * (size_t)gid);
        if (nContours == 0) continue;  // empty glyph: no bbox, no streams
        bool haveBBox = (bboxBitmap[gid >> 3] & (0x80 >> (gid & 7))) != 0;
        int bbox[4] = {0, 0, 0, 0};
        auto readBBox = [&]() -> bool {
            const uint8_t* p;
            if (!bboxStream.bytes(8, p)) return false;
            Reader br{p, 8};
            for (int i = 0; i < 4; ++i) bbox[i] = br.i16(2 * (size_t)i);
            return true;
        };
        if (nContours < 0) {  // composite: component records copied verbatim
            if (!haveBBox || !readBBox()) return false;
            size_t glyphStart = glyf.size();
            appendI16(glyf, -1);
            for (int i = 0; i < 4; ++i) appendI16(glyf, bbox[i]);
            bool more = true, haveInstructions = false;
            while (more) {
                const uint8_t* rec;
                if (!composite.bytes(4, rec)) return false;
                uint16_t compFlags = (uint16_t)((rec[0] << 8) | rec[1]);
                glyf.insert(glyf.end(), rec, rec + 4);
                size_t argBytes = (compFlags & 0x0001) ? 4 : 2;
                if (compFlags & 0x0008) argBytes += 2;        // WE_HAVE_A_SCALE
                else if (compFlags & 0x0040) argBytes += 4;   // X_AND_Y_SCALE
                else if (compFlags & 0x0080) argBytes += 8;   // 2_BY_2
                const uint8_t* args;
                if (!composite.bytes(argBytes, args)) return false;
                glyf.insert(glyf.end(), args, args + argBytes);
                more = (compFlags & 0x0020) != 0;
                if (compFlags & 0x0100) haveInstructions = true;
            }
            if (haveInstructions) {
                uint32_t instrLen;
                const uint8_t* instr;
                if (!glyphStream.u255(instrLen) ||
                    !instructions.bytes(instrLen, instr))
                    return false;
                appendU16(glyf, instrLen);
                glyf.insert(glyf.end(), instr, instr + instrLen);
            }
            (void)glyphStart;
        } else {  // simple glyph: triplet-encoded points
            std::vector<int> endPts;
            int endPoint = -1;
            for (int i = 0; i < nContours; ++i) {
                uint32_t pts;
                if (!nPoints.u255(pts) || pts == 0) return false;
                endPoint += (int)pts;
                endPts.push_back(endPoint);
            }
            int totalPts = endPoint + 1;
            std::vector<Woff2Point> points;
            points.reserve(totalPts);
            int x = 0, y = 0;
            auto withSign = [](int flag, int base) {
                return (flag & 1) ? base : -base;
            };
            for (int i = 0; i < totalPts; ++i) {
                uint8_t rawFlag;
                if (!flags.u8(rawFlag)) return false;
                bool onCurve = !(rawFlag & 0x80);
                int flag = rawFlag & 0x7F;
                int nBytes = flag < 84 ? 1 : flag < 120 ? 2 : flag < 124 ? 3 : 4;
                const uint8_t* t;
                if (!glyphStream.bytes((size_t)nBytes, t)) return false;
                int dx, dy;
                if (flag < 10) {
                    dx = 0;
                    dy = withSign(flag, ((flag & 14) << 7) + t[0]);
                } else if (flag < 20) {
                    dx = withSign(flag, (((flag - 10) & 14) << 7) + t[0]);
                    dy = 0;
                } else if (flag < 84) {
                    int b0 = flag - 20;
                    dx = withSign(flag, 1 + (b0 & 0x30) + (t[0] >> 4));
                    dy = withSign(flag >> 1, 1 + ((b0 & 0x0C) << 2) + (t[0] & 0x0F));
                } else if (flag < 120) {
                    int b0 = flag - 84;
                    dx = withSign(flag, 1 + ((b0 / 12) << 8) + t[0]);
                    dy = withSign(flag >> 1,
                                  1 + (((b0 % 12) >> 2) << 8) + t[1]);
                } else if (flag < 124) {
                    dx = withSign(flag, (t[0] << 4) + (t[1] >> 4));
                    dy = withSign(flag >> 1, ((t[1] & 0x0F) << 8) + t[2]);
                } else {
                    dx = withSign(flag, (t[0] << 8) + t[1]);
                    dy = withSign(flag >> 1, (t[2] << 8) + t[3]);
                }
                x += dx;
                y += dy;
                points.push_back({x, y, onCurve});
            }
            uint32_t instrLen;
            const uint8_t* instr;
            if (!glyphStream.u255(instrLen) ||
                !instructions.bytes(instrLen, instr))
                return false;
            if (haveBBox) {
                if (!readBBox()) return false;
            } else {
                bbox[0] = bbox[2] = points[0].x;
                bbox[1] = bbox[3] = points[0].y;
                for (auto& p : points) {
                    bbox[0] = std::min(bbox[0], p.x);
                    bbox[1] = std::min(bbox[1], p.y);
                    bbox[2] = std::max(bbox[2], p.x);
                    bbox[3] = std::max(bbox[3], p.y);
                }
            }
            bool overlap = overlapBitmap &&
                           (overlapBitmap[gid >> 3] & (0x80 >> (gid & 7)));
            appendSimpleGlyph(glyf, bbox, endPts, points, instr, instrLen,
                              overlap);
        }
        glyphXMins[gid] = bbox[0];
        while (glyf.size() & 3) glyf.push_back(0);  // 4-byte glyph padding
    }
    offsets.push_back((uint32_t)glyf.size());
    if (locaFormat == 0 && glyf.size() >= 0x20000) locaFormat = 1;
    loca.clear();
    for (uint32_t off : offsets) {
        if (locaFormat == 0) appendU16(loca, off / 2);
        else appendU32(loca, off);
    }
    return true;
}
// Glyph xMins from an untransformed glyf/loca pair (transformed hmtx).
std::vector<int> glyfXMins(const std::vector<SfntTable>& tables, int numGlyphs) {
    std::vector<int> xMins(std::max(numGlyphs, 0), 0);
    const SfntTable* glyf = nullptr;
    const SfntTable* loca = nullptr;
    const SfntTable* head = nullptr;
    for (auto& t : tables) {
        if (t.tag == makeTag("glyf")) glyf = &t;
        else if (t.tag == makeTag("loca")) loca = &t;
        else if (t.tag == makeTag("head")) head = &t;
    }
    if (!glyf || !loca || !head) return xMins;
    int format = tableI16(head, 50);
    auto locaAt = [&](int i) -> uint32_t {
        if (format == 0) return (uint32_t)tableU16(loca, 2 * (size_t)i) * 2;
        size_t off = 4 * (size_t)i;
        if (off + 4 > loca->data.size()) return 0;
        Reader r{loca->data.data(), loca->data.size()};
        return r.u32(off);
    };
    for (int gid = 0; gid < numGlyphs; ++gid) {
        uint32_t start = locaAt(gid), end = locaAt(gid + 1);
        if (end > start && start + 4 <= glyf->data.size())
            xMins[gid] = tableI16(glyf, start + 2);
    }
    return xMins;
}
// Reconstruct transformed hmtx (WOFF2 spec section 5.2).
bool reconstructWoff2Hmtx(const std::vector<uint8_t>& data, int numGlyphs,
                          int numHMetrics, const std::vector<int>& xMins,
                          std::vector<uint8_t>& hmtx) {
    if (data.empty() || numGlyphs <= 0) return false;
    numHMetrics = std::min(numHMetrics, numGlyphs);
    if (numHMetrics <= 0) return false;
    uint8_t flagsByte = data[0];
    if (flagsByte & 0xFC) return false;
    bool hasLsbArray = !(flagsByte & 1);            // proportional lsbs present
    bool hasLeftSideBearings = !(flagsByte & 2);    // monospace lsbs present
    if (hasLsbArray && hasLeftSideBearings) return false;
    Reader r{data.data(), data.size()};
    size_t pos = 1;
    auto readI16s = [&](int count, std::vector<int>& out) {
        out.clear();
        for (int i = 0; i < count; ++i) {
            if (pos + 2 > data.size()) return false;
            out.push_back(r.i16(pos));
            pos += 2;
        }
        return true;
    };
    std::vector<int> advances, lsbs, sideBearings;
    if (!readI16s(numHMetrics, advances)) return false;
    if (hasLsbArray) {
        if (!readI16s(numHMetrics, lsbs)) return false;
    } else {
        for (int i = 0; i < numHMetrics; ++i)
            lsbs.push_back(i < (int)xMins.size() ? xMins[i] : 0);
    }
    int numSideBearings = numGlyphs - numHMetrics;
    if (hasLeftSideBearings) {
        if (!readI16s(numSideBearings, sideBearings)) return false;
    } else {
        for (int i = 0; i < numSideBearings; ++i) {
            int gid = numHMetrics + i;
            sideBearings.push_back(gid < (int)xMins.size() ? xMins[gid] : 0);
        }
    }
    if (pos != data.size()) return false;
    hmtx.clear();
    for (int i = 0; i < numHMetrics; ++i) {
        appendU16(hmtx, (uint32_t)(uint16_t)advances[i]);
        appendI16(hmtx, lsbs[i]);
    }
    for (int v : sideBearings) appendI16(hmtx, v);
    return true;
}
bool decodeWoff2(const uint8_t* d, size_t n, std::vector<uint8_t>& sfnt) {
    Reader r{d, n};
    if (n < 48 || r.u32(0) != makeTag("wOF2")) return false;
    uint32_t flavor = r.u32(4);
    int numTables = r.u16(12);
    uint32_t totalCompressedSize = r.u32(20);
    if (numTables <= 0 || numTables > 512) return false;
    struct Entry {
        uint32_t tag;
        uint32_t origLength, length;  // length = bytes in decompressed stream
        int transformVersion;
        bool transformed;
    };
    std::vector<Entry> entries;
    size_t pos = 48;
    size_t totalUncompressed = 0;
    for (int i = 0; i < numTables; ++i) {
        if (pos >= n) return false;
        uint8_t flagsByte = d[pos++];
        Entry e;
        e.transformVersion = flagsByte >> 6;
        int tagIndex = flagsByte & 0x3F;
        if (tagIndex == 63) {
            if (pos + 4 > n) return false;
            e.tag = r.u32(pos);
            pos += 4;
        } else {
            e.tag = makeTag(kWoff2KnownTags[tagIndex]);
        }
        if (!readBase128(d, n, pos, e.origLength)) return false;
        e.length = e.origLength;
        bool isGlyfLoca = e.tag == makeTag("glyf") || e.tag == makeTag("loca");
        e.transformed = isGlyfLoca ? e.transformVersion != 3
                                   : e.transformVersion != 0;
        if (e.transformed) {
            if (!readBase128(d, n, pos, e.length)) return false;
            if (e.tag == makeTag("loca") && e.length != 0) return false;
        }
        totalUncompressed += e.length;
        if (totalUncompressed > (256u << 20)) return false;
        entries.push_back(e);
    }
    if (pos + totalCompressedSize > n) return false;
    std::vector<uint8_t> stream;
    if (!brotliDecompress(d + pos, totalCompressedSize, stream,
                          totalUncompressed))
        return false;
    std::vector<SfntTable> tables;
    std::map<uint32_t, size_t> rawIndex;  // tag -> index into tables
    size_t streamPos = 0;
    for (auto& e : entries) {
        SfntTable t;
        t.tag = e.tag;
        t.data.assign(stream.begin() + (long)streamPos,
                      stream.begin() + (long)(streamPos + e.length));
        streamPos += e.length;
        rawIndex[e.tag] = tables.size();
        tables.push_back(std::move(t));
    }
    auto entryFor = [&](const char* tag) -> const Entry* {
        uint32_t want = makeTag(tag);
        for (auto& e : entries)
            if (e.tag == want) return &e;
        return nullptr;
    };
    // Transformed glyf/loca.
    std::vector<int> xMins;
    const Entry* glyfEntry = entryFor("glyf");
    if (glyfEntry && glyfEntry->transformed) {
        if (glyfEntry->transformVersion != 0) return false;
        SfntTable* glyf = findTable(tables, "glyf");
        SfntTable* loca = findTable(tables, "loca");
        if (!glyf || !loca) return false;
        std::vector<uint8_t> newGlyf, newLoca;
        int locaFormat = 0;
        if (!reconstructWoff2Glyf(glyf->data, newGlyf, newLoca, locaFormat,
                                  xMins))
            return false;
        glyf->data = std::move(newGlyf);
        loca->data = std::move(newLoca);
        if (SfntTable* head = findTable(tables, "head"))
            setU16(head->data, 50, (uint32_t)locaFormat);
    } else if (const Entry* locaEntry = entryFor("loca")) {
        if (locaEntry->transformed) return false;  // loca transform w/o glyf
    }
    // Transformed hmtx (only transform version 1 is defined).
    if (const Entry* hmtxEntry = entryFor("hmtx")) {
        if (hmtxEntry->transformed) {
            if (hmtxEntry->transformVersion != 1) return false;
            int numGlyphs = tableU16(findTable(tables, "maxp"), 4);
            int numHMetrics = tableU16(findTable(tables, "hhea"), 34);
            if (xMins.empty()) xMins = glyfXMins(tables, numGlyphs);
            SfntTable* hmtx = findTable(tables, "hmtx");
            std::vector<uint8_t> newHmtx;
            if (!hmtx || !reconstructWoff2Hmtx(hmtx->data, numGlyphs,
                                               numHMetrics, xMins, newHmtx))
                return false;
            hmtx->data = std::move(newHmtx);
        }
    }
    // Any other transformed table uses an undefined transform: refuse
    // rather than guess (spec defines transforms only for glyf/loca/hmtx).
    for (auto& e : entries) {
        if (!e.transformed) continue;
        if (e.tag != makeTag("glyf") && e.tag != makeTag("loca") &&
            e.tag != makeTag("hmtx"))
            return false;
    }
    (void)rawIndex;
    return buildSfnt(flavor, std::move(tables), sfnt);
}

// ------------------------------------------------------- PNG (bitmap glyphs)
// Minimal PNG decoder for sbix/CBDT embedded strikes: color types
// 0/2/3/4/6, bit depths 1/2/4/8/16, Adam7 interlace, PLTE + tRNS.
bool decodePngRgba(const uint8_t* d, size_t n, int& width, int& height,
                   std::vector<uint8_t>& rgba) {
    static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (n < 8 || std::memcmp(d, kSig, 8) != 0) return false;
    Reader r{d, n};
    int bitDepth = 0, colorType = -1, interlace = 0;
    width = height = 0;
    std::vector<uint8_t> palette, trns, idat;
    size_t pos = 8;
    bool haveIhdr = false, haveIend = false;
    while (pos + 12 <= n) {
        uint32_t len = r.u32(pos);
        uint32_t type = r.tag(pos + 4);
        if (pos + 12 + len > n) return false;
        const uint8_t* chunk = d + pos + 8;
        if (type == makeTag("IHDR") && len >= 13) {
            width = (int)r.u32(pos + 8);
            height = (int)r.u32(pos + 12);
            bitDepth = chunk[8];
            colorType = chunk[9];
            interlace = chunk[12];
            haveIhdr = true;
        } else if (type == makeTag("PLTE")) {
            palette.assign(chunk, chunk + len);
        } else if (type == makeTag("tRNS")) {
            trns.assign(chunk, chunk + len);
        } else if (type == makeTag("IDAT")) {
            idat.insert(idat.end(), chunk, chunk + len);
        } else if (type == makeTag("IEND")) {
            haveIend = true;
            break;
        }
        pos += 12 + len;
    }
    if (!haveIhdr || !haveIend || width <= 0 || height <= 0 ||
        width > 8192 || height > 8192)
        return false;
    int channels = colorType == 0 || colorType == 3 ? 1
                   : colorType == 2 ? 3
                   : colorType == 4 ? 2
                   : colorType == 6 ? 4 : 0;
    if (channels == 0) return false;
    if (bitDepth != 1 && bitDepth != 2 && bitDepth != 4 && bitDepth != 8 &&
        bitDepth != 16)
        return false;
    if ((colorType == 2 || colorType == 4 || colorType == 6) && bitDepth < 8)
        return false;
    std::vector<uint8_t> raw;
    if (!inflateZlib(idat.data(), idat.size(), raw)) return false;
    rgba.assign((size_t)width * height * 4, 0);
    int bitsPerPixel = channels * bitDepth;
    // Adam7 pass geometry (xStart, yStart, xStep, yStep); pass 0 = whole.
    static const int kAdam7[7][4] = {{0,0,8,8},{4,0,8,8},{0,4,4,8},{2,0,4,4},
                                      {0,2,2,4},{1,0,2,2},{0,1,1,2}};
    int passCount = interlace == 1 ? 7 : 1;
    size_t rawPos = 0;
    auto sampleAt = [&](const uint8_t* row, int pixel, int channel) -> int {
        // Returns the sample scaled to 8 bits (palette: raw index).
        int bitPos = (pixel * channels + channel) * bitDepth;
        int bytePos = bitPos >> 3;
        if (bitDepth == 16) return row[bytePos];
        if (bitDepth == 8) return row[bytePos];
        int shift = 8 - bitDepth - (bitPos & 7);
        int v = (row[bytePos] >> shift) & ((1 << bitDepth) - 1);
        if (colorType == 3) return v;
        return v * 255 / ((1 << bitDepth) - 1);
    };
    for (int pass = 0; pass < passCount; ++pass) {
        int x0 = interlace == 1 ? kAdam7[pass][0] : 0;
        int y0 = interlace == 1 ? kAdam7[pass][1] : 0;
        int dx = interlace == 1 ? kAdam7[pass][2] : 1;
        int dy = interlace == 1 ? kAdam7[pass][3] : 1;
        int passW = (width - x0 + dx - 1) / dx;
        int passH = (height - y0 + dy - 1) / dy;
        if (passW <= 0 || passH <= 0) continue;
        size_t rowBytes = ((size_t)passW * bitsPerPixel + 7) / 8;
        size_t bpp = std::max(1, bitsPerPixel / 8);
        std::vector<uint8_t> prevRow(rowBytes, 0), row(rowBytes);
        for (int py = 0; py < passH; ++py) {
            if (rawPos + 1 + rowBytes > raw.size()) return false;
            int filter = raw[rawPos++];
            std::memcpy(row.data(), raw.data() + rawPos, rowBytes);
            rawPos += rowBytes;
            for (size_t i = 0; i < rowBytes; ++i) {
                int a = i >= bpp ? row[i - bpp] : 0;
                int b = prevRow[i];
                int c = i >= bpp ? prevRow[i - bpp] : 0;
                int recon = row[i];
                switch (filter) {
                    case 0: break;
                    case 1: recon += a; break;
                    case 2: recon += b; break;
                    case 3: recon += (a + b) / 2; break;
                    case 4: {
                        int p = a + b - c;
                        int pa = std::abs(p - a), pb = std::abs(p - b),
                            pc = std::abs(p - c);
                        recon += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                        break;
                    }
                    default: return false;
                }
                row[i] = (uint8_t)recon;
            }
            int y = y0 + py * dy;
            for (int px = 0; px < passW; ++px) {
                int x = x0 + px * dx;
                uint8_t* out = &rgba[((size_t)y * width + x) * 4];
                switch (colorType) {
                    case 0: {
                        int g = sampleAt(row.data(), px, 0);
                        out[0] = out[1] = out[2] = (uint8_t)g;
                        out[3] = 255;
                        if (trns.size() >= 2) {
                            int transparent = (trns[0] << 8) | trns[1];
                            int rawSample = bitDepth == 16
                                ? (row[px * 2] << 8) | row[px * 2 + 1]
                                : sampleAt(row.data(), px, 0);
                            if (bitDepth < 8)
                                rawSample = rawSample * ((1 << bitDepth) - 1) / 255;
                            if (rawSample == transparent) out[3] = 0;
                        }
                        break;
                    }
                    case 2:
                        out[0] = (uint8_t)sampleAt(row.data(), px, 0);
                        out[1] = (uint8_t)sampleAt(row.data(), px, 1);
                        out[2] = (uint8_t)sampleAt(row.data(), px, 2);
                        out[3] = 255;
                        break;
                    case 3: {
                        int idx = sampleAt(row.data(), px, 0);
                        if ((size_t)idx * 3 + 2 < palette.size()) {
                            out[0] = palette[idx * 3];
                            out[1] = palette[idx * 3 + 1];
                            out[2] = palette[idx * 3 + 2];
                        }
                        out[3] = idx < (int)trns.size() ? trns[idx] : 255;
                        break;
                    }
                    case 4: {
                        int g = sampleAt(row.data(), px, 0);
                        out[0] = out[1] = out[2] = (uint8_t)g;
                        out[3] = (uint8_t)sampleAt(row.data(), px, 1);
                        break;
                    }
                    case 6:
                        for (int ch = 0; ch < 4; ++ch)
                            out[ch] = (uint8_t)sampleAt(row.data(), px, ch);
                        break;
                }
            }
            prevRow = row;
        }
    }
    return true;
}

}  // namespace

bool woff2BrotliAvailable() { return brotliDecompressFn() != nullptr; }

// ------------------------------------------------------------------ unicode
std::vector<uint32_t> utf8ToUtf32(const std::string& s) {
    std::vector<uint32_t> out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { out.push_back(c); ++i; continue; }
        int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
        if (len == 1 || i + (size_t)len > s.size()) { out.push_back(0xFFFD); ++i; continue; }
        uint32_t cp = c & (0x7F >> len);
        bool ok = true;
        for (int k = 1; k < len; ++k) {
            unsigned char cc = (unsigned char)s[i + k];
            if ((cc & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        out.push_back(ok ? cp : 0xFFFD);
        i += ok ? (size_t)len : 1;
    }
    return out;
}
std::string utf32ToUtf8(const std::vector<uint32_t>& cps) {
    std::string out;
    for (uint32_t cp : cps) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F));
        }
    }
    return out;
}
bool isCombiningMark(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x0483 && cp <= 0x0489) ||
           (cp >= 0x0591 && cp <= 0x05BD) || cp == 0x05BF ||
           (cp >= 0x05C1 && cp <= 0x05C2) || (cp >= 0x05C4 && cp <= 0x05C7) ||
           (cp >= 0x0610 && cp <= 0x061A) || (cp >= 0x064B && cp <= 0x065F) ||
           cp == 0x0670 || (cp >= 0x06D6 && cp <= 0x06DC) ||
           (cp >= 0x06DF && cp <= 0x06E4) || (cp >= 0x06E7 && cp <= 0x06E8) ||
           (cp >= 0x06EA && cp <= 0x06ED) || (cp >= 0x0711 && cp <= 0x0711) ||
           (cp >= 0x0730 && cp <= 0x074A) || (cp >= 0x07A6 && cp <= 0x07B0) ||
           (cp >= 0x0816 && cp <= 0x082B) || (cp >= 0x0859 && cp <= 0x085B) ||
           (cp >= 0x08D3 && cp <= 0x0902) || (cp >= 0x093A && cp <= 0x093C) ||
           (cp >= 0x0941 && cp <= 0x0948) || (cp >= 0x094D && cp <= 0x094D) ||
           (cp >= 0x0951 && cp <= 0x0957) || (cp >= 0x0962 && cp <= 0x0963) ||
           (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20F0) || (cp >= 0x3099 && cp <= 0x309A) ||
           (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xFE20 && cp <= 0xFE2F);
}
bool isStrongRtl(uint32_t cp) {
    return (cp >= 0x0590 && cp <= 0x05FF && !isCombiningMark(cp)) ||  // Hebrew
           (cp >= 0x0600 && cp <= 0x06FF && !isCombiningMark(cp) &&
            !(cp >= 0x0660 && cp <= 0x0669) && !(cp >= 0x06F0 && cp <= 0x06F9)) ||
           (cp >= 0x0700 && cp <= 0x074F) ||   // Syriac
           (cp >= 0x0750 && cp <= 0x077F) ||   // Arabic Supplement
           (cp >= 0x0780 && cp <= 0x07BF) ||   // Thaana
           (cp >= 0x07C0 && cp <= 0x07FF) ||   // NKo
           (cp >= 0x0800 && cp <= 0x083F) ||   // Samaritan
           (cp >= 0x0840 && cp <= 0x085F) ||   // Mandaic
           (cp >= 0x08A0 && cp <= 0x08FF) ||   // Arabic Extended
           (cp >= 0xFB1D && cp <= 0xFB4F) ||   // Hebrew presentation
           (cp >= 0xFB50 && cp <= 0xFDFF) ||   // Arabic presentation A
           (cp >= 0xFE70 && cp <= 0xFEFF);     // Arabic presentation B
}
bool isStrongLtr(uint32_t cp) {
    if (cp < 0x41) return false;
    if (cp <= 0x5A || (cp >= 0x61 && cp <= 0x7A)) return true;
    if (isStrongRtl(cp) || isCombiningMark(cp)) return false;
    // Most other letter blocks are LTR.
    return (cp >= 0x00C0 && cp <= 0x024F) || (cp >= 0x0370 && cp <= 0x052F) ||
           (cp >= 0x0530 && cp <= 0x058F) || (cp >= 0x0900 && cp <= 0x2FFF) ||
           (cp >= 0x3040 && cp <= 0xD7FF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFF21 && cp <= 0xFF5A) || cp >= 0x10000;
}
namespace {
enum BidiClass { B_L, B_R, B_EN, B_AN, B_N };  // strong L/R, numbers, neutral
BidiClass bidiClass(uint32_t cp) {
    if (cp >= '0' && cp <= '9') return B_EN;
    if ((cp >= 0x0660 && cp <= 0x0669) || (cp >= 0x06F0 && cp <= 0x06F9)) return B_AN;
    if (isStrongRtl(cp)) return B_R;
    if (isStrongLtr(cp)) return B_L;
    return B_N;
}
// Resolved embedding levels for a logical-order sequence (basic UAX#9:
// rules P2/P3, X10 simplified to one paragraph, I1/I2, L1 trailing reset
// approximated). Numbers inside RTL text get level+1 (displayed LTR).
std::vector<int> bidiLevels(const std::vector<uint32_t>& cps, bool baseRtl) {
    size_t n = cps.size();
    std::vector<BidiClass> cls(n);
    for (size_t i = 0; i < n; ++i) cls[i] = bidiClass(cps[i]);
    int base = baseRtl ? 1 : 0;
    for (size_t i = 0; i < n; ++i) {  // first strong decides unless forced
        if (cls[i] == B_L || cls[i] == B_R) {
            if (!baseRtl) base = cls[i] == B_R ? 1 : 0;
            break;
        }
    }
    // Resolve neutrals between same-direction strongs/numbers (N1/N2 basic).
    std::vector<BidiClass> res = cls;
    for (size_t i = 0; i < n;) {
        if (res[i] != B_N) { ++i; continue; }
        size_t j = i;
        while (j < n && res[j] == B_N) ++j;
        BidiClass before = i > 0 ? cls[i - 1] : (base ? B_R : B_L);
        BidiClass after = j < n ? cls[j] : (base ? B_R : B_L);
        if (before == B_EN || before == B_AN) before = B_R;
        if (after == B_EN || after == B_AN) after = B_R;
        BidiClass fill = before == after ? before : (base ? B_R : B_L);
        for (size_t k = i; k < j; ++k) res[k] = fill;
        i = j;
    }
    std::vector<int> levels(n);
    for (size_t i = 0; i < n; ++i) {
        if (base == 0) levels[i] = res[i] == B_R ? 1 : 0;
        else levels[i] = (res[i] == B_L || res[i] == B_EN || res[i] == B_AN) ? 2 : 1;
        if (base == 0 && cls[i] == B_AN) levels[i] = 1;  // Arabic numbers w/ RTL
    }
    return levels;
}
// Indices in visual order (UAX#9 L2 reordering).
std::vector<int> bidiVisualIndices(const std::vector<uint32_t>& cps, bool baseRtl) {
    std::vector<int> idx(cps.size());
    for (size_t i = 0; i < idx.size(); ++i) idx[i] = (int)i;
    if (cps.empty()) return idx;
    std::vector<int> levels = bidiLevels(cps, baseRtl);
    int maxLevel = 0, minOdd = 100;
    for (int l : levels) {
        maxLevel = std::max(maxLevel, l);
        if (l % 2 == 1) minOdd = std::min(minOdd, l);
    }
    for (int level = maxLevel; level >= minOdd && level > 0; --level) {
        for (size_t i = 0; i < idx.size();) {
            if (levels[idx[i]] < level) { ++i; continue; }
            size_t j = i;
            while (j < idx.size() && levels[idx[j]] >= level) ++j;
            std::reverse(idx.begin() + (long)i, idx.begin() + (long)j);
            i = j;
        }
    }
    return idx;
}

// Arabic joining: which letters join to the previous/next letter.
// Dual-joining (join both sides) vs right-joining (join to previous only,
// i.e. they break the connection to the following letter in logical order).
bool arabicDualJoining(uint32_t cp) {
    // Beh-like and most Arabic letters.
    return (cp >= 0x0626 && cp <= 0x0627) || (cp >= 0x0628 && cp <= 0x062E) ||
           (cp >= 0x0633 && cp <= 0x063A) || (cp >= 0x0641 && cp <= 0x0647) ||
           cp == 0x0649 || cp == 0x064A || (cp >= 0x066E && cp <= 0x066F) ||
           (cp >= 0x0678 && cp <= 0x06BF) || (cp >= 0x06C1 && cp <= 0x06CC) ||
           (cp >= 0x06CE && cp <= 0x06D3) || cp == 0x06FA || cp == 0x06FC ||
           cp == 0x06FF || (cp >= 0x0750 && cp <= 0x077F) ||
           (cp >= 0x08A0 && cp <= 0x08FF && !isCombiningMark(cp));
}
bool arabicRightJoining(uint32_t cp) {
    return cp == 0x0622 || cp == 0x0623 || cp == 0x0624 || cp == 0x0625 ||
           (cp >= 0x0629 && cp <= 0x062F) || (cp >= 0x0630 && cp <= 0x0632) ||
           cp == 0x0648 || cp == 0x0671 || (cp >= 0x0672 && cp <= 0x0677) ||
           cp == 0x0688 || (cp >= 0x0689 && cp <= 0x0699) ||
           (cp >= 0x06C0 && cp <= 0x06C0) || (cp >= 0x06C3 && cp <= 0x06CB) ||
           cp == 0x06CD || cp == 0x06D2 || cp == 0x06D5 || cp == 0x06EE ||
           cp == 0x06EF || cp == 0x06FA;
}
bool arabicJoinCausing(uint32_t cp) {  // tatweel / ZWJ
    return cp == 0x0640 || cp == 0x200D;
}
// Presentation Forms-B codepoint for (letter, form 0=iso 1=init 2=med 3=fin),
// 0 when there is no standard form. Covers the core Arabic block.
uint32_t arabicPresentationForm(uint32_t cp, int form) {
    // Table: base cp, isolated, final, initial, medial (0 = none).
    static const uint16_t tbl[][5] = {
        {0x0621,0xFE80,0,0,0},{0x0622,0xFE81,0xFE82,0,0},{0x0623,0xFE83,0xFE84,0,0},
        {0x0624,0xFE85,0xFE86,0,0},{0x0625,0xFE87,0xFE88,0,0},
        {0x0626,0xFE89,0xFE8A,0xFE8B,0xFE8C},{0x0627,0xFE8D,0xFE8E,0,0},
        {0x0628,0xFE8F,0xFE90,0xFE91,0xFE92},{0x0629,0xFE93,0xFE94,0,0},
        {0x062A,0xFE95,0xFE96,0xFE97,0xFE98},{0x062B,0xFE99,0xFE9A,0xFE9B,0xFE9C},
        {0x062C,0xFE9D,0xFE9E,0xFE9F,0xFEA0},{0x062D,0xFEA1,0xFEA2,0xFEA3,0xFEA4},
        {0x062E,0xFEA5,0xFEA6,0xFEA7,0xFEA8},{0x062F,0xFEA9,0xFEAA,0,0},
        {0x0630,0xFEAB,0xFEAC,0,0},{0x0631,0xFEAD,0xFEAE,0,0},
        {0x0632,0xFEAF,0xFEB0,0,0},{0x0633,0xFEB1,0xFEB2,0xFEB3,0xFEB4},
        {0x0634,0xFEB5,0xFEB6,0xFEB7,0xFEB8},{0x0635,0xFEB9,0xFEBA,0xFEBB,0xFEBC},
        {0x0636,0xFEBD,0xFEBE,0xFEBF,0xFEC0},{0x0637,0xFEC1,0xFEC2,0xFEC3,0xFEC4},
        {0x0638,0xFEC5,0xFEC6,0xFEC7,0xFEC8},{0x0639,0xFEC9,0xFECA,0xFECB,0xFECC},
        {0x063A,0xFECD,0xFECE,0xFECF,0xFED0},{0x0641,0xFED1,0xFED2,0xFED3,0xFED4},
        {0x0642,0xFED5,0xFED6,0xFED7,0xFED8},{0x0643,0xFED9,0xFEDA,0xFEDB,0xFEDC},
        {0x0644,0xFEDD,0xFEDE,0xFEDF,0xFEE0},{0x0645,0xFEE1,0xFEE2,0xFEE3,0xFEE4},
        {0x0646,0xFEE5,0xFEE6,0xFEE7,0xFEE8},{0x0647,0xFEE9,0xFEEA,0xFEEB,0xFEEC},
        {0x0648,0xFEED,0xFEEE,0,0},{0x0649,0xFEEF,0xFEF0,0,0},
        {0x064A,0xFEF1,0xFEF2,0xFEF3,0xFEF4},
    };
    for (const auto& row : tbl) {
        if (row[0] != cp) continue;
        if (cp == 0x0649 && form >= 2) return 0;  // alef maksura init/med = yeh forms in table guard
        return row[form == 0 ? 1 : form == 3 ? 2 : form == 1 ? 3 : 4];
    }
    return 0;
}
}  // namespace

std::vector<uint32_t> bidiVisualOrder(const std::vector<uint32_t>& logical, bool baseRtl) {
    std::vector<uint32_t> out;
    for (int i : bidiVisualIndices(logical, baseRtl)) out.push_back(logical[i]);
    return out;
}

// ------------------------------------------------------------------ Font impl
struct Font::Impl {
    std::vector<uint8_t> data;
    Reader r;
    std::map<uint32_t, std::pair<size_t, size_t>> tables;  // tag -> off,len
    size_t faceOff = 0;
    // cmap
    size_t cmapSub = 0;
    int cmapFmt = -1;
    // metrics
    std::vector<uint16_t> advances;  // per glyph, design units
    int numHMetrics = 0;
    // glyf
    std::vector<uint32_t> loca;
    size_t glyfOff = 0;
    // names
    std::map<uint32_t, std::string> glyphNames;       // gid -> name
    std::map<std::string, uint32_t> nameToGid;
    // kern table
    std::map<uint32_t, int> kernPairs;  // (left<<16|right) -> value
    // OpenType layout (parsed lazily into these)
    bool layoutParsed = false;
    std::map<uint32_t, int> gposKern;                    // pair -> xAdvance adj
    struct PairClass {  // GPOS PairPos format 2
        std::map<uint32_t, int> coverage;  // gid -> coverage index
        std::vector<int> class1, class2;   // gid -> class (size numGlyphs, sparse via map below)
        std::map<uint32_t, int> class1Map, class2Map;
        int class1Count = 0, class2Count = 0;
        std::vector<int> values;  // class1Count*class2Count xAdvance
    };
    std::vector<PairClass> gposKernClass;
    // GSUB ligatures: first gid -> list of (sequence of following gids, lig gid)
    std::map<uint32_t, std::vector<std::pair<std::vector<uint32_t>, uint32_t>>> ligatures;
    std::map<std::string, std::map<uint32_t, uint32_t>> gsubSingle;  // feature -> gid->gid
    // CFF
    struct Cff {
        bool present = false;
        size_t off = 0, len = 0;
        std::vector<std::pair<size_t, size_t>> charStrings;  // gid -> off,len (abs)
        std::vector<std::pair<size_t, size_t>> globalSubrs;
        std::vector<std::vector<std::pair<size_t, size_t>>> localSubrs;  // per FD
        std::vector<int> fdSelect;  // gid -> FD index
        std::vector<double> defaultWidths, nominalWidths;
        bool cidKeyed = false;
        // CFF2 (default instance only)
        bool cff2 = false;
        std::vector<int> regionCounts;  // vsindex -> variation region count
        std::vector<int> fdVsindex;     // per-FD default vsindex
    } cff;

    const std::pair<size_t, size_t>* table(const char* tag) const {
        auto it = tables.find(makeTag(tag));
        return it == tables.end() ? nullptr : &it->second;
    }
    void parseLayout() const;  // fills layout caches (mutable via const_cast)
};

bool parseCff(Font& font, Font::Impl& impl, size_t off, size_t len);
bool parseCff2(Font& font, Font::Impl& impl, size_t off, size_t len);
struct FontAccess {
    static void setFamily(Font& f, const std::string& fam, const std::string& full) {
        if (f.family_.empty()) f.family_ = fam;
        if (f.fullName_.empty()) f.fullName_ = full;
    }
    static void setUnitsPerEm(Font& f, int upem) { if (upem > 0) f.unitsPerEm_ = upem; }
    static const Font::Impl& impl(const Font& f) {
        f.impl_->parseLayout();
        return *f.impl_;
    }
};
Font::Font() : impl_(std::make_unique<Impl>()) {}
Font::~Font() = default;

namespace {
std::string utf16beToUtf8(const uint8_t* d, size_t n) {
    std::vector<uint32_t> cps;
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint32_t u = ((uint32_t)d[i] << 8) | d[i + 1];
        if (u >= 0xD800 && u <= 0xDBFF && i + 3 < n) {
            uint32_t lo = ((uint32_t)d[i + 2] << 8) | d[i + 3];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cps.push_back(0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
                i += 2;
                continue;
            }
        }
        cps.push_back(u);
    }
    return utf32ToUtf8(cps);
}
// MacRoman approx: ASCII + Latin-1 passthrough (names are usually ASCII).
std::string macRomanToUtf8(const uint8_t* d, size_t n) {
    std::vector<uint32_t> cps;
    for (size_t i = 0; i < n; ++i) cps.push_back(d[i]);
    return utf32ToUtf8(cps);
}
}  // namespace

bool Font::loadFromFile(const std::string& path, int faceIndex) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > (256L << 20)) { std::fclose(f); return false; }
    std::vector<uint8_t> data((size_t)size);
    bool ok = std::fread(data.data(), 1, data.size(), f) == data.size();
    std::fclose(f);
    if (!ok) return false;
    if (!loadFromMemory(data.data(), data.size(), faceIndex)) return false;
    sourcePath_ = path;
    return true;
}

bool Font::loadFromMemory(const uint8_t* data, size_t size, int faceIndex) {
    valid_ = false;
    isCff_ = false;
    isCff2_ = false;
    container_ = "sfnt";
    if (!data || size < 4) return false;
    // WOFF/WOFF2 containers are decoded to a reconstructed SFNT first;
    // everything downstream then works exactly as for TTF/OTF. This also
    // makes SVG @font-face WOFF/WOFF2 data URIs work via registerFontData.
    std::vector<uint8_t> decoded;
    {
        Reader probe{data, size};
        uint32_t sig = probe.u32(0);
        if (sig == makeTag("wOFF") || sig == makeTag("wOF2")) {
            bool ok = sig == makeTag("wOFF") ? decodeWoff(data, size, decoded)
                                             : decodeWoff2(data, size, decoded);
            if (!ok) return false;
            container_ = sig == makeTag("wOFF") ? "woff" : "woff2";
            data = decoded.data();
            size = decoded.size();
        }
    }
    impl_ = std::make_unique<Impl>();
    impl_->data.assign(data, data + size);
    impl_->r = Reader{impl_->data.data(), impl_->data.size()};
    const Reader& r = impl_->r;
    uint32_t magic = r.u32(0);
    size_t faceOff = 0;
    if (magic == makeTag("ttcf")) {
        if (container_ == "sfnt") container_ = "ttc";
        uint32_t numFonts = r.u32(8);
        if (faceIndex < 0 || (uint32_t)faceIndex >= numFonts) return false;
        faceOff = r.u32(12 + 4 * (size_t)faceIndex);
        if (!r.ok(faceOff, 12)) return false;
        magic = r.u32(faceOff);
    }
    impl_->faceOff = faceOff;
    bool bareCff = false;
    if (magic == 0x00010000 || magic == makeTag("true") || magic == makeTag("OTTO") ||
        magic == makeTag("typ1")) {
        int numTables = r.u16(faceOff + 4);
        for (int i = 0; i < numTables; ++i) {
            size_t rec = faceOff + 12 + 16 * (size_t)i;
            if (!r.ok(rec, 16)) break;
            uint32_t tag = r.tag(rec);
            size_t off = r.u32(rec + 8), len = r.u32(rec + 12);
            if (off <= r.n && len <= r.n - off) impl_->tables[tag] = {off, len};
        }
    } else if (r.u8(0) == 1 && r.u8(1) == 0 && r.u8(2) == 4) {
        bareCff = true;  // CFF header: major=1 minor=0 hdrSize=4
        impl_->tables[makeTag("CFF ")] = {0, size};
        container_ = "cff";
    } else if (r.u8(0) == 2 && r.u8(2) >= 5 && r.ok(0, 5)) {
        bareCff = true;  // bare CFF2 program: major=2, hdrSize, topDictLen
        impl_->tables[makeTag("CFF2")] = {0, size};
        container_ = "cff";
    } else {
        return false;
    }
    isCff_ = impl_->table("CFF ") != nullptr || impl_->table("CFF2") != nullptr;
    // head / maxp / hhea
    unitsPerEm_ = 1000;
    if (auto* head = impl_->table("head")) {
        unitsPerEm_ = r.u16(head->first + 18);
        if (unitsPerEm_ == 0) unitsPerEm_ = 1000;
    }
    if (auto* maxp = impl_->table("maxp")) numGlyphs_ = r.u16(maxp->first + 4);
    ascent_ = (int)(unitsPerEm_ * 0.8);
    descent_ = -(int)(unitsPerEm_ * 0.2);
    if (auto* hhea = impl_->table("hhea")) {
        ascent_ = r.i16(hhea->first + 4);
        descent_ = r.i16(hhea->first + 6);
        impl_->numHMetrics = r.u16(hhea->first + 34);
    }
    if (auto* os2 = impl_->table("OS/2")) {
        size_t o = os2->first;
        uint16_t fsSelection = r.u16(o + 62);
        italic_ = (fsSelection & 0x01) != 0;
        bold_ = (fsSelection & 0x20) != 0;
        uint16_t weight = r.u16(o + 4);
        if (weight >= 600) bold_ = true;
        if (r.u16(o) >= 2) {  // sTypoAscender/Descender
            int ta = r.i16(o + 68), td = r.i16(o + 70);
            if (ta != 0) { ascent_ = ta; descent_ = td; }
        }
    }
    if (auto* head = impl_->table("head")) {
        uint16_t macStyle = r.u16(head->first + 44);
        if (macStyle & 1) bold_ = true;
        if (macStyle & 2) italic_ = true;
    }
    // hmtx
    if (auto* hmtx = impl_->table("hmtx")) {
        int nh = std::min(impl_->numHMetrics, numGlyphs_);
        impl_->advances.assign(std::max(numGlyphs_, 0), 0);
        uint16_t last = (uint16_t)(unitsPerEm_ / 2);
        for (int i = 0; i < nh; ++i) {
            last = r.u16(hmtx->first + 4 * (size_t)i);
            impl_->advances[i] = last;
        }
        for (int i = nh; i < numGlyphs_; ++i) impl_->advances[i] = last;
    }
    // name table
    if (auto* name = impl_->table("name")) {
        size_t o = name->first;
        int count = r.u16(o + 2);
        size_t storage = o + r.u16(o + 4);
        std::map<int, std::string> best;       // nameID -> value
        std::map<int, int> bestScore;
        for (int i = 0; i < count; ++i) {
            size_t rec = o + 6 + 12 * (size_t)i;
            if (!r.ok(rec, 12)) break;
            int platform = r.u16(rec), encoding = r.u16(rec + 2);
            int lang = r.u16(rec + 4), nameId = r.u16(rec + 6);
            int len = r.u16(rec + 8), off = r.u16(rec + 10);
            if (!r.ok(storage + off, len) || len == 0) continue;
            std::string val;
            int score = 0;
            if (platform == 3 && (encoding == 1 || encoding == 10)) {
                val = utf16beToUtf8(r.d + storage + off, len);
                score = lang == 0x409 ? 3 : 2;
            } else if (platform == 0) {
                val = utf16beToUtf8(r.d + storage + off, len);
                score = 2;
            } else if (platform == 1 && encoding == 0) {
                val = macRomanToUtf8(r.d + storage + off, len);
                score = lang == 0 ? 1 : 0;
            } else continue;
            if (score > bestScore[nameId]) {
                bestScore[nameId] = score;
                best[nameId] = trimStr(val);
            }
        }
        family_ = best.count(16) ? best[16] : best[1];
        subfamily_ = best.count(17) ? best[17] : best[2];
        fullName_ = best[4];
        if (fullName_.empty()) fullName_ = family_;
        std::string sub = lowerStr(subfamily_);
        if (sub.find("bold") != std::string::npos) bold_ = true;
        if (sub.find("italic") != std::string::npos ||
            sub.find("oblique") != std::string::npos) italic_ = true;
    }
    // cmap: prefer (3,10) fmt12, then (0,*) fmt12, (3,1) fmt4, any fmt4/12/6/0
    if (auto* cmap = impl_->table("cmap")) {
        size_t o = cmap->first;
        int numSub = r.u16(o + 2);
        int bestScore = -1;
        for (int i = 0; i < numSub; ++i) {
            size_t rec = o + 4 + 8 * (size_t)i;
            if (!r.ok(rec, 8)) break;
            int platform = r.u16(rec), encoding = r.u16(rec + 2);
            size_t subOff = o + r.u32(rec + 4);
            if (!r.ok(subOff, 2)) continue;
            int fmt = r.u16(subOff);
            if (fmt != 0 && fmt != 4 && fmt != 6 && fmt != 12) continue;
            int score = fmt == 12 ? 40 : fmt == 4 ? 30 : 10;
            if (platform == 3 && encoding == 10) score += 5;
            else if (platform == 0) score += 4;
            else if (platform == 3 && encoding == 1) score += 3;
            else if (platform == 1) score += 1;
            if (score > bestScore) {
                bestScore = score;
                impl_->cmapSub = subOff;
                impl_->cmapFmt = fmt;
            }
        }
    }
    // loca / glyf
    if (auto* glyf = impl_->table("glyf")) {
        impl_->glyfOff = glyf->first;
        if (auto* loca = impl_->table("loca")) {
            if (auto* head = impl_->table("head")) {
                int fmt = r.i16(head->first + 50);
                impl_->loca.assign((size_t)numGlyphs_ + 1, 0);
                for (int i = 0; i <= numGlyphs_; ++i) {
                    impl_->loca[i] = fmt == 0 ? (uint32_t)r.u16(loca->first + 2 * (size_t)i) * 2
                                              : r.u32(loca->first + 4 * (size_t)i);
                }
            }
        }
    }
    // post format 2 glyph names
    if (auto* post = impl_->table("post")) {
        size_t o = post->first;
        if (r.u32(o) == 0x00020000) {
            int n = r.u16(o + 34);
            size_t idxOff = o + 36;
            size_t strOff = idxOff + 2 * (size_t)n;
            std::vector<std::string> custom;
            size_t p = strOff;
            // Custom names follow the index array; count unknown, read lazily
            // by walking Pascal strings until table end.
            size_t tableEnd = o + post->second;
            while (p < tableEnd) {
                int len = r.u8(p);
                if (p + 1 + len > tableEnd) break;
                custom.push_back(std::string((const char*)r.d + p + 1, (size_t)len));
                p += 1 + (size_t)len;
            }
            static const char* stdNames[] = {
                ".notdef",".null","nonmarkingreturn","space","exclam","quotedbl",
                "numbersign","dollar","percent","ampersand","quotesingle",
                "parenleft","parenright","asterisk","plus","comma","hyphen",
                "period","slash","zero","one","two","three","four","five","six",
                "seven","eight","nine","colon","semicolon","less","equal",
                "greater","question","at","A","B","C","D","E","F","G","H","I",
                "J","K","L","M","N","O","P","Q","R","S","T","U","V","W","X",
                "Y","Z","bracketleft","backslash","bracketright","asciicircum",
                "underscore","grave","a","b","c","d","e","f","g","h","i","j",
                "k","l","m","n","o","p","q","r","s","t","u","v","w","x","y",
                "z","braceleft","bar","braceright","asciitilde","Adieresis",
                "Aring","Ccedilla","Eacute","Ntilde","Odieresis","Udieresis",
                "aacute","agrave","acircumflex","adieresis","atilde","aring",
                "ccedilla","eacute","egrave","ecircumflex","edieresis","iacute",
                "igrave","icircumflex","idieresis","ntilde","oacute","ograve",
                "ocircumflex","odieresis","otilde","uacute","ugrave",
                "ucircumflex","udieresis","dagger","degree","cent","sterling",
                "section","bullet","paragraph","germandbls","registered",
                "copyright","trademark","acute","dieresis","notequal","AE",
                "Oslash","infinity","plusminus","lessequal","greaterequal","yen",
                "mu","partialdiff","summation","product","pi","integral",
                "ordfeminine","ordmasculine","Omega","ae","oslash","questiondown",
                "exclamdown","logicalnot","radical","florin","approxequal",
                "Delta","guillemotleft","guillemotright","ellipsis","nonbreakingspace",
                "Agrave","Atilde","Otilde","OE","oe","endash","emdash",
                "quotedblleft","quotedblright","quoteleft","quoteright","divide",
                "lozenge","ydieresis","Ydieresis","fraction","currency",
                "guilsinglleft","guilsinglright","fi","fl","daggerdbl",
                "periodcentered","quotesinglbase","quotedblbase","perthousand",
                "Acircumflex","Ecircumflex","Aacute","Edieresis","Egrave","Iacute",
                "Icircumflex","Idieresis","Igrave","Oacute","Ocircumflex",
                "apple","Ograve","Uacute","Ucircumflex","Ugrave","dotlessi",
                "circumflex","tilde","macron","breve","dotaccent","ring",
                "cedilla","hungarumlaut","ogonek","caron","Lslash","lslash",
                "Scaron","scaron","Zcaron","zcaron","brokenbar","Eth","eth",
                "Yacute","yacute","Thorn","thorn","minus","multiply","onesuperior",
                "twosuperior","threesuperior","onehalf","onequarter","threequarters",
                "franc","Gbreve","gbreve","Idotaccent","Scedilla","scedilla",
                "Cacute","cacute","Ccaron","ccaron","dcroat"};
            const int nStd = (int)(sizeof(stdNames) / sizeof(stdNames[0]));
            for (int i = 0; i < n && i < numGlyphs_; ++i) {
                int idx = r.u16(idxOff + 2 * (size_t)i);
                std::string nm;
                if (idx < nStd) nm = stdNames[idx];
                else if (idx - nStd < (int)custom.size()) nm = custom[idx - nStd];
                if (!nm.empty() && nm != ".notdef") {
                    impl_->glyphNames[(uint32_t)i] = nm;
                    impl_->nameToGid.emplace(nm, (uint32_t)i);
                }
            }
        }
    }
    // kern table (format 0 subtables, horizontal)
    if (auto* kern = impl_->table("kern")) {
        size_t o = kern->first;
        int version = r.u16(o);
        if (version == 0) {
            int nSub = r.u16(o + 2);
            size_t p = o + 4;
            for (int s = 0; s < nSub && r.ok(p, 6); ++s) {
                int subLen = r.u16(p + 2);
                int coverage = r.u16(p + 4);
                int fmt = coverage >> 8;
                bool horizontal = (coverage & 1) != 0;
                if (fmt == 0 && horizontal) {
                    int nPairs = r.u16(p + 6);
                    for (int i = 0; i < nPairs; ++i) {
                        size_t rec = p + 14 + 6 * (size_t)i;
                        if (!r.ok(rec, 6)) break;
                        uint32_t key = ((uint32_t)r.u16(rec) << 16) | r.u16(rec + 2);
                        impl_->kernPairs[key] = r.i16(rec + 4);
                    }
                }
                if (subLen <= 0) break;
                p += (size_t)subLen;
            }
        }
    }
    // CFF/CFF2 parse (also sets numGlyphs for bare CFF)
    if (isCff_) {
        auto* cff2Tab = impl_->table("CFF2");
        auto* cffTab = cff2Tab ? cff2Tab : impl_->table("CFF ");
        bool parsed = cff2Tab ? parseCff2(*this, *impl_, cffTab->first, cffTab->second)
                              : parseCff(*this, *impl_, cffTab->first, cffTab->second);
        if (!parsed) {
            if (bareCff) return false;
            isCff_ = false;
        } else if (bareCff) {
            numGlyphs_ = (int)impl_->cff.charStrings.size();
            impl_->advances.assign((size_t)std::max(numGlyphs_, 0),
                                    (uint16_t)(unitsPerEm_ / 2));
        }
        isCff2_ = impl_->cff.cff2;
        if (isCff2_ && numGlyphs_ <= 0)
            numGlyphs_ = (int)impl_->cff.charStrings.size();
    }
    if (numGlyphs_ <= 0) return false;
    valid_ = true;
    return true;
}

uint32_t Font::glyphId(uint32_t cp) const {
    if (!valid_ || impl_->cmapFmt < 0) return 0;
    const Reader& r = impl_->r;
    size_t o = impl_->cmapSub;
    switch (impl_->cmapFmt) {
        case 0:
            return cp < 256 ? r.u8(o + 6 + cp) : 0;
        case 6: {
            if (cp < r.u16(o + 6) || cp >= (uint32_t)r.u16(o + 6) + r.u16(o + 8)) return 0;
            return r.u16(o + 10 + 2 * (cp - r.u16(o + 6)));
        }
        case 4: {
            if (cp > 0xFFFF) return 0;
            int segCount = r.u16(o + 6) / 2;
            size_t endOff = o + 14;
            int seg = -1;
            for (int i = 0; i < segCount; ++i) {
                if (cp <= r.u16(endOff + 2 * (size_t)i)) { seg = i; break; }
            }
            if (seg < 0) return 0;
            size_t startOff = endOff + 2 * (size_t)segCount + 2;
            uint32_t start = r.u16(startOff + 2 * (size_t)seg);
            if (cp < start) return 0;
            size_t deltaOff = startOff + 2 * (size_t)segCount;
            int delta = r.i16(deltaOff + 2 * (size_t)seg);
            size_t rangeOff = deltaOff + 2 * (size_t)segCount;
            uint16_t rangeOffset = r.u16(rangeOff + 2 * (size_t)seg);
            if (rangeOffset == 0) return (uint32_t)((cp + delta) & 0xFFFF);
            size_t glyphOff = rangeOff + 2 * (size_t)seg + rangeOffset +
                              2 * (cp - start);
            uint16_t gid = r.u16(glyphOff);
            if (gid != 0) gid = (uint16_t)((gid + delta) & 0xFFFF);
            return gid;
        }
        case 12: {
            uint32_t nGroups = r.u32(o + 12);
            size_t lo = 0, hi = nGroups;
            while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                size_t rec = o + 16 + 12 * mid;
                uint32_t start = r.u32(rec), end = r.u32(rec + 4);
                if (cp < start) hi = mid;
                else if (cp > end) lo = mid + 1;
                else return r.u32(rec + 8) + (cp - start);
            }
            return 0;
        }
    }
    return 0;
}
uint32_t Font::glyphIdByName(const std::string& name) const {
    auto it = impl_->nameToGid.find(name);
    return it == impl_->nameToGid.end() ? 0 : it->second;
}
std::string Font::glyphName(uint32_t gid) const {
    auto it = impl_->glyphNames.find(gid);
    return it == impl_->glyphNames.end() ? std::string() : it->second;
}
double Font::advance(uint32_t gid) const {
    if (gid < impl_->advances.size()) return impl_->advances[gid];
    return unitsPerEm_ / 2.0;
}

// ------------------------------------------------------------------ glyf
namespace {
struct GlyphPoint { double x, y; bool on; };
// Collect simple-glyph contours (already transformed). Returns false if the
// glyph has no outline. Composite glyphs recurse with their transforms.
bool glyfContours(const Font::Impl& impl, uint32_t gid, double a, double b,
                  double c, double d, double e, double f, int depth,
                  std::vector<std::vector<GlyphPoint>>& contours) {
    if (depth > 8 || gid + 1 >= impl.loca.size()) return false;
    uint32_t start = impl.loca[gid], end = impl.loca[gid + 1];
    if (end <= start) return false;
    const Reader& r = impl.r;
    size_t o = impl.glyfOff + start;
    if (!r.ok(o, 10)) return false;
    int numContours = r.i16(o);
    auto xf = [&](double x, double y) {
        return GlyphPoint{a * x + c * y + e, b * x + d * y + f, true};
    };
    if (numContours >= 0) {
        size_t p = o + 10;
        std::vector<int> endPts;
        for (int i = 0; i < numContours; ++i) endPts.push_back(r.u16(p + 2 * (size_t)i));
        p += 2 * (size_t)numContours;
        int instrLen = r.u16(p);
        p += 2 + (size_t)instrLen;
        int totalPts = endPts.empty() ? 0 : endPts.back() + 1;
        std::vector<uint8_t> flags;
        while ((int)flags.size() < totalPts && r.ok(p, 1)) {
            uint8_t fl = r.u8(p++);
            flags.push_back(fl);
            if (fl & 0x08) {
                int rep = r.u8(p++);
                for (int i = 0; i < rep; ++i) flags.push_back(fl);
            }
        }
        if ((int)flags.size() < totalPts) return false;
        std::vector<double> xs(totalPts), ys(totalPts);
        double x = 0;
        for (int i = 0; i < totalPts; ++i) {
            uint8_t fl = flags[i];
            if (fl & 0x02) { int v = r.u8(p++); x += (fl & 0x10) ? v : -v; }
            else if (!(fl & 0x10)) { x += r.i16(p); p += 2; }
            xs[i] = x;
        }
        double y = 0;
        for (int i = 0; i < totalPts; ++i) {
            uint8_t fl = flags[i];
            if (fl & 0x04) { int v = r.u8(p++); y += (fl & 0x20) ? v : -v; }
            else if (!(fl & 0x20)) { y += r.i16(p); p += 2; }
            ys[i] = y;
        }
        int first = 0;
        bool any = false;
        for (int ci = 0; ci < numContours; ++ci) {
            std::vector<GlyphPoint> contour;
            for (int i = first; i <= endPts[ci] && i < totalPts; ++i) {
                GlyphPoint pt = xf(xs[i], ys[i]);
                pt.on = (flags[i] & 0x01) != 0;
                contour.push_back(pt);
            }
            first = endPts[ci] + 1;
            if (!contour.empty()) { contours.push_back(contour); any = true; }
        }
        return any;
    }
    // Composite glyph.
    size_t p = o + 10;
    bool any = false;
    std::vector<GlyphPoint> accumulated;  // for point-matching components
    for (;;) {
        if (!r.ok(p, 4)) break;
        uint16_t flags = r.u16(p);
        uint16_t compGid = r.u16(p + 2);
        p += 4;
        double arg1, arg2;
        if (flags & 0x0001) { arg1 = r.i16(p); arg2 = r.i16(p + 2); p += 4; }
        else { arg1 = r.i8(p); arg2 = r.i8(p + 1); p += 2; }
        double ca = 1, cb = 0, cc = 0, cd = 1;
        const double kF2Dot14 = 1.0 / 16384.0;
        if (flags & 0x0008) { ca = cd = r.i16(p) * kF2Dot14; p += 2; }
        else if (flags & 0x0040) {
            ca = r.i16(p) * kF2Dot14; cd = r.i16(p + 2) * kF2Dot14; p += 4;
        } else if (flags & 0x0080) {
            ca = r.i16(p) * kF2Dot14; cb = r.i16(p + 2) * kF2Dot14;
            cc = r.i16(p + 4) * kF2Dot14; cd = r.i16(p + 6) * kF2Dot14; p += 8;
        }
        // Component transform: scale/rotate then offset, then parent transform.
        // Parent: (a b; c d) as x'=a*x+c*y+e, y'=b*x+d*y+f.
        double na = a * ca + c * cb, nb = b * ca + d * cb;
        double nc = a * cc + c * cd, nd = b * cc + d * cd;
        double ne, nf;
        std::vector<std::vector<GlyphPoint>> sub;
        if (flags & 0x0002) {  // args are xy offsets (in parent glyph space)
            ne = a * arg1 + c * arg2 + e;
            nf = b * arg1 + d * arg2 + f;
            if (glyfContours(impl, compGid, na, nb, nc, nd, ne, nf, depth + 1, sub))
                any = true;
        } else {  // args are point numbers: align comp point arg2 to parent point arg1
            std::vector<std::vector<GlyphPoint>> raw;
            glyfContours(impl, compGid, na, nb, nc, nd, 0, 0, depth + 1, raw);
            std::vector<GlyphPoint> compPts;
            for (auto& ct : raw) for (auto& pt : ct) compPts.push_back(pt);
            double dx = 0, dy = 0;
            int parentIdx = (int)arg1, compIdx = (int)arg2;
            if (parentIdx >= 0 && parentIdx < (int)accumulated.size() &&
                compIdx >= 0 && compIdx < (int)compPts.size()) {
                dx = accumulated[parentIdx].x - compPts[compIdx].x;
                dy = accumulated[parentIdx].y - compPts[compIdx].y;
            }
            sub = raw;
            for (auto& ct : sub)
                for (auto& pt : ct) { pt.x += dx; pt.y += dy; }
            if (!sub.empty()) any = true;
        }
        for (auto& ct : sub) {
            for (auto& pt : ct) accumulated.push_back(pt);
            contours.push_back(ct);
        }
        if (!(flags & 0x0020)) break;  // MORE_COMPONENTS
    }
    return any;
}
void emitContours(const std::vector<std::vector<GlyphPoint>>& contours,
                  OutlineSink& sink) {
    for (const auto& contour : contours) {
        if (contour.empty()) continue;
        // TrueType quadratic contours with implied on-curve points.
        size_t n = contour.size();
        GlyphPoint start;
        size_t idx;
        if (contour[0].on) { start = contour[0]; idx = 1; }
        else if (contour[n - 1].on) { start = contour[n - 1]; idx = 0; }
        else {
            start = {(contour[0].x + contour[n - 1].x) / 2,
                     (contour[0].y + contour[n - 1].y) / 2, true};
            idx = 0;
        }
        sink.moveTo(start.x, start.y);
        GlyphPoint cur = start;
        for (size_t k = 0; k < n; ++k) {
            GlyphPoint pt = contour[(idx + k) % n];
            if (pt.on) {
                sink.lineTo(pt.x, pt.y);
                cur = pt;
            } else {
                GlyphPoint next = contour[(idx + k + 1) % n];
                GlyphPoint end = next.on ? next
                    : GlyphPoint{(pt.x + next.x) / 2, (pt.y + next.y) / 2, true};
                sink.quadTo(pt.x, pt.y, end.x, end.y);
                cur = end;
                if (next.on) ++k;  // consumed the on-curve endpoint
            }
            (void)cur;
        }
        sink.closePath();
    }
}
}  // namespace

// ------------------------------------------------------------------ CFF
namespace {
// CFF INDEX: returns entries as absolute (off,len); next = offset after INDEX.
std::vector<std::pair<size_t, size_t>> cffIndex(const Reader& r, size_t off,
                                                size_t& next) {
    std::vector<std::pair<size_t, size_t>> out;
    next = off;
    if (!r.ok(off, 2)) return out;
    int count = r.u16(off);
    if (count == 0) { next = off + 2; return out; }
    int offSize = r.u8(off + 2);
    if (offSize < 1 || offSize > 4) return out;
    size_t offsAt = off + 3;
    auto readOff = [&](int i) {
        size_t p = offsAt + (size_t)i * offSize;
        uint32_t v = 0;
        for (int k = 0; k < offSize; ++k) v = (v << 8) | r.u8(p + k);
        return v;
    };
    size_t dataAt = offsAt + (size_t)(count + 1) * offSize;
    for (int i = 0; i < count; ++i) {
        uint32_t o1 = readOff(i), o2 = readOff(i + 1);
        if (o1 == 0 || o2 < o1) { out.push_back({dataAt, 0}); continue; }
        out.push_back({dataAt + o1 - 1, o2 - o1});
    }
    next = dataAt + readOff(count) - 1;
    return out;
}
// CFF2 INDEX: like CFF INDEX but the count is a 32-bit Card32.
std::vector<std::pair<size_t, size_t>> cff2Index(const Reader& r, size_t off,
                                                 size_t& next) {
    std::vector<std::pair<size_t, size_t>> out;
    next = off;
    if (!r.ok(off, 4)) return out;
    uint32_t count = r.u32(off);
    if (count == 0) { next = off + 4; return out; }
    if (count > (1u << 20) || !r.ok(off, 5)) return out;
    int offSize = r.u8(off + 4);
    if (offSize < 1 || offSize > 4) return out;
    size_t offsAt = off + 5;
    auto readOff = [&](uint32_t i) {
        size_t p = offsAt + (size_t)i * offSize;
        uint32_t v = 0;
        for (int k = 0; k < offSize; ++k) v = (v << 8) | r.u8(p + k);
        return v;
    };
    size_t dataAt = offsAt + (size_t)(count + 1) * offSize;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t o1 = readOff(i), o2 = readOff(i + 1);
        if (o1 == 0 || o2 < o1) { out.push_back({dataAt, 0}); continue; }
        out.push_back({dataAt + o1 - 1, o2 - o1});
    }
    next = dataAt + readOff(count) - 1;
    return out;
}
// Blend context for CFF2 DICTs: vsindex selects a region-count entry;
// at the default instance all blend scalars are 0, so a blend collapses
// to its base values.
struct DictBlend {
    const std::vector<int>* regionCounts = nullptr;
    int vsindex = 0;
    int regionCount() const {
        if (!regionCounts || vsindex < 0 ||
            vsindex >= (int)regionCounts->size())
            return 0;
        return (*regionCounts)[vsindex];
    }
};
// DICT operand/operator stream. Callback: op code (12xx encoded as 1200+xx),
// operands accumulated since last operator. With a DictBlend context,
// CFF2 vsindex (22) updates it and blend (23) collapses the stack to
// the base values instead of invoking the callback.
template <typename F>
void cffDict(const Reader& r, size_t off, size_t len, F&& onOp,
             DictBlend* blend = nullptr) {
    std::vector<double> stack;
    size_t p = off, end = off + len;
    while (p < end && r.ok(p, 1)) {
        uint8_t b = r.u8(p);
        // DICT operators are 0..21, 12 xx, and (CFF2) 22 vsindex,
        // 23 blend, 24 VarStore, 25 maxstack. Operands start at 28.
        if (b <= 21 || (blend && b >= 22 && b <= 25)) {
            int op = b;
            ++p;
            if (b == 12 && p < end) op = 1200 + r.u8(p++);
            if (blend && op == 22) {  // vsindex
                if (!stack.empty()) blend->vsindex = (int)stack.back();
                onOp(op, stack);
                stack.clear();
                continue;
            }
            if (blend && op == 23) {  // blend: v1..vn deltas... n blend
                if (!stack.empty()) {
                    int n = (int)stack.back();
                    int k = blend->regionCount();
                    if (n >= 0 && (int)stack.size() >= n + n * k + 1) {
                        std::vector<double> base(
                            stack.end() - 1 - n - n * k,
                            stack.end() - 1 - n * k);
                        stack.erase(stack.end() - 1 - n - n * k, stack.end());
                        stack.insert(stack.end(), base.begin(), base.end());
                    } else {
                        stack.clear();
                    }
                }
                continue;
            }
            onOp(op, stack);
            stack.clear();
        } else if (b == 28) {
            stack.push_back(r.i16(p + 1));
            p += 3;
        } else if (b == 29) {
            stack.push_back(r.i32(p + 1));
            p += 5;
        } else if (b == 30) {  // real number, nibble encoded
            ++p;
            std::string s;
            bool done = false;
            while (p < end && !done) {
                uint8_t byte = r.u8(p++);
                for (int half = 0; half < 2 && !done; ++half) {
                    int nib = half == 0 ? byte >> 4 : byte & 0xF;
                    if (nib < 10) s += (char)('0' + nib);
                    else if (nib == 10) s += '.';
                    else if (nib == 11) s += 'E';
                    else if (nib == 12) s += "E-";
                    else if (nib == 14) s += '-';
                    else if (nib == 15) done = true;
                }
            }
            stack.push_back(std::strtod(s.c_str(), nullptr));
        } else if (b >= 32 && b <= 246) {
            stack.push_back(b - 139);
            ++p;
        } else if (b >= 247 && b <= 250) {
            stack.push_back((b - 247) * 256 + r.u8(p + 1) + 108);
            p += 2;
        } else if (b >= 251 && b <= 254) {
            stack.push_back(-(b - 251) * 256 - r.u8(p + 1) - 108);
            p += 2;
        } else {
            ++p;  // reserved (255 in charstrings is fixed-point; not in DICTs)
        }
    }
}
const char* cffStandardString(int sid) {
    static const char* stdStr[] = {
        ".notdef","space","exclam","quotedbl","numbersign","dollar","percent",
        "ampersand","quoteright","parenleft","parenright","asterisk","plus",
        "comma","hyphen","period","slash","zero","one","two","three","four",
        "five","six","seven","eight","nine","colon","semicolon","less",
        "equal","greater","question","at","A","B","C","D","E","F","G","H",
        "I","J","K","L","M","N","O","P","Q","R","S","T","U","V","W","X","Y",
        "Z","bracketleft","backslash","bracketright","asciicircum","underscore",
        "quoteleft","a","b","c","d","e","f","g","h","i","j","k","l","m","n",
        "o","p","q","r","s","t","u","v","w","x","y","z","braceleft","bar",
        "braceright","asciitilde","exclamdown","cent","sterling","fraction",
        "yen","florin","section","currency","quotesingle","quotedblleft",
        "guillemotleft","guilsinglleft","guilsinglright","fi","fl","endash",
        "dagger","daggerdbl","periodcentered","paragraph","bullet",
        "quotesinglbase","quotedblbase","quotedblright","guillemotright",
        "ellipsis","perthousand","questiondown","grave","acute","circumflex",
        "tilde","macron","breve","dotaccent","dieresis","ring","cedilla",
        "hungarumlaut","ogonek","caron","emdash","AE","ordfeminine","Lslash",
        "Oslash","OE","ordmasculine","ae","dotlessi","lslash","oslash","oe",
        "germandbls","onesuperior","logicalnot","mu","trademark","Eth",
        "onehalf","plusminus","Thorn","onequarter","divide","brokenbar",
        "degree","thorn","threequarters","twosuperior","registered","minus",
        "eth","multiply","threesuperior","copyright","Aacute","Acircumflex",
        "Adieresis","Agrave","Aring","Atilde","Ccedilla","Eacute",
        "Ecircumflex","Edieresis","Egrave","Iacute","Icircumflex","Idieresis",
        "Igrave","Ntilde","Oacute","Ocircumflex","Odieresis","Ograve",
        "Otilde","Scaron","Uacute","Ucircumflex","Udieresis","Ugrave",
        "Yacute","Ydieresis","Zcaron","aacute","acircumflex","adieresis",
        "agrave","aring","atilde","ccedilla","eacute","ecircumflex",
        "edieresis","egrave","iacute","icircumflex","idieresis","igrave",
        "ntilde","oacute","ocircumflex","odieresis","ograve","otilde",
        "scaron","uacute","ucircumflex","udieresis","ugrave","yacute",
        "ydieresis","zcaron","exclamsmall","Hungarumlautsmall","centoldstyle",
        "dollaroldstyle","dollarsuperior","ampersandsmall","Acutesmall",
        "parenleftsuperior","parenrightsuperior","twodotenleader","onedotenleader",
        "zerooldstyle","oneoldstyle","twooldstyle","threeoldstyle","fouroldstyle",
        "fiveoldstyle","sixoldstyle","sevenoldstyle","eightoldstyle",
        "nineoldstyle","commasuperior","threequartersemdash","periodsuperior",
        "questionsmall","asuperior","bsuperior","centsuperior","dsuperior",
        "esuperior","isuperior","lsuperior","msuperior","nsuperior",
        "osuperior","rsuperior","ssuperior","tsuperior","ff","ffi","ffl",
        "parenleftinferior","parenrightinferior","Circumflexsmall","hyphensuperior",
        "Gravesmall","Asmall","Bsmall","Csmall","Dsmall","Esmall","Fsmall",
        "Gsmall","Hsmall","Ismall","Jsmall","Ksmall","Lsmall","Msmall",
        "Nsmall","Osmall","Psmall","Qsmall","Rsmall","Ssmall","Tsmall",
        "Usmall","Vsmall","Wsmall","Xsmall","Ysmall","Zsmall","colonmonetary",
        "onefitted","rupiah","Tildesmall","exclamdownsmall","centoldstyle",
        "Lslashsmall","Scaronsmall","Zcaronsmall","Dieresissmall","Brevesmall",
        "Caronsmall","Dotaccentsmall","Macronsmall","figuredash","hypheninferior",
        "Ogoneksmall","Ringsmall","Cedillasmall","oneeighth","threeeighths",
        "fiveeighths","seveneighths","onethird","twothirds","zerosuperior",
        "foursuperior","fivesuperior","sixsuperior","sevensuperior",
        "eightsuperior","ninesuperior","zeroinferior","oneinferior",
        "twoinferior","threeinferior","fourinferior","fiveinferior",
        "sixinferior","seveninferior","eightinferior","nineinferior",
        "centinferior","dollarinferior","periodinferior","commainferior",
        "Agravesmall","Aacutesmall","Acircumflexsmall","Atildesmall",
        "Adieresissmall","Aringsmall","AEsmall","Ccedillasmall","Egravesmall",
        "Eacutesmall","Ecircumflexsmall","Edieresissmall","Igravesmall",
        "Iacutesmall","Icircumflexsmall","Idieresissmall","Ethsmall",
        "Ntildesmall","Ogravesmall","Oacutesmall","Ocircumflexsmall",
        "Otildesmall","Odieresissmall","OEsmall","Oslashsmall","Ugravesmall",
        "Uacutesmall","Ucircumflexsmall","Udieresissmall","Yacutesmall",
        "Thornsmall","Ydieresissmall","001.000","001.001","001.002","001.003",
        "Black","Bold","Book","Light","Medium","Regular","Roman","Semibold"};
    const int n = (int)(sizeof(stdStr) / sizeof(stdStr[0]));
    return sid >= 0 && sid < n ? stdStr[sid] : "";
}
}  // namespace

bool parseCff(Font& font, Font::Impl& impl, size_t off, size_t len) {
    const Reader& r = impl.r;
    if (!r.ok(off, 4) || r.u8(off) != 1) return false;
    int hdrSize = r.u8(off + 2);
    size_t p = off + hdrSize;
    size_t next = p;
    auto nameIndex = cffIndex(r, p, next);       // Name INDEX
    auto topIndex = cffIndex(r, next, next);     // Top DICT INDEX
    auto stringIndex = cffIndex(r, next, next);  // String INDEX
    auto globalSubrs = cffIndex(r, next, next);  // Global Subr INDEX
    if (topIndex.empty()) return false;
    impl.cff.present = true;
    impl.cff.off = off;
    impl.cff.len = len;
    impl.cff.globalSubrs = globalSubrs;
    auto sidString = [&](int sid) -> std::string {
        const char* s = cffStandardString(sid);
        if (s[0]) return s;
        int custom = sid - 391;
        if (custom >= 0 && custom < (int)stringIndex.size()) {
            auto e = stringIndex[custom];
            return std::string((const char*)r.d + e.first, e.second);
        }
        return "";
    };
    if (!nameIndex.empty()) {
        std::string psName((const char*)r.d + nameIndex[0].first, nameIndex[0].second);
        FontAccess::setFamily(font, psName, psName);
    }
    // Top DICT
    size_t charStringsOff = 0, charsetOff = 0, privateOff = 0, privateLen = 0;
    size_t fdArrayOff = 0, fdSelectOff = 0;
    double fontMatrixScale = 0;
    cffDict(r, topIndex[0].first, topIndex[0].second,
            [&](int op, const std::vector<double>& st) {
                if (op == 17 && !st.empty()) charStringsOff = off + (size_t)st[0];
                else if (op == 15 && !st.empty()) charsetOff = (size_t)st[0];
                else if (op == 18 && st.size() >= 2) {
                    privateLen = (size_t)st[0];
                    privateOff = off + (size_t)st[1];
                } else if (op == 1236 && !st.empty()) fdArrayOff = off + (size_t)st[0];
                else if (op == 1237 && !st.empty()) fdSelectOff = off + (size_t)st[0];
                else if (op == 1230 && st.size() >= 4) {  // ROS: CID-keyed
                    impl.cff.cidKeyed = true;
                } else if (op == 1207 && st.size() >= 6) {  // FontMatrix
                    fontMatrixScale = st[0];
                } else if (op == 1 && !st.empty()) {  // FullName SID
                    std::string full = sidString((int)st[0]);
                    FontAccess::setFamily(font, full, full);
                } else if (op == 2 && !st.empty()) {  // FamilyName SID
                    FontAccess::setFamily(font, sidString((int)st[0]), "");
                }
            });
    if (fontMatrixScale > 0)
        FontAccess::setUnitsPerEm(font, (int)std::lround(1.0 / fontMatrixScale));
    if (charStringsOff == 0) return false;
    size_t csNext;
    impl.cff.charStrings = cffIndex(r, charStringsOff, csNext);
    int numGlyphs = (int)impl.cff.charStrings.size();
    // Charset -> glyph names (non-CID) / CIDs (CID-keyed: names not available)
    if (!impl.cff.cidKeyed && charsetOff > 1) {
        size_t co = off + charsetOff;
        int fmt = r.u8(co);
        std::vector<int> sids(numGlyphs, 0);
        if (fmt == 0) {
            for (int i = 1; i < numGlyphs; ++i) sids[i] = r.u16(co + 1 + 2 * (size_t)(i - 1));
        } else if (fmt == 1 || fmt == 2) {
            size_t q = co + 1;
            int gid = 1;
            while (gid < numGlyphs && r.ok(q, 3)) {
                int first = r.u16(q);
                int left = fmt == 1 ? r.u8(q + 2) : r.u16(q + 2);
                q += fmt == 1 ? 3 : 4;
                for (int k = 0; k <= left && gid < numGlyphs; ++k)
                    sids[gid++] = first + k;
            }
        }
        for (int i = 1; i < numGlyphs; ++i) {
            std::string nm = sidString(sids[i]);
            if (!nm.empty()) {
                impl.glyphNames[(uint32_t)i] = nm;
                impl.nameToGid.emplace(nm, (uint32_t)i);
            }
        }
    }
    // Private DICT(s): local subrs + widths. FDArray for CID fonts.
    auto parsePrivate = [&](size_t pOff, size_t pLen, int fdIndex) {
        size_t subrsOff = 0;
        double defW = 0, nomW = 0;
        cffDict(r, pOff, pLen, [&](int op, const std::vector<double>& st) {
            if (op == 19 && !st.empty()) subrsOff = pOff + (size_t)st[0];
            else if (op == 20 && !st.empty()) defW = st[0];
            else if (op == 21 && !st.empty()) nomW = st[0];
        });
        if (fdIndex >= (int)impl.cff.localSubrs.size()) {
            impl.cff.localSubrs.resize(fdIndex + 1);
            impl.cff.defaultWidths.resize(fdIndex + 1, 0);
            impl.cff.nominalWidths.resize(fdIndex + 1, 0);
        }
        impl.cff.defaultWidths[fdIndex] = defW;
        impl.cff.nominalWidths[fdIndex] = nomW;
        if (subrsOff) {
            size_t n2;
            impl.cff.localSubrs[fdIndex] = cffIndex(r, subrsOff, n2);
        }
    };
    if (fdArrayOff) {
        size_t n2;
        auto fdIndex = cffIndex(r, fdArrayOff, n2);
        for (size_t fd = 0; fd < fdIndex.size(); ++fd) {
            size_t fPrivateOff = 0, fPrivateLen = 0;
            cffDict(r, fdIndex[fd].first, fdIndex[fd].second,
                    [&](int op, const std::vector<double>& st) {
                        if (op == 18 && st.size() >= 2) {
                            fPrivateLen = (size_t)st[0];
                            fPrivateOff = off + (size_t)st[1];
                        }
                    });
            if (fPrivateOff) parsePrivate(fPrivateOff, fPrivateLen, (int)fd);
            else parsePrivate(0, 0, (int)fd);
        }
        // FDSelect
        impl.cff.fdSelect.assign(numGlyphs, 0);
        if (fdSelectOff) {
            int fmt = r.u8(fdSelectOff);
            if (fmt == 0) {
                for (int i = 0; i < numGlyphs; ++i)
                    impl.cff.fdSelect[i] = r.u8(fdSelectOff + 1 + i);
            } else if (fmt == 3) {
                int nRanges = r.u16(fdSelectOff + 1);
                size_t q = fdSelectOff + 3;
                for (int i = 0; i < nRanges; ++i) {
                    int first = r.u16(q);
                    int fd = r.u8(q + 2);
                    int sentinel = r.u16(q + 3);
                    for (int g = first; g < sentinel && g < numGlyphs; ++g)
                        impl.cff.fdSelect[g] = fd;
                    q += 3;
                }
            }
        }
    } else if (privateOff) {
        parsePrivate(privateOff, privateLen, 0);
    } else {
        parsePrivate(0, 0, 0);
    }
    if (impl.cff.localSubrs.empty()) impl.cff.localSubrs.resize(1);
    return true;
}

// CFF2 parser (default instance). Layout: header (major=2, minor,
// headerSize, topDictLength u16), Top DICT, Global Subr INDEX (Card32
// count), then CharStrings / FDArray / FDSelect / VarStore at offsets
// from the Top DICT. No Name/String INDEX, no charset (glyph order is
// CID order), no widths in charstrings (hmtx supplies advances).
bool parseCff2(Font& font, Font::Impl& impl, size_t off, size_t len) {
    const Reader& r = impl.r;
    if (!r.ok(off, 5) || r.u8(off) != 2) return false;
    int hdrSize = r.u8(off + 2);
    size_t topDictLen = r.u16(off + 3);
    if (hdrSize < 5 || off + hdrSize + topDictLen > off + len) return false;
    impl.cff.present = true;
    impl.cff.cff2 = true;
    impl.cff.off = off;
    impl.cff.len = len;
    impl.cff.cidKeyed = true;  // no charset/glyph names in CFF2
    size_t next = 0;
    impl.cff.globalSubrs = cff2Index(r, off + hdrSize + topDictLen, next);
    size_t charStringsOff = 0, fdArrayOff = 0, fdSelectOff = 0, varStoreOff = 0;
    size_t privateOff = 0, privateLen = 0;
    double fontMatrixScale = 0;
    // Two passes: VarStore first so Top DICT blends (e.g. FontMatrix)
    // collapse with the right region counts in the second pass.
    {
        DictBlend probe{&impl.cff.regionCounts, 0};
        cffDict(r, off + hdrSize, topDictLen,
                [&](int op, const std::vector<double>& st) {
                    if (op == 24 && !st.empty()) varStoreOff = off + (size_t)st[0];
                },
                &probe);
    }
    // VarStore: u16 length, then ItemVariationStore. Only the per-
    // vsindex region counts matter at the default instance (blend
    // scalars are all zero there); fvar defaults need no handling.
    if (varStoreOff && r.ok(varStoreOff, 2)) {
        size_t vs = varStoreOff + 2;  // skip length
        // format u16, varRegionListOffset u32, itemVariationDataCount u16
        if (r.ok(vs, 8)) {
            int ivdCount = r.u16(vs + 6);
            for (int i = 0; i < ivdCount; ++i) {
                size_t ivd = vs + r.u32(vs + 8 + 4 * (size_t)i);
                // itemCount u16, shortDeltaCount u16, regionIndexCount u16
                impl.cff.regionCounts.push_back(r.u16(ivd + 4));
            }
        }
    }
    DictBlend topBlend{&impl.cff.regionCounts, 0};
    cffDict(r, off + hdrSize, topDictLen,
            [&](int op, const std::vector<double>& st) {
                if (op == 17 && !st.empty()) charStringsOff = off + (size_t)st[0];
                else if (op == 1236 && !st.empty()) fdArrayOff = off + (size_t)st[0];
                else if (op == 1237 && !st.empty()) fdSelectOff = off + (size_t)st[0];
                else if (op == 18 && st.size() >= 2) {
                    privateLen = (size_t)st[0];
                    privateOff = off + (size_t)st[1];
                } else if (op == 1207 && !st.empty()) fontMatrixScale = st[0];
            },
            &topBlend);
    if (fontMatrixScale > 0)
        FontAccess::setUnitsPerEm(font, (int)std::lround(1.0 / fontMatrixScale));
    if (charStringsOff == 0) return false;
    size_t csNext = 0;
    impl.cff.charStrings = cff2Index(r, charStringsOff, csNext);
    int numGlyphs = (int)impl.cff.charStrings.size();
    if (numGlyphs == 0) return false;
    auto parsePrivate = [&](size_t pOff, size_t pLen, int fdIndex) {
        size_t subrsOff = 0;
        DictBlend blend{&impl.cff.regionCounts, 0};
        if (pOff && pLen) {
            cffDict(r, pOff, pLen,
                    [&](int op, const std::vector<double>& st) {
                        if (op == 19 && !st.empty())
                            subrsOff = pOff + (size_t)st[0];
                    },
                    &blend);
        }
        if (fdIndex >= (int)impl.cff.localSubrs.size()) {
            impl.cff.localSubrs.resize(fdIndex + 1);
            impl.cff.defaultWidths.resize(fdIndex + 1, 0);
            impl.cff.nominalWidths.resize(fdIndex + 1, 0);
            impl.cff.fdVsindex.resize(fdIndex + 1, 0);
        }
        impl.cff.fdVsindex[fdIndex] = blend.vsindex;
        if (subrsOff) {
            size_t n2 = 0;
            impl.cff.localSubrs[fdIndex] = cff2Index(r, subrsOff, n2);
        }
    };
    if (fdArrayOff) {
        size_t n2 = 0;
        auto fdIndex = cff2Index(r, fdArrayOff, n2);
        if (fdIndex.empty()) return false;
        for (size_t fd = 0; fd < fdIndex.size(); ++fd) {
            size_t fPrivateOff = 0, fPrivateLen = 0;
            DictBlend blend{&impl.cff.regionCounts, 0};
            cffDict(r, fdIndex[fd].first, fdIndex[fd].second,
                    [&](int op, const std::vector<double>& st) {
                        if (op == 18 && st.size() >= 2) {
                            fPrivateLen = (size_t)st[0];
                            fPrivateOff = off + (size_t)st[1];
                        }
                    },
                    &blend);
            parsePrivate(fPrivateOff, fPrivateLen, (int)fd);
        }
        impl.cff.fdSelect.assign(numGlyphs, 0);
        if (fdSelectOff) {
            int fmt = r.u8(fdSelectOff);
            if (fmt == 0) {
                for (int i = 0; i < numGlyphs; ++i)
                    impl.cff.fdSelect[i] = r.u8(fdSelectOff + 1 + i);
            } else if (fmt == 3 || fmt == 4) {
                // Format 3: u16 ranges; format 4 (CFF2): u32 ranges.
                bool wide = fmt == 4;
                uint32_t nRanges = wide ? r.u32(fdSelectOff + 1)
                                        : r.u16(fdSelectOff + 1);
                size_t q = fdSelectOff + (wide ? 5 : 3);
                for (uint32_t i = 0; i < nRanges; ++i) {
                    uint32_t first = wide ? r.u32(q) : r.u16(q);
                    int fd = r.u8(q + (wide ? 4 : 2));
                    uint32_t sentinel = wide ? r.u32(q + 5) : r.u16(q + 3);
                    for (uint32_t g = first; g < sentinel && g < (uint32_t)numGlyphs; ++g)
                        impl.cff.fdSelect[g] = fd;
                    q += wide ? 5 : 3;
                }
            }
        }
    } else {
        parsePrivate(privateOff, privateLen, 0);
    }
    if (impl.cff.localSubrs.empty()) impl.cff.localSubrs.resize(1);
    if (impl.cff.fdVsindex.empty()) impl.cff.fdVsindex.resize(1, 0);
    return true;
}

// Type2 charstring interpreter.
namespace {
struct Type2 {
    const Font::Impl& impl;
    OutlineSink& sink;
    int fd = 0;
    int vsindex = 0;  // CFF2: current variation-store index
    double x = 0, y = 0;
    bool havePoint = false;
    bool pathOpen = false;
    std::vector<double> stack;
    double transient[32] = {};
    bool ended = false;
    int depth = 0;
    Type2(const Font::Impl& i, OutlineSink& s) : impl(i), sink(s) {}
    void moveTo(double nx, double ny) {
        if (pathOpen) sink.closePath();
        x = nx; y = ny;
        sink.moveTo(x, y);
        havePoint = true;
        pathOpen = true;
    }
    void lineTo(double nx, double ny) {
        if (!havePoint) moveTo(0, 0);
        x = nx; y = ny;
        sink.lineTo(x, y);
    }
    void curveTo(double x1, double y1, double x2, double y2, double x3, double y3) {
        if (!havePoint) moveTo(0, 0);
        sink.cubicTo(x1, y1, x2, y2, x3, y3);
        x = x3; y = y3;
    }
    // Pop n args; if the stack holds one extra value at the bottom it is the
    // glyph width (first operator only, tracked by caller via widthPending).
    bool widthPending = true;
    std::vector<double> args(int n) {
        if (widthPending && (int)stack.size() == n + 1) stack.erase(stack.begin());
        widthPending = false;
        std::vector<double> out;
        if ((int)stack.size() < n) { stack.clear(); return out; }
        out.assign(stack.end() - n, stack.end());
        stack.clear();
        return out;
    }
    void run(size_t off, size_t len) {
        if (depth > 10 || ended) return;
        ++depth;
        const Reader& r = impl.r;
        size_t p = off, end = off + len;
        while (p < end && !ended && r.ok(p, 1)) {
            uint8_t b = r.u8(p);
            if (b >= 32 && b <= 246) { stack.push_back(b - 139); ++p; continue; }
            if (b >= 247 && b <= 250) {
                stack.push_back((b - 247) * 256 + r.u8(p + 1) + 108); p += 2; continue;
            }
            if (b >= 251 && b <= 254) {
                stack.push_back(-(b - 251) * 256 - r.u8(p + 1) - 108); p += 2; continue;
            }
            if (b == 28) { stack.push_back(r.i16(p + 1)); p += 3; continue; }
            if (b == 255) {  // 16.16 fixed
                stack.push_back(r.i32(p + 1) / 65536.0); p += 5; continue;
            }
            int op = b;
            ++p;
            if (b == 12 && p < end) op = 1200 + r.u8(p++);
            exec(op);
            if (maskBytesPending > 0) { p += (size_t)maskBytesPending; maskBytesPending = 0; }
            if (returnFlag) { returnFlag = false; break; }
        }
        --depth;
    }
    void exec(int op) {
        auto& st = stack;
        switch (op) {
            case 1: case 3: case 18: case 23: {  // hstem/vstem/hstemhm/vstemhm
                // Variable args; odd count => first is width.
                if (widthPending && st.size() % 2 == 1) st.erase(st.begin());
                widthPending = false;
                stemCount += (int)st.size() / 2;
                st.clear();
                break;
            }
            case 19: case 20: {  // hintmask / cntrmask: stem args + mask bytes
                // Mask byte count depends on stem count, unknown here; the
                // mask bytes follow in the stream, handled by caller? We
                // cannot know the count without tracking stems, so track:
                // (handled below via stemCount)
                if (widthPending && st.size() % 2 == 1) st.erase(st.begin());
                widthPending = false;
                stemCount += (int)st.size() / 2;
                st.clear();
                maskBytesPending = (stemCount + 7) / 8;
                break;
            }
            case 21: { auto a = args(2); if (a.size() == 2) moveTo(x + a[0], y + a[1]); break; }
            case 22: { auto a = args(1); if (!a.empty()) moveTo(x + a[0], y); break; }
            case 4: { auto a = args(1); if (!a.empty()) moveTo(x, y + a[0]); break; }
            case 5: {  // rlineto
                if (widthPending && st.size() % 2 == 1) st.erase(st.begin());
                widthPending = false;
                for (size_t i = 0; i + 1 < st.size(); i += 2)
                    lineTo(x + st[i], y + st[i + 1]);
                st.clear();
                break;
            }
            case 6: case 7: {  // hlineto / vlineto (alternating)
                if (widthPending && st.size() % 2 == 0 && !st.empty() &&
                    false) {}
                widthPending = false;
                bool horiz = op == 6;
                for (double v : st) {
                    if (horiz) lineTo(x + v, y); else lineTo(x, y + v);
                    horiz = !horiz;
                }
                st.clear();
                break;
            }
            case 8: {  // rrcurveto
                if (widthPending && st.size() % 6 == 1) st.erase(st.begin());
                widthPending = false;
                for (size_t i = 0; i + 5 < st.size(); i += 6)
                    curveTo(x + st[i], y + st[i + 1], x + st[i] + st[i + 2],
                            y + st[i + 1] + st[i + 3],
                            x + st[i] + st[i + 2] + st[i + 4],
                            y + st[i + 1] + st[i + 3] + st[i + 5]);
                st.clear();
                break;
            }
            case 10: case 29: {  // callsubr / callgsubr
                if (st.empty()) break;
                int idx = (int)st.back();
                st.pop_back();
                const auto& subrs = op == 10
                    ? impl.cff.localSubrs[std::min(fd, (int)impl.cff.localSubrs.size() - 1)]
                    : impl.cff.globalSubrs;
                int bias = subrs.size() < 1240 ? 107 : subrs.size() < 33900 ? 1131 : 32768;
                int real = idx + bias;
                if (real >= 0 && real < (int)subrs.size())
                    run(subrs[real].first, subrs[real].second);
                break;
            }
            case 11: returnFlag = true; break;  // return from subr
            case 14: {  // endchar (seac form has 4 args: adx ady bchar achar)
                if (st.size() >= 4 && widthPending) st.erase(st.begin());
                widthPending = false;
                if (st.size() == 4 && !impl.cff.cff2) {
                    // Deprecated seac: composite of base + accent glyphs by
                    // StandardEncoding code. Approximate: draw both glyphs
                    // found by name through the standard encoding names.
                    double adx = st[0], ady = st[1];
                    int bchar = (int)st[2], achar = (int)st[3];
                    st.clear();
                    drawSeac(bchar, 0, 0);
                    drawSeac(achar, adx, ady);
                } else st.clear();
                if (pathOpen) { sink.closePath(); pathOpen = false; }
                ended = true;
                break;
            }
            case 24: {  // rcurveline
                widthPending = false;
                size_t i = 0;
                for (; i + 7 < st.size(); i += 6)
                    curveTo(x + st[i], y + st[i + 1], x + st[i] + st[i + 2],
                            y + st[i + 1] + st[i + 3],
                            x + st[i] + st[i + 2] + st[i + 4],
                            y + st[i + 1] + st[i + 3] + st[i + 5]);
                if (i + 1 < st.size()) lineTo(x + st[i], y + st[i + 1]);
                st.clear();
                break;
            }
            case 25: {  // rlinecurve
                widthPending = false;
                size_t i = 0;
                for (; i + 7 < st.size(); i += 2) lineTo(x + st[i], y + st[i + 1]);
                if (i + 5 < st.size())
                    curveTo(x + st[i], y + st[i + 1], x + st[i] + st[i + 2],
                            y + st[i + 1] + st[i + 3],
                            x + st[i] + st[i + 2] + st[i + 4],
                            y + st[i + 1] + st[i + 3] + st[i + 5]);
                st.clear();
                break;
            }
            case 26: case 27: {  // vvcurveto / hhcurveto
                widthPending = false;
                size_t i = 0;
                double first = 0;
                if (st.size() % 4 == 1 && !st.empty()) { first = st[0]; i = 1; }
                for (; i + 3 < st.size(); i += 4) {
                    if (op == 26)  // dx1=first/0, dy1, dx2, dy2, dy3 (dx3=0)
                        curveTo(x + first, y + st[i], x + first + st[i + 1],
                                y + st[i] + st[i + 2], x + first + st[i + 1],
                                y + st[i] + st[i + 2] + st[i + 3]);
                    else
                        curveTo(x + st[i], y + first, x + st[i] + st[i + 1],
                                y + first + st[i + 2],
                                x + st[i] + st[i + 1] + st[i + 3],
                                y + first + st[i + 2]);
                    first = 0;
                }
                st.clear();
                break;
            }
            case 30: case 31: {  // vhcurveto / hvcurveto
                widthPending = false;
                size_t i = 0;
                bool vh = op == 30;
                while (i + 3 < st.size()) {
                    bool last = i + 8 >= st.size();
                    double d4 = (last && i + 4 < st.size()) ? st[i + 4] : 0;
                    if (vh) {
                        // dy1 dx2 dy2 dx3 [dy4]
                        curveTo(x, y + st[i], x + st[i + 1], y + st[i] + st[i + 2],
                                x + st[i + 1] + st[i + 3],
                                y + st[i] + st[i + 2] + d4);
                    } else {
                        curveTo(x + st[i], y, x + st[i] + st[i + 1],
                                y + st[i + 2],
                                x + st[i] + st[i + 1] + d4,
                                y + st[i + 2] + st[i + 3]);
                    }
                    i += last && i + 4 < st.size() ? 5 : 4;
                    vh = !vh;
                }
                st.clear();
                break;
            }
            case 1206: case 1207: {  // hflex / flex handled below (12 34/35)
                st.clear();
                break;
            }
            case 1234: {  // hflex: dx1 dx2 dy2 dx3 dx4 dx5 dx6
                auto a = args(7);
                if (a.size() == 7) {
                    double sx = x, sy = y;
                    curveTo(x + a[0], y, x + a[0] + a[1], y + a[2],
                            x + a[0] + a[1] + a[3], y + a[2]);
                    curveTo(x + a[4], y + a[2], x + a[4] + a[5], y,
                            x + a[4] + a[5] + a[6], y);
                    (void)sx; (void)sy;
                }
                break;
            }
            case 1235: {  // flex: 12 deltas + fd
                auto a = args(13);
                if (a.size() == 13) {
                    curveTo(x + a[0], y + a[1], x + a[0] + a[2], y + a[1] + a[3],
                            x + a[0] + a[2] + a[4], y + a[1] + a[3] + a[5]);
                    curveTo(x + a[6], y + a[7], x + a[6] + a[8], y + a[7] + a[9],
                            x + a[6] + a[8] + a[10], y + a[7] + a[9] + a[11]);
                }
                break;
            }
            case 1236: {  // hflex1: dx1 dy1 dx2 dy2 dx3 dx4 dx5 dy5 dx6
                auto a = args(9);
                if (a.size() == 9) {
                    double sy = y;
                    curveTo(x + a[0], y + a[1], x + a[0] + a[2], y + a[1] + a[3],
                            x + a[0] + a[2] + a[4], y + a[1] + a[3]);
                    curveTo(x + a[5], y, x + a[5] + a[6], y + a[7],
                            x + a[5] + a[6] + a[8], sy);
                }
                break;
            }
            case 1237: {  // flex1: 11 deltas, last point aligns x or y
                auto a = args(11);
                if (a.size() == 11) {
                    double sx = x, sy = y;
                    curveTo(x + a[0], y + a[1], x + a[0] + a[2], y + a[1] + a[3],
                            x + a[0] + a[2] + a[4], y + a[1] + a[3] + a[5]);
                    double dx = (x - sx) + a[6] + a[8];
                    double dy = (y - sy) + a[7] + a[9];
                    double ex, ey;
                    if (std::fabs(dx) > std::fabs(dy)) { ex = x + a[6] + a[8] + a[10]; ey = sy; }
                    else { ex = sx; ey = y + a[7] + a[9] + a[10]; }
                    curveTo(x + a[6], y + a[7], x + a[6] + a[8], y + a[7] + a[9], ex, ey);
                }
                break;
            }
            // Arithmetic / storage (12 xx): minimal but correct stack effects.
            case 1203: { double b2 = pop(), a2 = pop(); st.push_back((a2 != 0 && b2 != 0) ? 1 : 0); break; } // and
            case 1204: { double b2 = pop(), a2 = pop(); st.push_back((a2 != 0 || b2 != 0) ? 1 : 0); break; } // or
            case 1205: { double v = pop(); st.push_back(v == 0 ? 1 : 0); break; }      // not
            case 1209: { double v = pop(); st.push_back(std::fabs(v)); break; }       // abs
            case 1210: { double b2 = pop(), a2 = pop(); st.push_back(a2 + b2); break; } // add
            case 1211: { double b2 = pop(), a2 = pop(); st.push_back(a2 - b2); break; } // sub
            case 1212: { double b2 = pop(), a2 = pop(); st.push_back(b2 != 0 ? a2 / b2 : 0); break; } // div
            case 1214: { double v = pop(); st.push_back(-v); break; }                  // neg
            case 1215: { double b2 = pop(), a2 = pop(); st.push_back(a2 == b2 ? 1 : 0); break; } // eq
            case 1218: { pop(); break; }                                               // drop
            case 1220: { int idx = (int)pop(); double v = pop(); if (idx >= 0 && idx < 32) transient[idx] = v; break; } // put
            case 1221: { int idx = (int)pop(); st.push_back(idx >= 0 && idx < 32 ? transient[idx] : 0); break; } // get
            case 1222: {  // ifelse: s1 s2 v1 v2 -> v1<=v2 ? s1 : s2
                double v2 = pop(), v1 = pop(), s2 = pop(), s1 = pop();
                st.push_back(v1 <= v2 ? s1 : s2);
                break;
            }
            case 1223: { st.push_back(0.5); break; }                                   // random
            case 1224: { double b2 = pop(), a2 = pop(); st.push_back(a2 * b2); break; } // mul
            case 1226: { double v = pop(); st.push_back(std::sqrt(std::fabs(v))); break; } // sqrt
            case 1227: { if (!st.empty()) st.push_back(st.back()); break; }            // dup
            case 1228: { double b2 = pop(), a2 = pop(); st.push_back(b2); st.push_back(a2); break; } // exch
            case 1229: {  // index
                int idx = (int)pop();
                double v = idx >= 0 && idx < (int)st.size() ? st[st.size() - 1 - idx] : 0;
                st.push_back(v);
                break;
            }
            case 1230: {  // roll: n j
                int j = (int)pop(), n = (int)pop();
                if (n > 1 && n <= (int)st.size()) {
                    j = ((j % n) + n) % n;
                    std::rotate(st.end() - n, st.end() - j, st.end());
                }
                break;
            }
            case 15: {  // vsindex (CFF2): operand selects region-count entry
                vsindex = (int)pop();
                break;
            }
            case 16: {  // blend (CFF2): v1..vn d1,1..dn,1 ... d1,k..dn,k n
                int n = (int)pop();
                int k = vsindex >= 0 &&
                                vsindex < (int)impl.cff.regionCounts.size()
                            ? impl.cff.regionCounts[vsindex]
                            : 0;
                if (n < 0 || (int)st.size() < n + n * k) {
                    st.clear();
                    break;
                }
                // Default instance: all scalars are 0, keep base values.
                std::vector<double> base(st.end() - n - n * k, st.end() - n * k);
                st.erase(st.end() - n - n * k, st.end());
                st.insert(st.end(), base.begin(), base.end());
                break;
            }
            default:
                // Unknown operator: clear stack to stay in sync.
                st.clear();
                widthPending = false;
                break;
        }
    }
    double pop() {
        if (stack.empty()) return 0;
        double v = stack.back();
        stack.pop_back();
        return v;
    }
    int stemCount = 0;
    int maskBytesPending = 0;
    bool returnFlag = false;
    void drawSeac(int code, double dx, double dy);
};
}  // namespace

namespace {
struct OffsetSink : OutlineSink {
    OutlineSink& inner;
    double dx, dy;
    OffsetSink(OutlineSink& i, double x, double y) : inner(i), dx(x), dy(y) {}
    void moveTo(double x, double y) override { inner.moveTo(x + dx, y + dy); }
    void lineTo(double x, double y) override { inner.lineTo(x + dx, y + dy); }
    void quadTo(double cx, double cy, double x, double y) override {
        inner.quadTo(cx + dx, cy + dy, x + dx, y + dy);
    }
    void cubicTo(double a, double b, double c, double d, double x, double y) override {
        inner.cubicTo(a + dx, b + dy, c + dx, d + dy, x + dx, y + dy);
    }
    void closePath() override { inner.closePath(); }
};
}  // namespace
void Type2::drawSeac(int code, double dx, double dy) {
    // StandardEncoding code -> glyph name (ASCII + common accents).
    std::string name;
    if (code >= 32 && code < 127) {
        static const std::map<int, const char*> punct = {
            {32,"space"},{33,"exclam"},{34,"quotedbl"},{35,"numbersign"},
            {36,"dollar"},{37,"percent"},{38,"ampersand"},{39,"quoteright"},
            {40,"parenleft"},{41,"parenright"},{42,"asterisk"},{43,"plus"},
            {44,"comma"},{45,"hyphen"},{46,"period"},{47,"slash"},
            {48,"zero"},{49,"one"},{50,"two"},{51,"three"},{52,"four"},
            {53,"five"},{54,"six"},{55,"seven"},{56,"eight"},{57,"nine"},
            {58,"colon"},{59,"semicolon"},{60,"less"},{61,"equal"},
            {62,"greater"},{63,"question"},{64,"at"},{91,"bracketleft"},
            {92,"backslash"},{93,"bracketright"},{94,"asciicircum"},
            {95,"underscore"},{96,"quoteleft"},{123,"braceleft"},{124,"bar"},
            {125,"braceright"},{126,"asciitilde"}};
        auto it = punct.find(code);
        name = it != punct.end() ? it->second : std::string(1, (char)code);
    } else {
        static const std::map<int, const char*> accents = {
            {161,"exclamdown"},{162,"cent"},{163,"sterling"},{164,"fraction"},
            {165,"yen"},{166,"florin"},{167,"section"},{168,"currency"},
            {169,"quotesingle"},{170,"quotedblleft"},{171,"guillemotleft"},
            {172,"guilsinglleft"},{173,"guilsinglright"},{174,"fi"},{175,"fl"},
            {177,"endash"},{178,"dagger"},{179,"daggerdbl"},{180,"periodcentered"},
            {182,"paragraph"},{183,"bullet"},{184,"quotesinglbase"},
            {185,"quotedblbase"},{186,"quotedblright"},{187,"guillemotright"},
            {188,"ellipsis"},{189,"perthousand"},{191,"questiondown"},
            {193,"grave"},{194,"acute"},{195,"circumflex"},{196,"tilde"},
            {197,"macron"},{198,"breve"},{199,"dotaccent"},{200,"dieresis"},
            {202,"ring"},{203,"cedilla"},{205,"hungarumlaut"},{206,"ogonek"},
            {207,"caron"},{208,"emdash"}};
        auto it = accents.find(code);
        if (it != accents.end()) name = it->second;
    }
    if (name.empty()) return;
    auto it = impl.nameToGid.find(name);
    if (it == impl.nameToGid.end() || it->second >= impl.cff.charStrings.size()) return;
    OffsetSink shifted(sink, dx, dy);
    Type2 sub(impl, shifted);
    sub.fd = fd;
    sub.widthPending = true;
    auto cs = impl.cff.charStrings[it->second];
    sub.run(cs.first, cs.second);
}

namespace {
// Raw outline without COLR flattening (layer glyphs, recursion guard).
bool outlineRaw(const Font& font, uint32_t gid, OutlineSink& sink);
}  // namespace
bool Font::outline(uint32_t gid, OutlineSink& sink) const {
    if (!valid_ || gid >= (uint32_t)numGlyphs_) return false;
    // COLR v0 color glyph: flatten layers into one silhouette so plain
    // outline callers draw something sensible; colorLayers() is the
    // colored path.
    std::vector<ColorLayer> layers;
    if (colorLayers(gid, layers)) {
        bool any = false;
        for (const ColorLayer& layer : layers)
            if (outlineRaw(*this, layer.gid, sink)) any = true;
        if (any) return true;
    }
    return outlineRaw(*this, gid, sink);
}
namespace {
bool outlineRaw(const Font& font, uint32_t gid, OutlineSink& sink) {
    const Font::Impl& impl = FontAccess::impl(font);
    if (gid >= (uint32_t)font.numGlyphs()) return false;
    if (impl.cff.present && gid < impl.cff.charStrings.size()) {
        auto cs = impl.cff.charStrings[gid];
        if (cs.second == 0) return false;
        Type2 interp(impl, sink);
        interp.fd = gid < impl.cff.fdSelect.size() ? impl.cff.fdSelect[gid] : 0;
        if (impl.cff.cff2) {
            interp.widthPending = false;  // CFF2 charstrings carry no width
            interp.vsindex = interp.fd < (int)impl.cff.fdVsindex.size()
                                 ? impl.cff.fdVsindex[interp.fd]
                                 : 0;
        }
        interp.run(cs.first, cs.second);
        return interp.havePoint;
    }
    if (!impl.loca.empty()) {
        std::vector<std::vector<GlyphPoint>> contours;
        if (!glyfContours(impl, gid, 1, 0, 0, 1, 0, 0, 0, contours)) return false;
        emitContours(contours, sink);
        return true;
    }
    return false;
}
}  // namespace

// ------------------------------------------------------------------ color
bool Font::hasColorLayers() const {
    auto* colr = impl_->table("COLR");
    if (!colr || colr->second < 14) return false;
    const Reader& r = impl_->r;
    int version = r.u16(colr->first);
    // v1 headers keep the v0 record fields; accept either when v0
    // records are present. Pure v1 paint graphs are not supported.
    return (version == 0 || version == 1) && r.u16(colr->first + 2) > 0;
}
bool Font::hasBitmapGlyphs() const {
    return impl_->table("sbix") != nullptr || impl_->table("CBDT") != nullptr;
}
int Font::paletteCount() const {
    auto* cpal = impl_->table("CPAL");
    return cpal && cpal->second >= 12 ? impl_->r.u16(cpal->first + 4) : 0;
}
int Font::paletteEntryCount() const {
    auto* cpal = impl_->table("CPAL");
    return cpal && cpal->second >= 12 ? impl_->r.u16(cpal->first + 2) : 0;
}
bool Font::paletteColor(int palette, int index, Rgba& out) const {
    auto* cpal = impl_->table("CPAL");
    if (!cpal || cpal->second < 12) return false;
    const Reader& r = impl_->r;
    size_t o = cpal->first;
    int numEntries = r.u16(o + 2), numPalettes = r.u16(o + 4);
    int numRecords = r.u16(o + 6);
    size_t recordsOff = o + r.u32(o + 8);
    if (palette < 0 || palette >= numPalettes || index < 0 ||
        index >= numEntries)
        return false;
    int firstRecord = r.u16(o + 12 + 2 * (size_t)palette);
    int record = firstRecord + index;
    if (record >= numRecords) return false;
    size_t rec = recordsOff + 4 * (size_t)record;  // BGRA byte order
    if (!r.ok(rec, 4)) return false;
    out.b = r.u8(rec);
    out.g = r.u8(rec + 1);
    out.r = r.u8(rec + 2);
    out.a = r.u8(rec + 3);
    return true;
}
bool Font::colorLayers(uint32_t gid, std::vector<ColorLayer>& out,
                       int palette) const {
    out.clear();
    auto* colr = impl_->table("COLR");
    if (!colr || colr->second < 14) return false;
    const Reader& r = impl_->r;
    size_t o = colr->first;
    int version = r.u16(o);
    if (version != 0 && version != 1) return false;
    int numBase = r.u16(o + 2);
    size_t baseOff = o + r.u32(o + 4);
    size_t layerOff = o + r.u32(o + 8);
    int numLayers = r.u16(o + 12);
    // Base glyph records are sorted by glyph id: binary search.
    int lo = 0, hi = numBase;
    const size_t kNoRecord = ~(size_t)0;
    size_t record = kNoRecord;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        size_t rec = baseOff + 6 * (size_t)mid;
        uint32_t baseGid = r.u16(rec);
        if (gid < baseGid) hi = mid;
        else if (gid > baseGid) lo = mid + 1;
        else { record = rec; break; }
    }
    if (record == kNoRecord) return false;
    int firstLayer = r.u16(record + 2);
    int layerCount = r.u16(record + 4);
    if (layerCount <= 0 || firstLayer + layerCount > numLayers) return false;
    int palettes = paletteCount();
    int usePalette = palettes > 0
                         ? std::min(std::max(palette, 0), palettes - 1)
                         : 0;
    for (int i = 0; i < layerCount; ++i) {
        size_t rec = layerOff + 4 * (size_t)(firstLayer + i);
        ColorLayer layer;
        layer.gid = r.u16(rec);
        layer.paletteIndex = r.u16(rec + 2);
        if (layer.paletteIndex == 0xFFFF) {
            layer.useForeground = true;
            layer.color = Rgba{0, 0, 0, 255};
        } else {
            layer.useForeground = false;
            if (!paletteColor(usePalette, layer.paletteIndex, layer.color))
                layer.color = Rgba{0, 0, 0, 255};
        }
        out.push_back(layer);
    }
    return !out.empty();
}
bool Font::bitmapGlyph(uint32_t gid, int targetPpem, BitmapGlyph& out) const {
    if (!valid_ || gid >= (uint32_t)numGlyphs_) return false;
    const Reader& r = impl_->r;
    double upem = unitsPerEm_ > 0 ? unitsPerEm_ : 1000;
    // ---- sbix (Apple color emoji): PNG/JPEG/TIFF strikes, 'dupe' aliases.
    if (auto* sbix = impl_->table("sbix")) {
        size_t o = sbix->first;
        if (sbix->second >= 8) {
            uint32_t numStrikes = r.u32(o + 4);
            int bestStrike = -1, bestPpem = 0;
            for (uint32_t i = 0; i < numStrikes; ++i) {
                size_t strike = o + r.u32(o + 8 + 4 * (size_t)i);
                int ppem = r.u16(strike);
                bool better = bestStrike < 0 ||
                    (targetPpem > 0
                         ? (ppem >= targetPpem &&
                            (bestPpem < targetPpem || ppem < bestPpem)) ||
                               (ppem < targetPpem && bestPpem < targetPpem &&
                                ppem > bestPpem)
                         : ppem > bestPpem);
                if (better) { bestStrike = (int)i; bestPpem = ppem; }
            }
            // Follow 'dupe' aliases (bounded).
            uint32_t curGid = gid;
            for (int hop = 0; hop < 4 && bestStrike >= 0; ++hop) {
                size_t strike = o + r.u32(o + 8 + 4 * (size_t)bestStrike);
                int ppem = r.u16(strike);
                size_t offsetsAt = strike + 4;
                uint32_t start = r.u32(offsetsAt + 4 * (size_t)curGid);
                uint32_t end = r.u32(offsetsAt + 4 * (size_t)(curGid + 1));
                if (end <= start || strike + end > o + sbix->second) break;
                size_t glyphAt = strike + start;
                int originX = r.i16(glyphAt), originY = r.i16(glyphAt + 2);
                uint32_t graphicType = r.tag(glyphAt + 4);
                const uint8_t* data = r.d + glyphAt + 8;
                size_t dataLen = end - start - 8;
                if (graphicType == makeTag("dupe") && dataLen >= 2) {
                    curGid = (uint32_t)((data[0] << 8) | data[1]);
                    continue;
                }
                if (graphicType != makeTag("png ")) break;  // jpg/tiff: gap
                int w = 0, h = 0;
                std::vector<uint8_t> rgba;
                if (!decodePngRgba(data, dataLen, w, h, rgba)) break;
                out.width = w;
                out.height = h;
                out.ppem = ppem;
                out.rgba = std::move(rgba);
                // Origin offsets are pixels at the strike ppem, measured
                // to the bitmap's lower-left from the glyph origin.
                double scale = ppem > 0 ? upem / ppem : 1;
                out.left = originX * scale;
                out.top = (originY + h) * scale;
                return true;
            }
        }
    }
    // ---- CBDT/CBLC (Google color emoji): PNG image formats 17/18/19.
    auto* cblc = impl_->table("CBLC");
    auto* cbdt = impl_->table("CBDT");
    if (cblc && cbdt && cblc->second >= 8) {
        size_t o = cblc->first;
        uint32_t numSizes = r.u32(o + 4);
        int bestSize = -1, bestPpem = 0;
        for (uint32_t i = 0; i < numSizes; ++i) {
            size_t sizeAt = o + 8 + 48 * (size_t)i;
            if (!r.ok(sizeAt, 48)) break;
            int startGid = r.u16(sizeAt + 40), endGid = r.u16(sizeAt + 42);
            if ((int)gid < startGid || (int)gid > endGid) continue;
            int ppem = r.u8(sizeAt + 44);
            bool better = bestSize < 0 ||
                (targetPpem > 0
                     ? (ppem >= targetPpem &&
                        (bestPpem < targetPpem || ppem < bestPpem)) ||
                           (ppem < targetPpem && bestPpem < targetPpem &&
                            ppem > bestPpem)
                     : ppem > bestPpem);
            if (better) { bestSize = (int)i; bestPpem = ppem; }
        }
        if (bestSize >= 0) {
            size_t sizeAt = o + 8 + 48 * (size_t)bestSize;
            size_t indexArrayAt = o + r.u32(sizeAt);
            uint32_t numIndexSubTables = r.u32(sizeAt + 8);
            int ppemX = r.u8(sizeAt + 44), ppemY = r.u8(sizeAt + 45);
            for (uint32_t i = 0; i < numIndexSubTables; ++i) {
                size_t rec = indexArrayAt + 8 * (size_t)i;
                int firstGid = r.u16(rec), lastGid = r.u16(rec + 2);
                if ((int)gid < firstGid || (int)gid > lastGid) continue;
                size_t sub = indexArrayAt + r.u32(rec + 4);
                int indexFormat = r.u16(sub);
                int imageFormat = r.u16(sub + 2);
                size_t imageDataAt = cbdt->first + r.u32(sub + 4);
                int glyphIndex = (int)gid - firstGid;
                size_t glyphAt = 0;
                size_t glyphLen = 0;
                if (indexFormat == 1) {
                    uint32_t a = r.u32(sub + 8 + 4 * (size_t)glyphIndex);
                    uint32_t b = r.u32(sub + 8 + 4 * (size_t)(glyphIndex + 1));
                    if (b <= a) return false;
                    glyphAt = imageDataAt + a;
                    glyphLen = b - a;
                } else if (indexFormat == 3) {
                    uint32_t a = r.u16(sub + 8 + 2 * (size_t)glyphIndex);
                    uint32_t b = r.u16(sub + 8 + 2 * (size_t)(glyphIndex + 1));
                    if (b <= a) return false;
                    glyphAt = imageDataAt + a;
                    glyphLen = b - a;
                } else if (indexFormat == 2) {
                    glyphLen = r.u32(sub + 8);
                    glyphAt = imageDataAt + glyphLen * (size_t)glyphIndex;
                } else {
                    return false;
                }
                if (!r.ok(glyphAt, glyphLen)) return false;
                // Image formats: 17 small metrics + PNG, 18 big metrics
                // + PNG, 19 PNG only (metrics in index format 2 header).
                int bearingX = 0, bearingY = 0;
                size_t pngAt = glyphAt, pngLen = glyphLen;
                auto smallMetrics = [&](size_t at) {
                    bearingX = r.i8(at + 2);
                    bearingY = r.i8(at + 3);
                };
                if (imageFormat == 17) {
                    if (glyphLen < 9) return false;
                    smallMetrics(glyphAt);
                    pngLen = r.u32(glyphAt + 5);
                    pngAt = glyphAt + 9;
                } else if (imageFormat == 18) {
                    if (glyphLen < 12) return false;
                    bearingX = r.i8(glyphAt + 2);
                    bearingY = r.i8(glyphAt + 3);
                    pngLen = r.u32(glyphAt + 8);
                    pngAt = glyphAt + 12;
                } else if (imageFormat == 19) {
                    if (glyphLen < 4) return false;
                    if (indexFormat == 2) {  // big metrics in subtable header
                        bearingX = r.i8(sub + 14);
                        bearingY = r.i8(sub + 15);
                    }
                    pngLen = r.u32(glyphAt);
                    pngAt = glyphAt + 4;
                } else {
                    return false;  // bit-packed EBDT-style formats: gap
                }
                if (pngAt + pngLen > glyphAt + glyphLen) return false;
                int w = 0, h = 0;
                std::vector<uint8_t> rgba;
                if (!decodePngRgba(r.d + pngAt, pngLen, w, h, rgba))
                    return false;
                out.width = w;
                out.height = h;
                out.ppem = ppemX;
                out.rgba = std::move(rgba);
                out.left = ppemX > 0 ? bearingX * upem / ppemX : bearingX;
                out.top = ppemY > 0 ? bearingY * upem / ppemY : bearingY;
                return true;
            }
        }
    }
    return false;
}

// ------------------------------------------------------------------ layout
namespace {
// OpenType layout table helpers (GSUB/GPOS share the header structure).
struct LayoutTable {
    const Reader& r;
    size_t base = 0;
    bool present = false;
    size_t scriptList = 0, featureList = 0, lookupList = 0;
    LayoutTable(const Reader& reader, const std::pair<size_t, size_t>* tab) : r(reader) {
        if (!tab || tab->second < 10) return;
        base = tab->first;
        if (r.u16(base) != 1) return;  // major version
        scriptList = base + r.u16(base + 4);
        featureList = base + r.u16(base + 6);
        lookupList = base + r.u16(base + 8);
        present = true;
    }
    // Lookup indices for a feature tag (all scripts/languages: basic).
    std::vector<int> lookupsForFeature(const char* tag) const {
        std::vector<int> out;
        if (!present) return out;
        int count = r.u16(featureList);
        uint32_t want = makeTag(tag);
        for (int i = 0; i < count; ++i) {
            size_t rec = featureList + 2 + 6 * (size_t)i;
            if (r.tag(rec) != want) continue;
            size_t feature = featureList + r.u16(rec + 4);
            int nLookups = r.u16(feature + 2);
            for (int k = 0; k < nLookups; ++k)
                out.push_back(r.u16(feature + 4 + 2 * (size_t)k));
        }
        return out;
    }
    // Subtable offsets + lookup type for a lookup index.
    void lookup(int index, int& type, std::vector<size_t>& subtables) const {
        type = 0;
        if (!present) return;
        int count = r.u16(lookupList);
        if (index < 0 || index >= count) return;
        size_t lk = lookupList + r.u16(lookupList + 2 + 2 * (size_t)index);
        type = r.u16(lk);
        int nSub = r.u16(lk + 4);
        for (int i = 0; i < nSub; ++i)
            subtables.push_back(lk + r.u16(lk + 6 + 2 * (size_t)i));
    }
};
std::map<uint32_t, int> coverageMap(const Reader& r, size_t off) {
    std::map<uint32_t, int> out;
    int fmt = r.u16(off);
    if (fmt == 1) {
        int count = r.u16(off + 2);
        for (int i = 0; i < count; ++i) out[r.u16(off + 4 + 2 * (size_t)i)] = i;
    } else if (fmt == 2) {
        int count = r.u16(off + 2);
        for (int i = 0; i < count; ++i) {
            size_t rec = off + 4 + 6 * (size_t)i;
            int first = r.u16(rec), last = r.u16(rec + 2), startIdx = r.u16(rec + 4);
            for (int g = first; g <= last && g < first + 65536; ++g)
                out[(uint32_t)g] = startIdx + (g - first);
        }
    }
    return out;
}
std::map<uint32_t, int> classDefMap(const Reader& r, size_t off) {
    std::map<uint32_t, int> out;
    int fmt = r.u16(off);
    if (fmt == 1) {
        int first = r.u16(off + 2), count = r.u16(off + 4);
        for (int i = 0; i < count; ++i) {
            int cls = r.u16(off + 6 + 2 * (size_t)i);
            if (cls) out[(uint32_t)(first + i)] = cls;
        }
    } else if (fmt == 2) {
        int count = r.u16(off + 2);
        for (int i = 0; i < count; ++i) {
            size_t rec = off + 4 + 6 * (size_t)i;
            int first = r.u16(rec), last = r.u16(rec + 2), cls = r.u16(rec + 4);
            if (cls)
                for (int g = first; g <= last; ++g) out[(uint32_t)g] = cls;
        }
    }
    return out;
}
int valueRecordSize(int valueFormat) {
    int n = 0;
    for (int i = 0; i < 8; ++i) if (valueFormat & (1 << i)) ++n;
    return n * 2;
}
// XAdvance field of a ValueRecord (0 when not present in the format).
int valueXAdvance(const Reader& r, size_t off, int valueFormat) {
    if (!(valueFormat & 0x0004)) return 0;
    int idx = 0;
    if (valueFormat & 0x0001) ++idx;
    if (valueFormat & 0x0002) ++idx;
    return r.i16(off + 2 * (size_t)idx);
}
}  // namespace

void Font::Impl::parseLayout() const {
    if (layoutParsed) return;
    Impl& self = const_cast<Impl&>(*this);
    self.layoutParsed = true;
    const Reader& r = self.r;
    // GPOS 'kern' PairPos
    {
        LayoutTable gpos(r, self.table("GPOS"));
        for (int li : gpos.lookupsForFeature("kern")) {
            int type;
            std::vector<size_t> subs;
            gpos.lookup(li, type, subs);
            if (type != 2) continue;
            for (size_t sub : subs) {
                int fmt = r.u16(sub);
                size_t coverageOff = sub + r.u16(sub + 2);
                int vf1 = r.u16(sub + 4), vf2 = r.u16(sub + 6);
                int vr1 = valueRecordSize(vf1), vr2 = valueRecordSize(vf2);
                auto coverage = coverageMap(r, coverageOff);
                if (fmt == 1) {
                    int pairSetCount = r.u16(sub + 8);
                    for (auto& kv : coverage) {
                        int covIdx = kv.second;
                        if (covIdx >= pairSetCount) continue;
                        size_t pairSet = sub + r.u16(sub + 10 + 2 * (size_t)covIdx);
                        int pairCount = r.u16(pairSet);
                        for (int i = 0; i < pairCount; ++i) {
                            size_t rec = pairSet + 2 + (size_t)i * (2 + vr1 + vr2);
                            uint32_t second = r.u16(rec);
                            int adj = valueXAdvance(r, rec + 2, vf1);
                            if (adj) self.gposKern[(kv.first << 16) | second] = adj;
                        }
                    }
                } else if (fmt == 2) {
                    size_t classDef1 = sub + r.u16(sub + 8);
                    size_t classDef2 = sub + r.u16(sub + 10);
                    int class1Count = r.u16(sub + 12);
                    int class2Count = r.u16(sub + 14);
                    if (class1Count <= 0 || class2Count <= 0 ||
                        class1Count * class2Count > 1 << 20) continue;
                    Impl::PairClass pc;
                    pc.coverage = coverage;
                    pc.class1Map = classDefMap(r, classDef1);
                    pc.class2Map = classDefMap(r, classDef2);
                    pc.class1Count = class1Count;
                    pc.class2Count = class2Count;
                    pc.values.assign((size_t)class1Count * class2Count, 0);
                    size_t recBase = sub + 16;
                    for (int c1 = 0; c1 < class1Count; ++c1)
                        for (int c2 = 0; c2 < class2Count; ++c2) {
                            size_t rec = recBase +
                                ((size_t)c1 * class2Count + c2) * (vr1 + vr2);
                            pc.values[(size_t)c1 * class2Count + c2] =
                                valueXAdvance(r, rec, vf1);
                        }
                    self.gposKernClass.push_back(std::move(pc));
                }
            }
        }
    }
    // GSUB: liga (type 4), init/medi/fina (type 1)
    {
        LayoutTable gsub(r, self.table("GSUB"));
        for (const char* feature : {"liga", "dlig"}) {
            for (int li : gsub.lookupsForFeature(feature)) {
                int type;
                std::vector<size_t> subs;
                gsub.lookup(li, type, subs);
                if (type != 4) continue;
                for (size_t sub : subs) {
                    if (r.u16(sub) != 1) continue;
                    auto coverage = coverageMap(r, sub + r.u16(sub + 2));
                    int ligSetCount = r.u16(sub + 4);
                    for (auto& kv : coverage) {
                        if (kv.second >= ligSetCount) continue;
                        size_t ligSet = sub + r.u16(sub + 6 + 2 * (size_t)kv.second);
                        int ligCount = r.u16(ligSet);
                        for (int i = 0; i < ligCount; ++i) {
                            size_t lig = ligSet + r.u16(ligSet + 2 + 2 * (size_t)i);
                            uint32_t ligGid = r.u16(lig);
                            int compCount = r.u16(lig + 2);
                            std::vector<uint32_t> seq;
                            for (int k = 1; k < compCount; ++k)
                                seq.push_back(r.u16(lig + 2 + 2 * (size_t)k));
                            if (!seq.empty())
                                self.ligatures[kv.first].push_back({seq, ligGid});
                        }
                    }
                }
            }
        }
        // Longest ligature first.
        for (auto& kv : self.ligatures)
            std::sort(kv.second.begin(), kv.second.end(),
                      [](const auto& a, const auto& b) {
                          return a.first.size() > b.first.size();
                      });
        for (const char* feature : {"init", "medi", "fina", "isol"}) {
            std::map<uint32_t, uint32_t>& map = self.gsubSingle[feature];
            for (int li : gsub.lookupsForFeature(feature)) {
                int type;
                std::vector<size_t> subs;
                gsub.lookup(li, type, subs);
                if (type != 1) continue;
                for (size_t sub : subs) {
                    int fmt = r.u16(sub);
                    auto coverage = coverageMap(r, sub + r.u16(sub + 2));
                    if (fmt == 1) {
                        int delta = r.i16(sub + 4);
                        for (auto& kv : coverage)
                            map[kv.first] = (uint32_t)((kv.first + delta) & 0xFFFF);
                    } else if (fmt == 2) {
                        int count = r.u16(sub + 4);
                        for (auto& kv : coverage)
                            if (kv.second < count)
                                map[kv.first] = r.u16(sub + 6 + 2 * (size_t)kv.second);
                    }
                }
            }
        }
    }
}

double Font::kern(uint32_t left, uint32_t right) const {
    impl_->parseLayout();
    uint32_t key = (left << 16) | (right & 0xFFFF);
    auto it = impl_->kernPairs.find(key);
    if (it != impl_->kernPairs.end()) return it->second;
    auto git = impl_->gposKern.find(key);
    if (git != impl_->gposKern.end()) return git->second;
    for (const auto& pc : impl_->gposKernClass) {
        if (!pc.coverage.count(left)) continue;
        int c1 = 0, c2 = 0;
        auto i1 = pc.class1Map.find(left);
        if (i1 != pc.class1Map.end()) c1 = i1->second;
        auto i2 = pc.class2Map.find(right);
        if (i2 != pc.class2Map.end()) c2 = i2->second;
        if (c1 < pc.class1Count && c2 < pc.class2Count) {
            int v = pc.values[(size_t)c1 * pc.class2Count + c2];
            if (v) return v;
        }
    }
    return 0;
}

// ------------------------------------------------------------------ shaping
std::vector<ShapedGlyph> shape(const Font& font,
                               const std::vector<uint32_t>& cps, bool baseRtl) {
    const Font::Impl& impl = FontAccess::impl(font);
    size_t n = cps.size();
    std::vector<ShapedGlyph> logical;
    if (n == 0) return logical;
    // 1. Arabic joining forms (logical order). A letter joins to the
    //    previous letter if it can join right (dual or right-joining) and
    //    the previous letter is dual-joining/join-causing; symmetric for
    //    joining to the next. Combining marks are transparent.
    std::vector<int> joinForm(n, 0);
    auto prevBase = [&](size_t i) -> long {
        for (long j = (long)i - 1; j >= 0; --j)
            if (!isCombiningMark(cps[j])) return j;
        return -1;
    };
    auto nextBase = [&](size_t i) -> long {
        for (size_t j = i + 1; j < n; ++j)
            if (!isCombiningMark(cps[j])) return (long)j;
        return -1;
    };
    for (size_t i = 0; i < n; ++i) {
        uint32_t cp = cps[i];
        if (!arabicDualJoining(cp) && !arabicRightJoining(cp)) continue;
        long pb = prevBase(i), nb = nextBase(i);
        bool joinsPrev = pb >= 0 && (arabicDualJoining(cps[pb]) ||
                                     arabicJoinCausing(cps[pb]));
        bool joinsNext = nb >= 0 && arabicDualJoining(cp) &&
                         (arabicDualJoining(cps[nb]) || arabicRightJoining(cps[nb]) ||
                          arabicJoinCausing(cps[nb]));
        // ZWNJ breaks joining.
        if (pb >= 0 && cps[pb] == 0x200C) joinsPrev = false;
        joinForm[i] = joinsPrev && joinsNext ? 2 : joinsPrev ? 3 : joinsNext ? 1 : 0;
    }
    // 2. Codepoints -> glyphs (GSUB init/medi/fina, else presentation forms,
    //    else base glyph). Lam-alef ligature via presentation form.
    struct Item {
        uint32_t gid, cp;
        int cluster;
        int joinForm;
        bool combining;
    };
    std::vector<Item> items;
    static const char* formFeature[4] = {"isol", "init", "medi", "fina"};
    for (size_t i = 0; i < n; ++i) {
        uint32_t cp = cps[i];
        if (cp == 0x200C || cp == 0x200D || cp == 0xFEFF) continue;  // ZWNJ/ZWJ/BOM
        // Lam-alef: U+0644 + U+0622/23/25/27 -> presentation ligature.
        if (cp == 0x0644 && i + 1 < n &&
            (cps[i + 1] == 0x0622 || cps[i + 1] == 0x0623 ||
             cps[i + 1] == 0x0625 || cps[i + 1] == 0x0627)) {
            uint32_t ligCp = cps[i + 1] == 0x0622 ? 0xFEF5 : cps[i + 1] == 0x0623
                                 ? 0xFEF7 : cps[i + 1] == 0x0625 ? 0xFEF9 : 0xFEFB;
            if (joinForm[i] == 3 || joinForm[i] == 2) ligCp += 1;  // final form
            uint32_t gid = font.glyphId(ligCp);
            if (gid) {
                items.push_back({gid, cp, (int)i, joinForm[i], false});
                ++i;
                continue;
            }
        }
        uint32_t gid = font.glyphId(cp);
        int form = joinForm[i];
        if (form != 0 || arabicDualJoining(cp) || arabicRightJoining(cp)) {
            auto fit = impl.gsubSingle.find(formFeature[form]);
            if (fit != impl.gsubSingle.end()) {
                auto git = fit->second.find(gid);
                if (git != fit->second.end() && git->second) gid = git->second;
                else if (form != 0) {
                    uint32_t pres = arabicPresentationForm(cp, form);
                    uint32_t pg = pres ? font.glyphId(pres) : 0;
                    if (pg) gid = pg;
                }
            } else if (form != 0) {
                uint32_t pres = arabicPresentationForm(cp, form);
                uint32_t pg = pres ? font.glyphId(pres) : 0;
                if (pg) gid = pg;
            }
        }
        items.push_back({gid, cp, (int)i, form, isCombiningMark(cp)});
    }
    // 3. GSUB ligatures (skip across combining marks: sequence must be
    //    consecutive non-combining items).
    if (!impl.ligatures.empty()) {
        std::vector<Item> out;
        for (size_t i = 0; i < items.size();) {
            bool matched = false;
            auto lit = impl.ligatures.find(items[i].gid);
            if (lit != impl.ligatures.end() && !items[i].combining) {
                for (const auto& lig : lit->second) {
                    size_t need = lig.first.size();
                    if (i + need >= items.size()) continue;  // need i+1..i+need
                    bool seqOk = true;
                    for (size_t k = 0; k < need; ++k) {
                        if (items[i + 1 + k].gid != lig.first[k] ||
                            items[i + 1 + k].combining) { seqOk = false; break; }
                    }
                    if (!seqOk) continue;
                    Item merged = items[i];
                    merged.gid = lig.second;
                    out.push_back(merged);
                    i += need + 1;
                    matched = true;
                    break;
                }
            }
            if (!matched) out.push_back(items[i++]);
        }
        items = out;
    }
    // 4. Advances, combining marks, kerning (logical order).
    logical.reserve(items.size());
    for (size_t i = 0; i < items.size(); ++i) {
        ShapedGlyph g;
        g.gid = items[i].gid;
        g.codepoint = items[i].cp;
        g.cluster = items[i].cluster;
        g.joinForm = items[i].joinForm;
        g.rtl = isStrongRtl(items[i].cp);
        if (items[i].combining) {
            g.xAdvance = 0;
            // Position over previous base glyph: back up by its advance and
            // center approximately (mark advance in font is usually 0 with
            // negative left side bearing already in the outline).
            if (!logical.empty()) {
                double prevAdv = logical.back().xAdvance;
                double markAdv = font.advance(g.gid);
                g.xOffset = -prevAdv + std::max(0.0, (prevAdv - markAdv) / 2);
                if (markAdv == 0) g.xOffset = -prevAdv;
            }
        } else {
            g.xAdvance = font.advance(g.gid);
        }
        logical.push_back(g);
    }
    for (size_t i = 0; i + 1 < logical.size(); ++i) {
        if (items[i].combining || items[i + 1].combining) continue;
        logical[i].xAdvance += font.kern(logical[i].gid, logical[i + 1].gid);
    }
    // 5. Bidi reorder to visual order. Reorder by cluster using the
    //    codepoint-level visual indices; glyphs of one cluster keep their
    //    relative order (base before marks in LTR, marks after base
    //    visually in RTL too because they share the cluster position).
    std::vector<int> visual = bidiVisualIndices(cps, baseRtl);
    std::map<int, int> clusterRank;
    for (size_t i = 0; i < visual.size(); ++i) clusterRank[visual[i]] = (int)i;
    std::stable_sort(logical.begin(), logical.end(),
                     [&](const ShapedGlyph& a, const ShapedGlyph& b) {
                         return clusterRank[a.cluster] < clusterRank[b.cluster];
                     });
    return logical;
}
std::vector<ShapedGlyph> shapeUtf8(const Font& font, const std::string& utf8,
                                   bool baseRtl) {
    return shape(font, utf8ToUtf32(utf8), baseRtl);
}
double shapedWidth(const std::vector<ShapedGlyph>& glyphs) {
    double w = 0;
    for (const auto& g : glyphs) w += g.xAdvance;
    return w;
}

// ------------------------------------------------------------------ discovery
namespace {
struct FontCatalogEntry {
    std::string path;
    int faceIndex = 0;
    std::string familyKey;
    std::string fullKey;
    bool bold = false, italic = false;
    bool scanned = false;  // family known
};
std::mutex g_catalogMutex;
bool g_catalogBuilt = false;
std::vector<FontCatalogEntry> g_catalog;
std::map<std::string, std::shared_ptr<Font>> g_registered;  // familyKey -> font
std::map<std::string, std::shared_ptr<Font>> g_cache;       // request key -> font

bool hasFontExtension(const std::string& path) {
    std::string lp = lowerStr(path);
    auto ends = [&](const char* suf) {
        size_t n = std::strlen(suf);
        return lp.size() > n && lp.compare(lp.size() - n, n, suf) == 0;
    };
    return ends(".ttf") || ends(".otf") || ends(".ttc") || ends(".otc") ||
           ends(".woff") || ends(".woff2");
}
void scanDir(const std::string& dir, int depth) {
    if (depth > 3 || dir.empty()) return;
#if defined(_WIN32)
    std::string pattern = dir + "\\*";
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::string name = fd.cFileName;
        if (name == "." || name == "..") continue;
        std::string path = dir + "\\" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) scanDir(path, depth + 1);
        else if (hasFontExtension(path)) g_catalog.push_back({path, 0, "", "", false, false, false});
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        std::string path = dir + "/" + name;
        struct stat st;
        if (stat(path.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) scanDir(path, depth + 1);
        else if (hasFontExtension(path))
            g_catalog.push_back({path, 0, "", "", false, false, false});
    }
    closedir(d);
#endif
}
bool runningUnderWine() {
#if defined(_WIN32)
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version") != nullptr;
#else
    return false;
#endif
}
void buildCatalog() {
    if (g_catalogBuilt) return;
    g_catalogBuilt = true;
    for (const std::string& dir : fontSearchDirs()) scanDir(dir, 0);
#if defined(_WIN32)
    // Registry Fonts key: values are "Family Name (TrueType)" -> file name.
    HKEY key;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                      "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts",
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        char windir[MAX_PATH] = {};
        GetWindowsDirectoryA(windir, MAX_PATH);
        std::string fontsDir = std::string(windir) + "\\Fonts\\";
        char name[512], value[MAX_PATH];
        for (DWORD i = 0;; ++i) {
            DWORD nameLen = sizeof(name), valueLen = sizeof(value), type = 0;
            LONG rc = RegEnumValueA(key, i, name, &nameLen, nullptr, &type,
                                    (LPBYTE)value, &valueLen);
            if (rc != ERROR_SUCCESS) break;
            if (type != REG_SZ) continue;
            std::string file = value;
            if (!hasFontExtension(file)) continue;
            std::string path = file.find('\\') != std::string::npos ||
                                       file.find(':') != std::string::npos
                                   ? file
                                   : fontsDir + file;
            FontCatalogEntry entry;
            entry.path = path;
            std::string fam = name;
            size_t paren = fam.rfind(" (");
            if (paren != std::string::npos) fam = fam.substr(0, paren);
            entry.familyKey = familyKey(fam);
            entry.scanned = true;
            std::string lf = lowerStr(fam);
            entry.bold = lf.find("bold") != std::string::npos;
            entry.italic = lf.find("italic") != std::string::npos ||
                           lf.find("oblique") != std::string::npos;
            g_catalog.push_back(entry);
        }
        RegCloseKey(key);
    }
#endif
}
// Ensure entry family/style known by loading the font header (cached in
// entry). TTC files expand into one entry per face on first scan.
bool scanEntry(FontCatalogEntry& entry) {
    if (entry.scanned) return true;
    Font probe;
    if (!probe.loadFromFile(entry.path, entry.faceIndex)) {
        entry.scanned = true;
        return false;
    }
    entry.familyKey = familyKey(probe.familyName());
    entry.fullKey = familyKey(probe.fullName());
    entry.bold = probe.bold();
    entry.italic = probe.italic();
    entry.scanned = true;
    return true;
}
}  // namespace

std::vector<std::string> fontSearchDirs() {
    std::vector<std::string> dirs;
    if (const char* env = std::getenv("STARPLAYER_FONT_DIR"))
        if (*env) dirs.push_back(env);
#if defined(_WIN32)
    char windir[MAX_PATH] = {};
    if (GetWindowsDirectoryA(windir, MAX_PATH))
        dirs.push_back(std::string(windir) + "\\Fonts");
    char localApp[MAX_PATH] = {};
    if (GetEnvironmentVariableA("LOCALAPPDATA", localApp, MAX_PATH))
        dirs.push_back(std::string(localApp) + "\\Microsoft\\Windows\\Fonts");
    if (runningUnderWine()) dirs.push_back("Z:\\usr\\share\\fonts");
#else
    dirs.push_back("/usr/share/fonts");
    dirs.push_back("/usr/local/share/fonts");
    if (const char* home = std::getenv("HOME")) {
        dirs.push_back(std::string(home) + "/.fonts");
        dirs.push_back(std::string(home) + "/.local/share/fonts");
    }
#endif
    return dirs;
}

void registerFontData(const std::string& family, const uint8_t* data, size_t size) {
    auto font = std::make_shared<Font>();
    if (!font->loadFromMemory(data, size)) return;
    std::lock_guard<std::mutex> lock(g_catalogMutex);
    g_registered[familyKey(family)] = font;
    if (!font->familyName().empty())
        g_registered[familyKey(font->familyName())] = font;
    g_cache.clear();
}

namespace { std::shared_ptr<Font> findAnyFontLocked(); }
std::shared_ptr<Font> findSystemFont(const std::string& familyHint, bool bold,
                                     bool italic) {
    std::lock_guard<std::mutex> lock(g_catalogMutex);
    std::string cacheKey = lowerStr(familyHint) + (bold ? "|b" : "") +
                           (italic ? "|i" : "");
    auto cached = g_cache.find(cacheKey);
    if (cached != g_cache.end()) return cached->second;
    // Explicit file override (self-tests / user config).
    if (const char* envFile = std::getenv("STARPLAYER_FONT_FILE")) {
        auto font = std::make_shared<Font>();
        if (*envFile && font->loadFromFile(envFile)) {
            g_cache[cacheKey] = font;
            return font;
        }
    }
    // Parse CSS family list.
    std::vector<std::string> families;
    {
        size_t i = 0;
        while (i <= familyHint.size()) {
            size_t comma = familyHint.find(',', i);
            std::string one = trimStr(familyHint.substr(
                i, comma == std::string::npos ? std::string::npos : comma - i));
            if (one.size() >= 2 && (one.front() == '"' || one.front() == '\''))
                one = one.substr(1, one.size() - 2);
            if (!one.empty()) families.push_back(one);
            if (comma == std::string::npos) break;
            i = comma + 1;
        }
    }
    // Generic family mapping + metric-compatible substitutes.
    auto expand = [](const std::string& fam) {
        std::string lf = lowerStr(fam);
        std::vector<std::string> out;
        auto add = [&](std::initializer_list<const char*> names) {
            for (const char* n : names) out.push_back(n);
        };
        if (lf == "sans-serif" || lf == "sans" || lf == "system-ui")
            add({"Segoe UI", "Arial", "Liberation Sans", "DejaVu Sans",
                 "Noto Sans", "Helvetica"});
        else if (lf == "serif")
            add({"Times New Roman", "Liberation Serif", "DejaVu Serif",
                 "Noto Serif", "Georgia"});
        else if (lf == "monospace" || lf == "mono")
            add({"Consolas", "Courier New", "Liberation Mono", "DejaVu Sans Mono",
                 "Noto Sans Mono"});
        else if (lf == "cursive")
            add({"Comic Sans MS", "Segoe Script", "DejaVu Sans"});
        else if (lf == "fantasy")
            add({"Impact", "DejaVu Sans"});
        else if (lf == "helvetica" || lf == "arial" || lf == "helvetica neue")
            add({fam.c_str(), "Arial", "Liberation Sans", "DejaVu Sans", "Noto Sans"});
        else if (lf == "times" || lf == "times new roman" || lf == "times-roman")
            add({fam.c_str(), "Times New Roman", "Liberation Serif", "DejaVu Serif"});
        else if (lf == "courier" || lf == "courier new")
            add({fam.c_str(), "Courier New", "Liberation Mono", "DejaVu Sans Mono"});
        else if (lf == "symbol")
            add({"Symbol", "DejaVu Sans"});
        else if (lf == "zapfdingbats")
            add({"Wingdings", "DejaVu Sans"});
        else
            out.push_back(fam);
        return out;
    };
    std::vector<std::string> wanted;
    for (const std::string& fam : families)
        for (const std::string& e : expand(fam)) wanted.push_back(e);
    if (wanted.empty()) wanted = expand("sans-serif");
    // Registered (@font-face) fonts first.
    for (const std::string& fam : families) {
        auto it = g_registered.find(familyKey(fam));
        if (it != g_registered.end()) {
            g_cache[cacheKey] = it->second;
            return it->second;
        }
    }
    buildCatalog();
    // Score catalog entries: family match dominates, style breaks ties.
    // Entries are scanned lazily; file-name heuristics avoid loading every
    // font on disk when the family clearly isn't there.
    std::shared_ptr<Font> best;
    int bestScore = -1;
    for (const std::string& want : wanted) {
        std::string wantKey = familyKey(want);
        int wantRank = 1000 - (int)(&want - &wanted[0]) * 10;
        for (FontCatalogEntry& entry : g_catalog) {
            if (!entry.scanned) {
                // Cheap filename pre-filter.
                std::string fileKey = familyKey(entry.path);
                std::string stem = wantKey;
                // e.g. "liberationsans" appears in LiberationSans-Regular.ttf
                if (fileKey.find(stem.substr(0, std::min<size_t>(stem.size(), 8))) ==
                    std::string::npos)
                    continue;
                if (!scanEntry(entry)) continue;
            }
            if (entry.familyKey != wantKey && entry.fullKey != wantKey) continue;
            int score = wantRank;
            if (entry.bold == bold) score += 4;
            if (entry.italic == italic) score += 2;
            if (score <= bestScore) continue;
            auto font = std::make_shared<Font>();
            if (!font->loadFromFile(entry.path, entry.faceIndex)) continue;
            // Verify the loaded face really is the wanted family (TTC faces
            // beyond the first are not catalogued separately).
            if (familyKey(font->familyName()) != wantKey &&
                familyKey(font->fullName()) != wantKey)
                continue;
            best = font;
            bestScore = score;
            if (entry.bold == bold && entry.italic == italic &&
                &want == &wanted[0]) {
                g_cache[cacheKey] = best;
                return best;
            }
        }
        if (best) break;  // first family with any match wins
    }
    if (!best) best = findAnyFontLocked();
    g_cache[cacheKey] = best;
    return best;
}

namespace {
std::shared_ptr<Font> findAnyFontLocked() {  // g_catalogMutex held
    buildCatalog();
    // Prefer well-known defaults by filename before scanning everything.
    static const char* preferred[] = {
        "arial.ttf", "segoeui.ttf", "LiberationSans-Regular.ttf",
        "DejaVuSans.ttf", "NotoSans-Regular.ttf", "tahoma.ttf",
        "LiberationSerif-Regular.ttf", "DejaVuSerif.ttf"};
    for (const char* name : preferred) {
        for (FontCatalogEntry& entry : g_catalog) {
            std::string lp = lowerStr(entry.path);
            std::string ln = lowerStr(name);
            if (lp.size() >= ln.size() &&
                lp.compare(lp.size() - ln.size(), ln.size(), ln) == 0) {
                auto font = std::make_shared<Font>();
                if (font->loadFromFile(entry.path, entry.faceIndex))
                    return font;
            }
        }
    }
    for (FontCatalogEntry& entry : g_catalog) {
        auto font = std::make_shared<Font>();
        if (font->loadFromFile(entry.path, entry.faceIndex) &&
            font->hasCodepoint('A'))
            return font;
    }
    return nullptr;
}
}  // namespace
std::shared_ptr<Font> findAnyFont() {
    std::lock_guard<std::mutex> lock(g_catalogMutex);
    return findAnyFontLocked();
}

}  // namespace starfont
