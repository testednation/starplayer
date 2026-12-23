// Jbig2Decode.cpp -- see Jbig2Decode.h for scope. Pure C++17, no FFmpeg.
#include "Jbig2Decode.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <utility>

namespace {

// ---------------------------------------------------------------- limits
constexpr int64_t kMaxPixels = 64LL * 1024 * 1024; // per bitmap
constexpr int kMaxDim = 1 << 20;
constexpr size_t kMaxSymbols = 1 << 20;
constexpr size_t kMaxSegments = 1 << 20;

// ---------------------------------------------------------------- bitmap
struct Bitmap {
    int w = 0, h = 0;
    std::vector<uint8_t> px; // 1 = black
    Bitmap() = default;
    Bitmap(int w_, int h_, uint8_t fill = 0) { resize(w_, h_, fill); }
    bool resize(int w_, int h_, uint8_t fill = 0) {
        if (w_ < 0 || h_ < 0 || w_ > kMaxDim || h_ > kMaxDim) return false;
        if ((int64_t)w_ * h_ > kMaxPixels) return false;
        w = w_; h = h_;
        px.assign((size_t)w * h, fill);
        return true;
    }
    int get(int x, int y) const {
        if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h) return 0;
        return px[(size_t)y * w + x];
    }
    void set(int x, int y, int v) {
        if ((unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h)
            px[(size_t)y * w + x] = (uint8_t)(v & 1);
    }
    Bitmap sub(int x0, int y0, int sw, int sh) const {
        Bitmap out;
        if (!out.resize(sw, sh)) return out;
        for (int y = 0; y < sh; ++y)
            for (int x = 0; x < sw; ++x) out.set(x, y, get(x0 + x, y0 + y));
        return out;
    }
};

// Combination operators (T.88 Table 12-ish): 0 OR, 1 AND, 2 XOR, 3 XNOR,
// 4 REPLACE.
void compose(Bitmap& dst, const Bitmap& src, int x0, int y0, int op) {
    for (int y = 0; y < src.h; ++y) {
        int dy = y0 + y;
        if ((unsigned)dy >= (unsigned)dst.h) continue;
        for (int x = 0; x < src.w; ++x) {
            int dx = x0 + x;
            if ((unsigned)dx >= (unsigned)dst.w) continue;
            int s = src.px[(size_t)y * src.w + x];
            uint8_t& d = dst.px[(size_t)dy * dst.w + dx];
            switch (op) {
                case 0: d = (uint8_t)(d | s); break;
                case 1: d = (uint8_t)(d & s); break;
                case 2: d = (uint8_t)(d ^ s); break;
                case 3: d = (uint8_t)(!(d ^ s)); break;
                default: d = (uint8_t)s; break;
            }
        }
    }
}

// ---------------------------------------------------------------- MQ coder
// T.88 Annex E. Context = state index (0..46) + MPS bit, packed state|mps<<7.
struct QeEntry { uint16_t qe; uint8_t nmps, nlps, sw; };
// Table E.1
constexpr QeEntry kQe[47] = {
    {0x5601,1,1,1},{0x3401,2,6,0},{0x1801,3,9,0},{0x0AC1,4,12,0},
    {0x0521,5,29,0},{0x0221,38,33,0},{0x5601,7,6,1},{0x5401,8,14,0},
    {0x4801,9,14,0},{0x3801,10,14,0},{0x3001,11,17,0},{0x2401,12,18,0},
    {0x1C01,13,20,0},{0x1601,29,21,0},{0x5601,15,14,1},{0x5401,16,14,0},
    {0x5101,17,15,0},{0x4801,18,16,0},{0x3801,19,17,0},{0x3401,20,18,0},
    {0x3001,21,19,0},{0x2801,22,19,0},{0x2401,23,20,0},{0x2201,24,21,0},
    {0x1C01,25,22,0},{0x1801,26,23,0},{0x1601,27,24,0},{0x1401,28,25,0},
    {0x1201,29,26,0},{0x1101,30,27,0},{0x0AC1,31,28,0},{0x09C1,32,29,0},
    {0x08A1,33,30,0},{0x0521,34,31,0},{0x0441,35,32,0},{0x02A1,36,33,0},
    {0x0221,37,34,0},{0x0141,38,35,0},{0x0111,39,36,0},{0x0085,40,37,0},
    {0x0049,41,38,0},{0x0025,42,39,0},{0x0015,43,40,0},{0x0009,44,41,0},
    {0x0005,45,42,0},{0x0001,45,43,0},{0x5601,46,46,0},
};

struct MqDecoder {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;      // index of current byte BP
    uint32_t a = 0x8000;
    uint32_t c = 0;
    int ct = 0;
    explicit MqDecoder(const uint8_t* d = nullptr, size_t n = 0) { init(d, n); }
    uint8_t byteAt(size_t i) const { return i < size ? data[i] : 0xFF; }
    void init(const uint8_t* d, size_t n) {
        data = d; size = n; pos = 0;
        c = (uint32_t)byteAt(0) << 16;
        byteIn();
        c <<= 7;
        ct -= 7;
        a = 0x8000;
    }
    void byteIn() {
        uint8_t b = byteAt(pos);
        if (b == 0xFF) {
            uint8_t b1 = byteAt(pos + 1);
            if (b1 > 0x8F) { c += 0xFF00; ct = 8; return; }
            ++pos;
            c += (uint32_t)byteAt(pos) << 9;
            ct = 7;
        } else {
            ++pos;
            c += (uint32_t)byteAt(pos) << 8;
            ct = 8;
        }
    }
    void renorm() {
        while (!(a & 0x8000)) {
            if (ct == 0) byteIn();
            a <<= 1; c <<= 1; --ct;
        }
    }
    int decode(uint8_t& ctx) {
        int state = ctx & 0x7F;
        int mps = (ctx >> 7) & 1;
        const QeEntry& e = kQe[state];
        uint32_t qe = e.qe;
        a -= qe;
        int bit;
        if ((c >> 16) < qe) {
            if (a < qe) { bit = mps; state = e.nmps; }
            else { bit = 1 - mps; if (e.sw) mps ^= 1; state = e.nlps; }
            a = qe;
            renorm();
        } else {
            c -= qe << 16;
            if (a & 0x8000) return mps; // no state change
            if (a < qe) { bit = 1 - mps; if (e.sw) mps ^= 1; state = e.nlps; }
            else { bit = mps; state = e.nmps; }
            renorm();
        }
        ctx = (uint8_t)(state | (mps << 7));
        return bit;
    }
};

// Arithmetic integer decoder contexts (Annex A): 512 per procedure.
struct IntCtx {
    uint8_t cx[512] = {};
    void reset() { std::memset(cx, 0, sizeof(cx)); }
};

// Returns value; sets oob for the out-of-band code (sign=1, magnitude=0).
int64_t decodeInt(MqDecoder& mq, IntCtx& ic, bool& oob) {
    oob = false;
    int prev = 1;
    auto bit = [&]() {
        int b = mq.decode(ic.cx[prev]);
        if (prev < 256) prev = (prev << 1) | b;
        else prev = (((prev << 1) | b) & 511) | 256;
        return b;
    };
    int sign = bit();
    int64_t mag;
    if (bit() == 0) {
        mag = (bit() << 1) | bit();
    } else if (bit() == 0) {
        mag = 4; for (int i = 0; i < 4; ++i) mag += bit() << (3 - i);
    } else if (bit() == 0) {
        mag = 20; for (int i = 0; i < 6; ++i) mag += bit() << (5 - i);
    } else if (bit() == 0) {
        mag = 84; for (int i = 0; i < 8; ++i) mag += bit() << (7 - i);
    } else if (bit() == 0) {
        mag = 340; for (int i = 0; i < 12; ++i) mag += bit() << (11 - i);
    } else {
        mag = 4436;
        uint32_t v = 0;
        for (int i = 0; i < 32; ++i) v = (v << 1) | (uint32_t)bit();
        mag += v;
    }
    if (sign) {
        if (mag == 0) { oob = true; return 0; }
        return -mag;
    }
    return mag;
}

int decodeId(MqDecoder& mq, std::vector<uint8_t>& cx, int codeLen) {
    int prev = 1;
    for (int i = 0; i < codeLen; ++i) {
        int b = mq.decode(cx[(size_t)prev]);
        prev = (prev << 1) | b;
    }
    return prev - (1 << codeLen);
}

int codeLength(size_t n) {
    int bits = 0;
    while ((size_t(1) << bits) < n) ++bits;
    return bits;
}

// Context sets shared by text regions and symbol dictionaries.
struct TextCtx {
    IntCtx iadt, iafs, iads, iait, iari, iardw, iardh, iardx, iardy;
    IntCtx iaai, iadh, iadw, iaex;
    std::vector<uint8_t> iaid;
    std::vector<uint8_t> gr; // refinement contexts, sized on demand
    void initId(int bits) { iaid.assign(size_t(1) << std::max(0, bits), 0); }
    void ensureGr(int templ) {
        size_t need = templ == 0 ? 8192 : 1024;
        if (gr.size() < need) gr.resize(need, 0);
    }
};

size_t genericCtxCount(int templ) {
    return templ == 0 ? 65536 : templ == 1 ? 8192 : 1024;
}

// ---------------------------------------------------------- generic region
// Context pixel offsets, LSB first, AT pixels substituted at the marked
// slots (validated against Poppler for templates 0-3).
struct AtPix { int x, y; };

int genericContext(const Bitmap& bmp, int x, int y, int templ,
                   const AtPix* at, bool ext = false) {
    auto p = [&](int dx, int dy) { return bmp.get(x + dx, y + dy); };
    if (ext) {
        // EXTTEMPLATE (T.88 Amd.2, template 0): four fixed pixels in
        // bits 0-3, A1..A12 in bits 4-15.
        int cx = p(-1, 0) | (p(1, -1) << 1) | (p(0, -1) << 2) |
                 (p(-1, -1) << 3);
        for (int i = 0; i < 12; ++i)
            if (p(at[i].x, at[i].y)) cx |= 1 << (4 + i);
        return cx;
    }
    int cx = 0, i = 0;
    auto add = [&](int v) { if (v) cx |= 1 << i; ++i; };
    switch (templ) {
        case 0:
            add(p(-1,0)); add(p(-2,0)); add(p(-3,0)); add(p(-4,0));
            add(p(at[0].x, at[0].y));
            add(p(2,-1)); add(p(1,-1)); add(p(0,-1)); add(p(-1,-1)); add(p(-2,-1));
            add(p(at[1].x, at[1].y));
            add(p(at[2].x, at[2].y));
            add(p(1,-2)); add(p(0,-2)); add(p(-1,-2));
            add(p(at[3].x, at[3].y));
            break;
        case 1:
            add(p(-1,0)); add(p(-2,0)); add(p(-3,0));
            add(p(at[0].x, at[0].y));
            add(p(2,-1)); add(p(1,-1)); add(p(0,-1)); add(p(-1,-1)); add(p(-2,-1));
            add(p(2,-2)); add(p(1,-2)); add(p(0,-2)); add(p(-1,-2));
            break;
        case 2:
            add(p(-1,0)); add(p(-2,0));
            add(p(at[0].x, at[0].y));
            add(p(1,-1)); add(p(0,-1)); add(p(-1,-1)); add(p(-2,-1));
            add(p(1,-2)); add(p(0,-2)); add(p(-1,-2));
            break;
        default: // 3
            add(p(-1,0)); add(p(-2,0)); add(p(-3,0)); add(p(-4,0));
            add(p(at[0].x, at[0].y));
            add(p(1,-1)); add(p(0,-1)); add(p(-1,-1)); add(p(-2,-1)); add(p(-3,-1));
            break;
    }
    return cx;
}

int sltpContext(int templ) {
    switch (templ) {
        case 0: return 0x9B25;
        case 1: return 0x0795;
        case 2: return 0x00E5;
        default: return 0x0195;
    }
}

void nominalAt(int templ, AtPix at[4]) {
    at[0] = {templ >= 2 ? 2 : 3, -1};
    at[1] = {-3, -1};
    at[2] = {2, -2};
    at[3] = {-2, -2};
}

// Decode a generic bitmap. ctxs must have genericCtxCount(templ) entries
// and persists across calls when the caller shares it. skip (optional)
// marks pixels forced to 0 without consuming a decision (halftone).
bool decodeGeneric(MqDecoder& mq, Bitmap& out, int templ, const AtPix* at,
                   bool tpgdon, std::vector<uint8_t>& ctxs,
                   const Bitmap* skip = nullptr, bool ext = false) {
    int ltp = 0;
    for (int y = 0; y < out.h; ++y) {
        if (tpgdon) {
            int sltpCtx = ext ? 0xC395 : sltpContext(templ);
            int sltp = mq.decode(ctxs[(size_t)sltpCtx]) ^ ltp;
            ltp = sltp;
            if (sltp) {
                for (int x = 0; x < out.w; ++x)
                    out.set(x, y, y > 0 ? out.get(x, y - 1) : 0);
                continue;
            }
        }
        for (int x = 0; x < out.w; ++x) {
            if (skip && skip->get(x, y)) { out.set(x, y, 0); continue; }
            int cx = genericContext(out, x, y, templ, at, ext);
            out.set(x, y, mq.decode(ctxs[(size_t)cx]));
        }
    }
    return true;
}

// ------------------------------------------------------- refinement region
// Context layouts as in jbig2dec (validated against Poppler, both
// templates, random bitmaps). Reference sampled at (x-dx, y-dy).
bool decodeRefinement(MqDecoder& mq, Bitmap& out, const Bitmap& ref,
                      int dx, int dy, int templ, const AtPix at[2],
                      bool tpgron, std::vector<uint8_t>& ctxs) {
    int ltp = 0;
    for (int y = 0; y < out.h; ++y) {
        if (tpgron) {
            int sltpCtx = templ == 0 ? 0x0100 : 0x0080;
            int sltp = mq.decode(ctxs[(size_t)sltpCtx]) ^ ltp;
            ltp = sltp;
            if (sltp) {
                for (int x = 0; x < out.w; ++x)
                    out.set(x, y, ref.get(x - dx, y - dy));
                continue;
            }
        }
        for (int x = 0; x < out.w; ++x) {
            auto cur = [&](int ox, int oy) { return out.get(x + ox, y + oy); };
            auto rf = [&](int ox, int oy) { return ref.get(x - dx + ox, y - dy + oy); };
            int cx = 0, i = 0;
            auto add = [&](int v) { if (v) cx |= 1 << i; ++i; };
            if (templ == 0) {
                add(cur(-1,0)); add(cur(1,-1)); add(cur(0,-1));
                add(cur(at[0].x, at[0].y));
                add(rf(1,1)); add(rf(0,1)); add(rf(-1,1));
                add(rf(1,0)); add(rf(0,0)); add(rf(-1,0));
                add(rf(1,-1)); add(rf(0,-1));
                add(rf(at[1].x, at[1].y));
            } else {
                add(cur(-1,0)); add(cur(1,-1)); add(cur(0,-1)); add(cur(-1,-1));
                add(rf(1,1)); add(rf(0,1)); add(rf(1,0)); add(rf(0,0));
                add(rf(-1,0)); add(rf(0,-1));
            }
            out.set(x, y, mq.decode(ctxs[(size_t)cx]));
        }
    }
    return true;
}

// ------------------------------------------------------- Huffman (Annex B)
struct BitReader {
    const uint8_t* d = nullptr;
    size_t n = 0;
    size_t bitpos = 0;
    bool ok = true;
    BitReader() = default;
    BitReader(const uint8_t* d_, size_t n_) : d(d_), n(n_) {}
    int bit() {
        if (bitpos >= n * 8) { ok = false; return 0; }
        int v = (d[bitpos >> 3] >> (7 - (bitpos & 7))) & 1;
        ++bitpos;
        return v;
    }
    uint32_t bits(int count) {
        uint32_t v = 0;
        for (int i = 0; i < count; ++i) v = (v << 1) | (uint32_t)bit();
        return v;
    }
    void align() { bitpos = (bitpos + 7) & ~(size_t)7; }
    size_t bytePos() const { return bitpos >> 3; }
};

// One Huffman table line. kind: 0 normal, 1 lower-range escape
// (value = low - offset), 2 upper-range escape (value = low + offset),
// 3 out-of-band.
struct HuffLine {
    int pref = 0;
    int range = 0;
    int64_t low = 0;
    int kind = 0;
};

struct HuffTable {
    struct Entry {
        uint32_t code = 0;
        int pref = 0, range = 0, kind = 0;
        int64_t low = 0;
    };
    std::vector<Entry> entries;
    std::map<uint64_t, size_t> lookup; // (pref<<32)|code -> entry
    int maxPref = 0;
    bool empty() const { return entries.empty(); }

    // Canonical prefix assignment (B.3): codes by increasing prefix
    // length, lines in table order within a length. Lines with
    // pref == 0 are unused.
    bool build(const std::vector<HuffLine>& lines) {
        entries.clear();
        lookup.clear();
        maxPref = 0;
        uint64_t count[33] = {};
        for (const auto& l : lines) {
            if (l.pref < 0 || l.pref > 32 || l.range < 0 || l.range > 32)
                return false;
            if (l.pref) {
                count[l.pref]++;
                maxPref = std::max(maxPref, l.pref);
            }
        }
        uint64_t first[33] = {}, next[33] = {};
        uint64_t code = 0;
        for (int len = 1; len <= 32; ++len) {
            first[len] = code;
            next[len] = code;
            if (code + count[len] > (1ULL << len)) return false;
            code = (code + count[len]) << 1;
        }
        for (int len = 1; len <= maxPref; ++len) {
            for (const auto& l : lines) {
                if (l.pref != len) continue;
                Entry e;
                e.code = (uint32_t)next[len]++;
                e.pref = l.pref;
                e.range = l.range;
                e.low = l.low;
                e.kind = l.kind;
                lookup[((uint64_t)(uint32_t)len << 32) | e.code] =
                    entries.size();
                entries.push_back(e);
            }
        }
        return true;
    }

    bool decode(BitReader& br, int64_t& value, bool& oob) const {
        oob = false;
        value = 0;
        uint32_t code = 0;
        for (int len = 1; len <= maxPref; ++len) {
            code = (code << 1) | (uint32_t)br.bit();
            if (!br.ok) return false;
            auto it = lookup.find(((uint64_t)(uint32_t)len << 32) | code);
            if (it == lookup.end()) continue;
            const Entry& e = entries[it->second];
            if (e.kind == 3) { oob = true; return true; }
            uint32_t offset = e.range ? br.bits(e.range) : 0;
            if (!br.ok) return false;
            value = (e.kind == 1) ? e.low - (int64_t)offset
                                  : e.low + (int64_t)offset;
            return true;
        }
        return false;
    }
};

// Standard tables B.1..B.15 (index 1..15).
const HuffTable* standardTable(int index) {
    struct Def { int pref, range; int32_t low; int kind; };
    static const std::vector<std::vector<Def>> kDefs = {
        {}, // unused
        // B.1
        {{1,4,0,0},{2,8,16,0},{3,16,272,0},{3,32,65808,2}},
        // B.2
        {{1,0,0,0},{2,0,1,0},{3,0,2,0},{4,3,3,0},{5,6,11,0},
         {6,32,75,2},{6,0,0,3}},
        // B.3
        {{8,8,-256,0},{1,0,0,0},{2,0,1,0},{3,0,2,0},{4,3,3,0},
         {5,6,11,0},{8,32,-257,1},{7,32,75,2},{6,0,0,3}},
        // B.4
        {{1,0,1,0},{2,0,2,0},{3,0,3,0},{4,3,4,0},{5,6,12,0},
         {5,32,76,2}},
        // B.5
        {{7,8,-255,0},{1,0,1,0},{2,0,2,0},{3,0,3,0},{4,3,4,0},
         {5,6,12,0},{7,32,-256,1},{6,32,76,2}},
        // B.6
        {{5,10,-2048,0},{4,9,-1024,0},{4,8,-512,0},{4,7,-256,0},
         {5,6,-128,0},{5,5,-64,0},{4,5,-32,0},{2,7,0,0},{3,7,128,0},
         {3,8,256,0},{4,9,512,0},{4,10,1024,0},{6,32,-2049,1},
         {6,32,2048,2}},
        // B.7
        {{4,9,-1024,0},{3,8,-512,0},{4,7,-256,0},{5,6,-128,0},
         {5,5,-64,0},{4,5,-32,0},{4,5,0,0},{5,5,32,0},{5,6,64,0},
         {4,7,128,0},{3,8,256,0},{3,9,512,0},{3,10,1024,0},
         {5,32,-1025,1},{5,32,2048,2}},
        // B.8
        {{8,3,-15,0},{9,1,-7,0},{8,1,-5,0},{9,0,-3,0},{7,0,-2,0},
         {4,0,-1,0},{2,1,0,0},{5,0,2,0},{6,0,3,0},{3,4,4,0},
         {6,1,20,0},{4,4,22,0},{4,5,38,0},{5,6,70,0},{5,7,134,0},
         {6,7,262,0},{7,8,390,0},{6,10,646,0},{9,32,-16,1},
         {9,32,1670,2},{2,0,0,3}},
        // B.9
        {{8,4,-31,0},{9,2,-15,0},{8,2,-11,0},{9,1,-7,0},{7,1,-5,0},
         {4,1,-3,0},{3,1,-1,0},{3,1,1,0},{5,1,3,0},{6,1,5,0},
         {3,5,7,0},{6,2,39,0},{4,5,43,0},{4,6,75,0},{5,7,139,0},
         {5,8,267,0},{6,8,523,0},{7,9,779,0},{6,11,1291,0},
         {9,32,-32,1},{9,32,3339,2},{2,0,0,3}},
        // B.10
        {{7,4,-21,0},{8,0,-5,0},{7,0,-4,0},{5,0,-3,0},{2,2,-2,0},
         {5,0,2,0},{6,0,3,0},{7,0,4,0},{8,0,5,0},{2,6,6,0},
         {5,5,70,0},{6,5,102,0},{6,6,134,0},{6,7,198,0},{6,8,326,0},
         {6,9,582,0},{6,10,1094,0},{7,11,2118,0},{8,32,-22,1},
         {8,32,4166,2},{2,0,0,3}},
        // B.11
        {{1,0,1,0},{2,1,2,0},{4,0,4,0},{4,1,5,0},{5,1,7,0},
         {5,2,9,0},{6,2,13,0},{7,2,17,0},{7,3,21,0},{7,4,29,0},
         {7,5,45,0},{7,6,77,0},{7,32,141,2}},
        // B.12
        {{1,0,1,0},{2,0,2,0},{3,1,3,0},{5,0,5,0},{5,1,6,0},
         {6,1,8,0},{7,0,10,0},{7,1,11,0},{7,2,13,0},{7,3,17,0},
         {7,4,25,0},{8,5,41,0},{8,32,73,2}},
        // B.13
        {{1,0,1,0},{3,0,2,0},{4,0,3,0},{5,0,4,0},{4,1,5,0},
         {3,3,7,0},{6,1,15,0},{6,2,17,0},{6,3,21,0},{6,4,29,0},
         {6,5,45,0},{7,6,77,0},{7,32,141,2}},
        // B.14
        {{3,0,-2,0},{3,0,-1,0},{1,0,0,0},{3,0,1,0},{3,0,2,0}},
        // B.15
        {{7,4,-24,0},{6,2,-8,0},{5,1,-4,0},{4,0,-2,0},{3,0,-1,0},
         {1,0,0,0},{3,0,1,0},{4,0,2,0},{5,1,3,0},{6,2,5,0},
         {7,4,9,0},{7,32,-25,1},{7,32,25,2}},
    };
    struct Tables {
        HuffTable t[16];
        explicit Tables(const std::vector<std::vector<Def>>& defs) {
            for (int i = 1; i <= 15; ++i) {
                std::vector<HuffLine> lines;
                for (const auto& d : defs[(size_t)i])
                    lines.push_back({d.pref, d.range, d.low, d.kind});
                t[i].build(lines);
            }
        }
    };
    static const Tables kTables(kDefs);
    if (index < 1 || index > 15) return nullptr;
    return &kTables.t[index];
}

// Custom Huffman table segment data (type 53, Annex B.2).
bool parseCustomTable(const uint8_t* data, size_t len, HuffTable& out) {
    if (len < 9) return false;
    uint8_t flags = data[0];
    bool htoob = flags & 1;
    int htps = ((flags >> 1) & 7) + 1;
    int htrs = ((flags >> 4) & 7) + 1;
    auto be32 = [&](size_t at) {
        return (int32_t)(((uint32_t)data[at] << 24) |
                         ((uint32_t)data[at + 1] << 16) |
                         ((uint32_t)data[at + 2] << 8) | data[at + 3]);
    };
    int64_t low = be32(1), high = be32(5);
    if (low > high) return false;
    BitReader br(data + 9, len - 9);
    std::vector<HuffLine> lines;
    int64_t cur = low;
    while (cur < high) {
        if (lines.size() > (1u << 20)) return false;
        int pref = (int)br.bits(htps);
        int range = (int)br.bits(htrs);
        if (!br.ok || pref > 32 || range > 32) return false;
        lines.push_back({pref, range, cur, 0});
        cur += 1LL << range;
        if (cur > high && range < 32) {
            // Lines must tile [low, high); tolerate a final overshoot
            // only from a 32-bit range line.
            if (cur - (1LL << range) >= high) return false;
        }
    }
    int prefLow = (int)br.bits(htps);
    int prefHigh = (int)br.bits(htps);
    if (!br.ok || prefLow > 32 || prefHigh > 32) return false;
    lines.push_back({prefLow, 32, low - 1, 1});
    lines.push_back({prefHigh, 32, high, 2});
    if (htoob) {
        int prefOob = (int)br.bits(htps);
        if (!br.ok || prefOob > 32) return false;
        lines.push_back({prefOob, 0, 0, 3});
    }
    return out.build(lines);
}

// Text region symbol ID Huffman table (7.4.3.1.7): 35 run-code lengths,
// then run-coded code lengths for each symbol. Leaves br just past the
// table (caller byte-aligns).
bool readSymbolCodes(BitReader& br, size_t numSymbols, HuffTable& out) {
    std::vector<HuffLine> runLines;
    for (int i = 0; i < 35; ++i) {
        int len = (int)br.bits(4);
        if (!br.ok) return false;
        runLines.push_back({len, 0, i, 0});
    }
    HuffTable runTable;
    if (!runTable.build(runLines)) return false;
    std::vector<int> lengths;
    lengths.reserve(numSymbols);
    while (lengths.size() < numSymbols) {
        int64_t v;
        bool oob;
        if (runTable.empty() || !runTable.decode(br, v, oob) || oob)
            return false;
        if (v <= 31) {
            lengths.push_back((int)v);
        } else if (v == 32) {
            if (lengths.empty()) return false;
            int prev = lengths.back();
            int rep = 3 + (int)br.bits(2);
            if (!br.ok) return false;
            for (int i = 0; i < rep && lengths.size() < numSymbols; ++i)
                lengths.push_back(prev);
        } else if (v == 33) {
            int rep = 3 + (int)br.bits(3);
            if (!br.ok) return false;
            for (int i = 0; i < rep && lengths.size() < numSymbols; ++i)
                lengths.push_back(0);
        } else if (v == 34) {
            int rep = 11 + (int)br.bits(7);
            if (!br.ok) return false;
            for (int i = 0; i < rep && lengths.size() < numSymbols; ++i)
                lengths.push_back(0);
        } else {
            return false;
        }
    }
    std::vector<HuffLine> lines;
    for (size_t i = 0; i < lengths.size(); ++i)
        lines.push_back({lengths[i], 0, (int64_t)i, 0});
    return out.build(lines);
}

// ------------------------------------------------------------- MMR (T.6)
// T.4 terminating / make-up run-length codes, runs 0..63 and
// 64,128,...,1728; shared make-up codes 1792..2560.
const char* const kWhiteTerm[64] = {
    "00110101","000111","0111","1000","1011","1100","1110","1111",
    "10011","10100","00111","01000","001000","000011","110100","110101",
    "101010","101011","0100111","0001100","0001000","0010111","0000011",
    "0000100","0101000","0101011","0010011","0100100","0011000",
    "00000010","00000011","00011010","00011011","00010010","00010011",
    "00010100","00010101","00010110","00010111","00101000","00101001",
    "00101010","00101011","00101100","00101101","00000100","00000101",
    "00001010","00001011","01010010","01010011","01010100","01010101",
    "00100100","00100101","01011000","01011001","01011010","01011011",
    "01001010","01001011","00110010","00110011","00110100"};
const char* const kBlackTerm[64] = {
    "0000110111","010","11","10","011","0011","0010","00011",
    "000101","000100","0000100","0000101","0000111","00000100",
    "00000111","000011000","0000010111","0000011000","0000001000",
    "00001100111","00001101000","00001101100","00000110111",
    "00000101000","00000010111","00000011000","000011001010",
    "000011001011","000011001100","000011001101","000001101000",
    "000001101001","000001101010","000001101011","000011010010",
    "000011010011","000011010100","000011010101","000011010110",
    "000011010111","000001101100","000001101101","000011011010",
    "000011011011","000001010100","000001010101","000001010110",
    "000001010111","000001100100","000001100101","000001010010",
    "000001010011","000000100100","000000110111","000000111000",
    "000000100111","000000101000","000001011000","000001011001",
    "000000101011","000000101100","000001011010","000001100110",
    "000001100111"};
const char* const kWhiteMakeup[27] = {
    "11011","10010","010111","0110111","00110110","00110111","01100100",
    "01100101","01101000","01100111","011001100","011001101","011010010",
    "011010011","011010100","011010101","011010110","011010111",
    "011011000","011011001","011011010","011011011","010011000",
    "010011001","010011010","011000","010011011"};
const char* const kBlackMakeup[27] = {
    "0000001111","000011001000","000011001001","000001011011",
    "000000110011","000000110100","000000110101","0000001101100",
    "0000001101101","0000001001010","0000001001011","0000001001100",
    "0000001001101","0000001110010","0000001110011","0000001110100",
    "0000001110101",
    "0000001110110","0000001110111","0000001010010","0000001010011",
    "0000001010100","0000001010101","0000001011010","0000001011011",
    "0000001100100","0000001100101"};
const char* const kSharedMakeup[13] = {
    "00000001000","00000001100","00000001101","000000010010",
    "000000010011","000000010100","000000010101","000000010110",
    "000000010111","000000011100","000000011101","000000011110",
    "000000011111"};

// Decode an MMR bitmap (out pre-sized). On success *consumed (if given)
// is the byte count used, including a trailing EOFB and byte padding
// when present. Truncated data leaves the remaining rows white.
bool decodeMmr(const uint8_t* data, size_t len, Bitmap& out,
               size_t* consumed = nullptr) {
    if (out.w <= 0 || out.h <= 0) {
        if (consumed) *consumed = 0;
        return true;
    }
    struct RunEntry { int run; bool makeup; };
    struct RunTables {
        std::map<uint32_t, RunEntry> t[2];
        RunTables() {
            auto add = [&](int color, const char* code, int run,
                           bool makeup) {
                if (!code) return;
                uint32_t v = 0;
                int n = 0;
                for (const char* p = code; *p; ++p, ++n)
                    v = (v << 1) | (uint32_t)(*p == '1');
                t[color][((uint32_t)n << 16) | v] = {run, makeup};
            };
            for (int i = 0; i < 64; ++i) {
                add(0, kWhiteTerm[i], i, false);
                add(1, kBlackTerm[i], i, false);
            }
            for (int i = 0; i < 27; ++i) {
                add(0, kWhiteMakeup[i], 64 * (i + 1), true);
                add(1, kBlackMakeup[i], 64 * (i + 1), true);
            }
            for (int i = 0; i < 13; ++i) {
                add(0, kSharedMakeup[i], 1792 + 64 * i, true);
                add(1, kSharedMakeup[i], 1792 + 64 * i, true);
            }
        }
    };
    static const RunTables kRunTables;
    const auto& tables = kRunTables.t;
    BitReader br(data, len);
    auto decodeRun = [&](int color, int& run) {
        run = 0;
        for (;;) {
            uint32_t code = 0;
            bool found = false;
            for (int n = 1; n <= 13; ++n) {
                code = (code << 1) | (uint32_t)br.bit();
                if (!br.ok) return false;
                auto it = tables[color].find(((uint32_t)n << 16) | code);
                if (it != tables[color].end()) {
                    run += it->second.run;
                    if (run > out.w + 2560) return false;
                    if (!it->second.makeup) return true;
                    found = true;
                    break;
                }
            }
            if (!found) return false;
        }
    };
    const int w = out.w;
    std::vector<int> refChange;
    for (int y = 0; y < out.h; ++y) {
        refChange.clear();
        for (int x = 0; x < w; ++x) {
            int cur = y > 0 ? out.get(x, y - 1) : 0;
            int prev = x > 0 && y > 0 ? out.get(x - 1, y - 1) : 0;
            if (cur != prev) refChange.push_back(x);
        }
        refChange.push_back(w);
        auto refColorAt = [&](int x) {
            return (y > 0 && x < w) ? out.get(x, y - 1) : 0;
        };
        int a0 = -1;    // starting changing element
        int fillx = 0;  // first not-yet-filled pixel
        int color = 0;  // color of the run starting at a0
        auto fill = [&](int x1, int c) {
            for (int x = fillx; x < x1 && x < w; ++x) out.set(x, y, c);
            if (x1 > fillx) fillx = std::min(x1, w);
        };
        int guard = 0;
        while (a0 < w) {
            if (++guard > 4 * w + 64 || !br.ok) {
                // Truncated / corrupt: leave the rest white.
                if (consumed) *consumed = len;
                return true;
            }
            int b1 = w, b2 = w;
            for (size_t i = 0; i < refChange.size(); ++i) {
                if (refChange[i] > a0 &&
                    refColorAt(refChange[i]) != color) {
                    b1 = refChange[i];
                    b2 = (i + 1 < refChange.size()) ? refChange[i + 1] : w;
                    break;
                }
            }
            int zeros = 0;
            while (br.bit() == 0) {
                if (!br.ok || ++zeros > 24) {
                    if (consumed) *consumed = len;
                    return true;
                }
            }
            if (zeros == 0) { // V(0)
                fill(b1, color);
                a0 = b1;
                color ^= 1;
            } else if (zeros == 1 || zeros == 4 || zeros == 5) {
                int sign = br.bit() ? 1 : -1;
                int d = sign * (zeros == 1 ? 1 : zeros == 4 ? 2 : 3);
                int a1 = b1 + d;
                if (a1 < 0) a1 = 0;
                if (a1 < fillx) return false;
                fill(a1, color);
                a0 = a1;
                color ^= 1;
            } else if (zeros == 2) { // horizontal
                int run1, run2;
                if (!decodeRun(color, run1) ||
                    !decodeRun(color ^ 1, run2))
                    return false;
                fill(fillx + run1, color);
                fill(fillx + run2, color ^ 1);
                a0 = fillx;
            } else if (zeros == 3) { // pass
                fill(b2, color);
                a0 = b2;
            } else if (zeros == 6) { // extension
                uint32_t ext = br.bits(3);
                if (!br.ok || ext != 7) return false;
                // T.6 uncompressed mode.
                for (;;) {
                    int z = 0;
                    while (br.bit() == 0) {
                        if (!br.ok || ++z > 10) return false;
                    }
                    if (z <= 4) {
                        fill(fillx + z, 0);
                        fill(fillx + 1, 1);
                        a0 = fillx;
                        color = 1;
                    } else if (z == 5) {
                        fill(fillx + 5, 0);
                        a0 = fillx;
                        color = 0;
                    } else {
                        fill(fillx + (z - 6), 0);
                        color = br.bit();
                        if (!br.ok) return false;
                        a0 = fillx;
                        break;
                    }
                    if (a0 >= w) break;
                }
            } else {
                // EOL/EOFB where a mode was expected: truncated row.
                if (consumed) *consumed = len;
                return true;
            }
        }
    }
    // Consume a trailing EOFB (000000000001 000000000001) if present.
    {
        BitReader peek = br;
        uint32_t v = peek.bits(24);
        if (peek.ok && v == 0x001001u) br.bitpos += 24;
    }
    br.align();
    if (consumed) *consumed = std::min(br.bytePos(), len);
    return true;
}

// ------------------------------------------------------------ byte reader
struct Reader {
    const uint8_t* d = nullptr;
    size_t n = 0, pos = 0;
    size_t left() const { return pos < n ? n - pos : 0; }
    bool u8(uint8_t& v) { if (left() < 1) return false; v = d[pos++]; return true; }
    bool i8(int& v) { uint8_t b; if (!u8(b)) return false; v = (int8_t)b; return true; }
    bool u16(uint32_t& v) {
        if (left() < 2) return false;
        v = (uint32_t(d[pos]) << 8) | d[pos + 1]; pos += 2; return true;
    }
    bool u32(uint32_t& v) {
        if (left() < 4) return false;
        v = (uint32_t(d[pos]) << 24) | (uint32_t(d[pos + 1]) << 16) |
            (uint32_t(d[pos + 2]) << 8) | d[pos + 3];
        pos += 4; return true;
    }
    bool i32(int32_t& v) { uint32_t u; if (!u32(u)) return false; v = (int32_t)u; return true; }
};

struct RegionInfo {
    int w = 0, h = 0, x = 0, y = 0, op = 0;
    bool overrideOp = false;
};
bool readRegionInfo(Reader& r, RegionInfo& ri) {
    uint32_t w, h, x, y; uint8_t flags;
    if (!r.u32(w) || !r.u32(h) || !r.u32(x) || !r.u32(y) || !r.u8(flags))
        return false;
    if (w > (uint32_t)kMaxDim || h > (uint32_t)kMaxDim) return false;
    ri.w = (int)w; ri.h = (int)h; ri.x = (int)x; ri.y = (int)y;
    ri.op = flags & 7;
    ri.overrideOp = (flags >> 3) & 1;
    return true;
}

// Huffman tables for a text-region decoding (6.4). symCodes is null in
// a symbol dictionary aggregation, where IDs are raw idBits-wide values.
struct TextHuff {
    const HuffTable* fs = nullptr;
    const HuffTable* ds = nullptr;
    const HuffTable* dt = nullptr;
    const HuffTable* rdw = nullptr;
    const HuffTable* rdh = nullptr;
    const HuffTable* rdx = nullptr;
    const HuffTable* rdy = nullptr;
    const HuffTable* rsize = nullptr;
    const HuffTable* symCodes = nullptr;
    int idBits = 0;
};

// Value source for text/symbol procedures: arithmetic (mq + contexts)
// or Huffman (bit reader + tables; contexts still carry the generic
// refinement state).
struct Coder {
    MqDecoder* mq = nullptr;
    BitReader* br = nullptr;
    TextCtx* cx = nullptr;
    const TextHuff* huff = nullptr;
    bool isHuff() const { return br != nullptr; }
};

// ---------------------------------------------------------------- segments
struct Segment {
    uint32_t number = 0;
    int type = 0;
    uint32_t page = 0;
    std::vector<uint32_t> referred;
    const uint8_t* data = nullptr;
    size_t dataLen = 0;
    // Decoded payloads (one used, by type):
    std::vector<std::shared_ptr<Bitmap>> symbols;  // symbol dictionary
    std::vector<std::shared_ptr<Bitmap>> patterns; // pattern dictionary
    std::shared_ptr<Bitmap> bitmap;                // intermediate region
    std::shared_ptr<HuffTable> table;              // type 53 custom table
    // Retained arithmetic contexts (symbol dictionary, flags bit 9):
    std::vector<uint8_t> gbCtx, grCtx;
    uint32_t sdFlags = 0;
    AtPix sdAt[6] = {};
    bool hasRetained = false;
};

struct Decoder {
    std::map<uint32_t, std::shared_ptr<Segment>> segments;
    Bitmap page;
    bool havePage = false;
    int pageDefaultPixel = 0;
    int pageOp = 0;
    bool pageOverride = false;
    bool striped = false;
    std::string error;

    bool fail(const std::string& msg) {
        if (error.empty()) error = msg;
        return false;
    }

    std::vector<std::shared_ptr<Segment>> referredSegs(const Segment& seg) {
        std::vector<std::shared_ptr<Segment>> out;
        for (uint32_t n : seg.referred) {
            auto it = segments.find(n);
            if (it != segments.end()) out.push_back(it->second);
        }
        return out;
    }

    // Place a decoded region bitmap: intermediate stores it, immediate
    // composes onto the page.
    bool place(const std::shared_ptr<Segment>& seg, const RegionInfo& ri,
               Bitmap&& bmp, bool intermediate, bool lossless) {
        if (intermediate) {
            seg->bitmap = std::make_shared<Bitmap>(std::move(bmp));
            return true;
        }
        if (!havePage) {
            // Region before page info (globals-only streams): size the
            // page from the region itself.
            if (!page.resize(ri.x + ri.w, ri.y + ri.h, (uint8_t)pageDefaultPixel))
                return fail("JBIG2: page too large");
            havePage = true;
        }
        // Grow a striped/unknown-height page as regions arrive.
        int needH = ri.y + ri.h;
        if (needH > page.h && (striped || page.h == 0)) {
            Bitmap bigger;
            if (!bigger.resize(page.w, needH, (uint8_t)pageDefaultPixel))
                return fail("JBIG2: page too large");
            compose(bigger, page, 0, 0, 4);
            page = std::move(bigger);
        }
        int op = lossless ? 4 : ri.op;
        if (pageOverride && !ri.overrideOp) op = pageOp;
        compose(page, bmp, ri.x, ri.y, op);
        return true;
    }

    bool processSegment(const std::shared_ptr<Segment>& seg);
    bool decodeSymbolDict(const std::shared_ptr<Segment>& seg);
    bool decodeTextRegion(const std::shared_ptr<Segment>& seg, bool intermediate,
                          bool lossless);
    bool decodePatternDict(const std::shared_ptr<Segment>& seg);
    bool decodeHalftone(const std::shared_ptr<Segment>& seg, bool intermediate,
                        bool lossless);
    bool decodeGenericRegion(const std::shared_ptr<Segment>& seg,
                             bool intermediate, bool lossless);
    bool decodeRefinementRegion(const std::shared_ptr<Segment>& seg,
                                bool intermediate, bool lossless);
    bool decodeTextBitmap(Coder& coder, int w, int h,
                          const std::vector<std::shared_ptr<Bitmap>>& symbols,
                          int64_t instances, int strips, int corner,
                          bool transposed, int op, int defaultPixel,
                          int dsOffset, bool refine, int rTemplate,
                          const AtPix rAt[2], Bitmap& out);
    bool refineInstance(Coder& coder, const Bitmap& ref, int rTemplate,
                        const AtPix rAt[2], Bitmap& out);
    bool decodeTables(const std::shared_ptr<Segment>& seg);
    // Pick a Huffman table by selector: standards[] are B-table numbers
    // for selectors 0..n-1; selector 3 (or 1 when only one standard is
    // offered) takes the next referred custom table.
    const HuffTable* chooseTable(
        int selection, const std::vector<int>& standards,
        const std::vector<std::shared_ptr<HuffTable>>& custom,
        size_t& customIdx);
    bool coderValue(Coder& coder, const HuffTable* table, IntCtx& ctx,
                    int64_t& value, bool& oob);
    bool coderNumber(Coder& coder, const HuffTable* table, IntCtx& ctx,
                     int64_t& value);
};

// ------------------------------------------------------------- text region
const HuffTable* Decoder::chooseTable(
        int selection, const std::vector<int>& standards,
        const std::vector<std::shared_ptr<HuffTable>>& custom,
        size_t& customIdx) {
    if (selection == 3 ||
        (standards.size() == 1 && selection == 1)) {
        if (customIdx >= custom.size()) {
            fail("JBIG2: custom Huffman table not referred to");
            return nullptr;
        }
        return custom[customIdx++].get();
    }
    if (selection < 0 || (size_t)selection >= standards.size()) {
        fail("JBIG2: invalid Huffman table selection");
        return nullptr;
    }
    return standardTable(standards[(size_t)selection]);
}

bool Decoder::coderValue(Coder& coder, const HuffTable* table, IntCtx& ctx,
                         int64_t& value, bool& oob) {
    if (coder.isHuff()) {
        if (!table || !table->decode(*coder.br, value, oob))
            return fail("JBIG2: Huffman value decode failed");
        return true;
    }
    value = decodeInt(*coder.mq, ctx, oob);
    return true;
}

bool Decoder::coderNumber(Coder& coder, const HuffTable* table, IntCtx& ctx,
                          int64_t& value) {
    bool oob;
    if (!coderValue(coder, table, ctx, value, oob)) return false;
    if (oob) return fail("JBIG2: out-of-band value where a number belongs");
    return true;
}

bool Decoder::refineInstance(Coder& coder, const Bitmap& ref, int rTemplate,
                             const AtPix rAt[2], Bitmap& out) {
    TextCtx& cx = *coder.cx;
    const TextHuff* h = coder.huff;
    int64_t rdw, rdh, rdx, rdy;
    if (!coderNumber(coder, h ? h->rdw : nullptr, cx.iardw, rdw) ||
        !coderNumber(coder, h ? h->rdh : nullptr, cx.iardh, rdh) ||
        !coderNumber(coder, h ? h->rdx : nullptr, cx.iardx, rdx) ||
        !coderNumber(coder, h ? h->rdy : nullptr, cx.iardy, rdy))
        return false;
    int64_t w = (int64_t)ref.w + rdw, hh = (int64_t)ref.h + rdh;
    if (w < 0 || hh < 0 || w > kMaxDim || hh > kMaxDim)
        return fail("JBIG2: refined symbol size out of range");
    if (!out.resize((int)w, (int)hh))
        return fail("JBIG2: refined symbol too large");
    int dx = (int)((rdw >> 1) + rdx);
    int dy = (int)((rdh >> 1) + rdy);
    cx.ensureGr(rTemplate);
    if (!coder.isHuff())
        return decodeRefinement(*coder.mq, out, ref, dx, dy, rTemplate, rAt,
                                false, cx.gr);
    // Huffman: BMSIZE, byte-align, arithmetic refinement over exactly
    // BMSIZE bytes (6.4.11).
    int64_t bmSize;
    if (!coderNumber(coder, h->rsize, cx.iari, bmSize)) return false;
    coder.br->align();
    size_t start = coder.br->bytePos();
    if (bmSize < 0 || (uint64_t)bmSize > coder.br->n - start)
        return fail("JBIG2: refinement bitmap size out of range");
    MqDecoder mq(coder.br->d + start, (size_t)bmSize);
    bool ok = decodeRefinement(mq, out, ref, dx, dy, rTemplate, rAt, false,
                               cx.gr);
    coder.br->bitpos = (start + (size_t)bmSize) * 8;
    return ok;
}

// Arithmetic text-region decoding procedure (T.88 6.4). Corners:
// 0 bottom-left, 1 top-left, 2 bottom-right, 3 top-right.
bool Decoder::decodeTextBitmap(
        Coder& coder, int w, int h,
        const std::vector<std::shared_ptr<Bitmap>>& symbols, int64_t instances,
        int strips, int corner, bool transposed, int op, int defaultPixel,
        int dsOffset, bool refine, int rTemplate, const AtPix rAt[2],
        Bitmap& out) {
    if (!out.resize(w, h, (uint8_t)defaultPixel))
        return fail("JBIG2: text region too large");
    if (symbols.empty() && instances > 0)
        return fail("JBIG2: text region with no symbols");
    TextCtx& cx = *coder.cx;
    const TextHuff* huff = coder.huff;
    int idBits = codeLength(symbols.size());
    if (!coder.isHuff() && (int)cx.iaid.size() < (1 << idBits))
        cx.initId(idBits);
    int stripBits = 0;
    while ((1 << stripBits) < strips) ++stripBits;
    bool oob;
    int64_t dt;
    if (!coderNumber(coder, huff ? huff->dt : nullptr, cx.iadt, dt))
        return false;
    int64_t stripT = -dt * strips;
    int64_t firstS = 0;
    int64_t n = 0;
    while (n < instances) {
        if (!coderNumber(coder, huff ? huff->dt : nullptr, cx.iadt, dt))
            return false;
        stripT += dt * strips;
        int64_t curS = 0;
        for (bool first = true;; first = false) {
            if (first) {
                int64_t dfs;
                if (!coderNumber(coder, huff ? huff->fs : nullptr, cx.iafs,
                                 dfs))
                    return false;
                firstS += dfs;
                curS = firstS;
            } else {
                int64_t ids;
                if (!coderValue(coder, huff ? huff->ds : nullptr, cx.iads,
                                ids, oob))
                    return false;
                if (oob) break;
                curS += ids + dsOffset;
            }
            if (n >= instances)
                return fail("JBIG2: text region has more instances than declared");
            int64_t curT = 0;
            if (strips > 1) {
                if (coder.isHuff()) {
                    curT = coder.br->bits(stripBits);
                    if (!coder.br->ok)
                        return fail("JBIG2: truncated text region");
                } else {
                    curT = decodeInt(*coder.mq, cx.iait, oob);
                }
            }
            int64_t t = stripT + curT;
            int64_t id;
            if (coder.isHuff() && huff->symCodes) {
                if (huff->symCodes->empty()) {
                    id = 0;
                } else if (!huff->symCodes->decode(*coder.br, id, oob) ||
                           oob) {
                    return fail("JBIG2: symbol id decode failed");
                }
            } else if (coder.isHuff()) {
                id = coder.br->bits(huff->idBits);
                if (!coder.br->ok)
                    return fail("JBIG2: truncated text region");
            } else {
                id = idBits ? decodeId(*coder.mq, cx.iaid, idBits) : 0;
            }
            if (id < 0 || (size_t)id >= symbols.size())
                return fail("JBIG2: text region symbol id out of range");
            Bitmap ib = *symbols[(size_t)id];
            if (refine) {
                int64_t ri;
                if (coder.isHuff()) {
                    ri = coder.br->bit();
                    if (!coder.br->ok)
                        return fail("JBIG2: truncated text region");
                } else {
                    ri = decodeInt(*coder.mq, cx.iari, oob);
                }
                if (ri & 1) {
                    Bitmap refined;
                    if (!refineInstance(coder, ib, rTemplate, rAt, refined))
                        return false;
                    ib = std::move(refined);
                }
            }
            int64_t wi = ib.w, hi = ib.h;
            if (!transposed && (corner == 2 || corner == 3)) curS += wi - 1;
            else if (transposed && (corner == 0 || corner == 2)) curS += hi - 1;
            int64_t s = curS;
            int64_t x = transposed ? t : s;
            int64_t y = transposed ? s : t;
            if (corner == 2 || corner == 3) x -= wi - 1;
            if (corner == 0 || corner == 2) y -= hi - 1;
            if (x > -(1 << 30) && x < (1 << 30) && y > -(1 << 30) && y < (1 << 30))
                compose(out, ib, (int)x, (int)y, op);
            if (!transposed && (corner == 0 || corner == 1)) curS += wi - 1;
            else if (transposed && (corner == 1 || corner == 3)) curS += hi - 1;
            if (curS < -(1LL << 40) || curS > (1LL << 40) ||
                stripT < -(1LL << 40) || stripT > (1LL << 40))
                return fail("JBIG2: text instance far off region");
            ++n;
        }
    }
    return true;
}

bool Decoder::decodeTextRegion(const std::shared_ptr<Segment>& seg,
                               bool intermediate, bool lossless) {
    Reader r{seg->data, seg->dataLen};
    RegionInfo ri;
    uint32_t flags;
    if (!readRegionInfo(r, ri) || !r.u16(flags))
        return fail("JBIG2: truncated text region");
    bool huffman = flags & 1;
    bool refine = flags & 2;
    int strips = 1 << ((flags >> 2) & 3);
    int corner = (flags >> 4) & 3;
    bool transposed = flags & 64;
    int op = (flags >> 7) & 3;
    int defaultPixel = (flags >> 9) & 1;
    int dsOffset = (int)((flags >> 10) & 31);
    if (dsOffset >= 16) dsOffset -= 32;
    int rTemplate = (flags >> 15) & 1;
    uint32_t huffFlags = 0;
    if (huffman && !r.u16(huffFlags))
        return fail("JBIG2: truncated text region");
    AtPix rAt[2] = {{-1, -1}, {-1, -1}};
    if (refine && rTemplate == 0) {
        for (int i = 0; i < 2; ++i)
            if (!r.i8(rAt[i].x) || !r.i8(rAt[i].y))
                return fail("JBIG2: truncated text region");
    }
    uint32_t instances;
    if (!r.u32(instances)) return fail("JBIG2: truncated text region");
    std::vector<std::shared_ptr<Bitmap>> symbols;
    std::vector<std::shared_ptr<HuffTable>> custom;
    for (auto& ref : referredSegs(*seg)) {
        symbols.insert(symbols.end(), ref->symbols.begin(), ref->symbols.end());
        if (ref->type == 53 && ref->table) custom.push_back(ref->table);
    }
    TextCtx cx;
    Bitmap bmp;
    if (!huffman) {
        MqDecoder mq(seg->data + r.pos, seg->dataLen - r.pos);
        Coder coder{&mq, nullptr, &cx, nullptr};
        if (!decodeTextBitmap(coder, ri.w, ri.h, symbols, instances, strips,
                              corner, transposed, op, defaultPixel, dsOffset,
                              refine, rTemplate, rAt, bmp))
            return false;
        return place(seg, ri, std::move(bmp), intermediate, lossless);
    }
    TextHuff huff;
    size_t customIdx = 0;
    huff.fs = chooseTable(huffFlags & 3, {6, 7}, custom, customIdx);
    huff.ds = chooseTable((huffFlags >> 2) & 3, {8, 9, 10}, custom, customIdx);
    huff.dt = chooseTable((huffFlags >> 4) & 3, {11, 12, 13}, custom,
                          customIdx);
    if (refine) {
        huff.rdw = chooseTable((huffFlags >> 6) & 3, {14, 15}, custom,
                               customIdx);
        huff.rdh = chooseTable((huffFlags >> 8) & 3, {14, 15}, custom,
                               customIdx);
        huff.rdx = chooseTable((huffFlags >> 10) & 3, {14, 15}, custom,
                               customIdx);
        huff.rdy = chooseTable((huffFlags >> 12) & 3, {14, 15}, custom,
                               customIdx);
        huff.rsize = chooseTable((huffFlags >> 14) & 1, {1}, custom,
                                 customIdx);
    }
    if (!huff.fs || !huff.ds || !huff.dt ||
        (refine && (!huff.rdw || !huff.rdh || !huff.rdx || !huff.rdy ||
                    !huff.rsize)))
        return false;
    BitReader br(seg->data + r.pos, seg->dataLen - r.pos);
    HuffTable symCodes;
    if (!readSymbolCodes(br, symbols.size(), symCodes))
        return fail("JBIG2: bad symbol id Huffman table");
    br.align();
    huff.symCodes = &symCodes;
    Coder coder{nullptr, &br, &cx, &huff};
    if (!decodeTextBitmap(coder, ri.w, ri.h, symbols, instances, strips,
                          corner, transposed, op, defaultPixel, dsOffset,
                          refine, rTemplate, rAt, bmp))
        return false;
    return place(seg, ri, std::move(bmp), intermediate, lossless);
}

// -------------------------------------------------------- symbol dictionary
bool Decoder::decodeSymbolDict(const std::shared_ptr<Segment>& seg) {
    Reader r{seg->data, seg->dataLen};
    uint32_t flags;
    if (!r.u16(flags)) return fail("JBIG2: truncated symbol dictionary");
    bool huffman = flags & 1;
    bool refAgg = flags & 2;
    int templ = (flags >> 10) & 3;
    int rTemplate = (flags >> 12) & 1;
    AtPix at[6] = {};
    if (!huffman) {
        nominalAt(templ, at);
        int atCount = templ == 0 ? 4 : 1;
        for (int i = 0; i < atCount; ++i)
            if (!r.i8(at[i].x) || !r.i8(at[i].y))
                return fail("JBIG2: truncated symbol dictionary");
    }
    at[4] = {-1, -1}; at[5] = {-1, -1};
    if (refAgg && rTemplate == 0) {
        for (int i = 4; i < 6; ++i)
            if (!r.i8(at[i].x) || !r.i8(at[i].y))
                return fail("JBIG2: truncated symbol dictionary");
    }
    uint32_t numExported, numNew;
    if (!r.u32(numExported) || !r.u32(numNew))
        return fail("JBIG2: truncated symbol dictionary");
    std::vector<std::shared_ptr<Bitmap>> input;
    std::vector<std::shared_ptr<HuffTable>> custom;
    std::shared_ptr<Segment> lastDict;
    for (auto& ref : referredSegs(*seg)) {
        if (ref->type == 0) {
            input.insert(input.end(), ref->symbols.begin(), ref->symbols.end());
            lastDict = ref;
        } else if (ref->type == 53 && ref->table) {
            custom.push_back(ref->table);
        }
    }
    if (input.size() + numNew > kMaxSymbols ||
        numExported > input.size() + numNew)
        return fail("JBIG2: symbol dictionary too large");
    const HuffTable* dhTable = nullptr;
    const HuffTable* dwTable = nullptr;
    const HuffTable* bmSizeTable = nullptr;
    const HuffTable* aggTable = nullptr;
    TextHuff aggHuff;
    if (huffman) {
        size_t customIdx = 0;
        dhTable = chooseTable((flags >> 2) & 3, {4, 5}, custom, customIdx);
        dwTable = chooseTable((flags >> 4) & 3, {2, 3}, custom, customIdx);
        bmSizeTable = chooseTable((flags >> 6) & 1, {1}, custom, customIdx);
        if (refAgg)
            aggTable = chooseTable((flags >> 7) & 1, {1}, custom, customIdx);
        if (!dhTable || !dwTable || !bmSizeTable || (refAgg && !aggTable))
            return false;
        // Aggregation text regions use the standard tables (6.5.8.2).
        aggHuff.fs = standardTable(6);
        aggHuff.ds = standardTable(8);
        aggHuff.dt = standardTable(11);
        aggHuff.rdw = aggHuff.rdh = aggHuff.rdx = aggHuff.rdy =
            standardTable(15);
        aggHuff.rsize = standardTable(1);
        aggHuff.idBits =
            std::max(1, codeLength(input.size() + numNew));
    }
    MqDecoder mq;
    BitReader br;
    if (huffman)
        br = BitReader(seg->data + r.pos, seg->dataLen - r.pos);
    else
        mq.init(seg->data + r.pos, seg->dataLen - r.pos);
    TextCtx cx;
    int idBits = codeLength(input.size() + numNew);
    cx.initId(idBits);
    Coder coder{huffman ? nullptr : &mq, huffman ? &br : nullptr, &cx,
                huffman ? &aggHuff : nullptr};
    std::vector<uint8_t> gbCtx(genericCtxCount(templ), 0);
    if (flags & (1u << 8)) { // use retained contexts
        if (!lastDict || !lastDict->hasRetained)
            return fail("JBIG2: symbol dictionary uses contexts none kept");
        if ((lastDict->sdFlags & 0x1C03) != (flags & 0x1C03) ||
            std::memcmp(lastDict->sdAt, at, sizeof(at)) != 0)
            return fail("JBIG2: retained contexts made with other parameters");
        gbCtx = lastDict->gbCtx;
        cx.gr = lastDict->grCtx;
    }
    std::vector<std::shared_ptr<Bitmap>> newSyms;
    int64_t height = 0;
    bool oob;
    size_t classes = 0;
    while (newSyms.size() < numNew) {
        if (++classes > (size_t)numNew + 4096)
            return fail("JBIG2: too many symbol height classes");
        int64_t dh;
        if (!coderNumber(coder, dhTable, cx.iadh, dh)) return false;
        height += dh;
        if (height < 0 || height > kMaxDim)
            return fail("JBIG2: symbol height class out of range");
        int64_t width = 0;
        size_t firstInClass = newSyms.size();
        std::vector<int> widths;
        int64_t totalWidth = 0;
        for (;;) {
            int64_t dw;
            if (!coderValue(coder, dwTable, cx.iadw, dw, oob)) return false;
            if (oob) break;
            if (newSyms.size() >= numNew)
                return fail("JBIG2: more symbols than declared");
            width += dw;
            totalWidth += width;
            if (width < 0 || width > kMaxDim || totalWidth > kMaxDim)
                return fail("JBIG2: symbol width out of range");
            if (huffman && !refAgg) {
                // Bitmaps arrive in the collective bitmap (6.5.9).
                widths.push_back((int)width);
                newSyms.push_back(nullptr);
                continue;
            }
            auto bmp = std::make_shared<Bitmap>();
            if (!bmp->resize((int)width, (int)height))
                return fail("JBIG2: symbol too large");
            if (!refAgg) {
                decodeGeneric(mq, *bmp, templ, at, false, gbCtx);
            } else {
                int64_t nAgg;
                if (!coderNumber(coder, aggTable, cx.iaai, nAgg))
                    return false;
                std::vector<std::shared_ptr<Bitmap>> all = input;
                all.insert(all.end(), newSyms.begin(), newSyms.end());
                AtPix rAt[2] = {at[4], at[5]};
                if (nAgg > 1) {
                    // Aggregation: a text region over prior symbols.
                    if (!decodeTextBitmap(coder, (int)width, (int)height, all,
                                          nAgg, 1, 1 /*top-left*/, false,
                                          0 /*OR*/, 0, 0, true, rTemplate, rAt,
                                          *bmp))
                        return false;
                } else if (nAgg == 1) {
                    int64_t id;
                    if (huffman) {
                        id = br.bits(aggHuff.idBits);
                        if (!br.ok)
                            return fail("JBIG2: truncated symbol dictionary");
                    } else {
                        id = idBits ? decodeId(mq, cx.iaid, idBits) : 0;
                    }
                    if (id < 0 || (size_t)id >= all.size() || !all[(size_t)id])
                        return fail("JBIG2: aggregation symbol id out of range");
                    int64_t dx, dy;
                    if (!coderNumber(coder,
                                     huffman ? aggHuff.rdx : nullptr,
                                     cx.iardx, dx) ||
                        !coderNumber(coder,
                                     huffman ? aggHuff.rdy : nullptr,
                                     cx.iardy, dy))
                        return false;
                    cx.ensureGr(rTemplate);
                    if (!huffman) {
                        decodeRefinement(mq, *bmp, *all[(size_t)id], (int)dx,
                                         (int)dy, rTemplate, rAt, false,
                                         cx.gr);
                    } else {
                        int64_t bmSize;
                        if (!coderNumber(coder, aggHuff.rsize, cx.iaex,
                                         bmSize))
                            return false;
                        br.align();
                        size_t start = br.bytePos();
                        if (bmSize < 0 ||
                            (uint64_t)bmSize > br.n - start)
                            return fail(
                                "JBIG2: refinement bitmap size out of range");
                        MqDecoder rmq(br.d + start, (size_t)bmSize);
                        decodeRefinement(rmq, *bmp, *all[(size_t)id],
                                         (int)dx, (int)dy, rTemplate, rAt,
                                         false, cx.gr);
                        br.bitpos = (start + (size_t)bmSize) * 8;
                    }
                } else {
                    return fail("JBIG2: aggregation of zero symbols");
                }
            }
            newSyms.push_back(bmp);
        }
        if (huffman && !refAgg) {
            int64_t bmSize;
            if (!coderNumber(coder, bmSizeTable, cx.iaex, bmSize))
                return false;
            br.align();
            size_t start = br.bytePos();
            Bitmap collective;
            if (!collective.resize((int)totalWidth, (int)height))
                return fail("JBIG2: collective bitmap too large");
            if (bmSize == 0) {
                // Uncompressed, each row padded to a byte (6.5.9).
                size_t stride = ((size_t)totalWidth + 7) / 8;
                size_t need = stride * (size_t)height;
                if (need > br.n - start)
                    return fail("JBIG2: truncated collective bitmap");
                for (int64_t y = 0; y < height; ++y)
                    for (int64_t x = 0; x < totalWidth; ++x) {
                        uint8_t byte =
                            br.d[start + (size_t)y * stride + (x >> 3)];
                        collective.set((int)x, (int)y,
                                       (byte >> (7 - (x & 7))) & 1);
                    }
                br.bitpos = (start + need) * 8;
            } else {
                if (bmSize < 0 || (uint64_t)bmSize > br.n - start)
                    return fail("JBIG2: collective bitmap size out of range");
                if (!decodeMmr(br.d + start, (size_t)bmSize, collective))
                    return fail("JBIG2: MMR collective bitmap failed");
                br.bitpos = (start + (size_t)bmSize) * 8;
            }
            int x0 = 0;
            for (size_t i = 0; i < widths.size(); ++i) {
                newSyms[firstInClass + i] = std::make_shared<Bitmap>(
                    collective.sub(x0, 0, widths[i], (int)height));
                x0 += widths[i];
            }
        }
    }
    // Export flags: alternating runs over input + new symbols.
    std::vector<std::shared_ptr<Bitmap>> exported;
    size_t allCount = input.size() + newSyms.size();
    size_t index = 0;
    bool flag = false;
    while (index < allCount) {
        int64_t run;
        if (!coderNumber(coder, huffman ? standardTable(1) : nullptr,
                         cx.iaex, run))
            return false;
        if (run < 0 || (size_t)run > allCount - index)
            return fail("JBIG2: export run out of range");
        if (flag) {
            for (size_t i = index; i < index + (size_t)run; ++i)
                exported.push_back(i < input.size()
                                       ? input[i]
                                       : newSyms[i - input.size()]);
        }
        index += (size_t)run;
        flag = !flag;
    }
    if (exported.size() != numExported) {
        // Tolerate count mismatch: keep what the flags selected.
    }
    seg->symbols = std::move(exported);
    if (flags & (1u << 9)) { // retain contexts for a later dictionary
        seg->gbCtx = gbCtx;
        seg->grCtx = cx.gr;
        seg->sdFlags = flags;
        std::memcpy(seg->sdAt, at, sizeof(at));
        seg->hasRetained = true;
    }
    return true;
}

// ------------------------------------------------------- pattern dictionary
bool Decoder::decodePatternDict(const std::shared_ptr<Segment>& seg) {
    Reader r{seg->data, seg->dataLen};
    uint8_t flags, pw, ph;
    uint32_t grayMax;
    if (!r.u8(flags) || !r.u8(pw) || !r.u8(ph) || !r.u32(grayMax))
        return fail("JBIG2: truncated pattern dictionary");
    bool mmr = flags & 1;
    int templ = (flags >> 1) & 3;
    if (pw == 0 || ph == 0) return fail("JBIG2: zero-size pattern");
    int64_t count = (int64_t)grayMax + 1;
    if (count * pw > kMaxDim) return fail("JBIG2: pattern dictionary too large");
    Bitmap collective;
    if (!collective.resize((int)(count * pw), ph))
        return fail("JBIG2: pattern dictionary too large");
    if (mmr) {
        if (!decodeMmr(seg->data + r.pos, seg->dataLen - r.pos, collective))
            return fail("JBIG2: MMR pattern dictionary failed");
    } else {
        AtPix at[4];
        nominalAt(templ, at);
        at[0] = {-(int)pw, 0}; // T.88 6.7.5
        std::vector<uint8_t> ctxs(genericCtxCount(templ), 0);
        MqDecoder mq(seg->data + r.pos, seg->dataLen - r.pos);
        decodeGeneric(mq, collective, templ, at, false, ctxs);
    }
    seg->patterns.clear();
    for (int64_t i = 0; i < count; ++i)
        seg->patterns.push_back(
            std::make_shared<Bitmap>(collective.sub((int)(i * pw), 0, pw, ph)));
    return true;
}

// ---------------------------------------------------------- halftone region
bool Decoder::decodeHalftone(const std::shared_ptr<Segment>& seg,
                             bool intermediate, bool lossless) {
    Reader r{seg->data, seg->dataLen};
    RegionInfo ri;
    uint8_t flags;
    uint32_t gw, gh;
    int32_t gx, gy;
    uint32_t rx, ry;
    if (!readRegionInfo(r, ri) || !r.u8(flags) || !r.u32(gw) || !r.u32(gh) ||
        !r.i32(gx) || !r.i32(gy) || !r.u16(rx) || !r.u16(ry))
        return fail("JBIG2: truncated halftone region");
    bool mmr = flags & 1;
    int templ = (flags >> 1) & 3;
    bool enableSkip = flags & 8;
    int op = (flags >> 4) & 7;
    int defaultPixel = (flags >> 7) & 1;
    std::vector<std::shared_ptr<Bitmap>> patterns;
    for (auto& ref : referredSegs(*seg))
        if (!ref->patterns.empty()) patterns = ref->patterns;
    if (patterns.empty())
        return fail("JBIG2: halftone region with no pattern dictionary");
    if (gw > (uint32_t)kMaxDim || gh > (uint32_t)kMaxDim ||
        (int64_t)gw * gh > kMaxPixels)
        return fail("JBIG2: halftone grid too large");
    int pw = patterns[0]->w, ph = patterns[0]->h;
    auto placeAt = [&](int64_t mg, int64_t ng, int64_t& x, int64_t& y) {
        x = (gx + mg * (int64_t)ry + ng * (int64_t)rx) >> 8;
        y = (gy + mg * (int64_t)rx - ng * (int64_t)ry) >> 8;
    };
    Bitmap skip;
    const Bitmap* skipPtr = nullptr;
    if (enableSkip) {
        if (!skip.resize((int)gw, (int)gh))
            return fail("JBIG2: halftone grid too large");
        for (uint32_t mg = 0; mg < gh; ++mg)
            for (uint32_t ng = 0; ng < gw; ++ng) {
                int64_t x, y;
                placeAt(mg, ng, x, y);
                if (x + pw <= 0 || x >= ri.w || y + ph <= 0 || y >= ri.h)
                    skip.set((int)ng, (int)mg, 1);
            }
        skipPtr = &skip;
    }
    // Gray-coded bitplanes, MSB first (Annex C).
    int depth = codeLength(patterns.size());
    std::vector<uint32_t> values((size_t)gw * gh, 0);
    if (depth > 0) {
        AtPix at[4];
        nominalAt(templ, at);
        std::vector<uint8_t> ctxs(genericCtxCount(templ), 0);
        MqDecoder mq(seg->data + r.pos, seg->dataLen - r.pos);
        size_t mmrOffset = r.pos;
        Bitmap previous;
        bool havePrev = false;
        for (int plane = depth - 1; plane >= 0; --plane) {
            Bitmap bmp;
            if (!bmp.resize((int)gw, (int)gh))
                return fail("JBIG2: halftone grid too large");
            if (mmr) {
                // Each Gray bitplane is an MMR bitmap ending in EOFB,
                // byte-aligned before the next plane (Annex C).
                if (mmrOffset > seg->dataLen)
                    return fail("JBIG2: truncated halftone region");
                size_t consumed = 0;
                if (!decodeMmr(seg->data + mmrOffset,
                               seg->dataLen - mmrOffset, bmp, &consumed))
                    return fail("JBIG2: MMR halftone plane failed");
                mmrOffset += consumed;
            } else {
                decodeGeneric(mq, bmp, templ, at, false, ctxs, skipPtr);
            }
            if (havePrev)
                for (size_t i = 0; i < bmp.px.size(); ++i)
                    bmp.px[i] ^= previous.px[i];
            for (size_t i = 0; i < bmp.px.size(); ++i)
                if (bmp.px[i]) values[i] |= 1u << plane;
            previous = bmp;
            havePrev = true;
        }
    }
    Bitmap out;
    if (!out.resize(ri.w, ri.h, (uint8_t)defaultPixel))
        return fail("JBIG2: halftone region too large");
    for (uint32_t mg = 0; mg < gh; ++mg)
        for (uint32_t ng = 0; ng < gw; ++ng) {
            int64_t x, y;
            placeAt(mg, ng, x, y);
            if (x + pw <= 0 || x >= ri.w || y + ph <= 0 || y >= ri.h) continue;
            uint32_t gray = values[(size_t)mg * gw + ng];
            if (gray >= patterns.size()) gray = (uint32_t)patterns.size() - 1;
            compose(out, *patterns[gray], (int)x, (int)y, op);
        }
    return place(seg, ri, std::move(out), intermediate, lossless);
}

// ----------------------------------------------------------- generic region
bool Decoder::decodeGenericRegion(const std::shared_ptr<Segment>& seg,
                                  bool intermediate, bool lossless) {
    Reader r{seg->data, seg->dataLen};
    RegionInfo ri;
    uint8_t flags;
    if (!readRegionInfo(r, ri) || !r.u8(flags))
        return fail("JBIG2: truncated generic region");
    bool mmr = flags & 1;
    int templ = (flags >> 1) & 3;
    bool tpgdon = flags & 8;
    bool ext = (flags & 16) && templ == 0;
    Bitmap bmp;
    if (!bmp.resize(ri.w, ri.h)) return fail("JBIG2: generic region too large");
    if (mmr) {
        if (!decodeMmr(seg->data + r.pos, seg->dataLen - r.pos, bmp))
            return fail("JBIG2: MMR generic region failed");
        return place(seg, ri, std::move(bmp), intermediate, lossless);
    }
    AtPix at[12];
    nominalAt(templ, at);
    int atCount = ext ? 12 : templ == 0 ? 4 : 1;
    for (int i = 0; i < atCount; ++i)
        if (!r.i8(at[i].x) || !r.i8(at[i].y))
            return fail("JBIG2: truncated generic region");
    std::vector<uint8_t> ctxs(genericCtxCount(templ), 0);
    MqDecoder mq(seg->data + r.pos, seg->dataLen - r.pos);
    decodeGeneric(mq, bmp, templ, at, tpgdon, ctxs, nullptr, ext);
    return place(seg, ri, std::move(bmp), intermediate, lossless);
}

// -------------------------------------------------------- refinement region
bool Decoder::decodeRefinementRegion(const std::shared_ptr<Segment>& seg,
                                     bool intermediate, bool lossless) {
    Reader r{seg->data, seg->dataLen};
    RegionInfo ri;
    uint8_t flags;
    if (!readRegionInfo(r, ri) || !r.u8(flags))
        return fail("JBIG2: truncated refinement region");
    int templ = flags & 1;
    bool tpgron = flags & 2;
    AtPix at[2] = {{-1, -1}, {-1, -1}};
    if (templ == 0) {
        for (int i = 0; i < 2; ++i)
            if (!r.i8(at[i].x) || !r.i8(at[i].y))
                return fail("JBIG2: truncated refinement region");
    }
    // Reference: referred intermediate region, else the page area.
    Bitmap ref;
    for (auto& refSeg : referredSegs(*seg))
        if (refSeg->bitmap) ref = *refSeg->bitmap;
    if (ref.w == 0 && ref.h == 0) {
        if (!havePage) return fail("JBIG2: refinement with no reference");
        ref = page.sub(ri.x, ri.y, ri.w, ri.h);
    }
    Bitmap bmp;
    if (!bmp.resize(ri.w, ri.h)) return fail("JBIG2: refinement region too large");
    std::vector<uint8_t> ctxs(templ == 0 ? 8192 : 1024, 0);
    MqDecoder mq(seg->data + r.pos, seg->dataLen - r.pos);
    decodeRefinement(mq, bmp, ref, 0, 0, templ, at, tpgron, ctxs);
    return place(seg, ri, std::move(bmp), intermediate, lossless);
}

bool Decoder::decodeTables(const std::shared_ptr<Segment>& seg) {
    auto table = std::make_shared<HuffTable>();
    if (!parseCustomTable(seg->data, seg->dataLen, *table))
        return fail("JBIG2: bad custom Huffman table segment");
    seg->table = table;
    return true;
}

// -------------------------------------------------------------- dispatch
bool Decoder::processSegment(const std::shared_ptr<Segment>& seg) {
    switch (seg->type) {
        case 0: return decodeSymbolDict(seg);
        case 4: return decodeTextRegion(seg, true, false);
        case 6: return decodeTextRegion(seg, false, false);
        case 7: return decodeTextRegion(seg, false, true);
        case 16: return decodePatternDict(seg);
        case 20: return decodeHalftone(seg, true, false);
        case 22: return decodeHalftone(seg, false, false);
        case 23: return decodeHalftone(seg, false, true);
        case 36: return decodeGenericRegion(seg, true, false);
        case 38: return decodeGenericRegion(seg, false, false);
        case 39: return decodeGenericRegion(seg, false, true);
        case 40: return decodeRefinementRegion(seg, true, false);
        case 42: return decodeRefinementRegion(seg, false, false);
        case 43: return decodeRefinementRegion(seg, false, true);
        case 48: { // page information
            Reader r{seg->data, seg->dataLen};
            uint32_t w, h, xres, yres;
            uint8_t flags;
            uint32_t striping;
            if (!r.u32(w) || !r.u32(h) || !r.u32(xres) || !r.u32(yres) ||
                !r.u8(flags) || !r.u16(striping))
                return fail("JBIG2: truncated page information");
            pageDefaultPixel = flags & 1;
            pageOp = (flags >> 1) & 3;
            pageOverride = (flags >> 4) & 1;
            striped = (striping >> 15) & 1;
            int ph = (h == 0xFFFFFFFFu) ? 0 : (int)h;
            if (w > (uint32_t)kMaxDim || ph > kMaxDim)
                return fail("JBIG2: page too large");
            if (!page.resize((int)w, ph, (uint8_t)pageDefaultPixel))
                return fail("JBIG2: page too large");
            havePage = true;
            return true;
        }
        case 49: // end of page
        case 51: // end of file
        case 52: // profiles
        case 62: // extension
            return true;
        case 50: { // end of stripe: grow page to the stripe end
            Reader r{seg->data, seg->dataLen};
            uint32_t v;
            if (!r.u32(v)) return true;
            int yEnd = (int)(v & 0x7FFFFFFF) + 1;
            if (havePage && yEnd > page.h && yEnd <= kMaxDim) {
                Bitmap bigger;
                if (bigger.resize(page.w, yEnd, (uint8_t)pageDefaultPixel)) {
                    compose(bigger, page, 0, 0, 4);
                    page = std::move(bigger);
                }
            }
            return true;
        }
        case 53: return decodeTables(seg);
        default:
            return fail("JBIG2: unknown segment type " +
                        std::to_string(seg->type));
    }
}

// ---------------------------------------------------------- segment parsing
bool parseSegments(Decoder& dec, const uint8_t* data, size_t size,
                   std::string& error) {
    size_t pos = 0;
    // Standalone file header (sequential organization only).
    static const uint8_t kId[8] = {0x97, 0x4A, 0x42, 0x32, 0x0D, 0x0A, 0x1A, 0x0A};
    if (size >= 9 && std::memcmp(data, kId, 8) == 0) {
        uint8_t fileFlags = data[8];
        if (fileFlags & 1) {
            error = "JBIG2: random-access standalone file not supported";
            return false;
        }
        pos = 9;
        if (fileFlags & 2) pos += 4; // number of pages
        if (pos > size) { error = "JBIG2: truncated file header"; return false; }
    }
    size_t count = 0;
    while (pos < size) {
        if (++count > kMaxSegments) {
            error = "JBIG2: too many segments";
            return false;
        }
        Reader r{data + pos, size - pos};
        auto seg = std::make_shared<Segment>();
        uint8_t segFlags, refByte;
        if (!r.u32(seg->number) || !r.u8(segFlags) || !r.u8(refByte)) {
            // Trailing padding bytes are common; stop quietly if the
            // remainder cannot hold a header and we already decoded
            // something.
            if (!dec.segments.empty()) break;
            error = "JBIG2: truncated segment header";
            return false;
        }
        seg->type = segFlags & 63;
        bool pageAssoc4 = segFlags & 0x80;
        uint32_t refCount = refByte >> 5;
        if (refCount == 7) {
            uint32_t v;
            if (!r.u32(v)) { error = "JBIG2: truncated segment header"; return false; }
            refCount = v & 0x1FFFFFFF;
            size_t retainBytes = (refCount + 7) / 8;
            if (r.left() < retainBytes) {
                error = "JBIG2: truncated segment header";
                return false;
            }
            r.pos += retainBytes;
        }
        if (refCount > kMaxSegments) {
            error = "JBIG2: too many referred segments";
            return false;
        }
        int refSize = seg->number <= 256 ? 1 : seg->number <= 65536 ? 2 : 4;
        for (uint32_t i = 0; i < refCount; ++i) {
            uint32_t refNum = 0;
            for (int b = 0; b < refSize; ++b) {
                uint8_t byte;
                if (!r.u8(byte)) {
                    error = "JBIG2: truncated segment header";
                    return false;
                }
                refNum = (refNum << 8) | byte;
            }
            seg->referred.push_back(refNum);
        }
        if (pageAssoc4) {
            if (!r.u32(seg->page)) {
                error = "JBIG2: truncated segment header";
                return false;
            }
        } else {
            uint8_t p;
            if (!r.u8(p)) { error = "JBIG2: truncated segment header"; return false; }
            seg->page = p;
        }
        uint32_t dataLen;
        if (!r.u32(dataLen)) {
            error = "JBIG2: truncated segment header";
            return false;
        }
        size_t headerLen = r.pos;
        size_t avail = size - pos - headerLen;
        if (dataLen == 0xFFFFFFFFu) dataLen = (uint32_t)avail;
        if (dataLen > avail) {
            // Clamp rather than fail: arithmetic decoding tolerates a
            // short tail, and some encoders overstate the length.
            dataLen = (uint32_t)avail;
        }
        seg->data = data + pos + headerLen;
        seg->dataLen = dataLen;
        dec.segments[seg->number] = seg;
        if (!dec.processSegment(seg)) {
            error = dec.error;
            return false;
        }
        pos += headerLen + dataLen;
    }
    return true;
}

} // namespace

bool StarDecodeJbig2(const uint8_t* data, size_t size,
                     const uint8_t* globals, size_t globalsSize,
                     int expectedWidth, int expectedHeight,
                     StarJbig2Image& out) {
    out = StarJbig2Image{};
    if (!data || size == 0) {
        out.error = "JBIG2: empty stream";
        return false;
    }
    Decoder dec;
    std::string error;
    if (globals && globalsSize > 0) {
        if (!parseSegments(dec, globals, globalsSize, error)) {
            out.error = error;
            return false;
        }
    }
    if (!parseSegments(dec, data, size, error)) {
        out.error = error;
        return false;
    }
    if (!dec.havePage || dec.page.w == 0) {
        out.error = "JBIG2: no page decoded";
        return false;
    }
    Bitmap page = dec.page;
    // Unknown/striped height: fall back to the PDF dictionary height.
    if (page.h == 0 && expectedHeight > 0) {
        Bitmap sized;
        if (sized.resize(page.w, expectedHeight,
                         (uint8_t)dec.pageDefaultPixel)) {
            compose(sized, page, 0, 0, 4);
            page = std::move(sized);
        }
    }
    (void)expectedWidth;
    out.width = page.w;
    out.height = page.h;
    out.bits = std::move(page.px);
    return true;
}
