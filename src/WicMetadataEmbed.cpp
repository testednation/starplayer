// WicMetadataEmbed.cpp - dependency-free metadata extract/embed.
// Pure C++17: own DEFLATE inflate + fixed-Huffman deflate, CRC32.
// See WicMetadataEmbed.h for the contract.
#include "WicMetadataEmbed.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

namespace {

// ---------------------------------------------------------------- utilities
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
uint16_t rd16le(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t rd32le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
uint32_t rd32be(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
void wr16le(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8));
}
void wr32le(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8));
    v.push_back((uint8_t)(x >> 16)); v.push_back((uint8_t)(x >> 24));
}
void wr32be(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x >> 24)); v.push_back((uint8_t)(x >> 16));
    v.push_back((uint8_t)(x >> 8)); v.push_back((uint8_t)x);
}
uint32_t crc32Of(const uint8_t* d, size_t n) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) c = table[(c ^ d[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}
uint32_t adler32Of(const uint8_t* d, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a = (a + d[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

// ------------------------------------------------------------- DEFLATE
struct BitReader {
    const uint8_t* d; size_t n; size_t pos = 0; uint32_t bitbuf = 0; int bitcnt = 0;
    int bits(int need) {
        while (bitcnt < need) {
            if (pos >= n) return -1;
            bitbuf |= (uint32_t)d[pos++] << bitcnt;
            bitcnt += 8;
        }
        int v = (int)(bitbuf & ((1u << need) - 1u));
        bitbuf >>= need; bitcnt -= need;
        return v;
    }
};
struct Huffman {
    uint16_t counts[16] = {};
    std::vector<uint16_t> symbols;
    bool build(const uint8_t* lengths, int n) {
        std::memset(counts, 0, sizeof(counts));
        for (int i = 0; i < n; ++i) counts[lengths[i]]++;
        if (counts[0] == n) return false;
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left <<= 1; left -= counts[len];
            if (left < 0) return false;
        }
        uint16_t offs[16] = {};
        for (int len = 1; len < 15; ++len) offs[len + 1] = offs[len] + counts[len];
        symbols.assign(n, 0);
        for (int i = 0; i < n; ++i)
            if (lengths[i]) symbols[offs[lengths[i]]++] = (uint16_t)i;
        return true;
    }
    int decode(BitReader& br) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            int b = br.bits(1);
            if (b < 0) return -1;
            code = (code << 1) | b;
            int count = counts[len];
            if (code - first < count) return symbols[index + (code - first)];
            index += count;
            first = (first + count) << 1;
        }
        return -1;
    }
};
const int kLenBase[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
const int kLenExtra[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
const int kDistBase[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
const int kDistExtra[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

bool inflateRaw(const uint8_t* d, size_t n, std::vector<uint8_t>& out) {
    BitReader br{d, n};
    out.clear();
    for (;;) {
        int bfinal = br.bits(1);
        int btype = br.bits(2);
        if (bfinal < 0 || btype < 0) return false;
        if (btype == 0) {
            int drop = br.bitcnt % 8;
            br.bitbuf >>= drop; br.bitcnt -= drop;
            int len = br.bits(16), nlen = br.bits(16);
            if (len < 0 || (len ^ nlen) != 0xFFFF) return false;
            for (int i = 0; i < len; ++i) {
                int b = br.bits(8);
                if (b < 0) return false;
                out.push_back((uint8_t)b);
            }
        } else if (btype == 1 || btype == 2) {
            Huffman lit, dist;
            if (btype == 1) {
                uint8_t ll[288], dl[32];
                for (int i = 0; i < 288; ++i) ll[i] = (uint8_t)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                if (!lit.build(ll, 288) || !dist.build(dl, 32)) return false;
            } else {
                int hlit = br.bits(5), hdist = br.bits(5), hclen = br.bits(4);
                if (hlit < 0 || hdist < 0 || hclen < 0) return false;
                hlit += 257; hdist += 1; hclen += 4;
                static const int order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                uint8_t cl[19] = {};
                for (int i = 0; i < hclen; ++i) {
                    int v = br.bits(3);
                    if (v < 0) return false;
                    cl[order[i]] = (uint8_t)v;
                }
                Huffman ch;
                if (!ch.build(cl, 19)) return false;
                uint8_t lengths[288 + 32] = {};
                int total = hlit + hdist, i = 0;
                while (i < total) {
                    int sym = ch.decode(br);
                    if (sym < 0) return false;
                    if (sym < 16) lengths[i++] = (uint8_t)sym;
                    else if (sym == 16) {
                        if (i == 0) return false;
                        int rep = br.bits(2);
                        if (rep < 0) return false;
                        rep += 3;
                        uint8_t prev = lengths[i - 1];
                        while (rep-- > 0) { if (i >= total) return false; lengths[i++] = prev; }
                    } else if (sym == 17) {
                        int rep = br.bits(3);
                        if (rep < 0) return false;
                        rep += 3;
                        while (rep-- > 0) { if (i >= total) return false; lengths[i++] = 0; }
                    } else {
                        int rep = br.bits(7);
                        if (rep < 0) return false;
                        rep += 11;
                        while (rep-- > 0) { if (i >= total) return false; lengths[i++] = 0; }
                    }
                }
                if (!lit.build(lengths, hlit)) return false;
                bool anyDist = false;
                for (int k = 0; k < hdist; ++k) if (lengths[hlit + k]) anyDist = true;
                if (!anyDist) { uint8_t one[1] = {1}; if (!dist.build(one, 1)) return false; }
                else if (!dist.build(lengths + hlit, hdist)) return false;
            }
            for (;;) {
                int sym = lit.decode(br);
                if (sym < 0) return false;
                if (sym < 256) {
                    out.push_back((uint8_t)sym);
                    if (out.size() > (256u << 20)) return false;
                } else if (sym == 256) break;
                else {
                    int li = sym - 257;
                    if (li >= 29) return false;
                    int len = kLenBase[li];
                    if (kLenExtra[li]) {
                        int e = br.bits(kLenExtra[li]);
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
                    if ((size_t)distv > out.size()) return false;
                    size_t from = out.size() - (size_t)distv;
                    for (int k = 0; k < len; ++k) out.push_back(out[from + (size_t)k]);
                    if (out.size() > (256u << 20)) return false;
                }
            }
        } else return false;
        if (bfinal) break;
    }
    return true;
}
bool inflateZlib(const uint8_t* d, size_t n, std::vector<uint8_t>& out) {
    if (n >= 2 && (d[0] & 0x0F) == 8 && (((unsigned)d[0] << 8) + d[1]) % 31 == 0) {
        if (d[1] & 0x20) return false;
        return inflateRaw(d + 2, n - 2, out);
    }
    return inflateRaw(d, n, out);
}
// Fixed-Huffman DEFLATE compressor with greedy LZ77 (hash chains).
std::vector<uint8_t> deflateZlib(const uint8_t* d, size_t n) {
    struct BitWriter {
        std::vector<uint8_t> out;
        uint32_t bitbuf = 0;
        int bitcnt = 0;
        void bits(uint32_t v, int count) {  // LSB-first fields
            bitbuf |= v << bitcnt;
            bitcnt += count;
            while (bitcnt >= 8) {
                out.push_back((uint8_t)bitbuf);
                bitbuf >>= 8; bitcnt -= 8;
            }
        }
        void huff(uint32_t code, int count) {  // Huffman codes are MSB-first
            uint32_t rev = 0;
            for (int i = 0; i < count; ++i) rev = (rev << 1) | ((code >> i) & 1);
            bits(rev, count);
        }
        void finish() {
            if (bitcnt > 0) out.push_back((uint8_t)bitbuf);
            bitbuf = 0; bitcnt = 0;
        }
    };
    // Fixed Huffman codes.
    uint16_t litCode[288];
    uint8_t litLen[288];
    for (int i = 0; i < 288; ++i)
        litLen[i] = (uint8_t)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
    {
        uint16_t blCount[16] = {};
        for (int i = 0; i < 288; ++i) blCount[litLen[i]]++;
        uint16_t nextCode[16] = {};
        uint16_t code = 0;
        for (int b = 1; b < 16; ++b) {
            code = (uint16_t)((code + blCount[b - 1]) << 1);
            nextCode[b] = code;
        }
        for (int i = 0; i < 288; ++i) litCode[i] = nextCode[litLen[i]]++;
    }
    BitWriter bw;
    bw.bits(1, 1);  // BFINAL
    bw.bits(1, 2);  // BTYPE=fixed
    auto emitLit = [&](int sym) { bw.huff(litCode[sym], litLen[sym]); };
    auto emitMatch = [&](int len, int dist) {
        int li = 28;
        while (li > 0 && kLenBase[li] > len) --li;
        emitLit(257 + li);
        if (kLenExtra[li]) bw.bits((uint32_t)(len - kLenBase[li]), kLenExtra[li]);
        int di = 29;
        while (di > 0 && kDistBase[di] > dist) --di;
        bw.huff((uint32_t)di, 5);
        if (kDistExtra[di]) bw.bits((uint32_t)(dist - kDistBase[di]), kDistExtra[di]);
    };
    const int kHashBits = 15;
    std::vector<int> head(1 << kHashBits, -1);
    std::vector<int> prev(n, -1);
    auto hash3 = [&](size_t i) {
        uint32_t v = ((uint32_t)d[i] << 16) | ((uint32_t)d[i + 1] << 8) | d[i + 2];
        return (int)((v * 2654435761u) >> (32 - kHashBits));
    };
    size_t i = 0;
    while (i < n) {
        int bestLen = 0, bestDist = 0;
        if (i + 3 <= n) {
            int h = hash3(i);
            int cand = head[h];
            int chain = 0;
            while (cand >= 0 && i - (size_t)cand <= 32768 && chain++ < 64) {
                int len = 0;
                int maxLen = (int)std::min<size_t>(258, n - i);
                while (len < maxLen && d[(size_t)cand + len] == d[i + len]) ++len;
                if (len >= 3 && len > bestLen) {
                    bestLen = len;
                    bestDist = (int)(i - (size_t)cand);
                    if (len >= 258) break;
                }
                cand = prev[cand];
            }
            prev[i] = head[h];
            head[h] = (int)i;
        }
        if (bestLen >= 3) {
            emitMatch(bestLen, bestDist);
            // Insert hash entries for skipped positions (bounded work).
            size_t end = i + (size_t)bestLen;
            for (size_t k = i + 1; k < end && k + 3 <= n; ++k) {
                int h = hash3(k);
                prev[k] = head[h];
                head[h] = (int)k;
            }
            i = end;
        } else {
            emitLit(d[i]);
            ++i;
        }
    }
    emitLit(256);
    bw.finish();
    std::vector<uint8_t> out;
    out.push_back(0x78);
    out.push_back(0x9C);
    out.insert(out.end(), bw.out.begin(), bw.out.end());
    wr32be(out, adler32Of(d, n));
    return out;
}

// ---------------------------------------------------------------- TIFF/EXIF
struct TiffEntry {
    uint16_t tag = 0, type = 0;
    uint32_t count = 0;
    std::vector<uint8_t> raw;  // count * typeSize bytes, file byte order
    uint32_t valueOffset = 0;  // file offset of external value (0 = inline)
};
int tiffTypeSize(int type) {
    static const int sizes[] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4};
    return type >= 1 && type <= 13 ? sizes[type] : 1;
}
struct TiffReader {
    const uint8_t* d;
    size_t n;
    bool le = true;
    bool ok = false;
    TiffReader(const uint8_t* d_, size_t n_) : d(d_), n(n_) {
        if (n >= 8) {
            if (d[0] == 'I' && d[1] == 'I') le = true;
            else if (d[0] == 'M' && d[1] == 'M') le = false;
            else return;
            if (u16(2) == 42) ok = true;
        }
    }
    uint16_t u16(size_t off) const {
        if (off + 2 > n) return 0;
        return le ? rd16le(d + off) : (uint16_t)((d[off] << 8) | d[off + 1]);
    }
    uint32_t u32(size_t off) const {
        if (off + 4 > n) return 0;
        return le ? rd32le(d + off) : rd32be(d + off);
    }
    uint32_t ifd0Offset() const { return u32(4); }
    // Read one IFD; returns next-IFD offset (0 = none).
    uint32_t readIfd(uint32_t offset, std::vector<TiffEntry>& entries) const {
        entries.clear();
        if (offset == 0 || offset + 2 > n) return 0;
        uint16_t count = u16(offset);
        size_t base = offset + 2;
        if (base + (size_t)count * 12 + 4 > n) return 0;
        for (uint16_t i = 0; i < count; ++i) {
            size_t e = base + (size_t)i * 12;
            TiffEntry entry;
            entry.tag = u16(e);
            entry.type = u16(e + 2);
            entry.count = u32(e + 4);
            size_t bytes = (size_t)entry.count * tiffTypeSize(entry.type);
            if (bytes > (64u << 20)) continue;
            if (bytes <= 4) {
                entry.raw.assign(d + e + 8, d + e + 8 + bytes);
            } else {
                uint32_t voff = u32(e + 8);
                if (voff + bytes > n) continue;
                entry.valueOffset = voff;
                entry.raw.assign(d + voff, d + voff + bytes);
            }
            entries.push_back(entry);
        }
        return u32(base + (size_t)count * 12);
    }
    const TiffEntry* find(const std::vector<TiffEntry>& entries, uint16_t tag) const {
        for (const TiffEntry& e : entries)
            if (e.tag == tag) return &e;
        return nullptr;
    }
    // Value interpretation helpers (entry raw in file byte order).
    uint32_t entryU32(const TiffEntry& e, size_t idx = 0) const {
        size_t ts = tiffTypeSize(e.type);
        size_t off = idx * ts;
        if (off + ts > e.raw.size()) return 0;
        const uint8_t* p = e.raw.data() + off;
        switch (e.type) {
            case 1: case 2: case 6: case 7: return p[0];
            case 3: case 8: return le ? rd16le(p) : (uint16_t)((p[0] << 8) | p[1]);
            case 4: case 9: case 13: return le ? rd32le(p) : rd32be(p);
            default: return 0;
        }
    }
    double entryRational(const TiffEntry& e, size_t idx = 0) const {
        size_t off = idx * 8;
        if (off + 8 > e.raw.size()) return 0;
        const uint8_t* p = e.raw.data() + off;
        uint32_t num = le ? rd32le(p) : rd32be(p);
        uint32_t den = le ? rd32le(p + 4) : rd32be(p + 4);
        if (e.type == 10) {  // SRATIONAL
            int32_t snum = (int32_t)num, sden = (int32_t)den;
            return sden != 0 ? (double)snum / sden : 0;
        }
        return den != 0 ? (double)num / den : 0;
    }
    std::string entryAscii(const TiffEntry& e) const {
        std::string s(e.raw.begin(), e.raw.end());
        size_t nul = s.find('\0');
        if (nul != std::string::npos) s.resize(nul);
        return trimStr(s);
    }
};
std::string formatNumber(double v) {
    char buf[64];
    if (v == std::floor(v) && std::fabs(v) < 1e15)
        std::snprintf(buf, sizeof(buf), "%lld", (long long)v);
    else
        std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}
void tagsFromIfd(const TiffReader& tr, const std::vector<TiffEntry>& entries,
                 const std::map<uint16_t, const char*>& names,
                 std::map<std::string, std::string>& tags) {
    for (const TiffEntry& e : entries) {
        auto it = names.find(e.tag);
        if (it == names.end()) continue;
        std::string value;
        if (e.type == 2) value = tr.entryAscii(e);
        else if (e.type == 5 || e.type == 10) value = formatNumber(tr.entryRational(e));
        else if (e.count >= 1) {
            value = formatNumber(tr.entryU32(e));
            for (uint32_t k = 1; k < e.count && k < 8; ++k)
                value += " " + formatNumber(tr.entryU32(e, k));
        }
        if (!value.empty()) tags[it->second] = value;
    }
}
// Parse an EXIF/TIFF blob into tags (+ thumbnail). Returns false if not TIFF.
bool parseTiffTags(const uint8_t* d, size_t n,
                   std::map<std::string, std::string>& tags,
                   std::vector<uint8_t>* thumbnail,
                   std::vector<uint8_t>* xmpOut = nullptr,
                   std::vector<uint8_t>* iccOut = nullptr) {
    TiffReader tr(d, n);
    if (!tr.ok) return false;
    static const std::map<uint16_t, const char*> ifd0Names = {
        {270, "ImageDescription"}, {271, "Make"}, {272, "Model"},
        {274, "Orientation"}, {282, "XResolution"}, {283, "YResolution"},
        {296, "ResolutionUnit"}, {305, "Software"}, {306, "DateTime"},
        {315, "Artist"}, {33432, "Copyright"}, {34675, nullptr},
    };
    static const std::map<uint16_t, const char*> exifNames = {
        {33434, "ExposureTime"}, {33437, "FNumber"}, {34855, "ISOSpeedRatings"},
        {36867, "DateTimeOriginal"}, {36868, "CreateDate"},
        {37377, "ShutterSpeedValue"}, {37378, "ApertureValue"},
        {37383, "MeteringMode"}, {37385, "Flash"}, {37386, "FocalLength"},
        {40962, "PixelXDimension"}, {40963, "PixelYDimension"},
        {42036, "LensModel"}, {37500, nullptr},
    };
    std::vector<TiffEntry> ifd0;
    uint32_t next = tr.readIfd(tr.ifd0Offset(), ifd0);
    std::map<uint16_t, const char*> names0;
    for (const auto& kv : ifd0Names) if (kv.second) names0[kv.first] = kv.second;
    tagsFromIfd(tr, ifd0, names0, tags);
    if (xmpOut) {
        if (const TiffEntry* e = tr.find(ifd0, 700)) *xmpOut = e->raw;
    }
    if (iccOut) {
        if (const TiffEntry* e = tr.find(ifd0, 34675)) *iccOut = e->raw;
    }
    if (const TiffEntry* ptr = tr.find(ifd0, 34665)) {
        std::vector<TiffEntry> exifIfd;
        tr.readIfd(tr.entryU32(*ptr), exifIfd);
        std::map<uint16_t, const char*> namesE;
        for (const auto& kv : exifNames) if (kv.second) namesE[kv.first] = kv.second;
        tagsFromIfd(tr, exifIfd, namesE, tags);
    }
    if (const TiffEntry* ptr = tr.find(ifd0, 34853)) {
        std::vector<TiffEntry> gps;
        tr.readIfd(tr.entryU32(*ptr), gps);
        const TiffEntry* latRef = tr.find(gps, 1);
        const TiffEntry* lat = tr.find(gps, 2);
        const TiffEntry* lonRef = tr.find(gps, 3);
        const TiffEntry* lon = tr.find(gps, 4);
        auto coord = [&](const TiffEntry* vals, const TiffEntry* ref) -> std::string {
            if (!vals || vals->count < 3) return "";
            double v = tr.entryRational(*vals, 0) + tr.entryRational(*vals, 1) / 60 +
                       tr.entryRational(*vals, 2) / 3600;
            std::string r = ref ? tr.entryAscii(*ref) : "";
            if (r == "S" || r == "W") v = -v;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.6f", v);
            return buf;
        };
        std::string la = coord(lat, latRef), lo = coord(lon, lonRef);
        if (!la.empty()) tags["GPSLatitude"] = la;
        if (!lo.empty()) tags["GPSLongitude"] = lo;
    }
    if (thumbnail && next != 0) {
        std::vector<TiffEntry> ifd1;
        tr.readIfd(next, ifd1);
        const TiffEntry* off = tr.find(ifd1, 513);
        const TiffEntry* len = tr.find(ifd1, 514);
        if (off && len) {
            uint32_t o = tr.entryU32(*off), l = tr.entryU32(*len);
            if (o + l <= n && l > 0) thumbnail->assign(d + o, d + o + l);
        }
    }
    return true;
}

// XMP -> tags (only fills keys not already present).
std::string xmlUnescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '&') {
            size_t semi = s.find(';', i);
            if (semi != std::string::npos && semi - i < 10) {
                std::string ent = s.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out += '&'; i = semi + 1; continue; }
                if (ent == "lt") { out += '<'; i = semi + 1; continue; }
                if (ent == "gt") { out += '>'; i = semi + 1; continue; }
                if (ent == "quot") { out += '"'; i = semi + 1; continue; }
                if (ent == "apos") { out += '\''; i = semi + 1; continue; }
                if (!ent.empty() && ent[0] == '#') {
                    out += (char)std::strtoul(ent.c_str() + 1, nullptr, 10);
                    i = semi + 1;
                    continue;
                }
            }
        }
        out += s[i++];
    }
    return out;
}
std::string xmlEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}
void tagsFromXmp(const std::string& xmp, std::map<std::string, std::string>& tags) {
    auto setIfAbsent = [&](const char* key, const std::string& value) {
        std::string v = trimStr(xmlUnescape(value));
        if (!v.empty() && !tags.count(key)) tags[key] = v;
    };
    // Element form: <ns:Prop>text</ns:Prop> or with rdf:Alt/Seq/Bag li items.
    auto elementValues = [&](const char* prop) {
        std::vector<std::string> values;
        std::string open = std::string("<") + prop;
        size_t p = 0;
        while ((p = xmp.find(open, p)) != std::string::npos) {
            size_t gt = xmp.find('>', p);
            if (gt == std::string::npos) break;
            if (gt > p && xmp[gt - 1] == '/') { p = gt + 1; continue; }
            std::string close = std::string("</") + prop + ">";
            size_t cp = xmp.find(close, gt);
            if (cp == std::string::npos) break;
            std::string inner = xmp.substr(gt + 1, cp - gt - 1);
            size_t li = 0;
            bool anyLi = false;
            while ((li = inner.find("<rdf:li", li)) != std::string::npos) {
                size_t lgt = inner.find('>', li);
                size_t lcp = inner.find("</rdf:li>", li);
                if (lgt == std::string::npos || lcp == std::string::npos) break;
                values.push_back(inner.substr(lgt + 1, lcp - lgt - 1));
                anyLi = true;
                li = lcp + 9;
            }
            if (!anyLi && inner.find('<') == std::string::npos) values.push_back(inner);
            p = cp + close.size();
        }
        return values;
    };
    auto attrValue = [&](const char* prop) {
        std::string key = std::string(prop) + "=\"";
        size_t p = xmp.find(key);
        if (p == std::string::npos) return std::string();
        size_t e = xmp.find('"', p + key.size());
        return e == std::string::npos ? std::string()
                                      : xmp.substr(p + key.size(), e - p - key.size());
    };
    auto first = [&](const char* prop) {
        auto vals = elementValues(prop);
        if (!vals.empty()) return vals[0];
        return attrValue(prop);
    };
    setIfAbsent("Title", first("dc:title"));
    setIfAbsent("Author", first("dc:creator"));
    setIfAbsent("Description", first("dc:description"));
    setIfAbsent("Copyright", first("dc:rights"));
    setIfAbsent("CreatorTool", first("xmp:CreatorTool"));
    setIfAbsent("CreateDate", first("xmp:CreateDate"));
    setIfAbsent("ModifyDate", first("xmp:ModifyDate"));
    setIfAbsent("Make", first("tiff:Make"));
    setIfAbsent("Model", first("tiff:Model"));
    setIfAbsent("Orientation", first("tiff:Orientation"));
    setIfAbsent("DateTimeOriginal", first("exif:DateTimeOriginal"));
    setIfAbsent("Software", first("xmp:CreatorTool"));
    setIfAbsent("Credit", first("photoshop:Credit"));
    setIfAbsent("Headline", first("photoshop:Headline"));
    auto subjects = elementValues("dc:subject");
    if (!subjects.empty() && !tags.count("Keywords")) {
        std::string joined;
        for (size_t i = 0; i < subjects.size(); ++i) {
            if (i) joined += "; ";
            joined += trimStr(xmlUnescape(subjects[i]));
        }
        if (!joined.empty()) tags["Keywords"] = joined;
    }
    setIfAbsent("Keywords", first("pdf:Keywords"));
}

// Date conversions between EXIF "YYYY:MM:DD HH:MM:SS" and ISO 8601.
std::string exifDateToIso(const std::string& s) {
    if (s.size() >= 19 && s[4] == ':' && s[7] == ':')
        return s.substr(0, 4) + "-" + s.substr(5, 2) + "-" + s.substr(8, 2) + "T" +
               s.substr(11, 8);
    return s;
}
std::string isoDateToExif(const std::string& s) {
    if (s.size() >= 19 && s[4] == '-' && s[7] == '-')
        return s.substr(0, 4) + ":" + s.substr(5, 2) + ":" + s.substr(8, 2) + " " +
               s.substr(11, 8);
    return s;
}

// ---------------------------------------------------------------- builders
// Serialize one IFD (little- or big-endian) at `offset` within a buffer that
// will be placed there; external values follow the IFD. Entries must be
// sorted by tag. Returns total bytes occupied.
struct TiffWriteEntry {
    uint16_t tag, type;
    uint32_t count;
    std::vector<uint8_t> raw;  // in target byte order
};
size_t writeIfd(std::vector<uint8_t>& out, uint32_t offset,
                const std::vector<TiffWriteEntry>& entries, uint32_t nextOffset,
                bool le) {
    auto put16 = [&](uint16_t v) {
        if (le) wr16le(out, v);
        else { out.push_back((uint8_t)(v >> 8)); out.push_back((uint8_t)v); }
    };
    auto put32 = [&](uint32_t v) {
        if (le) wr32le(out, v);
        else wr32be(out, v);
    };
    size_t ifdSize = 2 + entries.size() * 12 + 4;
    uint32_t dataOffset = offset + (uint32_t)ifdSize;
    std::vector<uint8_t> external;
    put16((uint16_t)entries.size());
    for (const TiffWriteEntry& e : entries) {
        put16(e.tag);
        put16(e.type);
        put32(e.count);
        if (e.raw.size() <= 4) {
            for (size_t i = 0; i < 4; ++i)
                out.push_back(i < e.raw.size() ? e.raw[i] : 0);
        } else {
            if (dataOffset % 2) { external.push_back(0); ++dataOffset; }
            put32(dataOffset);
            external.insert(external.end(), e.raw.begin(), e.raw.end());
            dataOffset += (uint32_t)e.raw.size();
        }
    }
    put32(nextOffset);
    out.insert(out.end(), external.begin(), external.end());
    return ifdSize + external.size();
}
TiffWriteEntry asciiEntry(uint16_t tag, const std::string& value) {
    TiffWriteEntry e;
    e.tag = tag; e.type = 2;
    e.count = (uint32_t)value.size() + 1;
    e.raw.assign(value.begin(), value.end());
    e.raw.push_back(0);
    return e;
}
TiffWriteEntry shortEntry(uint16_t tag, uint16_t value, bool le) {
    TiffWriteEntry e;
    e.tag = tag; e.type = 3; e.count = 1;
    if (le) wr16le(e.raw, value);
    else { e.raw.push_back((uint8_t)(value >> 8)); e.raw.push_back((uint8_t)value); }
    return e;
}
TiffWriteEntry longEntry(uint16_t tag, uint32_t value, bool le) {
    TiffWriteEntry e;
    e.tag = tag; e.type = 4; e.count = 1;
    if (le) wr32le(e.raw, value);
    else wr32be(e.raw, value);
    return e;
}
const std::string* tagVal(const std::map<std::string, std::string>& tags, const char* key) {
    auto it = tags.find(key);
    return it == tags.end() || it->second.empty() ? nullptr : &it->second;
}
}  // namespace

std::vector<uint8_t> StarBuildExifBlob(const std::map<std::string, std::string>& tags) {
    std::vector<TiffWriteEntry> ifd0, exifIfd;
    if (const std::string* v = tagVal(tags, "ImageDescription")) ifd0.push_back(asciiEntry(270, *v));
    else if (const std::string* v = tagVal(tags, "Description")) ifd0.push_back(asciiEntry(270, *v));
    if (const std::string* v = tagVal(tags, "Make")) ifd0.push_back(asciiEntry(271, *v));
    if (const std::string* v = tagVal(tags, "Model")) ifd0.push_back(asciiEntry(272, *v));
    if (const std::string* v = tagVal(tags, "Orientation")) {
        int o = std::atoi(v->c_str());
        if (o >= 1 && o <= 8) ifd0.push_back(shortEntry(274, (uint16_t)o, true));
    }
    if (const std::string* v = tagVal(tags, "Software")) ifd0.push_back(asciiEntry(305, *v));
    else if (const std::string* v = tagVal(tags, "CreatorTool")) ifd0.push_back(asciiEntry(305, *v));
    std::string dateTime;
    if (const std::string* v = tagVal(tags, "DateTime")) dateTime = isoDateToExif(*v);
    else if (const std::string* v = tagVal(tags, "ModifyDate")) dateTime = isoDateToExif(*v);
    if (!dateTime.empty()) ifd0.push_back(asciiEntry(306, dateTime));
    if (const std::string* v = tagVal(tags, "Artist")) ifd0.push_back(asciiEntry(315, *v));
    else if (const std::string* v = tagVal(tags, "Author")) ifd0.push_back(asciiEntry(315, *v));
    if (const std::string* v = tagVal(tags, "Copyright")) ifd0.push_back(asciiEntry(33432, *v));
    if (const std::string* v = tagVal(tags, "DateTimeOriginal"))
        exifIfd.push_back(asciiEntry(36867, isoDateToExif(*v)));
    if (const std::string* v = tagVal(tags, "CreateDate"))
        exifIfd.push_back(asciiEntry(36868, isoDateToExif(*v)));
    if (ifd0.empty() && exifIfd.empty()) return {};
    std::sort(ifd0.begin(), ifd0.end(),
              [](const TiffWriteEntry& a, const TiffWriteEntry& b) { return a.tag < b.tag; });
    std::sort(exifIfd.begin(), exifIfd.end(),
              [](const TiffWriteEntry& a, const TiffWriteEntry& b) { return a.tag < b.tag; });
    std::vector<uint8_t> out = {'I', 'I', 42, 0, 8, 0, 0, 0};
    if (!exifIfd.empty()) {
        // IFD0 gets a pointer entry; its offset depends on IFD0 size, which
        // depends on the pointer entry existing (fixed 12 bytes) - compute
        // sizes first with a dry run.
        std::vector<TiffWriteEntry> withPtr = ifd0;
        withPtr.push_back(longEntry(34665, 0, true));
        std::sort(withPtr.begin(), withPtr.end(),
                  [](const TiffWriteEntry& a, const TiffWriteEntry& b) { return a.tag < b.tag; });
        std::vector<uint8_t> dry;
        size_t ifd0Size = writeIfd(dry, 8, withPtr, 0, true);
        uint32_t exifOffset = 8 + (uint32_t)ifd0Size;
        if (exifOffset % 2) ++exifOffset;
        for (TiffWriteEntry& e : withPtr)
            if (e.tag == 34665) e = longEntry(34665, exifOffset, true);
        writeIfd(out, 8, withPtr, 0, true);
        while (out.size() < exifOffset) out.push_back(0);
        writeIfd(out, exifOffset, exifIfd, 0, true);
    } else {
        writeIfd(out, 8, ifd0, 0, true);
    }
    return out;
}

std::string StarBuildXmpPacket(const std::map<std::string, std::string>& tags) {
    std::string xmp;
    xmp += "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n";
    xmp += "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\" x:xmptk=\"StarPlayer\">\n";
    xmp += " <rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n";
    xmp += "  <rdf:Description rdf:about=\"\"";
    xmp += " xmlns:dc=\"http://purl.org/dc/elements/1.1/\"";
    xmp += " xmlns:photoshop=\"http://ns.adobe.com/photoshop/1.0/\"";
    xmp += " xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\"";
    xmp += " xmlns:tiff=\"http://ns.adobe.com/tiff/1.0/\"";
    xmp += " xmlns:exif=\"http://ns.adobe.com/exif/1.0/\"";
    xmp += " xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\">\n";
    auto alt = [&](const char* prop, const std::string* v) {
        if (!v) return;
        xmp += "   <" + std::string(prop) + "><rdf:Alt><rdf:li xml:lang=\"x-default\">" +
               xmlEscape(*v) + "</rdf:li></rdf:Alt></" + prop + ">\n";
    };
    auto seq = [&](const char* prop, const std::string* v) {
        if (!v) return;
        xmp += "   <" + std::string(prop) + "><rdf:Seq><rdf:li>" + xmlEscape(*v) +
               "</rdf:li></rdf:Seq></" + prop + ">\n";
    };
    auto simple = [&](const char* prop, const std::string* v) {
        if (!v) return;
        xmp += "   <" + std::string(prop) + ">" + xmlEscape(*v) + "</" + prop + ">\n";
    };
    alt("dc:title", tagVal(tags, "Title"));
    seq("dc:creator", tagVal(tags, "Author") ? tagVal(tags, "Author") : tagVal(tags, "Artist"));
    alt("dc:description",
        tagVal(tags, "Description") ? tagVal(tags, "Description")
                                     : tagVal(tags, "ImageDescription"));
    alt("dc:rights", tagVal(tags, "Copyright"));
    if (const std::string* kw = tagVal(tags, "Keywords")) {
        xmp += "   <dc:subject><rdf:Bag>";
        size_t p = 0;
        while (p <= kw->size()) {
            size_t sep = kw->find_first_of(";,", p);
            std::string one = trimStr(kw->substr(
                p, sep == std::string::npos ? std::string::npos : sep - p));
            if (!one.empty()) xmp += "<rdf:li>" + xmlEscape(one) + "</rdf:li>";
            if (sep == std::string::npos) break;
            p = sep + 1;
        }
        xmp += "</rdf:Bag></dc:subject>\n";
        simple("pdf:Keywords", kw);
    }
    simple("photoshop:Credit", tagVal(tags, "Credit"));
    simple("photoshop:Headline", tagVal(tags, "Headline"));
    simple("xmp:CreatorTool",
           tagVal(tags, "CreatorTool") ? tagVal(tags, "CreatorTool") : tagVal(tags, "Software"));
    std::string create = tagVal(tags, "CreateDate") ? exifDateToIso(*tagVal(tags, "CreateDate")) : "";
    std::string modify = tagVal(tags, "ModifyDate") ? exifDateToIso(*tagVal(tags, "ModifyDate"))
                         : tagVal(tags, "DateTime") ? exifDateToIso(*tagVal(tags, "DateTime")) : "";
    if (!create.empty()) simple("xmp:CreateDate", &create);
    if (!modify.empty()) simple("xmp:ModifyDate", &modify);
    simple("tiff:Make", tagVal(tags, "Make"));
    simple("tiff:Model", tagVal(tags, "Model"));
    simple("tiff:Orientation", tagVal(tags, "Orientation"));
    std::string dto = tagVal(tags, "DateTimeOriginal")
                          ? exifDateToIso(*tagVal(tags, "DateTimeOriginal")) : "";
    if (!dto.empty()) simple("exif:DateTimeOriginal", &dto);
    xmp += "  </rdf:Description>\n </rdf:RDF>\n</x:xmpmeta>\n";
    xmp += "<?xpacket end=\"w\"?>";
    return xmp;
}

namespace {

// ---------------------------------------------------------------- extract
bool extractJpeg(const uint8_t* d, size_t n, StarMetadataBlobs& out) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
    std::map<int, std::vector<uint8_t>> iccParts;
    int iccTotal = 0;
    size_t i = 2;
    while (i + 4 <= n) {
        if (d[i] != 0xFF) break;
        uint8_t marker = d[i + 1];
        if (marker == 0xD9 || marker == 0xDA) break;  // EOI / SOS
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) { i += 2; continue; }
        size_t len = ((size_t)d[i + 2] << 8) | d[i + 3];
        if (len < 2 || i + 2 + len > n) break;
        const uint8_t* payload = d + i + 4;
        size_t plen = len - 2;
        if (marker == 0xE1 && plen >= 6 && std::memcmp(payload, "Exif\0\0", 6) == 0) {
            out.exif.assign(payload + 6, payload + plen);
        } else if (marker == 0xE1 && plen >= 29 &&
                   std::memcmp(payload, "http://ns.adobe.com/xap/1.0/\0", 29) == 0) {
            out.xmp.assign(payload + 29, payload + plen);
        } else if (marker == 0xE2 && plen >= 14 &&
                   std::memcmp(payload, "ICC_PROFILE\0", 12) == 0) {
            int seq = payload[12];
            iccTotal = payload[13];
            iccParts[seq].assign(payload + 14, payload + plen);
        } else if (marker == 0xFE) {  // COM
            out.tags["Comment"] = trimStr(std::string((const char*)payload, plen));
        }
        i += 2 + len;
    }
    if (!iccParts.empty()) {
        for (int seq = 1; seq <= std::max(iccTotal, (int)iccParts.size()); ++seq) {
            auto it = iccParts.find(seq);
            if (it != iccParts.end())
                out.icc.insert(out.icc.end(), it->second.begin(), it->second.end());
        }
    }
    return true;
}
bool extractPng(const uint8_t* d, size_t n, StarMetadataBlobs& out) {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (n < 8 || std::memcmp(d, sig, 8) != 0) return false;
    size_t i = 8;
    while (i + 12 <= n) {
        uint32_t len = rd32be(d + i);
        std::string type((const char*)d + i + 4, 4);
        if (i + 12 + len > n) break;
        const uint8_t* data = d + i + 8;
        if (type == "eXIf") {
            out.exif.assign(data, data + len);
        } else if (type == "iCCP") {
            const uint8_t* nul = (const uint8_t*)std::memchr(data, 0, len);
            if (nul && nul + 2 <= data + len) {
                std::vector<uint8_t> inflated;
                if (inflateZlib(nul + 2, (size_t)(data + len - (nul + 2)), inflated))
                    out.icc = inflated;
            }
        } else if (type == "tEXt" || type == "zTXt" || type == "iTXt") {
            const uint8_t* nul = (const uint8_t*)std::memchr(data, 0, len);
            if (nul) {
                std::string keyword((const char*)data, (size_t)(nul - data));
                std::string value;
                if (type == "tEXt") {
                    value.assign((const char*)nul + 1, (size_t)(data + len - nul - 1));
                } else if (type == "zTXt" && nul + 2 <= data + len) {
                    std::vector<uint8_t> inflated;
                    if (inflateZlib(nul + 2, (size_t)(data + len - (nul + 2)), inflated))
                        value.assign(inflated.begin(), inflated.end());
                } else if (type == "iTXt" && nul + 3 <= data + len) {
                    const uint8_t* p = nul + 1;
                    int compFlag = p[0];
                    p += 2;  // compression flag + method
                    const uint8_t* langEnd = (const uint8_t*)std::memchr(p, 0, (size_t)(data + len - p));
                    if (langEnd) {
                        const uint8_t* transEnd =
                            (const uint8_t*)std::memchr(langEnd + 1, 0,
                                                        (size_t)(data + len - langEnd - 1));
                        if (transEnd) {
                            const uint8_t* text = transEnd + 1;
                            if (compFlag) {
                                std::vector<uint8_t> inflated;
                                if (inflateZlib(text, (size_t)(data + len - text), inflated))
                                    value.assign(inflated.begin(), inflated.end());
                            } else {
                                value.assign((const char*)text, (size_t)(data + len - text));
                            }
                        }
                    }
                }
                if (keyword == "XML:com.adobe.xmp") {
                    out.xmp.assign(value.begin(), value.end());
                } else if (!value.empty()) {
                    std::string key = keyword;
                    if (keyword == "Creation Time") key = "CreateDate";
                    out.tags[key] = trimStr(value);
                }
            }
        } else if (type == "tIME" && len >= 7) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d",
                          (data[0] << 8) | data[1], data[2], data[3], data[4], data[5],
                          data[6]);
            if (!out.tags.count("ModifyDate")) out.tags["ModifyDate"] = buf;
        }
        if (type == "IEND") break;
        i += 12 + len;
    }
    return true;
}
bool extractWebp(const uint8_t* d, size_t n, StarMetadataBlobs& out) {
    if (n < 12 || std::memcmp(d, "RIFF", 4) != 0 || std::memcmp(d + 8, "WEBP", 4) != 0)
        return false;
    size_t i = 12;
    while (i + 8 <= n) {
        std::string type((const char*)d + i, 4);
        uint32_t len = rd32le(d + i + 4);
        if (i + 8 + len > n) break;
        const uint8_t* data = d + i + 8;
        if (type == "EXIF") out.exif.assign(data, data + len);
        else if (type == "XMP ") out.xmp.assign(data, data + len);
        else if (type == "ICCP") out.icc.assign(data, data + len);
        i += 8 + len + (len & 1);
    }
    return true;
}
bool extractGif(const uint8_t* d, size_t n, StarMetadataBlobs& out) {
    if (n < 13 || (std::memcmp(d, "GIF87a", 6) != 0 && std::memcmp(d, "GIF89a", 6) != 0))
        return false;
    size_t i = 13;
    if (d[10] & 0x80) i += 3u << ((d[10] & 7) + 1);
    auto readSubBlocks = [&](size_t& pos, std::string& data) {
        data.clear();
        while (pos < n) {
            uint8_t len = d[pos++];
            if (len == 0) break;
            if (pos + len > n) { pos = n; break; }
            data.append((const char*)d + pos, len);
            pos += len;
        }
    };
    while (i < n) {
        uint8_t introducer = d[i++];
        if (introducer == 0x3B) break;
        if (introducer == 0x21 && i < n) {  // extension
            uint8_t label = d[i++];
            if (label == 0xFE) {  // comment
                std::string data;
                readSubBlocks(i, data);
                if (!data.empty()) out.tags["Comment"] = trimStr(data);
            } else if (label == 0xFF && i < n) {  // application
                uint8_t blockLen = d[i++];
                std::string appId;
                if (i + blockLen <= n) appId.assign((const char*)d + i, blockLen);
                i += blockLen;
                std::string data;
                readSubBlocks(i, data);
                if (appId == "XMP DataXMP") {
                    // Strip the 258-byte magic trailer garbage that the
                    // sub-block reader picked up.
                    size_t endTag = data.find("</x:xmpmeta>");
                    if (endTag != std::string::npos) {
                        size_t gt = data.find('>', endTag);
                        if (gt != std::string::npos) data.resize(gt + 1);
                    } else {
                        size_t trailer = data.find("\xFF\xFE\xFD");
                        if (trailer != std::string::npos) data.resize(trailer);
                    }
                    out.xmp.assign(data.begin(), data.end());
                }
            } else {
                std::string data;
                readSubBlocks(i, data);
            }
        } else if (introducer == 0x2C && i + 9 <= n) {  // image descriptor
            uint8_t packed = d[i + 8];
            i += 9;
            if (packed & 0x80) i += 3u << ((packed & 7) + 1);
            if (i < n) ++i;  // LZW minimum code size
            std::string data;
            readSubBlocks(i, data);
        } else break;
    }
    return true;
}
bool extractTiff(const uint8_t* d, size_t n, StarMetadataBlobs& out) {
    TiffReader tr(d, n);
    if (!tr.ok) return false;
    std::vector<uint8_t> xmp, icc;
    if (!parseTiffTags(d, n, out.tags, &out.thumbnailJpeg, &xmp, &icc)) return false;
    out.xmp = xmp;
    out.icc = icc;
    // The file itself is the TIFF; expose a standalone EXIF blob built from
    // the parsed tags so callers can transplant metadata to other formats.
    if (!out.tags.empty()) out.exif = StarBuildExifBlob(out.tags);
    return true;
}
}  // namespace

bool StarExtractMetadata(const uint8_t* d, size_t n, StarMetadataBlobs& out) {
    out = StarMetadataBlobs();
    if (!d || n < 4) return false;
    bool recognized = extractJpeg(d, n, out) || extractPng(d, n, out) ||
                      extractWebp(d, n, out) || extractGif(d, n, out) ||
                      extractTiff(d, n, out);
    if (!recognized) return false;
    if (!out.xmp.empty())
        tagsFromXmp(std::string(out.xmp.begin(), out.xmp.end()), out.tags);
    if (!out.exif.empty()) {
        // EXIF tags win over XMP for the same keys.
        std::map<std::string, std::string> exifTags;
        if (parseTiffTags(out.exif.data(), out.exif.size(), exifTags,
                          out.thumbnailJpeg.empty() ? &out.thumbnailJpeg : nullptr)) {
            for (const auto& kv : exifTags) out.tags[kv.first] = kv.second;
        }
    }
    return true;
}

namespace {

// ---------------------------------------------------------------- embed
struct PreparedBlobs {
    std::vector<uint8_t> exif, xmp, icc;
    bool any() const { return !exif.empty() || !xmp.empty() || !icc.empty(); }
};
PreparedBlobs prepare(const StarMetadataBlobs& blobs) {
    PreparedBlobs p;
    p.exif = blobs.exif;
    if (p.exif.empty() && !blobs.tags.empty()) p.exif = StarBuildExifBlob(blobs.tags);
    p.xmp = blobs.xmp;
    if (p.xmp.empty() && !blobs.tags.empty()) {
        std::string packet = StarBuildXmpPacket(blobs.tags);
        p.xmp.assign(packet.begin(), packet.end());
    }
    p.icc = blobs.icc;
    return p;
}
std::string latin1Sanitize(const std::string& utf8) {
    std::string out;
    for (size_t i = 0; i < utf8.size();) {
        unsigned char c = (unsigned char)utf8[i];
        if (c < 0x80) { out += (char)c; ++i; continue; }
        int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
        uint32_t cp = c & (0x7F >> len);
        bool ok = len > 1 && i + (size_t)len <= utf8.size();
        if (ok) {
            for (int k = 1; k < len; ++k) {
                unsigned char cc = (unsigned char)utf8[i + k];
                if ((cc & 0xC0) != 0x80) { ok = false; break; }
                cp = (cp << 6) | (cc & 0x3F);
            }
        }
        out += (ok && cp <= 0xFF) ? (char)cp : '?';
        i += ok ? (size_t)len : 1;
    }
    return out;
}

bool embedJpeg(std::vector<uint8_t>& encoded, const PreparedBlobs& p,
               const StarMetadataBlobs& blobs, std::string& err) {
    const uint8_t* d = encoded.data();
    size_t n = encoded.size();
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) { err = "JPEG: missing SOI marker"; return false; }
    if (p.exif.size() + 8 > 65535) { err = "JPEG: EXIF blob too large for one APP1 segment"; return false; }
    if (p.xmp.size() + 31 > 65535) {
        err = "JPEG: XMP packet too large for one APP1 segment (extended XMP not supported)";
        return false;
    }
    struct Segment { uint8_t marker; std::vector<uint8_t> raw; };
    std::vector<Segment> segments;
    size_t i = 2, tailStart = n;
    while (i + 4 <= n) {
        if (d[i] != 0xFF) { tailStart = i; break; }
        uint8_t marker = d[i + 1];
        if (marker == 0xDA || marker == 0xD9) { tailStart = i; break; }
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
            segments.push_back({marker, {d[i], d[i + 1]}});
            i += 2;
            continue;
        }
        size_t len = ((size_t)d[i + 2] << 8) | d[i + 3];
        if (len < 2 || i + 2 + len > n) { err = "JPEG: corrupt segment length"; return false; }
        segments.push_back({marker, std::vector<uint8_t>(d + i, d + i + 2 + len)});
        i += 2 + len;
    }
    auto isReplaced = [](const Segment& seg) {
        if (seg.raw.size() < 4) return false;
        const uint8_t* payload = seg.raw.data() + 4;
        size_t plen = seg.raw.size() - 4;
        if (seg.marker == 0xE1 && plen >= 6 && std::memcmp(payload, "Exif\0\0", 6) == 0) return true;
        if (seg.marker == 0xE1 && plen >= 29 &&
            std::memcmp(payload, "http://ns.adobe.com/xap/1.0/\0", 29) == 0) return true;
        if (seg.marker == 0xE2 && plen >= 12 &&
            std::memcmp(payload, "ICC_PROFILE\0", 12) == 0) return true;
        return false;
    };
    auto makeSegment = [](uint8_t marker, const uint8_t* payload, size_t plen) {
        std::vector<uint8_t> seg = {0xFF, marker,
                                    (uint8_t)((plen + 2) >> 8), (uint8_t)(plen + 2)};
        seg.insert(seg.end(), payload, payload + plen);
        return seg;
    };
    std::vector<uint8_t> out = {0xFF, 0xD8};
    size_t segIdx = 0;
    if (!segments.empty() && segments[0].marker == 0xE0) {
        out.insert(out.end(), segments[0].raw.begin(), segments[0].raw.end());
        segIdx = 1;
    }
    if (!p.exif.empty()) {
        std::vector<uint8_t> payload = {'E', 'x', 'i', 'f', 0, 0};
        payload.insert(payload.end(), p.exif.begin(), p.exif.end());
        std::vector<uint8_t> seg = makeSegment(0xE1, payload.data(), payload.size());
        out.insert(out.end(), seg.begin(), seg.end());
    }
    if (!p.xmp.empty()) {
        const char* ns = "http://ns.adobe.com/xap/1.0/";
        std::vector<uint8_t> payload(ns, ns + std::strlen(ns) + 1);
        payload.insert(payload.end(), p.xmp.begin(), p.xmp.end());
        std::vector<uint8_t> seg = makeSegment(0xE1, payload.data(), payload.size());
        out.insert(out.end(), seg.begin(), seg.end());
    }
    if (!p.icc.empty()) {
        size_t chunkMax = 65533 - 14;
        int total = (int)((p.icc.size() + chunkMax - 1) / chunkMax);
        if (total > 255) { err = "JPEG: ICC profile too large"; return false; }
        for (int seq = 1; seq <= total; ++seq) {
            size_t off = (size_t)(seq - 1) * chunkMax;
            size_t len = std::min(chunkMax, p.icc.size() - off);
            std::vector<uint8_t> payload = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F',
                                            'I', 'L', 'E', 0, (uint8_t)seq, (uint8_t)total};
            payload.insert(payload.end(), p.icc.begin() + off, p.icc.begin() + off + len);
            std::vector<uint8_t> seg = makeSegment(0xE2, payload.data(), payload.size());
            out.insert(out.end(), seg.begin(), seg.end());
        }
    }
    if (const std::string* comment = tagVal(blobs.tags, "Comment")) {
        std::string c = latin1Sanitize(*comment);
        if (c.size() <= 65533) {
            segments.erase(std::remove_if(segments.begin() + segIdx, segments.end(),
                                          [](const Segment& s) { return s.marker == 0xFE; }),
                           segments.end());
            std::vector<uint8_t> seg =
                makeSegment(0xFE, (const uint8_t*)c.data(), c.size());
            out.insert(out.end(), seg.begin(), seg.end());
        }
    }
    for (; segIdx < segments.size(); ++segIdx) {
        if (isReplaced(segments[segIdx])) continue;
        out.insert(out.end(), segments[segIdx].raw.begin(), segments[segIdx].raw.end());
    }
    out.insert(out.end(), d + tailStart, d + n);
    encoded = out;
    return true;
}

bool embedPng(std::vector<uint8_t>& encoded, const PreparedBlobs& p,
              const StarMetadataBlobs& blobs, std::string& err) {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    const uint8_t* d = encoded.data();
    size_t n = encoded.size();
    if (n < 8 || std::memcmp(d, sig, 8) != 0) { err = "PNG: bad signature"; return false; }
    struct Chunk { std::string type; std::vector<uint8_t> data; };
    std::vector<Chunk> chunks;
    size_t i = 8;
    while (i + 12 <= n) {
        uint32_t len = rd32be(d + i);
        std::string type((const char*)d + i + 4, 4);
        if (i + 12 + len > n) { err = "PNG: corrupt chunk length"; return false; }
        chunks.push_back({type, std::vector<uint8_t>(d + i + 8, d + i + 8 + len)});
        i += 12 + len;
        if (type == "IEND") break;
    }
    if (chunks.empty() || chunks[0].type != "IHDR") { err = "PNG: missing IHDR"; return false; }
    std::map<std::string, std::string> textChunks;
    auto addText = [&](const char* keyword, const std::string* v) {
        if (v) textChunks[keyword] = latin1Sanitize(*v);
    };
    addText("Title", tagVal(blobs.tags, "Title"));
    addText("Author", tagVal(blobs.tags, "Author") ? tagVal(blobs.tags, "Author")
                                                   : tagVal(blobs.tags, "Artist"));
    addText("Description", tagVal(blobs.tags, "Description")
                               ? tagVal(blobs.tags, "Description")
                               : tagVal(blobs.tags, "ImageDescription"));
    addText("Copyright", tagVal(blobs.tags, "Copyright"));
    addText("Software", tagVal(blobs.tags, "Software"));
    addText("Comment", tagVal(blobs.tags, "Comment"));
    addText("Keywords", tagVal(blobs.tags, "Keywords"));
    addText("Creation Time", tagVal(blobs.tags, "CreateDate"));
    auto chunkKeyword = [](const Chunk& c) {
        const uint8_t* nul =
            (const uint8_t*)std::memchr(c.data.data(), 0, c.data.size());
        return nul ? std::string((const char*)c.data.data(), (size_t)(nul - c.data.data()))
                   : std::string();
    };
    std::vector<Chunk> kept;
    for (const Chunk& c : chunks) {
        if (c.type == "eXIf" && !p.exif.empty()) continue;
        if (c.type == "iCCP" && !p.icc.empty()) continue;
        if (c.type == "tEXt" || c.type == "zTXt" || c.type == "iTXt") {
            std::string kw = chunkKeyword(c);
            if (kw == "XML:com.adobe.xmp" && !p.xmp.empty()) continue;
            if (textChunks.count(kw)) continue;
        }
        kept.push_back(c);
    }
    std::vector<Chunk> insert;
    if (!p.icc.empty()) {
        Chunk c; c.type = "iCCP";
        const char* name = "ICC Profile";
        c.data.assign(name, name + std::strlen(name) + 1);
        c.data.push_back(0);  // compression method
        std::vector<uint8_t> compressed = deflateZlib(p.icc.data(), p.icc.size());
        c.data.insert(c.data.end(), compressed.begin(), compressed.end());
        insert.push_back(c);
    }
    if (!p.exif.empty()) insert.push_back({"eXIf", p.exif});
    if (!p.xmp.empty()) {
        Chunk c; c.type = "iTXt";
        const char* kw = "XML:com.adobe.xmp";
        c.data.assign(kw, kw + std::strlen(kw) + 1);
        c.data.push_back(0);  // not compressed
        c.data.push_back(0);  // compression method
        c.data.push_back(0);  // language tag (empty)
        c.data.push_back(0);  // translated keyword (empty)
        c.data.insert(c.data.end(), p.xmp.begin(), p.xmp.end());
        insert.push_back(c);
    }
    for (const auto& kv : textChunks) {
        Chunk c; c.type = "tEXt";
        c.data.assign(kv.first.begin(), kv.first.end());
        c.data.push_back(0);
        c.data.insert(c.data.end(), kv.second.begin(), kv.second.end());
        insert.push_back(c);
    }
    std::vector<uint8_t> out(sig, sig + 8);
    auto writeChunk = [&](const Chunk& c) {
        wr32be(out, (uint32_t)c.data.size());
        size_t crcStart = out.size();
        out.insert(out.end(), c.type.begin(), c.type.end());
        out.insert(out.end(), c.data.begin(), c.data.end());
        wr32be(out, crc32Of(out.data() + crcStart, 4 + c.data.size()));
    };
    bool inserted = false;
    for (const Chunk& c : kept) {
        if (!inserted && c.type == "IDAT") {
            for (const Chunk& ic : insert) writeChunk(ic);
            inserted = true;
        }
        writeChunk(c);
    }
    if (!inserted) { err = "PNG: no IDAT chunk"; return false; }
    encoded = out;
    return true;
}

bool embedWebp(std::vector<uint8_t>& encoded, const PreparedBlobs& p,
               const StarMetadataBlobs& blobs, std::string& err) {
    (void)blobs;
    const uint8_t* d = encoded.data();
    size_t n = encoded.size();
    if (n < 12 || std::memcmp(d, "RIFF", 4) != 0 || std::memcmp(d + 8, "WEBP", 4) != 0) {
        err = "WebP: bad RIFF header";
        return false;
    }
    struct Chunk { std::string type; std::vector<uint8_t> data; };
    std::vector<Chunk> chunks;
    size_t i = 12;
    while (i + 8 <= n) {
        std::string type((const char*)d + i, 4);
        uint32_t len = rd32le(d + i + 4);
        if (i + 8 + len > n) { err = "WebP: corrupt chunk length"; return false; }
        chunks.push_back({type, std::vector<uint8_t>(d + i + 8, d + i + 8 + len)});
        i += 8 + len + (len & 1);
    }
    bool hasVp8x = !chunks.empty() && chunks[0].type == "VP8X";
    bool hasAlpha = false, hasAnim = false;
    int canvasW = 0, canvasH = 0;
    for (const Chunk& c : chunks) {
        if (c.type == "ALPH") hasAlpha = true;
        if (c.type == "ANIM" || c.type == "ANMF") hasAnim = true;
        if (c.type == "VP8X" && c.data.size() >= 10) {
            canvasW = 1 + (c.data[4] | (c.data[5] << 8) | (c.data[6] << 16));
            canvasH = 1 + (c.data[7] | (c.data[8] << 8) | (c.data[9] << 16));
        } else if (c.type == "VP8 " && c.data.size() >= 10 &&
                   c.data[3] == 0x9D && c.data[4] == 0x01 && c.data[5] == 0x2A) {
            canvasW = rd16le(c.data.data() + 6) & 0x3FFF;
            canvasH = rd16le(c.data.data() + 8) & 0x3FFF;
        } else if (c.type == "VP8L" && c.data.size() >= 5 && c.data[0] == 0x2F) {
            uint32_t bits = rd32le(c.data.data() + 1);
            canvasW = 1 + (bits & 0x3FFF);
            canvasH = 1 + ((bits >> 14) & 0x3FFF);
        }
    }
    std::vector<Chunk> kept;
    for (const Chunk& c : chunks) {
        if (c.type == "EXIF" || c.type == "XMP " || c.type == "ICCP") continue;
        kept.push_back(c);
    }
    if (!hasVp8x) {
        if (canvasW <= 0 || canvasH <= 0) {
            err = "WebP: cannot determine canvas size for VP8X header";
            return false;
        }
        Chunk vp8x;
        vp8x.type = "VP8X";
        vp8x.data.assign(10, 0);
        kept.insert(kept.begin(), vp8x);
        hasVp8x = true;
    }
    uint8_t flags = kept[0].data.empty() ? 0 : kept[0].data[0];
    flags &= (uint8_t)~(0x20 | 0x08 | 0x04);  // ICC / EXIF / XMP bits rewritten
    if (!p.icc.empty()) flags |= 0x20;
    if (!p.exif.empty()) flags |= 0x08;
    if (!p.xmp.empty()) flags |= 0x04;
    if (hasAlpha) flags |= 0x10;
    if (hasAnim) flags |= 0x02;
    kept[0].data.assign(10, 0);
    kept[0].data[0] = flags;
    if (canvasW > 0 && canvasH > 0) {
        int w = canvasW - 1, h = canvasH - 1;
        kept[0].data[4] = (uint8_t)w;
        kept[0].data[5] = (uint8_t)(w >> 8);
        kept[0].data[6] = (uint8_t)(w >> 16);
        kept[0].data[7] = (uint8_t)h;
        kept[0].data[8] = (uint8_t)(h >> 8);
        kept[0].data[9] = (uint8_t)(h >> 16);
    }
    std::vector<Chunk> ordered;
    ordered.push_back(kept[0]);  // VP8X
    if (!p.icc.empty()) ordered.push_back({"ICCP", p.icc});
    for (size_t k = 1; k < kept.size(); ++k) ordered.push_back(kept[k]);
    if (!p.exif.empty()) ordered.push_back({"EXIF", p.exif});
    if (!p.xmp.empty()) ordered.push_back({"XMP ", p.xmp});
    std::vector<uint8_t> out = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P'};
    for (const Chunk& c : ordered) {
        out.insert(out.end(), c.type.begin(), c.type.end());
        wr32le(out, (uint32_t)c.data.size());
        out.insert(out.end(), c.data.begin(), c.data.end());
        if (c.data.size() & 1) out.push_back(0);
    }
    uint32_t riffSize = (uint32_t)(out.size() - 8);
    out[4] = (uint8_t)riffSize;
    out[5] = (uint8_t)(riffSize >> 8);
    out[6] = (uint8_t)(riffSize >> 16);
    out[7] = (uint8_t)(riffSize >> 24);
    encoded = out;
    return true;
}

bool embedGif(std::vector<uint8_t>& encoded, const PreparedBlobs& p,
              const StarMetadataBlobs& blobs, std::string& err) {
    const uint8_t* d = encoded.data();
    size_t n = encoded.size();
    if (n < 13 || (std::memcmp(d, "GIF87a", 6) != 0 && std::memcmp(d, "GIF89a", 6) != 0)) {
        err = "GIF: bad header";
        return false;
    }
    const std::string* comment = tagVal(blobs.tags, "Comment");
    if (p.xmp.empty() && !comment) {
        err = "GIF: no standard EXIF/ICC container; only XMP and comment can be embedded";
        return false;
    }
    size_t headerEnd = 13;
    if (d[10] & 0x80) headerEnd += 3u << ((d[10] & 7) + 1);
    if (headerEnd > n) { err = "GIF: truncated header"; return false; }
    std::vector<uint8_t> body;
    size_t i = headerEnd;
    auto copySubBlocks = [&](size_t& pos, bool keep) {
        while (pos < n) {
            uint8_t len = d[pos];
            if (keep) body.push_back(len);
            ++pos;
            if (len == 0) break;
            if (pos + len > n) { pos = n; break; }
            if (keep) body.insert(body.end(), d + pos, d + pos + len);
            pos += len;
        }
    };
    while (i < n) {
        uint8_t introducer = d[i];
        if (introducer == 0x3B) { body.push_back(introducer); ++i; break; }
        if (introducer == 0x21 && i + 1 < n) {
            uint8_t label = d[i + 1];
            bool isXmp = false;
            if (label == 0xFF && i + 2 < n) {
                uint8_t blockLen = d[i + 2];
                if (i + 3 + blockLen <= n &&
                    std::memcmp(d + i + 3, "XMP DataXMP", std::min<size_t>(blockLen, 11)) == 0)
                    isXmp = true;
            }
            bool drop = (isXmp && !p.xmp.empty()) || (label == 0xFE && comment);
            if (!drop) {
                body.push_back(d[i]);
                body.push_back(d[i + 1]);
            }
            i += 2;
            if (label == 0xFF && i < n) {
                uint8_t blockLen = d[i];
                if (!drop) {
                    body.push_back(blockLen);
                    if (i + 1 + blockLen <= n)
                        body.insert(body.end(), d + i + 1, d + i + 1 + blockLen);
                }
                i += 1 + blockLen;
            }
            copySubBlocks(i, !drop);
        } else if (introducer == 0x2C && i + 10 <= n) {
            body.insert(body.end(), d + i, d + i + 10);
            uint8_t packed = d[i + 9];
            i += 10;
            if (packed & 0x80) {
                size_t gct = 3u << ((packed & 7) + 1);
                if (i + gct <= n) body.insert(body.end(), d + i, d + i + gct);
                i += gct;
            }
            if (i < n) body.push_back(d[i++]);  // LZW min code size
            copySubBlocks(i, true);
        } else {
            body.insert(body.end(), d + i, d + n);
            i = n;
            break;
        }
    }
    std::vector<uint8_t> out(d, d + headerEnd);
    auto writeSubBlocks = [&](const uint8_t* data, size_t len) {
        size_t pos = 0;
        while (pos < len) {
            size_t chunk = std::min<size_t>(255, len - pos);
            out.push_back((uint8_t)chunk);
            out.insert(out.end(), data + pos, data + pos + chunk);
            pos += chunk;
        }
    };
    if (!p.xmp.empty()) {
        out.push_back(0x21);
        out.push_back(0xFF);
        out.push_back(11);
        const char* appId = "XMP DataXMP";
        out.insert(out.end(), appId, appId + 11);
        writeSubBlocks(p.xmp.data(), p.xmp.size());
        // 258-byte magic trailer: 01 FF FE FD ... 01 00 00, which parses as
        // sub-blocks and terminates cleanly for non-XMP GIF readers.
        out.push_back(0x01);
        for (int v = 0xFF; v >= 0x00; --v) out.push_back((uint8_t)v);
        out.push_back(0x00);
    }
    if (comment) {
        out.push_back(0x21);
        out.push_back(0xFE);
        std::string c = latin1Sanitize(*comment);
        writeSubBlocks((const uint8_t*)c.data(), c.size());
        out.push_back(0);
    }
    out.insert(out.end(), body.begin(), body.end());
    encoded = out;
    if (!p.exif.empty() || !p.icc.empty())
        err = "GIF: XMP/comment embedded; EXIF/ICC skipped (no standard GIF container)";
    return true;
}

bool embedTiff(std::vector<uint8_t>& encoded, const PreparedBlobs& p,
               const StarMetadataBlobs& blobs, std::string& err) {
    TiffReader tr(encoded.data(), encoded.size());
    if (!tr.ok) {
        err = "TIFF: not a classic TIFF file (BigTIFF not supported)";
        return false;
    }
    bool le = tr.le;
    std::vector<TiffEntry> oldIfd0;
    uint32_t oldNext = tr.readIfd(tr.ifd0Offset(), oldIfd0);
    if (oldIfd0.empty() && tr.ifd0Offset() != 0) {
        err = "TIFF: could not read IFD0";
        return false;
    }
    std::map<uint16_t, TiffWriteEntry> replacements;
    auto setAscii = [&](uint16_t tag, const std::string* v) {
        if (v) replacements[tag] = asciiEntry(tag, *v);
    };
    setAscii(270, tagVal(blobs.tags, "ImageDescription")
                      ? tagVal(blobs.tags, "ImageDescription")
                      : tagVal(blobs.tags, "Description"));
    setAscii(271, tagVal(blobs.tags, "Make"));
    setAscii(272, tagVal(blobs.tags, "Model"));
    if (const std::string* v = tagVal(blobs.tags, "Orientation")) {
        int o = std::atoi(v->c_str());
        if (o >= 1 && o <= 8) replacements[274] = shortEntry(274, (uint16_t)o, le);
    }
    setAscii(305, tagVal(blobs.tags, "Software"));
    std::string dateTime;
    if (const std::string* v = tagVal(blobs.tags, "DateTime")) dateTime = isoDateToExif(*v);
    else if (const std::string* v = tagVal(blobs.tags, "ModifyDate")) dateTime = isoDateToExif(*v);
    if (!dateTime.empty()) replacements[306] = asciiEntry(306, dateTime);
    setAscii(315, tagVal(blobs.tags, "Artist") ? tagVal(blobs.tags, "Artist")
                                               : tagVal(blobs.tags, "Author"));
    setAscii(33432, tagVal(blobs.tags, "Copyright"));
    if (!p.xmp.empty()) {
        TiffWriteEntry e;
        e.tag = 700; e.type = 1; e.count = (uint32_t)p.xmp.size(); e.raw = p.xmp;
        replacements[700] = e;
    }
    if (!p.icc.empty()) {
        TiffWriteEntry e;
        e.tag = 34675; e.type = 7; e.count = (uint32_t)p.icc.size(); e.raw = p.icc;
        replacements[34675] = e;
    }
    std::vector<TiffWriteEntry> exifEntries;
    bool haveExif = false;
    if (!blobs.exif.empty()) {
        TiffReader etr(blobs.exif.data(), blobs.exif.size());
        if (etr.ok) {
            std::vector<TiffEntry> eIfd0;
            etr.readIfd(etr.ifd0Offset(), eIfd0);
            std::vector<TiffEntry> source;
            if (const TiffEntry* ptr = etr.find(eIfd0, 34665))
                etr.readIfd(etr.entryU32(*ptr), source);
            else
                source = eIfd0;
            for (const TiffEntry& e : source) {
                if (e.tag == 34665 || e.tag == 34853 || e.tag == 40965) continue;
                TiffWriteEntry we;
                we.tag = e.tag; we.type = e.type; we.count = e.count; we.raw = e.raw;
                if (etr.le != le) {
                    int ts = tiffTypeSize(e.type);
                    if (ts == 2 || ts == 4 || ts == 8) {
                        for (size_t off = 0; off + (size_t)ts <= we.raw.size(); off += ts)
                            std::reverse(we.raw.begin() + off, we.raw.begin() + off + ts);
                    }
                }
                exifEntries.push_back(we);
            }
            haveExif = !exifEntries.empty();
        }
    }
    if (!haveExif) {
        if (const std::string* v = tagVal(blobs.tags, "DateTimeOriginal"))
            exifEntries.push_back(asciiEntry(36867, isoDateToExif(*v)));
        if (const std::string* v = tagVal(blobs.tags, "CreateDate"))
            exifEntries.push_back(asciiEntry(36868, isoDateToExif(*v)));
        haveExif = !exifEntries.empty();
    }
    if (replacements.empty() && !haveExif) return true;
    std::sort(exifEntries.begin(), exifEntries.end(),
              [](const TiffWriteEntry& a, const TiffWriteEntry& b) { return a.tag < b.tag; });
    std::vector<TiffWriteEntry> ifd0;
    for (const TiffEntry& e : oldIfd0) {
        if (replacements.count(e.tag)) continue;
        if (e.tag == 34665 && haveExif) continue;
        TiffWriteEntry we;
        we.tag = e.tag; we.type = e.type; we.count = e.count; we.raw = e.raw;
        ifd0.push_back(we);
    }
    for (const auto& kv : replacements) ifd0.push_back(kv.second);
    if (haveExif) ifd0.push_back(longEntry(34665, 0, le));
    std::sort(ifd0.begin(), ifd0.end(),
              [](const TiffWriteEntry& a, const TiffWriteEntry& b) { return a.tag < b.tag; });
    // Append-only: [ExifIFD][new IFD0] at EOF, patch header IFD0 pointer.
    // Original image data and the IFD1 chain stay untouched. If the current
    // IFD0 (+ExifIFD) already occupies the file tail (e.g. from a previous
    // embed by us), reclaim that region first so re-embedding doesn't grow
    // the file every time.
    std::vector<uint8_t> out = encoded;
    {
        uint32_t ifd0Off = tr.ifd0Offset();
        uint32_t regionStart = ifd0Off;
        uint32_t regionEnd = ifd0Off + 2 + (uint32_t)oldIfd0.size() * 12 + 4;
        bool blocked = false;
        for (const TiffEntry& e : oldIfd0) {
            if (e.valueOffset)
                regionEnd = std::max(regionEnd, e.valueOffset + (uint32_t)e.raw.size());
        }
        if (const TiffEntry* ptr = tr.find(oldIfd0, 34665)) {
            uint32_t exifOff = tr.entryU32(*ptr);
            std::vector<TiffEntry> oldExif;
            tr.readIfd(exifOff, oldExif);
            regionStart = std::min(regionStart, exifOff);
            regionEnd = std::max(regionEnd,
                                 exifOff + 2 + (uint32_t)oldExif.size() * 12 + 4);
            for (const TiffEntry& e : oldExif)
                if (e.valueOffset)
                    regionEnd = std::max(regionEnd, e.valueOffset + (uint32_t)e.raw.size());
        }
        if (const TiffEntry* gps = tr.find(oldIfd0, 34853)) {
            uint32_t gpsOff = tr.entryU32(*gps);
            if (gpsOff >= regionStart && gpsOff < regionEnd) blocked = true;
        }
        if (oldNext >= regionStart && oldNext < regionEnd) blocked = true;
        if (!blocked && regionStart > 8 && regionEnd >= out.size() - 1 &&
            regionEnd <= out.size()) {
            out.resize(regionStart);
        }
    }
    if (out.size() % 2) out.push_back(0);
    uint32_t appendOffset = (uint32_t)out.size();
    uint32_t exifOffset = appendOffset;
    std::vector<uint8_t> exifBytes;
    size_t exifSize = 0;
    if (haveExif) {
        exifSize = writeIfd(exifBytes, exifOffset, exifEntries, 0, le);
        if (exifSize % 2) { exifBytes.push_back(0); ++exifSize; }
    }
    uint32_t ifd0Offset = appendOffset + (uint32_t)exifSize;
    if (haveExif) {
        for (TiffWriteEntry& e : ifd0)
            if (e.tag == 34665) e = longEntry(34665, exifOffset, le);
    }
    std::vector<uint8_t> ifd0Bytes;
    writeIfd(ifd0Bytes, ifd0Offset, ifd0, oldNext, le);
    out.insert(out.end(), exifBytes.begin(), exifBytes.end());
    out.insert(out.end(), ifd0Bytes.begin(), ifd0Bytes.end());
    if (le) {
        out[4] = (uint8_t)ifd0Offset;
        out[5] = (uint8_t)(ifd0Offset >> 8);
        out[6] = (uint8_t)(ifd0Offset >> 16);
        out[7] = (uint8_t)(ifd0Offset >> 24);
    } else {
        out[4] = (uint8_t)(ifd0Offset >> 24);
        out[5] = (uint8_t)(ifd0Offset >> 16);
        out[6] = (uint8_t)(ifd0Offset >> 8);
        out[7] = (uint8_t)ifd0Offset;
    }
    encoded = out;
    return true;
}
}  // namespace

bool StarEmbedMetadata(const std::string& format, std::vector<uint8_t>& encoded,
                       const StarMetadataBlobs& blobs, std::string& err) {
    err.clear();
    std::string fmt = lowerStr(trimStr(format));
    PreparedBlobs p = prepare(blobs);
    bool hasComment = tagVal(blobs.tags, "Comment") != nullptr;
    if (!p.any() && !hasComment) return true;  // nothing to embed
    std::vector<uint8_t> original = encoded;
    bool ok = false;
    if (fmt == "jpeg" || fmt == "jpg") ok = embedJpeg(encoded, p, blobs, err);
    else if (fmt == "png") ok = embedPng(encoded, p, blobs, err);
    else if (fmt == "webp") ok = embedWebp(encoded, p, blobs, err);
    else if (fmt == "gif") ok = embedGif(encoded, p, blobs, err);
    else if (fmt == "tiff" || fmt == "tif") ok = embedTiff(encoded, p, blobs, err);
    else {
        err = "unsupported format for metadata embedding: " + format;
        return false;
    }
    if (!ok) encoded = original;  // never leave a half-written file
    if (ok && !blobs.thumbnailJpeg.empty() && fmt != "tiff" && fmt != "tif") {
        if (!err.empty()) err += "; ";
        err += "note: embedded thumbnail not written (EXIF blob preserved as provided)";
    }
    return ok;
}
