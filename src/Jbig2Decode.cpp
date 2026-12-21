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
                   const AtPix at[4]) {
    auto p = [&](int dx, int dy) { return bmp.get(x + dx, y + dy); };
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
bool decodeGeneric(MqDecoder& mq, Bitmap& out, int templ, const AtPix at[4],
                   bool tpgdon, std::vector<uint8_t>& ctxs,
                   const Bitmap* skip = nullptr) {
    int ltp = 0;
    for (int y = 0; y < out.h; ++y) {
        if (tpgdon) {
            int sltp = mq.decode(ctxs[(size_t)sltpContext(templ)]) ^ ltp;
            ltp = sltp;
            if (sltp) {
                for (int x = 0; x < out.w; ++x)
                    out.set(x, y, y > 0 ? out.get(x, y - 1) : 0);
                continue;
            }
        }
        for (int x = 0; x < out.w; ++x) {
            if (skip && skip->get(x, y)) { out.set(x, y, 0); continue; }
            int cx = genericContext(out, x, y, templ, at);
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
    bool decodeTextBitmap(MqDecoder& mq, TextCtx& cx, int w, int h,
                          const std::vector<std::shared_ptr<Bitmap>>& symbols,
                          int64_t instances, int strips, int corner,
                          bool transposed, int op, int defaultPixel,
                          int dsOffset, bool refine, int rTemplate,
                          const AtPix rAt[2], Bitmap& out);
    bool refineInstance(MqDecoder& mq, TextCtx& cx, const Bitmap& ref,
                        int rTemplate, const AtPix rAt[2], Bitmap& out);
};

// ------------------------------------------------------------- text region
bool Decoder::refineInstance(MqDecoder& mq, TextCtx& cx, const Bitmap& ref,
                             int rTemplate, const AtPix rAt[2], Bitmap& out) {
    bool oob;
    int64_t rdw = decodeInt(mq, cx.iardw, oob);
    int64_t rdh = decodeInt(mq, cx.iardh, oob);
    int64_t rdx = decodeInt(mq, cx.iardx, oob);
    int64_t rdy = decodeInt(mq, cx.iardy, oob);
    int64_t w = (int64_t)ref.w + rdw, h = (int64_t)ref.h + rdh;
    if (w < 0 || h < 0 || w > kMaxDim || h > kMaxDim)
        return fail("JBIG2: refined symbol size out of range");
    if (!out.resize((int)w, (int)h)) return fail("JBIG2: refined symbol too large");
    int dx = (int)((rdw >> 1) + rdx);
    int dy = (int)((rdh >> 1) + rdy);
    cx.ensureGr(rTemplate);
    return decodeRefinement(mq, out, ref, dx, dy, rTemplate, rAt, false, cx.gr);
}

// Arithmetic text-region decoding procedure (T.88 6.4). Corners:
// 0 bottom-left, 1 top-left, 2 bottom-right, 3 top-right.
bool Decoder::decodeTextBitmap(
        MqDecoder& mq, TextCtx& cx, int w, int h,
        const std::vector<std::shared_ptr<Bitmap>>& symbols, int64_t instances,
        int strips, int corner, bool transposed, int op, int defaultPixel,
        int dsOffset, bool refine, int rTemplate, const AtPix rAt[2],
        Bitmap& out) {
    if (!out.resize(w, h, (uint8_t)defaultPixel))
        return fail("JBIG2: text region too large");
    if (symbols.empty() && instances > 0)
        return fail("JBIG2: text region with no symbols");
    int idBits = codeLength(symbols.size());
    if ((int)cx.iaid.size() < (1 << idBits)) cx.initId(idBits);
    bool oob;
    int64_t dt = decodeInt(mq, cx.iadt, oob);
    int64_t stripT = -dt * strips;
    int64_t firstS = 0;
    int64_t n = 0;
    while (n < instances) {
        dt = decodeInt(mq, cx.iadt, oob);
        stripT += dt * strips;
        int64_t curS = 0;
        for (bool first = true;; first = false) {
            if (first) {
                int64_t dfs = decodeInt(mq, cx.iafs, oob);
                firstS += dfs;
                curS = firstS;
            } else {
                int64_t ids = decodeInt(mq, cx.iads, oob);
                if (oob) break;
                curS += ids + dsOffset;
            }
            if (n >= instances)
                return fail("JBIG2: text region has more instances than declared");
            int64_t curT = 0;
            if (strips > 1) curT = decodeInt(mq, cx.iait, oob);
            int64_t t = stripT + curT;
            int id = idBits ? decodeId(mq, cx.iaid, idBits) : 0;
            if (id < 0 || (size_t)id >= symbols.size())
                return fail("JBIG2: text region symbol id out of range");
            Bitmap ib = *symbols[(size_t)id];
            if (refine) {
                int64_t ri = decodeInt(mq, cx.iari, oob);
                if (ri & 1) {
                    Bitmap refined;
                    if (!refineInstance(mq, cx, ib, rTemplate, rAt, refined))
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
    if (huffman)
        return fail("JBIG2: Huffman-coded text region not supported");
    AtPix rAt[2] = {{-1, -1}, {-1, -1}};
    if (refine && rTemplate == 0) {
        for (int i = 0; i < 2; ++i)
            if (!r.i8(rAt[i].x) || !r.i8(rAt[i].y))
                return fail("JBIG2: truncated text region");
    }
    uint32_t instances;
    if (!r.u32(instances)) return fail("JBIG2: truncated text region");
    std::vector<std::shared_ptr<Bitmap>> symbols;
    for (auto& ref : referredSegs(*seg))
        symbols.insert(symbols.end(), ref->symbols.begin(), ref->symbols.end());
    MqDecoder mq(seg->data + r.pos, seg->dataLen - r.pos);
    TextCtx cx;
    Bitmap bmp;
    if (!decodeTextBitmap(mq, cx, ri.w, ri.h, symbols, instances, strips,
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
    if (huffman)
        return fail("JBIG2: Huffman-coded symbol dictionary not supported");
    AtPix at[6] = {};
    nominalAt(templ, at);
    at[4] = {-1, -1}; at[5] = {-1, -1};
    int atCount = templ == 0 ? 4 : 1;
    for (int i = 0; i < atCount; ++i)
        if (!r.i8(at[i].x) || !r.i8(at[i].y))
            return fail("JBIG2: truncated symbol dictionary");
    if (refAgg && rTemplate == 0) {
        for (int i = 4; i < 6; ++i)
            if (!r.i8(at[i].x) || !r.i8(at[i].y))
                return fail("JBIG2: truncated symbol dictionary");
    }
    uint32_t numExported, numNew;
    if (!r.u32(numExported) || !r.u32(numNew))
        return fail("JBIG2: truncated symbol dictionary");
    std::vector<std::shared_ptr<Bitmap>> input;
    std::shared_ptr<Segment> lastDict;
    for (auto& ref : referredSegs(*seg)) {
        if (ref->type == 0) {
            input.insert(input.end(), ref->symbols.begin(), ref->symbols.end());
            lastDict = ref;
        }
    }
    if (input.size() + numNew > kMaxSymbols ||
        numExported > input.size() + numNew)
        return fail("JBIG2: symbol dictionary too large");
    MqDecoder mq(seg->data + r.pos, seg->dataLen - r.pos);
    TextCtx cx;
    int idBits = codeLength(input.size() + numNew);
    cx.initId(idBits);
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
    while (newSyms.size() < numNew) {
        int64_t dh = decodeInt(mq, cx.iadh, oob);
        height += dh;
        if (height < 0 || height > kMaxDim)
            return fail("JBIG2: symbol height class out of range");
        int64_t width = 0;
        for (;;) {
            int64_t dw = decodeInt(mq, cx.iadw, oob);
            if (oob) break;
            if (newSyms.size() >= numNew)
                return fail("JBIG2: more symbols than declared");
            width += dw;
            if (width < 0 || width > kMaxDim)
                return fail("JBIG2: symbol width out of range");
            auto bmp = std::make_shared<Bitmap>();
            if (!bmp->resize((int)width, (int)height))
                return fail("JBIG2: symbol too large");
            if (!refAgg) {
                decodeGeneric(mq, *bmp, templ, at, false, gbCtx);
            } else {
                int64_t nAgg = decodeInt(mq, cx.iaai, oob);
                std::vector<std::shared_ptr<Bitmap>> all = input;
                all.insert(all.end(), newSyms.begin(), newSyms.end());
                AtPix rAt[2] = {at[4], at[5]};
                if (nAgg > 1) {
                    // Aggregation: a text region over prior symbols.
                    if (!decodeTextBitmap(mq, cx, (int)width, (int)height, all,
                                          nAgg, 1, 1 /*top-left*/, false,
                                          0 /*OR*/, 0, 0, true, rTemplate, rAt,
                                          *bmp))
                        return false;
                } else if (nAgg == 1) {
                    int id = idBits ? decodeId(mq, cx.iaid, idBits) : 0;
                    if (id < 0 || (size_t)id >= all.size())
                        return fail("JBIG2: aggregation symbol id out of range");
                    int64_t dx = decodeInt(mq, cx.iardx, oob);
                    int64_t dy = decodeInt(mq, cx.iardy, oob);
                    cx.ensureGr(rTemplate);
                    decodeRefinement(mq, *bmp, *all[(size_t)id], (int)dx,
                                     (int)dy, rTemplate, rAt, false, cx.gr);
                } else {
                    return fail("JBIG2: aggregation of zero symbols");
                }
            }
            newSyms.push_back(bmp);
        }
    }
    // Export flags: alternating runs over input + new symbols.
    std::vector<std::shared_ptr<Bitmap>> exported;
    size_t allCount = input.size() + newSyms.size();
    size_t index = 0;
    bool flag = false;
    while (index < allCount) {
        int64_t run = decodeInt(mq, cx.iaex, oob);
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
    if (flags & 1)
        return fail("JBIG2: MMR-coded pattern dictionary not supported");
    int templ = (flags >> 1) & 3;
    if (pw == 0 || ph == 0) return fail("JBIG2: zero-size pattern");
    int64_t count = (int64_t)grayMax + 1;
    if (count * pw > kMaxDim) return fail("JBIG2: pattern dictionary too large");
    Bitmap collective;
    if (!collective.resize((int)(count * pw), ph))
        return fail("JBIG2: pattern dictionary too large");
    AtPix at[4];
    nominalAt(templ, at);
    at[0] = {-(int)pw, 0}; // T.88 6.7.5
    std::vector<uint8_t> ctxs(genericCtxCount(templ), 0);
    MqDecoder mq(seg->data + r.pos, seg->dataLen - r.pos);
    decodeGeneric(mq, collective, templ, at, false, ctxs);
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
    if (flags & 1)
        return fail("JBIG2: MMR-coded halftone region not supported");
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
        Bitmap previous;
        bool havePrev = false;
        for (int plane = depth - 1; plane >= 0; --plane) {
            Bitmap bmp;
            if (!bmp.resize((int)gw, (int)gh))
                return fail("JBIG2: halftone grid too large");
            decodeGeneric(mq, bmp, templ, at, false, ctxs, skipPtr);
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
    if (flags & 1)
        return fail("JBIG2: MMR-coded generic region not supported");
    int templ = (flags >> 1) & 3;
    bool tpgdon = flags & 8;
    if (flags & 16)
        return fail("JBIG2: EXTTEMPLATE generic region not supported");
    AtPix at[4];
    nominalAt(templ, at);
    int atCount = templ == 0 ? 4 : 1;
    for (int i = 0; i < atCount; ++i)
        if (!r.i8(at[i].x) || !r.i8(at[i].y))
            return fail("JBIG2: truncated generic region");
    Bitmap bmp;
    if (!bmp.resize(ri.w, ri.h)) return fail("JBIG2: generic region too large");
    std::vector<uint8_t> ctxs(genericCtxCount(templ), 0);
    MqDecoder mq(seg->data + r.pos, seg->dataLen - r.pos);
    decodeGeneric(mq, bmp, templ, at, tpgdon, ctxs);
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
        case 53:
            return fail("JBIG2: custom Huffman tables not supported");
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
