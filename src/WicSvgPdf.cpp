// WicSvgPdf.cpp - SVG/SVGZ/PDF/EPS rasterizer.
// Pure C++17: own DEFLATE inflate, scanline rasterizer with 4x4
// supersampling, real TTF/OTF fonts via WicFont (stroke font fallback),
// PDF encryption (MD5/SHA-2/RC4/AES in-tree). FFmpeg libavcodec is used
// for DCT/JPX/CCITT images when its headers are available at compile time.
// See WicSvgPdf.h for the contract.
#include "WicSvgPdf.h"
#include "WicFont.h"
#include "Jbig2Decode.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>

#if !defined(STAR_SVG_PDF_NO_FFMPEG) && defined(__has_include)
#  if __has_include(<libavcodec/avcodec.h>) && __has_include(<libswscale/swscale.h>)
#    define STAR_SVG_PDF_HAVE_FFMPEG 1
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
#include <libswscale/swscale.h>
}
#  endif
#endif

namespace {

// ---------------------------------------------------------------- utilities
const double kPi = 3.14159265358979323846;
double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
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
bool startsWith(const std::string& s, const char* p) {
    size_t n = std::strlen(p);
    return s.size() >= n && s.compare(0, n, p) == 0;
}
// Parse a leading double; returns chars consumed (0 = none).
size_t parseNum(const char* s, size_t n, double& out) {
    size_t i = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r' || s[i] == ',')) ++i;
    size_t start = i;
    if (i < n && (s[i] == '+' || s[i] == '-')) ++i;
    bool any = false;
    while (i < n && std::isdigit((unsigned char)s[i])) { ++i; any = true; }
    if (i < n && s[i] == '.') {
        ++i;
        while (i < n && std::isdigit((unsigned char)s[i])) { ++i; any = true; }
    }
    if (!any) return 0;
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        size_t j = i + 1;
        if (j < n && (s[j] == '+' || s[j] == '-')) ++j;
        if (j < n && std::isdigit((unsigned char)s[j])) {
            i = j;
            while (i < n && std::isdigit((unsigned char)s[i])) ++i;
        }
    }
    out = std::strtod(std::string(s + start, i - start).c_str(), nullptr);
    return i;
}
std::vector<double> parseNumList(const std::string& s) {
    std::vector<double> v;
    const char* p = s.c_str();
    size_t n = s.size(), i = 0;
    while (i < n) {
        double d;
        size_t used = parseNum(p + i, n - i, d);
        if (!used) { ++i; continue; }
        v.push_back(d);
        i += used;
    }
    return v;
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

// ------------------------------------------------------------- DEFLATE
struct BitReader {
    const uint8_t* d; size_t n; size_t pos = 0; uint32_t bitbuf = 0; int bitcnt = 0;
    bool fill(int need) {
        while (bitcnt < need) {
            if (pos >= n) return false;
            bitbuf |= (uint32_t)d[pos++] << bitcnt;
            bitcnt += 8;
        }
        return true;
    }
    int bits(int need) {
        if (!fill(need)) return -1;
        int v = (int)(bitbuf & ((1u << need) - 1u));
        bitbuf >>= need; bitcnt -= need;
        return v;
    }
    void alignByte() { int drop = bitcnt % 8; bitbuf >>= drop; bitcnt -= drop; }
};
struct Huffman {
    // canonical codes, decoded by walking lengths (max 15)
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
bool inflateRaw(const uint8_t* d, size_t n, std::vector<uint8_t>& out, size_t maxOut = 512u << 20) {
    static const int lenBase[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const int lenExtra[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const int distBase[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const int distExtra[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    BitReader br{d, n};
    out.clear();
    for (;;) {
        int bfinal = br.bits(1);
        int btype = br.bits(2);
        if (bfinal < 0 || btype < 0) return false;
        if (btype == 0) {
            br.alignByte();
            if (!br.fill(32)) return false;
            int len = br.bits(16), nlen = br.bits(16);
            if (len < 0 || (len ^ nlen) != 0xFFFF) return false;
            for (int i = 0; i < len; ++i) {
                int b = br.bits(8);
                if (b < 0) return false;
                out.push_back((uint8_t)b);
                if (out.size() > maxOut) return false;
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
                    if (sym < 16) {
                        lengths[i++] = (uint8_t)sym;
                    } else if (sym == 16) {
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
                // A single distance code of length 0/1 is legal in some streams.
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
                    if (out.size() > maxOut) return false;
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257;
                    if (li >= 29) return false;
                    int len = lenBase[li];
                    if (lenExtra[li]) {
                        int e = br.bits(lenExtra[li]);
                        if (e < 0) return false;
                        len += e;
                    }
                    int dsym = dist.decode(br);
                    if (dsym < 0 || dsym >= 30) return false;
                    int distv = distBase[dsym];
                    if (distExtra[dsym]) {
                        int e = br.bits(distExtra[dsym]);
                        if (e < 0) return false;
                        distv += e;
                    }
                    if ((size_t)distv > out.size()) return false;
                    if (out.size() + (size_t)len > maxOut) return false;
                    size_t from = out.size() - (size_t)distv;
                    for (int k = 0; k < len; ++k) out.push_back(out[from + (size_t)k]);
                }
            }
        } else {
            return false;
        }
        if (bfinal) break;
    }
    return true;
}
// zlib (RFC1950) or raw deflate, auto-detected.
bool inflateZlibOrRaw(const uint8_t* d, size_t n, std::vector<uint8_t>& out) {
    if (n >= 2 && (d[0] & 0x0F) == 8 && (((unsigned)d[0] << 8) + d[1]) % 31 == 0) {
        if (d[1] & 0x20) return false;  // preset dictionary
        return inflateRaw(d + 2, n - 2, out);
    }
    return inflateRaw(d, n, out);
}
bool inflateGzip(const uint8_t* d, size_t n, std::vector<uint8_t>& out) {
    if (n < 18 || d[0] != 0x1F || d[1] != 0x8B || d[2] != 8) return false;
    uint8_t flg = d[3];
    size_t p = 10;
    if (flg & 0x04) {  // FEXTRA
        if (p + 2 > n) return false;
        p += 2 + (size_t)(d[p] | (d[p + 1] << 8));
    }
    if (flg & 0x08) { while (p < n && d[p]) ++p; ++p; }  // FNAME
    if (flg & 0x10) { while (p < n && d[p]) ++p; ++p; }  // FCOMMENT
    if (flg & 0x02) p += 2;                               // FHCRC
    if (p >= n) return false;
    if (!inflateRaw(d + p, n - p, out)) return false;
    // Verify CRC32/ISIZE trailer when present (last 8 bytes of member).
    if (n >= 8) {
        uint32_t wantCrc = (uint32_t)d[n - 8] | ((uint32_t)d[n - 7] << 8) |
                           ((uint32_t)d[n - 6] << 16) | ((uint32_t)d[n - 5] << 24);
        uint32_t wantSize = (uint32_t)d[n - 4] | ((uint32_t)d[n - 3] << 8) |
                            ((uint32_t)d[n - 2] << 16) | ((uint32_t)d[n - 1] << 24);
        if (wantSize == (uint32_t)out.size() && wantCrc != crc32Of(out.data(), out.size()))
            return false;
    }
    return true;
}

// ---------------------------------------------------------------- geometry
struct Pt { double x = 0, y = 0; };
Pt operator+(Pt a, Pt b) { return {a.x + b.x, a.y + b.y}; }
Pt operator-(Pt a, Pt b) { return {a.x - b.x, a.y - b.y}; }
Pt operator*(Pt a, double s) { return {a.x * s, a.y * s}; }
double ptLen(Pt a) { return std::sqrt(a.x * a.x + a.y * a.y); }
Pt ptNorm(Pt a) { double l = ptLen(a); return l > 1e-12 ? a * (1.0 / l) : Pt{0, 0}; }

struct Mat {  // x' = a*x + c*y + e ; y' = b*x + d*y + f
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    Pt apply(Pt p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
    double det() const { return a * d - b * c; }
    double scaleFactor() const { return std::sqrt(std::fabs(det())); }
};
Mat matMul(const Mat& m, const Mat& n) {  // apply n first, then m
    Mat r;
    r.a = m.a * n.a + m.c * n.b;  r.b = m.b * n.a + m.d * n.b;
    r.c = m.a * n.c + m.c * n.d;  r.d = m.b * n.c + m.d * n.d;
    r.e = m.a * n.e + m.c * n.f + m.e;
    r.f = m.b * n.e + m.d * n.f + m.f;
    return r;
}
bool matInv(const Mat& m, Mat& out) {
    double dt = m.det();
    if (std::fabs(dt) < 1e-18) return false;
    out.a = m.d / dt;  out.b = -m.b / dt; out.c = -m.c / dt; out.d = m.a / dt;
    out.e = (m.c * m.f - m.d * m.e) / dt;
    out.f = (m.b * m.e - m.a * m.f) / dt;
    return true;
}
Mat matTranslate(double x, double y) { Mat m; m.e = x; m.f = y; return m; }
Mat matScale(double x, double y) { Mat m; m.a = x; m.d = y; return m; }
Mat matRotateDeg(double deg) {
    double r = deg * kPi / 180.0, cs = std::cos(r), sn = std::sin(r);
    Mat m; m.a = cs; m.b = sn; m.c = -sn; m.d = cs; return m;
}

struct Color { double r = 0, g = 0, b = 0, a = 1; };  // straight alpha, 0..1

struct GradientDef {
    bool radial = false;
    bool userSpace = false;               // false = objectBoundingBox
    double x1 = 0, y1 = 0, x2 = 1, y2 = 0;          // linear
    double cx = 0.5, cy = 0.5, r = 0.5, fx = 0.5, fy = 0.5;  // radial
    int spread = 0;                       // 0 pad, 1 reflect, 2 repeat
    bool extend0 = true, extend1 = true;  // PDF shading Extend
    Mat transform;                        // gradientTransform
    std::vector<std::pair<double, Color>> stops;
};
struct XmlNode;  // fwd (SVG pattern reference)
struct TileImage {  // straight-alpha RGBA tile for pattern fills
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};
struct PaintSpec {
    enum Kind { None, Solid, Gradient, Pattern } kind = None;
    Color color;
    std::shared_ptr<GradientDef> grad;
    const XmlNode* patternNode = nullptr;  // SVG <pattern> (kind == Pattern)
};
struct Paint {  // resolved against a CTM + bbox, ready to sample in device px
    PaintSpec::Kind kind = PaintSpec::None;
    Color color;
    std::shared_ptr<GradientDef> grad;
    Mat devToGrad;
    // Pattern fill: tile sampled with wraparound; devToTile maps device px
    // to tile px. useTint: tile alpha modulates `color` (uncolored pattern).
    std::shared_ptr<TileImage> tile;
    Mat devToTile;
    bool useTint = false;
    bool tileClamp = false;  // clamp instead of wrap (function shading)
    Color at(double dx, double dy) const {
        if (kind == PaintSpec::Solid) return color;
        if (kind == PaintSpec::Pattern && tile && tile->w > 0 && tile->h > 0) {
            Pt t = devToTile.apply({dx, dy});
            long tx = (long)std::floor(t.x), ty = (long)std::floor(t.y);
            int ix, iy;
            if (tileClamp) {
                ix = (int)std::min<long>(tile->w - 1, std::max<long>(0, tx));
                iy = (int)std::min<long>(tile->h - 1, std::max<long>(0, ty));
            } else {
                ix = (int)(((tx % tile->w) + tile->w) % tile->w);
                iy = (int)(((ty % tile->h) + tile->h) % tile->h);
            }
            const uint8_t* px = &tile->rgba[((size_t)iy * tile->w + ix) * 4];
            if (useTint)
                return Color{color.r, color.g, color.b, color.a * px[3] / 255.0};
            return Color{px[0] / 255.0, px[1] / 255.0, px[2] / 255.0, px[3] / 255.0};
        }
        if (kind != PaintSpec::Gradient || !grad || grad->stops.empty()) return Color{0, 0, 0, 0};
        Pt p = devToGrad.apply({dx, dy});
        double t;
        if (!grad->radial) {
            double vx = grad->x2 - grad->x1, vy = grad->y2 - grad->y1;
            double len2 = vx * vx + vy * vy;
            t = len2 > 1e-18 ? ((p.x - grad->x1) * vx + (p.y - grad->y1) * vy) / len2 : 0;
        } else {
            // Solve |p - (f + t*(c-f))| = t*r for t (focal point model).
            double fx = grad->fx, fy = grad->fy;
            double dcx = grad->cx - fx, dcy = grad->cy - fy;
            double px = p.x - fx, py = p.y - fy;
            double A = dcx * dcx + dcy * dcy - grad->r * grad->r;
            double B = -2.0 * (px * dcx + py * dcy);
            double C = px * px + py * py;
            if (std::fabs(A) < 1e-18) {
                t = std::fabs(B) > 1e-18 ? -C / B : 0;
            } else {
                double disc = B * B - 4 * A * C;
                if (disc < 0) t = 1;
                else {
                    double sq = std::sqrt(disc);
                    double t1 = (-B + sq) / (2 * A), t2 = (-B - sq) / (2 * A);
                    t = std::max(t1, t2);
                }
            }
        }
        if (grad->spread == 0) {
            if (t < 0 && !grad->extend0) return Color{0, 0, 0, 0};
            if (t > 1 && !grad->extend1) return Color{0, 0, 0, 0};
        }
        if (grad->spread == 1) {  // reflect
            t = std::fmod(std::fabs(t), 2.0);
            if (t > 1) t = 2 - t;
        } else if (grad->spread == 2) {  // repeat
            t = t - std::floor(t);
        } else {
            t = clampd(t, 0, 1);
        }
        const auto& st = grad->stops;
        if (t <= st.front().first) return st.front().second;
        if (t >= st.back().first) return st.back().second;
        for (size_t i = 1; i < st.size(); ++i) {
            if (t <= st[i].first) {
                double o0 = st[i - 1].first, o1 = st[i].first;
                double f = o1 > o0 ? (t - o0) / (o1 - o0) : 0;
                const Color& c0 = st[i - 1].second;
                const Color& c1 = st[i].second;
                // interpolate in premultiplied space
                double a = c0.a + (c1.a - c0.a) * f;
                if (a < 1e-9) return Color{0, 0, 0, 0};
                return Color{(c0.r * c0.a + (c1.r * c1.a - c0.r * c0.a) * f) / a,
                             (c0.g * c0.a + (c1.g * c1.a - c0.g * c0.a) * f) / a,
                             (c0.b * c0.a + (c1.b * c1.a - c0.b * c0.a) * f) / a, a};
            }
        }
        return st.back().second;
    }
};
// bboxUser is the shape bbox in the user space `ctm` maps from.
Paint resolvePaint(const PaintSpec& spec, const Mat& ctm,
                   double bx, double by, double bw, double bh) {
    Paint p;
    p.kind = spec.kind;
    p.color = spec.color;
    p.grad = spec.grad;
    if (spec.kind == PaintSpec::Gradient && spec.grad) {
        Mat invCtm, invGt;
        if (!matInv(ctm, invCtm) || !matInv(spec.grad->transform, invGt)) {
            p.kind = PaintSpec::Solid;
            p.color = spec.grad->stops.empty() ? Color{0, 0, 0, 0} : spec.grad->stops[0].second;
            return p;
        }
        Mat norm;  // user -> objectBoundingBox unit square
        if (!spec.grad->userSpace) {
            double w = bw != 0 ? bw : 1, h = bh != 0 ? bh : 1;
            norm = matMul(matScale(1.0 / w, 1.0 / h), matTranslate(-bx, -by));
        }
        p.devToGrad = matMul(invGt, matMul(norm, invCtm));
    }
    return p;
}

struct SubPath { std::vector<Pt> pts; bool closed = false; };
struct Path { std::vector<SubPath> subs; bool empty() const { return subs.empty(); } };

// Path builder: user-space input, device-space (supersampled) output.
struct PathBuilder {
    Mat ctm;
    double tol = 0.25;  // flattening tolerance in device px
    Path path;
    Pt cur{0, 0}, start{0, 0};
    bool hasCur = false;
    double userTol() const {
        double s = ctm.scaleFactor();
        return s > 1e-9 ? tol / s : tol;
    }
    void moveTo(Pt p) {
        path.subs.push_back(SubPath());
        path.subs.back().pts.push_back(ctm.apply(p));
        cur = start = p; hasCur = true;
    }
    void ensureSub() { if (path.subs.empty() || !hasCur) moveTo(cur); }
    void lineTo(Pt p) {
        ensureSub();
        path.subs.back().pts.push_back(ctm.apply(p));
        cur = p;
    }
    void closePath() {
        if (!path.subs.empty()) path.subs.back().closed = true;
        cur = start;
    }
    void flattenCubic(Pt p0, Pt p1, Pt p2, Pt p3, int depth) {
        double t = userTol();
        auto dist = [](Pt p, Pt a, Pt b) {
            Pt ab = b - a; double l = ptLen(ab);
            if (l < 1e-12) return ptLen(p - a);
            return std::fabs((p.x - a.x) * ab.y - (p.y - a.y) * ab.x) / l;
        };
        if (depth > 24 || (dist(p1, p0, p3) < t && dist(p2, p0, p3) < t)) {
            path.subs.back().pts.push_back(ctm.apply(p3));
            return;
        }
        Pt m01 = (p0 + p1) * 0.5, m12 = (p1 + p2) * 0.5, m23 = (p2 + p3) * 0.5;
        Pt m012 = (m01 + m12) * 0.5, m123 = (m12 + m23) * 0.5;
        Pt mid = (m012 + m123) * 0.5;
        flattenCubic(p0, m01, m012, mid, depth + 1);
        flattenCubic(mid, m123, m23, p3, depth + 1);
    }
    void cubicTo(Pt p1, Pt p2, Pt p3) {
        ensureSub();
        flattenCubic(cur, p1, p2, p3, 0);
        cur = p3;
    }
    void quadTo(Pt p1, Pt p2) {
        Pt c1 = cur + (p1 - cur) * (2.0 / 3.0);
        Pt c2 = p2 + (p1 - p2) * (2.0 / 3.0);
        cubicTo(c1, c2, p2);
    }
    // SVG elliptical arc, endpoint parameterization.
    void arcTo(double rx, double ry, double rotDeg, bool largeArc, bool sweep, Pt end) {
        ensureSub();
        Pt from = cur;
        rx = std::fabs(rx); ry = std::fabs(ry);
        if (rx < 1e-12 || ry < 1e-12 || (from.x == end.x && from.y == end.y)) { lineTo(end); return; }
        double phi = rotDeg * kPi / 180.0;
        double cphi = std::cos(phi), sphi = std::sin(phi);
        Pt d = (from - end) * 0.5;
        double x1p = cphi * d.x + sphi * d.y;
        double y1p = -sphi * d.x + cphi * d.y;
        double lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
        if (lam > 1) { double s = std::sqrt(lam); rx *= s; ry *= s; }
        double num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
        double den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
        double co = den > 0 ? std::sqrt(std::max(0.0, num / den)) : 0;
        if (largeArc == sweep) co = -co;
        double cxp = co * rx * y1p / ry;
        double cyp = -co * ry * x1p / rx;
        Pt center{cphi * cxp - sphi * cyp + (from.x + end.x) / 2,
                  sphi * cxp + cphi * cyp + (from.y + end.y) / 2};
        auto angle = [](double ux, double uy, double vx, double vy) {
            double dot = ux * vx + uy * vy;
            double len = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
            double a = std::acos(clampd(len > 0 ? dot / len : 1, -1, 1));
            if (ux * vy - uy * vx < 0) a = -a;
            return a;
        };
        double th1 = angle(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry);
        double dth = angle((x1p - cxp) / rx, (y1p - cyp) / ry,
                           (-x1p - cxp) / rx, (-y1p - cyp) / ry);
        if (!sweep && dth > 0) dth -= 2 * kPi;
        if (sweep && dth < 0) dth += 2 * kPi;
        int segs = std::max(1, (int)std::ceil(std::fabs(dth) / (kPi / 2)));
        double step = dth / segs;
        double k = 4.0 / 3.0 * std::tan(step / 4);
        auto pointAt = [&](double th) {
            double ex = rx * std::cos(th), ey = ry * std::sin(th);
            return Pt{cphi * ex - sphi * ey + center.x, sphi * ex + cphi * ey + center.y};
        };
        auto derivAt = [&](double th) {
            double ex = -rx * std::sin(th), ey = ry * std::cos(th);
            return Pt{cphi * ex - sphi * ey, sphi * ex + cphi * ey};
        };
        double th = th1;
        Pt p0 = from;
        for (int i = 0; i < segs; ++i) {
            double th2 = th + step;
            Pt p3 = (i == segs - 1) ? end : pointAt(th2);
            Pt p1 = p0 + derivAt(th) * k;
            Pt p2 = p3 - derivAt(th2) * k;
            flattenCubic(p0, p1, p2, p3, 0);
            p0 = p3; th = th2;
        }
        cur = end;
    }
    void rect(Pt p, double w, double h) {
        moveTo(p);
        lineTo({p.x + w, p.y});
        lineTo({p.x + w, p.y + h});
        lineTo({p.x, p.y + h});
        closePath();
    }
};

// ---------------------------------------------------------------- canvas
struct Canvas {
    int W = 0, H = 0, SS = 4;          // output size + supersample factor
    std::vector<uint8_t> px;           // premultiplied BGRA at SS resolution
    std::vector<uint8_t> clip;         // SS-res alpha mask, empty = no clip
    void init(int w, int h, bool whiteBg) {
        W = w; H = h;
        long long total = (long long)w * h;
        SS = total > (16LL << 20) ? 1 : total > (4LL << 20) ? 2 : 4;
        px.assign((size_t)W * SS * H * SS * 4, 0);
        clip.clear();
        if (whiteBg)
            for (size_t i = 0; i < px.size(); i += 4) px[i] = px[i + 1] = px[i + 2] = px[i + 3] = 255;
    }
    int sw() const { return W * SS; }
    int sh() const { return H * SS; }
    void blendPx(int x, int y, const Color& c, double alphaScale) {
        double a = c.a * alphaScale;
        if (a <= 0) return;
        if (a > 1) a = 1;
        size_t idx = ((size_t)y * sw() + x) * 4;
        if (!clip.empty()) {
            a *= clip[(size_t)y * sw() + x] / 255.0;
            if (a <= 0) return;
        }
        double inv = 1 - a;
        px[idx + 0] = (uint8_t)std::lround(c.b * a * 255 + px[idx + 0] * inv);
        px[idx + 1] = (uint8_t)std::lround(c.g * a * 255 + px[idx + 1] * inv);
        px[idx + 2] = (uint8_t)std::lround(c.r * a * 255 + px[idx + 2] * inv);
        px[idx + 3] = (uint8_t)std::lround(a * 255 + px[idx + 3] * inv);
    }
    // Scanline fill. evenOdd=false -> nonzero winding.
    void fillPath(const Path& path, const Paint& paint, bool evenOdd, double alphaScale) {
        if (paint.kind == PaintSpec::None || alphaScale <= 0) return;
        struct Edge { double x1, y1, x2, y2; int dir; };
        std::vector<Edge> edges;
        double minY = 1e30, maxY = -1e30;
        for (const SubPath& sp : path.subs) {
            size_t m = sp.pts.size();
            if (m < 2) continue;
            for (size_t i = 0; i < m; ++i) {
                Pt p1 = sp.pts[i], p2 = sp.pts[(i + 1) % m];
                if (p1.y == p2.y) continue;
                edges.push_back({p1.x, p1.y, p2.x, p2.y, p2.y > p1.y ? 1 : -1});
                minY = std::min({minY, p1.y, p2.y});
                maxY = std::max({maxY, p1.y, p2.y});
            }
        }
        if (edges.empty()) return;
        int y0 = std::max(0, (int)std::floor(minY));
        int y1 = std::min(sh() - 1, (int)std::ceil(maxY));
        std::vector<std::pair<double, int>> hits;
        for (int y = y0; y <= y1; ++y) {
            double yc = y + 0.5;
            hits.clear();
            for (const Edge& e : edges) {
                double lo = std::min(e.y1, e.y2), hi = std::max(e.y1, e.y2);
                if (yc < lo || yc >= hi) continue;
                double x = e.x1 + (yc - e.y1) * (e.x2 - e.x1) / (e.y2 - e.y1);
                hits.push_back({x, e.dir});
            }
            if (hits.size() < 2) continue;
            std::sort(hits.begin(), hits.end(),
                      [](const std::pair<double, int>& a, const std::pair<double, int>& b) { return a.first < b.first; });
            int winding = 0;
            bool inside = false;
            for (size_t i = 0; i + 1 < hits.size(); ++i) {
                if (evenOdd) inside = !inside;
                else { winding += hits[i].second; inside = winding != 0; }
                if (!inside) continue;
                double xa = hits[i].first, xb = hits[i + 1].first;
                int xs = std::max(0, (int)std::ceil(xa - 0.5));
                int xe = std::min(sw() - 1, (int)std::ceil(xb - 0.5) - 1);
                for (int x = xs; x <= xe; ++x)
                    blendPx(x, y, paint.at(x + 0.5, y + 0.5), alphaScale);
            }
        }
    }
    // Intersect current clip with path coverage (binary at SS res).
    void intersectClip(const Path& path, bool evenOdd) {
        if (clip.empty()) clip.assign((size_t)sw() * sh(), 255);
        std::vector<uint8_t> mask((size_t)sw() * sh(), 0);
        Canvas tmp;
        tmp.W = W; tmp.H = H; tmp.SS = SS;
        tmp.px.assign(px.size(), 0);
        Paint white; white.kind = PaintSpec::Solid; white.color = Color{1, 1, 1, 1};
        tmp.fillPath(path, white, evenOdd, 1.0);
        for (size_t i = 0; i < mask.size(); ++i)
            clip[i] = (uint8_t)((unsigned)clip[i] * tmp.px[i * 4 + 3] / 255);
    }
    // Draw an RGBA image (straight alpha) mapped from unit square by `mat`
    // (unit square -> SS device px), nearest-neighbor.
    void drawImage(const uint8_t* rgba, int iw, int ih, const Mat& mat, double alphaScale) {
        Mat inv;
        if (!matInv(mat, inv) || iw <= 0 || ih <= 0) return;
        Pt corners[4] = {mat.apply({0, 0}), mat.apply({1, 0}), mat.apply({1, 1}), mat.apply({0, 1})};
        double minX = 1e30, maxX = -1e30, minY = 1e30, maxY = -1e30;
        for (Pt c : corners) {
            minX = std::min(minX, c.x); maxX = std::max(maxX, c.x);
            minY = std::min(minY, c.y); maxY = std::max(maxY, c.y);
        }
        int x0 = std::max(0, (int)std::floor(minX)), x1 = std::min(sw() - 1, (int)std::ceil(maxX));
        int y0 = std::max(0, (int)std::floor(minY)), y1 = std::min(sh() - 1, (int)std::ceil(maxY));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                Pt uv = inv.apply({x + 0.5, y + 0.5});
                if (uv.x < 0 || uv.x >= 1 || uv.y < 0 || uv.y >= 1) continue;
                int sx = std::min(iw - 1, (int)(uv.x * iw));
                int sy = std::min(ih - 1, (int)(uv.y * ih));
                const uint8_t* s = rgba + ((size_t)sy * iw + sx) * 4;
                blendPx(x, y, Color{s[0] / 255.0, s[1] / 255.0, s[2] / 255.0, s[3] / 255.0}, alphaScale);
            }
        }
    }
    // Composite another canvas (same W/H/SS, premultiplied) over this one.
    void compositeFrom(const Canvas& src, double alphaScale) {
        if (src.px.size() != px.size() || alphaScale <= 0) return;
        for (size_t i = 0; i < px.size(); i += 4) {
            double k = alphaScale;
            if (!clip.empty()) k *= clip[i / 4] / 255.0;
            double sa = src.px[i + 3] / 255.0 * k;
            if (sa <= 0) continue;
            double inv = 1 - sa;
            for (int c = 0; c < 3; ++c)
                px[i + c] = (uint8_t)std::lround(src.px[i + c] * k + px[i + c] * inv);
            px[i + 3] = (uint8_t)std::lround(sa * 255 + px[i + 3] * inv);
        }
    }
    void finish(StarRasterImage& out) const {
        out.width = W; out.height = H;
        out.bgra.assign((size_t)W * H * 4, 0);
        int n = SS * SS;
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                long sum[4] = {0, 0, 0, 0};
                for (int sy = 0; sy < SS; ++sy)
                    for (int sx = 0; sx < SS; ++sx) {
                        size_t idx = ((size_t)(y * SS + sy) * sw() + (x * SS + sx)) * 4;
                        for (int c = 0; c < 4; ++c) sum[c] += px[idx + c];
                    }
                size_t o = ((size_t)y * W + x) * 4;
                double a = (double)sum[3] / n;  // premultiplied alpha 0..255
                out.bgra[o + 3] = (uint8_t)std::lround(a);
                if (a > 0.5) {
                    for (int c = 0; c < 3; ++c)
                        out.bgra[o + c] = (uint8_t)clampd(std::lround(sum[c] / n * 255.0 / a), 0, 255);
                }
            }
        }
    }
};

// Stroke -> outline polygon(s), all in device px.
enum LineCap { CapButt = 0, CapRound = 1, CapSquare = 2 };
enum LineJoin { JoinMiter = 0, JoinRound = 1, JoinBevel = 2 };

void appendArcPts(std::vector<Pt>& pts, Pt center, double r, double a0, double a1,
                  int forceSign = 0) {
    double sweep = a1 - a0;
    while (sweep > kPi) sweep -= 2 * kPi;
    while (sweep < -kPi) sweep += 2 * kPi;
    if (forceSign < 0 && sweep > 0) sweep -= 2 * kPi;
    if (forceSign > 0 && sweep < 0) sweep += 2 * kPi;
    int segs = std::max(2, (int)std::ceil(std::fabs(sweep) / (kPi / 12)));
    for (int i = 1; i < segs; ++i) {
        double a = a0 + sweep * i / segs;
        pts.push_back({center.x + r * std::cos(a), center.y + r * std::sin(a)});
    }
}
// One side (sign=+1 left of travel, -1 right) of an open polyline outline.
std::vector<Pt> strokeSide(const std::vector<Pt>& pts, double hw, double sign,
                           int join, double miterLimit) {
    std::vector<Pt> out;
    size_t m = pts.size();
    auto dirAt = [&](size_t i) {  // direction of segment i (pts[i]->pts[i+1])
        return ptNorm(pts[i + 1] - pts[i]);
    };
    for (size_t i = 0; i < m; ++i) {
        if (i == 0) {
            Pt d = dirAt(0), n{-d.y * sign, d.x * sign};
            out.push_back(pts[0] + n * hw);
            continue;
        }
        if (i == m - 1) {
            Pt d = dirAt(m - 2), n{-d.y * sign, d.x * sign};
            out.push_back(pts[i] + n * hw);
            continue;
        }
        Pt d1 = dirAt(i - 1), d2 = dirAt(i);
        Pt n1{-d1.y * sign, d1.x * sign}, n2{-d2.y * sign, d2.x * sign};
        double cross = d1.x * d2.y - d1.y * d2.x;
        bool outer = (cross * sign) < 0;  // turning away from this side
        Pt p = pts[i];
        if (!outer) {
            Pt mid = ptNorm(n1 + n2);
            if (ptLen(mid) < 1e-9) { out.push_back(p + n1 * hw); continue; }
            double denom = mid.x * n1.x + mid.y * n1.y;
            double len = denom > 1e-9 ? hw / denom : hw;
            len = std::min(len, hw * 4);
            out.push_back(p + mid * len);
        } else if (join == JoinRound) {
            out.push_back(p + n1 * hw);
            appendArcPts(out, p, hw, std::atan2(n1.y, n1.x), std::atan2(n2.y, n2.x));
            out.push_back(p + n2 * hw);
        } else if (join == JoinBevel) {
            out.push_back(p + n1 * hw);
            out.push_back(p + n2 * hw);
        } else {  // miter
            Pt mid = ptNorm(n1 + n2);
            double denom = mid.x * n1.x + mid.y * n1.y;
            double len = denom > 1e-9 ? hw / denom : 1e30;
            if (len > miterLimit * hw || ptLen(mid) < 1e-9) {
                out.push_back(p + n1 * hw);
                out.push_back(p + n2 * hw);
            } else {
                out.push_back(p + mid * len);
            }
        }
    }
    return out;
}
Path strokeOutline(const Path& path, double width, int cap, int join,
                   double miterLimit, const std::vector<double>& dash, double dashOffset) {
    Path result;
    double hw = std::max(0.0, width / 2);
    if (hw <= 0) return result;
    // Split into dash runs first (open polylines, device units).
    std::vector<std::vector<Pt>> runs;
    std::vector<bool> runClosed;
    bool hasDash = false;
    double dashTotal = 0;
    for (double v : dash) { if (v > 0) hasDash = true; dashTotal += std::max(0.0, v); }
    if (dashTotal <= 0) hasDash = false;
    for (const SubPath& sp : path.subs) {
        std::vector<Pt> pts;
        for (Pt p : sp.pts)
            if (pts.empty() || ptLen(p - pts.back()) > 1e-9) pts.push_back(p);
        if (sp.closed && pts.size() > 1 && ptLen(pts.front() - pts.back()) <= 1e-9) pts.pop_back();
        if (pts.empty()) continue;
        if (pts.size() == 1) {
            if (cap == CapRound) {
                SubPath disc; disc.closed = true;
                for (int i = 0; i < 24; ++i) {
                    double a = i * 2 * kPi / 24;
                    disc.pts.push_back({pts[0].x + hw * std::cos(a), pts[0].y + hw * std::sin(a)});
                }
                result.subs.push_back(disc);
            } else if (cap == CapSquare) {
                SubPath sq; sq.closed = true;
                sq.pts = {{pts[0].x - hw, pts[0].y - hw}, {pts[0].x + hw, pts[0].y - hw},
                          {pts[0].x + hw, pts[0].y + hw}, {pts[0].x - hw, pts[0].y + hw}};
                result.subs.push_back(sq);
            }
            continue;
        }
        if (!hasDash) {
            runs.push_back(pts);
            runClosed.push_back(sp.closed);
            continue;
        }
        // Walk segments (closing segment included for closed subpaths).
        std::vector<Pt> walk = pts;
        if (sp.closed) walk.push_back(pts[0]);
        double phase = std::fmod(dashOffset, dashTotal);
        if (phase < 0) phase += dashTotal;
        size_t di = 0;
        while (phase >= std::max(0.0, dash[di % dash.size()])) {
            phase -= std::max(0.0, dash[di % dash.size()]);
            ++di;
            if (di > dash.size() * 2 + 2) break;
        }
        bool on = (di % 2) == 0;
        double remain = std::max(0.0, dash[di % dash.size()]) - phase;
        std::vector<Pt> cur;
        if (on) cur.push_back(walk[0]);
        for (size_t i = 0; i + 1 < walk.size(); ++i) {
            Pt a = walk[i], b = walk[i + 1];
            double segLen = ptLen(b - a);
            double done = 0;
            while (done < segLen - 1e-12) {
                double step = std::min(remain, segLen - done);
                done += step; remain -= step;
                Pt p = a + (b - a) * (segLen > 0 ? done / segLen : 0);
                if (on) cur.push_back(p);
                if (remain <= 1e-12) {
                    if (on && cur.size() > 1) { runs.push_back(cur); runClosed.push_back(false); }
                    cur.clear();
                    ++di;
                    on = (di % 2) == 0;
                    remain = std::max(0.0, dash[di % dash.size()]);
                    if (on) cur.push_back(p);
                    if (remain <= 0) { /* zero-length dash element: flip again */ 
                        ++di; on = (di % 2) == 0; remain = std::max(0.0, dash[di % dash.size()]);
                        if (on && cur.empty()) cur.push_back(p);
                    }
                }
            }
        }
        if (on && cur.size() > 1) { runs.push_back(cur); runClosed.push_back(false); }
    }
    for (size_t ri = 0; ri < runs.size(); ++ri) {
        const std::vector<Pt>& pts = runs[ri];
        if (pts.size() < 2) continue;
        if (runClosed[ri]) {
            // Ring: outer loop + inner loop (opposite winding), nonzero fill.
            auto ring = [&](double sign) {
                std::vector<Pt> out;
                size_t m = pts.size();
                for (size_t i = 0; i < m; ++i) {
                    Pt prev = pts[(i + m - 1) % m], p = pts[i], next = pts[(i + 1) % m];
                    Pt d1 = ptNorm(p - prev), d2 = ptNorm(next - p);
                    Pt n1{-d1.y * sign, d1.x * sign}, n2{-d2.y * sign, d2.x * sign};
                    double cross = d1.x * d2.y - d1.y * d2.x;
                    bool outer = (cross * sign) < 0;
                    if (!outer) {
                        Pt mid = ptNorm(n1 + n2);
                        double denom = mid.x * n1.x + mid.y * n1.y;
                        double len = denom > 1e-9 ? std::min(hw / denom, hw * 4) : hw;
                        out.push_back(p + mid * len);
                    } else if (join == JoinRound) {
                        out.push_back(p + n1 * hw);
                        appendArcPts(out, p, hw, std::atan2(n1.y, n1.x), std::atan2(n2.y, n2.x));
                        out.push_back(p + n2 * hw);
                    } else if (join == JoinBevel) {
                        out.push_back(p + n1 * hw);
                        out.push_back(p + n2 * hw);
                    } else {
                        Pt mid = ptNorm(n1 + n2);
                        double denom = mid.x * n1.x + mid.y * n1.y;
                        double len = denom > 1e-9 ? hw / denom : 1e30;
                        if (len > miterLimit * hw) {
                            out.push_back(p + n1 * hw);
                            out.push_back(p + n2 * hw);
                        } else out.push_back(p + mid * len);
                    }
                }
                return out;
            };
            SubPath outer; outer.closed = true; outer.pts = ring(+1);
            SubPath inner; inner.closed = true; inner.pts = ring(-1);
            std::reverse(inner.pts.begin(), inner.pts.end());
            result.subs.push_back(outer);
            result.subs.push_back(inner);
            continue;
        }
        std::vector<Pt> left = strokeSide(pts, hw, +1, join, miterLimit);
        std::vector<Pt> right = strokeSide(pts, hw, -1, join, miterLimit);
        SubPath sp; sp.closed = true;
        Pt dStart = ptNorm(pts[1] - pts[0]);
        Pt dEnd = ptNorm(pts.back() - pts[pts.size() - 2]);
        if (cap == CapSquare) {
            Pt ext = pts[0] - dStart * hw;
            Pt n{-dStart.y, dStart.x};
            sp.pts.push_back(ext + n * hw);
            sp.pts.push_back(ext - n * hw);
            // left/right start points replaced by extended corners: emit
            // polygon as ext-left, left[1..], end, right reversed, ext-right
            SubPath sq; sq.closed = true;
            sq.pts.push_back(ext + n * hw);
            for (size_t i = 1; i < left.size(); ++i) sq.pts.push_back(left[i]);
            Pt extE = pts.back() + dEnd * hw;
            Pt nE{-dEnd.y, dEnd.x};
            sq.pts.push_back(extE + nE * hw);
            sq.pts.push_back(extE - nE * hw);
            for (size_t i = right.size() - 1; i-- > 1;) sq.pts.push_back(right[i]);
            sq.pts.push_back(ext - n * hw);
            result.subs.push_back(sq);
            continue;
        }
        for (Pt p : left) sp.pts.push_back(p);
        if (cap == CapRound) {
            Pt nE{-dEnd.y, dEnd.x};
            appendArcPts(sp.pts, pts.back(), hw,
                         std::atan2(nE.y, nE.x), std::atan2(-nE.y, -nE.x), -1);
        }
        for (size_t i = right.size(); i-- > 0;) sp.pts.push_back(right[i]);
        if (cap == CapRound) {
            Pt nS{-dStart.y, dStart.x};
            appendArcPts(sp.pts, pts[0], hw,
                         std::atan2(-nS.y, -nS.x), std::atan2(nS.y, nS.x), -1);
        }
        result.subs.push_back(sp);
    }
    return result;
}
void strokePathOn(Canvas& cv, const Path& path, const Paint& paint, double width,
                  int cap, int join, double miterLimit,
                  const std::vector<double>& dash, double dashOffset, double alphaScale) {
    if (paint.kind == PaintSpec::None || width <= 0) return;
    Path outline = strokeOutline(path, width, cap, join, miterLimit, dash, dashOffset);
    cv.fillPath(outline, paint, false, alphaScale);
}

// ---------------------------------------------------------------- colors
bool parseColorName(const std::string& nameIn, Color& out) {
    static const std::map<std::string, uint32_t> names = {
        {"aliceblue",0xF0F8FF},{"antiquewhite",0xFAEBD7},{"aqua",0x00FFFF},{"aquamarine",0x7FFFD4},
        {"azure",0xF0FFFF},{"beige",0xF5F5DC},{"bisque",0xFFE4C4},{"black",0x000000},
        {"blanchedalmond",0xFFEBCD},{"blue",0x0000FF},{"blueviolet",0x8A2BE2},{"brown",0xA52A2A},
        {"burlywood",0xDEB887},{"cadetblue",0x5F9EA0},{"chartreuse",0x7FFF00},{"chocolate",0xD2691E},
        {"coral",0xFF7F50},{"cornflowerblue",0x6495ED},{"cornsilk",0xFFF8DC},{"crimson",0xDC143C},
        {"cyan",0x00FFFF},{"darkblue",0x00008B},{"darkcyan",0x008B8B},{"darkgoldenrod",0xB8860B},
        {"darkgray",0xA9A9A9},{"darkgrey",0xA9A9A9},{"darkgreen",0x006400},{"darkkhaki",0xBDB76B},
        {"darkmagenta",0x8B008B},{"darkolivegreen",0x556B2F},{"darkorange",0xFF8C00},{"darkorchid",0x9932CC},
        {"darkred",0x8B0000},{"darksalmon",0xE9967A},{"darkseagreen",0x8FBC8F},{"darkslateblue",0x483D8B},
        {"darkslategray",0x2F4F4F},{"darkslategrey",0x2F4F4F},{"darkturquoise",0x00CED1},{"darkviolet",0x9400D3},
        {"deeppink",0xFF1493},{"deepskyblue",0x00BFFF},{"dimgray",0x696969},{"dimgrey",0x696969},
        {"dodgerblue",0x1E90FF},{"firebrick",0xB22222},{"floralwhite",0xFFFAF0},{"forestgreen",0x228B22},
        {"fuchsia",0xFF00FF},{"gainsboro",0xDCDCDC},{"ghostwhite",0xF8F8FF},{"gold",0xFFD700},
        {"goldenrod",0xDAA520},{"gray",0x808080},{"grey",0x808080},{"green",0x008000},
        {"greenyellow",0xADFF2F},{"honeydew",0xF0FFF0},{"hotpink",0xFF69B4},{"indianred",0xCD5C5C},
        {"indigo",0x4B0082},{"ivory",0xFFFFF0},{"khaki",0xF0E68C},{"lavender",0xE6E6FA},
        {"lavenderblush",0xFFF0F5},{"lawngreen",0x7CFC00},{"lemonchiffon",0xFFFACD},{"lightblue",0xADD8E6},
        {"lightcoral",0xF08080},{"lightcyan",0xE0FFFF},{"lightgoldenrodyellow",0xFAFAD2},{"lightgray",0xD3D3D3},
        {"lightgrey",0xD3D3D3},{"lightgreen",0x90EE90},{"lightpink",0xFFB6C1},{"lightsalmon",0xFFA07A},
        {"lightseagreen",0x20B2AA},{"lightskyblue",0x87CEFA},{"lightslategray",0x778899},{"lightslategrey",0x778899},
        {"lightsteelblue",0xB0C4DE},{"lightyellow",0xFFFFE0},{"lime",0x00FF00},{"limegreen",0x32CD32},
        {"linen",0xFAF0E6},{"magenta",0xFF00FF},{"maroon",0x800000},{"mediumaquamarine",0x66CDAA},
        {"mediumblue",0x0000CD},{"mediumorchid",0xBA55D3},{"mediumpurple",0x9370DB},{"mediumseagreen",0x3CB371},
        {"mediumslateblue",0x7B68EE},{"mediumspringgreen",0x00FA9A},{"mediumturquoise",0x48D1CC},{"mediumvioletred",0xC71585},
        {"midnightblue",0x191970},{"mintcream",0xF5FFFA},{"mistyrose",0xFFE4E1},{"moccasin",0xFFE4B5},
        {"navajowhite",0xFFDEAD},{"navy",0x000080},{"oldlace",0xFDF5E6},{"olive",0x808000},
        {"olivedrab",0x6B8E23},{"orange",0xFFA500},{"orangered",0xFF4500},{"orchid",0xDA70D6},
        {"palegoldenrod",0xEEE8AA},{"palegreen",0x98FB98},{"paleturquoise",0xAFEEEE},{"palevioletred",0xDB7093},
        {"papayawhip",0xFFEFD5},{"peachpuff",0xFFDAB9},{"peru",0xCD853F},{"pink",0xFFC0CB},
        {"plum",0xDDA0DD},{"powderblue",0xB0E0E6},{"purple",0x800080},{"rebeccapurple",0x663399},
        {"red",0xFF0000},{"rosybrown",0xBC8F8F},{"royalblue",0x4169E1},{"saddlebrown",0x8B4513},
        {"salmon",0xFA8072},{"sandybrown",0xF4A460},{"seagreen",0x2E8B57},{"seashell",0xFFF5EE},
        {"sienna",0xA0522D},{"silver",0xC0C0C0},{"skyblue",0x87CEEB},{"slateblue",0x6A5ACD},
        {"slategray",0x708090},{"slategrey",0x708090},{"snow",0xFFFAFA},{"springgreen",0x00FF7F},
        {"steelblue",0x4682B4},{"tan",0xD2B48C},{"teal",0x008080},{"thistle",0xD8BFD8},
        {"tomato",0xFF6347},{"turquoise",0x40E0D0},{"violet",0xEE82EE},{"wheat",0xF5DEB3},
        {"white",0xFFFFFF},{"whitesmoke",0xF5F5F5},{"yellow",0xFFFF00},{"yellowgreen",0x9ACD32},
    };
    std::string name = lowerStr(trimStr(nameIn));
    if (name == "transparent") { out = Color{0, 0, 0, 0}; return true; }
    auto it = names.find(name);
    if (it == names.end()) return false;
    uint32_t v = it->second;
    out = Color{((v >> 16) & 255) / 255.0, ((v >> 8) & 255) / 255.0, (v & 255) / 255.0, 1};
    return true;
}
// CSS color: name, #rgb/#rgba/#rrggbb/#rrggbbaa, rgb()/rgba(), hsl()/hsla()
bool parseCssColor(const std::string& sIn, Color& out) {
    std::string s = trimStr(sIn);
    if (s.empty()) return false;
    if (s[0] == '#') {
        std::string h = s.substr(1);
        auto hv = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        for (char c : h) if (hv(c) < 0) return false;
        if (h.size() == 3 || h.size() == 4) {
            out.r = hv(h[0]) * 17 / 255.0; out.g = hv(h[1]) * 17 / 255.0; out.b = hv(h[2]) * 17 / 255.0;
            out.a = h.size() == 4 ? hv(h[3]) * 17 / 255.0 : 1;
            return true;
        }
        if (h.size() == 6 || h.size() == 8) {
            auto byte = [&](size_t i) { return (hv(h[i]) * 16 + hv(h[i + 1])) / 255.0; };
            out.r = byte(0); out.g = byte(2); out.b = byte(4);
            out.a = h.size() == 8 ? byte(6) : 1;
            return true;
        }
        return false;
    }
    std::string ls = lowerStr(s);
    if (startsWith(ls, "rgb(") || startsWith(ls, "rgba(") ||
        startsWith(ls, "hsl(") || startsWith(ls, "hsla(")) {
        bool hsl = ls[0] == 'h';
        size_t lp = s.find('('), rp = s.rfind(')');
        if (lp == std::string::npos || rp == std::string::npos) return false;
        std::string inner = s.substr(lp + 1, rp - lp - 1);
        // split on commas, spaces, slash
        std::vector<std::string> parts;
        std::string cur;
        for (char c : inner) {
            if (c == ',' || c == '/' || c == ' ' || c == '\t') {
                if (!cur.empty()) { parts.push_back(cur); cur.clear(); }
            } else cur += c;
        }
        if (!cur.empty()) parts.push_back(cur);
        if (parts.size() < 3) return false;
        auto comp = [](const std::string& p, double scale) {
            if (!p.empty() && p.back() == '%') return std::strtod(p.c_str(), nullptr) / 100.0;
            return std::strtod(p.c_str(), nullptr) / scale;
        };
        double alpha = parts.size() >= 4 ? comp(parts[3], 1) : 1;
        if (!hsl) {
            out = Color{clampd(comp(parts[0], 255), 0, 1), clampd(comp(parts[1], 255), 0, 1),
                        clampd(comp(parts[2], 255), 0, 1), clampd(alpha, 0, 1)};
            return true;
        }
        double h = std::fmod(std::strtod(parts[0].c_str(), nullptr), 360.0);
        if (h < 0) h += 360;
        double sat = clampd(comp(parts[1], 1), 0, 1);
        double lig = clampd(comp(parts[2], 1), 0, 1);
        double c = (1 - std::fabs(2 * lig - 1)) * sat;
        double x = c * (1 - std::fabs(std::fmod(h / 60, 2) - 1));
        double m = lig - c / 2;
        double r = 0, g = 0, b = 0;
        if (h < 60) { r = c; g = x; } else if (h < 120) { r = x; g = c; }
        else if (h < 180) { g = c; b = x; } else if (h < 240) { g = x; b = c; }
        else if (h < 300) { r = x; b = c; } else { r = c; b = x; }
        out = Color{r + m, g + m, b + m, clampd(alpha, 0, 1)};
        return true;
    }
    return parseColorName(s, out);
}

// ---------------------------------------------------------------- stroke font
// Tiny built-in vector font. Glyphs live on a 4-wide grid, baseline y=0,
// cap height y=6, descender y=-2. Encoded as strokes separated by ';', each
// point two digits: x (0..4), y+2 (0..9). Best-effort text rendering for
// SVG <text>, PDF Tj/TJ and EPS show; not a substitute for real font shaping.
const char* glyphStrokes(char c) {
    switch (c) {
        case ' ': return "";
        case '!': return "2428;2222";
        case '"': return "1618;3638";
        case '#': return "1218;3238;0444;0646";
        case '$': return "3818071534432202;2129";
        case '%': return "1827160718;0842;3443322334";
        case '&': return "28180725420244";
        case '\'': return "2628";
        case '(': return "3817151332";
        case ')': return "1837353330";
        case '*': return "2228;0347;0743";
        case '+': return "2327;0545";
        case ',': return "232211";
        case '-': return "0444";
        case '.': return "2222";
        case '/': return "0248";
        case '0': return "183847433120031718";
        case '1': return "172822;0242";
        case '2': return "07183847460242";
        case '3': return "0718384525;254543321203";
        case '4': return "380646;3238";
        case '5': return "480806364543321203";
        case '6': return "3718050312324345341403";
        case '7': return "084822";
        case '8': return "183847250718;25454332120325";
        case '9': return "1332454738180705163647";
        case ':': return "2525;2222";
        case ';': return "2525;232211";
        case '<': return "482542";
        case '=': return "0646;0444";
        case '>': return "082502";
        case '?': return "071838472524;2222";
        case '@': return "183847433120031718;3236353332";
        case 'A': return "024840;1444";
        case 'B': return "0208;0838473505;0535443202";
        case 'C': return "4738180703133243";
        case 'D': return "0208;083847433202";
        case 'E': return "48080242;0535";
        case 'F': return "480802;0535";
        case 'G': return "473818070313324345;2545";
        case 'H': return "0208;4248;0545";
        case 'I': return "0848;2822;0242";
        case 'J': return "484332120315";
        case 'K': return "0208;4805;2542";
        case 'L': return "080242";
        case 'M': return "0208254842";
        case 'N': return "02084248";
        case 'O': return "183847433120031718";
        case 'P': return "0208;0838473505";
        case 'Q': return "183847433120031718;3341";
        case 'R': return "0208;0838473505;2542";
        case 'S': return "3818071534432202";
        case 'T': return "0848;2822";
        case 'U': return "080312324348";
        case 'V': return "082248";
        case 'W': return "0812253248";
        case 'X': return "0842;4802";
        case 'Y': return "082548;2522";
        case 'Z': return "08480242";
        case '[': return "38181232";
        case '\\': return "0842";
        case ']': return "18383212";
        case '^': return "162836";
        case '_': return "0141";
        case '`': return "2826";
        case 'a': return "3616050313324346";
        case 'b': return "0208;023243453606";
        case 'c': return "45360503133243";
        case 'd': return "4248;421203051646";
        case 'e': return "044236160503123243";
        case 'f': return "222838;1545";
        case 'g': return "3616050313324346;46412001";
        case 'h': return "0208;05364542";
        case 'i': return "2622;2828";
        case 'j': return "46412001;4848";
        case 'k': return "0208;4605;2542";
        case 'l': return "2228";
        case 'm': return "0206;062622;264642";
        case 'n': return "0206;05364542";
        case 'o': return "361605031332434536";
        case 'p': return "0600;023243453606";
        case 'q': return "4640;421203051646";
        case 'r': return "0206;053645";
        case 's': return "4536161534432202";
        case 't': return "262332;1545";
        case 'u': return "060312324346;4642";
        case 'v': return "062248";
        case 'w': return "0612253246";
        case 'x': return "0642;4602";
        case 'y': return "062246;2210";
        case 'z': return "06460242";
        case '{': return "38271525151332";
        case '|': return "2228";
        case '}': return "18273525353330";
        case '~': return "04153445";
        default: return "071838472524;2222";  // '?'
    }
}
double glyphAdvanceUnits(char c) {  // in glyph grid units (cap height = 6)
    switch (c) {
        case ' ': return 3.0;
        case 'i': case 'j': case 'l': case '.': case ',': case ':': case ';':
        case '\'': case '!': case '|': return 2.6;
        case 'I': case '(': case ')': case '[': case ']': return 3.2;
        case 'm': case 'w': case 'M': case 'W': return 6.0;
        case 'f': case 'r': case 't': return 3.6;
        default: return 5.0;
    }
}
// Map a Unicode codepoint to drawable ASCII (possibly several chars).
std::string unicodeToAscii(uint32_t cp) {
    if (cp < 128) return std::string(1, (char)cp);
    if (cp >= 0xC0 && cp <= 0xC5) return "A";
    if (cp >= 0xE0 && cp <= 0xE5) return "a";
    if (cp >= 0xC8 && cp <= 0xCB) return "E";
    if (cp >= 0xE8 && cp <= 0xEB) return "e";
    if (cp >= 0xCC && cp <= 0xCF) return "I";
    if (cp >= 0xEC && cp <= 0xEF) return "i";
    if (cp >= 0xD2 && cp <= 0xD6) return "O";
    if (cp >= 0xF2 && cp <= 0xF6) return "o";
    if (cp >= 0xD9 && cp <= 0xDC) return "U";
    if (cp >= 0xF9 && cp <= 0xFC) return "u";
    switch (cp) {
        case 0xC6: return "AE"; case 0xE6: return "ae";
        case 0xC7: return "C";  case 0xE7: return "c";
        case 0xD0: return "D";  case 0xF0: return "d";
        case 0xD1: return "N";  case 0xF1: return "n";
        case 0xD8: return "O";  case 0xF8: return "o";
        case 0xDD: return "Y";  case 0xFD: case 0xFF: return "y";
        case 0xDE: return "Th"; case 0xFE: return "th";
        case 0xDF: return "ss";
        case 0x2018: case 0x2019: case 0x02BC: return "'";
        case 0x201C: case 0x201D: return "\"";
        case 0x2013: case 0x2014: case 0x2212: return "-";
        case 0x2026: return "...";
        case 0x2022: case 0x00B7: return ".";
        case 0x20AC: return "E"; case 0x00A3: return "L"; case 0x00A5: return "Y";
        case 0x00A9: return "(c)"; case 0x00AE: return "(r)"; case 0x2122: return "TM";
        case 0x00B0: return "o"; case 0x00B1: return "+/-";
        case 0x00D7: return "x"; case 0x00F7: return "/";
        case 0x00BC: return "1/4"; case 0x00BD: return "1/2"; case 0x00BE: return "3/4";
        case 0xFB01: return "fi"; case 0xFB02: return "fl";
        case 0x00A0: return " ";
        default: return "?";
    }
}
std::vector<uint32_t> utf8Decode(const std::string& s) {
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
// Width of a string in glyph units.
double textWidthUnits(const std::string& utf8) {
    double w = 0;
    for (uint32_t cp : utf8Decode(utf8))
        for (char c : unicodeToAscii(cp)) w += glyphAdvanceUnits(c);
    return w;
}
// Draw text. `mat` maps glyph space (x right in grid units, y up in grid
// units, origin at baseline start) to SS device px. Returns advance in
// glyph units. strokeWidthDev in SS device px.
double drawText(Canvas& cv, const std::string& utf8, const Mat& mat,
                const Paint& paint, double strokeWidthDev, double alphaScale) {
    double penX = 0;
    Path all;
    for (uint32_t cp : utf8Decode(utf8)) {
        for (char c : unicodeToAscii(cp)) {
            const char* g = glyphStrokes(c);
            SubPath sp;
            bool inStroke = false;
            for (const char* p = g; *p; ++p) {
                if (*p == ';') {
                    if (inStroke && !sp.pts.empty()) all.subs.push_back(sp);
                    sp = SubPath(); inStroke = false;
                    continue;
                }
                if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                    double gx = penX + (p[0] - '0');
                    double gy = (p[1] - '0') - 2;
                    sp.pts.push_back(mat.apply({gx, gy}));
                    inStroke = true;
                    ++p;
                }
            }
            if (inStroke && !sp.pts.empty()) all.subs.push_back(sp);
            penX += glyphAdvanceUnits(c);
        }
    }
    if (!all.subs.empty())
        strokePathOn(cv, all, paint, strokeWidthDev, CapRound, JoinRound, 4,
                     std::vector<double>(), 0, alphaScale);
    return penX;
}

// Resolve requested output size: 0 = intrinsic, one 0 = keep aspect, cap 8192.
void resolveSize(int reqW, int reqH, double intrinsicW, double intrinsicH,
                 int& outW, int& outH) {
    if (intrinsicW <= 0) intrinsicW = 512;
    if (intrinsicH <= 0) intrinsicH = intrinsicW;
    double w = reqW, h = reqH;
    if (w <= 0 && h <= 0) { w = intrinsicW; h = intrinsicH; }
    else if (w <= 0) w = h * intrinsicW / intrinsicH;
    else if (h <= 0) h = w * intrinsicH / intrinsicW;
    outW = (int)clampd(std::lround(w), 1, 8192);
    outH = (int)clampd(std::lround(h), 1, 8192);
}

// ---------------------------------------------------------------- crypto
// MD5 / SHA-256 / SHA-384 / SHA-512 / RC4 / AES for the PDF Standard
// security handler. Straightforward reference implementations.
struct Md5 {
    uint32_t a = 0x67452301, b = 0xefcdab89, c = 0x98badcfe, d = 0x10325476;
    uint64_t len = 0;
    uint8_t buf[64];
    size_t bufLen = 0;
    static uint32_t rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
    void block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,
            0xa8304613,0xfd469501,0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,
            0x6b901122,0xfd987193,0xa679438e,0x49b40821,0xf61e2562,0xc040b340,
            0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
            0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,
            0x676f02d9,0x8d2a4c8a,0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,
            0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,0x289b7ec6,0xeaa127fa,
            0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
            0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,
            0xffeff47d,0x85845dd1,0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,
            0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391};
        static const int S[64] = {
            7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
            5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
            4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
            6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21};
        uint32_t m[16];
        for (int i = 0; i < 16; ++i)
            m[i] = (uint32_t)p[i * 4] | ((uint32_t)p[i * 4 + 1] << 8) |
                   ((uint32_t)p[i * 4 + 2] << 16) | ((uint32_t)p[i * 4 + 3] << 24);
        uint32_t A = a, B = b, C = c, D = d;
        for (int i = 0; i < 64; ++i) {
            uint32_t F;
            int g;
            if (i < 16) { F = (B & C) | (~B & D); g = i; }
            else if (i < 32) { F = (D & B) | (~D & C); g = (5 * i + 1) % 16; }
            else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) % 16; }
            else { F = C ^ (B | ~D); g = (7 * i) % 16; }
            F += A + K[i] + m[g];
            A = D; D = C; C = B;
            B += rol(F, S[i]);
        }
        a += A; b += B; c += C; d += D;
    }
    void update(const uint8_t* p, size_t n) {
        len += n;
        while (n) {
            size_t take = std::min(n, 64 - bufLen);
            std::memcpy(buf + bufLen, p, take);
            bufLen += take; p += take; n -= take;
            if (bufLen == 64) { block(buf); bufLen = 0; }
        }
    }
    std::vector<uint8_t> finish() {
        uint64_t bits = len * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (bufLen != 56) update(&zero, 1);
        uint8_t lenBuf[8];
        for (int i = 0; i < 8; ++i) lenBuf[i] = (uint8_t)(bits >> (8 * i));
        // update() would change len; feed manually
        std::memcpy(buf + 56, lenBuf, 8);
        block(buf);
        std::vector<uint8_t> out(16);
        uint32_t h[4] = {a, b, c, d};
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k) out[i * 4 + k] = (uint8_t)(h[i] >> (8 * k));
        return out;
    }
};
std::vector<uint8_t> md5Of(const uint8_t* d, size_t n) {
    Md5 m; m.update(d, n); return m.finish();
}
std::vector<uint8_t> md5Of(const std::vector<uint8_t>& v) {
    return md5Of(v.data(), v.size());
}

struct Sha256 {
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                     0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint64_t len = 0;
    uint8_t buf[64];
    size_t bufLen = 0;
    static uint32_t rotr(uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }
    void block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,
            0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
            0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,
            0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,
            0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
            0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,
            0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,
            0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
            0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
                   ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
    }
    void update(const uint8_t* p, size_t n) {
        len += n;
        while (n) {
            size_t take = std::min(n, 64 - bufLen);
            std::memcpy(buf + bufLen, p, take);
            bufLen += take; p += take; n -= take;
            if (bufLen == 64) { block(buf); bufLen = 0; }
        }
    }
    std::vector<uint8_t> finish() {
        uint64_t bits = len * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (bufLen != 56) update(&zero, 1);
        for (int i = 7; i >= 0; --i) buf[56 + (7 - i)] = (uint8_t)(bits >> (8 * i));
        block(buf);
        std::vector<uint8_t> out(32);
        for (int i = 0; i < 8; ++i)
            for (int k = 0; k < 4; ++k) out[i * 4 + k] = (uint8_t)(h[i] >> (24 - 8 * k));
        return out;
    }
};
struct Sha512 {
    uint64_t h[8];
    bool is384;
    uint64_t len = 0;
    uint8_t buf[128];
    size_t bufLen = 0;
    explicit Sha512(bool use384) : is384(use384) {
        static const uint64_t h512[8] = {
            0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,0x3c6ef372fe94f82bULL,
            0xa54ff53a5f1d36f1ULL,0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,
            0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL};
        static const uint64_t h384[8] = {
            0xcbbb9d5dc1059ed8ULL,0x629a292a367cd507ULL,0x9159015a3070dd17ULL,
            0x152fecd8f70e5939ULL,0x67332667ffc00b31ULL,0x8eb44a8768581511ULL,
            0xdb0c2e0d64f98fa7ULL,0x47b5481dbefa4fa4ULL};
        std::memcpy(h, use384 ? h384 : h512, sizeof(h));
    }
    static uint64_t rotr(uint64_t v, int n) { return (v >> n) | (v << (64 - n)); }
    void block(const uint8_t* p) {
        static const uint64_t K[80] = {
            0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,
            0xe9b5dba58189dbbcULL,0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,
            0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,0xd807aa98a3030242ULL,
            0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
            0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,
            0xc19bf174cf692694ULL,0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,
            0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,0x2de92c6f592b0275ULL,
            0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
            0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,
            0xbf597fc7beef0ee4ULL,0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,
            0x06ca6351e003826fULL,0x142929670a0e6e70ULL,0x27b70a8546d22ffcULL,
            0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
            0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,
            0x92722c851482353bULL,0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,
            0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,0xd192e819d6ef5218ULL,
            0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
            0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,
            0x34b0bcb5e19b48a8ULL,0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,
            0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,0x748f82ee5defb2fcULL,
            0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
            0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,
            0xc67178f2e372532bULL,0xca273eceea26619cULL,0xd186b8c721c0c207ULL,
            0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,0x06f067aa72176fbaULL,
            0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
            0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,
            0x431d67c49c100d4cULL,0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,
            0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL};
        uint64_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = 0;
            for (int k = 0; k < 8; ++k) w[i] = (w[i] << 8) | p[i * 8 + k];
        }
        for (int i = 16; i < 80; ++i) {
            uint64_t s0 = rotr(w[i - 15], 1) ^ rotr(w[i - 15], 8) ^ (w[i - 15] >> 7);
            uint64_t s1 = rotr(w[i - 2], 19) ^ rotr(w[i - 2], 61) ^ (w[i - 2] >> 6);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint64_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 80; ++i) {
            uint64_t S1 = rotr(e, 14) ^ rotr(e, 18) ^ rotr(e, 41);
            uint64_t ch = (e & f) ^ (~e & g);
            uint64_t t1 = hh + S1 + ch + K[i] + w[i];
            uint64_t S0 = rotr(a, 28) ^ rotr(a, 34) ^ rotr(a, 39);
            uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint64_t t2 = S0 + maj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
    }
    void update(const uint8_t* p, size_t n) {
        len += n;
        while (n) {
            size_t take = std::min(n, 128 - bufLen);
            std::memcpy(buf + bufLen, p, take);
            bufLen += take; p += take; n -= take;
            if (bufLen == 128) { block(buf); bufLen = 0; }
        }
    }
    std::vector<uint8_t> finish() {
        uint64_t bits = len * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (bufLen != 112) update(&zero, 1);
        std::memset(buf + 112, 0, 8);
        for (int i = 0; i < 8; ++i) buf[120 + i] = (uint8_t)(bits >> (56 - 8 * i));
        block(buf);
        int outLen = is384 ? 48 : 64;
        std::vector<uint8_t> out(outLen);
        for (int i = 0; i < outLen; ++i)
            out[i] = (uint8_t)(h[i / 8] >> (56 - 8 * (i % 8)));
        return out;
    }
};
// which: 256, 384, 512
std::vector<uint8_t> sha2Of(int which, const uint8_t* d, size_t n) {
    if (which == 256) { Sha256 s; s.update(d, n); return s.finish(); }
    Sha512 s(which == 384); s.update(d, n); return s.finish();
}
std::vector<uint8_t> sha2Of(int which, const std::vector<uint8_t>& v) {
    return sha2Of(which, v.data(), v.size());
}
void rc4Crypt(const uint8_t* key, size_t keyLen, uint8_t* data, size_t n) {
    uint8_t s[256];
    for (int i = 0; i < 256; ++i) s[i] = (uint8_t)i;
    int j = 0;
    for (int i = 0; i < 256; ++i) {
        j = (j + s[i] + key[i % keyLen]) & 0xFF;
        std::swap(s[i], s[j]);
    }
    int a = 0, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a = (a + 1) & 0xFF;
        b = (b + s[a]) & 0xFF;
        std::swap(s[a], s[b]);
        data[i] ^= s[(s[a] + s[b]) & 0xFF];
    }
}
// AES (128/192/256) block encrypt/decrypt + CBC with PKCS#7 padding.
struct Aes {
    uint8_t roundKeys[240];
    int rounds = 0;
    static const uint8_t sbox[256];
    static const uint8_t invSbox[256];
    bool init(const uint8_t* key, size_t keyLen) {
        int nk = (int)keyLen / 4;
        if (nk != 4 && nk != 6 && nk != 8) return false;
        rounds = nk + 6;
        std::memcpy(roundKeys, key, keyLen);
        static const uint8_t rcon[11] = {0,1,2,4,8,16,32,64,128,27,54};
        int words = 4 * (rounds + 1);
        for (int i = nk; i < words; ++i) {
            uint8_t t[4];
            std::memcpy(t, roundKeys + (i - 1) * 4, 4);
            if (i % nk == 0) {
                uint8_t rot = t[0];
                t[0] = sbox[t[1]] ^ rcon[i / nk];
                t[1] = sbox[t[2]];
                t[2] = sbox[t[3]];
                t[3] = sbox[rot];
            } else if (nk > 6 && i % nk == 4) {
                for (int k = 0; k < 4; ++k) t[k] = sbox[t[k]];
            }
            for (int k = 0; k < 4; ++k)
                roundKeys[i * 4 + k] = roundKeys[(i - nk) * 4 + k] ^ t[k];
        }
        return true;
    }
    static uint8_t xtime(uint8_t v) { return (uint8_t)((v << 1) ^ ((v & 0x80) ? 0x1B : 0)); }
    static uint8_t mul(uint8_t a, uint8_t b) {
        uint8_t r = 0;
        while (b) {
            if (b & 1) r ^= a;
            a = xtime(a);
            b >>= 1;
        }
        return r;
    }
    void encryptBlock(const uint8_t in[16], uint8_t out[16]) const {
        uint8_t st[16];
        for (int i = 0; i < 16; ++i) st[i] = in[i] ^ roundKeys[i];
        for (int round = 1; round <= rounds; ++round) {
            for (int i = 0; i < 16; ++i) st[i] = sbox[st[i]];
            uint8_t tmp[16];
            for (int row = 0; row < 4; ++row)
                for (int col = 0; col < 4; ++col)
                    tmp[col * 4 + row] = st[((col + row) % 4) * 4 + row];
            std::memcpy(st, tmp, 16);
            if (round < rounds) {
                for (int col = 0; col < 4; ++col) {
                    uint8_t* s = st + col * 4;
                    uint8_t a0=s[0],a1=s[1],a2=s[2],a3=s[3];
                    s[0] = mul(a0,2) ^ mul(a1,3) ^ a2 ^ a3;
                    s[1] = a0 ^ mul(a1,2) ^ mul(a2,3) ^ a3;
                    s[2] = a0 ^ a1 ^ mul(a2,2) ^ mul(a3,3);
                    s[3] = mul(a0,3) ^ a1 ^ a2 ^ mul(a3,2);
                }
            }
            for (int i = 0; i < 16; ++i) st[i] ^= roundKeys[round * 16 + i];
        }
        std::memcpy(out, st, 16);
    }
    void decryptBlock(const uint8_t in[16], uint8_t out[16]) const {
        uint8_t st[16];
        for (int i = 0; i < 16; ++i) st[i] = in[i] ^ roundKeys[rounds * 16 + i];
        for (int round = rounds - 1; round >= 0; --round) {
            uint8_t tmp[16];
            for (int row = 0; row < 4; ++row)
                for (int col = 0; col < 4; ++col)
                    tmp[col * 4 + row] = st[((col - row + 4) % 4) * 4 + row];
            for (int i = 0; i < 16; ++i) st[i] = invSbox[tmp[i]];
            for (int i = 0; i < 16; ++i) st[i] ^= roundKeys[round * 16 + i];
            if (round > 0) {
                for (int col = 0; col < 4; ++col) {
                    uint8_t* s = st + col * 4;
                    uint8_t a0=s[0],a1=s[1],a2=s[2],a3=s[3];
                    s[0] = mul(a0,14) ^ mul(a1,11) ^ mul(a2,13) ^ mul(a3,9);
                    s[1] = mul(a0,9) ^ mul(a1,14) ^ mul(a2,11) ^ mul(a3,13);
                    s[2] = mul(a0,13) ^ mul(a1,9) ^ mul(a2,14) ^ mul(a3,11);
                    s[3] = mul(a0,11) ^ mul(a1,13) ^ mul(a2,9) ^ mul(a3,14);
                }
            }
        }
        std::memcpy(out, st, 16);
    }
};
const uint8_t Aes::sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16};
const uint8_t Aes::invSbox[256] = {
    0x52,0x09,0x6a,0xd5,0x30,0x36,0xa5,0x38,0xbf,0x40,0xa3,0x9e,0x81,0xf3,0xd7,0xfb,
    0x7c,0xe3,0x39,0x82,0x9b,0x2f,0xff,0x87,0x34,0x8e,0x43,0x44,0xc4,0xde,0xe9,0xcb,
    0x54,0x7b,0x94,0x32,0xa6,0xc2,0x23,0x3d,0xee,0x4c,0x95,0x0b,0x42,0xfa,0xc3,0x4e,
    0x08,0x2e,0xa1,0x66,0x28,0xd9,0x24,0xb2,0x76,0x5b,0xa2,0x49,0x6d,0x8b,0xd1,0x25,
    0x72,0xf8,0xf6,0x64,0x86,0x68,0x98,0x16,0xd4,0xa4,0x5c,0xcc,0x5d,0x65,0xb6,0x92,
    0x6c,0x70,0x48,0x50,0xfd,0xed,0xb9,0xda,0x5e,0x15,0x46,0x57,0xa7,0x8d,0x9d,0x84,
    0x90,0xd8,0xab,0x00,0x8c,0xbc,0xd3,0x0a,0xf7,0xe4,0x58,0x05,0xb8,0xb3,0x45,0x06,
    0xd0,0x2c,0x1e,0x8f,0xca,0x3f,0x0f,0x02,0xc1,0xaf,0xbd,0x03,0x01,0x13,0x8a,0x6b,
    0x3a,0x91,0x11,0x41,0x4f,0x67,0xdc,0xea,0x97,0xf2,0xcf,0xce,0xf0,0xb4,0xe6,0x73,
    0x96,0xac,0x74,0x22,0xe7,0xad,0x35,0x85,0xe2,0xf9,0x37,0xe8,0x1c,0x75,0xdf,0x6e,
    0x47,0xf1,0x1a,0x71,0x1d,0x29,0xc5,0x89,0x6f,0xb7,0x62,0x0e,0xaa,0x18,0xbe,0x1b,
    0xfc,0x56,0x3e,0x4b,0xc6,0xd2,0x79,0x20,0x9a,0xdb,0xc0,0xfe,0x78,0xcd,0x5a,0xf4,
    0x1f,0xdd,0xa8,0x33,0x88,0x07,0xc7,0x31,0xb1,0x12,0x10,0x59,0x27,0x80,0xec,0x5f,
    0x60,0x51,0x7f,0xa9,0x19,0xb5,0x4a,0x0d,0x2d,0xe5,0x7a,0x9f,0x93,0xc9,0x9c,0xef,
    0xa0,0xe0,0x3b,0x4d,0xae,0x2a,0xf5,0xb0,0xc8,0xeb,0xbb,0x3c,0x83,0x53,0x99,0x61,
    0x17,0x2b,0x04,0x7e,0xba,0x77,0xd6,0x26,0xe1,0x69,0x14,0x63,0x55,0x21,0x0c,0x7d};
// CBC decrypt; data length must be a multiple of 16. Strips PKCS#7 when valid.
bool aesCbcDecrypt(const uint8_t* key, size_t keyLen, const uint8_t iv[16],
                   const uint8_t* data, size_t n, std::vector<uint8_t>& out,
                   bool stripPadding = true) {
    if (n == 0 || n % 16 != 0) return false;
    Aes aes;
    if (!aes.init(key, keyLen)) return false;
    out.assign(n, 0);
    uint8_t prev[16];
    std::memcpy(prev, iv, 16);
    for (size_t off = 0; off < n; off += 16) {
        uint8_t block[16];
        aes.decryptBlock(data + off, block);
        for (int i = 0; i < 16; ++i) out[off + i] = block[i] ^ prev[i];
        std::memcpy(prev, data + off, 16);
    }
    if (stripPadding && !out.empty()) {
        int pad = out.back();
        if (pad >= 1 && pad <= 16 && (size_t)pad <= out.size()) {
            bool ok = true;
            for (int i = 0; i < pad; ++i)
                if (out[out.size() - 1 - i] != pad) ok = false;
            if (ok) out.resize(out.size() - pad);
        }
    }
    return true;
}
std::vector<uint8_t> aesCbcEncrypt(const uint8_t* key, size_t keyLen,
                                   const uint8_t iv[16],
                                   const uint8_t* data, size_t n,
                                   bool addPadding = true) {
    Aes aes;
    std::vector<uint8_t> out;
    if (!aes.init(key, keyLen)) return out;
    std::vector<uint8_t> padded(data, data + n);
    if (addPadding) {
        int pad = 16 - (int)(n % 16);
        padded.insert(padded.end(), pad, (uint8_t)pad);
    } else if (n % 16 != 0) return out;
    out.assign(padded.size(), 0);
    uint8_t prev[16];
    std::memcpy(prev, iv, 16);
    for (size_t off = 0; off < padded.size(); off += 16) {
        uint8_t block[16];
        for (int i = 0; i < 16; ++i) block[i] = padded[off + i] ^ prev[i];
        aes.encryptBlock(block, out.data() + off);
        std::memcpy(prev, out.data() + off, 16);
    }
    return out;
}

// ---------------------------------------------------------------- raster decode
// PNG / GIF / BMP decoding for SVG <image> (JPEG via FFmpeg below).
struct DecodedImage {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;  // straight alpha
};
bool decodePng(const uint8_t* d, size_t n, DecodedImage& out) {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (n < 8 || std::memcmp(d, sig, 8) != 0) return false;
    int w = 0, h = 0, bitDepth = 8, colorType = 6, interlace = 0;
    std::vector<uint8_t> idat, plte, trns;
    size_t p = 8;
    while (p + 12 <= n) {
        uint32_t len = ((uint32_t)d[p] << 24) | ((uint32_t)d[p + 1] << 16) |
                       ((uint32_t)d[p + 2] << 8) | d[p + 3];
        if (p + 12 + len > n) break;
        const uint8_t* chunk = d + p + 8;
        std::string type((const char*)d + p + 4, 4);
        if (type == "IHDR" && len >= 13) {
            w = (int)(((uint32_t)chunk[0] << 24) | ((uint32_t)chunk[1] << 16) |
                      ((uint32_t)chunk[2] << 8) | chunk[3]);
            h = (int)(((uint32_t)chunk[4] << 24) | ((uint32_t)chunk[5] << 16) |
                      ((uint32_t)chunk[6] << 8) | chunk[7]);
            bitDepth = chunk[8];
            colorType = chunk[9];
            interlace = chunk[12];
        } else if (type == "PLTE") plte.assign(chunk, chunk + len);
        else if (type == "tRNS") trns.assign(chunk, chunk + len);
        else if (type == "IDAT") idat.insert(idat.end(), chunk, chunk + len);
        else if (type == "IEND") break;
        p += 12 + len;
    }
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768 || idat.empty()) return false;
    int channels = colorType == 0 ? 1 : colorType == 2 ? 3 : colorType == 3 ? 1
                   : colorType == 4 ? 2 : colorType == 6 ? 4 : 0;
    if (!channels) return false;
    std::vector<uint8_t> raw;
    if (!inflateZlibOrRaw(idat.data(), idat.size(), raw)) return false;
    out.w = w; out.h = h;
    out.rgba.assign((size_t)w * h * 4, 0);
    // Adam7 pass geometry.
    static const int passX[7] = {0, 4, 0, 2, 0, 1, 0};
    static const int passY[7] = {0, 0, 4, 0, 2, 0, 1};
    static const int passDX[7] = {8, 8, 4, 4, 2, 2, 1};
    static const int passDY[7] = {8, 8, 8, 4, 4, 2, 2};
    int passes = interlace == 1 ? 7 : 1;
    size_t pos = 0;
    int bpp = std::max(1, channels * bitDepth / 8);
    for (int pass = 0; pass < passes; ++pass) {
        int pw = interlace == 1 ? (w - passX[pass] + passDX[pass] - 1) / passDX[pass] : w;
        int ph = interlace == 1 ? (h - passY[pass] + passDY[pass] - 1) / passDY[pass] : h;
        if (pw <= 0 || ph <= 0) continue;
        size_t rowBytes = ((size_t)pw * channels * bitDepth + 7) / 8;
        std::vector<uint8_t> prev(rowBytes, 0);
        for (int y = 0; y < ph; ++y) {
            if (pos + 1 + rowBytes > raw.size()) return false;
            int filter = raw[pos++];
            std::vector<uint8_t> row(raw.begin() + pos, raw.begin() + pos + rowBytes);
            pos += rowBytes;
            for (size_t i = 0; i < rowBytes; ++i) {
                int a = i >= (size_t)bpp ? row[i - bpp] : 0;
                int b = prev[i];
                int c = i >= (size_t)bpp ? prev[i - bpp] : 0;
                int v = row[i];
                switch (filter) {
                    case 0: break;
                    case 1: v += a; break;
                    case 2: v += b; break;
                    case 3: v += (a + b) / 2; break;
                    case 4: {
                        int pp = a + b - c;
                        int pa = std::abs(pp - a), pb = std::abs(pp - b),
                            pc = std::abs(pp - c);
                        v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                        break;
                    }
                    default: return false;
                }
                row[i] = (uint8_t)v;
            }
            prev = row;
            int outY = interlace == 1 ? passY[pass] + y * passDY[pass] : y;
            auto sample = [&](int x, int comp) -> int {
                size_t bitPos = ((size_t)x * channels + comp) * bitDepth;
                size_t bytePos = bitPos / 8;
                if (bytePos >= row.size()) return 0;
                if (bitDepth == 8) return row[bytePos];
                if (bitDepth == 16) return row[bytePos];  // high byte
                int shift = 8 - bitDepth - (int)(bitPos % 8);
                int v = (row[bytePos] >> shift) & ((1 << bitDepth) - 1);
                return v * 255 / ((1 << bitDepth) - 1);
            };
            for (int x = 0; x < pw; ++x) {
                int outX = interlace == 1 ? passX[pass] + x * passDX[pass] : x;
                uint8_t* px = &out.rgba[((size_t)outY * w + outX) * 4];
                if (colorType == 0) {
                    int g = sample(x, 0);
                    px[0] = px[1] = px[2] = (uint8_t)g;
                    px[3] = 255;
                    if (trns.size() >= 2) {
                        int tv = (trns[0] << 8) | trns[1];
                        int rawV = bitDepth == 16 ? g : g * ((1 << bitDepth) - 1) / 255;
                        if (rawV == tv) px[3] = 0;
                    }
                } else if (colorType == 2) {
                    px[0] = (uint8_t)sample(x, 0);
                    px[1] = (uint8_t)sample(x, 1);
                    px[2] = (uint8_t)sample(x, 2);
                    px[3] = 255;
                    if (trns.size() >= 6 && bitDepth == 8) {
                        if (px[0] == trns[1] && px[1] == trns[3] && px[2] == trns[5])
                            px[3] = 0;
                    }
                } else if (colorType == 3) {
                    int idx = bitDepth == 8 ? sample(x, 0)
                                            : sample(x, 0) * ((1 << bitDepth) - 1) / 255;
                    if (idx * 3 + 2 < (int)plte.size()) {
                        px[0] = plte[idx * 3];
                        px[1] = plte[idx * 3 + 1];
                        px[2] = plte[idx * 3 + 2];
                    }
                    px[3] = idx < (int)trns.size() ? trns[idx] : 255;
                } else if (colorType == 4) {
                    int g = sample(x, 0);
                    px[0] = px[1] = px[2] = (uint8_t)g;
                    px[3] = (uint8_t)sample(x, 1);
                } else {
                    px[0] = (uint8_t)sample(x, 0);
                    px[1] = (uint8_t)sample(x, 1);
                    px[2] = (uint8_t)sample(x, 2);
                    px[3] = (uint8_t)sample(x, 3);
                }
            }
        }
    }
    return true;
}
bool decodeGif(const uint8_t* d, size_t n, DecodedImage& out) {
    if (n < 13 || std::memcmp(d, "GIF8", 4) != 0) return false;
    auto u16le = [&](size_t o) { return d[o] | (d[o + 1] << 8); };
    int w = u16le(6), h = u16le(8);
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768) return false;
    uint8_t packed = d[10];
    size_t p = 13;
    std::vector<std::array<uint8_t, 3>> gct;
    if (packed & 0x80) {
        int count = 1 << ((packed & 7) + 1);
        for (int i = 0; i < count && p + 3 <= n; ++i, p += 3)
            gct.push_back({d[p], d[p + 1], d[p + 2]});
    }
    int transIdx = -1;
    while (p < n) {
        uint8_t marker = d[p++];
        if (marker == 0x21) {  // extension
            if (p >= n) break;
            uint8_t label = d[p++];
            if (label == 0xF9 && p < n) {  // graphic control
                int blockLen = d[p];
                if (blockLen >= 4 && p + 1 + blockLen <= n) {
                    if (d[p + 1] & 1) transIdx = d[p + 4];
                }
            }
            while (p < n) {
                int blockLen = d[p++];
                if (blockLen == 0) break;
                p += blockLen;
            }
        } else if (marker == 0x2C) {  // image descriptor
            if (p + 9 > n) return false;
            int iw = u16le(p + 4), ih = u16le(p + 6);
            uint8_t ipacked = d[p + 8];
            p += 9;
            std::vector<std::array<uint8_t, 3>> ct = gct;
            if (ipacked & 0x80) {
                int count = 1 << ((ipacked & 7) + 1);
                ct.clear();
                for (int i = 0; i < count && p + 3 <= n; ++i, p += 3)
                    ct.push_back({d[p], d[p + 1], d[p + 2]});
            }
            bool interlaced = (ipacked & 0x40) != 0;
            if (p >= n) return false;
            int minCode = d[p++];
            // Gather sub-blocks.
            std::vector<uint8_t> data;
            while (p < n) {
                int blockLen = d[p++];
                if (blockLen == 0) break;
                if (p + blockLen > n) break;
                data.insert(data.end(), d + p, d + p + blockLen);
                p += blockLen;
            }
            // LZW decode.
            std::vector<uint8_t> indices;
            int clear = 1 << minCode, eoi = clear + 1;
            size_t bitPos = 0;
            auto readCode = [&](int width) -> int {
                if (bitPos + width > data.size() * 8) return -1;
                int v = 0;
                for (int i = 0; i < width; ++i) {
                    size_t bp = bitPos + i;
                    v |= ((data[bp / 8] >> (bp % 8)) & 1) << i;
                }
                bitPos += width;
                return v;
            };
            std::vector<std::vector<uint8_t>> table;
            auto reset = [&]() {
                table.assign(eoi + 1, {});
                for (int i = 0; i < clear; ++i) table[i] = {(uint8_t)i};
            };
            reset();
            int width = minCode + 1;
            std::vector<uint8_t> prev;
            for (;;) {
                int code = readCode(width);
                if (code < 0 || code == eoi) break;
                if (code == clear) { reset(); width = minCode + 1; prev.clear(); continue; }
                std::vector<uint8_t> entry;
                if (code < (int)table.size() && !table[code].empty()) entry = table[code];
                else if (code == (int)table.size() && !prev.empty()) {
                    entry = prev;
                    entry.push_back(prev[0]);
                } else break;
                indices.insert(indices.end(), entry.begin(), entry.end());
                if (!prev.empty() && table.size() < 4096) {
                    std::vector<uint8_t> added = prev;
                    added.push_back(entry[0]);
                    table.push_back(added);
                    if ((int)table.size() == (1 << width) && width < 12) ++width;
                }
                prev = entry;
                if (indices.size() > (size_t)iw * ih * 2) break;
            }
            out.w = iw; out.h = ih;
            out.rgba.assign((size_t)iw * ih * 4, 0);
            static const int startRow[4] = {0, 4, 2, 1};
            static const int rowStep[4] = {8, 8, 4, 2};
            size_t idx = 0;
            for (int pass = 0; pass < (interlaced ? 4 : 1); ++pass) {
                for (int y = interlaced ? startRow[pass] : 0; y < ih;
                     y += interlaced ? rowStep[pass] : 1) {
                    for (int x = 0; x < iw; ++x, ++idx) {
                        if (idx >= indices.size()) return true;
                        int ci = indices[idx];
                        uint8_t* px = &out.rgba[((size_t)y * iw + x) * 4];
                        if (ci < (int)ct.size()) {
                            px[0] = ct[ci][0]; px[1] = ct[ci][1]; px[2] = ct[ci][2];
                        }
                        px[3] = ci == transIdx ? 0 : 255;
                    }
                }
            }
            return true;  // first frame only
        } else if (marker == 0x3B) break;
        else break;
    }
    return false;
}
bool decodeBmp(const uint8_t* d, size_t n, DecodedImage& out) {
    if (n < 54 || d[0] != 'B' || d[1] != 'M') return false;
    auto u32le = [&](size_t o) {
        return (uint32_t)d[o] | ((uint32_t)d[o + 1] << 8) |
               ((uint32_t)d[o + 2] << 16) | ((uint32_t)d[o + 3] << 24);
    };
    auto u16le = [&](size_t o) { return d[o] | (d[o + 1] << 8); };
    size_t dataOff = u32le(10);
    int headerSize = (int)u32le(14);
    if (headerSize < 40) return false;
    int w = (int)u32le(18);
    int hRaw = (int)u32le(22);
    int bpp = u16le(28);
    uint32_t compression = u32le(30);
    if (w <= 0 || hRaw == 0 || w > 32768 || std::abs(hRaw) > 32768) return false;
    if (compression != 0 && compression != 3) return false;  // BI_RGB / BI_BITFIELDS
    if (bpp != 8 && bpp != 24 && bpp != 32) return false;
    int h = std::abs(hRaw);
    bool topDown = hRaw < 0;
    out.w = w; out.h = h;
    out.rgba.assign((size_t)w * h * 4, 0);
    size_t rowBytes = ((size_t)w * bpp + 31) / 32 * 4;
    size_t paletteOff = 14 + headerSize;
    for (int y = 0; y < h; ++y) {
        int srcY = topDown ? y : h - 1 - y;
        size_t rowOff = dataOff + (size_t)srcY * rowBytes;
        for (int x = 0; x < w; ++x) {
            uint8_t* px = &out.rgba[((size_t)y * w + x) * 4];
            px[3] = 255;
            if (bpp == 24 && rowOff + x * 3 + 2 < n) {
                px[0] = d[rowOff + x * 3 + 2];
                px[1] = d[rowOff + x * 3 + 1];
                px[2] = d[rowOff + x * 3];
            } else if (bpp == 32 && rowOff + x * 4 + 3 < n) {
                px[0] = d[rowOff + x * 4 + 2];
                px[1] = d[rowOff + x * 4 + 1];
                px[2] = d[rowOff + x * 4];
                px[3] = d[rowOff + x * 4 + 3];
            } else if (bpp == 8 && rowOff + x < n) {
                int idx = d[rowOff + x];
                size_t po = paletteOff + idx * 4;
                if (po + 2 < n) {
                    px[0] = d[po + 2]; px[1] = d[po + 1]; px[2] = d[po];
                }
            }
        }
    }
    return true;
}
std::vector<uint8_t> base64Decode(const std::string& s) {
    std::vector<uint8_t> out;
    int val = 0, bits = -8;
    for (char ch : s) {
        int v;
        if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
        else if (ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
        else if (ch >= '0' && ch <= '9') v = ch - '0' + 52;
        else if (ch == '+') v = 62;
        else if (ch == '/') v = 63;
        else if (ch == '=') break;
        else continue;
        val = (val << 6) | v;
        bits += 6;
        if (bits >= 0) {
            out.push_back((uint8_t)(val >> bits));
            val &= (1 << bits) - 1;
            bits -= 8;
        }
    }
    return out;
}
std::string base64Encode(const uint8_t* d, size_t n) {
    static const char* tbl =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < n; i += 3) {
        int rem = (int)std::min<size_t>(3, n - i);
        uint32_t v = (uint32_t)d[i] << 16;
        if (rem > 1) v |= (uint32_t)d[i + 1] << 8;
        if (rem > 2) v |= d[i + 2];
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += rem > 1 ? tbl[(v >> 6) & 63] : '=';
        out += rem > 2 ? tbl[v & 63] : '=';
    }
    return out;
}

// ---------------------------------------------------------------- FFmpeg images
#ifdef STAR_SVG_PDF_HAVE_FFMPEG
bool ffmpegDecodeImage(const uint8_t* d, size_t n, AVCodecID codecId,
                       DecodedImage& out, std::string& err) {
    const AVCodec* codec = avcodec_find_decoder(codecId);
    if (!codec) { err = "decoder not available"; return false; }
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) { err = "alloc failed"; return false; }
    struct Guard {
        AVCodecContext* ctx;
        AVPacket* pkt = av_packet_alloc();
        AVFrame* frame = av_frame_alloc();
        ~Guard() {
            avcodec_free_context(&ctx);
            av_packet_free(&pkt);
            av_frame_free(&frame);
        }
    } guard{ctx};
    ctx->thread_count = 1;
    if (avcodec_open2(ctx, codec, nullptr) < 0) { err = "open failed"; return false; }
    // Packet data must be padded; copy into a padded buffer.
    std::vector<uint8_t> padded(n + AV_INPUT_BUFFER_PADDING_SIZE, 0);
    std::memcpy(padded.data(), d, n);
    guard.pkt->data = padded.data();
    guard.pkt->size = (int)n;
    if (avcodec_send_packet(ctx, guard.pkt) < 0) { err = "send failed"; return false; }
    if (avcodec_receive_frame(ctx, guard.frame) < 0) {
        // Some decoders need a flush packet.
        avcodec_send_packet(ctx, nullptr);
        if (avcodec_receive_frame(ctx, guard.frame) < 0) {
            err = "decode failed";
            return false;
        }
    }
    AVFrame* frame = guard.frame;
    int w = frame->width, h = frame->height;
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768) { err = "bad size"; return false; }
    out.w = w; out.h = h;
    out.rgba.assign((size_t)w * h * 4, 0);
    SwsContext* sws = sws_getContext(w, h, (AVPixelFormat)frame->format, w, h,
                                     AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr,
                                     nullptr, nullptr);
    if (!sws) { err = "swscale failed"; return false; }
    uint8_t* dst[4] = {out.rgba.data(), nullptr, nullptr, nullptr};
    int dstStride[4] = {w * 4, 0, 0, 0};
    sws_scale(sws, frame->data, frame->linesize, 0, h, dst, dstStride);
    sws_freeContext(sws);
    // JPEG/TIFF/CCITT have no alpha; if swscale left it all zero, the
    // source had no alpha channel and the image is opaque.
    bool anyAlpha = false;
    for (size_t i = 3; i < out.rgba.size(); i += 4)
        if (out.rgba[i] != 0) { anyAlpha = true; break; }
    if (!anyAlpha)
        for (size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = 255;
    return true;
}
// Encode an RGBA image as JPEG (mjpeg) or JPEG2000 for the self-test.
bool ffmpegEncodeImage(const DecodedImage& img, AVCodecID codecId,
                       std::vector<uint8_t>& out, std::string& err) {
    const AVCodec* codec = avcodec_find_encoder(codecId);
    if (!codec) { err = "encoder not available"; return false; }
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) { err = "alloc failed"; return false; }
    struct Guard {
        AVCodecContext* ctx;
        AVPacket* pkt = av_packet_alloc();
        AVFrame* frame = av_frame_alloc();
        ~Guard() {
            avcodec_free_context(&ctx);
            av_packet_free(&pkt);
            av_frame_free(&frame);
        }
    } guard{ctx};
    ctx->width = img.w;
    ctx->height = img.h;
    ctx->time_base = {1, 25};
    ctx->framerate = {25, 1};
    ctx->pix_fmt = codecId == AV_CODEC_ID_JPEG2000 ? AV_PIX_FMT_RGB24
                                                   : AV_PIX_FMT_YUVJ420P;
    if (codecId == AV_CODEC_ID_MJPEG) ctx->qmin = ctx->qmax = 2;
    if (avcodec_open2(ctx, codec, nullptr) < 0) { err = "open failed"; return false; }
    AVFrame* frame = guard.frame;
    frame->format = ctx->pix_fmt;
    frame->width = img.w;
    frame->height = img.h;
    if (av_frame_get_buffer(frame, 32) < 0) { err = "frame alloc failed"; return false; }
    SwsContext* sws = sws_getContext(img.w, img.h, AV_PIX_FMT_RGBA, img.w, img.h,
                                     ctx->pix_fmt, SWS_BILINEAR, nullptr, nullptr,
                                     nullptr);
    if (!sws) { err = "swscale failed"; return false; }
    const uint8_t* src[4] = {img.rgba.data(), nullptr, nullptr, nullptr};
    int srcStride[4] = {img.w * 4, 0, 0, 0};
    sws_scale(sws, src, srcStride, 0, img.h, frame->data, frame->linesize);
    sws_freeContext(sws);
    if (avcodec_send_frame(ctx, frame) < 0) { err = "send failed"; return false; }
    avcodec_send_frame(ctx, nullptr);
    bool got = false;
    while (avcodec_receive_packet(ctx, guard.pkt) == 0) {
        out.insert(out.end(), guard.pkt->data, guard.pkt->data + guard.pkt->size);
        av_packet_unref(guard.pkt);
        got = true;
    }
    if (!got) err = "encode produced no packet";
    return got;
}
#endif  // STAR_SVG_PDF_HAVE_FFMPEG

// Decode any supported raster image by sniffing (PNG/GIF/BMP/JPEG/JP2).
bool decodeRasterImage(const uint8_t* d, size_t n, DecodedImage& out,
                       std::string& err) {
    if (n >= 8 && d[0] == 137 && d[1] == 'P') {
        if (decodePng(d, n, out)) return true;
        err = "PNG decode failed";
        return false;
    }
    if (n >= 4 && std::memcmp(d, "GIF8", 4) == 0) {
        if (decodeGif(d, n, out)) return true;
        err = "GIF decode failed";
        return false;
    }
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') {
        if (decodeBmp(d, n, out)) return true;
        err = "BMP decode failed";
        return false;
    }
#ifdef STAR_SVG_PDF_HAVE_FFMPEG
    if (n >= 2 && d[0] == 0xFF && d[1] == 0xD8)
        return ffmpegDecodeImage(d, n, AV_CODEC_ID_MJPEG, out, err);
    if (n >= 12 && std::memcmp(d + 4, "jP  ", 4) == 0)
        return ffmpegDecodeImage(d, n, AV_CODEC_ID_JPEG2000, out, err);
    if (n >= 2 && d[0] == 0xFF && d[1] == 0x4F)  // raw JP2 codestream
        return ffmpegDecodeImage(d, n, AV_CODEC_ID_JPEG2000, out, err);
#else
    (void)err;
#endif
    err = "unsupported image format";
    return false;
}

// ---------------------------------------------------------------- real-font text
// Outline sink that builds a device-space Path through a transform.
struct PathSink : starfont::OutlineSink {
    PathBuilder& pb;
    Mat mat;  // font design units (y-up) -> user space of pb
    explicit PathSink(PathBuilder& p) : pb(p) {}
    Pt map(double x, double y) const { return mat.apply({x, y}); }
    void moveTo(double x, double y) override { pb.moveTo(map(x, y)); }
    void lineTo(double x, double y) override { pb.lineTo(map(x, y)); }
    void quadTo(double cx, double cy, double x, double y) override {
        pb.quadTo(map(cx, cy), map(x, y));
    }
    void cubicTo(double a, double b, double c, double d, double x, double y) override {
        pb.cubicTo(map(a, b), map(c, d), map(x, y));
    }
    void closePath() override { pb.closePath(); }
};
// One paint-ordered piece of shaped text: a foreground outline run
// (painted with the caller's fill paint, incl. gradients/patterns), a
// COLR v0 layer (solid CPAL color), or an sbix/CBDT bitmap glyph.
struct ShapedDrawItem {
    enum Kind { Foreground, ColorLayer, Bitmap } kind = Foreground;
    Path path;                     // Foreground / ColorLayer (device px)
    Color color;                   // ColorLayer solid color
    starfont::BitmapGlyph bitmap;  // Bitmap RGBA pixels
    Mat bitmapMat;                 // Bitmap: unit square -> device px
};
// Build paint-ordered draw items for shaped glyphs. `mat` maps em space
// (x right in ems from the text origin, y up in ems, baseline y=0) into the
// user space that `ctm` maps to device px. Advances/offsets are in design
// units; letterSpacingEm is added after every glyph. When advanceOverride
// is non-empty it supplies per-glyph advances in ems (PDF widths win over
// font advances). Returns total advance in ems.
//
// Per glyph, in order: COLR v0 layers (foreground layers join the
// foreground run), else an sbix/CBDT bitmap, else the plain outline.
// Consecutive foreground outlines coalesce into one item so translucent
// fills composite exactly as the old single-path fill did. When non-null,
// *outlinePath receives every outline (COLR layers flattened) for
// stroking, and *clipPath additionally includes bitmap-glyph rectangles
// for PDF text-clip render modes.
double buildShapedDrawItems(const starfont::Font& font,
                            const std::vector<starfont::ShapedGlyph>& glyphs,
                            const Mat& ctm, const Mat& mat,
                            double letterSpacingEm,
                            const std::vector<double>& advanceOverrideEm,
                            std::vector<ShapedDrawItem>& items,
                            Path* outlinePath = nullptr,
                            Path* clipPath = nullptr) {
    items.clear();
    Mat devMat = matMul(ctm, mat);  // em space -> device px
    double upem = font.unitsPerEm() > 0 ? font.unitsPerEm() : 1000;
    // Bitmap strike selection: device px per em (ctm includes the canvas
    // supersample factor, so this may pick a larger strike than strictly
    // needed; that only costs decode time, capped here).
    int targetPpem = (int)std::lround(devMat.scaleFactor());
    targetPpem = std::max(8, std::min(1024, targetPpem));
    PathBuilder outlinePb, clipPb;
    outlinePb.ctm = devMat;
    clipPb.ctm = devMat;
    auto appendPath = [](Path& dst, const Path& src) {
        dst.subs.insert(dst.subs.end(), src.subs.begin(), src.subs.end());
    };
    auto addOutline = [&](uint32_t gid, double penEm, double xOffEm,
                          double yOffEm, bool foreground,
                          const Color& layerColor) {
        PathBuilder pb;
        pb.ctm = devMat;
        PathSink sink(pb);
        // design units -> em space at pen position
        sink.mat = matMul(matTranslate(penEm + xOffEm, yOffEm),
                          matScale(1.0 / upem, 1.0 / upem));
        if (!font.outline(gid, sink) || pb.path.empty()) return;
        appendPath(outlinePb.path, pb.path);
        appendPath(clipPb.path, pb.path);
        if (foreground && !items.empty() &&
            items.back().kind == ShapedDrawItem::Foreground) {
            appendPath(items.back().path, pb.path);
            return;
        }
        ShapedDrawItem item;
        item.kind = foreground ? ShapedDrawItem::Foreground
                               : ShapedDrawItem::ColorLayer;
        item.path = std::move(pb.path);
        item.color = layerColor;
        items.push_back(std::move(item));
    };
    double penEm = 0;
    for (size_t i = 0; i < glyphs.size(); ++i) {
        const auto& g = glyphs[i];
        if (g.gid != 0) {
            double xOffEm = g.xOffset / upem, yOffEm = g.yOffset / upem;
            std::vector<starfont::ColorLayer> layers;
            starfont::BitmapGlyph bm;
            if (font.hasColorLayers() && font.colorLayers(g.gid, layers) &&
                !layers.empty()) {
                for (const starfont::ColorLayer& layer : layers) {
                    Color c{layer.color.r / 255.0, layer.color.g / 255.0,
                            layer.color.b / 255.0, layer.color.a / 255.0};
                    addOutline(layer.gid, penEm, xOffEm, yOffEm,
                               layer.useForeground, c);
                }
            } else if (font.hasBitmapGlyphs() &&
                       font.bitmapGlyph(g.gid, targetPpem, bm) &&
                       bm.width > 0 && bm.height > 0 && bm.ppem > 0 &&
                       bm.rgba.size() >= (size_t)bm.width * bm.height * 4) {
                // Bitmap top-left in em space; px -> em is 1/ppem (the
                // design-unit scale upem/ppem cancels the /upem). The
                // unit square's y runs top-to-bottom, em y runs up, so
                // the height scale is negative.
                double leftEm = penEm + xOffEm + bm.left / upem;
                double topEm = yOffEm + bm.top / upem;
                double wEm = (double)bm.width / bm.ppem;
                double hEm = (double)bm.height / bm.ppem;
                ShapedDrawItem item;
                item.kind = ShapedDrawItem::Bitmap;
                item.bitmapMat = matMul(
                    devMat, matMul(matTranslate(leftEm, topEm),
                                   matScale(wEm, -hEm)));
                item.bitmap = std::move(bm);
                items.push_back(std::move(item));
                clipPb.rect({leftEm, topEm - hEm}, wEm, hEm);
            } else {
                addOutline(g.gid, penEm, xOffEm, yOffEm, true, Color());
            }
        }
        double advEm = i < advanceOverrideEm.size() ? advanceOverrideEm[i]
                                                    : g.xAdvance / upem;
        penEm += advEm + letterSpacingEm;
    }
    if (outlinePath) *outlinePath = outlinePb.path;
    if (clipPath) *clipPath = clipPb.path;
    return penEm;
}
// Paint draw items in order. Foreground runs go through fillForeground
// (the caller's solid/gradient/pattern fill); COLR layers use their CPAL
// color and bitmap glyphs blit their RGBA, both scaled by alphaScale
// (fill opacity / ExtGState alpha).
void drawShapedItems(Canvas& cv, const std::vector<ShapedDrawItem>& items,
                     double alphaScale,
                     const std::function<void(const Path&)>& fillForeground) {
    for (const ShapedDrawItem& item : items) {
        switch (item.kind) {
            case ShapedDrawItem::Foreground:
                if (fillForeground) fillForeground(item.path);
                break;
            case ShapedDrawItem::ColorLayer: {
                Paint paint;
                paint.kind = PaintSpec::Solid;
                paint.color = item.color;
                cv.fillPath(item.path, paint, false, alphaScale);
                break;
            }
            case ShapedDrawItem::Bitmap:
                cv.drawImage(item.bitmap.rgba.data(), item.bitmap.width,
                             item.bitmap.height, item.bitmapMat, alphaScale);
                break;
        }
    }
}
// ---------------------------------------------------------------- XML (SVG)
struct XmlNode {
    std::string name;  // local name, namespace prefix stripped
    std::map<std::string, std::string> attrs;
    std::vector<XmlNode> children;
    std::string text;  // concatenated character data
    const std::string* attr(const char* n) const {
        auto it = attrs.find(n);
        return it == attrs.end() ? nullptr : &it->second;
    }
    std::string attrOr(const char* n, const std::string& dflt) const {
        const std::string* v = attr(n);
        return v ? *v : dflt;
    }
};
std::string xmlDecodeEntities(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    std::string out;
    for (size_t i = 0; i < s.size();) {
        if (s[i] != '&') { out += s[i++]; continue; }
        size_t semi = s.find(';', i);
        if (semi == std::string::npos || semi - i > 12) { out += s[i++]; continue; }
        std::string ent = s.substr(i + 1, semi - i - 1);
        i = semi + 1;
        if (ent == "amp") out += '&';
        else if (ent == "lt") out += '<';
        else if (ent == "gt") out += '>';
        else if (ent == "quot") out += '"';
        else if (ent == "apos") out += '\'';
        else if (ent == "nbsp") out += "\xC2\xA0";
        else if (!ent.empty() && ent[0] == '#') {
            uint32_t cp = (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X'))
                              ? (uint32_t)std::strtoul(ent.c_str() + 2, nullptr, 16)
                              : (uint32_t)std::strtoul(ent.c_str() + 1, nullptr, 10);
            if (cp == 0) cp = 0xFFFD;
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
        } else {
            out += '&'; out += ent; out += ';';
        }
    }
    return out;
}
bool parseXml(const uint8_t* d, size_t n, XmlNode& root) {
    std::string s((const char*)d, n);
    size_t i = 0;
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
        (unsigned char)s[2] == 0xBF) i = 3;
    std::vector<XmlNode*> stack;
    root.name = "#document";
    stack.push_back(&root);
    auto localName = [](std::string nm) {
        size_t colon = nm.rfind(':');
        return colon == std::string::npos ? nm : nm.substr(colon + 1);
    };
    while (i < s.size()) {
        size_t lt = s.find('<', i);
        if (lt == std::string::npos) {
            stack.back()->text += xmlDecodeEntities(s.substr(i));
            break;
        }
        if (lt > i) stack.back()->text += xmlDecodeEntities(s.substr(i, lt - i));
        i = lt;
        if (s.compare(i, 4, "<!--") == 0) {
            size_t e = s.find("-->", i + 4);
            i = e == std::string::npos ? s.size() : e + 3;
        } else if (s.compare(i, 9, "<![CDATA[") == 0) {
            size_t e = s.find("]]>", i + 9);
            if (e == std::string::npos) { stack.back()->text += s.substr(i + 9); break; }
            stack.back()->text += s.substr(i + 9, e - i - 9);
            i = e + 3;
        } else if (s.compare(i, 2, "<?") == 0) {
            size_t e = s.find("?>", i + 2);
            i = e == std::string::npos ? s.size() : e + 2;
        } else if (s.compare(i, 2, "<!") == 0) {  // DOCTYPE etc.
            size_t j = i + 2;
            int bracket = 0;
            while (j < s.size()) {
                if (s[j] == '[') ++bracket;
                else if (s[j] == ']') --bracket;
                else if (s[j] == '>' && bracket <= 0) break;
                ++j;
            }
            i = j < s.size() ? j + 1 : s.size();
        } else if (s.compare(i, 2, "</") == 0) {
            size_t e = s.find('>', i + 2);
            if (e == std::string::npos) break;
            std::string nm = localName(trimStr(s.substr(i + 2, e - i - 2)));
            // pop to matching open tag (tolerant of mismatches)
            for (size_t k = stack.size(); k-- > 1;) {
                if (stack[k]->name == nm) { stack.resize(k); break; }
            }
            i = e + 1;
        } else {
            size_t j = i + 1;
            while (j < s.size() && !std::isspace((unsigned char)s[j]) && s[j] != '>' && s[j] != '/') ++j;
            std::string nm = localName(s.substr(i + 1, j - i - 1));
            if (nm.empty()) { ++i; continue; }
            stack.back()->children.push_back(XmlNode());
            XmlNode* node = &stack.back()->children.back();
            node->name = nm;
            bool selfClose = false;
            while (j < s.size()) {
                while (j < s.size() && std::isspace((unsigned char)s[j])) ++j;
                if (j >= s.size()) break;
                if (s[j] == '>') { ++j; break; }
                if (s[j] == '/' && j + 1 < s.size() && s[j + 1] == '>') {
                    selfClose = true; j += 2; break;
                }
                size_t as = j;
                while (j < s.size() && !std::isspace((unsigned char)s[j]) && s[j] != '=' &&
                       s[j] != '>' && s[j] != '/') ++j;
                std::string aname = s.substr(as, j - as);
                while (j < s.size() && std::isspace((unsigned char)s[j])) ++j;
                std::string aval;
                if (j < s.size() && s[j] == '=') {
                    ++j;
                    while (j < s.size() && std::isspace((unsigned char)s[j])) ++j;
                    if (j < s.size() && (s[j] == '"' || s[j] == '\'')) {
                        char q = s[j++];
                        size_t vs = j;
                        while (j < s.size() && s[j] != q) ++j;
                        aval = s.substr(vs, j - vs);
                        if (j < s.size()) ++j;
                    } else {
                        size_t vs = j;
                        while (j < s.size() && !std::isspace((unsigned char)s[j]) && s[j] != '>') ++j;
                        aval = s.substr(vs, j - vs);
                    }
                }
                if (!aname.empty()) {
                    node->attrs[aname] = xmlDecodeEntities(aval);
                    // also index by local name (xlink:href -> href)
                    std::string ln = localName(aname);
                    if (ln != aname && !node->attrs.count(ln))
                        node->attrs[ln] = xmlDecodeEntities(aval);
                }
                if (j == as) ++j;  // progress guard
            }
            i = j;
            if (!selfClose) stack.push_back(node);
        }
    }
    return !root.children.empty();
}
const XmlNode* findFirst(const XmlNode& node, const char* name) {
    if (node.name == name) return &node;
    for (const XmlNode& c : node.children)
        if (const XmlNode* r = findFirst(c, name)) return r;
    return nullptr;
}

// SVG length: number with optional unit; % of ref; em/ex vs fontSize.
double svgLength(const std::string& sIn, double ref, double fontSize, double dflt = 0) {
    std::string s = trimStr(sIn);
    if (s.empty()) return dflt;
    double v;
    size_t used = parseNum(s.c_str(), s.size(), v);
    if (!used) return dflt;
    std::string unit = lowerStr(trimStr(s.substr(used)));
    if (unit == "%") return v / 100.0 * ref;
    if (unit == "pt") return v * 96.0 / 72.0;
    if (unit == "pc") return v * 16.0;
    if (unit == "mm") return v * 96.0 / 25.4;
    if (unit == "cm") return v * 96.0 / 2.54;
    if (unit == "in") return v * 96.0;
    if (unit == "em") return v * fontSize;
    if (unit == "ex") return v * fontSize * 0.5;
    return v;  // px / unitless
}
bool svgLengthIsPercent(const std::string& s) {
    std::string t = trimStr(s);
    return !t.empty() && t.back() == '%';
}
Mat parseSvgTransform(const std::string& s) {
    Mat result;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (std::isspace((unsigned char)s[i]) || s[i] == ',')) ++i;
        size_t start = i;
        while (i < s.size() && std::isalpha((unsigned char)s[i])) ++i;
        if (i == start) { ++i; continue; }
        std::string fn = s.substr(start, i - start);
        size_t lp = s.find('(', i), rp = s.find(')', i);
        if (lp == std::string::npos || rp == std::string::npos) break;
        std::vector<double> a = parseNumList(s.substr(lp + 1, rp - lp - 1));
        i = rp + 1;
        Mat m;
        if (fn == "matrix" && a.size() >= 6) {
            m.a = a[0]; m.b = a[1]; m.c = a[2]; m.d = a[3]; m.e = a[4]; m.f = a[5];
        } else if (fn == "translate" && !a.empty()) {
            m = matTranslate(a[0], a.size() > 1 ? a[1] : 0);
        } else if (fn == "scale" && !a.empty()) {
            m = matScale(a[0], a.size() > 1 ? a[1] : a[0]);
        } else if (fn == "rotate" && !a.empty()) {
            m = matRotateDeg(a[0]);
            if (a.size() >= 3)
                m = matMul(matTranslate(a[1], a[2]), matMul(m, matTranslate(-a[1], -a[2])));
        } else if (fn == "skewX" && !a.empty()) {
            m.c = std::tan(a[0] * kPi / 180.0);
        } else if (fn == "skewY" && !a.empty()) {
            m.b = std::tan(a[0] * kPi / 180.0);
        } else continue;
        result = matMul(result, m);
    }
    return result;
}
// preserveAspectRatio: viewBox -> viewport rect (vx,vy,vw,vh)
Mat viewBoxTransform(double vbx, double vby, double vbw, double vbh,
                     double vx, double vy, double vw, double vh,
                     const std::string& par) {
    if (vbw <= 0 || vbh <= 0) return matTranslate(vx, vy);
    std::string p = trimStr(par);
    if (p == "none")
        return matMul(matTranslate(vx, vy),
                      matMul(matScale(vw / vbw, vh / vbh), matTranslate(-vbx, -vby)));
    bool slice = p.find("slice") != std::string::npos;
    double s = slice ? std::max(vw / vbw, vh / vbh) : std::min(vw / vbw, vh / vbh);
    double tx = vx - vbx * s, ty = vy - vby * s;
    if (p.find("xMid") != std::string::npos) tx += (vw - vbw * s) / 2;
    else if (p.find("xMax") != std::string::npos) tx += vw - vbw * s;
    if (p.find("YMid") != std::string::npos) ty += (vh - vbh * s) / 2;
    else if (p.find("YMax") != std::string::npos) ty += vh - vbh * s;
    return matMul(matTranslate(tx, ty), matScale(s, s));
}

// CSS: simple rules from <style> (tag/.class/#id/combos, descendant).
struct CssRule {
    std::vector<std::string> selectorParts;  // descendant chain, last = subject
    int specificity = 0;
    int order = 0;
    std::map<std::string, std::string> decls;
};
std::map<std::string, std::string> parseDecls(const std::string& s) {
    std::map<std::string, std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t semi = s.find(';', i);
        std::string part = s.substr(i, semi == std::string::npos ? std::string::npos : semi - i);
        i = semi == std::string::npos ? s.size() : semi + 1;
        size_t colon = part.find(':');
        if (colon == std::string::npos) continue;
        std::string prop = lowerStr(trimStr(part.substr(0, colon)));
        std::string val = trimStr(part.substr(colon + 1));
        // strip !important (we treat everything as important, order decides)
        size_t bang = val.find('!');
        if (bang != std::string::npos) val = trimStr(val.substr(0, bang));
        if (!prop.empty() && !val.empty()) out[prop] = val;
    }
    return out;
}
void parseCss(const std::string& cssIn, std::vector<CssRule>& rules, int& order) {
    std::string css;
    for (size_t i = 0; i < cssIn.size();) {  // strip comments
        if (cssIn.compare(i, 2, "/*") == 0) {
            size_t e = cssIn.find("*/", i + 2);
            i = e == std::string::npos ? cssIn.size() : e + 2;
        } else css += cssIn[i++];
    }
    size_t i = 0;
    while (i < css.size()) {
        size_t brace = css.find('{', i);
        if (brace == std::string::npos) break;
        std::string selectors = css.substr(i, brace - i);
        size_t close = css.find('}', brace);
        if (close == std::string::npos) break;
        std::string body = css.substr(brace + 1, close - brace - 1);
        i = close + 1;
        if (trimStr(selectors).empty() || trimStr(selectors)[0] == '@') continue;
        auto decls = parseDecls(body);
        if (decls.empty()) continue;
        size_t sp = 0;
        while (sp <= selectors.size()) {
            size_t comma = selectors.find(',', sp);
            std::string sel = trimStr(selectors.substr(
                sp, comma == std::string::npos ? std::string::npos : comma - sp));
            sp = comma == std::string::npos ? selectors.size() + 1 : comma + 1;
            if (sel.empty()) continue;
            // strip pseudo classes/elements; skip interactive ones
            if (sel.find(":hover") != std::string::npos ||
                sel.find(":focus") != std::string::npos ||
                sel.find(":active") != std::string::npos) continue;
            std::string clean;
            for (size_t k = 0; k < sel.size();) {
                if (sel[k] == ':') {
                    while (k < sel.size() && (std::isalnum((unsigned char)sel[k]) || sel[k] == '-' || sel[k] == ':')) ++k;
                    if (k < sel.size() && sel[k] == '(') {
                        int depth = 0;
                        while (k < sel.size()) {
                            if (sel[k] == '(') ++depth;
                            else if (sel[k] == ')' && --depth == 0) { ++k; break; }
                            ++k;
                        }
                    }
                } else clean += sel[k++];
            }
            CssRule rule;
            rule.order = order++;
            rule.decls = decls;
            // split descendant chain on whitespace / '>' / '+' / '~' (approx)
            std::string cur;
            for (char c : clean) {
                if (std::isspace((unsigned char)c) || c == '>' || c == '+' || c == '~') {
                    if (!cur.empty()) { rule.selectorParts.push_back(cur); cur.clear(); }
                } else cur += c;
            }
            if (!cur.empty()) rule.selectorParts.push_back(cur);
            if (rule.selectorParts.empty()) continue;
            for (const std::string& part : rule.selectorParts) {
                for (char c : part) {
                    if (c == '#') rule.specificity += 100;
                    else if (c == '.') rule.specificity += 10;
                }
                if (!part.empty() && std::isalpha((unsigned char)part[0])) rule.specificity += 1;
            }
            rules.push_back(rule);
        }
    }
}
bool matchSimpleSelector(const std::string& sel, const XmlNode& node) {
    size_t i = 0;
    if (i < sel.size() && (std::isalpha((unsigned char)sel[i]) || sel[i] == '*')) {
        size_t s = i;
        while (i < sel.size() && (std::isalnum((unsigned char)sel[i]) || sel[i] == '-' || sel[i] == '*')) ++i;
        std::string tag = sel.substr(s, i - s);
        if (tag != "*" && lowerStr(tag) != lowerStr(node.name)) return false;
    }
    std::string classes = node.attrOr("class", "");
    while (i < sel.size()) {
        if (sel[i] == '.' || sel[i] == '#') {
            char kind = sel[i++];
            size_t s = i;
            while (i < sel.size() && (std::isalnum((unsigned char)sel[i]) || sel[i] == '-' || sel[i] == '_')) ++i;
            std::string name = sel.substr(s, i - s);
            if (kind == '#') {
                if (node.attrOr("id", "") != name) return false;
            } else {
                bool found = false;
                size_t p = 0;
                while (p < classes.size()) {
                    size_t sp = classes.find_first_of(" \t\n", p);
                    std::string one = classes.substr(p, sp == std::string::npos ? std::string::npos : sp - p);
                    if (one == name) found = true;
                    if (sp == std::string::npos) break;
                    p = sp + 1;
                }
                if (!found) return false;
            }
        } else if (sel[i] == '[') {
            size_t e = sel.find(']', i);
            if (e == std::string::npos) return false;
            std::string inner = trimStr(sel.substr(i + 1, e - i - 1));
            size_t eq = inner.find('=');
            if (eq == std::string::npos) {
                if (!node.attr(inner.c_str())) return false;
            } else {
                std::string an = trimStr(inner.substr(0, eq));
                std::string av = trimStr(inner.substr(eq + 1));
                if (av.size() >= 2 && (av.front() == '"' || av.front() == '\''))
                    av = av.substr(1, av.size() - 2);
                if (node.attrOr(an.c_str(), "\x01") != av) return false;
            }
            i = e + 1;
        } else ++i;
    }
    return true;
}
bool matchSelector(const CssRule& rule, const XmlNode& node,
                   const std::vector<const XmlNode*>& ancestors) {
    const auto& parts = rule.selectorParts;
    if (!matchSimpleSelector(parts.back(), node)) return false;
    size_t ai = ancestors.size();
    for (size_t pi = parts.size() - 1; pi-- > 0;) {
        bool found = false;
        while (ai > 0) {
            --ai;
            if (matchSimpleSelector(parts[pi], *ancestors[ai])) { found = true; break; }
        }
        if (!found) return false;
    }
    return true;
}

struct SvgStyle {
    PaintSpec fill;    // default black (set in ctor-like init below)
    PaintSpec stroke;  // default none
    double fillOpacity = 1, strokeOpacity = 1, opacity = 1;
    double strokeWidth = 1;
    int linecap = CapButt, linejoin = JoinMiter;
    double miterLimit = 4;
    std::vector<double> dash;
    double dashOffset = 0;
    bool fillEvenOdd = false;
    double fontSize = 16;
    int textAnchor = 0;  // 0 start, 1 middle, 2 end
    double letterSpacing = 0;
    std::string fontFamily;
    int fontWeight = 400;
    bool fontItalic = false;
    bool directionRtl = false;
    Color color{0, 0, 0, 1};
    std::string clipPathId;
    std::string filterId;  // not inherited
    std::string maskId;    // not inherited
    std::string markerStartId, markerMidId, markerEndId;  // inherited
    PaintSpec contextFill, contextStroke;  // for marker content
    bool hasContext = false;
    bool displayNone = false;
    bool visibilityHidden = false;
    SvgStyle() {
        fill.kind = PaintSpec::Solid;
        fill.color = Color{0, 0, 0, 1};
        stroke.kind = PaintSpec::None;
    }
};

struct SvgRenderer {
    Canvas& cv;
    std::map<std::string, const XmlNode*> byId;
    std::vector<CssRule> rules;
    std::vector<std::string> useStack;
    std::string warnings;
    double vpW = 512, vpH = 512;  // current viewport in user units (for %)
    explicit SvgRenderer(Canvas& c) : cv(c) {}
    void warn(const std::string& w) {
        if (warnings.find(w) == std::string::npos) {
            if (!warnings.empty()) warnings += "; ";
            warnings += w;
        }
    }
    // @font-face { font-family: X; src: url(data:font/ttf;base64,...) }
    void registerFontFaces(const std::string& css) {
        size_t pos = 0;
        while ((pos = css.find("@font-face", pos)) != std::string::npos) {
            size_t brace = css.find('{', pos);
            size_t close = css.find('}', brace);
            if (brace == std::string::npos || close == std::string::npos) break;
            auto decls = parseDecls(css.substr(brace + 1, close - brace - 1));
            pos = close + 1;
            auto famIt = decls.find("font-family");
            auto srcIt = decls.find("src");
            if (famIt == decls.end() || srcIt == decls.end()) continue;
            std::string family = trimStr(famIt->second);
            if (family.size() >= 2 && (family.front() == '"' || family.front() == '\''))
                family = family.substr(1, family.size() - 2);
            const std::string& src = srcIt->second;
            size_t urlPos = src.find("url(");
            if (urlPos == std::string::npos) continue;
            size_t rp = src.find(')', urlPos);
            std::string url = trimStr(src.substr(urlPos + 4, rp - urlPos - 4));
            if (url.size() >= 2 && (url.front() == '"' || url.front() == '\''))
                url = url.substr(1, url.size() - 2);
            if (startsWith(url, "data:")) {
                size_t comma = url.find(',');
                if (comma == std::string::npos) continue;
                std::string meta = lowerStr(url.substr(5, comma - 5));
                if (meta.find("woff") != std::string::npos) {
                    warn("SVG @font-face WOFF/WOFF2 not supported");
                    continue;
                }
                std::vector<uint8_t> bytes = base64Decode(url.substr(comma + 1));
                if (!bytes.empty())
                    starfont::registerFontData(family, bytes.data(), bytes.size());
            } else if (url.find("://") == std::string::npos) {
                // Relative font file.
                if (FILE* f = std::fopen(url.c_str(), "rb")) {
                    std::fseek(f, 0, SEEK_END);
                    long sz = std::ftell(f);
                    std::fseek(f, 0, SEEK_SET);
                    if (sz > 0 && sz < (64L << 20)) {
                        std::vector<uint8_t> bytes((size_t)sz);
                        if (std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size())
                            starfont::registerFontData(family, bytes.data(), bytes.size());
                    }
                    std::fclose(f);
                }
            }
        }
    }
    void index(const XmlNode& node, int& order) {
        if (const std::string* id = node.attr("id")) byId[*id] = &node;
        if (node.name == "style") {
            parseCss(node.text, rules, order);
            registerFontFaces(node.text);
        }
        for (const XmlNode& c : node.children) index(c, order);
    }
    // Build a GradientDef from a linear/radialGradient element (href chain).
    std::shared_ptr<GradientDef> gradientDef(const XmlNode& node, int depth = 0) {
        auto g = std::make_shared<GradientDef>();
        g->radial = node.name == "radialGradient";
        std::vector<const XmlNode*> chain;
        const XmlNode* cur = &node;
        for (int i = 0; cur && i < 8; ++i) {
            chain.push_back(cur);
            const std::string* href = cur->attr("href");
            if (!href || href->empty() || (*href)[0] != '#') break;
            auto it = byId.find(href->substr(1));
            cur = it == byId.end() ? nullptr : it->second;
        }
        // Attributes: nearest in chain wins; stops from first with stops.
        auto getAttr = [&](const char* n) -> const std::string* {
            for (const XmlNode* c : chain)
                if (const std::string* v = c->attr(n)) return v;
            return nullptr;
        };
        const std::string* units = getAttr("gradientUnits");
        g->userSpace = units && *units == "userSpaceOnUse";
        double ref = std::sqrt(vpW * vpW + vpH * vpH) / std::sqrt(2.0);
        auto coord = [&](const char* n, double dflt, double refLen) {
            const std::string* v = getAttr(n);
            if (!v) return dflt;
            if (!g->userSpace) {
                if (svgLengthIsPercent(*v)) return svgLength(*v, 1, 16);
                double num;
                return parseNum(v->c_str(), v->size(), num) ? num : dflt;
            }
            return svgLength(*v, refLen, 16, dflt);
        };
        if (!g->radial) {
            g->x1 = coord("x1", 0, vpW); g->y1 = coord("y1", 0, vpH);
            g->x2 = coord("x2", g->userSpace ? vpW : 1, vpW);
            g->y2 = coord("y2", 0, vpH);
        } else {
            g->cx = coord("cx", g->userSpace ? vpW / 2 : 0.5, vpW);
            g->cy = coord("cy", g->userSpace ? vpH / 2 : 0.5, vpH);
            g->r = coord("r", g->userSpace ? ref / 2 : 0.5, ref);
            g->fx = coord("fx", g->cx, vpW);
            g->fy = coord("fy", g->cy, vpH);
        }
        if (const std::string* sm = getAttr("spreadMethod")) {
            if (*sm == "reflect") g->spread = 1;
            else if (*sm == "repeat") g->spread = 2;
        }
        if (const std::string* gt = getAttr("gradientTransform"))
            g->transform = parseSvgTransform(*gt);
        for (const XmlNode* c : chain) {
            bool anyStop = false;
            for (const XmlNode& child : c->children) {
                if (child.name != "stop") continue;
                anyStop = true;
                double offset = 0;
                if (const std::string* o = child.attr("offset"))
                    offset = svgLengthIsPercent(*o) ? svgLength(*o, 1, 16)
                                                     : std::strtod(o->c_str(), nullptr);
                Color col{0, 0, 0, 1};
                double stopOpacity = 1;
                auto decls = parseDecls(child.attrOr("style", ""));
                std::string sc = child.attrOr("stop-color", "");
                if (decls.count("stop-color")) sc = decls["stop-color"];
                if (!sc.empty()) parseCssColor(sc, col);
                std::string so = child.attrOr("stop-opacity", "");
                if (decls.count("stop-opacity")) so = decls["stop-opacity"];
                if (!so.empty()) stopOpacity = clampd(std::strtod(so.c_str(), nullptr), 0, 1);
                col.a *= stopOpacity;
                offset = clampd(offset, 0, 1);
                if (!g->stops.empty()) offset = std::max(offset, g->stops.back().first);
                g->stops.push_back({offset, col});
            }
            if (anyStop) break;
        }
        if (g->stops.empty()) g->stops.push_back({0, Color{0, 0, 0, 1}});
        if (g->stops.size() == 1) g->stops.push_back({1, g->stops[0].second});
        (void)depth;
        return g;
    }
    PaintSpec parsePaint(const std::string& valueIn, const SvgStyle& style) {
        std::string v = trimStr(valueIn);
        PaintSpec spec;
        std::string lv = lowerStr(v);
        if (lv == "none") { spec.kind = PaintSpec::None; return spec; }
        if (lv == "currentcolor") {
            spec.kind = PaintSpec::Solid; spec.color = style.color; return spec;
        }
        if (lv == "context-fill" && style.hasContext) return style.contextFill;
        if (lv == "context-stroke" && style.hasContext) return style.contextStroke;
        if (startsWith(lv, "url(")) {
            size_t lp = v.find('('), rp = v.find(')', lp);
            std::string inner = trimStr(v.substr(lp + 1, rp - lp - 1));
            if (inner.size() >= 2 && (inner.front() == '"' || inner.front() == '\''))
                inner = inner.substr(1, inner.size() - 2);
            std::string fallback = rp != std::string::npos ? trimStr(v.substr(rp + 1)) : "";
            if (!inner.empty() && inner[0] == '#') {
                auto it = byId.find(inner.substr(1));
                if (it != byId.end() &&
                    (it->second->name == "linearGradient" || it->second->name == "radialGradient")) {
                    spec.kind = PaintSpec::Gradient;
                    spec.grad = gradientDef(*it->second);
                    return spec;
                }
                if (it != byId.end() && it->second->name == "pattern") {
                    spec.kind = PaintSpec::Pattern;
                    spec.patternNode = it->second;
                    if (!fallback.empty() && lowerStr(fallback) != "none") {
                        Color c;
                        if (parseCssColor(fallback, c)) spec.color = c;
                    }
                    return spec;
                }
            }
            if (!fallback.empty() && lowerStr(fallback) != "none") {
                Color c;
                if (parseCssColor(fallback, c)) {
                    spec.kind = PaintSpec::Solid; spec.color = c; return spec;
                }
            }
            spec.kind = PaintSpec::None;
            return spec;
        }
        Color c;
        if (parseCssColor(v, c)) { spec.kind = PaintSpec::Solid; spec.color = c; return spec; }
        spec.kind = PaintSpec::None;
        return spec;
    }
    void applyDecl(SvgStyle& st, const std::string& prop, const std::string& val) {
        double ref = std::sqrt(vpW * vpW + vpH * vpH) / std::sqrt(2.0);
        if (prop == "fill") st.fill = parsePaint(val, st);
        else if (prop == "stroke") st.stroke = parsePaint(val, st);
        else if (prop == "color") { Color c; if (parseCssColor(val, c)) st.color = c; }
        else if (prop == "fill-opacity") st.fillOpacity = clampd(std::strtod(val.c_str(), nullptr), 0, 1);
        else if (prop == "stroke-opacity") st.strokeOpacity = clampd(std::strtod(val.c_str(), nullptr), 0, 1);
        else if (prop == "opacity") st.opacity = clampd(std::strtod(val.c_str(), nullptr), 0, 1);
        else if (prop == "stroke-width") st.strokeWidth = std::max(0.0, svgLength(val, ref, st.fontSize, 1));
        else if (prop == "stroke-linecap") {
            std::string v = lowerStr(val);
            st.linecap = v == "round" ? CapRound : v == "square" ? CapSquare : CapButt;
        } else if (prop == "stroke-linejoin") {
            std::string v = lowerStr(val);
            st.linejoin = v == "round" ? JoinRound : v == "bevel" ? JoinBevel : JoinMiter;
        } else if (prop == "stroke-miterlimit") st.miterLimit = std::max(1.0, std::strtod(val.c_str(), nullptr));
        else if (prop == "stroke-dasharray") {
            st.dash.clear();
            if (lowerStr(trimStr(val)) != "none") {
                // lengths may carry units; parse token by token
                size_t i = 0;
                while (i < val.size()) {
                    while (i < val.size() && (std::isspace((unsigned char)val[i]) || val[i] == ',')) ++i;
                    size_t s = i;
                    while (i < val.size() && !std::isspace((unsigned char)val[i]) && val[i] != ',') ++i;
                    if (i > s) st.dash.push_back(std::max(0.0, svgLength(val.substr(s, i - s), ref, st.fontSize)));
                }
                if (st.dash.size() % 2 == 1) {
                    std::vector<double> dup = st.dash;
                    st.dash.insert(st.dash.end(), dup.begin(), dup.end());
                }
            }
        } else if (prop == "stroke-dashoffset") st.dashOffset = svgLength(val, ref, st.fontSize);
        else if (prop == "fill-rule" || prop == "clip-rule")
            st.fillEvenOdd = lowerStr(val) == "evenodd";
        else if (prop == "font-size") {
            std::string v = lowerStr(trimStr(val));
            static const std::map<std::string, double> sizes = {
                {"xx-small", 9}, {"x-small", 10}, {"small", 13}, {"medium", 16},
                {"large", 18}, {"x-large", 24}, {"xx-large", 32}};
            auto it = sizes.find(v);
            if (it != sizes.end()) st.fontSize = it->second;
            else if (v == "smaller") st.fontSize /= 1.2;
            else if (v == "larger") st.fontSize *= 1.2;
            else st.fontSize = std::max(0.0, svgLength(val, vpH, st.fontSize, st.fontSize));
        } else if (prop == "text-anchor") {
            std::string v = lowerStr(val);
            st.textAnchor = v == "middle" ? 1 : v == "end" ? 2 : 0;
        } else if (prop == "letter-spacing")
            st.letterSpacing = lowerStr(val) == "normal" ? 0 : svgLength(val, ref, st.fontSize);
        else if (prop == "font-family") st.fontFamily = val;
        else if (prop == "font-weight") {
            std::string v = lowerStr(trimStr(val));
            if (v == "bold" || v == "bolder") st.fontWeight = 700;
            else if (v == "normal") st.fontWeight = 400;
            else if (v == "lighter") st.fontWeight = 300;
            else {
                int w = std::atoi(v.c_str());
                if (w > 0) st.fontWeight = w;
            }
        } else if (prop == "font-style") {
            std::string v = lowerStr(val);
            st.fontItalic = v.find("italic") != std::string::npos ||
                            v.find("oblique") != std::string::npos;
        } else if (prop == "font") {
            // Shorthand: [style] [weight] size[/line-height] family...
            std::string v = val;
            std::string lv = lowerStr(v);
            if (lv.find("italic") != std::string::npos ||
                lv.find("oblique") != std::string::npos) st.fontItalic = true;
            if (lv.find("bold") != std::string::npos) st.fontWeight = 700;
            // Find size token (number with unit or keyword), family is rest.
            size_t i = 0;
            while (i < v.size()) {
                size_t sp = v.find_first_of(" \t", i);
                std::string tok = v.substr(i, sp == std::string::npos
                                                  ? std::string::npos : sp - i);
                double num;
                if (parseNum(tok.c_str(), tok.size(), num) &&
                    (tok.find_first_of("0123456789") != std::string::npos) &&
                    (tok.find("px") != std::string::npos ||
                     tok.find("pt") != std::string::npos ||
                     tok.find("em") != std::string::npos ||
                     tok.find('/') != std::string::npos ||
                     tok.back() == '%' || std::isdigit((unsigned char)tok.back()))) {
                    applyDecl(st, "font-size", tok.substr(0, tok.find('/')));
                    if (sp != std::string::npos)
                        st.fontFamily = trimStr(v.substr(sp + 1));
                    break;
                }
                if (sp == std::string::npos) break;
                i = sp + 1;
            }
        } else if (prop == "direction")
            st.directionRtl = lowerStr(trimStr(val)) == "rtl";
        else if (prop == "filter" || prop == "mask") {
            std::string v = trimStr(val);
            std::string& dst = prop == "filter" ? st.filterId : st.maskId;
            size_t hash = v.find('#');
            size_t rp = v.find(')', hash);
            if (hash != std::string::npos && rp != std::string::npos)
                dst = v.substr(hash + 1, rp - hash - 1);
            else if (lowerStr(v) == "none") dst.clear();
        } else if (prop == "marker" || prop == "marker-start" ||
                   prop == "marker-mid" || prop == "marker-end") {
            std::string v = trimStr(val);
            std::string id;
            size_t hash = v.find('#');
            size_t rp = v.find(')', hash);
            if (hash != std::string::npos && rp != std::string::npos)
                id = v.substr(hash + 1, rp - hash - 1);
            if (prop == "marker" || prop == "marker-start") st.markerStartId = id;
            if (prop == "marker" || prop == "marker-mid") st.markerMidId = id;
            if (prop == "marker" || prop == "marker-end") st.markerEndId = id;
        }
        else if (prop == "display") st.displayNone = lowerStr(val) == "none";
        else if (prop == "visibility") {
            std::string v = lowerStr(val);
            st.visibilityHidden = v == "hidden" || v == "collapse";
        } else if (prop == "clip-path") {
            std::string v = trimStr(val);
            size_t hash = v.find('#');
            size_t rp = v.find(')', hash);
            if (hash != std::string::npos && rp != std::string::npos)
                st.clipPathId = v.substr(hash + 1, rp - hash - 1);
            else if (lowerStr(v) == "none") st.clipPathId.clear();
        }
    }
    SvgStyle computeStyle(const XmlNode& node, const SvgStyle& parent,
                          const std::vector<const XmlNode*>& ancestors) {
        SvgStyle st = parent;
        st.opacity = 1;           // opacity is not inherited
        st.clipPathId.clear();    // clip-path is not inherited
        st.filterId.clear();      // filter/mask are not inherited
        st.maskId.clear();
        st.displayNone = false;
        // presentation attributes (lowest priority)
        static const char* presAttrs[] = {
            "fill", "fill-opacity", "fill-rule", "stroke", "stroke-opacity",
            "stroke-width", "stroke-linecap", "stroke-linejoin", "stroke-miterlimit",
            "stroke-dasharray", "stroke-dashoffset", "opacity", "color",
            "font-size", "font-family", "font-weight", "font-style", "font",
            "text-anchor", "letter-spacing", "display", "visibility",
            "clip-path", "clip-rule", "filter", "mask", "marker",
            "marker-start", "marker-mid", "marker-end", "direction"};
        for (const char* a : presAttrs)
            if (const std::string* v = node.attr(a)) applyDecl(st, a, *v);
        // stylesheet rules in specificity/order
        std::vector<const CssRule*> matched;
        for (const CssRule& r : rules)
            if (matchSelector(r, node, ancestors)) matched.push_back(&r);
        std::sort(matched.begin(), matched.end(), [](const CssRule* a, const CssRule* b) {
            return a->specificity != b->specificity ? a->specificity < b->specificity
                                                    : a->order < b->order;
        });
        for (const CssRule* r : matched)
            for (const auto& kv : r->decls) applyDecl(st, kv.first, kv.second);
        // inline style wins
        if (const std::string* v = node.attr("style"))
            for (const auto& kv : parseDecls(*v)) applyDecl(st, kv.first, kv.second);
        return st;
    }
    // Shape bbox in user space, approximated from device path.
    void pathUserBBox(const Path& path, const Mat& ctm,
                      double& bx, double& by, double& bw, double& bh) {
        double minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
        Mat inv;
        bool ok = matInv(ctm, inv);
        for (const SubPath& sp : path.subs)
            for (Pt p : sp.pts) {
                Pt u = ok ? inv.apply(p) : p;
                minX = std::min(minX, u.x); maxX = std::max(maxX, u.x);
                minY = std::min(minY, u.y); maxY = std::max(maxY, u.y);
            }
        if (minX > maxX) { bx = by = 0; bw = bh = 1; return; }
        bx = minX; by = minY; bw = maxX - minX; bh = maxY - minY;
    }
    void paintShape(const Path& path, const Mat& ctm, const SvgStyle& st, double alpha,
                    const std::vector<const XmlNode*>& ancestors) {
        if (path.empty() || st.visibilityHidden) return;
        double bx, by, bw, bh;
        pathUserBBox(path, ctm, bx, by, bw, bh);
        if (st.fill.kind != PaintSpec::None) {
            Paint p = st.fill.kind == PaintSpec::Pattern
                          ? patternPaint(st.fill, ctm, bx, by, bw, bh, st, ancestors)
                          : resolvePaint(st.fill, ctm, bx, by, bw, bh);
            cv.fillPath(path, p, st.fillEvenOdd, alpha * st.fillOpacity);
        }
        if (st.stroke.kind != PaintSpec::None && st.strokeWidth > 0) {
            Paint p = st.stroke.kind == PaintSpec::Pattern
                          ? patternPaint(st.stroke, ctm, bx, by, bw, bh, st, ancestors)
                          : resolvePaint(st.stroke, ctm, bx, by, bw, bh);
            double scale = ctm.scaleFactor();
            std::vector<double> dashDev;
            for (double v : st.dash) dashDev.push_back(v * scale);
            strokePathOn(cv, path, p, st.strokeWidth * scale, st.linecap, st.linejoin,
                         st.miterLimit, dashDev, st.dashOffset * scale,
                         alpha * st.strokeOpacity);
        }
    }
    // Sub-renderer sharing definitions/styles but drawing to another canvas
    // (filters, masks, patterns, nested images).
    SvgRenderer fork(Canvas& c) {
        SvgRenderer sub(c);
        sub.byId = byId;
        sub.rules = rules;
        sub.useStack = useStack;
        sub.vpW = vpW;
        sub.vpH = vpH;
        return sub;
    }
    std::map<std::string, std::shared_ptr<TileImage>> patternCache;
    Paint patternPaint(const PaintSpec& spec, const Mat& ctm,
                       double bx, double by, double bw, double bh,
                       const SvgStyle& st,
                       const std::vector<const XmlNode*>& ancestors);
    void renderImageNode(const XmlNode& node, const Mat& ctm,
                         const SvgStyle& st, double alpha);
    void renderMarkers(const XmlNode& node, const Mat& ctm,
                       const SvgStyle& st, double alpha,
                       std::vector<const XmlNode*>& ancestors, int depth);
    // Apply <filter> to an offscreen render; returns composited result canvas.
    Canvas applyFilter(const XmlNode& filterNode, const Canvas& source,
                       const Mat& ctm, const SvgStyle& st,
                       double bx, double by, double bw, double bh,
                       const std::vector<const XmlNode*>& ancestors);
    void applyMask(const XmlNode& maskNode, Canvas& target, const Mat& ctm,
                   const SvgStyle& st, double bx, double by, double bw, double bh,
                   std::vector<const XmlNode*>& ancestors, int depth);
    Path buildPathData(const std::string& d, const Mat& ctm);
    Path buildShapePath(const XmlNode& node, const Mat& ctm, const SvgStyle& st);
    void renderText(const XmlNode& node, const Mat& ctm, const SvgStyle& st,
                    double alpha, const std::vector<const XmlNode*>& ancestors);
    void renderNode(const XmlNode& node, const Mat& ctm, const SvgStyle& parentStyle,
                    double alpha, std::vector<const XmlNode*>& ancestors, int depth);
    void renderNodeContent(const XmlNode& node, const Mat& ctm, const SvgStyle& st,
                           double alpha, std::vector<const XmlNode*>& ancestors,
                           int depth);
};

Path SvgRenderer::buildPathData(const std::string& d, const Mat& ctm) {
    PathBuilder pb;
    pb.ctm = ctm;
    size_t i = 0, n = d.size();
    char cmd = 0;
    Pt cur{0, 0}, subStart{0, 0};
    Pt lastCubicCtrl{0, 0}, lastQuadCtrl{0, 0};
    char lastCmd = 0;
    auto skipSep = [&]() {
        while (i < n && (std::isspace((unsigned char)d[i]) || d[i] == ',')) ++i;
    };
    auto readNum = [&](double& v) {
        skipSep();
        size_t used = parseNum(d.c_str() + i, n - i, v);
        if (!used) return false;
        i += used;
        return true;
    };
    auto readFlag = [&](bool& f) {
        skipSep();
        if (i < n && (d[i] == '0' || d[i] == '1')) { f = d[i++] == '1'; return true; }
        return false;
    };
    while (i < n) {
        skipSep();
        if (i >= n) break;
        if (std::isalpha((unsigned char)d[i])) {
            cmd = d[i++];
        } else if (cmd == 'M') cmd = 'L';
        else if (cmd == 'm') cmd = 'l';
        else if (cmd == 0) break;
        bool rel = std::islower((unsigned char)cmd);
        char up = (char)std::toupper((unsigned char)cmd);
        double a, b, c, e, f, g;
        bool ok = true;
        switch (up) {
            case 'Z':
                pb.closePath();
                cur = subStart;
                cmd = 0;
                break;
            case 'M': case 'L': case 'T': {
                ok = readNum(a) && readNum(b);
                if (!ok) break;
                Pt p = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                if (up == 'M') { pb.moveTo(p); subStart = p; }
                else if (up == 'L') pb.lineTo(p);
                else {
                    Pt ctrl = (lastCmd == 'Q' || lastCmd == 'T')
                                  ? Pt{2 * cur.x - lastQuadCtrl.x, 2 * cur.y - lastQuadCtrl.y}
                                  : cur;
                    pb.quadTo(ctrl, p);
                    lastQuadCtrl = ctrl;
                }
                cur = p;
                break;
            }
            case 'H': case 'V': {
                ok = readNum(a);
                if (!ok) break;
                Pt p = up == 'H' ? Pt{rel ? cur.x + a : a, cur.y}
                                 : Pt{cur.x, rel ? cur.y + a : a};
                pb.lineTo(p);
                cur = p;
                break;
            }
            case 'C': {
                ok = readNum(a) && readNum(b) && readNum(c) && readNum(e) && readNum(f) && readNum(g);
                if (!ok) break;
                Pt p1 = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                Pt p2 = rel ? Pt{cur.x + c, cur.y + e} : Pt{c, e};
                Pt p3 = rel ? Pt{cur.x + f, cur.y + g} : Pt{f, g};
                pb.cubicTo(p1, p2, p3);
                lastCubicCtrl = p2;
                cur = p3;
                break;
            }
            case 'S': {
                ok = readNum(a) && readNum(b) && readNum(c) && readNum(e);
                if (!ok) break;
                Pt p1 = (lastCmd == 'C' || lastCmd == 'S')
                            ? Pt{2 * cur.x - lastCubicCtrl.x, 2 * cur.y - lastCubicCtrl.y}
                            : cur;
                Pt p2 = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                Pt p3 = rel ? Pt{cur.x + c, cur.y + e} : Pt{c, e};
                pb.cubicTo(p1, p2, p3);
                lastCubicCtrl = p2;
                cur = p3;
                break;
            }
            case 'Q': {
                ok = readNum(a) && readNum(b) && readNum(c) && readNum(e);
                if (!ok) break;
                Pt p1 = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                Pt p2 = rel ? Pt{cur.x + c, cur.y + e} : Pt{c, e};
                pb.quadTo(p1, p2);
                lastQuadCtrl = p1;
                cur = p2;
                break;
            }
            case 'A': {
                double rx, ry, rot;
                bool large = false, sweep = false;
                ok = readNum(rx) && readNum(ry) && readNum(rot) &&
                     readFlag(large) && readFlag(sweep) && readNum(a) && readNum(b);
                if (!ok) break;
                Pt p = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                pb.arcTo(rx, ry, rot, large, sweep, p);
                cur = p;
                break;
            }
            default:
                ok = false;
                break;
        }
        if (!ok) break;
        lastCmd = up;
    }
    return pb.path;
}

Path SvgRenderer::buildShapePath(const XmlNode& node, const Mat& ctm, const SvgStyle& st) {
    PathBuilder pb;
    pb.ctm = ctm;
    double refDiag = std::sqrt(vpW * vpW + vpH * vpH) / std::sqrt(2.0);
    auto len = [&](const char* name, double ref, double dflt = 0) {
        const std::string* v = node.attr(name);
        return v ? svgLength(*v, ref, st.fontSize, dflt) : dflt;
    };
    const std::string& nm = node.name;
    if (nm == "path") {
        return buildPathData(node.attrOr("d", ""), ctm);
    } else if (nm == "rect") {
        double x = len("x", vpW), y = len("y", vpH);
        double w = len("width", vpW), h = len("height", vpH);
        if (w <= 0 || h <= 0) return Path();
        double rx = len("rx", vpW, -1), ry = len("ry", vpH, -1);
        if (rx < 0 && ry < 0) rx = ry = 0;
        else if (rx < 0) rx = ry;
        else if (ry < 0) ry = rx;
        rx = std::min(rx, w / 2); ry = std::min(ry, h / 2);
        if (rx <= 0 || ry <= 0) {
            pb.rect({x, y}, w, h);
        } else {
            pb.moveTo({x + rx, y});
            pb.lineTo({x + w - rx, y});
            pb.arcTo(rx, ry, 0, false, true, {x + w, y + ry});
            pb.lineTo({x + w, y + h - ry});
            pb.arcTo(rx, ry, 0, false, true, {x + w - rx, y + h});
            pb.lineTo({x + rx, y + h});
            pb.arcTo(rx, ry, 0, false, true, {x, y + h - ry});
            pb.lineTo({x, y + ry});
            pb.arcTo(rx, ry, 0, false, true, {x + rx, y});
            pb.closePath();
        }
    } else if (nm == "circle" || nm == "ellipse") {
        double cx = len("cx", vpW), cy = len("cy", vpH);
        double rx = nm == "circle" ? len("r", refDiag) : len("rx", vpW);
        double ry = nm == "circle" ? rx : len("ry", vpH);
        if (rx <= 0 || ry <= 0) return Path();
        const double k = 0.5522847498307936;
        pb.moveTo({cx + rx, cy});
        pb.cubicTo({cx + rx, cy + k * ry}, {cx + k * rx, cy + ry}, {cx, cy + ry});
        pb.cubicTo({cx - k * rx, cy + ry}, {cx - rx, cy + k * ry}, {cx - rx, cy});
        pb.cubicTo({cx - rx, cy - k * ry}, {cx - k * rx, cy - ry}, {cx, cy - ry});
        pb.cubicTo({cx + k * rx, cy - ry}, {cx + rx, cy - k * ry}, {cx + rx, cy});
        pb.closePath();
    } else if (nm == "line") {
        pb.moveTo({len("x1", vpW), len("y1", vpH)});
        pb.lineTo({len("x2", vpW), len("y2", vpH)});
    } else if (nm == "polyline" || nm == "polygon") {
        std::vector<double> pts = parseNumList(node.attrOr("points", ""));
        for (size_t i = 0; i + 1 < pts.size(); i += 2) {
            if (i == 0) pb.moveTo({pts[i], pts[i + 1]});
            else pb.lineTo({pts[i], pts[i + 1]});
        }
        if (nm == "polygon") pb.closePath();
    }
    return pb.path;
}

void SvgRenderer::renderText(const XmlNode& node, const Mat& ctm, const SvgStyle& st,
                             double alpha, const std::vector<const XmlNode*>& ancestors) {
    // fill:none still paints COLR/bitmap color glyphs (and text stroke);
    // only foreground outlines use the fill paint.
    if (st.visibilityHidden) return;
    // Collect runs: (text, x, y, style) honoring tspan positioning.
    struct Run { std::string text; double x, y; SvgStyle style; bool hasPos; };
    std::vector<Run> runs;
    double penX = 0, penY = 0;
    bool hasPen = false;
    std::function<void(const XmlNode&, const SvgStyle&)> walk =
        [&](const XmlNode& n, const SvgStyle& nst) {
            double ref = std::sqrt(vpW * vpW + vpH * vpH) / std::sqrt(2.0);
            if (const std::string* v = n.attr("x")) {
                std::vector<double> xs = parseNumList(*v);
                if (!xs.empty()) { penX = xs[0]; hasPen = true; }
            }
            if (const std::string* v = n.attr("y")) {
                std::vector<double> ys = parseNumList(*v);
                if (!ys.empty()) { penY = ys[0]; hasPen = true; }
            }
            if (const std::string* v = n.attr("dx")) penX += svgLength(*v, ref, nst.fontSize);
            if (const std::string* v = n.attr("dy")) penY += svgLength(*v, ref, nst.fontSize);
            std::string t = n.text;
            // collapse whitespace like XML default
            std::string collapsed;
            bool lastSpace = true;
            for (char c : t) {
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                    if (!lastSpace) collapsed += ' ';
                    lastSpace = true;
                } else { collapsed += c; lastSpace = false; }
            }
            if (!collapsed.empty() && collapsed != " ")
                runs.push_back({collapsed, penX, penY, nst, hasPen});
            for (const XmlNode& c : n.children) {
                if (c.name == "tspan" || c.name == "a" || c.name == "textPath") {
                    SvgStyle cst = computeStyle(c, nst, ancestors);
                    walk(c, cst);
                }
            }
        };
    walk(node, st);
    bool usedStrokeFont = false;
    for (const Run& run : runs) {
        if (run.style.fontSize <= 0) continue;
        // Real font first (system / @font-face), stroke font as fallback.
        std::shared_ptr<starfont::Font> font = starfont::findSystemFont(
            run.style.fontFamily, run.style.fontWeight >= 600,
            run.style.fontItalic);
        if (font) {
            auto glyphs = starfont::shapeUtf8(*font, run.text,
                                              run.style.directionRtl);
            double upem = font->unitsPerEm() > 0 ? font->unitsPerEm() : 1000;
            double widthUser = starfont::shapedWidth(glyphs) / upem *
                                   run.style.fontSize +
                               run.style.letterSpacing * (double)glyphs.size();
            double startX = run.x;
            if (run.style.textAnchor == 1) startX -= widthUser / 2;
            else if (run.style.textAnchor == 2) startX -= widthUser;
            Mat emMat = matMul(matTranslate(startX, run.y),
                               matScale(run.style.fontSize, -run.style.fontSize));
            Path path;  // flattened outlines, for stroking
            std::vector<ShapedDrawItem> items;
            buildShapedDrawItems(*font, glyphs, ctm, emMat,
                                 run.style.fontSize > 0
                                     ? run.style.letterSpacing /
                                           run.style.fontSize
                                     : 0,
                                 {}, items, &path);
            double bx = startX, by = run.y - run.style.fontSize;
            Paint paint = run.style.fill.kind == PaintSpec::Pattern
                              ? patternPaint(run.style.fill, ctm, bx, by,
                                             widthUser, run.style.fontSize,
                                             run.style, ancestors)
                              : resolvePaint(run.style.fill, ctm, bx, by,
                                             widthUser, run.style.fontSize);
            drawShapedItems(cv, items, alpha * run.style.fillOpacity,
                            [&](const Path& fg) {
                                cv.fillPath(fg, paint, false,
                                            alpha * run.style.fillOpacity);
                            });
            if (run.style.stroke.kind != PaintSpec::None &&
                run.style.strokeWidth > 0) {
                Paint sp = run.style.stroke.kind == PaintSpec::Pattern
                               ? patternPaint(run.style.stroke, ctm, bx, by,
                                              widthUser, run.style.fontSize,
                                              run.style, ancestors)
                               : resolvePaint(run.style.stroke, ctm, bx, by,
                                              widthUser, run.style.fontSize);
                strokePathOn(cv, path, sp,
                             run.style.strokeWidth * ctm.scaleFactor(),
                             run.style.linecap, run.style.linejoin,
                             run.style.miterLimit, std::vector<double>(), 0,
                             alpha * run.style.strokeOpacity);
            }
            continue;
        }
        usedStrokeFont = true;
        double unit = run.style.fontSize / 7.0;  // glyph grid unit in user units
        double widthUnits = textWidthUnits(run.text);
        double widthUser = widthUnits * unit +
                           run.style.letterSpacing * (double)utf8Decode(run.text).size();
        double startX = run.x;
        if (run.style.textAnchor == 1) startX -= widthUser / 2;
        else if (run.style.textAnchor == 2) startX -= widthUser;
        Mat mat = matMul(ctm, matMul(matTranslate(startX, run.y), matScale(unit, -unit)));
        double bx = startX, by = run.y - run.style.fontSize;
        Paint paint = resolvePaint(run.style.fill, ctm, bx, by, widthUser, run.style.fontSize);
        double strokeW = 0.55 * unit * ctm.scaleFactor();
        drawText(cv, run.text, mat, paint, strokeW, alpha * run.style.fillOpacity);
        if (run.style.stroke.kind != PaintSpec::None && run.style.strokeWidth > 0) {
            Paint sp = resolvePaint(run.style.stroke, ctm, bx, by, widthUser, run.style.fontSize);
            drawText(cv, run.text, mat, sp,
                     std::max(strokeW, run.style.strokeWidth * ctm.scaleFactor()),
                     alpha * run.style.strokeOpacity);
        }
    }
    if (usedStrokeFont)
    warn("SVG text rendered with built-in stroke font (best-effort)");
}

void SvgRenderer::renderNode(const XmlNode& node, const Mat& ctmIn,
                             const SvgStyle& parentStyle, double alphaIn,
                             std::vector<const XmlNode*>& ancestors, int depth) {
    if (depth > 64) return;
    SvgStyle st = computeStyle(node, parentStyle, ancestors);
    if (st.displayNone) return;
    Mat ctm = ctmIn;
    if (const std::string* tr = node.attr("transform"))
        ctm = matMul(ctm, parseSvgTransform(*tr));
    double alpha = alphaIn * st.opacity;
    // clip-path
    std::vector<uint8_t> savedClip;
    bool clipped = false;
    if (!st.clipPathId.empty()) {
        auto it = byId.find(st.clipPathId);
        if (it != byId.end() && it->second->name == "clipPath") {
            savedClip = cv.clip;
            clipped = true;
            const XmlNode& cp = *it->second;
            Mat clipCtm = ctm;
            if (const std::string* tr = cp.attr("transform"))
                clipCtm = matMul(clipCtm, parseSvgTransform(*tr));
            Path clipPath;
            for (const XmlNode& child : cp.children) {
                SvgStyle cst = computeStyle(child, st, ancestors);
                Mat childCtm = clipCtm;
                if (const std::string* tr = child.attr("transform"))
                    childCtm = matMul(childCtm, parseSvgTransform(*tr));
                Path p;
                if (child.name == "use") {
                    const std::string* href = child.attr("href");
                    if (href && !href->empty() && (*href)[0] == '#') {
                        auto tit = byId.find(href->substr(1));
                        if (tit != byId.end()) p = buildShapePath(*tit->second, childCtm, cst);
                    }
                } else {
                    p = buildShapePath(child, childCtm, cst);
                }
                for (SubPath& sp : p.subs) clipPath.subs.push_back(sp);
            }
            cv.intersectClip(clipPath, st.fillEvenOdd);
        }
    }
    const std::string& nm = node.name;
    // filter / mask: render offscreen, process, composite.
    const XmlNode* filterNode = nullptr;
    const XmlNode* maskNode = nullptr;
    if (!st.filterId.empty()) {
        auto it = byId.find(st.filterId);
        if (it != byId.end() && it->second->name == "filter") filterNode = it->second;
    }
    if (!st.maskId.empty()) {
        auto it = byId.find(st.maskId);
        if (it != byId.end() && it->second->name == "mask") maskNode = it->second;
    }
    bool isDef = nm == "defs" || nm == "filter" || nm == "mask" ||
                 nm == "pattern" || nm == "marker" || nm == "clipPath" ||
                 nm == "linearGradient" || nm == "radialGradient";
    if ((filterNode || maskNode) && !isDef) {
        Canvas off;
        off.W = cv.W; off.H = cv.H; off.SS = cv.SS;
        off.px.assign(cv.px.size(), 0);
        SvgRenderer sub = fork(off);
        ancestors.push_back(&node);
        sub.renderNodeContent(node, ctm, st, alphaIn, ancestors, depth);
        ancestors.pop_back();
        if (!sub.warnings.empty()) warn(sub.warnings);
        // Element bbox in user space from rendered alpha (for filter/mask
        // objectBoundingBox regions).
        double bx = 0, by = 0, bw = vpW, bh = vpH;
        {
            int minX = off.sw(), minY = off.sh(), maxX = -1, maxY = -1;
            for (int y = 0; y < off.sh(); ++y)
                for (int x = 0; x < off.sw(); ++x)
                    if (off.px[((size_t)y * off.sw() + x) * 4 + 3] > 0) {
                        minX = std::min(minX, x); maxX = std::max(maxX, x);
                        minY = std::min(minY, y); maxY = std::max(maxY, y);
                    }
            Mat inv;
            if (maxX >= 0 && matInv(ctm, inv)) {
                Pt corners[4] = {inv.apply({(double)minX, (double)minY}),
                                 inv.apply({(double)maxX + 1, (double)minY}),
                                 inv.apply({(double)maxX + 1, (double)maxY + 1}),
                                 inv.apply({(double)minX, (double)maxY + 1})};
                double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
                for (Pt c : corners) {
                    x0 = std::min(x0, c.x); x1 = std::max(x1, c.x);
                    y0 = std::min(y0, c.y); y1 = std::max(y1, c.y);
                }
                bx = x0; by = y0; bw = x1 - x0; bh = y1 - y0;
            }
        }
        Canvas result = off;
        if (filterNode)
            result = applyFilter(*filterNode, off, ctm, st, bx, by, bw, bh,
                                 ancestors);
        if (maskNode)
            applyMask(*maskNode, result, ctm, st, bx, by, bw, bh, ancestors,
                      depth);
        cv.compositeFrom(result, st.opacity);
        if (clipped) cv.clip = savedClip;
        return;
    }
    ancestors.push_back(&node);
    renderNodeContent(node, ctm, st, alpha, ancestors, depth);
    ancestors.pop_back();
    if (clipped) cv.clip = savedClip;
}

void SvgRenderer::renderNodeContent(const XmlNode& node, const Mat& ctm,
                                    const SvgStyle& st, double alpha,
                                    std::vector<const XmlNode*>& ancestors,
                                    int depth) {
    const std::string& nm = node.name;
    if (nm == "svg" || nm == "symbol") {
        double x = 0, y = 0, w = vpW, h = vpH;
        if (depth > 0 || nm == "symbol") {
            x = svgLength(node.attrOr("x", "0"), vpW, st.fontSize);
            y = svgLength(node.attrOr("y", "0"), vpH, st.fontSize);
            w = svgLength(node.attrOr("width", ""), vpW, st.fontSize, vpW);
            h = svgLength(node.attrOr("height", ""), vpH, st.fontSize, vpH);
        }
        Mat inner = matMul(ctm, matTranslate(x, y));
        double savedVpW = vpW, savedVpH = vpH;
        if (const std::string* vb = node.attr("viewBox")) {
            std::vector<double> v = parseNumList(*vb);
            if (v.size() >= 4 && v[2] > 0 && v[3] > 0) {
                inner = matMul(inner, viewBoxTransform(v[0], v[1], v[2], v[3], 0, 0, w, h,
                                                       node.attrOr("preserveAspectRatio", "")));
                vpW = v[2]; vpH = v[3];
            }
        }
        for (const XmlNode& c : node.children)
            renderNode(c, inner, st, alpha, ancestors, depth + 1);
        vpW = savedVpW; vpH = savedVpH;
    } else if (nm == "g" || nm == "a" || nm == "switch" || nm == "#document") {
        for (const XmlNode& c : node.children)
            renderNode(c, ctm, st, alpha, ancestors, depth + 1);
    } else if (nm == "use") {
        const std::string* href = node.attr("href");
        if (href && !href->empty() && (*href)[0] == '#') {
            std::string id = href->substr(1);
            auto it = byId.find(id);
            if (it != byId.end() &&
                std::find(useStack.begin(), useStack.end(), id) == useStack.end()) {
                double x = svgLength(node.attrOr("x", "0"), vpW, st.fontSize);
                double y = svgLength(node.attrOr("y", "0"), vpH, st.fontSize);
                const XmlNode& target = *it->second;
                useStack.push_back(id);
                if (target.name == "symbol" || target.name == "svg") {
                    double w = svgLength(node.attrOr("width", "0"), vpW, st.fontSize);
                    double h = svgLength(node.attrOr("height", "0"), vpH, st.fontSize);
                    // synthesize viewport via a wrapper transform
                    Mat inner = matMul(ctm, matTranslate(x, y));
                    double savedVpW = vpW, savedVpH = vpH;
                    if (const std::string* vb = target.attr("viewBox")) {
                        std::vector<double> v = parseNumList(*vb);
                        if (v.size() >= 4 && v[2] > 0 && v[3] > 0 && w > 0 && h > 0) {
                            inner = matMul(inner, viewBoxTransform(
                                v[0], v[1], v[2], v[3], 0, 0, w, h,
                                target.attrOr("preserveAspectRatio", "")));
                            vpW = v[2]; vpH = v[3];
                        }
                    }
                    for (const XmlNode& c : target.children)
                        renderNode(c, inner, st, alpha, ancestors, depth + 1);
                    vpW = savedVpW; vpH = savedVpH;
                } else {
                    renderNode(target, matMul(ctm, matTranslate(x, y)), st, alpha,
                               ancestors, depth + 1);
                }
                useStack.pop_back();
            }
        }
    } else if (nm == "path" || nm == "rect" || nm == "circle" || nm == "ellipse" ||
               nm == "line" || nm == "polyline" || nm == "polygon") {
        Path path = buildShapePath(node, ctm, st);
        paintShape(path, ctm, st, alpha, ancestors);
        if (!st.markerStartId.empty() || !st.markerMidId.empty() ||
            !st.markerEndId.empty())
            renderMarkers(node, ctm, st, alpha, ancestors, depth);
    } else if (nm == "text") {
        renderText(node, ctm, st, alpha, ancestors);
    } else if (nm == "image") {
        renderImageNode(node, ctm, st, alpha);
    } else if (nm == "defs" || nm == "title" || nm == "desc" || nm == "metadata" ||
               nm == "style" || nm == "linearGradient" || nm == "radialGradient" ||
               nm == "clipPath" || nm == "pattern" || nm == "marker" ||
               nm == "filter" || nm == "mask" || nm == "font-face") {
        // definitions only; rendered on reference
    } else {
        // Unknown container: render children (foreignObject etc. skipped
        // naturally since their children are HTML, shapes still drawn).
        for (const XmlNode& c : node.children)
            renderNode(c, ctm, st, alpha, ancestors, depth + 1);
    }
}

// ---------------------------------------------------------------- SVG features
bool renderSvgBytes(const uint8_t* d, size_t n, int reqW, int reqH,
                    StarRasterImage& out);
// Load an SVG href: data URI, or a relative file (resolved against the
// current directory / STARPLAYER_SVG_BASE). Absolute paths and file://
// URLs require STARPLAYER_SVG_ALLOW_EXTERNAL=1. http(s) is not fetched.
bool loadSvgHref(const std::string& href, std::vector<uint8_t>& bytes,
                 std::string& mime, std::string& err) {
    if (startsWith(href, "data:")) {
        size_t comma = href.find(',');
        if (comma == std::string::npos) { err = "bad data URI"; return false; }
        std::string meta = lowerStr(href.substr(5, comma - 5));
        size_t semi = meta.find(';');
        mime = semi == std::string::npos ? meta : meta.substr(0, semi);
        std::string payload = href.substr(comma + 1);
        if (meta.find("base64") != std::string::npos) {
            bytes = base64Decode(payload);
        } else {
            // Percent-encoded text (common for nested SVG).
            std::string decoded;
            for (size_t i = 0; i < payload.size(); ++i) {
                if (payload[i] == '%' && i + 2 < payload.size() &&
                    std::isxdigit((unsigned char)payload[i + 1]) &&
                    std::isxdigit((unsigned char)payload[i + 2])) {
                    decoded += (char)std::strtoul(payload.substr(i + 1, 2).c_str(),
                                                  nullptr, 16);
                    i += 2;
                } else decoded += payload[i];
            }
            bytes.assign(decoded.begin(), decoded.end());
        }
        return !bytes.empty();
    }
    if (href.find("://") != std::string::npos &&
        !startsWith(href, "file://")) {
        err = "remote SVG resources are not fetched";
        return false;
    }
    std::string path = href;
    bool absolute = false;
    if (startsWith(path, "file://")) {
        path = path.substr(7);
        if (startsWith(path, "localhost/")) path = path.substr(9);
        absolute = true;
    }
    if (!path.empty() && (path[0] == '/' || path[0] == '\\' ||
                          (path.size() > 2 && path[1] == ':')))
        absolute = true;
    const char* allowExt = std::getenv("STARPLAYER_SVG_ALLOW_EXTERNAL");
    if (absolute && !(allowExt && std::string(allowExt) == "1")) {
        err = "absolute SVG resource paths need STARPLAYER_SVG_ALLOW_EXTERNAL=1";
        return false;
    }
    std::vector<std::string> candidates;
    if (const char* base = std::getenv("STARPLAYER_SVG_BASE"))
        if (*base && !absolute) candidates.push_back(std::string(base) + "/" + path);
    candidates.push_back(path);
    for (const std::string& cand : candidates) {
        FILE* f = std::fopen(cand.c_str(), "rb");
        if (!f) continue;
        std::fseek(f, 0, SEEK_END);
        long sz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (sz <= 0 || sz > (128L << 20)) { std::fclose(f); continue; }
        bytes.assign((size_t)sz, 0);
        bool ok = std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size();
        std::fclose(f);
        if (ok) return true;
    }
    err = "SVG resource not found: " + path;
    return false;
}
// Decode href bytes to an image; nested SVG renders at the requested size.
bool decodeSvgHrefImage(const std::vector<uint8_t>& bytes, const std::string& mime,
                        int reqW, int reqH, DecodedImage& out, std::string& err) {
    bool isSvg = mime.find("svg") != std::string::npos ||
                 StarIsSvg(bytes.data(), bytes.size()) ||
                 StarIsSvgz(bytes.data(), bytes.size());
    if (isSvg) {
        StarRasterImage img;
        if (!StarRenderSvg(bytes.data(), bytes.size(), std::max(1, reqW),
                           std::max(1, reqH), img)) {
            err = img.error;
            return false;
        }
        out.w = img.width;
        out.h = img.height;
        out.rgba.assign(img.bgra.size(), 0);
        for (size_t i = 0; i + 3 < img.bgra.size(); i += 4) {
            out.rgba[i] = img.bgra[i + 2];
            out.rgba[i + 1] = img.bgra[i + 1];
            out.rgba[i + 2] = img.bgra[i];
            out.rgba[i + 3] = img.bgra[i + 3];
        }
        return true;
    }
    return decodeRasterImage(bytes.data(), bytes.size(), out, err);
}

Paint SvgRenderer::patternPaint(const PaintSpec& spec, const Mat& ctm,
                                double bx, double by, double bw, double bh,
                                const SvgStyle& st,
                                const std::vector<const XmlNode*>& ancestors) {
    Paint paint;
    paint.kind = PaintSpec::Solid;
    paint.color = spec.color;  // fallback
    const XmlNode* node = spec.patternNode;
    if (!node) return paint;
    // href chain: attributes/children from nearest definition that has them.
    std::vector<const XmlNode*> chain;
    const XmlNode* cur = node;
    for (int i = 0; cur && i < 8; ++i) {
        chain.push_back(cur);
        const std::string* href = cur->attr("href");
        if (!href || href->empty() || (*href)[0] != '#') break;
        auto it = byId.find(href->substr(1));
        cur = it == byId.end() ? nullptr : it->second;
    }
    auto getAttr = [&](const char* name) -> const std::string* {
        for (const XmlNode* c : chain)
            if (const std::string* v = c->attr(name)) return v;
        return nullptr;
    };
    const XmlNode* contentNode = nullptr;
    for (const XmlNode* c : chain)
        if (!c->children.empty()) { contentNode = c; break; }
    if (!contentNode) return paint;
    bool unitsObb = true;
    if (const std::string* u = getAttr("patternUnits"))
        unitsObb = *u != "userSpaceOnUse";
    bool contentObb = false;
    if (const std::string* u = getAttr("patternContentUnits"))
        contentObb = *u == "objectBoundingBox";
    auto coord = [&](const char* name, double dflt, double bboxOrigin,
                     double bboxSize, double vp) {
        const std::string* v = getAttr(name);
        if (!v) return dflt;
        if (unitsObb) {
            double frac = svgLengthIsPercent(*v)
                              ? svgLength(*v, 1, st.fontSize)
                              : std::strtod(v->c_str(), nullptr);
            return bboxOrigin + frac * bboxSize;
        }
        return svgLength(*v, vp, st.fontSize, dflt);
    };
    double tileX = coord("x", unitsObb ? bx : 0, bx, bw, vpW);
    double tileY = coord("y", unitsObb ? by : 0, by, bh, vpH);
    double tileW, tileH;
    {
        const std::string* wv = getAttr("width");
        const std::string* hv = getAttr("height");
        if (unitsObb) {
            tileW = wv ? (svgLengthIsPercent(*wv) ? svgLength(*wv, 1, st.fontSize)
                                                  : std::strtod(wv->c_str(), nullptr)) * bw
                       : 0;
            tileH = hv ? (svgLengthIsPercent(*hv) ? svgLength(*hv, 1, st.fontSize)
                                                  : std::strtod(hv->c_str(), nullptr)) * bh
                       : 0;
        } else {
            tileW = wv ? svgLength(*wv, vpW, st.fontSize) : 0;
            tileH = hv ? svgLength(*hv, vpH, st.fontSize) : 0;
        }
    }
    if (tileW <= 0 || tileH <= 0) return paint;
    Mat patternTransform;
    if (const std::string* pt = getAttr("patternTransform"))
        patternTransform = parseSvgTransform(*pt);
    // Tile raster size from device scale.
    double scaleX = std::sqrt(ctm.a * ctm.a + ctm.b * ctm.b);
    double scaleY = std::sqrt(ctm.c * ctm.c + ctm.d * ctm.d);
    int tilePxW = (int)clampd(std::lround(tileW * scaleX), 1, 2048);
    int tilePxH = (int)clampd(std::lround(tileH * scaleY), 1, 2048);
    std::string cacheKey = std::to_string((uintptr_t)node) + ":" +
                           std::to_string(tilePxW) + "x" + std::to_string(tilePxH) +
                           ":" + std::to_string((int)std::lround(tileX * 16)) +
                           "," + std::to_string((int)std::lround(tileY * 16)) +
                           "," + std::to_string((int)std::lround(tileW * 16)) +
                           "x" + std::to_string((int)std::lround(tileH * 16));
    auto cached = patternCache.find(cacheKey);
    std::shared_ptr<TileImage> tile;
    if (cached != patternCache.end()) {
        tile = cached->second;
    } else {
        Canvas tileCanvas;
        tileCanvas.W = tilePxW;
        tileCanvas.H = tilePxH;
        tileCanvas.SS = 2;
        tileCanvas.px.assign((size_t)tilePxW * 2 * tilePxH * 2 * 4, 0);
        SvgRenderer sub = fork(tileCanvas);
        Mat content;
        if (const std::string* vb = getAttr("viewBox")) {
            std::vector<double> v = parseNumList(*vb);
            if (v.size() >= 4 && v[2] > 0 && v[3] > 0)
                content = viewBoxTransform(v[0], v[1], v[2], v[3], 0, 0, tileW,
                                           tileH,
                                           contentNode->attrOr(
                                               "preserveAspectRatio", ""));
        } else if (contentObb) {
            content = matMul(matScale(bw, bh), matTranslate(-bx / (bw ? bw : 1),
                                                           -by / (bh ? bh : 1)));
            // content coords are bbox fractions; tile origin offset:
            content = matMul(matTranslate(-(tileX - bx), -(tileY - by)),
                             matScale(bw, bh));
        } else {
            content = matTranslate(-tileX, -tileY);
        }
        Mat tileCtm = matMul(
            matScale(tileCanvas.SS * tilePxW / tileW, tileCanvas.SS * tilePxH / tileH),
            content);
        SvgStyle patternStyle = computeStyle(*contentNode, st, ancestors);
        std::vector<const XmlNode*> subAncestors = ancestors;
        subAncestors.push_back(contentNode);
        for (const XmlNode& child : contentNode->children)
            sub.renderNode(child, tileCtm, patternStyle, 1.0, subAncestors, 1);
        if (!sub.warnings.empty()) warn(sub.warnings);
        StarRasterImage img;
        tileCanvas.finish(img);
        tile = std::make_shared<TileImage>();
        tile->w = img.width;
        tile->h = img.height;
        tile->rgba.assign(img.bgra.size(), 0);
        for (size_t i = 0; i + 3 < img.bgra.size(); i += 4) {
            tile->rgba[i] = img.bgra[i + 2];
            tile->rgba[i + 1] = img.bgra[i + 1];
            tile->rgba[i + 2] = img.bgra[i];
            tile->rgba[i + 3] = img.bgra[i + 3];
        }
        patternCache[cacheKey] = tile;
    }
    Mat invCtm, invPt;
    if (!matInv(ctm, invCtm) || !matInv(patternTransform, invPt)) return paint;
    paint.kind = PaintSpec::Pattern;
    paint.tile = tile;
    paint.devToTile = matMul(
        matScale((double)tile->w / tileW, (double)tile->h / tileH),
        matMul(matTranslate(-tileX, -tileY), matMul(invPt, invCtm)));
    return paint;
}

void SvgRenderer::renderImageNode(const XmlNode& node, const Mat& ctm,
                                  const SvgStyle& st, double alpha) {
    if (st.visibilityHidden) return;
    double x = svgLength(node.attrOr("x", "0"), vpW, st.fontSize);
    double y = svgLength(node.attrOr("y", "0"), vpH, st.fontSize);
    double w = svgLength(node.attrOr("width", "0"), vpW, st.fontSize);
    double h = svgLength(node.attrOr("height", "0"), vpH, st.fontSize);
    if (w <= 0 || h <= 0) return;
    const std::string* href = node.attr("href");
    if (!href || href->empty()) return;
    std::vector<uint8_t> bytes;
    std::string mime, err;
    if (!loadSvgHref(*href, bytes, mime, err)) {
        warn("SVG <image>: " + err);
        return;
    }
    double scale = ctm.scaleFactor();
    DecodedImage img;
    if (!decodeSvgHrefImage(bytes, mime, (int)std::lround(w * scale),
                            (int)std::lround(h * scale), img, err)) {
        warn("SVG <image> decode failed: " + err);
        return;
    }
    // preserveAspectRatio within (x,y,w,h)
    Mat par = viewBoxTransform(0, 0, img.w, img.h, x, y, w, h,
                               node.attrOr("preserveAspectRatio", ""));
    Mat mat = matMul(ctm, matMul(par, matScale(img.w, img.h)));
    // Clip to the image viewport unless overflow visible.
    std::vector<uint8_t> savedClip = cv.clip;
    bool slice = node.attrOr("preserveAspectRatio", "").find("slice") !=
                 std::string::npos;
    if (slice) {
        PathBuilder pb;
        pb.ctm = ctm;
        pb.rect({x, y}, w, h);
        cv.intersectClip(pb.path, false);
    }
    cv.drawImage(img.rgba.data(), img.w, img.h, mat, alpha);
    cv.clip = savedClip;
}

// Vertices of a shape for markers, in user space, with tangent directions.
struct MarkerVertex {
    Pt pos;
    double angleIn = 0, angleOut = 0;
    bool hasIn = false, hasOut = false;
};
std::vector<MarkerVertex> collectMarkerVertices(const XmlNode& node,
                                                SvgRenderer& renderer,
                                                const SvgStyle& st) {
    std::vector<MarkerVertex> verts;
    auto addSeg = [&](Pt from, Pt to) {
        double ang = std::atan2(to.y - from.y, to.x - from.x);
        if (!verts.empty() && verts.back().pos.x == from.x &&
            verts.back().pos.y == from.y) {
            verts.back().angleOut = ang;
            verts.back().hasOut = true;
        } else {
            MarkerVertex v;
            v.pos = from;
            v.angleOut = ang;
            v.hasOut = true;
            verts.push_back(v);
        }
        MarkerVertex v;
        v.pos = to;
        v.angleIn = ang;
        v.hasIn = true;
        verts.push_back(v);
    };
    const std::string& nm = node.name;
    if (nm == "line") {
        double ref = std::sqrt(renderer.vpW * renderer.vpW +
                               renderer.vpH * renderer.vpH) / std::sqrt(2.0);
        (void)ref;
        auto len = [&](const char* name, double vp) {
            const std::string* v = node.attr(name);
            return v ? svgLength(*v, vp, st.fontSize) : 0;
        };
        addSeg({len("x1", renderer.vpW), len("y1", renderer.vpH)},
               {len("x2", renderer.vpW), len("y2", renderer.vpH)});
    } else if (nm == "polyline" || nm == "polygon") {
        std::vector<double> pts = parseNumList(node.attrOr("points", ""));
        std::vector<Pt> points;
        for (size_t i = 0; i + 1 < pts.size(); i += 2)
            points.push_back({pts[i], pts[i + 1]});
        for (size_t i = 0; i + 1 < points.size(); ++i)
            addSeg(points[i], points[i + 1]);
        if (nm == "polygon" && points.size() > 2) {
            // Closing segment: last vertex gets angleOut, first gets angleIn.
            double ang = std::atan2(points[0].y - points.back().y,
                                    points[0].x - points.back().x);
            if (!verts.empty()) {
                verts.back().angleOut = ang;
                verts.back().hasOut = true;
            }
            if (!verts.empty()) {
                verts[0].angleIn = ang;
                verts[0].hasIn = true;
            }
        }
    } else if (nm == "path") {
        std::string d = node.attrOr("d", "");
        size_t i = 0, n = d.size();
        char cmd = 0;
        Pt cur{0, 0}, subStart{0, 0};
        Pt lastCubic{0, 0}, lastQuad{0, 0};
        char lastCmd = 0;
        auto skipSep = [&]() {
            while (i < n && (std::isspace((unsigned char)d[i]) || d[i] == ',')) ++i;
        };
        auto readNum = [&](double& v) {
            skipSep();
            size_t used = parseNum(d.c_str() + i, n - i, v);
            if (!used) return false;
            i += used;
            return true;
        };
        auto readFlag = [&](bool& f) {
            skipSep();
            if (i < n && (d[i] == '0' || d[i] == '1')) { f = d[i++] == '1'; return true; }
            return false;
        };
        bool firstInSub = true;
        while (i < n) {
            skipSep();
            if (i >= n) break;
            if (std::isalpha((unsigned char)d[i])) cmd = d[i++];
            else if (cmd == 'M') cmd = 'L';
            else if (cmd == 'm') cmd = 'l';
            else if (cmd == 0) break;
            bool rel = std::islower((unsigned char)cmd);
            char up = (char)std::toupper((unsigned char)cmd);
            double a, b, c, e, f, g;
            bool ok = true;
            Pt from = cur;
            Pt to = cur;
            Pt ctrlIn = cur, ctrlOut = cur;
            bool isVertex = true;
            switch (up) {
                case 'Z':
                    to = subStart;
                    if (cur.x != to.x || cur.y != to.y) {
                        addSeg(cur, to);
                    } else if (!verts.empty()) {
                        verts.back().angleOut = verts[0].angleOut;
                    }
                    cur = subStart;
                    cmd = 0;
                    firstInSub = true;
                    isVertex = false;
                    break;
                case 'M': case 'L': case 'T': {
                    ok = readNum(a) && readNum(b);
                    if (!ok) break;
                    to = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                    if (up == 'M') {
                        subStart = to;
                        MarkerVertex v;
                        v.pos = to;
                        verts.push_back(v);
                        firstInSub = false;
                        isVertex = false;
                    } else if (up == 'T') {
                        ctrlOut = (lastCmd == 'Q' || lastCmd == 'T')
                                      ? Pt{2 * cur.x - lastQuad.x,
                                           2 * cur.y - lastQuad.y}
                                      : cur;
                        ctrlIn = ctrlOut;
                        lastQuad = ctrlOut;
                    }
                    break;
                }
                case 'H': case 'V': {
                    ok = readNum(a);
                    if (!ok) break;
                    to = up == 'H' ? Pt{rel ? cur.x + a : a, cur.y}
                                   : Pt{cur.x, rel ? cur.y + a : a};
                    break;
                }
                case 'C': {
                    ok = readNum(a) && readNum(b) && readNum(c) && readNum(e) &&
                         readNum(f) && readNum(g);
                    if (!ok) break;
                    ctrlOut = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                    ctrlIn = rel ? Pt{cur.x + c, cur.y + e} : Pt{c, e};
                    to = rel ? Pt{cur.x + f, cur.y + g} : Pt{f, g};
                    lastCubic = ctrlIn;
                    break;
                }
                case 'S': {
                    ok = readNum(a) && readNum(b) && readNum(c) && readNum(e);
                    if (!ok) break;
                    ctrlOut = (lastCmd == 'C' || lastCmd == 'S')
                                  ? Pt{2 * cur.x - lastCubic.x,
                                       2 * cur.y - lastCubic.y}
                                  : cur;
                    ctrlIn = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                    to = rel ? Pt{cur.x + c, cur.y + e} : Pt{c, e};
                    lastCubic = ctrlIn;
                    break;
                }
                case 'Q': {
                    ok = readNum(a) && readNum(b) && readNum(c) && readNum(e);
                    if (!ok) break;
                    ctrlOut = ctrlIn = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                    to = rel ? Pt{cur.x + c, cur.y + e} : Pt{c, e};
                    lastQuad = ctrlIn;
                    break;
                }
                case 'A': {
                    double rx, ry, rot;
                    bool large = false, sweep = false;
                    ok = readNum(rx) && readNum(ry) && readNum(rot) &&
                         readFlag(large) && readFlag(sweep) && readNum(a) &&
                         readNum(b);
                    if (!ok) break;
                    to = rel ? Pt{cur.x + a, cur.y + b} : Pt{a, b};
                    ctrlOut = from;
                    ctrlIn = to;
                    break;
                }
                default: ok = false; break;
            }
            if (!ok) break;
            if (isVertex) {
                // Vertex at `to` with in/out tangent angles; merge with the
                // pending start vertex when it has no angleOut yet.
                double angOut = std::atan2(
                    (ctrlOut.y == from.y && ctrlOut.x == from.x ? to.y : ctrlOut.y) - from.y,
                    (ctrlOut.x == from.x && ctrlOut.y == from.y ? to.x : ctrlOut.x) - from.x);
                double angIn = std::atan2(to.y - (ctrlIn.x == to.x && ctrlIn.y == to.y ? from.y : ctrlIn.y),
                                          to.x - (ctrlIn.x == to.x && ctrlIn.y == to.y ? from.x : ctrlIn.x));
                if (!verts.empty() && verts.back().pos.x == from.x &&
                    verts.back().pos.y == from.y && !verts.back().hasOut) {
                    verts.back().angleOut = angOut;
                    verts.back().hasOut = true;
                } else if (firstInSub || verts.empty() ||
                           verts.back().pos.x != from.x ||
                           verts.back().pos.y != from.y) {
                    MarkerVertex v;
                    v.pos = from;
                    v.angleOut = angOut;
                    v.hasOut = true;
                    verts.push_back(v);
                }
                MarkerVertex v;
                v.pos = to;
                v.angleIn = angIn;
                v.hasIn = true;
                verts.push_back(v);
                firstInSub = false;
            }
            cur = to;
            lastCmd = up;
        }
    }
    return verts;
}

void SvgRenderer::renderMarkers(const XmlNode& node, const Mat& ctm,
                                const SvgStyle& st, double alpha,
                                std::vector<const XmlNode*>& ancestors,
                                int depth) {
    if (node.name != "path" && node.name != "line" &&
        node.name != "polyline" && node.name != "polygon")
        return;
    std::vector<MarkerVertex> verts = collectMarkerVertices(node, *this, st);
    for (size_t vi = 0; vi < verts.size(); ++vi) {
        std::string id = vi == 0 ? st.markerStartId
                         : vi + 1 == verts.size() ? st.markerEndId
                                                  : st.markerMidId;
        if (id.empty()) continue;
        auto it = byId.find(id);
        if (it == byId.end() || it->second->name != "marker") continue;
        const XmlNode& marker = *it->second;
        const MarkerVertex& v = verts[vi];
        std::string orient = lowerStr(trimStr(marker.attrOr("orient", "0")));
        double angleDeg = 0;
        if (orient == "auto" || orient == "auto-start-reverse") {
            double ang;
            if (vi == 0) ang = v.hasOut ? v.angleOut : v.angleIn;
            else if (vi + 1 == verts.size()) ang = v.hasIn ? v.angleIn : v.angleOut;
            else if (v.hasIn && v.hasOut) {
                double dx = std::cos(v.angleIn) + std::cos(v.angleOut);
                double dy = std::sin(v.angleIn) + std::sin(v.angleOut);
                ang = (dx == 0 && dy == 0) ? v.angleOut : std::atan2(dy, dx);
            } else ang = v.hasOut ? v.angleOut : v.angleIn;
            angleDeg = ang * 180.0 / kPi;
            if (orient == "auto-start-reverse" && vi == 0) angleDeg += 180;
        } else {
            angleDeg = std::strtod(orient.c_str(), nullptr);
        }
        bool userUnits = marker.attrOr("markerUnits", "strokeWidth") ==
                         "userSpaceOnUse";
        double unitScale = userUnits ? 1.0 : st.strokeWidth;
        double mw = svgLength(marker.attrOr("markerWidth", "3"), vpW,
                              st.fontSize, 3) * unitScale;
        double mh = svgLength(marker.attrOr("markerHeight", "3"), vpH,
                              st.fontSize, 3) * unitScale;
        double refX = svgLength(marker.attrOr("refX", "0"), vpW, st.fontSize);
        double refY = svgLength(marker.attrOr("refY", "0"), vpH, st.fontSize);
        Mat content;
        Pt refViewport{refX * unitScale, refY * unitScale};
        if (const std::string* vb = marker.attr("viewBox")) {
            std::vector<double> vv = parseNumList(*vb);
            if (vv.size() >= 4 && vv[2] > 0 && vv[3] > 0) {
                content = viewBoxTransform(vv[0], vv[1], vv[2], vv[3], 0, 0, mw,
                                           mh,
                                           marker.attrOr("preserveAspectRatio",
                                                         ""));
                refViewport = content.apply({refX, refY});
            } else {
                content = matScale(unitScale, unitScale);
            }
        } else {
            content = matScale(unitScale, unitScale);
        }
        Mat markerMat = matMul(
            ctm,
            matMul(matTranslate(v.pos.x, v.pos.y),
                   matMul(matRotateDeg(angleDeg),
                          matMul(matTranslate(-refViewport.x, -refViewport.y),
                                 content))));
        // Clip to marker viewport (overflow hidden is the default).
        std::vector<uint8_t> savedClip = cv.clip;
        std::string overflow = lowerStr(marker.attrOr("overflow", ""));
        auto decls = parseDecls(marker.attrOr("style", ""));
        if (decls.count("overflow")) overflow = lowerStr(decls["overflow"]);
        if (overflow != "visible") {
            PathBuilder pb;
            pb.ctm = matMul(ctm,
                            matMul(matTranslate(v.pos.x, v.pos.y),
                                   matMul(matRotateDeg(angleDeg),
                                          matTranslate(-refViewport.x,
                                                       -refViewport.y))));
            pb.rect({0, 0}, mw, mh);
            cv.intersectClip(pb.path, false);
        }
        SvgStyle contextStyle = st;
        contextStyle.contextFill = st.fill;
        contextStyle.contextStroke = st.stroke;
        contextStyle.hasContext = true;
        contextStyle.markerStartId.clear();
        contextStyle.markerMidId.clear();
        contextStyle.markerEndId.clear();
        SvgStyle markerStyle = computeStyle(marker, contextStyle, ancestors);
        ancestors.push_back(&marker);
        for (const XmlNode& child : marker.children)
            renderNode(child, markerMat, markerStyle, alpha, ancestors,
                       depth + 1);
        ancestors.pop_back();
        cv.clip = savedClip;
    }
}

// SVG filter primitives on premultiplied BGRA buffers (SS resolution).
struct FilterBuf {
    int w = 0, h = 0;
    std::vector<uint8_t> px;  // premultiplied BGRA
};
FilterBuf makeFilterBuf(int w, int h) {
    FilterBuf b;
    b.w = w; b.h = h;
    b.px.assign((size_t)w * h * 4, 0);
    return b;
}
void filterGaussianBlur(FilterBuf& buf, double sigmaX, double sigmaY,
                        int edgeMode) {  // 0 duplicate, 1 wrap, 2 none
    if (sigmaX <= 0 && sigmaY <= 0) return;
    auto blurAxis = [&](bool horizontal, double sigma) {
        if (sigma <= 0) return;
        int radius = std::max(1, (int)std::ceil(sigma * 3));
        std::vector<double> kernel(2 * radius + 1);
        double sum = 0;
        for (int i = -radius; i <= radius; ++i) {
            kernel[i + radius] = std::exp(-(double)i * i / (2 * sigma * sigma));
            sum += kernel[i + radius];
        }
        for (double& k : kernel) k /= sum;
        FilterBuf src = buf;
        int W = buf.w, H = buf.h;
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                double acc[4] = {0, 0, 0, 0};
                for (int k = -radius; k <= radius; ++k) {
                    int sx = horizontal ? x + k : x;
                    int sy = horizontal ? y : y + k;
                    if (edgeMode == 1) {
                        sx = ((sx % W) + W) % W;
                        sy = ((sy % H) + H) % H;
                    } else if (edgeMode == 2) {
                        if (sx < 0 || sx >= W || sy < 0 || sy >= H) continue;
                    } else {
                        sx = std::min(W - 1, std::max(0, sx));
                        sy = std::min(H - 1, std::max(0, sy));
                    }
                    const uint8_t* p = &src.px[((size_t)sy * W + sx) * 4];
                    double wgt = kernel[k + radius];
                    for (int c = 0; c < 4; ++c) acc[c] += p[c] * wgt;
                }
                uint8_t* dst = &buf.px[((size_t)y * W + x) * 4];
                for (int c = 0; c < 4; ++c)
                    dst[c] = (uint8_t)clampd(std::lround(acc[c]), 0, 255);
            }
        }
    };
    blurAxis(true, sigmaX);
    blurAxis(false, sigmaY);
}
// Perlin noise for feTurbulence.
struct Perlin {
    int perm[512];
    double grad[256][2];
    explicit Perlin(int seed) {
        uint32_t state = (uint32_t)(seed * 2654435761u + 12345u);
        auto nextRand = [&]() {
            state = state * 1664525u + 1013904223u;
            return state;
        };
        int p[256];
        for (int i = 0; i < 256; ++i) p[i] = i;
        for (int i = 255; i > 0; --i) {
            int j = (int)(nextRand() % (uint32_t)(i + 1));
            std::swap(p[i], p[j]);
        }
        for (int i = 0; i < 512; ++i) perm[i] = p[i & 255];
        for (int i = 0; i < 256; ++i) {
            double ang = (nextRand() % 6283) / 1000.0;
            grad[i][0] = std::cos(ang);
            grad[i][1] = std::sin(ang);
        }
    }
    static double fade(double t) { return t * t * t * (t * (t * 6 - 15) + 10); }
    double noise(double x, double y) const {
        int xi = (int)std::floor(x), yi = (int)std::floor(y);
        double xf = x - xi, yf = y - yi;
        auto corner = [&](int dx, int dy) {
            int hash = perm[(perm[(xi + dx) & 255] + yi + dy) & 255];
            return grad[hash][0] * (xf - dx) + grad[hash][1] * (yf - dy);
        };
        double u = fade(xf), v = fade(yf);
        double n00 = corner(0, 0), n10 = corner(1, 0);
        double n01 = corner(0, 1), n11 = corner(1, 1);
        return (n00 + u * (n10 - n00)) * (1 - v) +
               (n01 + u * (n11 - n01)) * v;  // roughly [-1,1]
    }
};

Canvas SvgRenderer::applyFilter(const XmlNode& filterNode, const Canvas& source,
                                const Mat& ctm, const SvgStyle& st,
                                double bx, double by, double bw, double bh,
                                const std::vector<const XmlNode*>& ancestors) {
    int W = source.sw(), H = source.sh();
    // Filter region in device px.
    bool unitsObb = filterNode.attrOr("filterUnits", "objectBoundingBox") !=
                    "userSpaceOnUse";
    bool primObb = filterNode.attrOr("primitiveUnits", "userSpaceOnUse") ==
                   "objectBoundingBox";
    auto regionCoord = [&](const char* name, double dfltFrac, double bboxOrigin,
                           double bboxSize, double vp, bool isSize) {
        const std::string* v = filterNode.attr(name);
        if (!v) return unitsObb ? (isSize ? dfltFrac * bboxSize
                                          : bboxOrigin + dfltFrac * bboxSize)
                                : dfltFrac * vp;
        if (unitsObb) {
            double frac = svgLengthIsPercent(*v)
                              ? svgLength(*v, 1, st.fontSize)
                              : std::strtod(v->c_str(), nullptr);
            return isSize ? frac * bboxSize : bboxOrigin + frac * bboxSize;
        }
        return svgLength(*v, vp, st.fontSize);
    };
    double rx = regionCoord("x", -0.1, bx, bw, vpW, false);
    double ry = regionCoord("y", -0.1, by, bh, vpH, false);
    double rw = regionCoord("width", 1.2, bx, bw, vpW, true);
    double rh = regionCoord("height", 1.2, by, bh, vpH, true);
    Pt rc[4] = {ctm.apply({rx, ry}), ctm.apply({rx + rw, ry}),
                ctm.apply({rx + rw, ry + rh}), ctm.apply({rx, ry + rh})};
    double regionMinX = 1e30, regionMinY = 1e30, regionMaxX = -1e30,
           regionMaxY = -1e30;
    for (Pt c : rc) {
        regionMinX = std::min(regionMinX, c.x);
        regionMaxX = std::max(regionMaxX, c.x);
        regionMinY = std::min(regionMinY, c.y);
        regionMaxY = std::max(regionMaxY, c.y);
    }
    auto clipToRegion = [&](FilterBuf& buf, double subMinX, double subMinY,
                            double subMaxX, double subMaxY) {
        int x0 = (int)std::floor(std::max(regionMinX, subMinX));
        int y0 = (int)std::floor(std::max(regionMinY, subMinY));
        int x1 = (int)std::ceil(std::min(regionMaxX, subMaxX));
        int y1 = (int)std::ceil(std::min(regionMaxY, subMaxY));
        for (int y = 0; y < buf.h; ++y)
            for (int x = 0; x < buf.w; ++x)
                if (x < x0 || x >= x1 || y < y0 || y >= y1) {
                    uint8_t* p = &buf.px[((size_t)y * buf.w + x) * 4];
                    p[0] = p[1] = p[2] = p[3] = 0;
                }
    };
    double scaleX = std::sqrt(ctm.a * ctm.a + ctm.b * ctm.b);
    double scaleY = std::sqrt(ctm.c * ctm.c + ctm.d * ctm.d);
    // Length in primitive units -> device px (x/y variants).
    auto primLenX = [&](const std::string& v, double dflt = 0) {
        if (v.empty()) return dflt;
        if (primObb) {
            double frac = svgLengthIsPercent(v) ? svgLength(v, 1, st.fontSize)
                                                : std::strtod(v.c_str(), nullptr);
            return frac * bw * scaleX;
        }
        return svgLength(v, vpW, st.fontSize, dflt) * scaleX;
    };
    auto primLenY = [&](const std::string& v, double dflt = 0) {
        if (v.empty()) return dflt;
        if (primObb) {
            double frac = svgLengthIsPercent(v) ? svgLength(v, 1, st.fontSize)
                                                : std::strtod(v.c_str(), nullptr);
            return frac * bh * scaleY;
        }
        return svgLength(v, vpH, st.fontSize, dflt) * scaleY;
    };
    std::map<std::string, FilterBuf> results;
    FilterBuf sourceGraphic;
    sourceGraphic.w = W; sourceGraphic.h = H;
    sourceGraphic.px = source.px;
    results["SourceGraphic"] = sourceGraphic;
    FilterBuf sourceAlpha = makeFilterBuf(W, H);
    for (size_t i = 0; i < source.px.size(); i += 4)
        sourceAlpha.px[i + 3] = source.px[i + 3];
    results["SourceAlpha"] = sourceAlpha;
    results["BackgroundImage"] = makeFilterBuf(W, H);
    results["BackgroundAlpha"] = makeFilterBuf(W, H);
    {
        FilterBuf fillPaint = makeFilterBuf(W, H);
        Color c = st.fill.kind == PaintSpec::Solid ? st.fill.color
                                                   : Color{0, 0, 0, 1};
        for (size_t i = 0; i < fillPaint.px.size(); i += 4) {
            fillPaint.px[i] = (uint8_t)std::lround(c.b * c.a * 255);
            fillPaint.px[i + 1] = (uint8_t)std::lround(c.g * c.a * 255);
            fillPaint.px[i + 2] = (uint8_t)std::lround(c.r * c.a * 255);
            fillPaint.px[i + 3] = (uint8_t)std::lround(c.a * 255);
        }
        results["FillPaint"] = fillPaint;
        results["StrokePaint"] = fillPaint;
    }
    FilterBuf last = sourceGraphic;
    auto getInput = [&](const XmlNode& prim, const char* attrName,
                        const FilterBuf& dflt) -> FilterBuf {
        const std::string* in = prim.attr(attrName);
        if (!in || in->empty()) return dflt;
        auto it = results.find(*in);
        return it == results.end() ? makeFilterBuf(W, H) : it->second;
    };
    for (const XmlNode& prim : filterNode.children) {
        const std::string& nm = prim.name;
        FilterBuf out = makeFilterBuf(W, H);
        bool handled = true;
        if (nm == "feGaussianBlur") {
            out = getInput(prim, "in", last);
            std::vector<double> sd = parseNumList(prim.attrOr("stdDeviation", "0"));
            double sx = sd.empty() ? 0 : sd[0];
            double sy = sd.size() > 1 ? sd[1] : sx;
            if (primObb) { sx *= bw * scaleX; sy *= bh * scaleY; }
            else { sx *= scaleX; sy *= scaleY; }
            std::string edge = prim.attrOr("edgeMode", "duplicate");
            int edgeMode = edge == "wrap" ? 1 : edge == "none" ? 2 : 0;
            filterGaussianBlur(out, sx, sy, edgeMode);
        } else if (nm == "feOffset") {
            FilterBuf in = getInput(prim, "in", last);
            int dx = (int)std::lround(primLenX(prim.attrOr("dx", "0")));
            int dy = (int)std::lround(primLenY(prim.attrOr("dy", "0")));
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    int sx = x - dx, sy = y - dy;
                    if (sx < 0 || sx >= W || sy < 0 || sy >= H) continue;
                    std::memcpy(&out.px[((size_t)y * W + x) * 4],
                                &in.px[((size_t)sy * W + sx) * 4], 4);
                }
        } else if (nm == "feFlood") {
            Color c{0, 0, 0, 1};
            auto decls = parseDecls(prim.attrOr("style", ""));
            std::string fc = prim.attrOr("flood-color", "");
            if (decls.count("flood-color")) fc = decls["flood-color"];
            if (!fc.empty()) parseCssColor(fc, c);
            std::string fo = prim.attrOr("flood-opacity", "");
            if (decls.count("flood-opacity")) fo = decls["flood-opacity"];
            if (!fo.empty()) c.a *= clampd(std::strtod(fo.c_str(), nullptr), 0, 1);
            for (size_t i = 0; i < out.px.size(); i += 4) {
                out.px[i] = (uint8_t)std::lround(c.b * c.a * 255);
                out.px[i + 1] = (uint8_t)std::lround(c.g * c.a * 255);
                out.px[i + 2] = (uint8_t)std::lround(c.r * c.a * 255);
                out.px[i + 3] = (uint8_t)std::lround(c.a * 255);
            }
        } else if (nm == "feColorMatrix") {
            FilterBuf in = getInput(prim, "in", last);
            std::string type = prim.attrOr("type", "matrix");
            double m[20] = {1,0,0,0,0, 0,1,0,0,0, 0,0,1,0,0, 0,0,0,1,0};
            std::vector<double> vals = parseNumList(prim.attrOr("values", ""));
            if (type == "matrix" && vals.size() >= 20) {
                for (int i = 0; i < 20; ++i) m[i] = vals[i];
            } else if (type == "saturate") {
                double s = vals.empty() ? 1 : vals[0];
                double mm[20] = {
                    0.213 + 0.787 * s, 0.715 - 0.715 * s, 0.072 - 0.072 * s, 0, 0,
                    0.213 - 0.213 * s, 0.715 + 0.285 * s, 0.072 - 0.072 * s, 0, 0,
                    0.213 - 0.213 * s, 0.715 - 0.715 * s, 0.072 + 0.928 * s, 0, 0,
                    0, 0, 0, 1, 0};
                std::memcpy(m, mm, sizeof(m));
            } else if (type == "hueRotate") {
                double ang = (vals.empty() ? 0 : vals[0]) * kPi / 180.0;
                double c = std::cos(ang), s = std::sin(ang);
                double mm[20] = {
                    0.213 + c * 0.787 - s * 0.213, 0.715 - c * 0.715 - s * 0.715,
                    0.072 - c * 0.072 + s * 0.928, 0, 0,
                    0.213 - c * 0.213 + s * 0.143, 0.715 + c * 0.285 + s * 0.140,
                    0.072 - c * 0.072 - s * 0.283, 0, 0,
                    0.213 - c * 0.213 - s * 0.787, 0.715 - c * 0.715 + s * 0.715,
                    0.072 + c * 0.928 + s * 0.072, 0, 0,
                    0, 0, 0, 1, 0};
                std::memcpy(m, mm, sizeof(m));
            } else if (type == "luminanceToAlpha") {
                double mm[20] = {0,0,0,0,0, 0,0,0,0,0, 0,0,0,0,0,
                                 0.2125, 0.7154, 0.0721, 0, 0};
                std::memcpy(m, mm, sizeof(m));
            }
            for (size_t i = 0; i < in.px.size(); i += 4) {
                // premultiplied BGRA -> RGBA doubles
                double rgba[4] = {in.px[i + 2] / 255.0, in.px[i + 1] / 255.0,
                                  in.px[i] / 255.0, in.px[i + 3] / 255.0};
                double res[4];
                for (int row = 0; row < 4; ++row) {
                    res[row] = m[row * 5] * rgba[0] + m[row * 5 + 1] * rgba[1] +
                               m[row * 5 + 2] * rgba[2] + m[row * 5 + 3] * rgba[3] +
                               m[row * 5 + 4];
                    res[row] = clampd(res[row], 0, 1);
                }
                out.px[i] = (uint8_t)std::lround(res[2] * 255);
                out.px[i + 1] = (uint8_t)std::lround(res[1] * 255);
                out.px[i + 2] = (uint8_t)std::lround(res[0] * 255);
                out.px[i + 3] = (uint8_t)std::lround(res[3] * 255);
            }
        } else if (nm == "feComposite") {
            FilterBuf in1 = getInput(prim, "in", last);
            FilterBuf in2 = getInput(prim, "in2", makeFilterBuf(W, H));
            std::string op = prim.attrOr("operator", "over");
            double k1 = std::strtod(prim.attrOr("k1", "0").c_str(), nullptr);
            double k2 = std::strtod(prim.attrOr("k2", "0").c_str(), nullptr);
            double k3 = std::strtod(prim.attrOr("k3", "0").c_str(), nullptr);
            double k4 = std::strtod(prim.attrOr("k4", "0").c_str(), nullptr);
            for (size_t i = 0; i < out.px.size(); i += 4) {
                double a1 = in1.px[i + 3] / 255.0, a2 = in2.px[i + 3] / 255.0;
                for (int c = 0; c < 4; ++c) {
                    double c1 = in1.px[i + c] / 255.0;
                    double c2 = in2.px[i + c] / 255.0;
                    double v;
                    if (op == "in") v = c1 * a2;
                    else if (op == "out") v = c1 * (1 - a2);
                    else if (op == "atop") v = c1 * a2 + c2 * (1 - a1);
                    else if (op == "xor") v = c1 * (1 - a2) + c2 * (1 - a1);
                    else if (op == "arithmetic")
                        v = k1 * c1 * c2 + k2 * c1 + k3 * c2 + k4;
                    else if (op == "lighter") v = c1 + c2;
                    else v = c1 + c2 * (1 - a1);  // over
                    out.px[i + c] = (uint8_t)clampd(std::lround(v * 255), 0, 255);
                }
            }
        } else if (nm == "feBlend") {
            FilterBuf in1 = getInput(prim, "in", last);
            FilterBuf in2 = getInput(prim, "in2", makeFilterBuf(W, H));
            std::string mode = prim.attrOr("mode", "normal");
            for (size_t i = 0; i < out.px.size(); i += 4) {
                double a1 = in1.px[i + 3] / 255.0, a2 = in2.px[i + 3] / 255.0;
                double ao = a1 + a2 - a1 * a2;
                for (int c = 0; c < 3; ++c) {
                    double c1 = a1 > 0 ? in1.px[i + c] / 255.0 / a1 : 0;
                    double c2 = a2 > 0 ? in2.px[i + c] / 255.0 / a2 : 0;
                    double blended;
                    if (mode == "multiply") blended = c1 * c2;
                    else if (mode == "screen") blended = c1 + c2 - c1 * c2;
                    else if (mode == "darken") blended = std::min(c1, c2);
                    else if (mode == "lighten") blended = std::max(c1, c2);
                    else if (mode == "overlay")
                        blended = c2 < 0.5 ? 2 * c1 * c2
                                           : 1 - 2 * (1 - c1) * (1 - c2);
                    else blended = c1;  // normal
                    double v = a1 * (1 - a2) * c1 + a1 * a2 * blended +
                               (1 - a1) * a2 * c2;
                    out.px[i + c] = (uint8_t)clampd(std::lround(v * 255), 0, 255);
                }
                out.px[i + 3] = (uint8_t)clampd(std::lround(ao * 255), 0, 255);
            }
        } else if (nm == "feMerge") {
            for (const XmlNode& mergeNode : prim.children) {
                if (mergeNode.name != "feMergeNode") continue;
                FilterBuf in = getInput(mergeNode, "in", makeFilterBuf(W, H));
                for (size_t i = 0; i < out.px.size(); i += 4) {
                    double sa = in.px[i + 3] / 255.0;
                    double inv = 1 - sa;
                    for (int c = 0; c < 3; ++c)
                        out.px[i + c] = (uint8_t)std::lround(
                            in.px[i + c] + out.px[i + c] * inv);
                    out.px[i + 3] = (uint8_t)std::lround(
                        sa * 255 + out.px[i + 3] * inv);
                }
            }
        } else if (nm == "feDropShadow") {
            FilterBuf in = getInput(prim, "in", last);
            FilterBuf shadow = makeFilterBuf(W, H);
            Color c{0, 0, 0, 1};
            auto decls = parseDecls(prim.attrOr("style", ""));
            std::string fc = prim.attrOr("flood-color", "");
            if (decls.count("flood-color")) fc = decls["flood-color"];
            if (!fc.empty()) parseCssColor(fc, c);
            std::string fo = prim.attrOr("flood-opacity", "");
            if (decls.count("flood-opacity")) fo = decls["flood-opacity"];
            if (!fo.empty()) c.a *= clampd(std::strtod(fo.c_str(), nullptr), 0, 1);
            for (size_t i = 0; i < shadow.px.size(); i += 4) {
                double a = in.px[i + 3] / 255.0 * c.a;
                shadow.px[i] = (uint8_t)std::lround(c.b * a * 255);
                shadow.px[i + 1] = (uint8_t)std::lround(c.g * a * 255);
                shadow.px[i + 2] = (uint8_t)std::lround(c.r * a * 255);
                shadow.px[i + 3] = (uint8_t)std::lround(a * 255);
            }
            std::vector<double> sd = parseNumList(prim.attrOr("stdDeviation", "0"));
            double sx = sd.empty() ? 0 : sd[0];
            double sy = sd.size() > 1 ? sd[1] : sx;
            if (primObb) { sx *= bw * scaleX; sy *= bh * scaleY; }
            else { sx *= scaleX; sy *= scaleY; }
            filterGaussianBlur(shadow, sx, sy, 0);
            int dx = (int)std::lround(primLenX(prim.attrOr("dx", "0")));
            int dy = (int)std::lround(primLenY(prim.attrOr("dy", "0")));
            FilterBuf shifted = makeFilterBuf(W, H);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    int srcX = x - dx, srcY = y - dy;
                    if (srcX < 0 || srcX >= W || srcY < 0 || srcY >= H) continue;
                    std::memcpy(&shifted.px[((size_t)y * W + x) * 4],
                                &shadow.px[((size_t)srcY * W + srcX) * 4], 4);
                }
            out = shifted;
            for (size_t i = 0; i < out.px.size(); i += 4) {
                double sa = in.px[i + 3] / 255.0;
                double inv = 1 - sa;
                for (int c2 = 0; c2 < 3; ++c2)
                    out.px[i + c2] = (uint8_t)std::lround(
                        in.px[i + c2] + out.px[i + c2] * inv);
                out.px[i + 3] = (uint8_t)std::lround(sa * 255 + out.px[i + 3] * inv);
            }
        } else if (nm == "feTurbulence") {
            std::vector<double> bf = parseNumList(prim.attrOr("baseFrequency", "0"));
            double bfx = bf.empty() ? 0 : bf[0];
            double bfy = bf.size() > 1 ? bf[1] : bfx;
            int octaves = std::max(1, std::atoi(prim.attrOr("numOctaves", "1").c_str()));
            int seed = std::atoi(prim.attrOr("seed", "0").c_str());
            bool fractal = prim.attrOr("type", "turbulence") == "fractalNoise";
            // Frequency is per user unit; convert device px back to user.
            Mat inv;
            bool haveInv = matInv(ctm, inv);
            Perlin perlin[4] = {Perlin(seed), Perlin(seed + 101),
                                Perlin(seed + 202), Perlin(seed + 303)};
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    Pt user = haveInv ? inv.apply({x + 0.5, y + 0.5})
                                      : Pt{(double)x, (double)y};
                    uint8_t* px = &out.px[((size_t)y * W + x) * 4];
                    double rgba[4];
                    for (int ch = 0; ch < 4; ++ch) {
                        double amp = 1, freq = 1, sum = 0, norm = 0;
                        for (int o = 0; o < octaves; ++o) {
                            double n = perlin[ch].noise(user.x * bfx * freq,
                                                        user.y * bfy * freq);
                            sum += amp * (fractal ? n : std::fabs(n));
                            norm += amp;
                            amp *= 0.5;
                            freq *= 2;
                        }
                        double v = fractal ? 0.5 + 0.5 * (sum / norm)
                                           : sum / norm;
                        rgba[ch] = clampd(v, 0, 1);
                    }
                    double a = rgba[3];
                    px[0] = (uint8_t)std::lround(rgba[2] * a * 255);
                    px[1] = (uint8_t)std::lround(rgba[1] * a * 255);
                    px[2] = (uint8_t)std::lround(rgba[0] * a * 255);
                    px[3] = (uint8_t)std::lround(a * 255);
                }
            }
        } else if (nm == "feComponentTransfer") {
            FilterBuf in = getInput(prim, "in", last);
            out = in;
            struct Func { std::string type = "identity"; std::vector<double> table;
                          double slope = 1, intercept = 0, amp = 1, exp = 1, off = 0; };
            Func funcs[4];
            for (const XmlNode& child : prim.children) {
                int idx = child.name == "feFuncR" ? 0 : child.name == "feFuncG" ? 1
                          : child.name == "feFuncB" ? 2 : child.name == "feFuncA" ? 3 : -1;
                if (idx < 0) continue;
                Func& fn = funcs[idx];
                fn.type = child.attrOr("type", "identity");
                fn.table = parseNumList(child.attrOr("tableValues", ""));
                fn.slope = std::strtod(child.attrOr("slope", "1").c_str(), nullptr);
                fn.intercept = std::strtod(child.attrOr("intercept", "0").c_str(), nullptr);
                fn.amp = std::strtod(child.attrOr("amplitude", "1").c_str(), nullptr);
                fn.exp = std::strtod(child.attrOr("exponent", "1").c_str(), nullptr);
                fn.off = std::strtod(child.attrOr("offset", "0").c_str(), nullptr);
            }
            auto applyFunc = [](const Func& fn, double v) {
                if (fn.type == "table" && fn.table.size() >= 2) {
                    double pos = clampd(v, 0, 1) * (fn.table.size() - 1);
                    int i = std::min((int)pos, (int)fn.table.size() - 2);
                    double frac = pos - i;
                    return fn.table[i] * (1 - frac) + fn.table[i + 1] * frac;
                }
                if (fn.type == "discrete" && !fn.table.empty()) {
                    int i = std::min((int)(clampd(v, 0, 1) * fn.table.size()),
                                     (int)fn.table.size() - 1);
                    return fn.table[i];
                }
                if (fn.type == "linear") return fn.slope * v + fn.intercept;
                if (fn.type == "gamma")
                    return fn.amp * std::pow(clampd(v, 0, 1), fn.exp) + fn.off;
                return v;
            };
            for (size_t i = 0; i < in.px.size(); i += 4) {
                double a = in.px[i + 3] / 255.0;
                double rgba[4] = {a > 0 ? in.px[i + 2] / 255.0 / a : 0,
                                  a > 0 ? in.px[i + 1] / 255.0 / a : 0,
                                  a > 0 ? in.px[i] / 255.0 / a : 0, a};
                double na = clampd(applyFunc(funcs[3], rgba[3]), 0, 1);
                out.px[i] = (uint8_t)std::lround(
                    clampd(applyFunc(funcs[2], rgba[2]), 0, 1) * na * 255);
                out.px[i + 1] = (uint8_t)std::lround(
                    clampd(applyFunc(funcs[1], rgba[1]), 0, 1) * na * 255);
                out.px[i + 2] = (uint8_t)std::lround(
                    clampd(applyFunc(funcs[0], rgba[0]), 0, 1) * na * 255);
                out.px[i + 3] = (uint8_t)std::lround(na * 255);
            }
        } else if (nm == "feMorphology") {
            FilterBuf in = getInput(prim, "in", last);
            std::vector<double> rad = parseNumList(prim.attrOr("radius", "0"));
            double rxv = rad.empty() ? 0 : rad[0];
            double ryv = rad.size() > 1 ? rad[1] : rxv;
            int radX = (int)std::lround(primObb ? rxv * bw * scaleX : rxv * scaleX);
            int radY = (int)std::lround(primObb ? ryv * bh * scaleY : ryv * scaleY);
            bool dilate = prim.attrOr("operator", "erode") == "dilate";
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    uint8_t best[4] = {dilate ? (uint8_t)0 : (uint8_t)255,
                                       dilate ? (uint8_t)0 : (uint8_t)255,
                                       dilate ? (uint8_t)0 : (uint8_t)255,
                                       dilate ? (uint8_t)0 : (uint8_t)255};
                    for (int dy = -radY; dy <= radY; ++dy)
                        for (int dx = -radX; dx <= radX; ++dx) {
                            int sx = std::min(W - 1, std::max(0, x + dx));
                            int sy = std::min(H - 1, std::max(0, y + dy));
                            const uint8_t* p = &in.px[((size_t)sy * W + sx) * 4];
                            for (int c = 0; c < 4; ++c)
                                best[c] = dilate ? std::max(best[c], p[c])
                                                 : std::min(best[c], p[c]);
                        }
                    std::memcpy(&out.px[((size_t)y * W + x) * 4], best, 4);
                }
        } else if (nm == "feConvolveMatrix") {
            FilterBuf in = getInput(prim, "in", last);
            std::vector<double> order = parseNumList(prim.attrOr("order", "3"));
            int ow = order.empty() ? 3 : (int)order[0];
            int oh = order.size() > 1 ? (int)order[1] : ow;
            std::vector<double> kernel = parseNumList(prim.attrOr("kernelMatrix", ""));
            double divisor = std::strtod(prim.attrOr("divisor", "0").c_str(), nullptr);
            if (divisor == 0) {
                for (double k : kernel) divisor += k;
                if (divisor == 0) divisor = 1;
            }
            double bias = std::strtod(prim.attrOr("bias", "0").c_str(), nullptr);
            int targetX = prim.attr("targetX")
                              ? std::atoi(prim.attrOr("targetX", "0").c_str())
                              : ow / 2;
            int targetY = prim.attr("targetY")
                              ? std::atoi(prim.attrOr("targetY", "0").c_str())
                              : oh / 2;
            bool preserveAlpha = prim.attrOr("preserveAlpha", "false") == "true";
            if ((int)kernel.size() >= ow * oh && ow > 0 && oh > 0) {
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x) {
                        double acc[4] = {0, 0, 0, 0};
                        for (int ky = 0; ky < oh; ++ky)
                            for (int kx = 0; kx < ow; ++kx) {
                                int sx = std::min(W - 1, std::max(0, x + kx - targetX));
                                int sy = std::min(H - 1, std::max(0, y + ky - targetY));
                                double k = kernel[ky * ow + kx];
                                const uint8_t* p = &in.px[((size_t)sy * W + sx) * 4];
                                for (int c = 0; c < 4; ++c) acc[c] += p[c] * k;
                            }
                        uint8_t* dst = &out.px[((size_t)y * W + x) * 4];
                        for (int c = 0; c < 4; ++c)
                            dst[c] = (uint8_t)clampd(
                                std::lround(acc[c] / divisor + bias * 255), 0, 255);
                        if (preserveAlpha)
                            dst[3] = in.px[((size_t)y * W + x) * 4 + 3];
                    }
            } else out = in;
        } else if (nm == "feDisplacementMap") {
            FilterBuf in1 = getInput(prim, "in", last);
            FilterBuf in2 = getInput(prim, "in2", makeFilterBuf(W, H));
            double scale = std::strtod(prim.attrOr("scale", "0").c_str(), nullptr);
            if (!primObb) scale *= scaleX;
            else scale *= bw * scaleX;
            auto channel = [&](const std::string& name) {
                return name == "R" ? 2 : name == "G" ? 1 : name == "B" ? 0 : 3;
            };
            int xc = channel(prim.attrOr("xChannelSelector", "A"));
            int yc = channel(prim.attrOr("yChannelSelector", "A"));
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const uint8_t* p2 = &in2.px[((size_t)y * W + x) * 4];
                    int sx = x + (int)std::lround(scale * (p2[xc] / 255.0 - 0.5));
                    int sy = y + (int)std::lround(scale * (p2[yc] / 255.0 - 0.5));
                    if (sx < 0 || sx >= W || sy < 0 || sy >= H) continue;
                    std::memcpy(&out.px[((size_t)y * W + x) * 4],
                                &in1.px[((size_t)sy * W + sx) * 4], 4);
                }
        } else if (nm == "feTile") {
            FilterBuf in = getInput(prim, "in", last);
            // Tile the input's primitive subregion (or filter region).
            double subX = prim.attr("x") ? primLenX(prim.attrOr("x", "0")) +
                                               ctm.apply({bx, by}).x
                                         : regionMinX;
            double subY = prim.attr("y") ? primLenY(prim.attrOr("y", "0")) +
                                               ctm.apply({bx, by}).y
                                         : regionMinY;
            double subW = prim.attr("width") ? primLenX(prim.attrOr("width", "0"))
                                             : regionMaxX - regionMinX;
            double subH = prim.attr("height") ? primLenY(prim.attrOr("height", "0"))
                                              : regionMaxY - regionMinY;
            if (subW > 0 && subH > 0) {
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x) {
                        int sx = (int)(subX + std::fmod(x - subX, subW));
                        int sy = (int)(subY + std::fmod(y - subY, subH));
                        if (sx < 0) sx += (int)subW;
                        if (sy < 0) sy += (int)subH;
                        sx = std::min(W - 1, std::max(0, sx));
                        sy = std::min(H - 1, std::max(0, sy));
                        std::memcpy(&out.px[((size_t)y * W + x) * 4],
                                    &in.px[((size_t)sy * W + sx) * 4], 4);
                    }
            }
        } else if (nm == "feImage") {
            const std::string* href = prim.attr("href");
            if (href && !href->empty()) {
                std::vector<uint8_t> bytes;
                std::string mime, err;
                if (loadSvgHref(*href, bytes, mime, err)) {
                    DecodedImage img;
                    double iw = prim.attr("width")
                                    ? primLenX(prim.attrOr("width", "0"))
                                    : regionMaxX - regionMinX;
                    double ih = prim.attr("height")
                                    ? primLenY(prim.attrOr("height", "0"))
                                    : regionMaxY - regionMinY;
                    if (decodeSvgHrefImage(bytes, mime, (int)iw, (int)ih, img,
                                           err)) {
                        Canvas tmp;
                        tmp.W = source.W; tmp.H = source.H; tmp.SS = source.SS;
                        tmp.px.assign(source.px.size(), 0);
                        double ix = prim.attr("x")
                                        ? primLenX(prim.attrOr("x", "0")) +
                                              ctm.apply({bx, by}).x
                                        : regionMinX;
                        double iy = prim.attr("y")
                                        ? primLenY(prim.attrOr("y", "0")) +
                                              ctm.apply({bx, by}).y
                                        : regionMinY;
                        Mat mat = matMul(matTranslate(ix, iy),
                                         matScale(iw, ih));
                        tmp.drawImage(img.rgba.data(), img.w, img.h, mat, 1.0);
                        out.px = tmp.px;
                    } else warn("SVG feImage decode failed: " + err);
                } else warn("SVG feImage: " + err);
            }
        } else if (nm == "feDiffuseLighting" || nm == "feSpecularLighting") {
            warn("SVG " + nm + " not implemented (passthrough)");
            out = getInput(prim, "in", last);
        } else {
            handled = false;
        }
        if (!handled) continue;
        // Primitive subregion clip (x/y/width/height on the primitive).
        double subMinX = regionMinX, subMinY = regionMinY;
        double subMaxX = regionMaxX, subMaxY = regionMaxY;
        if (prim.attr("x") || prim.attr("y") || prim.attr("width") ||
            prim.attr("height")) {
            Pt origin = ctm.apply({bx, by});
            if (prim.attr("x"))
                subMinX = primObb ? origin.x + primLenX(prim.attrOr("x", "0"))
                                  : ctm.apply({svgLength(prim.attrOr("x", "0"),
                                                         vpW, st.fontSize),
                                               by}).x;
            if (prim.attr("y"))
                subMinY = primObb ? origin.y + primLenY(prim.attrOr("y", "0"))
                                  : ctm.apply({bx,
                                               svgLength(prim.attrOr("y", "0"),
                                                         vpH, st.fontSize)}).y;
            if (prim.attr("width"))
                subMaxX = subMinX + primLenX(prim.attrOr("width", "0"));
            if (prim.attr("height"))
                subMaxY = subMinY + primLenY(prim.attrOr("height", "0"));
        }
        clipToRegion(out, subMinX, subMinY, subMaxX, subMaxY);
        last = out;
        if (const std::string* result = prim.attr("result"))
            if (!result->empty()) results[*result] = out;
    }
    Canvas result;
    result.W = source.W;
    result.H = source.H;
    result.SS = source.SS;
    result.px = last.px;
    (void)ancestors;
    return result;
}

void SvgRenderer::applyMask(const XmlNode& maskNode, Canvas& target,
                            const Mat& ctm, const SvgStyle& st, double bx,
                            double by, double bw, double bh,
                            std::vector<const XmlNode*>& ancestors, int depth) {
    bool unitsObb = maskNode.attrOr("maskUnits", "objectBoundingBox") !=
                    "userSpaceOnUse";
    bool contentObb = maskNode.attrOr("maskContentUnits", "userSpaceOnUse") ==
                      "objectBoundingBox";
    auto coord = [&](const char* name, double dfltFrac, double bboxOrigin,
                     double bboxSize, double vp, bool isSize) {
        const std::string* v = maskNode.attr(name);
        if (!v) return unitsObb ? (isSize ? dfltFrac * bboxSize
                                          : bboxOrigin + dfltFrac * bboxSize)
                                : dfltFrac * vp;
        if (unitsObb) {
            double frac = svgLengthIsPercent(*v)
                              ? svgLength(*v, 1, st.fontSize)
                              : std::strtod(v->c_str(), nullptr);
            return isSize ? frac * bboxSize : bboxOrigin + frac * bboxSize;
        }
        return svgLength(*v, vp, st.fontSize);
    };
    double mx = coord("x", -0.1, bx, bw, vpW, false);
    double my = coord("y", -0.1, by, bh, vpH, false);
    double mw = coord("width", 1.2, bx, bw, vpW, true);
    double mh = coord("height", 1.2, by, bh, vpH, true);
    Canvas maskCanvas;
    maskCanvas.W = target.W;
    maskCanvas.H = target.H;
    maskCanvas.SS = target.SS;
    maskCanvas.px.assign(target.px.size(), 0);
    SvgRenderer sub = fork(maskCanvas);
    Mat contentCtm = ctm;
    if (contentObb)
        contentCtm = matMul(ctm, matMul(matTranslate(bx, by), matScale(bw, bh)));
    SvgStyle maskStyle = computeStyle(maskNode, st, ancestors);
    ancestors.push_back(&maskNode);
    for (const XmlNode& child : maskNode.children)
        sub.renderNode(child, contentCtm, maskStyle, 1.0, ancestors, depth + 1);
    ancestors.pop_back();
    if (!sub.warnings.empty()) warn(sub.warnings);
    bool luminance = maskNode.attrOr("mask-type", "luminance") != "alpha";
    auto decls = parseDecls(maskNode.attrOr("style", ""));
    if (decls.count("mask-type"))
        luminance = lowerStr(decls["mask-type"]) != "alpha";
    // Region clip in device px.
    Pt corners[4] = {ctm.apply({mx, my}), ctm.apply({mx + mw, my}),
                     ctm.apply({mx + mw, my + mh}), ctm.apply({mx, my + mh})};
    double minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
    for (Pt c : corners) {
        minX = std::min(minX, c.x); maxX = std::max(maxX, c.x);
        minY = std::min(minY, c.y); maxY = std::max(maxY, c.y);
    }
    for (int y = 0; y < target.sh(); ++y) {
        for (int x = 0; x < target.sw(); ++x) {
            size_t i = ((size_t)y * target.sw() + x) * 4;
            double maskValue = 0;
            if (x >= minX && x < maxX && y >= minY && y < maxY) {
                const uint8_t* mp = &maskCanvas.px[i];
                if (luminance) {
                    // Luminance of premultiplied color (alpha already folded).
                    maskValue = (0.2125 * mp[2] + 0.7154 * mp[1] +
                                 0.0721 * mp[0]) / 255.0;
                } else {
                    maskValue = mp[3] / 255.0;
                }
            }
            for (int c = 0; c < 4; ++c)
                target.px[i + c] =
                    (uint8_t)std::lround(target.px[i + c] * maskValue);
        }
    }
}

bool renderSvgBytes(const uint8_t* d, size_t n, int reqW, int reqH, StarRasterImage& out) {
    XmlNode doc;
    if (!parseXml(d, n, doc)) { out.error = "SVG: XML parse failed"; return false; }
    const XmlNode* svg = findFirst(doc, "svg");
    if (!svg) { out.error = "SVG: no <svg> element"; return false; }
    // Intrinsic size
    double vbw = 0, vbh = 0, vbx = 0, vby = 0;
    bool hasVb = false;
    if (const std::string* vb = svg->attr("viewBox")) {
        std::vector<double> v = parseNumList(*vb);
        if (v.size() >= 4 && v[2] > 0 && v[3] > 0) {
            vbx = v[0]; vby = v[1]; vbw = v[2]; vbh = v[3]; hasVb = true;
        }
    }
    double iw = 0, ih = 0;
    if (const std::string* w = svg->attr("width"))
        if (!svgLengthIsPercent(*w)) iw = svgLength(*w, 0, 16);
    if (const std::string* h = svg->attr("height"))
        if (!svgLengthIsPercent(*h)) ih = svgLength(*h, 0, 16);
    if (iw <= 0 && ih <= 0) {
        if (hasVb) { iw = vbw; ih = vbh; }
        else { iw = 512; ih = 512; }
    } else if (iw <= 0) {
        iw = hasVb ? ih * vbw / vbh : ih;
    } else if (ih <= 0) {
        ih = hasVb ? iw * vbh / vbw : iw;
    }
    int outW, outH;
    resolveSize(reqW, reqH, iw, ih, outW, outH);
    Canvas cv;
    cv.init(outW, outH, false);
    SvgRenderer renderer(cv);
    int order = 0;
    renderer.index(doc, order);
    renderer.vpW = hasVb ? vbw : iw;
    renderer.vpH = hasVb ? vbh : ih;
    Mat rootCtm = matScale(cv.SS, cv.SS);
    if (hasVb) {
        rootCtm = matMul(rootCtm, viewBoxTransform(vbx, vby, vbw, vbh, 0, 0, outW, outH,
                                                   svg->attrOr("preserveAspectRatio", "")));
    } else {
        rootCtm = matMul(rootCtm, matScale(outW / iw, outH / ih));
    }
    // Render children directly (root transform already applied); root style
    // still inherited.
    SvgStyle rootStyle;
    std::vector<const XmlNode*> ancestors;
    SvgStyle st = renderer.computeStyle(*svg, rootStyle, ancestors);
    ancestors.push_back(svg);
    for (const XmlNode& c : svg->children)
        renderer.renderNode(c, rootCtm, st, st.opacity, ancestors, 1);
    cv.finish(out);
    out.error = renderer.warnings;
    return true;
}

// ---------------------------------------------------------------- PDF
struct PdfValue {
    enum Type { Null, Bool, Num, Name, Str, Array, Dict, Ref } type = Null;
    double num = 0;
    bool boolean = false;
    std::string str;  // Name (without /) or Str bytes
    std::vector<PdfValue> arr;
    std::map<std::string, PdfValue> dict;
    int refNum = 0, refGen = 0;
    const PdfValue* get(const char* key) const {
        if (type != Dict) return nullptr;
        auto it = dict.find(key);
        return it == dict.end() ? nullptr : &it->second;
    }
};
struct PdfObject {
    PdfValue value;
    bool hasStream = false;
    std::vector<uint8_t> stream;
    int gen = 0;
};
struct PdfParser {
    const char* s;
    size_t n, pos = 0;
    PdfParser(const char* s_, size_t n_) : s(s_), n(n_) {}
    void skipWs() {
        for (;;) {
            while (pos < n && std::isspace((unsigned char)s[pos])) ++pos;
            if (pos < n && s[pos] == '%') {
                while (pos < n && s[pos] != '\n' && s[pos] != '\r') ++pos;
                continue;
            }
            break;
        }
    }
    bool consume(const char* kw) {
        skipWs();
        size_t len = std::strlen(kw);
        if (pos + len <= n && std::memcmp(s + pos, kw, len) == 0) {
            size_t after = pos + len;
            if (after >= n || std::isspace((unsigned char)s[after]) ||
                std::strchr("()<>[]{}/%", s[after])) {
                pos = after;
                return true;
            }
        }
        return false;
    }
    std::string readWord() {
        skipWs();
        size_t start = pos;
        while (pos < n && !std::isspace((unsigned char)s[pos]) &&
               !std::strchr("()<>[]{}/%", s[pos])) ++pos;
        return std::string(s + start, pos - start);
    }
    PdfValue parseValue() {
        skipWs();
        PdfValue v;
        if (pos >= n) return v;
        char c = s[pos];
        if (c == '<' && pos + 1 < n && s[pos + 1] == '<') {
            pos += 2;
            v.type = PdfValue::Dict;
            for (;;) {
                skipWs();
                if (pos + 1 < n && s[pos] == '>' && s[pos + 1] == '>') { pos += 2; break; }
                if (pos >= n) break;
                PdfValue key = parseValue();
                if (key.type != PdfValue::Name) break;
                v.dict[key.str] = parseValue();
            }
            return v;
        }
        if (c == '[') {
            ++pos;
            v.type = PdfValue::Array;
            for (;;) {
                skipWs();
                if (pos < n && s[pos] == ']') { ++pos; break; }
                if (pos >= n) break;
                v.arr.push_back(parseValue());
            }
            return v;
        }
        if (c == '/') {
            ++pos;
            v.type = PdfValue::Name;
            while (pos < n && !std::isspace((unsigned char)s[pos]) &&
                   !std::strchr("()<>[]{}/%", s[pos])) {
                if (s[pos] == '#' && pos + 2 < n &&
                    std::isxdigit((unsigned char)s[pos + 1]) &&
                    std::isxdigit((unsigned char)s[pos + 2])) {
                    auto hv = [](char ch) {
                        return ch <= '9' ? ch - '0' : (std::tolower((unsigned char)ch) - 'a' + 10);
                    };
                    v.str += (char)(hv(s[pos + 1]) * 16 + hv(s[pos + 2]));
                    pos += 3;
                } else v.str += s[pos++];
            }
            return v;
        }
        if (c == '(') {
            ++pos;
            v.type = PdfValue::Str;
            int depth = 1;
            while (pos < n && depth > 0) {
                char ch = s[pos++];
                if (ch == '\\' && pos < n) {
                    char e = s[pos++];
                    switch (e) {
                        case 'n': v.str += '\n'; break;
                        case 'r': v.str += '\r'; break;
                        case 't': v.str += '\t'; break;
                        case 'b': v.str += '\b'; break;
                        case 'f': v.str += '\f'; break;
                        case '(': case ')': case '\\': v.str += e; break;
                        case '\n': break;
                        case '\r': if (pos < n && s[pos] == '\n') ++pos; break;
                        default:
                            if (e >= '0' && e <= '7') {
                                int val = e - '0';
                                for (int k = 0; k < 2 && pos < n && s[pos] >= '0' && s[pos] <= '7'; ++k)
                                    val = val * 8 + (s[pos++] - '0');
                                v.str += (char)(val & 0xFF);
                            } else v.str += e;
                            break;
                    }
                } else if (ch == '(') { ++depth; v.str += ch; }
                else if (ch == ')') { if (--depth > 0) v.str += ch; }
                else v.str += ch;
            }
            return v;
        }
        if (c == '<') {
            ++pos;
            v.type = PdfValue::Str;
            std::string hex;
            while (pos < n && s[pos] != '>') {
                if (std::isxdigit((unsigned char)s[pos])) hex += s[pos];
                ++pos;
            }
            if (pos < n) ++pos;
            if (hex.size() % 2) hex += '0';
            for (size_t i = 0; i + 1 < hex.size(); i += 2)
                v.str += (char)std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16);
            return v;
        }
        // number / keyword / reference
        size_t save = pos;
        double num;
        size_t used = parseNum(s + pos, n - pos, num);
        if (used) {
            pos += used;
            // lookahead: "G R" -> reference (only for integer first number)
            if (num == std::floor(num) && num >= 0 && num < 1e9) {
                size_t save2 = pos;
                skipWs();
                double gen;
                size_t used2 = parseNum(s + pos, n - pos, gen);
                if (used2 && gen == std::floor(gen) && gen >= 0) {
                    pos += used2;
                    skipWs();
                    if (pos < n && s[pos] == 'R' &&
                        (pos + 1 >= n || std::isspace((unsigned char)s[pos + 1]) ||
                         std::strchr("()<>[]{}/%", s[pos + 1]))) {
                        ++pos;
                        v.type = PdfValue::Ref;
                        v.refNum = (int)num;
                        v.refGen = (int)gen;
                        return v;
                    }
                }
                pos = save2;
            }
            v.type = PdfValue::Num;
            v.num = num;
            return v;
        }
        pos = save;
        std::string word = readWord();
        if (word == "true") { v.type = PdfValue::Bool; v.boolean = true; }
        else if (word == "false") { v.type = PdfValue::Bool; v.boolean = false; }
        else if (word == "null" || word.empty()) v.type = PdfValue::Null;
        else { v.type = PdfValue::Name; v.str = word; }  // bare keyword
        return v;
    }
};

struct PdfSecurity {
    bool present = false;
    bool authenticated = false;
    int V = 0, R = 0, lengthBits = 40;
    std::vector<uint8_t> fileKey;
    std::string stmCfm = "Identity";  // V2 (RC4), AESV2, AESV3, Identity, None
    std::string strCfm = "Identity";
    bool encryptMetadata = true;
    std::string error;
};
struct PdfDoc {
    std::map<int, PdfObject> objs;
    PdfValue trailer;
    bool encrypted = false;
    bool hasObjStm = false;
    PdfSecurity security;
    int encryptObjNum = -1;
    std::string error;
    const PdfValue* resolve(const PdfValue* v) const {
        int guard = 0;
        while (v && v->type == PdfValue::Ref && guard++ < 16) {
            auto it = objs.find(v->refNum);
            if (it == objs.end()) return nullptr;
            v = &it->second.value;
        }
        return v;
    }
    const PdfObject* resolveObj(const PdfValue* v) const {
        if (!v) return nullptr;
        if (v->type == PdfValue::Ref) {
            auto it = objs.find(v->refNum);
            return it == objs.end() ? nullptr : &it->second;
        }
        return nullptr;
    }
    double numOf(const PdfValue* v, double dflt = 0) const {
        v = resolve(v);
        return v && v->type == PdfValue::Num ? v->num : dflt;
    }
    std::string nameOf(const PdfValue* v) const {
        v = resolve(v);
        return v && v->type == PdfValue::Name ? v->str : std::string();
    }
};

bool decodePdfStream(const PdfDoc& doc, const PdfValue& dict,
                     const std::vector<uint8_t>& raw,
                     std::vector<uint8_t>& out, std::string& err);
// PDF Standard security handler (R2-R6) + password state.
std::mutex g_pdfPasswordMutex;
std::string g_pdfPassword;      // UTF-8 (or Latin-1 bytes for R<=4)
bool g_pdfPasswordSet = false;
std::string pdfPasswordCandidate() {
    std::lock_guard<std::mutex> lock(g_pdfPasswordMutex);
    if (g_pdfPasswordSet) return g_pdfPassword;
    if (const char* env = std::getenv("STARPLAYER_PDF_PASSWORD"))
        return env;
    return "";
}

const uint8_t kPdfPadding[32] = {
    0x28,0xBF,0x4E,0x5E,0x4E,0x75,0x8A,0x41,0x64,0x00,0x4E,0x56,0xFF,0xFA,
    0x01,0x08,0x2E,0x2E,0x00,0xB6,0xD0,0x68,0x3E,0x80,0x2F,0x0C,0xA9,0xFE,
    0x64,0x53,0x69,0x7A};
std::vector<uint8_t> pdfPadPassword(const std::string& pw) {
    std::vector<uint8_t> out(32);
    size_t take = std::min<size_t>(pw.size(), 32);
    std::memcpy(out.data(), pw.data(), take);
    if (take < 32) std::memcpy(out.data() + take, kPdfPadding, 32 - take);
    return out;
}
// R<=4 file key from padded password (Algorithm 3.2).
std::vector<uint8_t> pdfFileKeyR4(const std::vector<uint8_t>& paddedPw,
                                  const std::string& ownerEntry, int32_t perms,
                                  const std::string& id0, int R, int keyLen,
                                  bool encryptMetadata) {
    std::vector<uint8_t> input = paddedPw;
    input.insert(input.end(), ownerEntry.begin(), ownerEntry.end());
    for (int i = 0; i < 4; ++i) input.push_back((uint8_t)(perms >> (8 * i)));
    input.insert(input.end(), id0.begin(), id0.end());
    if (R >= 4 && !encryptMetadata) {
        input.insert(input.end(), {0xFF, 0xFF, 0xFF, 0xFF});
    }
    std::vector<uint8_t> digest = md5Of(input);
    if (R >= 3) {
        for (int i = 0; i < 50; ++i)
            digest = md5Of(digest.data(), keyLen);
    }
    digest.resize(keyLen);
    return digest;
}
std::vector<uint8_t> pdfUserEntryR4(const std::vector<uint8_t>& fileKey,
                                    const std::string& id0, int R) {
    if (R == 2) {
        std::vector<uint8_t> out(kPdfPadding, kPdfPadding + 32);
        rc4Crypt(fileKey.data(), fileKey.size(), out.data(), out.size());
        return out;
    }
    std::vector<uint8_t> input(kPdfPadding, kPdfPadding + 32);
    input.insert(input.end(), id0.begin(), id0.end());
    std::vector<uint8_t> val = md5Of(input);
    std::vector<uint8_t> key = fileKey;
    rc4Crypt(key.data(), key.size(), val.data(), val.size());
    for (int i = 1; i <= 19; ++i) {
        std::vector<uint8_t> k = fileKey;
        for (uint8_t& b : k) b ^= (uint8_t)i;
        rc4Crypt(k.data(), k.size(), val.data(), val.size());
    }
    val.insert(val.end(), 16, 0);  // arbitrary padding bytes
    return val;
}
// R6 hash (Algorithm 2.B). userKey is the 48-byte U entry for owner
// passwords, empty for user passwords.
std::vector<uint8_t> pdfHashR6(const std::string& password,
                               const uint8_t* salt, size_t saltLen,
                               const uint8_t* userKey, size_t userKeyLen) {
    std::vector<uint8_t> input(password.begin(), password.end());
    input.insert(input.end(), salt, salt + saltLen);
    if (userKeyLen) input.insert(input.end(), userKey, userKey + userKeyLen);
    std::vector<uint8_t> k = sha2Of(256, input);
    for (int round = 0;; ++round) {
        std::vector<uint8_t> k1;
        k1.reserve((password.size() + k.size() + userKeyLen) * 64);
        for (int i = 0; i < 64; ++i) {
            k1.insert(k1.end(), password.begin(), password.end());
            k1.insert(k1.end(), k.begin(), k.end());
            if (userKeyLen) k1.insert(k1.end(), userKey, userKey + userKeyLen);
        }
        std::vector<uint8_t> e = aesCbcEncrypt(k.data(), 16, k.data() + 16,
                                               k1.data(), k1.size(), false);
        int mod = 0;
        for (int i = 0; i < 16; ++i) mod += e[i];
        mod %= 3;
        k = sha2Of(mod == 0 ? 256 : mod == 1 ? 384 : 512, e);
        if (round >= 64 && e.back() <= round - 32) break;
        if (round > 10000) break;  // safety
    }
    k.resize(32);
    return k;
}
std::vector<uint8_t> pdfHashR5R6(int R, const std::string& password,
                                 const uint8_t* salt, size_t saltLen,
                                 const uint8_t* userKey, size_t userKeyLen) {
    if (R == 6) return pdfHashR6(password, salt, saltLen, userKey, userKeyLen);
    std::vector<uint8_t> input(password.begin(), password.end());
    input.insert(input.end(), salt, salt + saltLen);
    if (userKeyLen) input.insert(input.end(), userKey, userKey + userKeyLen);
    return sha2Of(256, input);
}
// Authenticate against the Encrypt dict. Tries the empty password, then the
// configured candidate. On success fills security.fileKey etc.
bool pdfAuthenticate(const PdfDoc& doc, const PdfValue& enc, PdfSecurity& sec) {
    sec.present = true;
    sec.V = (int)doc.numOf(enc.get("V"));
    sec.R = (int)doc.numOf(enc.get("R"));
    sec.lengthBits = (int)doc.numOf(enc.get("Length"), sec.V == 1 ? 40 : 128);
    if (const PdfValue* em = doc.resolve(enc.get("EncryptMetadata")))
        if (em->type == PdfValue::Bool) sec.encryptMetadata = em->boolean;
    std::string filter = doc.nameOf(enc.get("Filter"));
    if (!filter.empty() && filter != "Standard") {
        sec.error = "PDF: unsupported security handler /" + filter;
        return false;
    }
    // Crypt filters (V>=4).
    if (sec.V >= 4) {
        std::string stmF = doc.nameOf(enc.get("StmF"));
        std::string strF = doc.nameOf(enc.get("StrF"));
        if (stmF.empty()) stmF = "Identity";
        if (strF.empty()) strF = "Identity";
        const PdfValue* cf = doc.resolve(enc.get("CF"));
        auto cfmOf = [&](const std::string& name) {
            if (name == "Identity") return std::string("Identity");
            if (cf && cf->type == PdfValue::Dict) {
                const PdfValue* f = doc.resolve(cf->get(name.c_str()));
                if (f && f->type == PdfValue::Dict) {
                    std::string cfm = doc.nameOf(f->get("CFM"));
                    if (!cfm.empty()) return cfm;
                }
            }
            return std::string("V2");
        };
        sec.stmCfm = cfmOf(stmF);
        sec.strCfm = cfmOf(strF);
    } else {
        sec.stmCfm = sec.strCfm = "V2";  // RC4
    }
    const PdfValue* idArr = doc.resolve(doc.trailer.get("ID"));
    std::string id0;
    if (idArr && idArr->type == PdfValue::Array && !idArr->arr.empty()) {
        const PdfValue* first = doc.resolve(&idArr->arr[0]);
        if (first && first->type == PdfValue::Str) id0 = first->str;
    }
    auto strEntry = [&](const char* key) {
        const PdfValue* v = doc.resolve(enc.get(key));
        return v && v->type == PdfValue::Str ? v->str : std::string();
    };
    std::vector<std::string> candidates;
    candidates.push_back("");
    std::string configured = pdfPasswordCandidate();
    if (!configured.empty()) candidates.push_back(configured);
    if (sec.R >= 5) {
        std::string U = strEntry("U"), O = strEntry("O");
        std::string UE = strEntry("UE"), OE = strEntry("OE");
        if (U.size() < 48 || O.size() < 48 || UE.size() < 32 || OE.size() < 32) {
            sec.error = "PDF: malformed R5/R6 encryption dictionary";
            return false;
        }
        for (std::string pw : candidates) {
            if (pw.size() > 127) pw.resize(127);  // SASLprep approx: truncate
            // User password?
            std::vector<uint8_t> hash = pdfHashR5R6(
                sec.R, pw, (const uint8_t*)U.data() + 32, 8, nullptr, 0);
            bool isUser = std::memcmp(hash.data(), U.data(), 32) == 0;
            std::vector<uint8_t> fileKey;
            if (isUser) {
                std::vector<uint8_t> keyHash = pdfHashR5R6(
                    sec.R, pw, (const uint8_t*)U.data() + 40, 8, nullptr, 0);
                uint8_t iv[16] = {};
                if (!aesCbcDecrypt(keyHash.data(), 32, iv,
                                   (const uint8_t*)UE.data(), 32, fileKey,
                                   false))
                    continue;
            } else {
                std::vector<uint8_t> oHash = pdfHashR5R6(
                    sec.R, pw, (const uint8_t*)O.data() + 32, 8,
                    (const uint8_t*)U.data(), 48);
                if (std::memcmp(oHash.data(), O.data(), 32) != 0) continue;
                std::vector<uint8_t> keyHash = pdfHashR5R6(
                    sec.R, pw, (const uint8_t*)O.data() + 40, 8,
                    (const uint8_t*)U.data(), 48);
                uint8_t iv[16] = {};
                if (!aesCbcDecrypt(keyHash.data(), 32, iv,
                                   (const uint8_t*)OE.data(), 32, fileKey,
                                   false))
                    continue;
            }
            if (fileKey.size() != 32) continue;
            sec.fileKey = fileKey;
            sec.authenticated = true;
            return true;
        }
        sec.error = "PDF: encrypted, password required or incorrect";
        return false;
    }
    if (sec.R < 2 || sec.R > 4) {
        sec.error = "PDF: unsupported encryption revision R" +
                    std::to_string(sec.R);
        return false;
    }
    int keyLen = sec.R == 2 ? 5 : std::max(5, std::min(16, sec.lengthBits / 8));
    std::string O = strEntry("O"), U = strEntry("U");
    int32_t perms = (int32_t)doc.numOf(enc.get("P"));
    if (O.size() < 32 || U.size() < 32) {
        sec.error = "PDF: malformed encryption dictionary";
        return false;
    }
    for (const std::string& pw : candidates) {
        // As user password.
        std::vector<uint8_t> fileKey = pdfFileKeyR4(
            pdfPadPassword(pw), O, perms, id0, sec.R, keyLen,
            sec.encryptMetadata);
        std::vector<uint8_t> uEntry = pdfUserEntryR4(fileKey, id0, sec.R);
        size_t cmpLen = sec.R == 2 ? 32 : 16;
        if (std::memcmp(uEntry.data(), U.data(), cmpLen) == 0) {
            sec.fileKey = fileKey;
            sec.authenticated = true;
            return true;
        }
        // As owner password: decrypt O to recover padded user password.
        std::vector<uint8_t> ownerDigest = md5Of(pdfPadPassword(pw));
        if (sec.R >= 3) {
            for (int i = 0; i < 50; ++i) ownerDigest = md5Of(ownerDigest);
        }
        std::vector<uint8_t> recovered(O.begin(), O.begin() + 32);
        if (sec.R == 2) {
            rc4Crypt(ownerDigest.data(), keyLen, recovered.data(), 32);
        } else {
            for (int i = 19; i >= 0; --i) {
                std::vector<uint8_t> k(ownerDigest.begin(),
                                       ownerDigest.begin() + keyLen);
                for (uint8_t& b : k) b ^= (uint8_t)i;
                rc4Crypt(k.data(), k.size(), recovered.data(), 32);
            }
        }
        fileKey = pdfFileKeyR4(recovered, O, perms, id0, sec.R, keyLen,
                               sec.encryptMetadata);
        uEntry = pdfUserEntryR4(fileKey, id0, sec.R);
        if (std::memcmp(uEntry.data(), U.data(), cmpLen) == 0) {
            sec.fileKey = fileKey;
            sec.authenticated = true;
            return true;
        }
    }
    sec.error = "PDF: encrypted, password required or incorrect";
    return false;
}
// Decrypt one string/stream payload for an object.
bool pdfDecryptBytes(const PdfSecurity& sec, const std::string& cfm,
                     int objNum, int objGen, const uint8_t* data, size_t n,
                     std::vector<uint8_t>& out) {
    if (cfm == "Identity" || cfm == "None") {
        out.assign(data, data + n);
        return true;
    }
    if (sec.R >= 5 || cfm == "AESV3") {
        if (n < 16) { out.clear(); return n == 0; }
        return aesCbcDecrypt(sec.fileKey.data(), 32, data, data + 16, n - 16,
                             out, true);
    }
    // R<=4 per-object key.
    std::vector<uint8_t> keyInput = sec.fileKey;
    keyInput.push_back((uint8_t)objNum);
    keyInput.push_back((uint8_t)(objNum >> 8));
    keyInput.push_back((uint8_t)(objNum >> 16));
    keyInput.push_back((uint8_t)objGen);
    keyInput.push_back((uint8_t)(objGen >> 8));
    bool aes = cfm == "AESV2";
    if (aes) keyInput.insert(keyInput.end(), {'s', 'A', 'l', 'T'});
    std::vector<uint8_t> digest = md5Of(keyInput);
    size_t objKeyLen = std::min<size_t>(sec.fileKey.size() + 5, 16);
    if (aes) {
        if (n < 16) { out.clear(); return n == 0; }
        return aesCbcDecrypt(digest.data(), objKeyLen, data, data + 16, n - 16,
                             out, true);
    }
    out.assign(data, data + n);
    rc4Crypt(digest.data(), objKeyLen, out.data(), out.size());
    return true;
}
void pdfDecryptValueStrings(PdfValue& v, const PdfSecurity& sec, int objNum,
                            int objGen) {
    if (v.type == PdfValue::Str) {
        std::vector<uint8_t> out;
        if (pdfDecryptBytes(sec, sec.strCfm, objNum, objGen,
                            (const uint8_t*)v.str.data(), v.str.size(), out))
            v.str.assign(out.begin(), out.end());
    } else if (v.type == PdfValue::Array) {
        for (PdfValue& e : v.arr) pdfDecryptValueStrings(e, sec, objNum, objGen);
    } else if (v.type == PdfValue::Dict) {
        for (auto& kv : v.dict) pdfDecryptValueStrings(kv.second, sec, objNum, objGen);
    }
}

bool loadPdf(const uint8_t* d, size_t n, PdfDoc& doc) {
    // Header within first 1024 bytes (spec tolerance).
    size_t hdr = std::string::npos;
    size_t scan = std::min(n, (size_t)1024);
    for (size_t i = 0; i + 5 <= scan; ++i)
        if (std::memcmp(d + i, "%PDF-", 5) == 0) { hdr = i; break; }
    if (hdr == std::string::npos) { doc.error = "PDF: missing %PDF- header"; return false; }
    std::string s((const char*)d, n);
    // Scan for indirect objects (works with or without a valid xref; this is
    // also the broken-xref fallback).
    size_t i = hdr;
    while (i < n) {
        if (!std::isdigit((unsigned char)s[i]) ||
            (i > 0 && !std::isspace((unsigned char)s[i - 1]))) { ++i; continue; }
        size_t p = i;
        long num1 = 0;
        while (p < n && std::isdigit((unsigned char)s[p])) num1 = num1 * 10 + (s[p++] - '0');
        if (p >= n || !std::isspace((unsigned char)s[p])) { i = p; continue; }
        while (p < n && std::isspace((unsigned char)s[p])) ++p;
        if (p >= n || !std::isdigit((unsigned char)s[p])) { i = p; continue; }
        long num2 = 0;
        while (p < n && std::isdigit((unsigned char)s[p])) num2 = num2 * 10 + (s[p++] - '0');
        if (p >= n || !std::isspace((unsigned char)s[p])) { i = p; continue; }
        while (p < n && std::isspace((unsigned char)s[p])) ++p;
        if (s.compare(p, 3, "obj") != 0 ||
            (p + 3 < n && !std::isspace((unsigned char)s[p + 3]) &&
             !std::strchr("()<>[]{}/%", s[p + 3]))) { i = p; continue; }
        p += 3;
        PdfParser parser(s.c_str() + p, n - p);
        PdfValue value = parser.parseValue();
        size_t afterValue = p + parser.pos;
        PdfObject obj;
        obj.value = value;
        obj.gen = (int)num2;
        size_t q = afterValue;
        while (q < n && std::isspace((unsigned char)s[q])) ++q;
        size_t endPos = s.find("endobj", q);
        if (s.compare(q, 6, "stream") == 0 &&
            (q + 6 >= n || s[q + 6] == '\r' || s[q + 6] == '\n')) {
            size_t dataStart = q + 6;
            if (dataStart < n && s[dataStart] == '\r') ++dataStart;
            if (dataStart < n && s[dataStart] == '\n') ++dataStart;
            size_t dataEnd = std::string::npos;
            // Prefer /Length when it lands right before endstream.
            const PdfValue* lenV = value.get("Length");
            long len = -1;
            if (lenV && lenV->type == PdfValue::Num) len = (long)lenV->num;
            else if (lenV && lenV->type == PdfValue::Ref) {
                // length object may appear later; resolve after full scan
                len = -2;
            }
            if (len >= 0 && dataStart + (size_t)len <= n) {
                size_t tail = dataStart + (size_t)len;
                size_t t = tail;
                while (t < n && (s[t] == '\r' || s[t] == '\n')) ++t;
                if (s.compare(t, 9, "endstream") == 0) dataEnd = tail;
            }
            if (dataEnd == std::string::npos) {
                size_t es = s.find("endstream", dataStart);
                if (es != std::string::npos) {
                    dataEnd = es;
                    while (dataEnd > dataStart &&
                           (s[dataEnd - 1] == '\n' || s[dataEnd - 1] == '\r')) --dataEnd;
                    // If /Length ref resolved later and is shorter, we trim
                    // in a post-pass below.
                }
            }
            if (dataEnd != std::string::npos && dataEnd >= dataStart) {
                obj.hasStream = true;
                obj.stream.assign(d + dataStart, d + dataEnd);
                endPos = s.find("endobj", dataEnd);
            }
        }
        const PdfValue* typeV = value.get("Type");
        if (typeV && typeV->type == PdfValue::Name && typeV->str == "ObjStm")
            doc.hasObjStm = true;
        if (typeV && typeV->type == PdfValue::Name && typeV->str == "XRef") {
            // Xref stream dict doubles as trailer; later revisions win
            // per-key, earlier keys (Root/Encrypt/ID) survive if omitted.
            if (doc.trailer.type != PdfValue::Dict)
                doc.trailer.type = PdfValue::Dict;
            for (const auto& kv : value.dict) doc.trailer.dict[kv.first] = kv.second;
        }
        // Later definitions (incremental updates) win.
        doc.objs[(int)num1] = obj;
        i = endPos == std::string::npos ? p + 3 : endPos + 6;
    }
    // Trailer dict (classic xref).
    size_t tp = s.rfind("trailer");
    if (tp != std::string::npos) {
        PdfParser parser(s.c_str() + tp + 7, n - tp - 7);
        PdfValue t = parser.parseValue();
        if (t.type == PdfValue::Dict) {
            if (doc.trailer.type != PdfValue::Dict)
                doc.trailer.type = PdfValue::Dict;
            for (const auto& kv : t.dict) doc.trailer.dict[kv.first] = kv.second;
        }
    }
    if (doc.trailer.get("Encrypt")) doc.encrypted = true;
    // Trim streams whose /Length was an indirect reference.
    for (auto& kv : doc.objs) {
        PdfObject& obj = kv.second;
        if (!obj.hasStream) continue;
        const PdfValue* lenV = obj.value.get("Length");
        if (lenV && lenV->type == PdfValue::Ref) {
            auto it = doc.objs.find(lenV->refNum);
            if (it != doc.objs.end() && it->second.value.type == PdfValue::Num) {
                size_t len = (size_t)std::max(0.0, it->second.value.num);
                if (len < obj.stream.size()) obj.stream.resize(len);
            }
        }
    }
    if (doc.objs.empty()) { doc.error = "PDF: no indirect objects found"; return false; }
    // Encryption: authenticate, then decrypt strings and streams in place.
    // (Xref streams and the Encrypt dict itself are never encrypted;
    // strings inside object streams are covered by the ObjStm encryption.)
    if (doc.encrypted) {
        const PdfValue* encRef = doc.trailer.get("Encrypt");
        if (encRef && encRef->type == PdfValue::Ref)
            doc.encryptObjNum = encRef->refNum;
        const PdfValue* enc = doc.resolve(encRef);
        if (!enc || enc->type != PdfValue::Dict) {
            doc.error = "PDF: encryption dictionary not found";
            return false;
        }
        if (!pdfAuthenticate(doc, *enc, doc.security)) {
            doc.error = doc.security.error;
            return false;
        }
        for (auto& kv : doc.objs) {
            int objNum = kv.first;
            PdfObject& obj = kv.second;
            if (objNum == doc.encryptObjNum) continue;
            std::string type = doc.nameOf(obj.value.get("Type"));
            if (type == "XRef") continue;
            pdfDecryptValueStrings(obj.value, doc.security, objNum, obj.gen);
            if (obj.hasStream) {
                bool skipStream = type == "Metadata" &&
                                  !doc.security.encryptMetadata;
                if (!skipStream) {
                    std::vector<uint8_t> plain;
                    if (pdfDecryptBytes(doc.security, doc.security.stmCfm,
                                        objNum, obj.gen, obj.stream.data(),
                                        obj.stream.size(), plain))
                        obj.stream = plain;
                }
            }
        }
    }
    // Object streams: expand compressed objects (catalog/page tree/fonts
    // commonly live here in modern PDFs). Direct objects win over
    // compressed ones with the same number.
    {
        std::vector<int> objStmNums;
        for (const auto& kv : doc.objs)
            if (kv.second.hasStream &&
                doc.nameOf(kv.second.value.get("Type")) == "ObjStm")
                objStmNums.push_back(kv.first);
        for (int stmNum : objStmNums) {
            const PdfObject& stm = doc.objs[stmNum];
            int count = (int)doc.numOf(stm.value.get("N"));
            int first = (int)doc.numOf(stm.value.get("First"));
            std::vector<uint8_t> decoded;
            std::string err;
            if (!decodePdfStream(doc, stm.value, stm.stream, decoded, err))
                continue;
            if (first < 0 || first > (int)decoded.size()) continue;
            std::string header(decoded.begin(), decoded.begin() + first);
            std::vector<long> headerNums;
            {
                const char* hp = header.c_str();
                size_t hi = 0;
                while (hi < header.size()) {
                    double v;
                    size_t used = parseNum(hp + hi, header.size() - hi, v);
                    if (!used) { ++hi; continue; }
                    headerNums.push_back((long)v);
                    hi += used;
                }
            }
            for (int idx = 0; idx < count; ++idx) {
                if (2 * idx + 1 >= (int)headerNums.size()) break;
                int objNum = (int)headerNums[2 * idx];
                long offset = headerNums[2 * idx + 1];
                if (doc.objs.count(objNum)) continue;
                size_t start = (size_t)first + (size_t)std::max(0L, offset);
                if (start >= decoded.size()) continue;
                PdfParser parser((const char*)decoded.data() + start,
                                 decoded.size() - start);
                PdfObject obj;
                obj.value = parser.parseValue();
                obj.gen = 0;
                doc.objs[objNum] = obj;
            }
        }
    }
    return true;
}

struct PdfPage {
    const PdfValue* dict = nullptr;
    double mediaBox[4] = {0, 0, 612, 792};
    double cropBox[4] = {0, 0, 612, 792};
    bool hasCrop = false;
    int rotate = 0;
    const PdfValue* resources = nullptr;
};
bool pdfBox(const PdfDoc& doc, const PdfValue* v, double out[4]) {
    v = doc.resolve(v);
    if (!v || v->type != PdfValue::Array || v->arr.size() < 4) return false;
    for (int i = 0; i < 4; ++i) out[i] = doc.numOf(&v->arr[i]);
    if (out[2] < out[0]) std::swap(out[0], out[2]);
    if (out[3] < out[1]) std::swap(out[1], out[3]);
    return out[2] > out[0] && out[3] > out[1];
}
void walkPages(const PdfDoc& doc, const PdfValue* nodeV, PdfPage inherited,
               std::vector<PdfPage>& pages, int depth) {
    if (depth > 32 || pages.size() > 100000) return;
    const PdfValue* node = doc.resolve(nodeV);
    if (!node || node->type != PdfValue::Dict) return;
    PdfPage cur = inherited;
    double box[4];
    if (pdfBox(doc, node->get("MediaBox"), box))
        std::memcpy(cur.mediaBox, box, sizeof(box));
    if (pdfBox(doc, node->get("CropBox"), box)) {
        std::memcpy(cur.cropBox, box, sizeof(box));
        cur.hasCrop = true;
    }
    if (const PdfValue* r = node->get("Resources")) cur.resources = r;
    if (const PdfValue* rot = node->get("Rotate"))
        cur.rotate = ((int)doc.numOf(rot) % 360 + 360) % 360;
    std::string type = doc.nameOf(node->get("Type"));
    const PdfValue* kids = doc.resolve(node->get("Kids"));
    if (type == "Page" || !kids || kids->type != PdfValue::Array) {
        if (type == "Page" || node->get("Contents") || depth > 0) {
            cur.dict = node;
            if (!cur.hasCrop) std::memcpy(cur.cropBox, cur.mediaBox, sizeof(cur.mediaBox));
            pages.push_back(cur);
        }
        return;
    }
    for (const PdfValue& kid : kids->arr)
        walkPages(doc, &kid, cur, pages, depth + 1);
}
bool pdfPages(const PdfDoc& doc, std::vector<PdfPage>& pages, std::string& err) {
    if (doc.encrypted && !doc.security.authenticated) {
        err = doc.security.error.empty()
                  ? "PDF: encrypted, password required or incorrect"
                  : doc.security.error;
        return false;
    }
    const PdfValue* root = doc.resolve(doc.trailer.get("Root"));
    if (!root || root->type != PdfValue::Dict) {
        // Fallback: find /Type /Catalog.
        for (const auto& kv : doc.objs) {
            const PdfValue& v = kv.second.value;
            if (v.type == PdfValue::Dict && doc.nameOf(v.get("Type")) == "Catalog") {
                root = &v;
                break;
            }
        }
    }
    if (!root) {
        err = "PDF: no document catalog found";
        return false;
    }
    PdfPage inherited;
    walkPages(doc, root->get("Pages"), inherited, pages, 0);
    if (pages.empty()) {
        err = "PDF: no pages found";
        return false;
    }
    return true;
}

// Stream filters.
bool lzwDecode(const uint8_t* d, size_t n, int earlyChange, std::vector<uint8_t>& out) {
    size_t pos = 0;
    uint32_t bitbuf = 0;
    int bitcnt = 0;
    auto readCode = [&](int width) -> int {
        while (bitcnt < width) {
            if (pos >= n) return -1;
            bitbuf = (bitbuf << 8) | d[pos++];
            bitcnt += 8;
        }
        int code = (int)(bitbuf >> (bitcnt - width)) & ((1 << width) - 1);
        bitcnt -= width;
        bitbuf &= bitcnt ? ((1u << bitcnt) - 1) : 0;
        return code;
    };
    std::vector<std::vector<uint8_t>> table;
    auto reset = [&]() {
        table.assign(258, {});
        for (int i = 0; i < 256; ++i) table[i] = {(uint8_t)i};
    };
    reset();
    int width = 9;
    std::vector<uint8_t> prev;
    for (;;) {
        int limit = (1 << width) - (earlyChange ? 1 : 0);
        if ((int)table.size() >= limit && width < 12) ++width;
        int code = readCode(width);
        if (code < 0) break;
        if (code == 256) { reset(); width = 9; prev.clear(); continue; }
        if (code == 257) break;
        std::vector<uint8_t> entry;
        if (code < (int)table.size() && !table[code].empty()) entry = table[code];
        else if (code == (int)table.size() && !prev.empty()) {
            entry = prev;
            entry.push_back(prev[0]);
        } else return false;
        out.insert(out.end(), entry.begin(), entry.end());
        if (out.size() > (512u << 20)) return false;
        if (!prev.empty()) {
            std::vector<uint8_t> added = prev;
            added.push_back(entry[0]);
            if (table.size() < 4096) table.push_back(added);
        }
        prev = entry;
    }
    return true;
}
bool applyPredictor(const PdfDoc& doc, const PdfValue* parms,
                    std::vector<uint8_t>& data, std::string& err) {
    parms = doc.resolve(parms);
    if (!parms || parms->type != PdfValue::Dict) return true;
    int predictor = (int)doc.numOf(parms->get("Predictor"), 1);
    if (predictor <= 1) return true;
    int columns = std::max(1, (int)doc.numOf(parms->get("Columns"), 1));
    int colors = std::max(1, (int)doc.numOf(parms->get("Colors"), 1));
    int bpc = std::max(1, (int)doc.numOf(parms->get("BitsPerComponent"), 8));
    size_t rowSize = ((size_t)colors * columns * bpc + 7) / 8;
    size_t bpp = std::max<size_t>(1, ((size_t)colors * bpc + 7) / 8);
    if (predictor == 2) {  // TIFF horizontal differencing (8bpc)
        if (bpc != 8) return true;
        for (size_t row = 0; row + rowSize <= data.size(); row += rowSize)
            for (size_t i = bpp; i < rowSize; ++i)
                data[row + i] = (uint8_t)(data[row + i] + data[row + i - bpp]);
        return true;
    }
    if (predictor >= 10 && predictor <= 15) {  // PNG
        std::vector<uint8_t> out;
        std::vector<uint8_t> prev(rowSize, 0);
        size_t pos = 0;
        while (pos < data.size()) {
            if (pos + 1 + rowSize > data.size()) {
                // tolerate truncated final row
                if (pos + 1 >= data.size()) break;
                rowSize = data.size() - pos - 1;
                if (rowSize == 0) break;
            }
            int filter = data[pos++];
            std::vector<uint8_t> row(data.begin() + pos, data.begin() + pos + rowSize);
            pos += rowSize;
            for (size_t i = 0; i < rowSize; ++i) {
                int a = i >= bpp ? row[i - bpp] : 0;
                int b = prev[i];
                int c = i >= bpp ? prev[i - bpp] : 0;
                int v = row[i];
                switch (filter) {
                    case 0: break;
                    case 1: v += a; break;
                    case 2: v += b; break;
                    case 3: v += (a + b) / 2; break;
                    case 4: {
                        int p = a + b - c;
                        int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                        v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                        break;
                    }
                    default: err = "PDF: bad PNG predictor filter"; return false;
                }
                row[i] = (uint8_t)v;
            }
            out.insert(out.end(), row.begin(), row.end());
            prev = row;
            if (prev.size() < ((size_t)colors * columns * bpc + 7) / 8)
                prev.resize(((size_t)colors * columns * bpc + 7) / 8, 0);
        }
        data = out;
        return true;
    }
    return true;
}
// Decode a stream. On unsupported filter, returns false with err naming it.
bool decodePdfStream(const PdfDoc& doc, const PdfValue& dict,
                     const std::vector<uint8_t>& raw,
                     std::vector<uint8_t>& out, std::string& err) {
    std::vector<std::string> filters;
    const PdfValue* f = doc.resolve(dict.get("Filter"));
    if (f && f->type == PdfValue::Name) filters.push_back(f->str);
    else if (f && f->type == PdfValue::Array)
        for (const PdfValue& e : f->arr) filters.push_back(doc.nameOf(&e));
    std::vector<const PdfValue*> parmsList;
    const PdfValue* dp = doc.resolve(dict.get("DecodeParms"));
    if (!dp) dp = doc.resolve(dict.get("DP"));
    if (dp && dp->type == PdfValue::Array)
        for (const PdfValue& e : dp->arr) parmsList.push_back(&e);
    else if (dp) parmsList.push_back(dp);
    out = raw;
    for (size_t fi = 0; fi < filters.size(); ++fi) {
        const std::string& name = filters[fi];
        const PdfValue* parms = fi < parmsList.size() ? parmsList[fi] : nullptr;
        std::vector<uint8_t> next;
        if (name == "FlateDecode" || name == "Fl") {
            if (!inflateZlibOrRaw(out.data(), out.size(), next)) {
                err = "PDF: FlateDecode failed";
                return false;
            }
        } else if (name == "ASCIIHexDecode" || name == "AHx") {
            std::string hex;
            for (uint8_t ch : out) {
                if (ch == '>') break;
                if (std::isxdigit(ch)) hex += (char)ch;
            }
            if (hex.size() % 2) hex += '0';
            for (size_t i = 0; i + 1 < hex.size(); i += 2)
                next.push_back((uint8_t)std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16));
        } else if (name == "ASCII85Decode" || name == "A85") {
            uint32_t acc = 0;
            int cnt = 0;
            for (size_t i = 0; i < out.size();) {
                uint8_t ch = out[i++];
                if (std::isspace(ch)) continue;
                if (ch == '~') break;
                if (ch == 'z' && cnt == 0) {
                    next.insert(next.end(), 4, 0);
                    continue;
                }
                if (ch < '!' || ch > 'u') continue;
                acc = acc * 85 + (ch - '!');
                if (++cnt == 5) {
                    next.push_back((uint8_t)(acc >> 24));
                    next.push_back((uint8_t)(acc >> 16));
                    next.push_back((uint8_t)(acc >> 8));
                    next.push_back((uint8_t)acc);
                    acc = 0; cnt = 0;
                }
            }
            if (cnt > 1) {
                for (int k = cnt; k < 5; ++k) acc = acc * 85 + 84;
                for (int k = 0; k < cnt - 1; ++k)
                    next.push_back((uint8_t)(acc >> (24 - 8 * k)));
            }
        } else if (name == "RunLengthDecode" || name == "RL") {
            size_t i = 0;
            while (i < out.size()) {
                int len = out[i++];
                if (len == 128) break;
                if (len < 128) {
                    for (int k = 0; k <= len && i < out.size(); ++k) next.push_back(out[i++]);
                } else {
                    if (i >= out.size()) break;
                    uint8_t v = out[i++];
                    next.insert(next.end(), 257 - len, v);
                }
            }
        } else if (name == "LZWDecode" || name == "LZW") {
            const PdfValue* p = doc.resolve(parms);
            int early = p ? (int)doc.numOf(p->get("EarlyChange"), 1) : 1;
            if (!lzwDecode(out.data(), out.size(), early, next)) {
                err = "PDF: LZWDecode failed";
                return false;
            }
        } else {
            err = "PDF: unsupported stream filter /" + name;
            return false;
        }
        out = next;
        if (!applyPredictor(doc, parms, out, err)) return false;
    }
    return true;
}

// PDF fonts: WinAnsi + Differences + ToUnicode, drawn with the stroke font.
uint32_t winAnsiToUnicode(int code) {
    static const uint32_t hi[32] = {  // 0x80..0x9F
        0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
        0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};
    if (code >= 0x80 && code < 0xA0) return hi[code - 0x80];
    return (uint32_t)code;  // ASCII + Latin-1 range coincide
}
uint32_t glyphNameToUnicode(const std::string& nameIn) {
    std::string name = nameIn;
    size_t dot = name.find('.');
    if (dot != std::string::npos) name = name.substr(0, dot);
    if (name.size() == 1) return (uint32_t)(unsigned char)name[0];
    if (startsWith(name, "uni") && name.size() >= 7)
        return (uint32_t)std::strtoul(name.substr(3, 4).c_str(), nullptr, 16);
    if (startsWith(name, "u") && name.size() >= 5 &&
        name.find_first_not_of("0123456789ABCDEFabcdef", 1) == std::string::npos)
        return (uint32_t)std::strtoul(name.substr(1).c_str(), nullptr, 16);
    static const std::map<std::string, uint32_t> names = {
        {"space",0x20},{"exclam",0x21},{"quotedbl",0x22},{"numbersign",0x23},
        {"dollar",0x24},{"percent",0x25},{"ampersand",0x26},{"quotesingle",0x27},
        {"parenleft",0x28},{"parenright",0x29},{"asterisk",0x2A},{"plus",0x2B},
        {"comma",0x2C},{"hyphen",0x2D},{"minus",0x2D},{"period",0x2E},{"slash",0x2F},
        {"zero",0x30},{"one",0x31},{"two",0x32},{"three",0x33},{"four",0x34},
        {"five",0x35},{"six",0x36},{"seven",0x37},{"eight",0x38},{"nine",0x39},
        {"colon",0x3A},{"semicolon",0x3B},{"less",0x3C},{"equal",0x3D},
        {"greater",0x3E},{"question",0x3F},{"at",0x40},{"bracketleft",0x5B},
        {"backslash",0x5C},{"bracketright",0x5D},{"asciicircum",0x5E},
        {"underscore",0x5F},{"grave",0x60},{"braceleft",0x7B},{"bar",0x7C},
        {"braceright",0x7D},{"asciitilde",0x7E},{"bullet",0x2022},
        {"endash",0x2013},{"emdash",0x2014},{"quoteleft",0x2018},
        {"quoteright",0x2019},{"quotedblleft",0x201C},{"quotedblright",0x201D},
        {"ellipsis",0x2026},{"fi",0xFB01},{"fl",0xFB02},{"ffi",0xFB03},{"ffl",0xFB04},
        {"Euro",0x20AC},{"sterling",0xA3},{"yen",0xA5},{"cent",0xA2},
        {"copyright",0xA9},{"registered",0xAE},{"trademark",0x2122},
        {"degree",0xB0},{"plusminus",0xB1},{"multiply",0xD7},{"divide",0xF7},
        {"nbspace",0xA0},{"softhyphen",0xAD},{"germandbls",0xDF},
    };
    auto it = names.find(name);
    if (it != names.end()) return it->second;
    // Accented letters: Aacute, ecircumflex, ntilde, ... -> base letter.
    if (name.size() > 1 && std::isalpha((unsigned char)name[0])) {
        static const char* suffixes[] = {"acute", "grave", "circumflex", "tilde",
                                         "dieresis", "ring", "cedilla", "macron",
                                         "breve", "caron", "ogonek", "dotaccent",
                                         "hungarumlaut", "slash"};
        for (const char* suf : suffixes)
            if (name.compare(1, std::string::npos, suf) == 0)
                return (uint32_t)(unsigned char)name[0];
    }
    return 0xFFFD;
}
struct PdfFont {
    bool cid = false;
    bool type3 = false;
    std::string subtype;
    std::string baseFont;
    std::map<uint32_t, uint32_t> toUnicode;
    std::map<int, std::string> differences;
    std::vector<double> widths;
    int firstChar = 0;
    double defaultWidth = 600;
    std::map<uint32_t, double> cidWidths;  // /W array
    // Real font: embedded program if present, else system substitute.
    std::shared_ptr<starfont::Font> realFont;
    bool embedded = false;
    std::map<uint32_t, uint32_t> cidToGid;
    bool hasCidToGid = false;
    // Type3
    const PdfValue* charProcs = nullptr;
    const PdfValue* type3Resources = nullptr;
    double fontMatrix[6] = {0.001, 0, 0, 0.001, 0, 0};
    uint32_t gidOf(uint32_t code) const {
        if (!realFont) return 0;
        if (cid) {
            if (hasCidToGid) {
                auto it = cidToGid.find(code);
                if (it != cidToGid.end()) return it->second;
            }
            // Identity CID->GID for embedded CID fonts; otherwise unicode.
            if (embedded && code < (uint32_t)realFont->numGlyphs()) return code;
            uint32_t uni = unicodeOf(code);
            uint32_t gid = realFont->glyphId(uni);
            if (gid) return gid;
            return code < (uint32_t)realFont->numGlyphs() ? code : 0;
        }
        auto dit = differences.find((int)code);
        if (dit != differences.end()) {
            uint32_t gid = realFont->glyphIdByName(dit->second);
            if (gid) return gid;
        }
        uint32_t uni = unicodeOf(code);
        uint32_t gid = realFont->glyphId(uni);
        if (gid) return gid;
        // Embedded subset fonts often map code == GID via a custom cmap
        // that our unicode route misses; try the raw code as GID when the
        // font is embedded and has no better mapping.
        if (embedded && code < (uint32_t)realFont->numGlyphs()) return code;
        return 0;
    }
    double widthOf(uint32_t code) const {
        auto it = cidWidths.find(code);
        if (it != cidWidths.end()) return it->second;
        int idx = (int)code - firstChar;
        if (idx >= 0 && idx < (int)widths.size()) return widths[idx];
        return defaultWidth;
    }
    uint32_t unicodeOf(uint32_t code) const {
        auto it = toUnicode.find(code);
        if (it != toUnicode.end()) return it->second;
        auto dit = differences.find((int)code);
        if (dit != differences.end()) return glyphNameToUnicode(dit->second);
        if (cid) return code < 128 ? code : 0xFFFD;
        return winAnsiToUnicode((int)code);
    }
};
void parseToUnicode(const std::string& cmap, std::map<uint32_t, uint32_t>& out) {
    // Tokenize hex strings and numbers; handle beginbfchar / beginbfrange.
    std::vector<std::string> toks;
    for (size_t i = 0; i < cmap.size();) {
        if (std::isspace((unsigned char)cmap[i])) { ++i; continue; }
        if (cmap[i] == '%') {
            while (i < cmap.size() && cmap[i] != '\n') ++i;
            continue;
        }
        if (cmap[i] == '<' && i + 1 < cmap.size() && cmap[i + 1] != '<') {
            size_t e = cmap.find('>', i);
            if (e == std::string::npos) break;
            toks.push_back(cmap.substr(i, e - i + 1));
            i = e + 1;
            continue;
        }
        if (cmap[i] == '[' || cmap[i] == ']') { toks.push_back(std::string(1, cmap[i++])); continue; }
        size_t s = i;
        while (i < cmap.size() && !std::isspace((unsigned char)cmap[i]) &&
               cmap[i] != '[' && cmap[i] != ']') ++i;
        toks.push_back(cmap.substr(s, i - s));
    }
    auto hexVal = [](const std::string& t) -> uint32_t {
        if (t.size() < 2 || t[0] != '<') return 0;
        std::string h;
        for (size_t i = 1; i + 1 < t.size(); ++i)
            if (std::isxdigit((unsigned char)t[i])) h += t[i];
        if (h.empty()) return 0;
        // UTF-16BE: take last code unit (BMP); surrogate pairs approximated.
        if (h.size() > 4) h = h.substr(h.size() - 4);
        return (uint32_t)std::strtoul(h.c_str(), nullptr, 16);
    };
    enum Mode { None, BfChar, BfRange } mode = None;
    for (size_t i = 0; i < toks.size(); ++i) {
        const std::string& t = toks[i];
        if (t == "beginbfchar") mode = BfChar;
        else if (t == "beginbfrange") mode = BfRange;
        else if (t == "endbfchar" || t == "endbfrange") mode = None;
        else if (mode == BfChar && !t.empty() && t[0] == '<' && i + 1 < toks.size()) {
            out[hexVal(t)] = hexVal(toks[i + 1]);
            ++i;
        } else if (mode == BfRange && !t.empty() && t[0] == '<' && i + 2 < toks.size()) {
            uint32_t lo = hexVal(t), hi = hexVal(toks[i + 1]);
            if (toks[i + 2] == "[") {
                size_t j = i + 3;
                for (uint32_t code = lo; code <= hi && j < toks.size() && toks[j] != "]"; ++code, ++j)
                    out[code] = hexVal(toks[j]);
                i = j;
            } else {
                uint32_t dst = hexVal(toks[i + 2]);
                if (hi >= lo && hi - lo < 65536)
                    for (uint32_t code = lo; code <= hi; ++code)
                        out[code] = dst + (code - lo);
                i += 2;
            }
        }
    }
}

struct PdfRenderer {
    const PdfDoc& doc;
    Canvas& cv;
    std::string warnings;
    std::map<const PdfValue*, PdfFont> fontCache;
    PdfRenderer(const PdfDoc& d, Canvas& c) : doc(d), cv(c) {}
    void warn(const std::string& w) {
        if (warnings.find(w) == std::string::npos) {
            if (!warnings.empty()) warnings += "; ";
            warnings += w;
        }
    }
    const PdfFont& fontFor(const PdfValue* fontDictV) {
        const PdfValue* fd = doc.resolve(fontDictV);
        auto it = fontCache.find(fd);
        if (it != fontCache.end()) return it->second;
        PdfFont font;
        if (fd && fd->type == PdfValue::Dict) {
            std::string subtype = doc.nameOf(fd->get("Subtype"));
            font.subtype = subtype;
            font.cid = subtype == "Type0";
            font.type3 = subtype == "Type3";
            font.baseFont = doc.nameOf(fd->get("BaseFont"));
            if (font.type3) {
                font.charProcs = doc.resolve(fd->get("CharProcs"));
                font.type3Resources = fd->get("Resources");
                const PdfValue* fm = doc.resolve(fd->get("FontMatrix"));
                if (fm && fm->type == PdfValue::Array && fm->arr.size() >= 6)
                    for (int i = 0; i < 6; ++i)
                        font.fontMatrix[i] = doc.numOf(&fm->arr[i]);
            }
            const PdfValue* descendant = fd;
            if (font.cid) {
                const PdfValue* desc = doc.resolve(fd->get("DescendantFonts"));
                if (desc && desc->type == PdfValue::Array && !desc->arr.empty())
                    descendant = doc.resolve(&desc->arr[0]);
                font.defaultWidth = descendant ? doc.numOf(descendant->get("DW"), 1000) : 1000;
                // /W array: c [w...] | cfirst clast w
                const PdfValue* w = descendant ? doc.resolve(descendant->get("W")) : nullptr;
                if (w && w->type == PdfValue::Array) {
                    size_t i = 0;
                    while (i < w->arr.size()) {
                        double c0 = doc.numOf(&w->arr[i++]);
                        if (i >= w->arr.size()) break;
                        const PdfValue* next = doc.resolve(&w->arr[i]);
                        if (next && next->type == PdfValue::Array) {
                            ++i;
                            for (size_t k = 0; k < next->arr.size(); ++k)
                                font.cidWidths[(uint32_t)c0 + (uint32_t)k] = doc.numOf(&next->arr[k]);
                        } else if (i + 1 < w->arr.size()) {
                            double c1 = doc.numOf(&w->arr[i++]);
                            double width = doc.numOf(&w->arr[i++]);
                            for (double c = c0; c <= c1 && c < c0 + 65536; ++c)
                                font.cidWidths[(uint32_t)c] = width;
                        } else break;
                    }
                }
            } else {
                font.firstChar = (int)doc.numOf(fd->get("FirstChar"));
                const PdfValue* widths = doc.resolve(fd->get("Widths"));
                if (widths && widths->type == PdfValue::Array)
                    for (const PdfValue& e : widths->arr) font.widths.push_back(doc.numOf(&e));
                const PdfValue* enc = doc.resolve(fd->get("Encoding"));
                if (enc && enc->type == PdfValue::Dict) {
                    const PdfValue* diffs = doc.resolve(enc->get("Differences"));
                    if (diffs && diffs->type == PdfValue::Array) {
                        int code = 0;
                        for (const PdfValue& e : diffs->arr) {
                            const PdfValue* r = doc.resolve(&e);
                            if (!r) continue;
                            if (r->type == PdfValue::Num) code = (int)r->num;
                            else if (r->type == PdfValue::Name) font.differences[code++] = r->str;
                        }
                    }
                }
            }
            // ToUnicode CMap stream
            const PdfObject* tuObj = doc.resolveObj(fd->get("ToUnicode"));
            if (tuObj && tuObj->hasStream) {
                std::vector<uint8_t> decoded;
                std::string err;
                if (decodePdfStream(doc, tuObj->value, tuObj->stream, decoded, err))
                    parseToUnicode(std::string(decoded.begin(), decoded.end()), font.toUnicode);
            }
            // Embedded font program via FontDescriptor (descendant for CID).
            if (!font.type3) {
                const PdfValue* descriptor = nullptr;
                if (font.cid) {
                    const PdfValue* desc = doc.resolve(fd->get("DescendantFonts"));
                    if (desc && desc->type == PdfValue::Array && !desc->arr.empty()) {
                        const PdfValue* descendant = doc.resolve(&desc->arr[0]);
                        if (descendant) {
                            descriptor = doc.resolve(
                                descendant->get("FontDescriptor"));
                            // CIDToGIDMap stream
                            const PdfObject* mapObj =
                                doc.resolveObj(descendant->get("CIDToGIDMap"));
                            if (mapObj && mapObj->hasStream) {
                                std::vector<uint8_t> decoded;
                                std::string err;
                                if (decodePdfStream(doc, mapObj->value,
                                                    mapObj->stream, decoded,
                                                    err)) {
                                    font.hasCidToGid = true;
                                    for (size_t i = 0; i + 1 < decoded.size();
                                         i += 2)
                                        font.cidToGid[(uint32_t)(i / 2)] =
                                            ((uint32_t)decoded[i] << 8) |
                                            decoded[i + 1];
                                }
                            }
                        }
                    }
                } else {
                    descriptor = doc.resolve(fd->get("FontDescriptor"));
                }
                if (descriptor && descriptor->type == PdfValue::Dict) {
                    for (const char* key : {"FontFile2", "FontFile3"}) {
                        const PdfObject* fileObj =
                            doc.resolveObj(descriptor->get(key));
                        if (fileObj && fileObj->hasStream) {
                            std::vector<uint8_t> decoded;
                            std::string err;
                            if (decodePdfStream(doc, fileObj->value,
                                                fileObj->stream, decoded,
                                                err)) {
                                auto embeddedFont =
                                    std::make_shared<starfont::Font>();
                                if (embeddedFont->loadFromMemory(
                                        decoded.data(), decoded.size())) {
                                    font.realFont = embeddedFont;
                                    font.embedded = true;
                                }
                            }
                            break;
                        }
                    }
                    if (!font.realFont && descriptor->get("FontFile"))
                        warn("PDF Type1 embedded font program not supported; "
                             "using system substitute");
                }
                if (!font.realFont) {
                    // System substitute by BaseFont name (strip subset tag
                    // and style suffixes).
                    std::string name = font.baseFont;
                    size_t plus = name.find('+');
                    if (plus != std::string::npos && plus == 6)
                        name = name.substr(7);
                    bool bold = name.find("Bold") != std::string::npos;
                    bool italic = name.find("Italic") != std::string::npos ||
                                  name.find("Oblique") != std::string::npos;
                    std::string family = name;
                    for (const char* suffix :
                         {",Bold", "-Bold", ",Italic", "-Italic", ",Oblique",
                          "-Oblique", ",BoldItalic", "-BoldItalic", "MT",
                          "PSMT", "-Regular", ",Regular"}) {
                        size_t pos = family.rfind(suffix);
                        if (pos != std::string::npos &&
                            pos + std::strlen(suffix) == family.size())
                            family = family.substr(0, pos);
                    }
                    // Insert spaces before capitals: TimesNewRoman -> Times New Roman
                    std::string spaced;
                    for (size_t i = 0; i < family.size(); ++i) {
                        if (i > 0 && std::isupper((unsigned char)family[i]) &&
                            std::islower((unsigned char)family[i - 1]))
                            spaced += ' ';
                        spaced += family[i] == '-' || family[i] == ','
                                      ? ' '
                                      : family[i];
                    }
                    font.realFont = starfont::findSystemFont(spaced, bold,
                                                             italic);
                }
            }
        }
        auto inserted = fontCache.emplace(fd, std::move(font));
        return inserted.first->second;
    }
    struct GState {
        Mat ctm;
        Color fill{0, 0, 0, 1}, stroke{0, 0, 0, 1};
        double fillAlpha = 1, strokeAlpha = 1;
        double lineWidth = 1;
        int cap = CapButt, join = JoinMiter;
        double miterLimit = 10;
        std::vector<double> dash;
        double dashPhase = 0;
        std::string fillCS = "DeviceGray", strokeCS = "DeviceGray";
        std::string fillPatternName, strokePatternName;
        Color fillPatternBase{0, 0, 0, 1}, strokePatternBase{0, 0, 0, 1};
        // text state
        std::string fontName;
        double fontSize = 0, charSpace = 0, wordSpace = 0, hScale = 100;
        double leading = 0, rise = 0;
        int renderMode = 0;
    };
    std::map<std::string, std::shared_ptr<TileImage>> patternCache;
    Paint shadingPaint(const PdfValue& shading, const Mat& ctm,
                       const Mat& extraMatrix);
    bool drawMeshShading(const PdfObject& shadingObj, const GState& gs);
    void runContent(const std::vector<uint8_t>& content, const PdfValue* resourcesV,
                    GState gs, int depth);
    void drawImageXObject(const PdfValue& dict, const std::vector<uint8_t>& rawStream,
                          const GState& gs, const PdfValue* resourcesV, int depth);
    void drawFormXObject(const PdfObject& obj, const PdfValue* resourcesV,
                         GState gs, int depth) {
        if (depth > 16) { warn("PDF form XObject nesting too deep"); return; }
        std::vector<uint8_t> decoded;
        std::string err;
        if (!decodePdfStream(doc, obj.value, obj.stream, decoded, err)) {
            warn(err);
            return;
        }
        const PdfValue* matrix = doc.resolve(obj.value.get("Matrix"));
        if (matrix && matrix->type == PdfValue::Array && matrix->arr.size() >= 6) {
            Mat m;
            m.a = doc.numOf(&matrix->arr[0]); m.b = doc.numOf(&matrix->arr[1]);
            m.c = doc.numOf(&matrix->arr[2]); m.d = doc.numOf(&matrix->arr[3]);
            m.e = doc.numOf(&matrix->arr[4]); m.f = doc.numOf(&matrix->arr[5]);
            gs.ctm = matMul(gs.ctm, m);
        }
        const PdfValue* res = obj.value.get("Resources");
        runContent(decoded, res ? res : resourcesV, gs, depth + 1);
    }
};

Color cmykToRgb(double c, double m, double y, double k) {
    return Color{(1 - c) * (1 - k), (1 - m) * (1 - k), (1 - y) * (1 - k), 1};
}
// PDF function + shading evaluation.
bool pdfFunctionEval(const PdfDoc& doc, const PdfValue* funcV,
                     const std::vector<double>& inputs,
                     std::vector<double>& outputs, int depth = 0);
bool pdfFunctionEval(const PdfDoc& doc, const PdfValue* funcV,
                     const std::vector<double>& inputs,
                     std::vector<double>& outputs, int depth) {
    if (depth > 8) return false;
    // Array of 1-input functions (one per output component).
    const PdfValue* arr = doc.resolve(funcV);
    if (arr && arr->type == PdfValue::Array) {
        outputs.clear();
        for (const PdfValue& e : arr->arr) {
            std::vector<double> one;
            if (!pdfFunctionEval(doc, &e, inputs, one, depth + 1) || one.empty())
                return false;
            outputs.push_back(one[0]);
        }
        return true;
    }
    const PdfObject* funcObj = doc.resolveObj(funcV);
    const PdfValue* func = doc.resolve(funcV);
    if (!func || func->type != PdfValue::Dict) return false;
    int type = (int)doc.numOf(func->get("FunctionType"), -1);
    auto numArray = [&](const char* key) {
        std::vector<double> out;
        const PdfValue* v = doc.resolve(func->get(key));
        if (v && v->type == PdfValue::Array)
            for (const PdfValue& e : v->arr) out.push_back(doc.numOf(&e));
        return out;
    };
    std::vector<double> domain = numArray("Domain");
    std::vector<double> range = numArray("Range");
    std::vector<double> in = inputs;
    for (size_t i = 0; i < in.size() && 2 * i + 1 < domain.size(); ++i)
        in[i] = clampd(in[i], domain[2 * i], domain[2 * i + 1]);
    auto clampRange = [&]() {
        for (size_t i = 0; i < outputs.size() && 2 * i + 1 < range.size(); ++i)
            outputs[i] = clampd(outputs[i], range[2 * i], range[2 * i + 1]);
    };
    if (type == 2) {  // exponential interpolation
        std::vector<double> c0 = numArray("C0");
        std::vector<double> c1 = numArray("C1");
        if (c0.empty()) c0 = {0};
        if (c1.empty()) c1 = {1};
        double exponent = doc.numOf(func->get("N"), 1);
        double t = in.empty() ? 0 : in[0];
        double f = std::pow(clampd(t, 0, 1), exponent);
        outputs.assign(std::max(c0.size(), c1.size()), 0);
        for (size_t i = 0; i < outputs.size(); ++i) {
            double a = i < c0.size() ? c0[i] : 0;
            double b = i < c1.size() ? c1[i] : 0;
            outputs[i] = a + (b - a) * f;
        }
        clampRange();
        return true;
    }
    if (type == 3) {  // stitching
        const PdfValue* funcs = doc.resolve(func->get("Functions"));
        std::vector<double> bounds = numArray("Bounds");
        std::vector<double> encode = numArray("Encode");
        if (!funcs || funcs->type != PdfValue::Array || funcs->arr.empty())
            return false;
        double t = in.empty() ? 0 : in[0];
        double d0 = domain.size() >= 2 ? domain[0] : 0;
        double d1 = domain.size() >= 2 ? domain[1] : 1;
        size_t idx = 0;
        double lo = d0;
        while (idx < bounds.size() && t > bounds[idx]) {
            lo = bounds[idx];
            ++idx;
        }
        double hi = idx < bounds.size() ? bounds[idx] : d1;
        if (idx >= funcs->arr.size()) idx = funcs->arr.size() - 1;
        double e0 = 2 * idx < encode.size() ? encode[2 * idx] : 0;
        double e1 = 2 * idx + 1 < encode.size() ? encode[2 * idx + 1] : 1;
        double mapped = hi > lo ? e0 + (t - lo) * (e1 - e0) / (hi - lo) : e0;
        if (!pdfFunctionEval(doc, &funcs->arr[idx], {mapped}, outputs,
                             depth + 1))
            return false;
        clampRange();
        return true;
    }
    if (type == 0 && funcObj && funcObj->hasStream) {  // sampled
        std::vector<double> size = numArray("Size");
        int bps = (int)doc.numOf(func->get("BitsPerSample"), 8);
        std::vector<double> encode = numArray("Encode");
        std::vector<double> decode = numArray("Decode");
        if (size.empty() || in.empty()) return false;
        // 1-input sampled functions (the common shading case); multi-input
        // approximated by first input only.
        int samples = (int)size[0];
        double d0 = domain.size() >= 2 ? domain[0] : 0;
        double d1 = domain.size() >= 2 ? domain[1] : 1;
        double e0 = encode.size() >= 2 ? encode[0] : 0;
        double e1 = encode.size() >= 2 ? encode[1] : samples - 1;
        double pos = d1 > d0 ? e0 + (in[0] - d0) * (e1 - e0) / (d1 - d0) : e0;
        pos = clampd(pos, 0, samples - 1);
        int i0 = (int)std::floor(pos);
        int i1 = std::min(samples - 1, i0 + 1);
        double frac = pos - i0;
        std::vector<uint8_t> data;
        std::string err;
        if (!decodePdfStream(doc, funcObj->value, funcObj->stream, data, err))
            return false;
        int comps = range.size() >= 2 ? (int)range.size() / 2 : 1;
        auto sampleAt = [&](int index, int comp) {
            size_t bitPos = ((size_t)index * comps + comp) * bps;
            size_t bytePos = bitPos / 8;
            if (bytePos >= data.size()) return 0.0;
            uint32_t v = 0;
            if (bps == 8) v = data[bytePos];
            else if (bps == 16)
                v = ((uint32_t)data[bytePos] << 8) |
                    (bytePos + 1 < data.size() ? data[bytePos + 1] : 0);
            else if (bps == 32) {
                for (int k = 0; k < 4 && bytePos + k < data.size(); ++k)
                    v = (v << 8) | data[bytePos + k];
            } else {
                int shift = 8 - bps - (int)(bitPos % 8);
                v = (data[bytePos] >> shift) & ((1u << bps) - 1);
            }
            double maxV = (double)((1ull << bps) - 1);
            double t = maxV > 0 ? v / maxV : 0;
            if (2 * comp + 1 < (int)decode.size())
                t = decode[2 * comp] + t * (decode[2 * comp + 1] - decode[2 * comp]);
            else if (2 * comp + 1 < (int)range.size())
                t = range[2 * comp] + t * (range[2 * comp + 1] - range[2 * comp]);
            return t;
        };
        outputs.assign(comps, 0);
        for (int c = 0; c < comps; ++c)
            outputs[c] = sampleAt(i0, c) * (1 - frac) + sampleAt(i1, c) * frac;
        clampRange();
        return true;
    }
    if (type == 4 && funcObj && funcObj->hasStream) {  // PostScript calculator
        std::vector<uint8_t> data;
        std::string err;
        if (!decodePdfStream(doc, funcObj->value, funcObj->stream, data, err))
            return false;
        std::string code(data.begin(), data.end());
        std::vector<double> stack = in;
        // Tokenize: numbers, { } blocks (as token ranges), operators.
        struct Tok { bool isNum; double num; std::string word; };
        std::vector<Tok> toks;
        for (size_t i = 0; i < code.size();) {
            if (std::isspace((unsigned char)code[i])) { ++i; continue; }
            if (code[i] == '%') {
                while (i < code.size() && code[i] != '\n') ++i;
                continue;
            }
            if (code[i] == '{' || code[i] == '}') {
                toks.push_back({false, 0, std::string(1, code[i++])});
                continue;
            }
            size_t start = i;
            while (i < code.size() && !std::isspace((unsigned char)code[i]) &&
                   code[i] != '{' && code[i] != '}')
                ++i;
            std::string word = code.substr(start, i - start);
            double num;
            size_t used = parseNum(word.c_str(), word.size(), num);
            if (used == word.size()) toks.push_back({true, num, ""});
            else toks.push_back({false, 0, word});
        }
        std::function<bool(size_t, size_t)> exec = [&](size_t begin,
                                                       size_t end) -> bool {
            auto pop = [&]() {
                double v = stack.empty() ? 0 : stack.back();
                if (!stack.empty()) stack.pop_back();
                return v;
            };
            for (size_t i = begin; i < end; ++i) {
                const Tok& tok = toks[i];
                if (tok.isNum) { stack.push_back(tok.num); continue; }
                const std::string& op = tok.word;
                if (op == "{" ) {
                    // Find matching close; block is consumed by if/ifelse,
                    // which look ahead. Bare block: skip.
                    int nest = 1;
                    size_t j = i + 1;
                    while (j < end && nest > 0) {
                        if (toks[j].word == "{") ++nest;
                        else if (toks[j].word == "}") --nest;
                        ++j;
                    }
                    i = j - 1;
                    continue;
                }
                if (op == "if" || op == "ifelse") {
                    // Blocks precede the operator; we need them. This simple
                    // interpreter instead expects blocks already skipped, so
                    // handle via pre-scan below (not reached in practice for
                    // generated functions without conditionals).
                    continue;
                }
                if (op == "add") { double b = pop(), a = pop(); stack.push_back(a + b); }
                else if (op == "sub") { double b = pop(), a = pop(); stack.push_back(a - b); }
                else if (op == "mul") { double b = pop(), a = pop(); stack.push_back(a * b); }
                else if (op == "div") { double b = pop(), a = pop(); stack.push_back(b != 0 ? a / b : 0); }
                else if (op == "idiv") { double b = pop(), a = pop(); stack.push_back(b != 0 ? (int)(a / b) : 0); }
                else if (op == "mod") { double b = pop(), a = pop(); stack.push_back(b != 0 ? std::fmod(a, b) : 0); }
                else if (op == "neg") stack.push_back(-pop());
                else if (op == "abs") stack.push_back(std::fabs(pop()));
                else if (op == "sqrt") stack.push_back(std::sqrt(std::fabs(pop())));
                else if (op == "sin") stack.push_back(std::sin(pop() * kPi / 180));
                else if (op == "cos") stack.push_back(std::cos(pop() * kPi / 180));
                else if (op == "atan") { double b = pop(), a = pop(); double v = std::atan2(a, b) * 180 / kPi; stack.push_back(v < 0 ? v + 360 : v); }
                else if (op == "exp") { double b = pop(), a = pop(); stack.push_back(std::pow(a, b)); }
                else if (op == "ln") stack.push_back(std::log(std::max(1e-30, pop())));
                else if (op == "log") stack.push_back(std::log10(std::max(1e-30, pop())));
                else if (op == "floor") stack.push_back(std::floor(pop()));
                else if (op == "ceiling") stack.push_back(std::ceil(pop()));
                else if (op == "round") stack.push_back(std::round(pop()));
                else if (op == "truncate") stack.push_back(std::trunc(pop()));
                else if (op == "cvi") stack.push_back((int)pop());
                else if (op == "cvr") { /* no-op */ }
                else if (op == "dup") { if (!stack.empty()) stack.push_back(stack.back()); }
                else if (op == "exch") { double b = pop(), a = pop(); stack.push_back(b); stack.push_back(a); }
                else if (op == "pop") pop();
                else if (op == "copy") {
                    int nCopy = (int)pop();
                    if (nCopy > 0 && nCopy <= (int)stack.size()) {
                        std::vector<double> part(stack.end() - nCopy, stack.end());
                        stack.insert(stack.end(), part.begin(), part.end());
                    }
                } else if (op == "index") {
                    int idx = (int)pop();
                    double v = idx >= 0 && idx < (int)stack.size()
                                   ? stack[stack.size() - 1 - idx] : 0;
                    stack.push_back(v);
                } else if (op == "roll") {
                    int j = (int)pop(), nRoll = (int)pop();
                    if (nRoll > 1 && nRoll <= (int)stack.size()) {
                        j = ((j % nRoll) + nRoll) % nRoll;
                        std::rotate(stack.end() - nRoll, stack.end() - j,
                                    stack.end());
                    }
                } else if (op == "eq") { double b = pop(), a = pop(); stack.push_back(a == b ? 1 : 0); }
                else if (op == "ne") { double b = pop(), a = pop(); stack.push_back(a != b ? 1 : 0); }
                else if (op == "gt") { double b = pop(), a = pop(); stack.push_back(a > b ? 1 : 0); }
                else if (op == "ge") { double b = pop(), a = pop(); stack.push_back(a >= b ? 1 : 0); }
                else if (op == "lt") { double b = pop(), a = pop(); stack.push_back(a < b ? 1 : 0); }
                else if (op == "le") { double b = pop(), a = pop(); stack.push_back(a <= b ? 1 : 0); }
                else if (op == "and") { double b = pop(), a = pop(); stack.push_back((a != 0 && b != 0) ? 1 : 0); }
                else if (op == "or") { double b = pop(), a = pop(); stack.push_back((a != 0 || b != 0) ? 1 : 0); }
                else if (op == "not") stack.push_back(pop() == 0 ? 1 : 0);
                else if (op == "xor") { double b = pop(), a = pop(); stack.push_back((a != 0) != (b != 0) ? 1 : 0); }
                else if (op == "bitshift") { int sh = (int)pop(); int a = (int)pop(); stack.push_back(sh >= 0 ? a << sh : a >> (-sh)); }
                else if (op == "true") stack.push_back(1);
                else if (op == "false") stack.push_back(0);
                // unknown operators ignored
            }
            return true;
        };
        // Handle if/ifelse by rewriting: evaluate with block stack.
        // (Simple approach: run exec; conditional blocks were skipped, which
        // is correct only when the condition is false. For correctness with
        // common generated functions we do a second pass implementation:)
        {
            // Re-run with a proper interpreter that tracks blocks.
            stack = in;
            struct Block { size_t begin, end; };
            std::vector<Block> blockStack;
            std::function<bool(size_t, size_t)> run =
                [&](size_t begin, size_t end) -> bool {
                auto pop = [&]() {
                    double v = stack.empty() ? 0 : stack.back();
                    if (!stack.empty()) stack.pop_back();
                    return v;
                };
                for (size_t i = begin; i < end; ++i) {
                    const Tok& tok = toks[i];
                    if (tok.isNum) { stack.push_back(tok.num); continue; }
                    const std::string& op = tok.word;
                    if (op == "{") {
                        int nest = 1;
                        size_t j = i + 1;
                        while (j < end && nest > 0) {
                            if (toks[j].word == "{") ++nest;
                            else if (toks[j].word == "}") --nest;
                            ++j;
                        }
                        blockStack.push_back({i + 1, j - 1});
                        i = j - 1;
                        continue;
                    }
                    if (op == "if") {
                        Block blk = blockStack.empty() ? Block{0, 0}
                                                       : blockStack.back();
                        if (!blockStack.empty()) blockStack.pop_back();
                        if (pop() != 0) run(blk.begin, blk.end);
                        continue;
                    }
                    if (op == "ifelse") {
                        Block elseBlk = blockStack.back(); blockStack.pop_back();
                        Block ifBlk = blockStack.back(); blockStack.pop_back();
                        if (pop() != 0) run(ifBlk.begin, ifBlk.end);
                        else run(elseBlk.begin, elseBlk.end);
                        continue;
                    }
                    // Delegate arithmetic to exec() on a single token by
                    // temporarily using a one-token range: instead duplicate
                    // via exec on the fly is complex; use a marker approach:
                    // push op handling through exec with stack preserved.
                    // exec() captures stack by reference, so this works.
                    exec(i, i + 1);
                }
                return true;
            };
            run(0, toks.size());
        }
        outputs = stack;
        clampRange();
        return !outputs.empty();
    }
    return false;
}
// Convert shading color components to RGB using the shading ColorSpace.
Color pdfShadingColor(const PdfDoc& doc, const PdfValue* csV,
                      const std::vector<double>& comps) {
    std::string csName;
    const PdfValue* cs = doc.resolve(csV);
    if (cs && cs->type == PdfValue::Name) csName = cs->str;
    else if (cs && cs->type == PdfValue::Array && !cs->arr.empty())
        csName = doc.nameOf(&cs->arr[0]);
    if (csName == "DeviceRGB" || csName == "CalRGB" || comps.size() == 3) {
        if (comps.size() >= 3)
            return Color{clampd(comps[0], 0, 1), clampd(comps[1], 0, 1),
                         clampd(comps[2], 0, 1), 1};
    }
    if (csName == "DeviceCMYK" || comps.size() == 4) {
        if (comps.size() >= 4)
            return cmykToRgb(comps[0], comps[1], comps[2], comps[3]);
    }
    if ((csName == "Separation" || csName == "DeviceN") && cs &&
        cs->type == PdfValue::Array && cs->arr.size() >= 4) {
        std::vector<double> alt;
        if (pdfFunctionEval(doc, &cs->arr[3], comps, alt))
            return pdfShadingColor(doc, &cs->arr[2], alt);
    }
    if (!comps.empty()) {
        double v = clampd(comps[0], 0, 1);
        if (csName == "Separation" || csName == "DeviceN") v = 1 - v;
        return Color{v, v, v, 1};
    }
    return Color{0, 0, 0, 1};
}



// Wrap raw CCITTFaxDecode data in a minimal TIFF so libavcodec's TIFF
// decoder (which implements CCITT Group 3/4) can decode it.
std::vector<uint8_t> wrapCcittAsTiff(const uint8_t* data, size_t n, int w,
                                     int h, int K, bool blackIs1,
                                     bool byteAlign) {
    std::vector<uint8_t> out;
    auto put16 = [&](uint16_t v) {
        out.push_back((uint8_t)v);
        out.push_back((uint8_t)(v >> 8));
    };
    auto put32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i)));
    };
    out.push_back('I'); out.push_back('I');
    put16(42);
    put32(8);  // IFD offset
    struct Entry { uint16_t tag, type; uint32_t count, value; };
    int compression = K < 0 ? 4 : 3;
    uint32_t tOptions = 0;
    if (K > 0) tOptions |= 1;        // 2D encoding (T4)
    if (byteAlign) tOptions |= 4;    // fill bits to byte-align rows
    const int numEntries = 11;
    uint32_t stripOffset = 8 + 2 + numEntries * 12 + 4;
    Entry entries[numEntries] = {
        {256, 4, 1, (uint32_t)w},              // ImageWidth
        {257, 4, 1, (uint32_t)h},              // ImageLength
        {258, 3, 1, 1},                        // BitsPerSample
        {259, 3, 1, (uint32_t)compression},    // Compression
        {262, 3, 1, blackIs1 ? 0u : 1u},       // PhotometricInterpretation
        {273, 4, 1, stripOffset},              // StripOffsets
        {277, 3, 1, 1},                        // SamplesPerPixel
        {278, 4, 1, (uint32_t)h},              // RowsPerStrip
        {279, 4, 1, (uint32_t)n},              // StripByteCounts
        {284, 3, 1, 1},                        // PlanarConfiguration
        {(uint16_t)(K < 0 ? 293 : 292), 4, 1, tOptions},  // T6/T4Options
    };
    put16(numEntries);
    for (const Entry& e : entries) {
        put16(e.tag);
        put16(e.type);
        put32(e.count);
        put32(e.value);
    }
    put32(0);  // next IFD
    out.insert(out.end(), data, data + n);
    return out;
}

void PdfRenderer::drawImageXObject(const PdfValue& dict,
                                   const std::vector<uint8_t>& rawStream,
                                   const GState& gs, const PdfValue* resourcesV,
                                   int depth) {
    (void)resourcesV; (void)depth;
    int iw = (int)doc.numOf(dict.get("Width"));
    int ih = (int)doc.numOf(dict.get("Height"));
    if (iw <= 0 || ih <= 0 || iw > 32768 || ih > 32768) return;
    bool imageMask = false;
    if (const PdfValue* im = doc.resolve(dict.get("ImageMask")))
        imageMask = im->type == PdfValue::Bool && im->boolean;
    int bpc = (int)doc.numOf(dict.get("BitsPerComponent"), imageMask ? 1 : 8);
    // Color space -> component count + kind
    std::string csName;
    const PdfValue* csBase = nullptr;
    const PdfValue* lookup = nullptr;
    int comps = 1;
    const PdfValue* cs = doc.resolve(dict.get("ColorSpace"));
    if (cs && cs->type == PdfValue::Name) csName = cs->str;
    else if (cs && cs->type == PdfValue::Array && !cs->arr.empty()) {
        csName = doc.nameOf(&cs->arr[0]);
        if (cs->arr.size() > 1) csBase = doc.resolve(&cs->arr[1]);
        if (cs->arr.size() > 2) lookup = doc.resolve(&cs->arr[2]);
        if (csName == "ICCBased" && csBase) {
            const PdfObject* prof = doc.resolveObj(&cs->arr[1]);
            if (prof) comps = (int)doc.numOf(prof->value.get("N"), 3);
        }
        if (csName == "DeviceN" && cs->arr.size() > 1) {
            const PdfValue* names = doc.resolve(&cs->arr[1]);
            if (names && names->type == PdfValue::Array) comps = (int)names->arr.size();
        }
    }
    if (csName == "DeviceRGB" || csName == "RGB" || csName == "CalRGB") comps = 3;
    else if (csName == "DeviceCMYK" || csName == "CMYK") comps = 4;
    else if (csName == "DeviceGray" || csName == "G" || csName == "CalGray") comps = 1;
    else if (csName == "Indexed" || csName == "I") comps = 1;
    else if (csName == "Pattern") { warn("PDF pattern image skipped"); return; }
    else if (csName.empty() && !imageMask) comps = 1;
    // Decode array
    std::vector<double> decode;
    const PdfValue* dec = doc.resolve(dict.get("Decode"));
    if (dec && dec->type == PdfValue::Array)
        for (const PdfValue& e : dec->arr) decode.push_back(doc.numOf(&e));
    // Direct-coded image filters (DCT/JPX/CCITT/JBIG2) decode to pixels via
    // FFmpeg instead of raw samples.
    {
        std::vector<std::string> filters;
        const PdfValue* f = doc.resolve(dict.get("Filter"));
        if (f && f->type == PdfValue::Name) filters.push_back(f->str);
        else if (f && f->type == PdfValue::Array)
            for (const PdfValue& e : f->arr) filters.push_back(doc.nameOf(&e));
        auto hasFilter = [&](const char* name) {
            return std::find(filters.begin(), filters.end(), name) != filters.end();
        };
        bool isDct = hasFilter("DCTDecode") || hasFilter("DCT");
        bool isJpx = hasFilter("JPXDecode");
        bool isCcitt = hasFilter("CCITTFaxDecode") || hasFilter("CCF");
        bool isJbig2 = hasFilter("JBIG2Decode");
        if (isDct || isJpx || isCcitt || isJbig2) {
            // Strip any preceding ASCII filters (rare) by decoding them.
            std::vector<uint8_t> coded = rawStream;
            if (filters.size() > 1) {
                PdfValue subDict;
                subDict.type = PdfValue::Dict;
                PdfValue subFilters;
                subFilters.type = PdfValue::Array;
                for (const std::string& name : filters) {
                    if (name == "DCTDecode" || name == "DCT" ||
                        name == "JPXDecode" || name == "CCITTFaxDecode" ||
                        name == "CCF" || name == "JBIG2Decode")
                        break;
                    PdfValue fv;
                    fv.type = PdfValue::Name;
                    fv.str = name;
                    subFilters.arr.push_back(fv);
                }
                if (!subFilters.arr.empty()) {
                    subDict.dict["Filter"] = subFilters;
                    std::vector<uint8_t> decoded;
                    std::string derr;
                    if (decodePdfStream(doc, subDict, coded, decoded, derr))
                        coded = decoded;
                }
            }
            DecodedImage img;
            std::string derr;
            bool ok = false;
            if (isJbig2) {
                // Native decoder (bundled FFmpeg has no JBIG2 decoder).
                // JBIG2Globals lives in the DecodeParms for this filter.
                std::vector<uint8_t> globals;
                const PdfValue* dp = doc.resolve(dict.get("DecodeParms"));
                if (!dp) dp = doc.resolve(dict.get("DP"));
                const PdfValue* parms = dp;
                if (dp && dp->type == PdfValue::Array) {
                    size_t idx = 0;
                    for (size_t i = 0; i < filters.size(); ++i)
                        if (filters[i] == "JBIG2Decode") idx = i;
                    parms = idx < dp->arr.size() ? doc.resolve(&dp->arr[idx])
                                                 : nullptr;
                }
                if (parms) {
                    if (const PdfObject* g =
                            doc.resolveObj(parms->get("JBIG2Globals"))) {
                        globals = g->stream;
                        if (g->value.get("Filter")) {
                            std::vector<uint8_t> decoded;
                            std::string gerr;
                            if (decodePdfStream(doc, g->value, globals,
                                                decoded, gerr))
                                globals = decoded;
                        }
                    }
                }
                StarJbig2Image jb;
                ok = StarDecodeJbig2(
                    coded.data(), coded.size(),
                    globals.empty() ? nullptr : globals.data(),
                    globals.size(), iw, ih, jb);
                if (ok) {
                    img.w = jb.width;
                    img.h = jb.height;
                    img.rgba.resize((size_t)img.w * img.h * 4);
                    for (size_t i = 0; i < jb.bits.size(); ++i) {
                        uint8_t gray = jb.bits[i] ? 0 : 255; // 1 = black
                        img.rgba[i * 4] = gray;
                        img.rgba[i * 4 + 1] = gray;
                        img.rgba[i * 4 + 2] = gray;
                        img.rgba[i * 4 + 3] = 255;
                    }
                } else {
                    derr = jb.error;
                }
            }
#ifdef STAR_SVG_PDF_HAVE_FFMPEG
            else if (isCcitt) {
                const PdfValue* parms = doc.resolve(dict.get("DecodeParms"));
                if (!parms) parms = doc.resolve(dict.get("DP"));
                if (parms && parms->type == PdfValue::Array &&
                    !parms->arr.empty())
                    parms = doc.resolve(&parms->arr[0]);
                int K = parms ? (int)doc.numOf(parms->get("K")) : 0;
                int columns = parms ? (int)doc.numOf(parms->get("Columns"), iw)
                                    : iw;
                bool blackIs1 = false, byteAlign = false;
                if (parms) {
                    const PdfValue* b = doc.resolve(parms->get("BlackIs1"));
                    if (b && b->type == PdfValue::Bool) blackIs1 = b->boolean;
                    const PdfValue* e = doc.resolve(
                        parms->get("EncodedByteAlign"));
                    if (e && e->type == PdfValue::Bool) byteAlign = e->boolean;
                }
                std::vector<uint8_t> tiff = wrapCcittAsTiff(
                    coded.data(), coded.size(), columns > 0 ? columns : iw, ih,
                    K, blackIs1, byteAlign);
                ok = ffmpegDecodeImage(tiff.data(), tiff.size(),
                                       AV_CODEC_ID_TIFF, img, derr);
            } else {
                ok = ffmpegDecodeImage(
                    coded.data(), coded.size(),
                    isDct ? AV_CODEC_ID_MJPEG : AV_CODEC_ID_JPEG2000, img,
                    derr);
            }
#else
            else {
                warn(std::string("PDF ") +
                     (isDct ? "JPEG (DCTDecode)"
                            : isJpx ? "JPEG2000 (JPXDecode)" : "CCITTFaxDecode") +
                     " image skipped (built without FFmpeg)");
                return;
            }
#endif
            if (!ok) {
                warn(std::string("PDF ") +
                     (isJbig2 ? "JBIG2Decode"
                              : isDct ? "JPEG (DCTDecode)"
                                      : isJpx ? "JPEG2000 (JPXDecode)"
                                              : "CCITTFaxDecode") +
                     " image decode failed: " + derr);
                return;
            }
            // Decode array inversion (common for CCITT masks: [1 0]).
            if (decode.size() >= 2 && decode[0] > decode[1]) {
                for (size_t i = 0; i + 3 < img.rgba.size(); i += 4) {
                    img.rgba[i] = 255 - img.rgba[i];
                    img.rgba[i + 1] = 255 - img.rgba[i + 1];
                    img.rgba[i + 2] = 255 - img.rgba[i + 2];
                }
            }
            if (imageMask) {
                // Paint with current fill color, alpha from luminance.
                for (size_t i = 0; i + 3 < img.rgba.size(); i += 4) {
                    double lum = img.rgba[i] / 255.0;
                    img.rgba[i] = (uint8_t)std::lround(gs.fill.r * 255);
                    img.rgba[i + 1] = (uint8_t)std::lround(gs.fill.g * 255);
                    img.rgba[i + 2] = (uint8_t)std::lround(gs.fill.b * 255);
                    img.rgba[i + 3] = (uint8_t)std::lround(lum * 255);
                }
            }
            // SMask
            if (const PdfObject* sm = doc.resolveObj(dict.get("SMask"))) {
                int smW = (int)doc.numOf(sm->value.get("Width"));
                int smH = (int)doc.numOf(sm->value.get("Height"));
                std::vector<uint8_t> smData;
                std::string serr;
                if (smW > 0 && smH > 0 &&
                    decodePdfStream(doc, sm->value, sm->stream, smData, serr)) {
                    int smBpc = (int)doc.numOf(
                        sm->value.get("BitsPerComponent"), 8);
                    size_t smRowBytes = ((size_t)smW * smBpc + 7) / 8;
                    for (int y = 0; y < img.h; ++y)
                        for (int x = 0; x < img.w; ++x) {
                            int sx = std::min(smW - 1, x * smW / img.w);
                            int sy = std::min(smH - 1, y * smH / img.h);
                            size_t bytePos = (size_t)sy * smRowBytes +
                                             (size_t)sx * smBpc / 8;
                            double t = 1;
                            if (bytePos < smData.size())
                                t = smBpc == 8 ? smData[bytePos] / 255.0
                                               : ((smData[bytePos] >>
                                                   (7 - (sx * smBpc) % 8)) & 1);
                            uint8_t& a = img.rgba[((size_t)y * img.w + x) * 4 + 3];
                            a = (uint8_t)std::lround(a * t);
                        }
                }
            }
            Mat flip;
            flip.d = -1;
            flip.f = 1;
            Mat mat = matMul(gs.ctm, flip);
            cv.drawImage(img.rgba.data(), img.w, img.h, mat, gs.fillAlpha);
            return;
        }
    }
    std::vector<uint8_t> data;
    std::string err;
    if (!decodePdfStream(doc, dict, rawStream, data, err)) {
        warn(err + " (image skipped)");
        return;
    }
    size_t rowBits = (size_t)iw * comps * bpc;
    size_t rowBytes = (rowBits + 7) / 8;
    if (data.size() < rowBytes * (size_t)ih) {
        warn("PDF image data truncated");
        // proceed with what we have; missing rows read as 0
    }
    auto sample = [&](int x, int y, int comp) -> double {
        size_t bitPos = (size_t)y * rowBytes * 8 + ((size_t)x * comps + comp) * bpc;
        size_t bytePos = bitPos / 8;
        if (bytePos >= data.size()) return 0;
        uint32_t v = 0;
        if (bpc == 8) v = data[bytePos];
        else if (bpc == 16) {
            v = ((uint32_t)data[bytePos] << 8) |
                (bytePos + 1 < data.size() ? data[bytePos + 1] : 0);
        } else {
            int shift = 8 - bpc - (int)(bitPos % 8);
            v = (data[bytePos] >> shift) & ((1u << bpc) - 1);
        }
        double maxV = (double)((1u << bpc) - 1);
        double t = maxV > 0 ? v / maxV : 0;
        if ((int)decode.size() >= (comp + 1) * 2) {
            double d0 = decode[comp * 2], d1 = decode[comp * 2 + 1];
            // For Indexed, decode maps to index range, handled by caller via
            // raw value; here decode is in sample units for indexed.
            if (csName == "Indexed" || csName == "I")
                return clampd(d0 + t * (d1 - d0), 0, 255);
            t = d0 + t * (d1 - d0);
        }
        return clampd(t, 0, 1);
    };
    // SMask
    std::vector<uint8_t> smaskData;
    int smW = 0, smH = 0, smBpc = 8;
    if (const PdfObject* sm = doc.resolveObj(dict.get("SMask"))) {
        smW = (int)doc.numOf(sm->value.get("Width"));
        smH = (int)doc.numOf(sm->value.get("Height"));
        smBpc = (int)doc.numOf(sm->value.get("BitsPerComponent"), 8);
        std::string serr;
        if (!decodePdfStream(doc, sm->value, sm->stream, smaskData, serr)) {
            warn("PDF SMask skipped: " + serr);
            smW = smH = 0;
        }
    }
    std::vector<uint8_t> rgba((size_t)iw * ih * 4, 0);
    for (int y = 0; y < ih; ++y) {
        for (int x = 0; x < iw; ++x) {
            uint8_t* px = &rgba[((size_t)y * iw + x) * 4];
            double alpha = 1;
            if (imageMask) {
                double t = sample(x, y, 0);
                // Default Decode [0 1]: 1 = painted. sample() already applied
                // Decode, so t near 1 means painted.
                if (decode.empty()) t = sample(x, y, 0);
                Color c = gs.fill;
                px[0] = (uint8_t)std::lround(c.r * 255);
                px[1] = (uint8_t)std::lround(c.g * 255);
                px[2] = (uint8_t)std::lround(c.b * 255);
                alpha = t > 0.5 ? 1 : 0;
            } else if (csName == "Indexed" || csName == "I") {
                int idx = (int)std::lround(sample(x, y, 0) *
                                           (decode.size() >= 2 ? 1 : ((1 << bpc) - 1)));
                // base color space component count
                std::string baseName;
                int baseComps = 3;
                if (csBase && csBase->type == PdfValue::Name) baseName = csBase->str;
                else if (csBase && csBase->type == PdfValue::Array && !csBase->arr.empty())
                    baseName = doc.nameOf(&csBase->arr[0]);
                if (baseName == "DeviceGray" || baseName == "CalGray") baseComps = 1;
                else if (baseName == "DeviceCMYK") baseComps = 4;
                std::string table;
                if (lookup && lookup->type == PdfValue::Str) table = lookup->str;
                else if (const PdfObject* lo = doc.resolveObj(lookup)) {
                    std::vector<uint8_t> dec2;
                    std::string e2;
                    if (decodePdfStream(doc, lo->value, lo->stream, dec2, e2))
                        table.assign(dec2.begin(), dec2.end());
                }
                size_t off = (size_t)idx * baseComps;
                auto byteAt = [&](size_t o) {
                    return o < table.size() ? (uint8_t)table[o] : (uint8_t)0;
                };
                if (baseComps == 1) px[0] = px[1] = px[2] = byteAt(off);
                else if (baseComps == 4) {
                    Color c = cmykToRgb(byteAt(off) / 255.0, byteAt(off + 1) / 255.0,
                                        byteAt(off + 2) / 255.0, byteAt(off + 3) / 255.0);
                    px[0] = (uint8_t)std::lround(c.r * 255);
                    px[1] = (uint8_t)std::lround(c.g * 255);
                    px[2] = (uint8_t)std::lround(c.b * 255);
                } else {
                    px[0] = byteAt(off); px[1] = byteAt(off + 1); px[2] = byteAt(off + 2);
                }
            } else if (comps == 1) {
                uint8_t g = (uint8_t)std::lround(sample(x, y, 0) * 255);
                px[0] = px[1] = px[2] = g;
            } else if (comps == 3) {
                px[0] = (uint8_t)std::lround(sample(x, y, 0) * 255);
                px[1] = (uint8_t)std::lround(sample(x, y, 1) * 255);
                px[2] = (uint8_t)std::lround(sample(x, y, 2) * 255);
            } else if (comps == 4) {
                Color c = cmykToRgb(sample(x, y, 0), sample(x, y, 1),
                                    sample(x, y, 2), sample(x, y, 3));
                px[0] = (uint8_t)std::lround(c.r * 255);
                px[1] = (uint8_t)std::lround(c.g * 255);
                px[2] = (uint8_t)std::lround(c.b * 255);
            } else {
                // Separation / DeviceN: approximate as gray from first tint.
                uint8_t g = (uint8_t)std::lround((1 - sample(x, y, 0)) * 255);
                px[0] = px[1] = px[2] = g;
            }
            if (smW > 0 && smH > 0) {
                int sx = std::min(smW - 1, x * smW / iw);
                int sy = std::min(smH - 1, y * smH / ih);
                size_t sRowBytes = ((size_t)smW * smBpc + 7) / 8;
                size_t bitPos = (size_t)sy * sRowBytes * 8 + (size_t)sx * smBpc;
                size_t bytePos = bitPos / 8;
                double t = 1;
                if (bytePos < smaskData.size()) {
                    if (smBpc == 8) t = smaskData[bytePos] / 255.0;
                    else if (smBpc == 16)
                        t = (((unsigned)smaskData[bytePos] << 8) |
                             (bytePos + 1 < smaskData.size() ? smaskData[bytePos + 1] : 0)) / 65535.0;
                    else {
                        int shift = 8 - smBpc - (int)(bitPos % 8);
                        t = ((smaskData[bytePos] >> shift) & ((1u << smBpc) - 1)) /
                            (double)((1u << smBpc) - 1);
                    }
                }
                alpha *= t;
            }
            px[3] = (uint8_t)std::lround(clampd(alpha, 0, 1) * 255);
        }
    }
    Mat flip; flip.d = -1; flip.f = 1;  // image space -> unit square
    Mat mat = matMul(gs.ctm, flip);
    cv.drawImage(rgba.data(), iw, ih, mat, gs.fillAlpha);
}

Paint PdfRenderer::shadingPaint(const PdfValue& shading, const Mat& ctm,
                                const Mat& extraMatrix) {
    Paint paint;
    int shType = (int)doc.numOf(shading.get("ShadingType"));
    const PdfValue* func = shading.get("Function");
    const PdfValue* cs = shading.get("ColorSpace");
    auto numArray = [&](const PdfValue* v) {
        std::vector<double> out;
        v = doc.resolve(v);
        if (v && v->type == PdfValue::Array)
            for (const PdfValue& e : v->arr) out.push_back(doc.numOf(&e));
        return out;
    };
    if (shType == 2 || shType == 3) {
        std::vector<double> coords = numArray(shading.get("Coords"));
        std::vector<double> domain = numArray(shading.get("Domain"));
        double d0 = domain.size() >= 2 ? domain[0] : 0;
        double d1 = domain.size() >= 2 ? domain[1] : 1;
        auto grad = std::make_shared<GradientDef>();
        grad->userSpace = true;
        grad->radial = shType == 3;
        if (!grad->radial && coords.size() >= 4) {
            grad->x1 = coords[0]; grad->y1 = coords[1];
            grad->x2 = coords[2]; grad->y2 = coords[3];
        } else if (grad->radial && coords.size() >= 6) {
            grad->fx = coords[0]; grad->fy = coords[1];
            grad->cx = coords[3]; grad->cy = coords[4];
            grad->r = coords[5];
            // Focal radius coords[2] approximated as 0 (GradientDef model).
        } else {
            warn("PDF shading missing Coords");
            return paint;
        }
        const PdfValue* extend = doc.resolve(shading.get("Extend"));
        if (extend && extend->type == PdfValue::Array && extend->arr.size() >= 2) {
            const PdfValue* e0 = doc.resolve(&extend->arr[0]);
            const PdfValue* e1 = doc.resolve(&extend->arr[1]);
            grad->extend0 = e0 && e0->type == PdfValue::Bool && e0->boolean;
            grad->extend1 = e1 && e1->type == PdfValue::Bool && e1->boolean;
        }
        const int kStops = 32;
        for (int i = 0; i <= kStops; ++i) {
            double t = (double)i / kStops;
            std::vector<double> comps;
            Color c{0, 0, 0, 1};
            if (pdfFunctionEval(doc, func, {d0 + t * (d1 - d0)}, comps))
                c = pdfShadingColor(doc, cs, comps);
            grad->stops.push_back({t, c});
        }
        PaintSpec spec;
        spec.kind = PaintSpec::Gradient;
        spec.grad = grad;
        // Gradient coords are in shading space; extraMatrix maps shading
        // space to user space, ctm maps user to device.
        paint = resolvePaint(spec, matMul(ctm, extraMatrix), 0, 0, 1, 1);
        return paint;
    }
    if (shType == 1) {
        std::vector<double> domain = numArray(shading.get("Domain"));
        double x0 = domain.size() >= 4 ? domain[0] : 0;
        double x1 = domain.size() >= 4 ? domain[1] : 1;
        double y0 = domain.size() >= 4 ? domain[2] : 0;
        double y1 = domain.size() >= 4 ? domain[3] : 1;
        Mat matrix;
        std::vector<double> mv = numArray(shading.get("Matrix"));
        if (mv.size() >= 6) {
            matrix.a = mv[0]; matrix.b = mv[1]; matrix.c = mv[2];
            matrix.d = mv[3]; matrix.e = mv[4]; matrix.f = mv[5];
        }
        double scale = ctm.scaleFactor();
        int tileW = (int)clampd(std::lround(std::fabs(x1 - x0) * scale), 2, 512);
        int tileH = (int)clampd(std::lround(std::fabs(y1 - y0) * scale), 2, 512);
        auto tile = std::make_shared<TileImage>();
        tile->w = tileW;
        tile->h = tileH;
        tile->rgba.assign((size_t)tileW * tileH * 4, 0);
        for (int y = 0; y < tileH; ++y) {
            double fy = y1 - (y + 0.5) / tileH * (y1 - y0);
            for (int x = 0; x < tileW; ++x) {
                double fx = x0 + (x + 0.5) / tileW * (x1 - x0);
                std::vector<double> comps;
                Color c{0, 0, 0, 0};
                if (pdfFunctionEval(doc, func, {fx, fy}, comps))
                    c = pdfShadingColor(doc, cs, comps);
                uint8_t* px = &tile->rgba[((size_t)y * tileW + x) * 4];
                px[0] = (uint8_t)std::lround(clampd(c.r, 0, 1) * 255);
                px[1] = (uint8_t)std::lround(clampd(c.g, 0, 1) * 255);
                px[2] = (uint8_t)std::lround(clampd(c.b, 0, 1) * 255);
                px[3] = 255;
            }
        }
        Mat invCtm, invMatrix;
        if (!matInv(ctm, invCtm) ||
            !matInv(matMul(extraMatrix, matrix), invMatrix))
            return paint;
        paint.kind = PaintSpec::Pattern;
        paint.tile = tile;
        paint.tileClamp = true;
        double sx = (x1 - x0) != 0 ? tileW / (x1 - x0) : 1;
        double sy = (y1 - y0) != 0 ? tileH / (y1 - y0) : 1;
        paint.devToTile = matMul(matScale(sx, -sy),
                                 matMul(matTranslate(-x0, -y1),
                                        matMul(invMatrix, invCtm)));
        return paint;
    }
    warn("PDF shading type " + std::to_string(shType) + " not supported here");
    return paint;
}

bool PdfRenderer::drawMeshShading(const PdfObject& shadingObj,
                                  const GState& gs) {
    const PdfValue& shading = shadingObj.value;
    int shType = (int)doc.numOf(shading.get("ShadingType"));
    if (shType != 4 && shType != 5) {
        warn("PDF mesh shading type " + std::to_string(shType) +
             " (Coons/tensor patch) not implemented");
        return false;
    }
    std::vector<uint8_t> data;
    std::string err;
    if (!decodePdfStream(doc, shading, shadingObj.stream, data, err)) {
        warn("PDF mesh shading stream: " + err);
        return false;
    }
    int bitsPerFlag = (int)doc.numOf(shading.get("BitsPerFlag"), 8);
    int bitsPerCoord = (int)doc.numOf(shading.get("BitsPerCoordinate"), 16);
    int bitsPerComp = (int)doc.numOf(shading.get("BitsPerComponent"), 8);
    std::vector<double> decode;
    const PdfValue* dec = doc.resolve(shading.get("Decode"));
    if (dec && dec->type == PdfValue::Array)
        for (const PdfValue& e : dec->arr) decode.push_back(doc.numOf(&e));
    if (decode.size() < 4) decode = {0, 1, 0, 1};
    const PdfValue* cs = shading.get("ColorSpace");
    const PdfValue* func = shading.get("Function");
    int comps = func ? 1 : (int)(decode.size() - 4) / 2;
    if (comps <= 0) comps = 3;
    size_t bitPos = 0;
    auto readBits = [&](int bits) -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < bits; ++i) {
            size_t bp = bitPos + i;
            v = (v << 1) | (bp / 8 < data.size()
                                ? (data[bp / 8] >> (7 - bp % 8)) & 1
                                : 0);
        }
        bitPos += bits;
        return v;
    };
    auto interp = [&](uint32_t v, int bits, double lo, double hi) {
        double maxV = (double)((1ull << bits) - 1);
        return lo + (maxV > 0 ? v / maxV : 0) * (hi - lo);
    };
    struct Vertex { Pt pos; Color color; };
    auto readVertex = [&](bool withFlag, int& flag) {
        flag = withFlag ? (int)readBits(bitsPerFlag) : 0;
        double x = interp(readBits(bitsPerCoord), bitsPerCoord, decode[0],
                          decode[1]);
        double y = interp(readBits(bitsPerCoord), bitsPerCoord, decode[2],
                          decode[3]);
        std::vector<double> compVals;
        for (int c = 0; c < comps; ++c) {
            double lo = 4 + 2 * c < (int)decode.size() ? decode[4 + 2 * c] : 0;
            double hi = 4 + 2 * c + 1 < (int)decode.size()
                            ? decode[4 + 2 * c + 1]
                            : 1;
            compVals.push_back(interp(readBits(bitsPerComp), bitsPerComp, lo, hi));
        }
        Color color;
        if (func) {
            std::vector<double> out;
            if (pdfFunctionEval(doc, func, compVals, out))
                color = pdfShadingColor(doc, cs, out);
            else
                color = Color{0, 0, 0, 1};
        } else {
            color = pdfShadingColor(doc, cs, compVals);
        }
        return Vertex{gs.ctm.apply({x, y}), color};
    };
    auto drawTriangle = [&](const Vertex& a, const Vertex& b, const Vertex& c) {
        double minX = std::min({a.pos.x, b.pos.x, c.pos.x});
        double maxX = std::max({a.pos.x, b.pos.x, c.pos.x});
        double minY = std::min({a.pos.y, b.pos.y, c.pos.y});
        double maxY = std::max({a.pos.y, b.pos.y, c.pos.y});
        int x0 = std::max(0, (int)std::floor(minX));
        int x1 = std::min(cv.sw() - 1, (int)std::ceil(maxX));
        int y0 = std::max(0, (int)std::floor(minY));
        int y1 = std::min(cv.sh() - 1, (int)std::ceil(maxY));
        double denom = (b.pos.y - c.pos.y) * (a.pos.x - c.pos.x) +
                       (c.pos.x - b.pos.x) * (a.pos.y - c.pos.y);
        if (std::fabs(denom) < 1e-12) return;
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                double px = x + 0.5, py = y + 0.5;
                double w0 = ((b.pos.y - c.pos.y) * (px - c.pos.x) +
                             (c.pos.x - b.pos.x) * (py - c.pos.y)) / denom;
                double w1 = ((c.pos.y - a.pos.y) * (px - c.pos.x) +
                             (a.pos.x - c.pos.x) * (py - c.pos.y)) / denom;
                double w2 = 1 - w0 - w1;
                if (w0 < -0.001 || w1 < -0.001 || w2 < -0.001) continue;
                Color col{a.color.r * w0 + b.color.r * w1 + c.color.r * w2,
                          a.color.g * w0 + b.color.g * w1 + c.color.g * w2,
                          a.color.b * w0 + b.color.b * w1 + c.color.b * w2, 1};
                cv.blendPx(x, y, col, gs.fillAlpha);
            }
        }
    };
    size_t totalBits = data.size() * 8;
    if (shType == 4) {
        std::vector<Vertex> prev;
        while (bitPos + bitsPerFlag + 2 * bitsPerCoord +
                   comps * bitsPerComp <=
               totalBits) {
            int flag;
            Vertex v = readVertex(true, flag);
            if (flag == 0 || prev.size() < 3) {
                // Start new triangle: read two more vertices (their flags
                // are present in the stream and should be 0).
                std::vector<Vertex> tri;
                tri.push_back(v);
                for (int k = 0; k < 2; ++k) {
                    if (bitPos + bitsPerFlag + 2 * bitsPerCoord +
                            comps * bitsPerComp >
                        totalBits)
                        break;
                    int f2;
                    tri.push_back(readVertex(true, f2));
                }
                if (tri.size() == 3) {
                    drawTriangle(tri[0], tri[1], tri[2]);
                    prev = tri;
                } else break;
            } else if (flag == 1) {
                std::vector<Vertex> tri = {prev[1], prev[2], v};
                drawTriangle(tri[0], tri[1], tri[2]);
                prev = tri;
            } else {
                std::vector<Vertex> tri = {prev[0], prev[2], v};
                drawTriangle(tri[0], tri[1], tri[2]);
                prev = tri;
            }
        }
        return true;
    }
    // Type 5 lattice.
    int perRow = (int)doc.numOf(shading.get("VerticesPerRow"));
    if (perRow < 2) return false;
    std::vector<Vertex> verts;
    while (bitPos + 2 * bitsPerCoord + comps * bitsPerComp <= totalBits) {
        int flag;
        verts.push_back(readVertex(false, flag));
    }
    int rows = (int)verts.size() / perRow;
    for (int r = 0; r + 1 < rows; ++r) {
        for (int c = 0; c + 1 < perRow; ++c) {
            const Vertex& a = verts[r * perRow + c];
            const Vertex& b = verts[r * perRow + c + 1];
            const Vertex& d = verts[(r + 1) * perRow + c];
            const Vertex& e = verts[(r + 1) * perRow + c + 1];
            drawTriangle(a, b, d);
            drawTriangle(b, e, d);
        }
    }
    return true;
}

void PdfRenderer::runContent(const std::vector<uint8_t>& content,
                             const PdfValue* resourcesV, GState gs, int depth) {
    const PdfValue* resources = doc.resolve(resourcesV);
    auto resDict = [&](const char* key) -> const PdfValue* {
        if (!resources) return nullptr;
        return doc.resolve(resources->get(key));
    };
    std::vector<GState> stack;
    std::vector<std::vector<uint8_t>> clipStack;
    PathBuilder pb;
    pb.ctm = gs.ctm;
    bool clipPending = false, clipEvenOdd = false;
    Mat textMat, textLineMat;
    std::string s(content.begin(), content.end());
    PdfParser parser(s.c_str(), s.size());
    std::vector<PdfValue> operands;
    auto num = [&](size_t idx, double dflt = 0) {
        if (idx >= operands.size()) return dflt;
        const PdfValue* v = doc.resolve(&operands[idx]);
        return v && v->type == PdfValue::Num ? v->num : dflt;
    };
    auto syncPathCtm = [&]() {
        // Keep current point stable across CTM changes.
        if (pb.hasCur) {
            Pt dev = pb.ctm.apply(pb.cur);
            Pt devStart = pb.ctm.apply(pb.start);
            Mat inv;
            if (matInv(gs.ctm, inv)) {
                pb.cur = inv.apply(dev);
                pb.start = inv.apply(devStart);
            }
        }
        pb.ctm = gs.ctm;
    };
    auto applyPendingClip = [&]() {
        if (clipPending) {
            cv.intersectClip(pb.path, clipEvenOdd);
            clipPending = false;
        }
    };
    // Pattern paint (tiling PatternType 1 / shading PatternType 2).
    std::function<Paint(bool)> makePatternPaint = [&](bool isFill) -> Paint {
        Paint paint;
        std::string name = isFill ? gs.fillPatternName : gs.strokePatternName;
        Color baseColor = isFill ? gs.fillPatternBase : gs.strokePatternBase;
        const PdfValue* patterns = resDict("Pattern");
        const PdfValue* patV = patterns ? patterns->get(name.c_str()) : nullptr;
        const PdfObject* patObj = doc.resolveObj(patV);
        const PdfValue* pat = doc.resolve(patV);
        if (!pat || pat->type != PdfValue::Dict) {
            warn("PDF pattern /" + name + " not found");
            paint.kind = PaintSpec::Solid;
            paint.color = baseColor;
            return paint;
        }
        int patternType = (int)doc.numOf(pat->get("PatternType"));
        Mat matrix;
        const PdfValue* mv = doc.resolve(pat->get("Matrix"));
        if (mv && mv->type == PdfValue::Array && mv->arr.size() >= 6) {
            matrix.a = doc.numOf(&mv->arr[0]); matrix.b = doc.numOf(&mv->arr[1]);
            matrix.c = doc.numOf(&mv->arr[2]); matrix.d = doc.numOf(&mv->arr[3]);
            matrix.e = doc.numOf(&mv->arr[4]); matrix.f = doc.numOf(&mv->arr[5]);
        }
        if (patternType == 2) {
            const PdfValue* shading = doc.resolve(pat->get("Shading"));
            if (shading && shading->type == PdfValue::Dict)
                return shadingPaint(*shading, gs.ctm, matrix);
            warn("PDF shading pattern without Shading dict");
            paint.kind = PaintSpec::Solid;
            paint.color = baseColor;
            return paint;
        }
        if (patternType != 1 || !patObj || !patObj->hasStream) {
            warn("PDF pattern type " + std::to_string(patternType) +
                 " not supported");
            paint.kind = PaintSpec::Solid;
            paint.color = baseColor;
            return paint;
        }
        int paintType = (int)doc.numOf(pat->get("PaintType"), 1);
        double bbox[4] = {0, 0, 1, 1};
        const PdfValue* bb = doc.resolve(pat->get("BBox"));
        if (bb && bb->type == PdfValue::Array && bb->arr.size() >= 4)
            for (int i = 0; i < 4; ++i) bbox[i] = doc.numOf(&bb->arr[i]);
        double stepX = std::fabs(doc.numOf(pat->get("XStep"), bbox[2] - bbox[0]));
        double stepY = std::fabs(doc.numOf(pat->get("YStep"), bbox[3] - bbox[1]));
        if (stepX <= 0) stepX = std::fabs(bbox[2] - bbox[0]);
        if (stepY <= 0) stepY = std::fabs(bbox[3] - bbox[1]);
        if (stepX <= 0 || stepY <= 0) {
            paint.kind = PaintSpec::Solid;
            paint.color = baseColor;
            return paint;
        }
        double devScale = gs.ctm.scaleFactor() * matrix.scaleFactor();
        int tilePxW = (int)clampd(std::lround(stepX * devScale), 1, 2048);
        int tilePxH = (int)clampd(std::lround(stepY * devScale), 1, 2048);
        std::string cacheKey = name + ":" + std::to_string(tilePxW) + "x" +
                               std::to_string(tilePxH);
        auto cached = patternCache.find(cacheKey);
        std::shared_ptr<TileImage> tile;
        if (cached != patternCache.end()) {
            tile = cached->second;
        } else {
            Canvas tileCanvas;
            tileCanvas.W = tilePxW;
            tileCanvas.H = tilePxH;
            tileCanvas.SS = 2;
            tileCanvas.px.assign((size_t)tilePxW * 2 * tilePxH * 2 * 4, 0);
            std::vector<uint8_t> decoded;
            std::string err;
            if (decodePdfStream(doc, patObj->value, patObj->stream, decoded,
                                err)) {
                PdfRenderer sub(doc, tileCanvas);
                sub.fontCache = fontCache;
                GState tileGs;
                // Pattern space (y-up) -> tile canvas (y-down), covering
                // [bbox.x0, bbox.x0+stepX] x [bbox.y0, bbox.y0+stepY].
                tileGs.ctm = matMul(
                    matScale(tileCanvas.SS * tilePxW / stepX,
                             -tileCanvas.SS * tilePxH / stepY),
                    matTranslate(-bbox[0], -(bbox[1] + stepY)));
                tileGs.fill = Color{0, 0, 0, 1};
                tileGs.stroke = Color{0, 0, 0, 1};
                const PdfValue* patRes = pat->get("Resources");
                sub.runContent(decoded, patRes ? patRes : resourcesV, tileGs,
                               depth + 1);
                if (!sub.warnings.empty()) warn(sub.warnings);
            } else {
                warn("PDF pattern stream: " + err);
            }
            StarRasterImage img;
            tileCanvas.finish(img);
            tile = std::make_shared<TileImage>();
            tile->w = img.width;
            tile->h = img.height;
            tile->rgba.assign(img.bgra.size(), 0);
            for (size_t i = 0; i + 3 < img.bgra.size(); i += 4) {
                tile->rgba[i] = img.bgra[i + 2];
                tile->rgba[i + 1] = img.bgra[i + 1];
                tile->rgba[i + 2] = img.bgra[i];
                tile->rgba[i + 3] = img.bgra[i + 3];
            }
            patternCache[cacheKey] = tile;
        }
        Mat invCtm, invMatrix;
        if (!matInv(gs.ctm, invCtm) || !matInv(matrix, invMatrix)) {
            paint.kind = PaintSpec::Solid;
            paint.color = baseColor;
            return paint;
        }
        paint.kind = PaintSpec::Pattern;
        paint.tile = tile;
        paint.useTint = paintType == 2;
        paint.color = baseColor;
        paint.devToTile = matMul(
            matScale(tile->w / stepX, -(double)tile->h / stepY),
            matMul(matTranslate(-bbox[0], -(bbox[1] + stepY)),
                   matMul(invMatrix, invCtm)));
        return paint;
    };
    auto fillWithPattern = [&](const Path& path, bool isFill,
                               bool evenOdd = false) {
        Paint p = makePatternPaint(isFill);
        cv.fillPath(path, p, evenOdd, isFill ? gs.fillAlpha : gs.strokeAlpha);
    };
    auto strokeWithPattern = [&](const Path& path, double widthDev) {
        Paint p = makePatternPaint(false);
        double scale = gs.ctm.scaleFactor();
        std::vector<double> dashDev;
        for (double v : gs.dash) dashDev.push_back(v * scale);
        strokePathOn(cv, path, p, widthDev, gs.cap, gs.join, gs.miterLimit,
                     dashDev, gs.dashPhase * scale, gs.strokeAlpha);
    };
    auto paintFill = [&](bool evenOdd) {
        if (!gs.fillPatternName.empty()) {
            fillWithPattern(pb.path, true, evenOdd);
            return;
        }
        PaintSpec spec; spec.kind = PaintSpec::Solid; spec.color = gs.fill;
        Paint p = resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
        cv.fillPath(pb.path, p, evenOdd, gs.fillAlpha);
    };
    auto paintStroke = [&]() {
        double scale = gs.ctm.scaleFactor();
        if (!gs.strokePatternName.empty()) {
            strokeWithPattern(pb.path, gs.lineWidth * scale);
            return;
        }
        PaintSpec spec; spec.kind = PaintSpec::Solid; spec.color = gs.stroke;
        Paint p = resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
        std::vector<double> dashDev;
        for (double v : gs.dash) dashDev.push_back(v * scale);
        strokePathOn(cv, pb.path, p, gs.lineWidth * scale, gs.cap, gs.join,
                     gs.miterLimit, dashDev, gs.dashPhase * scale, gs.strokeAlpha);
    };
    auto endPath = [&]() {
        applyPendingClip();
        pb = PathBuilder();
        pb.ctm = gs.ctm;
    };
    std::function<void(const std::string&, double)> showText =
        [&](const std::string& bytes, double extraAdjustEm) {
            if (gs.fontSize == 0) return;
            const PdfValue* fonts = resDict("Font");
            const PdfValue* fontDictV = fonts ? fonts->get(gs.fontName.c_str()) : nullptr;
            const PdfFont& font = fontFor(fontDictV);
            struct GlyphItem { uint32_t code; double advanceEm; };
            std::vector<GlyphItem> items;
            size_t i = 0;
            while (i < bytes.size()) {
                uint32_t code;
                if (font.cid) {
                    if (i + 1 >= bytes.size()) break;
                    code = ((uint32_t)(uint8_t)bytes[i] << 8) | (uint8_t)bytes[i + 1];
                    i += 2;
                } else {
                    code = (uint8_t)bytes[i++];
                }
                double advanceEm = font.widthOf(code) / 1000.0 +
                                   gs.charSpace / gs.fontSize;
                if (code == 32 && !font.cid)
                    advanceEm += gs.wordSpace / gs.fontSize;
                items.push_back({code, advanceEm});
            }
            double totalEm = extraAdjustEm;
            for (const auto& item : items) totalEm += item.advanceEm;
            if (gs.renderMode != 3 && !items.empty()) {
                Mat textSpace = matMul(
                    gs.ctm,
                    matMul(textMat,
                           matMul(matTranslate(0, gs.rise),
                                  matScale(gs.fontSize * gs.hScale / 100.0,
                                           gs.fontSize))));
                if (font.type3 && font.charProcs) {
                    // Type3: run each CharProc content stream in glyph space.
                    double penEm = 0;
                    for (const auto& item : items) {
                        auto nameIt = font.differences.find((int)item.code);
                        if (nameIt != font.differences.end()) {
                            const PdfObject* proc = doc.resolveObj(
                                font.charProcs->get(nameIt->second.c_str()));
                            if (proc && proc->hasStream && depth < 16) {
                                std::vector<uint8_t> decoded;
                                std::string err;
                                if (decodePdfStream(doc, proc->value,
                                                    proc->stream, decoded,
                                                    err)) {
                                    Mat fm;
                                    fm.a = font.fontMatrix[0];
                                    fm.b = font.fontMatrix[1];
                                    fm.c = font.fontMatrix[2];
                                    fm.d = font.fontMatrix[3];
                                    fm.e = font.fontMatrix[4];
                                    fm.f = font.fontMatrix[5];
                                    GState gs2 = gs;
                                    gs2.ctm = matMul(
                                        textSpace,
                                        matMul(matTranslate(penEm, 0), fm));
                                    // d0 glyphs set their own color; d1 use
                                    // current fill. runContent starts from
                                    // gs2 colors, which covers d1.
                                    runContent(decoded,
                                               font.type3Resources
                                                   ? font.type3Resources
                                                   : resourcesV,
                                               gs2, depth + 1);
                                }
                            }
                        }
                        penEm += item.advanceEm;
                    }
                } else if (font.realFont) {
                    std::vector<starfont::ShapedGlyph> glyphs;
                    std::vector<double> overrides;
                    for (const auto& item : items) {
                        starfont::ShapedGlyph g;
                        g.gid = font.gidOf(item.code);
                        g.codepoint = font.unicodeOf(item.code);
                        g.xAdvance = item.advanceEm *
                                     font.realFont->unitsPerEm();
                        glyphs.push_back(g);
                        overrides.push_back(item.advanceEm);
                    }
                    Path path, clipPath;
                    std::vector<ShapedDrawItem> drawItems;
                    buildShapedDrawItems(*font.realFont, glyphs, Mat(),
                                         textSpace, 0, overrides, drawItems,
                                         &path, &clipPath);
                    // ctm=identity, mat=textSpace: paths are device px.
                    // COLR layers / bitmap glyphs paint in their own
                    // colors; foreground outlines use the PDF fill.
                    int mode = gs.renderMode;
                    if (mode != 1 && mode != 7) {
                        PaintSpec spec;
                        spec.kind = PaintSpec::Solid;
                        spec.color = gs.fill;
                        Paint paint = resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
                        drawShapedItems(cv, drawItems, gs.fillAlpha,
                                        [&](const Path& fg) {
                                            if (gs.fillPatternName.empty())
                                                cv.fillPath(fg, paint, false,
                                                            gs.fillAlpha);
                                            else
                                                fillWithPattern(fg, true);
                                        });
                    }
                    if (mode == 1 || mode == 2 || mode == 5 || mode == 6) {
                        PaintSpec spec;
                        spec.kind = PaintSpec::Solid;
                        spec.color = gs.stroke;
                        Paint paint = resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
                        double w = std::max(gs.lineWidth *
                                                gs.ctm.scaleFactor(),
                                            0.5);
                        if (gs.strokePatternName.empty())
                            strokePathOn(cv, path, paint, w, gs.cap, gs.join,
                                         gs.miterLimit, std::vector<double>(),
                                         0, gs.strokeAlpha);
                        else
                            strokeWithPattern(path, w);
                    }
                    if (mode >= 4) cv.intersectClip(clipPath, false);
                } else {
                    // Stroke-font fallback.
                    double penEm = 0;
                    for (const auto& item : items) {
                        uint32_t uni = font.unicodeOf(item.code);
                        std::string ascii = unicodeToAscii(uni);
                        if (!ascii.empty() && ascii != " ") {
                            double widthUnits = textWidthUnits(ascii);
                            double scaleX = widthUnits > 0
                                                ? item.advanceEm / widthUnits
                                                : item.advanceEm / 5;
                            Mat mat = matMul(
                                gs.ctm,
                                matMul(textMat,
                                       matMul(matScale(gs.fontSize *
                                                           gs.hScale / 100.0,
                                                       gs.fontSize),
                                              matMul(matTranslate(
                                                         penEm,
                                                         gs.rise / gs.fontSize),
                                                     matScale(scaleX,
                                                              1.0 / 7.0)))));
                            double strokeW = 0.55 * mat.scaleFactor();
                            if (gs.renderMode == 1 || gs.renderMode == 2) {
                                PaintSpec spec;
                                spec.kind = PaintSpec::Solid;
                                spec.color = gs.stroke;
                                Paint paint =
                                    resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
                                double w = std::max(
                                    strokeW,
                                    gs.lineWidth * gs.ctm.scaleFactor());
                                drawText(cv, ascii, mat, paint, w,
                                         gs.strokeAlpha);
                            }
                            if (gs.renderMode != 1) {
                                PaintSpec spec;
                                spec.kind = PaintSpec::Solid;
                                spec.color = gs.fill;
                                Paint paint =
                                    resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
                                drawText(cv, ascii, mat, paint, strokeW,
                                         gs.fillAlpha);
                            }
                        }
                        penEm += item.advanceEm;
                    }
                }
            }
            textMat = matMul(textMat,
                             matTranslate(totalEm * gs.fontSize *
                                              gs.hScale / 100.0,
                                          0));
        };

    for (;;) {
        parser.skipWs();
        if (parser.pos >= parser.n) break;
        char c = s[parser.pos];
        // Operators are bare words; everything else is an operand.
        bool isOperandStart = c == '/' || c == '(' || c == '<' || c == '[' ||
                              std::isdigit((unsigned char)c) || c == '-' || c == '+' ||
                              c == '.';
        if (isOperandStart) {
            operands.push_back(parser.parseValue());
            continue;
        }
        std::string op = parser.readWord();
        if (op.empty()) { ++parser.pos; continue; }
        if (op == "BI") {
            // Inline image: key/value pairs, ID, data, EI.
            PdfValue dict;
            dict.type = PdfValue::Dict;
            static const std::map<std::string, std::string> keyMap = {
                {"W", "Width"}, {"H", "Height"}, {"BPC", "BitsPerComponent"},
                {"CS", "ColorSpace"}, {"F", "Filter"}, {"DP", "DecodeParms"},
                {"D", "Decode"}, {"IM", "ImageMask"}, {"I", "Interpolate"},
                {"L", "Length"}};
            static const std::map<std::string, std::string> valMap = {
                {"G", "DeviceGray"}, {"RGB", "DeviceRGB"}, {"CMYK", "DeviceCMYK"},
                {"I", "Indexed"}, {"AHx", "ASCIIHexDecode"}, {"A85", "ASCII85Decode"},
                {"LZW", "LZWDecode"}, {"Fl", "FlateDecode"}, {"RL", "RunLengthDecode"},
                {"DCT", "DCTDecode"}, {"CCF", "CCITTFaxDecode"}};
            for (;;) {
                parser.skipWs();
                size_t save = parser.pos;
                std::string w = parser.readWord();
                if (w == "ID") break;
                parser.pos = save;
                PdfValue key = parser.parseValue();
                if (key.type != PdfValue::Name) break;
                PdfValue val = parser.parseValue();
                std::string k = keyMap.count(key.str) ? keyMap.at(key.str) : key.str;
                if (val.type == PdfValue::Name && valMap.count(val.str))
                    val.str = valMap.at(val.str);
                if (val.type == PdfValue::Array)
                    for (PdfValue& e : val.arr)
                        if (e.type == PdfValue::Name && valMap.count(e.str))
                            e.str = valMap.at(e.str);
                dict.dict[k] = val;
            }
            // Single whitespace byte after ID, then data until ws+EI+delim.
            if (parser.pos < parser.n && std::isspace((unsigned char)s[parser.pos]))
                ++parser.pos;
            size_t dataStart = parser.pos;
            size_t dataEnd = s.size();
            long declaredLen = dict.get("Length") ? (long)dict.get("Length")->num : -1;
            if (declaredLen >= 0 && dataStart + (size_t)declaredLen <= s.size()) {
                dataEnd = dataStart + (size_t)declaredLen;
                parser.pos = dataEnd;
                parser.skipWs();
                parser.readWord();  // EI
            } else {
                for (size_t p = dataStart; p + 3 < s.size(); ++p) {
                    if (std::isspace((unsigned char)s[p]) && s[p + 1] == 'E' &&
                        s[p + 2] == 'I' &&
                        (p + 3 >= s.size() || std::isspace((unsigned char)s[p + 3]) ||
                         std::strchr("()<>[]{}/%", s[p + 3]))) {
                        dataEnd = p;
                        parser.pos = p + 3;
                        break;
                    }
                }
                if (dataEnd == s.size()) parser.pos = s.size();
            }
            std::vector<uint8_t> raw(s.begin() + dataStart, s.begin() + dataEnd);
            drawImageXObject(dict, raw, gs, resourcesV, depth);
            operands.clear();
            continue;
        }
        // --- graphics state
        if (op == "q") {
            stack.push_back(gs);
            clipStack.push_back(cv.clip);
        } else if (op == "Q") {
            if (!stack.empty()) {
                gs = stack.back(); stack.pop_back();
                cv.clip = clipStack.back(); clipStack.pop_back();
                syncPathCtm();
            }
        } else if (op == "cm" && operands.size() >= 6) {
            Mat m;
            m.a = num(0); m.b = num(1); m.c = num(2);
            m.d = num(3); m.e = num(4); m.f = num(5);
            gs.ctm = matMul(gs.ctm, m);
            syncPathCtm();
        } else if (op == "w") gs.lineWidth = num(0);
        else if (op == "J") gs.cap = (int)num(0);
        else if (op == "j") gs.join = (int)num(0);
        else if (op == "M") gs.miterLimit = std::max(1.0, num(0));
        else if (op == "d" && operands.size() >= 2) {
            gs.dash.clear();
            const PdfValue* arr = doc.resolve(&operands[0]);
            if (arr && arr->type == PdfValue::Array)
                for (const PdfValue& e : arr->arr) gs.dash.push_back(doc.numOf(&e));
            if (gs.dash.size() % 2 == 1) {
                std::vector<double> dup = gs.dash;
                gs.dash.insert(gs.dash.end(), dup.begin(), dup.end());
            }
            gs.dashPhase = num(1);
        } else if (op == "gs" && !operands.empty()) {
            const PdfValue* egs = resDict("ExtGState");
            const PdfValue* state = egs ? doc.resolve(egs->get(operands[0].str.c_str())) : nullptr;
            if (state && state->type == PdfValue::Dict) {
                if (state->get("ca")) gs.fillAlpha = clampd(doc.numOf(state->get("ca")), 0, 1);
                if (state->get("CA")) gs.strokeAlpha = clampd(doc.numOf(state->get("CA")), 0, 1);
                if (state->get("LW")) gs.lineWidth = doc.numOf(state->get("LW"));
                if (state->get("LC")) gs.cap = (int)doc.numOf(state->get("LC"));
                if (state->get("LJ")) gs.join = (int)doc.numOf(state->get("LJ"));
                if (state->get("ML")) gs.miterLimit = std::max(1.0, doc.numOf(state->get("ML")));
                const PdfValue* dashArr = doc.resolve(state->get("D"));
                if (dashArr && dashArr->type == PdfValue::Array && dashArr->arr.size() >= 2) {
                    gs.dash.clear();
                    const PdfValue* arr = doc.resolve(&dashArr->arr[0]);
                    if (arr && arr->type == PdfValue::Array)
                        for (const PdfValue& e : arr->arr) gs.dash.push_back(doc.numOf(&e));
                    gs.dashPhase = doc.numOf(&dashArr->arr[1]);
                }
                // Soft mask: render the transparency group form offscreen
                // and intersect its luminance/alpha into the clip mask.
                // (Restored by Q via the clip stack.)
                const PdfValue* smask = doc.resolve(state->get("SMask"));
                if (smask && smask->type == PdfValue::Dict && depth < 16) {
                    const PdfObject* group =
                        doc.resolveObj(smask->get("G"));
                    if (group && group->hasStream) {
                        Canvas maskCanvas;
                        maskCanvas.W = cv.W;
                        maskCanvas.H = cv.H;
                        maskCanvas.SS = cv.SS;
                        maskCanvas.px.assign(cv.px.size(), 0);
                        PdfRenderer sub(doc, maskCanvas);
                        sub.fontCache = fontCache;
                        // Backdrop color BC fills the group initially.
                        const PdfValue* bc = doc.resolve(smask->get("BC"));
                        if (bc && bc->type == PdfValue::Array &&
                            !bc->arr.empty()) {
                            std::vector<double> comps;
                            for (const PdfValue& e : bc->arr)
                                comps.push_back(doc.numOf(&e));
                            Color backdrop = pdfShadingColor(
                                doc, nullptr, comps);
                            for (size_t i = 0; i < maskCanvas.px.size();
                                 i += 4) {
                                maskCanvas.px[i] =
                                    (uint8_t)std::lround(backdrop.b * 255);
                                maskCanvas.px[i + 1] =
                                    (uint8_t)std::lround(backdrop.g * 255);
                                maskCanvas.px[i + 2] =
                                    (uint8_t)std::lround(backdrop.r * 255);
                                maskCanvas.px[i + 3] = 255;
                            }
                        }
                        sub.drawFormXObject(*group, resourcesV, gs,
                                            depth + 1);
                        if (!sub.warnings.empty()) warn(sub.warnings);
                        bool alphaType =
                            doc.nameOf(smask->get("S")) == "Alpha";
                        if (cv.clip.empty())
                            cv.clip.assign((size_t)cv.sw() * cv.sh(), 255);
                        for (size_t i = 0; i < cv.clip.size(); ++i) {
                            const uint8_t* mp = &maskCanvas.px[i * 4];
                            double maskValue =
                                alphaType
                                    ? mp[3] / 255.0
                                    : (0.2125 * mp[2] + 0.7154 * mp[1] +
                                       0.0721 * mp[0]) / 255.0;
                            cv.clip[i] = (uint8_t)std::lround(
                                cv.clip[i] * maskValue);
                        }
                    }
                }
            }
        }
        // --- color
        else if (op == "rg" && operands.size() >= 3) {
            gs.fill = Color{clampd(num(0), 0, 1), clampd(num(1), 0, 1), clampd(num(2), 0, 1), 1};
            gs.fillCS = "DeviceRGB";
            gs.fillPatternName.clear();
        } else if (op == "RG" && operands.size() >= 3) {
            gs.stroke = Color{clampd(num(0), 0, 1), clampd(num(1), 0, 1), clampd(num(2), 0, 1), 1};
            gs.strokeCS = "DeviceRGB";
            gs.strokePatternName.clear();
        } else if (op == "g") {
            double v = clampd(num(0), 0, 1);
            gs.fill = Color{v, v, v, 1}; gs.fillCS = "DeviceGray";
            gs.fillPatternName.clear();
        } else if (op == "G") {
            double v = clampd(num(0), 0, 1);
            gs.stroke = Color{v, v, v, 1}; gs.strokeCS = "DeviceGray";
            gs.strokePatternName.clear();
        } else if (op == "k" && operands.size() >= 4) {
            gs.fill = cmykToRgb(num(0), num(1), num(2), num(3));
            gs.fillCS = "DeviceCMYK";
            gs.fillPatternName.clear();
        } else if (op == "K" && operands.size() >= 4) {
            gs.stroke = cmykToRgb(num(0), num(1), num(2), num(3));
            gs.strokeCS = "DeviceCMYK";
            gs.strokePatternName.clear();
        } else if ((op == "cs" || op == "CS") && !operands.empty()) {
            std::string csName = operands[0].str;
            const PdfValue* css = resDict("ColorSpace");
            const PdfValue* csDef = css ? doc.resolve(css->get(csName.c_str())) : nullptr;
            if (csDef && csDef->type == PdfValue::Array && !csDef->arr.empty())
                csName = doc.nameOf(&csDef->arr[0]);
            else if (csDef && csDef->type == PdfValue::Name)
                csName = csDef->str;
            if (op == "cs") gs.fillCS = csName; else gs.strokeCS = csName;
            // Pattern color space: name operand comes with scn/SCN.
        } else if (op == "sc" || op == "SC" || op == "scn" || op == "SCN") {
            bool fill = op == "sc" || op == "scn";
            std::string csName = fill ? gs.fillCS : gs.strokeCS;
            Color c{0, 0, 0, 1};
            std::vector<double> comps;
            std::string patternName;
            for (size_t i = 0; i < operands.size(); ++i) {
                if (operands[i].type == PdfValue::Num)
                    comps.push_back(operands[i].num);
                else if (operands[i].type == PdfValue::Name)
                    patternName = operands[i].str;
            }
            if (csName == "DeviceRGB" || csName == "CalRGB" || comps.size() == 3) {
                if (comps.size() >= 3)
                    c = Color{clampd(comps[0], 0, 1), clampd(comps[1], 0, 1), clampd(comps[2], 0, 1), 1};
            } else if (csName == "DeviceCMYK" || comps.size() == 4) {
                if (comps.size() >= 4) c = cmykToRgb(comps[0], comps[1], comps[2], comps[3]);
            } else if (!comps.empty()) {
                double v = (csName == "Separation" || csName == "DeviceN")
                               ? 1 - clampd(comps[0], 0, 1)
                               : clampd(comps[0], 0, 1);
                c = Color{v, v, v, 1};
            }
            if (fill) {
                gs.fill = c;
                gs.fillPatternName = patternName;
                if (!patternName.empty()) gs.fillPatternBase = c;
            } else {
                gs.stroke = c;
                gs.strokePatternName = patternName;
                if (!patternName.empty()) gs.strokePatternBase = c;
            }
        }
        // --- path construction
        else if (op == "m" && operands.size() >= 2) { pb.ctm = gs.ctm; pb.moveTo({num(0), num(1)}); }
        else if (op == "l" && operands.size() >= 2) { pb.ctm = gs.ctm; pb.lineTo({num(0), num(1)}); }
        else if (op == "c" && operands.size() >= 6) {
            pb.ctm = gs.ctm;
            pb.cubicTo({num(0), num(1)}, {num(2), num(3)}, {num(4), num(5)});
        } else if (op == "v" && operands.size() >= 4) {
            pb.ctm = gs.ctm;
            pb.cubicTo(pb.cur, {num(0), num(1)}, {num(2), num(3)});
        } else if (op == "y" && operands.size() >= 4) {
            pb.ctm = gs.ctm;
            pb.cubicTo({num(0), num(1)}, {num(2), num(3)}, {num(2), num(3)});
        } else if (op == "h") pb.closePath();
        else if (op == "re" && operands.size() >= 4) {
            pb.ctm = gs.ctm;
            pb.rect({num(0), num(1)}, num(2), num(3));
        }
        // --- painting / clipping
        else if (op == "S") { paintStroke(); endPath(); }
        else if (op == "s") { pb.closePath(); paintStroke(); endPath(); }
        else if (op == "f" || op == "F") { paintFill(false); endPath(); }
        else if (op == "f*") { paintFill(true); endPath(); }
        else if (op == "B") { paintFill(false); paintStroke(); endPath(); }
        else if (op == "B*") { paintFill(true); paintStroke(); endPath(); }
        else if (op == "b") { pb.closePath(); paintFill(false); paintStroke(); endPath(); }
        else if (op == "b*") { pb.closePath(); paintFill(true); paintStroke(); endPath(); }
        else if (op == "n") endPath();
        else if (op == "W") { clipPending = true; clipEvenOdd = false; }
        else if (op == "W*") { clipPending = true; clipEvenOdd = true; }
        // --- XObjects / shading
        else if (op == "Do" && !operands.empty()) {
            const PdfValue* xobjs = resDict("XObject");
            const PdfValue* xoV = xobjs ? xobjs->get(operands[0].str.c_str()) : nullptr;
            const PdfObject* xo = doc.resolveObj(xoV);
            if (xo && xo->hasStream) {
                std::string subtype = doc.nameOf(xo->value.get("Subtype"));
                if (subtype == "Image")
                    drawImageXObject(xo->value, xo->stream, gs, resourcesV, depth);
                else if (subtype == "Form")
                    drawFormXObject(*xo, resourcesV, gs, depth);
            } else if (xoV) {
                warn("PDF XObject could not be resolved");
            }
        } else if (op == "sh" && !operands.empty()) {
            const PdfValue* shadings = resDict("Shading");
            const PdfValue* shV = shadings ? shadings->get(operands[0].str.c_str()) : nullptr;
            const PdfValue* sh = doc.resolve(shV);
            const PdfObject* shObj = doc.resolveObj(shV);
            if (sh && sh->type == PdfValue::Dict) {
                int shType = (int)doc.numOf(sh->get("ShadingType"));
                if ((shType == 4 || shType == 5 || shType == 6 ||
                     shType == 7) && shObj && shObj->hasStream) {
                    drawMeshShading(*shObj, gs);
                } else {
                    Paint paint = shadingPaint(*sh, gs.ctm, Mat());
                    if (paint.kind != PaintSpec::None) {
                        Path pageRect;
                        SubPath sp; sp.closed = true;
                        sp.pts = {{0, 0}, {(double)cv.sw(), 0},
                                  {(double)cv.sw(), (double)cv.sh()},
                                  {0, (double)cv.sh()}};
                        pageRect.subs.push_back(sp);
                        cv.fillPath(pageRect, paint, false, gs.fillAlpha);
                    }
                }
            }
        }
        // --- text
        else if (op == "BT") { textMat = Mat(); textLineMat = Mat(); }
        else if (op == "ET") {}
        else if (op == "Tf" && operands.size() >= 2) {
            gs.fontName = operands[0].str;
            gs.fontSize = num(1);
        } else if (op == "Tc") gs.charSpace = num(0);
        else if (op == "Tw") gs.wordSpace = num(0);
        else if (op == "Tz") gs.hScale = num(0, 100);
        else if (op == "TL") gs.leading = num(0);
        else if (op == "Ts") gs.rise = num(0);
        else if (op == "Tr") gs.renderMode = (int)num(0);
        else if (op == "Td" || op == "TD") {
            if (op == "TD") gs.leading = -num(1);
            textLineMat = matMul(matTranslate(num(0), num(1)), textLineMat);
            textMat = textLineMat;
        } else if (op == "Tm" && operands.size() >= 6) {
            Mat m;
            m.a = num(0); m.b = num(1); m.c = num(2);
            m.d = num(3); m.e = num(4); m.f = num(5);
            textMat = textLineMat = m;
        } else if (op == "T*") {
            textLineMat = matMul(matTranslate(0, -gs.leading), textLineMat);
            textMat = textLineMat;
        } else if (op == "Tj" && !operands.empty()) {
            showText(operands[0].str, 0);
        } else if (op == "TJ" && !operands.empty()) {
            const PdfValue* arr = doc.resolve(&operands[0]);
            if (arr && arr->type == PdfValue::Array) {
                for (const PdfValue& e : arr->arr) {
                    const PdfValue* r = doc.resolve(&e);
                    if (!r) continue;
                    if (r->type == PdfValue::Str) showText(r->str, 0);
                    else if (r->type == PdfValue::Num) {
                        double adjEm = -r->num / 1000.0;
                        textMat = matMul(textMat, matTranslate(
                            adjEm * gs.fontSize * gs.hScale / 100.0, 0));
                    }
                }
            }
        } else if (op == "'" && !operands.empty()) {
            textLineMat = matMul(matTranslate(0, -gs.leading), textLineMat);
            textMat = textLineMat;
            showText(operands[0].str, 0);
        } else if (op == "\"" && operands.size() >= 3) {
            gs.wordSpace = num(0);
            gs.charSpace = num(1);
            textLineMat = matMul(matTranslate(0, -gs.leading), textLineMat);
            textMat = textLineMat;
            showText(operands[2].str, 0);
        }
        // ri, i, BMC/BDC/EMC/BX/EX/MP/DP and unknown ops: ignore.
        operands.clear();
    }
}

bool renderPdfPageInternal(const PdfDoc& doc, const PdfPage& page,
                           int reqW, int reqH, StarRasterImage& out) {
    double x0 = page.cropBox[0], y0 = page.cropBox[1];
    double x1 = page.cropBox[2], y1 = page.cropBox[3];
    double bw = x1 - x0, bh = y1 - y0;
    bool rotated = page.rotate == 90 || page.rotate == 270;
    int outW, outH;
    resolveSize(reqW, reqH, rotated ? bh : bw, rotated ? bw : bh, outW, outH);
    Canvas cv;
    cv.init(outW, outH, true);  // white page
    Mat mat;
    if (page.rotate == 0) {
        double sx = outW / bw, sy = outH / bh;
        mat.a = sx; mat.d = -sy; mat.e = -x0 * sx; mat.f = y1 * sy;
    } else if (page.rotate == 90) {  // X = v, Y = u
        double sx = outW / bh, sy = outH / bw;
        mat.a = 0; mat.b = sy; mat.c = sx; mat.d = 0;
        mat.e = -y0 * sx; mat.f = -x0 * sy;
    } else if (page.rotate == 180) {  // X = bw-u, Y = v
        double sx = outW / bw, sy = outH / bh;
        mat.a = -sx; mat.d = sy; mat.e = x1 * sx; mat.f = -y0 * sy;
    } else {  // 270: X = bh-v, Y = bw-u
        double sx = outW / bh, sy = outH / bw;
        mat.a = 0; mat.b = -sy; mat.c = -sx; mat.d = 0;
        mat.e = y1 * sx; mat.f = x1 * sy;
    }
    mat = matMul(matScale(cv.SS, cv.SS), mat);
    // Content stream(s)
    std::vector<uint8_t> content;
    const PdfValue* contents = page.dict->get("Contents");
    std::vector<const PdfObject*> streams;
    if (const PdfObject* single = doc.resolveObj(contents)) streams.push_back(single);
    else {
        const PdfValue* arr = doc.resolve(contents);
        if (arr && arr->type == PdfValue::Array)
            for (const PdfValue& e : arr->arr)
                if (const PdfObject* o = doc.resolveObj(&e)) streams.push_back(o);
    }
    PdfRenderer renderer(doc, cv);
    for (const PdfObject* o : streams) {
        if (!o->hasStream) continue;
        std::vector<uint8_t> decoded;
        std::string err;
        if (decodePdfStream(doc, o->value, o->stream, decoded, err)) {
            content.insert(content.end(), decoded.begin(), decoded.end());
            content.push_back('\n');
        } else {
            renderer.warn("PDF content stream skipped: " + err);
        }
    }
    PdfRenderer::GState gs;
    gs.ctm = mat;
    renderer.runContent(content, page.resources, gs, 0);
    cv.finish(out);
    out.error = renderer.warnings;
    return true;
}

// ---------------------------------------------------------------- EPS
// Best-effort PostScript subset: path construction/painting, color, line
// style, transforms, gsave/grestore, user procedures via def, show text.
struct PsValue {
    enum Type { Num, Name, Str, Proc, Bool, Array, Mark } type = Num;
    double num = 0;
    std::string str;
    std::vector<PsValue> items;  // Proc tokens / Array elements
    bool boolean = false;
};
struct PsToken {
    enum Type { Num, Name, Str, Word, LBrace, RBrace, LBracket, RBracket } type;
    double num = 0;
    std::string str;
};
std::vector<PsToken> psTokenize(const std::string& s) {
    std::vector<PsToken> toks;
    size_t i = 0, n = s.size();
    while (i < n) {
        char c = s[i];
        if (std::isspace((unsigned char)c)) { ++i; continue; }
        if (c == '%') {
            while (i < n && s[i] != '\n' && s[i] != '\r') ++i;
            continue;
        }
        if (c == '{') { toks.push_back({PsToken::LBrace, 0, "{"}); ++i; continue; }
        if (c == '}') { toks.push_back({PsToken::RBrace, 0, "}"}); ++i; continue; }
        if (c == '[') { toks.push_back({PsToken::LBracket, 0, "["}); ++i; continue; }
        if (c == ']') { toks.push_back({PsToken::RBracket, 0, "]"}); ++i; continue; }
        if (c == '(') {
            ++i;
            std::string str;
            int depth = 1;
            while (i < n && depth > 0) {
                char ch = s[i++];
                if (ch == '\\' && i < n) {
                    char e = s[i++];
                    switch (e) {
                        case 'n': str += '\n'; break;
                        case 'r': str += '\r'; break;
                        case 't': str += '\t'; break;
                        case '(': case ')': case '\\': str += e; break;
                        case '\n': break;
                        case '\r': if (i < n && s[i] == '\n') ++i; break;
                        default:
                            if (e >= '0' && e <= '7') {
                                int v = e - '0';
                                for (int k = 0; k < 2 && i < n && s[i] >= '0' && s[i] <= '7'; ++k)
                                    v = v * 8 + (s[i++] - '0');
                                str += (char)(v & 0xFF);
                            } else str += e;
                            break;
                    }
                } else if (ch == '(') { ++depth; str += ch; }
                else if (ch == ')') { if (--depth > 0) str += ch; }
                else str += ch;
            }
            toks.push_back({PsToken::Str, 0, str});
            continue;
        }
        if (c == '<') {
            if (i + 1 < n && s[i + 1] == '<') {  // dict: treat as mark word
                toks.push_back({PsToken::Word, 0, "<<"});
                i += 2;
                continue;
            }
            ++i;
            std::string hex;
            while (i < n && s[i] != '>') {
                if (std::isxdigit((unsigned char)s[i])) hex += s[i];
                ++i;
            }
            if (i < n) ++i;
            if (hex.size() % 2) hex += '0';
            std::string str;
            for (size_t k = 0; k + 1 < hex.size(); k += 2)
                str += (char)std::strtoul(hex.substr(k, 2).c_str(), nullptr, 16);
            toks.push_back({PsToken::Str, 0, str});
            continue;
        }
        if (c == '>' && i + 1 < n && s[i + 1] == '>') {
            toks.push_back({PsToken::Word, 0, ">>"});
            i += 2;
            continue;
        }
        if (c == '/') {
            ++i;
            size_t start = i;
            while (i < n && !std::isspace((unsigned char)s[i]) &&
                   !std::strchr("()<>[]{}/%", s[i])) ++i;
            toks.push_back({PsToken::Name, 0, s.substr(start, i - start)});
            continue;
        }
        size_t start = i;
        while (i < n && !std::isspace((unsigned char)s[i]) &&
               !std::strchr("()<>[]{}/%", s[i])) ++i;
        std::string word = s.substr(start, i - start);
        double num;
        size_t used = parseNum(word.c_str(), word.size(), num);
        if (used == word.size() && used > 0)
            toks.push_back({PsToken::Num, num, word});
        else
            toks.push_back({PsToken::Word, 0, word});
    }
    return toks;
}

struct EpsRenderer {
    Canvas& cv;
    std::map<std::string, PsValue> dict;
    std::vector<PsValue> stack;
    struct GState {
        Mat ctm;
        Color color{0, 0, 0, 1};
        double lineWidth = 1;
        int cap = CapButt, join = JoinMiter;
        double miterLimit = 10;
        std::vector<double> dash;
        double dashPhase = 0;
        double fontSize = 12;
        std::string fontName;  // findfont/selectfont key, e.g. Helvetica-Bold
        std::vector<uint8_t> clip;
    };
    GState gs;
    std::vector<GState> gsStack;
    PathBuilder pb;
    Pt current{0, 0};
    bool hasCurrent = false;
    std::string warnings;
    int depth = 0;
    explicit EpsRenderer(Canvas& c) : cv(c) { pb.ctm = Mat(); }
    void warn(const std::string& w) {
        if (warnings.find(w) == std::string::npos) {
            if (!warnings.empty()) warnings += "; ";
            warnings += w;
        }
    }
    bool popNum(double& v) {
        if (stack.empty() || stack.back().type != PsValue::Num) return false;
        v = stack.back().num;
        stack.pop_back();
        return true;
    }
    bool pop2(double& a, double& b) { return popNum(b) && popNum(a); }
    Paint solidPaint() {
        PaintSpec spec; spec.kind = PaintSpec::Solid; spec.color = gs.color;
        return resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
    }
    // Real font for the current findfont/selectfont name (system
    // substitute, incl. COLR/bitmap color fonts); nullptr -> stroke font.
    std::shared_ptr<starfont::Font> realFont() {
        std::string name = gs.fontName;
        bool bold = name.find("Bold") != std::string::npos ||
                    name.find("Black") != std::string::npos;
        bool italic = name.find("Italic") != std::string::npos ||
                      name.find("Oblique") != std::string::npos;
        return starfont::findSystemFont(name.empty() ? "sans-serif" : name,
                                        bold, italic);
    }
    // PS string bytes -> UTF-8: valid UTF-8 (modern EPS, emoji) passes
    // through; anything else is WinAnsi, as before.
    static std::string psTextToUtf8(const std::string& text) {
        bool multibyte = false, valid = true;
        for (size_t i = 0; i < text.size() && valid;) {
            unsigned char c = (unsigned char)text[i];
            if (c < 0x80) { ++i; continue; }
            int extra = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2
                        : (c & 0xF8) == 0xF0 ? 3 : -1;
            if (extra < 0 || i + extra >= text.size()) { valid = false; break; }
            for (int k = 1; k <= extra; ++k)
                if (((unsigned char)text[i + k] & 0xC0) != 0x80) valid = false;
            multibyte = true;
            i += extra + 1;
        }
        if (valid && multibyte) return text;
        std::string utf8;
        for (unsigned char ch : text) {
            uint32_t uni = winAnsiToUnicode(ch);
            if (uni < 0x80) utf8 += (char)uni;
            else if (uni < 0x800) {
                utf8 += (char)(0xC0 | (uni >> 6));
                utf8 += (char)(0x80 | (uni & 0x3F));
            } else {
                utf8 += (char)(0xE0 | (uni >> 12));
                utf8 += (char)(0x80 | ((uni >> 6) & 0x3F));
                utf8 += (char)(0x80 | (uni & 0x3F));
            }
        }
        return utf8;
    }
    void doFill(bool evenOdd) {
        cv.fillPath(pb.path, solidPaint(), evenOdd, 1);
        pb = PathBuilder(); pb.ctm = gs.ctm; hasCurrent = false;
    }
    void doStroke() {
        double scale = gs.ctm.scaleFactor();
        std::vector<double> dashDev;
        for (double v : gs.dash) dashDev.push_back(v * scale);
        strokePathOn(cv, pb.path, solidPaint(), gs.lineWidth * scale, gs.cap,
                     gs.join, gs.miterLimit, dashDev, gs.dashPhase * scale, 1);
        pb = PathBuilder(); pb.ctm = gs.ctm; hasCurrent = false;
    }
    void execTokens(const std::vector<PsToken>& toks, size_t& i, bool inProc);
    void execValue(const PsValue& v) {
        if (v.type == PsValue::Proc) {
            if (++depth > 64) { --depth; return; }
            // Re-tokenize not needed: proc stores PsValues; execute words.
            for (const PsValue& item : v.items) execValue(item);
            --depth;
        } else if (v.type == PsValue::Name && v.str.size() > 1 && v.str[0] == '\x01') {
            execWord(v.str.substr(1));  // executable name stored with marker
        } else {
            stack.push_back(v);
        }
    }
    void execWord(const std::string& w);
};

void EpsRenderer::execTokens(const std::vector<PsToken>& toks, size_t& i, bool inProc) {
    (void)inProc;
    while (i < toks.size()) {
        const PsToken& t = toks[i++];
        switch (t.type) {
            case PsToken::Num: {
                PsValue v; v.type = PsValue::Num; v.num = t.num;
                stack.push_back(v);
                break;
            }
            case PsToken::Name: {
                PsValue v; v.type = PsValue::Name; v.str = t.str;
                stack.push_back(v);
                break;
            }
            case PsToken::Str: {
                PsValue v; v.type = PsValue::Str; v.str = t.str;
                stack.push_back(v);
                break;
            }
            case PsToken::LBrace: {
                // Collect proc body as values (words marked executable).
                PsValue proc; proc.type = PsValue::Proc;
                int nest = 1;
                while (i < toks.size() && nest > 0) {
                    const PsToken& bt = toks[i++];
                    if (bt.type == PsToken::LBrace) {
                        ++nest;
                        // nested proc: collect recursively via sub-parse
                        PsValue inner; inner.type = PsValue::Proc;
                        int nest2 = 1;
                        while (i < toks.size() && nest2 > 0) {
                            const PsToken& it2 = toks[i++];
                            if (it2.type == PsToken::LBrace) ++nest2;
                            else if (it2.type == PsToken::RBrace) { if (--nest2 == 0) break; }
                            PsValue iv;
                            if (it2.type == PsToken::Num) { iv.type = PsValue::Num; iv.num = it2.num; }
                            else if (it2.type == PsToken::Name) { iv.type = PsValue::Name; iv.str = it2.str; }
                            else if (it2.type == PsToken::Str) { iv.type = PsValue::Str; iv.str = it2.str; }
                            else { iv.type = PsValue::Name; iv.str = std::string("\x01") + it2.str; }
                            inner.items.push_back(iv);
                        }
                        --nest;
                        proc.items.push_back(inner);
                    } else if (bt.type == PsToken::RBrace) {
                        --nest;
                    } else {
                        PsValue v;
                        if (bt.type == PsToken::Num) { v.type = PsValue::Num; v.num = bt.num; }
                        else if (bt.type == PsToken::Name) { v.type = PsValue::Name; v.str = bt.str; }
                        else if (bt.type == PsToken::Str) { v.type = PsValue::Str; v.str = bt.str; }
                        else { v.type = PsValue::Name; v.str = std::string("\x01") + bt.str; }
                        proc.items.push_back(v);
                    }
                }
                stack.push_back(proc);
                break;
            }
            case PsToken::RBrace:
                break;
            case PsToken::LBracket: {
                PsValue v; v.type = PsValue::Mark;
                stack.push_back(v);
                break;
            }
            case PsToken::RBracket: {
                PsValue arr; arr.type = PsValue::Array;
                std::vector<PsValue> items;
                while (!stack.empty() && stack.back().type != PsValue::Mark) {
                    items.push_back(stack.back());
                    stack.pop_back();
                }
                if (!stack.empty()) stack.pop_back();
                std::reverse(items.begin(), items.end());
                arr.items = items;
                stack.push_back(arr);
                break;
            }
            case PsToken::Word:
                execWord(t.str);
                break;
        }
    }
}

void EpsRenderer::execWord(const std::string& w) {
    double a, b, c, d, e, f;
    if (w == "moveto") {
        if (pop2(a, b)) { pb.ctm = gs.ctm; pb.moveTo({a, b}); current = {a, b}; hasCurrent = true; }
    } else if (w == "rmoveto") {
        if (pop2(a, b) && hasCurrent) {
            current = {current.x + a, current.y + b};
            pb.ctm = gs.ctm; pb.moveTo(current);
        }
    } else if (w == "lineto") {
        if (pop2(a, b)) { pb.ctm = gs.ctm; pb.lineTo({a, b}); current = {a, b}; hasCurrent = true; }
    } else if (w == "rlineto") {
        if (pop2(a, b) && hasCurrent) {
            current = {current.x + a, current.y + b};
            pb.ctm = gs.ctm; pb.lineTo(current);
        }
    } else if (w == "curveto") {
        if (popNum(f) && popNum(e) && popNum(d) && popNum(c) && popNum(b) && popNum(a)) {
            pb.ctm = gs.ctm;
            pb.cubicTo({a, b}, {c, d}, {e, f});
            current = {e, f}; hasCurrent = true;
        }
    } else if (w == "rcurveto") {
        if (popNum(f) && popNum(e) && popNum(d) && popNum(c) && popNum(b) && popNum(a) &&
            hasCurrent) {
            pb.ctm = gs.ctm;
            pb.cubicTo({current.x + a, current.y + b}, {current.x + c, current.y + d},
                       {current.x + e, current.y + f});
            current = {current.x + e, current.y + f};
        }
    } else if (w == "closepath") {
        pb.closePath();
        current = pb.start;
    } else if (w == "newpath") {
        pb = PathBuilder(); pb.ctm = gs.ctm; hasCurrent = false;
    } else if (w == "fill") doFill(false);
    else if (w == "eofill") doFill(true);
    else if (w == "stroke") doStroke();
    else if (w == "clip" || w == "eoclip") {
        cv.intersectClip(pb.path, w == "eoclip");
    } else if (w == "rectfill" || w == "rectstroke" || w == "rectclip") {
        if (popNum(d) && popNum(c) && popNum(b) && popNum(a)) {
            PathBuilder rpb; rpb.ctm = gs.ctm;
            rpb.rect({a, b}, c, d);
            if (w == "rectfill") cv.fillPath(rpb.path, solidPaint(), false, 1);
            else if (w == "rectclip") cv.intersectClip(rpb.path, false);
            else {
                double scale = gs.ctm.scaleFactor();
                strokePathOn(cv, rpb.path, solidPaint(), gs.lineWidth * scale,
                             gs.cap, gs.join, gs.miterLimit, std::vector<double>(), 0, 1);
            }
        }
    } else if (w == "setrgbcolor") {
        if (popNum(c) && popNum(b) && popNum(a))
            gs.color = Color{clampd(a, 0, 1), clampd(b, 0, 1), clampd(c, 0, 1), 1};
    } else if (w == "setgray") {
        if (popNum(a)) gs.color = Color{clampd(a, 0, 1), clampd(a, 0, 1), clampd(a, 0, 1), 1};
    } else if (w == "setcmykcolor") {
        if (popNum(d) && popNum(c) && popNum(b) && popNum(a)) gs.color = cmykToRgb(a, b, c, d);
    } else if (w == "sethsbcolor") {
        if (popNum(c) && popNum(b) && popNum(a)) {
            Color col;
            std::string hsl = "hsl(" + std::to_string(a * 360) + "," +
                              std::to_string(b * 100) + "%," +
                              std::to_string((1 - b / 2) * c * 100) + "%)";
            if (parseCssColor(hsl, col)) gs.color = col;
        }
    } else if (w == "setlinewidth") { if (popNum(a)) gs.lineWidth = a; }
    else if (w == "setlinecap") { if (popNum(a)) gs.cap = (int)a; }
    else if (w == "setlinejoin") { if (popNum(a)) gs.join = (int)a; }
    else if (w == "setmiterlimit") { if (popNum(a)) gs.miterLimit = std::max(1.0, a); }
    else if (w == "setdash") {
        double phase;
        if (popNum(phase) && !stack.empty() && stack.back().type == PsValue::Array) {
            gs.dash.clear();
            for (const PsValue& item : stack.back().items)
                if (item.type == PsValue::Num) gs.dash.push_back(item.num);
            stack.pop_back();
            if (gs.dash.size() % 2 == 1) {
                std::vector<double> dup = gs.dash;
                gs.dash.insert(gs.dash.end(), dup.begin(), dup.end());
            }
            gs.dashPhase = phase;
        }
    } else if (w == "translate") {
        if (pop2(a, b)) gs.ctm = matMul(gs.ctm, matTranslate(a, b));
    } else if (w == "scale") {
        if (pop2(a, b)) gs.ctm = matMul(gs.ctm, matScale(a, b));
    } else if (w == "rotate") {
        if (popNum(a)) gs.ctm = matMul(gs.ctm, matRotateDeg(a));
    } else if (w == "concat") {
        if (!stack.empty() && stack.back().type == PsValue::Array &&
            stack.back().items.size() >= 6) {
            Mat m;
            const auto& it = stack.back().items;
            m.a = it[0].num; m.b = it[1].num; m.c = it[2].num;
            m.d = it[3].num; m.e = it[4].num; m.f = it[5].num;
            stack.pop_back();
            gs.ctm = matMul(gs.ctm, m);
        }
    } else if (w == "gsave") {
        gs.clip = cv.clip;
        gsStack.push_back(gs);
    } else if (w == "grestore") {
        if (!gsStack.empty()) {
            gs = gsStack.back();
            gsStack.pop_back();
            cv.clip = gs.clip;
        }
    } else if (w == "def") {
        if (stack.size() >= 2) {
            PsValue val = stack.back(); stack.pop_back();
            PsValue key = stack.back(); stack.pop_back();
            if (key.type == PsValue::Name) dict[key.str] = val;
        }
    } else if (w == "findfont") {
        if (!stack.empty()) {
            if (stack.back().type == PsValue::Name ||
                stack.back().type == PsValue::Str)
                gs.fontName = stack.back().str;
            stack.pop_back();
        }
        PsValue v; v.type = PsValue::Name; v.str = "font";
        stack.push_back(v);
    } else if (w == "scalefont") {
        if (popNum(a)) gs.fontSize = a;
        // font dict remains on stack for setfont
    } else if (w == "makefont") {
        if (!stack.empty() && stack.back().type == PsValue::Array &&
            stack.back().items.size() >= 6) {
            gs.fontSize = std::fabs(stack.back().items[3].num);
            stack.pop_back();
        }
    } else if (w == "setfont") {
        if (!stack.empty()) stack.pop_back();
    } else if (w == "selectfont") {
        if (popNum(a)) gs.fontSize = a;
        if (!stack.empty()) {
            if (stack.back().type == PsValue::Name ||
                stack.back().type == PsValue::Str)
                gs.fontName = stack.back().str;
            stack.pop_back();
        }
    } else if (w == "show" || w == "ashow" || w == "widthshow" || w == "awidthshow") {
        // Operands: [cx cy char] [ax ay] string show-family.
        std::string text;
        if (!stack.empty() && stack.back().type == PsValue::Str) {
            text = stack.back().str;
            stack.pop_back();
        }
        double ax = 0, ay = 0, cx = 0, cy = 0, widthChar = -1;
        if (w == "ashow" || w == "awidthshow") pop2(ax, ay);
        if (w == "widthshow" || w == "awidthshow") {
            popNum(widthChar);
            pop2(cx, cy);
        }
        if (!text.empty() && hasCurrent && gs.fontSize > 0) {
            std::string utf8 = psTextToUtf8(text);
            std::shared_ptr<starfont::Font> font = realFont();
            if (font) {
                auto glyphs = starfont::shapeUtf8(*font, utf8);
                double upem = font->unitsPerEm() > 0 ? font->unitsPerEm()
                                                     : 1000;
                // Per-glyph advance overrides carry the ashow/widthshow
                // x adjustments; y adjustments accumulate into yOffset.
                std::vector<double> overrides;
                double yShift = 0;
                for (auto& g : glyphs) {
                    double extra = ax;
                    if ((int)g.codepoint == (int)widthChar) extra += cx;
                    overrides.push_back(g.xAdvance / upem +
                                        extra / gs.fontSize);
                    g.yOffset += yShift / gs.fontSize * upem;
                    yShift += ay + ((int)g.codepoint == (int)widthChar
                                        ? cy
                                        : 0);
                }
                // PS user space is y-up (gs.ctm flips to device), so em
                // space scales positively, unlike SVG.
                Mat emMat = matMul(matTranslate(current.x, current.y),
                                   matScale(gs.fontSize, gs.fontSize));
                std::vector<ShapedDrawItem> items;
                double advEm = buildShapedDrawItems(
                    *font, glyphs, gs.ctm, emMat, 0, overrides, items);
                Paint paint = solidPaint();
                drawShapedItems(cv, items, 1.0, [&](const Path& fg) {
                    cv.fillPath(fg, paint, false, 1.0);
                });
                current.x += advEm * gs.fontSize;
                current.y += yShift;
            } else {
                double unit = gs.fontSize / 7.0;
                Mat mat = matMul(gs.ctm,
                                 matMul(matTranslate(current.x, current.y),
                                        matScale(unit, unit)));
                double advUnits = drawText(
                    cv, utf8, mat, solidPaint(),
                    0.55 * unit * gs.ctm.scaleFactor(), 1);
                current.x += advUnits * unit + ax * (double)text.size();
                current.y += ay * (double)text.size();
                warn("EPS text rendered with built-in stroke font (best-effort)");
            }
        }
    } else if (w == "stringwidth") {
        std::string text;
        if (!stack.empty() && stack.back().type == PsValue::Str) {
            text = stack.back().str;
            stack.pop_back();
        }
        PsValue wx; wx.type = PsValue::Num;
        std::shared_ptr<starfont::Font> font = realFont();
        if (font && gs.fontSize > 0) {
            auto glyphs = starfont::shapeUtf8(*font, psTextToUtf8(text));
            double upem = font->unitsPerEm() > 0 ? font->unitsPerEm() : 1000;
            wx.num = starfont::shapedWidth(glyphs) / upem * gs.fontSize;
        } else {
            wx.num = textWidthUnits(text) * (gs.fontSize / 7.0);
        }
        PsValue wy; wy.type = PsValue::Num; wy.num = 0;
        stack.push_back(wx);
        stack.push_back(wy);
    } else if (w == "pop") {
        if (!stack.empty()) stack.pop_back();
    } else if (w == "dup") {
        if (!stack.empty()) stack.push_back(stack.back());
    } else if (w == "exch") {
        if (stack.size() >= 2) std::swap(stack[stack.size() - 1], stack[stack.size() - 2]);
    } else if (w == "add" || w == "sub" || w == "mul" || w == "div" || w == "idiv" ||
               w == "mod" || w == "min" || w == "max") {
        if (popNum(b) && popNum(a)) {
            double r = w == "add" ? a + b : w == "sub" ? a - b : w == "mul" ? a * b
                       : w == "div" ? (b != 0 ? a / b : 0)
                       : w == "idiv" ? (b != 0 ? (double)((long)a / (long)b) : 0)
                       : w == "mod" ? (b != 0 ? std::fmod(a, b) : 0)
                       : w == "min" ? std::min(a, b) : std::max(a, b);
            PsValue v; v.type = PsValue::Num; v.num = r;
            stack.push_back(v);
        }
    } else if (w == "neg" || w == "abs" || w == "sqrt" || w == "sin" || w == "cos" ||
               w == "ceiling" || w == "floor" || w == "round" || w == "truncate") {
        if (popNum(a)) {
            double r = w == "neg" ? -a : w == "abs" ? std::fabs(a)
                       : w == "sqrt" ? std::sqrt(std::max(0.0, a))
                       : w == "sin" ? std::sin(a * kPi / 180)
                       : w == "cos" ? std::cos(a * kPi / 180)
                       : w == "ceiling" ? std::ceil(a)
                       : w == "floor" ? std::floor(a)
                       : w == "round" ? std::round(a) : std::trunc(a);
            PsValue v; v.type = PsValue::Num; v.num = r;
            stack.push_back(v);
        }
    } else if (w == "repeat") {
        if (!stack.empty() && stack.back().type == PsValue::Proc) {
            PsValue proc = stack.back(); stack.pop_back();
            double count;
            if (popNum(count))
                for (long i = 0; i < (long)count && i < 100000; ++i) execValue(proc);
        }
    } else if (w == "for") {
        if (!stack.empty() && stack.back().type == PsValue::Proc) {
            PsValue proc = stack.back(); stack.pop_back();
            double limit, inc, init;
            if (popNum(limit) && popNum(inc) && popNum(init) && inc != 0) {
                long guard = 0;
                for (double v = init; inc > 0 ? v <= limit : v >= limit; v += inc) {
                    if (++guard > 100000) break;
                    PsValue pv; pv.type = PsValue::Num; pv.num = v;
                    stack.push_back(pv);
                    execValue(proc);
                }
            }
        }
    } else if (w == "if") {
        if (!stack.empty() && stack.back().type == PsValue::Proc) {
            PsValue proc = stack.back(); stack.pop_back();
            if (!stack.empty()) {
                bool cond = stack.back().type == PsValue::Bool && stack.back().boolean;
                stack.pop_back();
                if (cond) execValue(proc);
            }
        }
    } else if (w == "ifelse") {
        if (stack.size() >= 3 && stack.back().type == PsValue::Proc) {
            PsValue elseProc = stack.back(); stack.pop_back();
            PsValue ifProc = stack.back(); stack.pop_back();
            bool cond = !stack.empty() && stack.back().type == PsValue::Bool &&
                        stack.back().boolean;
            if (!stack.empty()) stack.pop_back();
            execValue(cond ? ifProc : elseProc);
        }
    } else if (w == "true" || w == "false") {
        PsValue v; v.type = PsValue::Bool; v.boolean = w == "true";
        stack.push_back(v);
    } else if (w == "eq" || w == "ne" || w == "gt" || w == "ge" || w == "lt" || w == "le") {
        if (popNum(b) && popNum(a)) {
            bool r = w == "eq" ? a == b : w == "ne" ? a != b : w == "gt" ? a > b
                     : w == "ge" ? a >= b : w == "lt" ? a < b : a <= b;
            PsValue v; v.type = PsValue::Bool; v.boolean = r;
            stack.push_back(v);
        }
    } else if (w == "showpage" || w == "copypage" || w == "erasepage" ||
               w == "initgraphics" || w == "setflat" || w == "setcolor" ||
               w == "currentpoint" || w == "bind" || w == "readonly" ||
               w == "begin" || w == "end" || w == "dict" || w == "store" ||
               w == "load" || w == "known" || w == "where" || w == "save" ||
               w == "restore" || w == "setcolorspace" || w == "setpattern" ||
               w == "arc" || w == "arcn" || w == "arct" || w == "image" ||
               w == "imagemask" || w == "colorimage" || w == "<<" || w == ">>" ||
               w == "setpagedevice" || w == "clip" || w == "charpath" ||
               w == "flattenpath" || w == "reversepath" || w == "pathbbox" ||
               w == "strokepath" || w == "initclip" || w == "clippath") {
        if (w == "arc" || w == "arcn") {
            // x y r ang1 ang2 arc
            double a2, a1, r, y, x;
            if (popNum(a2) && popNum(a1) && popNum(r) && popNum(y) && popNum(x)) {
                pb.ctm = gs.ctm;
                double start = a1 * kPi / 180, end = a2 * kPi / 180;
                Pt p0{x + r * std::cos(start), y + r * std::sin(start)};
                if (!hasCurrent) { pb.moveTo(p0); }
                else pb.lineTo(p0);
                double sweep = end - start;
                if (w == "arc") { while (sweep < 0) sweep += 2 * kPi; }
                else { while (sweep > 0) sweep -= 2 * kPi; }
                int segs = std::max(2, (int)std::ceil(std::fabs(sweep) / (kPi / 16)));
                for (int i2 = 1; i2 <= segs; ++i2) {
                    double ang = start + sweep * i2 / segs;
                    current = {x + r * std::cos(ang), y + r * std::sin(ang)};
                    pb.lineTo(current);
                }
                hasCurrent = true;
            }
        } else if (w == "image" || w == "imagemask" || w == "colorimage") {
            warn("EPS raster image operators not supported");
            // Best effort: clear operands (dict or width/height/etc.)
            while (!stack.empty()) stack.pop_back();
        } else if (w == "currentpoint") {
            PsValue vx; vx.type = PsValue::Num; vx.num = current.x;
            PsValue vy; vy.type = PsValue::Num; vy.num = current.y;
            stack.push_back(vx); stack.push_back(vy);
        } else if (w == "setcolor") {
            // components depend on colorspace; guess by stack depth
            std::vector<double> comps;
            while (!stack.empty() && stack.back().type == PsValue::Num) {
                comps.push_back(stack.back().num);
                stack.pop_back();
            }
            std::reverse(comps.begin(), comps.end());
            if (comps.size() == 1) gs.color = Color{comps[0], comps[0], comps[0], 1};
            else if (comps.size() == 3) gs.color = Color{comps[0], comps[1], comps[2], 1};
            else if (comps.size() == 4) gs.color = cmykToRgb(comps[0], comps[1], comps[2], comps[3]);
        }
        // others: ignore (operands may remain; harmless for our subset)
    } else {
        auto it = dict.find(w);
        if (it != dict.end()) {
            execValue(it->second);
        }
        // unknown operator: ignore
    }
}

bool renderEpsBytes(const uint8_t* d, size_t n, int reqW, int reqH, StarRasterImage& out) {
    std::string s((const char*)d, n);
    if (s.find("%!PS") == std::string::npos && s.find("%!") != 0) {
        out.error = "EPS: missing %!PS header";
        return false;
    }
    double bb[4] = {0, 0, 612, 792};
    bool hasBb = false;
    // %%BoundingBox: llx lly urx ury   (also %%HiResBoundingBox)
    for (const char* key : {"%%HiResBoundingBox:", "%%BoundingBox:"}) {
        size_t p = s.find(key);
        if (p == std::string::npos) continue;
        size_t eol = s.find('\n', p);
        std::string line = s.substr(p + std::strlen(key),
                                    (eol == std::string::npos ? s.size() : eol) - p - std::strlen(key));
        if (line.find("(atend)") != std::string::npos) continue;
        std::vector<double> v = parseNumList(line);
        if (v.size() >= 4 && v[2] > v[0] && v[3] > v[1]) {
            bb[0] = v[0]; bb[1] = v[1]; bb[2] = v[2]; bb[3] = v[3];
            hasBb = true;
            break;
        }
    }
    if (!hasBb) {
        // trailer BoundingBox
        size_t p = s.rfind("%%BoundingBox:");
        if (p != std::string::npos) {
            size_t eol = s.find('\n', p);
            std::vector<double> v = parseNumList(s.substr(
                p + 15, (eol == std::string::npos ? s.size() : eol) - p - 15));
            if (v.size() >= 4 && v[2] > v[0] && v[3] > v[1]) {
                bb[0] = v[0]; bb[1] = v[1]; bb[2] = v[2]; bb[3] = v[3];
                hasBb = true;
            }
        }
    }
    double bw = bb[2] - bb[0], bh = bb[3] - bb[1];
    int outW, outH;
    resolveSize(reqW, reqH, bw, bh, outW, outH);
    Canvas cv;
    cv.init(outW, outH, true);  // white page, like PDF
    EpsRenderer renderer(cv);
    double sx = outW / bw, sy = outH / bh;
    Mat mat;
    mat.a = sx; mat.d = -sy; mat.e = -bb[0] * sx; mat.f = bb[3] * sy;
    renderer.gs.ctm = matMul(matScale(cv.SS, cv.SS), mat);
    renderer.pb.ctm = renderer.gs.ctm;
    std::vector<PsToken> toks = psTokenize(s);
    size_t i = 0;
    renderer.execTokens(toks, i, false);
    cv.finish(out);
    out.error = renderer.warnings;
    if (!hasBb) {
        if (!out.error.empty()) out.error += "; ";
        out.error += "EPS: no BoundingBox, assumed US Letter";
    }
    return true;
}

// ---------------------------------------------------------------- self-test
// In-memory v2.9.0 self-test: generates SVG/PDF documents, renders them
// through the public API and pixel-checks the results. No font binaries or
// other assets are embedded; the real-font test reads a system font.
struct SelfTestCtx {
    std::wstring& report;
    int passed = 0, failed = 0, skipped = 0;
    explicit SelfTestCtx(std::wstring& r) : report(r) {}
    static std::wstring wide(const std::string& s) {
        std::wstring out;
        for (unsigned char c : s) out += (wchar_t)c;
        return out;
    }
    void line(const char* status, const std::string& name,
              const std::string& detail) {
        report += wide(status);
        report += L" ";
        report += wide(name);
        if (!detail.empty()) {
            report += L" - ";
            report += wide(detail);
        }
        report += L"\n";
    }
    void check(bool ok, const std::string& name,
               const std::string& detail = "") {
        if (ok) ++passed; else ++failed;
        line(ok ? "PASS" : "FAIL", name, detail);
    }
    void skip(const std::string& name, const std::string& detail) {
        ++skipped;
        line("SKIP", name, detail);
    }
};
struct TestPixel { int r = 0, g = 0, b = 0, a = 0; };
TestPixel testPixelAt(const StarRasterImage& img, int x, int y) {
    TestPixel p;
    if (x < 0 || y < 0 || x >= img.width || y >= img.height) return p;
    const uint8_t* px = &img.bgra[((size_t)y * img.width + x) * 4];
    p.b = px[0]; p.g = px[1]; p.r = px[2]; p.a = px[3];
    return p;
}
int testInkCount(const StarRasterImage& img) {
    int n = 0;
    for (size_t i = 3; i < img.bgra.size(); i += 4)
        if (img.bgra[i] > 16) ++n;
    return n;
}
std::string testPixelStr(const TestPixel& p) {
    return "rgba(" + std::to_string(p.r) + "," + std::to_string(p.g) + "," +
           std::to_string(p.b) + "," + std::to_string(p.a) + ")";
}
bool testRenderSvg(const std::string& svg, StarRasterImage& img, int w = 100,
                   int h = 100) {
    return StarRenderSvg((const uint8_t*)svg.data(), svg.size(), w, h, img);
}
bool testRenderPdf(const std::string& pdf, StarRasterImage& img, int w = 100,
                   int h = 100) {
    return StarRenderPdfPage((const uint8_t*)pdf.data(), pdf.size(), 0, w, h,
                             img);
}
std::string testSvgWrap(const std::string& inner) {
    return "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='100' "
           "viewBox='0 0 100 100'>" + inner + "</svg>";
}
std::string testHexOf(const uint8_t* d, size_t n) {
    static const char* tbl = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < n; ++i) {
        out += tbl[d[i] >> 4];
        out += tbl[d[i] & 15];
    }
    return out;
}
std::string testHexOf(const std::vector<uint8_t>& v) {
    return testHexOf(v.data(), v.size());
}
std::vector<uint8_t> testBytesFromHex(const std::string& hex) {
    auto val = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return 0;
    };
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back((uint8_t)(val(hex[i]) * 16 + val(hex[i + 1])));
    return out;
}
// zlib stream made of stored (uncompressed) DEFLATE blocks.
std::vector<uint8_t> testZlibStore(const uint8_t* d, size_t n) {
    std::vector<uint8_t> out = {0x78, 0x01};
    size_t pos = 0;
    do {
        size_t chunk = std::min<size_t>(n - pos, 65535);
        bool last = pos + chunk >= n;
        out.push_back(last ? 1 : 0);
        out.push_back((uint8_t)chunk);
        out.push_back((uint8_t)(chunk >> 8));
        uint16_t nlen = (uint16_t)~(uint16_t)chunk;
        out.push_back((uint8_t)nlen);
        out.push_back((uint8_t)(nlen >> 8));
        out.insert(out.end(), d + pos, d + pos + chunk);
        pos += chunk;
    } while (pos < n);
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a = (a + d[i]) % 65521;
        b = (b + a) % 65521;
    }
    uint32_t adler = (b << 16) | a;
    for (int i = 3; i >= 0; --i) out.push_back((uint8_t)(adler >> (8 * i)));
    return out;
}
std::vector<uint8_t> testZlibStore(const std::string& s) {
    return testZlibStore((const uint8_t*)s.data(), s.size());
}
// Minimal PNG encoder (RGBA8, stored zlib) for <image> data URIs.
std::vector<uint8_t> testPngEncode(int w, int h,
                                   const std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba.begin() + (size_t)y * w * 4,
                   rgba.begin() + (size_t)(y + 1) * w * 4);
    }
    std::vector<uint8_t> png = {137, 80, 78, 71, 13, 10, 26, 10};
    auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        uint32_t len = (uint32_t)data.size();
        for (int i = 3; i >= 0; --i) png.push_back((uint8_t)(len >> (8 * i)));
        size_t crcStart = png.size();
        png.insert(png.end(), type, type + 4);
        png.insert(png.end(), data.begin(), data.end());
        uint32_t crc = crc32Of(png.data() + crcStart, 4 + data.size());
        for (int i = 3; i >= 0; --i) png.push_back((uint8_t)(crc >> (8 * i)));
    };
    std::vector<uint8_t> ihdr = {(uint8_t)(w >> 24), (uint8_t)(w >> 16),
                                 (uint8_t)(w >> 8), (uint8_t)w,
                                 (uint8_t)(h >> 24), (uint8_t)(h >> 16),
                                 (uint8_t)(h >> 8), (uint8_t)h,
                                 8, 6, 0, 0, 0};
    chunk("IHDR", ihdr);
    chunk("IDAT", testZlibStore(raw.data(), raw.size()));
    chunk("IEND", {});
    return png;
}
// Tiny PDF writer for generated test documents.
struct TestPdf {
    std::vector<std::string> objs{std::string()};  // 1-indexed
    int add(const std::string& body) {
        objs.push_back(body);
        return (int)objs.size() - 1;
    }
    void set(int num, const std::string& body) {
        if (num >= (int)objs.size()) objs.resize(num + 1);
        objs[num] = body;
    }
    static std::string streamObj(const std::string& dictExtra,
                                 const std::string& data) {
        return "<< /Length " + std::to_string(data.size()) + " " + dictExtra +
               " >>\nstream\n" + data + "\nendstream";
    }
    static std::string streamObj(const std::string& dictExtra,
                                 const std::vector<uint8_t>& data) {
        return streamObj(dictExtra,
                         std::string((const char*)data.data(), data.size()));
    }
    std::string buildClassic(int root, int encrypt = -1, int info = -1,
                             const std::string& idHex = "") const {
        std::string out = "%PDF-1.7\n";
        std::vector<size_t> offsets(objs.size(), 0);
        for (size_t i = 1; i < objs.size(); ++i) {
            offsets[i] = out.size();
            out += std::to_string(i) + " 0 obj\n" + objs[i] + "\nendobj\n";
        }
        size_t xrefPos = out.size();
        out += "xref\n0 " + std::to_string(objs.size()) + "\n";
        out += "0000000000 65535 f \n";
        char buf[32];
        for (size_t i = 1; i < objs.size(); ++i) {
            std::snprintf(buf, sizeof(buf), "%010zu 00000 n \n", offsets[i]);
            out += buf;
        }
        out += "trailer\n<< /Size " + std::to_string(objs.size()) +
               " /Root " + std::to_string(root) + " 0 R";
        if (encrypt > 0)
            out += " /Encrypt " + std::to_string(encrypt) + " 0 R";
        if (info > 0) out += " /Info " + std::to_string(info) + " 0 R";
        if (!idHex.empty())
            out += " /ID [<" + idHex + "><" + idHex + ">]";
        out += " >>\nstartxref\n" + std::to_string(xrefPos) + "\n%%EOF\n";
        return out;
    }
    // Xref-stream build: last object is the xref stream (placeholder body
    // replaced here); `compressed` maps object number -> index in ObjStm.
    std::string buildXrefStream(int root, int objStmNum,
                                const std::map<int, int>& compressed) const {
        int xrefNum = (int)objs.size() - 1;
        std::string out = "%PDF-1.7\n";
        std::vector<size_t> offsets(objs.size(), 0);
        for (int i = 1; i < xrefNum; ++i) {
            if (compressed.count(i)) continue;
            offsets[i] = out.size();
            out += std::to_string(i) + " 0 obj\n" + objs[i] + "\nendobj\n";
        }
        size_t xrefPos = out.size();
        std::vector<uint8_t> entries;
        for (size_t i = 0; i < objs.size(); ++i) {
            uint8_t type = 0;
            uint32_t field2 = 0;
            uint16_t field3 = 65535;
            auto it = compressed.find((int)i);
            if (it != compressed.end()) {
                type = 2;
                field2 = (uint32_t)objStmNum;
                field3 = (uint16_t)it->second;
            } else if (i >= 1) {
                type = 1;
                field2 = (uint32_t)(i == (size_t)xrefNum ? xrefPos
                                                         : offsets[i]);
                field3 = 0;
            }
            entries.push_back(type);
            for (int k = 3; k >= 0; --k)
                entries.push_back((uint8_t)(field2 >> (8 * k)));
            entries.push_back((uint8_t)(field3 >> 8));
            entries.push_back((uint8_t)field3);
        }
        std::string xrefBody = streamObj(
            "/Type /XRef /Size " + std::to_string(objs.size()) +
                " /W [1 4 2] /Root " + std::to_string(root) + " 0 R",
            entries);
        out += std::to_string(xrefNum) + " 0 obj\n" + xrefBody +
               "\nendobj\nstartxref\n" + std::to_string(xrefPos) +
               "\n%%EOF\n";
        return out;
    }
};
// One-page 100x100pt PDF; extra objects start at number 5.
std::string testPagePdf(const std::string& content,
                        const std::string& resources,
                        const std::vector<std::string>& extras = {}) {
    TestPdf pdf;
    pdf.add("<< /Type /Catalog /Pages 2 0 R >>");
    pdf.add("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    pdf.add("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
            "/Resources " + resources + " /Contents 4 0 R >>");
    pdf.add(TestPdf::streamObj("", content));
    for (const std::string& e : extras) pdf.add(e);
    return pdf.buildClassic(1);
}
// Generate an encrypted PDF (red rect page + /Info title string) with the
// Standard security handler at revision R (3=RC4-128, 4=AES-128 V4,
// 5/6=AES-256 V5). Deterministic salts/IVs; test data only.
std::string testMakeEncryptedPdf(int R, const std::string& userPw,
                                 const std::string& ownerPw,
                                 bool identityStrings = false) {
    const std::string content = "1 0 0 rg 10 10 80 80 re f";
    const std::string title = "StarPlayer29";
    const int32_t perms = -3904;
    std::vector<uint8_t> id0(16);
    for (int i = 0; i < 16; ++i) id0[i] = (uint8_t)(0x10 + i);
    TestPdf pdf;
    pdf.add("<< /Type /Catalog /Pages 2 0 R >>");
    pdf.add("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    pdf.add("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
            "/Resources << >> /Contents 4 0 R >>");
    pdf.add("");  // 4 content (encrypted)
    pdf.add("");  // 5 encrypt dict
    pdf.add("");  // 6 info
    std::vector<uint8_t> contentEnc, titleEnc;
    std::string encDict;
    if (R <= 4) {
        const int keyLen = 16;
        // Owner entry: RC4-encrypt padded user password with owner key.
        std::vector<uint8_t> ownerDigest = md5Of(pdfPadPassword(ownerPw));
        for (int i = 0; i < 50; ++i) ownerDigest = md5Of(ownerDigest);
        std::vector<uint8_t> O = pdfPadPassword(userPw);
        for (int i = 0; i <= 19; ++i) {
            std::vector<uint8_t> k(ownerDigest.begin(),
                                   ownerDigest.begin() + keyLen);
            for (uint8_t& b : k) b ^= (uint8_t)i;
            rc4Crypt(k.data(), k.size(), O.data(), O.size());
        }
        std::string id0Str((const char*)id0.data(), id0.size());
        std::string oStr((const char*)O.data(), O.size());
        std::vector<uint8_t> fileKey = pdfFileKeyR4(
            pdfPadPassword(userPw), oStr, perms, id0Str, R, keyLen, true);
        std::vector<uint8_t> U = pdfUserEntryR4(fileKey, id0Str, R);
        auto encryptObj = [&](int objNum, const std::string& plain,
                              bool aes) {
            std::vector<uint8_t> keyInput = fileKey;
            keyInput.push_back((uint8_t)objNum);
            keyInput.push_back((uint8_t)(objNum >> 8));
            keyInput.push_back((uint8_t)(objNum >> 16));
            keyInput.push_back(0);
            keyInput.push_back(0);
            if (aes) keyInput.insert(keyInput.end(), {'s', 'A', 'l', 'T'});
            std::vector<uint8_t> digest = md5Of(keyInput);
            if (!aes) {
                std::vector<uint8_t> out(plain.begin(), plain.end());
                rc4Crypt(digest.data(), 16, out.data(), out.size());
                return out;
            }
            uint8_t iv[16];
            for (int i = 0; i < 16; ++i) iv[i] = (uint8_t)(0x40 + objNum + i);
            std::vector<uint8_t> out(iv, iv + 16);
            std::vector<uint8_t> cipher = aesCbcEncrypt(
                digest.data(), 16, iv, (const uint8_t*)plain.data(),
                plain.size(), true);
            out.insert(out.end(), cipher.begin(), cipher.end());
            return out;
        };
        bool aes = R == 4;
        contentEnc = encryptObj(4, content, aes);
        titleEnc = identityStrings
                       ? std::vector<uint8_t>(title.begin(), title.end())
                       : encryptObj(6, title, aes);
        encDict = "<< /Filter /Standard /V " + std::to_string(aes ? 4 : 2) +
                  " /R " + std::to_string(R) + " /Length 128 /P " +
                  std::to_string(perms) + " /O <" + testHexOf(O) + "> /U <" +
                  testHexOf(U) + ">";
        if (aes) {
            encDict += " /CF << /StdCF << /AuthEvent /DocOpen /CFM /AESV2 "
                       "/Length 16 >> >> /StmF /StdCF /StrF /";
            encDict += identityStrings ? "Identity" : "StdCF";
        }
        encDict += " >>";
    } else {
        std::vector<uint8_t> fileKey(32);
        for (int i = 0; i < 32; ++i) fileKey[i] = (uint8_t)(i * 7 + 3);
        auto salt = [](int base) {
            std::vector<uint8_t> s(8);
            for (int i = 0; i < 8; ++i) s[i] = (uint8_t)(base + i);
            return s;
        };
        std::vector<uint8_t> uVal = salt(0xA0), uKey = salt(0xB0);
        std::vector<uint8_t> oVal = salt(0xC0), oKey = salt(0xD0);
        uint8_t zeroIv[16] = {};
        std::vector<uint8_t> U = pdfHashR5R6(R, userPw, uVal.data(), 8,
                                             nullptr, 0);
        U.insert(U.end(), uVal.begin(), uVal.end());
        U.insert(U.end(), uKey.begin(), uKey.end());
        std::vector<uint8_t> uKeyHash =
            pdfHashR5R6(R, userPw, uKey.data(), 8, nullptr, 0);
        std::vector<uint8_t> UE = aesCbcEncrypt(
            uKeyHash.data(), 32, zeroIv, fileKey.data(), 32, false);
        std::vector<uint8_t> O =
            pdfHashR5R6(R, ownerPw, oVal.data(), 8, U.data(), 48);
        O.insert(O.end(), oVal.begin(), oVal.end());
        O.insert(O.end(), oKey.begin(), oKey.end());
        std::vector<uint8_t> oKeyHash =
            pdfHashR5R6(R, ownerPw, oKey.data(), 8, U.data(), 48);
        std::vector<uint8_t> OE = aesCbcEncrypt(
            oKeyHash.data(), 32, zeroIv, fileKey.data(), 32, false);
        std::vector<uint8_t> permsPlain(16, 0);
        for (int i = 0; i < 4; ++i)
            permsPlain[i] = (uint8_t)((uint32_t)perms >> (8 * i));
        permsPlain[4] = permsPlain[5] = permsPlain[6] = permsPlain[7] = 0xFF;
        permsPlain[8] = 'T';
        permsPlain[9] = 'a';
        permsPlain[10] = 'd';
        permsPlain[11] = 'b';
        permsPlain[12] = 1; permsPlain[13] = 2;
        permsPlain[14] = 3; permsPlain[15] = 4;
        std::vector<uint8_t> permsEnc = aesCbcEncrypt(
            fileKey.data(), 32, zeroIv, permsPlain.data(), 16, false);
        auto encryptAes256 = [&](int ivBase, const std::string& plain) {
            uint8_t iv[16];
            for (int i = 0; i < 16; ++i) iv[i] = (uint8_t)(ivBase + i);
            std::vector<uint8_t> out(iv, iv + 16);
            std::vector<uint8_t> cipher = aesCbcEncrypt(
                fileKey.data(), 32, iv, (const uint8_t*)plain.data(),
                plain.size(), true);
            out.insert(out.end(), cipher.begin(), cipher.end());
            return out;
        };
        contentEnc = encryptAes256(0x50, content);
        titleEnc = encryptAes256(0x60, title);
        encDict = "<< /Filter /Standard /V 5 /R " + std::to_string(R) +
                  " /Length 256 /P " + std::to_string(perms) + " /O <" +
                  testHexOf(O) + "> /U <" + testHexOf(U) + "> /OE <" +
                  testHexOf(OE) + "> /UE <" + testHexOf(UE) + "> /Perms <" +
                  testHexOf(permsEnc) +
                  "> /CF << /StdCF << /AuthEvent /DocOpen /CFM /AESV3 "
                  "/Length 32 >> >> /StmF /StdCF /StrF /StdCF >>";
    }
    pdf.set(4, TestPdf::streamObj("", contentEnc));
    pdf.set(5, encDict);
    pdf.set(6, "<< /Title <" + testHexOf(titleEnc) + "> >>");
    return pdf.buildClassic(1, 5, 6, testHexOf(id0));
}
void testForceEmptyPassword() {
    std::lock_guard<std::mutex> lock(g_pdfPasswordMutex);
    g_pdfPassword.clear();
    g_pdfPasswordSet = true;  // explicit empty: env var not consulted
}
void testCheckEncrypted(SelfTestCtx& ctx, const std::string& name,
                        const std::string& pdf, const std::string& userPw,
                        const std::string& ownerPw, bool opensWithoutPw) {
    std::string err;
    testForceEmptyPassword();
    int count = StarPdfPageCount((const uint8_t*)pdf.data(), pdf.size(), err);
    ctx.check(opensWithoutPw ? count == 1 : count == -1,
              name + " no-password",
              "pages=" + std::to_string(count) + " " + err);
    if (!userPw.empty()) {
        StarSvgPdfSetPassword(L"wrong-password");
        count = StarPdfPageCount((const uint8_t*)pdf.data(), pdf.size(), err);
        ctx.check(count == -1, name + " wrong-password rejected", err);
    }
    if (userPw.empty())
        testForceEmptyPassword();
    else
        StarSvgPdfSetPassword(SelfTestCtx::wide(userPw).c_str());
    StarRasterImage img;
    bool ok = testRenderPdf(pdf, img);
    TestPixel center = testPixelAt(img, 50, 50);
    // Also verify the encrypted /Info title string decrypts.
    PdfDoc doc;
    bool loaded = loadPdf((const uint8_t*)pdf.data(), pdf.size(), doc);
    std::string title;
    if (loaded) {
        auto it = doc.objs.find(6);
        if (it != doc.objs.end())
            if (const PdfValue* t = it->second.value.get("Title"))
                title = t->str;
    }
    ctx.check(ok && center.r > 200 && center.g < 60 && title == "StarPlayer29",
              name + " user-password decrypts",
              "center=" + testPixelStr(center) + " title='" + title + "' " +
                  img.error);
    if (!ownerPw.empty() && ownerPw != userPw) {
        StarSvgPdfSetPassword(SelfTestCtx::wide(ownerPw).c_str());
        StarRasterImage img2;
        bool ok2 = testRenderPdf(pdf, img2);
        TestPixel c2 = testPixelAt(img2, 50, 50);
        ctx.check(ok2 && c2.r > 200 && c2.g < 60,
                  name + " owner-password decrypts",
                  "center=" + testPixelStr(c2) + " " + img2.error);
    }
}

bool starSvgPdf29SelfTestInternal(std::wstring& report) {
    SelfTestCtx ctx(report);
    // Save/restore the process-wide PDF password around the test.
    std::string savedPassword;
    bool savedPasswordSet = false;
    {
        std::lock_guard<std::mutex> lock(g_pdfPasswordMutex);
        savedPassword = g_pdfPassword;
        savedPasswordSet = g_pdfPasswordSet;
    }
    // --- crypto known-answer tests (guard against same-bug cancellation
    // between the encrypted-PDF generator below and the decryptor) ---
    {
        std::vector<uint8_t> md5 = md5Of((const uint8_t*)"abc", 3);
        ctx.check(testHexOf(md5) == "900150983cd24fb0d6963f7d28e17f72",
                  "crypto md5", testHexOf(md5));
        std::vector<uint8_t> sha = sha2Of(256, (const uint8_t*)"abc", 3);
        ctx.check(testHexOf(sha) ==
                      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff"
                      "61f20015ad",
                  "crypto sha256", testHexOf(sha));
        uint8_t key[16], plain[16], zeroIv[16] = {};
        for (int i = 0; i < 16; ++i) {
            key[i] = (uint8_t)i;
            plain[i] = (uint8_t)(i * 0x11);
        }
        std::vector<uint8_t> cipher =
            aesCbcEncrypt(key, 16, zeroIv, plain, 16, false);
        ctx.check(testHexOf(cipher) == "69c4e0d86a7b0430d8cdb78070b4c55a",
                  "crypto aes128", testHexOf(cipher));
        std::vector<uint8_t> rc4 = {'P', 'l', 'a', 'i', 'n', 't', 'e', 'x', 't'};
        rc4Crypt((const uint8_t*)"Key", 3, rc4.data(), rc4.size());
        ctx.check(testHexOf(rc4) == "bbf316e8d940af0ad3", "crypto rc4",
                  testHexOf(rc4));
    }
    // --- SVG filters ---
    auto filterSvg = [](const std::string& filterInner,
                        const std::string& rectAttrs,
                        const std::string& filterAttrs =
                            "x='-50%' y='-50%' width='200%' height='200%'") {
        return testSvgWrap("<defs><filter id='f' " + filterAttrs + ">" +
                           filterInner + "</filter></defs><rect " +
                           rectAttrs + " filter='url(#f)'/>");
    };
    const std::string redRect =
        "x='35' y='35' width='30' height='30' fill='#ff0000'";
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feGaussianBlur stdDeviation='3'/>", redRect), img);
        TestPixel center = testPixelAt(img, 50, 50);
        TestPixel edge = testPixelAt(img, 31, 50);
        TestPixel far = testPixelAt(img, 8, 50);
        ctx.check(ok && center.r > 180 && edge.a > 10 && far.a < 10,
                  "svg feGaussianBlur",
                  "center=" + testPixelStr(center) +
                      " edge=" + testPixelStr(edge) +
                      " far=" + testPixelStr(far) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feColorMatrix type='matrix' values='0 0 1 0 0 "
                      "0 1 0 0 0 1 0 0 0 0 0 0 0 1 0'/>",
                      redRect),
            img);
        TestPixel center = testPixelAt(img, 50, 50);
        ctx.check(ok && center.b > 200 && center.r < 60,
                  "svg feColorMatrix swap R/B",
                  "center=" + testPixelStr(center) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feFlood flood-color='#0000ff' result='flood'/>"
                      "<feComposite in='flood' in2='SourceGraphic' "
                      "operator='in'/>",
                      redRect),
            img);
        TestPixel center = testPixelAt(img, 50, 50);
        TestPixel outside = testPixelAt(img, 10, 10);
        ctx.check(ok && center.b > 200 && center.r < 60 && outside.a < 10,
                  "svg feComposite in",
                  "center=" + testPixelStr(center) +
                      " outside=" + testPixelStr(outside) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feFlood flood-color='#0000ff' result='flood'/>"
                      "<feBlend in='flood' in2='SourceGraphic' "
                      "mode='multiply'/>",
                      redRect),
            img);
        TestPixel center = testPixelAt(img, 50, 50);
        ctx.check(ok && center.a > 200 && center.r < 60 && center.b < 60,
                  "svg feBlend multiply",
                  "center=" + testPixelStr(center) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feOffset dx='30' dy='0'/>",
                      "x='20' y='35' width='20' height='30' fill='#ff0000'",
                      "filterUnits='userSpaceOnUse' x='0' y='0' "
                      "width='100' height='100'"),
            img);
        TestPixel shifted = testPixelAt(img, 60, 50);
        TestPixel original = testPixelAt(img, 30, 50);
        ctx.check(ok && shifted.r > 200 && original.a < 10, "svg feOffset",
                  "shifted=" + testPixelStr(shifted) +
                      " original=" + testPixelStr(original) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feFlood flood-color='#00ff00' flood-opacity='1'/>",
                      redRect,
                      "filterUnits='userSpaceOnUse' x='0' y='0' "
                      "width='100' height='100'"),
            img);
        TestPixel corner = testPixelAt(img, 5, 5);
        ctx.check(ok && corner.g > 200 && corner.r < 60, "svg feFlood",
                  "corner=" + testPixelStr(corner) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feOffset in='SourceGraphic' dx='40' dy='0' "
                      "result='shifted'/><feMerge><feMergeNode "
                      "in='SourceGraphic'/><feMergeNode in='shifted'/>"
                      "</feMerge>",
                      "x='10' y='35' width='20' height='30' fill='#ff0000'",
                      "filterUnits='userSpaceOnUse' x='0' y='0' "
                      "width='100' height='100'"),
            img);
        TestPixel first = testPixelAt(img, 20, 50);
        TestPixel second = testPixelAt(img, 60, 50);
        ctx.check(ok && first.r > 200 && second.r > 200, "svg feMerge",
                  "first=" + testPixelStr(first) +
                      " second=" + testPixelStr(second) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feDropShadow dx='18' dy='0' stdDeviation='2' "
                      "flood-color='#000000' flood-opacity='0.85'/>",
                      "x='25' y='35' width='25' height='30' fill='#ff0000'"),
            img);
        TestPixel center = testPixelAt(img, 37, 50);
        TestPixel shadow = testPixelAt(img, 62, 50);
        ctx.check(ok && center.r > 180 && shadow.a > 60 && shadow.r < 90,
                  "svg feDropShadow",
                  "center=" + testPixelStr(center) +
                      " shadow=" + testPixelStr(shadow) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feTurbulence type='fractalNoise' "
                      "baseFrequency='0.09' numOctaves='2' seed='3'/>",
                      "x='10' y='10' width='80' height='80' fill='#ff0000'"),
            img);
        std::set<int> redValues;
        for (int y = 20; y < 80; y += 3)
            for (int x = 20; x < 80; x += 3)
                redValues.insert(testPixelAt(img, x, y).r);
        ctx.check(ok && testInkCount(img) > 1000 && redValues.size() > 8,
                  "svg feTurbulence",
                  "ink=" + std::to_string(testInkCount(img)) +
                      " distinctR=" + std::to_string(redValues.size()) + " " +
                      img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feComponentTransfer><feFuncR type='linear' "
                      "slope='0' intercept='1'/><feFuncG type='linear' "
                      "slope='0' intercept='0'/><feFuncB type='linear' "
                      "slope='0' intercept='0'/></feComponentTransfer>",
                      "x='35' y='35' width='30' height='30' fill='#000000'"),
            img);
        TestPixel center = testPixelAt(img, 50, 50);
        ctx.check(ok && center.r > 200 && center.g < 60,
                  "svg feComponentTransfer",
                  "center=" + testPixelStr(center) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            filterSvg("<feMorphology operator='dilate' radius='5'/>",
                      "x='40' y='40' width='20' height='20' fill='#ff0000'"),
            img);
        TestPixel grown = testPixelAt(img, 36, 50);
        TestPixel far = testPixelAt(img, 20, 50);
        ctx.check(ok && grown.a > 100 && far.a < 10, "svg feMorphology",
                  "grown=" + testPixelStr(grown) +
                      " far=" + testPixelStr(far) + " " + img.error);
    }
    // --- SVG image / marker / pattern / mask ---
    {
        std::vector<uint8_t> rgba;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                if (x < 2) rgba.insert(rgba.end(), {255, 0, 0, 255});
                else rgba.insert(rgba.end(), {0, 255, 0, 255});
            }
        std::vector<uint8_t> png = testPngEncode(4, 4, rgba);
        std::string uri = "data:image/png;base64," +
                          base64Encode(png.data(), png.size());
        StarRasterImage img;
        bool ok = testRenderSvg(
            testSvgWrap("<image x='10' y='10' width='80' height='80' "
                        "preserveAspectRatio='none' href='" + uri + "'/>"),
            img);
        TestPixel left = testPixelAt(img, 25, 50);
        TestPixel right = testPixelAt(img, 75, 50);
        ctx.check(ok && left.r > 200 && left.g < 60 && right.g > 200 &&
                      right.r < 60,
                  "svg image png data-uri",
                  "left=" + testPixelStr(left) +
                      " right=" + testPixelStr(right) + " " + img.error);
        // External relative file (same PNG written to the working dir).
        const char* path = "starplayer29-selftest-image.png";
        std::FILE* f = std::fopen(path, "wb");
        if (!f) {
            ctx.skip("svg image external relative file",
                     "working directory not writable");
        } else {
            std::fwrite(png.data(), 1, png.size(), f);
            std::fclose(f);
            StarRasterImage img2;
            bool ok2 = testRenderSvg(
                testSvgWrap("<image x='10' y='10' width='80' height='80' "
                            "preserveAspectRatio='none' href='" +
                            std::string(path) + "'/>"),
                img2);
            TestPixel l2 = testPixelAt(img2, 25, 50);
            ctx.check(ok2 && l2.r > 200 && l2.g < 60,
                      "svg image external relative file",
                      "left=" + testPixelStr(l2) + " " + img2.error);
            std::remove(path);
        }
    }
#ifdef STAR_SVG_PDF_HAVE_FFMPEG
    {
        DecodedImage red;
        red.w = 16;
        red.h = 16;
        for (int i = 0; i < 16 * 16; ++i)
            red.rgba.insert(red.rgba.end(), {255, 0, 0, 255});
        std::vector<uint8_t> jpeg;
        std::string encErr;
        if (!ffmpegEncodeImage(red, AV_CODEC_ID_MJPEG, jpeg, encErr)) {
            ctx.skip("svg image jpeg data-uri", "mjpeg encode: " + encErr);
        } else {
            std::string uri = "data:image/jpeg;base64," +
                              base64Encode(jpeg.data(), jpeg.size());
            StarRasterImage img;
            bool ok = testRenderSvg(
                testSvgWrap("<image x='10' y='10' width='80' height='80' "
                            "preserveAspectRatio='none' href='" + uri +
                            "'/>"),
                img);
            TestPixel center = testPixelAt(img, 50, 50);
            ctx.check(ok && center.r > 180 && center.g < 90,
                      "svg image jpeg data-uri",
                      "center=" + testPixelStr(center) + " " + img.error);
        }
    }
#else
    ctx.skip("svg image jpeg data-uri", "built without FFmpeg headers");
#endif
    {
        std::string nested =
            "<svg xmlns='http://www.w3.org/2000/svg' width='10' "
            "height='10' viewBox='0 0 10 10'><rect width='10' height='10' "
            "fill='#0000ff'/></svg>";
        std::string uri = "data:image/svg+xml;base64," +
                          base64Encode((const uint8_t*)nested.data(),
                                       nested.size());
        StarRasterImage img;
        bool ok = testRenderSvg(
            testSvgWrap("<image x='10' y='10' width='80' height='80' "
                        "preserveAspectRatio='none' href='" + uri + "'/>"),
            img);
        TestPixel center = testPixelAt(img, 50, 50);
        ctx.check(ok && center.b > 200 && center.r < 60,
                  "svg image nested svg data-uri",
                  "center=" + testPixelStr(center) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            testSvgWrap(
                "<defs><marker id='arrow' markerWidth='20' "
                "markerHeight='20' refX='10' refY='5' orient='auto' "
                "markerUnits='userSpaceOnUse' viewBox='0 0 10 10'>"
                "<path d='M0,0 L10,5 L0,10 z' fill='#ff0000' "
                "stroke='none'/></marker>"
                "</defs><path d='M10,50 L70,50' stroke='#000000' "
                "stroke-width='2' fill='none' marker-end='url(#arrow)'/>"),
            img);
        TestPixel head = testPixelAt(img, 60, 47);
        TestPixel shaft = testPixelAt(img, 25, 50);
        ctx.check(ok && head.r > 180 && head.g < 90 && shaft.a > 100 &&
                      shaft.r < 90,
                  "svg marker-end orient auto",
                  "head=" + testPixelStr(head) +
                      " shaft=" + testPixelStr(shaft) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            testSvgWrap(
                "<defs><pattern id='p' width='20' height='20' "
                "patternUnits='userSpaceOnUse' "
                "patternTransform='scale(2)'>"
                "<rect x='0' y='0' width='10' height='20' fill='#ff0000'/>"
                "<rect x='10' y='0' width='10' height='20' fill='#0000ff'/>"
                "</pattern></defs>"
                "<rect x='0' y='0' width='100' height='100' "
                "fill='url(#p)'/>"),
            img);
        TestPixel a = testPixelAt(img, 5, 50);
        TestPixel b = testPixelAt(img, 25, 50);
        TestPixel c = testPixelAt(img, 45, 50);
        ctx.check(ok && a.r > 200 && b.b > 200 && c.r > 200,
                  "svg pattern patternTransform scale",
                  "a=" + testPixelStr(a) + " b=" + testPixelStr(b) +
                      " c=" + testPixelStr(c) + " " + img.error);
    }
    {
        StarRasterImage img;
        bool ok = testRenderSvg(
            testSvgWrap(
                "<defs><mask id='m' maskUnits='userSpaceOnUse' x='0' "
                "y='0' width='100' height='100'>"
                "<rect x='0' y='0' width='50' height='100' fill='#ffffff'/>"
                "</mask></defs>"
                "<rect x='0' y='0' width='100' height='100' fill='#ff0000' "
                "mask='url(#m)'/>"),
            img);
        TestPixel left = testPixelAt(img, 25, 50);
        TestPixel right = testPixelAt(img, 75, 50);
        ctx.check(ok && left.r > 200 && right.a < 10, "svg mask luminance",
                  "left=" + testPixelStr(left) +
                      " right=" + testPixelStr(right) + " " + img.error);
    }
    // --- PDF object stream + xref stream ---
    {
        TestPdf pdf;
        std::string catalog = "<< /Type /Catalog /Pages 2 0 R >>";
        std::string pages = "<< /Type /Pages /Kids [3 0 R] /Count 1 >>";
        std::string page =
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
            "/Resources << >> /Contents 4 0 R >>";
        pdf.add(catalog);  // 1 (compressed)
        pdf.add(pages);    // 2 (compressed)
        pdf.add(page);     // 3 (compressed)
        pdf.add(TestPdf::streamObj("", "1 0 0 rg 10 10 80 80 re f"));  // 4
        std::string header = "1 0 2 " + std::to_string(catalog.size()) +
                             " 3 " +
                             std::to_string(catalog.size() + pages.size()) +
                             " ";
        std::string objStmData = header + catalog + pages + page;
        std::vector<uint8_t> compressed = testZlibStore(objStmData);
        pdf.add(TestPdf::streamObj(
            "/Type /ObjStm /N 3 /First " + std::to_string(header.size()) +
                " /Filter /FlateDecode",
            compressed));  // 5
        pdf.add("");       // 6 xref stream placeholder
        std::string bytes = pdf.buildXrefStream(1, 5, {{1, 0}, {2, 1}, {3, 2}});
        std::string err;
        int count = StarPdfPageCount((const uint8_t*)bytes.data(),
                                     bytes.size(), err);
        StarRasterImage img;
        bool ok = testRenderPdf(bytes, img);
        TestPixel center = testPixelAt(img, 50, 50);
        TestPixel corner = testPixelAt(img, 3, 3);
        ctx.check(count == 1 && ok && center.r > 200 && corner.r > 240 &&
                      corner.g > 240,
                  "pdf object stream + xref stream",
                  "pages=" + std::to_string(count) +
                      " center=" + testPixelStr(center) + " " + err + " " +
                      img.error);
    }
    // --- PDF encryption revisions ---
    testCheckEncrypted(ctx, "pdf encrypted R3 RC4-128",
                       testMakeEncryptedPdf(3, "test1234", "owner1234"),
                       "test1234", "owner1234", false);
    testCheckEncrypted(ctx, "pdf encrypted R4 AES-128",
                       testMakeEncryptedPdf(4, "test1234", "owner1234"),
                       "test1234", "owner1234", false);
    testCheckEncrypted(ctx, "pdf encrypted R4 identity strings",
                       testMakeEncryptedPdf(4, "test1234", "owner1234", true),
                       "test1234", "owner1234", false);
    testCheckEncrypted(ctx, "pdf encrypted R4 empty user password",
                       testMakeEncryptedPdf(4, "", "owner1234"), "",
                       "owner1234", true);
    testCheckEncrypted(ctx, "pdf encrypted R5 AES-256",
                       testMakeEncryptedPdf(5, "test1234", "owner1234"),
                       "test1234", "owner1234", false);
    testCheckEncrypted(ctx, "pdf encrypted R6 AES-256",
                       testMakeEncryptedPdf(6, "test1234", "owner1234"),
                       "test1234", "owner1234", false);
    // --- PDF image filters ---
    auto imagePdf = [](const std::string& imageDict,
                       const std::vector<uint8_t>& data,
                       const std::string& content) {
        return testPagePdf(
            content, "<< /XObject << /Im1 5 0 R >> >>",
            {TestPdf::streamObj(imageDict, data)});
    };
#ifdef STAR_SVG_PDF_HAVE_FFMPEG
    {
        DecodedImage red;
        red.w = 16;
        red.h = 16;
        for (int i = 0; i < 16 * 16; ++i)
            red.rgba.insert(red.rgba.end(), {255, 0, 0, 255});
        std::vector<uint8_t> jpeg;
        std::string encErr;
        if (!ffmpegEncodeImage(red, AV_CODEC_ID_MJPEG, jpeg, encErr)) {
            ctx.skip("pdf DCTDecode image", "mjpeg encode: " + encErr);
        } else {
            std::string bytes = imagePdf(
                "/Type /XObject /Subtype /Image /Width 16 /Height 16 "
                "/ColorSpace /DeviceRGB /BitsPerComponent 8 "
                "/Filter /DCTDecode",
                jpeg, "q 80 0 0 80 10 10 cm /Im1 Do Q");
            StarRasterImage img;
            bool ok = testRenderPdf(bytes, img);
            TestPixel center = testPixelAt(img, 50, 50);
            ctx.check(ok && center.r > 180 && center.g < 90,
                      "pdf DCTDecode image",
                      "center=" + testPixelStr(center) + " " + img.error);
        }
        std::vector<uint8_t> jp2;
        encErr.clear();
        if (!ffmpegEncodeImage(red, AV_CODEC_ID_JPEG2000, jp2, encErr)) {
            ctx.skip("pdf JPXDecode image", "jpeg2000 encode: " + encErr);
        } else {
            std::string bytes = imagePdf(
                "/Type /XObject /Subtype /Image /Width 16 /Height 16 "
                "/ColorSpace /DeviceRGB /BitsPerComponent 8 "
                "/Filter /JPXDecode",
                jp2, "q 80 0 0 80 10 10 cm /Im1 Do Q");
            StarRasterImage img;
            bool ok = testRenderPdf(bytes, img);
            TestPixel center = testPixelAt(img, 50, 50);
            ctx.check(ok && center.r > 160 && center.g < 110,
                      "pdf JPXDecode image",
                      "center=" + testPixelStr(center) + " " + img.error);
        }
    }
    {
        // CCITT Group4 raw strip for a 64x32 1-bit image (white, black
        // rectangle x=16..47 y=8..23), generated during development with
        // PIL/libtiff; embedded as test bytes, no asset file.
        std::vector<uint8_t> ccitt = testBytesFromHex(
            "26a0786ffffc82e37fffffffffffffff8ffff0010010");
        std::string bytes = imagePdf(
            "/Type /XObject /Subtype /Image /Width 64 /Height 32 "
            "/ColorSpace /DeviceGray /BitsPerComponent 1 "
            "/Filter /CCITTFaxDecode /DecodeParms << /K -1 /Columns 64 "
            "/Rows 32 /BlackIs1 false >>",
            ccitt, "q 64 0 0 32 18 34 cm /Im1 Do Q");
        StarRasterImage img;
        bool ok = testRenderPdf(bytes, img);
        TestPixel center = testPixelAt(img, 50, 50);
        TestPixel corner = testPixelAt(img, 20, 36);
        ctx.check(ok && center.r < 60 && corner.r > 200,
                  "pdf CCITTFaxDecode image",
                  "center=" + testPixelStr(center) +
                      " corner=" + testPixelStr(corner) + " " + img.error);
    }
#else
    ctx.skip("pdf DCTDecode image", "built without FFmpeg headers");
    ctx.skip("pdf JPXDecode image", "built without FFmpeg headers");
    ctx.skip("pdf CCITTFaxDecode image", "built without FFmpeg headers");
#endif
    {
        // JBIG2 fixtures hand-generated during development (MQ arithmetic
        // coding, validated pixel-exact against Poppler); embedded hex.
        // Generic region: 64x32, black rectangle x=16..47 y=8..23.
        std::vector<uint8_t> jbGeneric = testBytesFromHex(
            "00000001301f010000001300000040000000200000004800000048000000"
            "00000002271f010000002500000040000000200000000000000000000803"
            "fffdff02fefefea6f467d469110ea07fffac");
        std::string bytes = imagePdf(
            "/Type /XObject /Subtype /Image /Width 64 /Height 32 "
            "/ColorSpace /DeviceGray /BitsPerComponent 1 "
            "/Filter /JBIG2Decode",
            jbGeneric, "q 64 0 0 32 18 34 cm /Im1 Do Q");
        StarRasterImage img;
        bool ok = testRenderPdf(bytes, img);
        TestPixel center = testPixelAt(img, 50, 50);
        TestPixel corner = testPixelAt(img, 20, 36);
        ctx.check(ok && center.r < 60 && corner.r > 200,
                  "pdf JBIG2Decode generic region",
                  "center=" + testPixelStr(center) +
                      " corner=" + testPixelStr(corner) + " " + img.error);
        // Symbol dictionary in JBIG2Globals + text region: hollow box at
        // (10,10), X at (20,10), box at (14,22) in a 48x36 image.
        std::vector<uint8_t> jbGlobals = testBytesFromHex(
            "00000001001f0000000026000003fffdff02fefefe0000000200000002"
            "4a7a1b503f5f78639950514ab7bf0b0fb3ffffac");
        std::vector<uint8_t> jbText = testBytesFromHex(
            "00000002301f010000001300000030000000240000004800000048000000"
            "00000003073f01010000001f000000300000002400000000000000000000"
            "1000000003a0261ac3205fffac");
        bytes = testPagePdf(
            "q 48 0 0 36 26 32 cm /Im1 Do Q",
            "<< /XObject << /Im1 5 0 R >> >>",
            {TestPdf::streamObj(
                 "/Type /XObject /Subtype /Image /Width 48 /Height 36 "
                 "/ColorSpace /DeviceGray /BitsPerComponent 1 "
                 "/Filter /JBIG2Decode "
                 "/DecodeParms << /JBIG2Globals 6 0 R >>",
                 jbText),
             TestPdf::streamObj("", jbGlobals)});
        ok = testRenderPdf(bytes, img);
        TestPixel boxTop = testPixelAt(img, 39, 42);
        TestPixel boxHole = testPixelAt(img, 39, 45);
        TestPixel xCenter = testPixelAt(img, 49, 45);
        ctx.check(ok && boxTop.r < 60 && boxHole.r > 200 && xCenter.r < 60,
                  "pdf JBIG2Decode symbol/text region",
                  "boxTop=" + testPixelStr(boxTop) +
                      " boxHole=" + testPixelStr(boxHole) +
                      " xCenter=" + testPixelStr(xCenter) + " " + img.error);
        // Pattern dictionary + halftone region: 8x2 grid of 4x4 patterns
        // (empty, sparse, checker, full) in a 32x8 image.
        std::vector<uint8_t> jbHalf = testBytesFromHex(
            "00000001301f010000001300000020000000080000004800000048000000"
            "00000002101f00000000110004040000000357404492b82e0d3fffac"
            "00000003173f02010000002d000000200000000800000000000000000000"
            "000000080000000200000000000000000400000035174bee5fffac");
        bytes = imagePdf(
            "/Type /XObject /Subtype /Image /Width 32 /Height 8 "
            "/ColorSpace /DeviceGray /BitsPerComponent 1 "
            "/Filter /JBIG2Decode",
            jbHalf, "q 64 0 0 16 18 42 cm /Im1 Do Q");
        ok = testRenderPdf(bytes, img);
        TestPixel full = testPixelAt(img, 45, 45);
        TestPixel empty = testPixelAt(img, 20, 45);
        TestPixel sparseOn = testPixelAt(img, 27, 43);
        TestPixel sparseOff = testPixelAt(img, 29, 43);
        ctx.check(ok && full.r < 60 && empty.r > 200 && sparseOn.r < 60 &&
                      sparseOff.r > 200,
                  "pdf JBIG2Decode halftone region",
                  "full=" + testPixelStr(full) +
                      " empty=" + testPixelStr(empty) +
                      " sparseOn=" + testPixelStr(sparseOn) +
                      " sparseOff=" + testPixelStr(sparseOff) + " " +
                      img.error);
    }
    // --- PDF Type3 font ---
    {
        std::string charProc = TestPdf::streamObj(
            "", "1000 0 0 0 1000 1000 d1 1 0 0 rg 0 0 1000 1000 re f");
        std::string font =
            "<< /Type /Font /Subtype /Type3 /Name /F1 "
            "/FontBBox [0 0 1000 1000] "
            "/FontMatrix [0.001 0 0 0.001 0 0] "
            "/CharProcs << /A 6 0 R >> "
            "/Encoding << /Type /Encoding /Differences [65 /A] >> "
            "/FirstChar 65 /LastChar 65 /Widths [1000] "
            "/Resources << >> >>";
        std::string bytes = testPagePdf(
            "BT /F1 50 Tf 10 25 Td (A) Tj ET",
            "<< /Font << /F1 5 0 R >> >>", {font, charProc});
        StarRasterImage img;
        bool ok = testRenderPdf(bytes, img);
        TestPixel center = testPixelAt(img, 35, 50);
        TestPixel outside = testPixelAt(img, 85, 50);
        ctx.check(ok && center.r > 200 && outside.r > 240,
                  "pdf Type3 font CharProc",
                  "center=" + testPixelStr(center) +
                      " outside=" + testPixelStr(outside) + " " + img.error);
    }
    // --- PDF tiling + shading patterns, mesh shading, soft mask ---
    {
        std::string pattern = TestPdf::streamObj(
            "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 "
            "/BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>",
            "1 0 0 rg 0 0 10 20 re f 0 0 1 rg 10 0 10 20 re f");
        std::string bytes = testPagePdf(
            "/Pattern cs /P1 scn 0 0 100 100 re f",
            "<< /Pattern << /P1 5 0 R >> >>", {pattern});
        StarRasterImage img;
        bool ok = testRenderPdf(bytes, img);
        TestPixel a = testPixelAt(img, 5, 50);
        TestPixel b = testPixelAt(img, 15, 50);
        TestPixel c = testPixelAt(img, 25, 50);
        ctx.check(ok && a.r > 200 && b.b > 200 && c.r > 200,
                  "pdf tiling pattern",
                  "a=" + testPixelStr(a) + " b=" + testPixelStr(b) +
                      " c=" + testPixelStr(c) + " " + img.error);
    }
    {
        std::string pattern =
            "<< /Type /Pattern /PatternType 2 /Shading "
            "<< /ShadingType 2 /ColorSpace /DeviceRGB "
            "/Coords [0 0 100 0] /Domain [0 1] /Extend [true true] "
            "/Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] "
            "/C1 [0 0 1] /N 1 >> >> >>";
        std::string bytes = testPagePdf(
            "/Pattern cs /P1 scn 0 0 100 100 re f",
            "<< /Pattern << /P1 5 0 R >> >>", {pattern});
        StarRasterImage img;
        bool ok = testRenderPdf(bytes, img);
        TestPixel left = testPixelAt(img, 8, 50);
        TestPixel right = testPixelAt(img, 92, 50);
        ctx.check(ok && left.r > 180 && left.b < 90 && right.b > 180 &&
                      right.r < 90,
                  "pdf shading pattern axial",
                  "left=" + testPixelStr(left) +
                      " right=" + testPixelStr(right) + " " + img.error);
    }
    {
        std::string pattern =
            "<< /Type /Pattern /PatternType 2 /Shading "
            "<< /ShadingType 2 /ColorSpace /DeviceRGB "
            "/Coords [0 0 100 0] /Domain [0 1] /Extend [true true] "
            "/Function << /FunctionType 3 /Domain [0 1] "
            "/Functions [<< /FunctionType 2 /Domain [0 1] /C0 [1 0 0] "
            "/C1 [0 1 0] /N 1 >> << /FunctionType 2 /Domain [0 1] "
            "/C0 [0 1 0] /C1 [0 0 1] /N 1 >>] /Bounds [0.5] "
            "/Encode [0 1 0 1] >> >> >>";
        std::string bytes = testPagePdf(
            "/Pattern cs /P1 scn 0 0 100 100 re f",
            "<< /Pattern << /P1 5 0 R >> >>", {pattern});
        StarRasterImage img;
        bool ok = testRenderPdf(bytes, img);
        TestPixel center = testPixelAt(img, 50, 50);
        ctx.check(ok && center.g > 180 && center.r < 90 && center.b < 90,
                  "pdf stitching function shading",
                  "center=" + testPixelStr(center) + " " + img.error);
    }
    {
        std::vector<uint8_t> data;
        int bitPos = 0;
        auto writeBits = [&](uint32_t value, int bits) {
            for (int i = bits - 1; i >= 0; --i) {
                size_t bytePos = (size_t)bitPos / 8;
                if (bytePos >= data.size()) data.push_back(0);
                if ((value >> i) & 1)
                    data[bytePos] |= (uint8_t)(1 << (7 - bitPos % 8));
                ++bitPos;
            }
        };
        auto vertex = [&](double x, double y, int r, int g, int b) {
            writeBits(0, 8);
            writeBits((uint32_t)std::lround(x / 100 * 65535), 16);
            writeBits((uint32_t)std::lround(y / 100 * 65535), 16);
            writeBits((uint32_t)r, 8);
            writeBits((uint32_t)g, 8);
            writeBits((uint32_t)b, 8);
        };
        vertex(10, 10, 255, 0, 0);
        vertex(90, 10, 0, 255, 0);
        vertex(50, 90, 0, 0, 255);
        std::string shading = TestPdf::streamObj(
            "/ShadingType 4 /ColorSpace /DeviceRGB /BitsPerFlag 8 "
            "/BitsPerCoordinate 16 /BitsPerComponent 8 "
            "/Decode [0 100 0 100 0 1 0 1 0 1]",
            data);
        std::string bytes = testPagePdf(
            "/Sh1 sh", "<< /Shading << /Sh1 5 0 R >> >>", {shading});
        StarRasterImage img;
        bool ok = testRenderPdf(bytes, img);
        TestPixel center = testPixelAt(img, 50, 50);
        ctx.check(ok && center.r > 25 && center.g > 25 && center.b > 60 &&
                      center.r < 200,
                  "pdf mesh shading type4",
                  "center=" + testPixelStr(center) + " " + img.error);
    }
    {
        std::string form = TestPdf::streamObj(
            "/Type /XObject /Subtype /Form /BBox [0 0 100 100] "
            "/Group << /S /Transparency /CS /DeviceGray >> "
            "/Resources << >>",
            "1 g 0 0 50 100 re f");
        std::string bytes = testPagePdf(
            "q /GS1 gs 1 0 0 rg 0 0 100 100 re f Q",
            "<< /ExtGState << /GS1 << /Type /ExtGState /SMask "
            "<< /S /Luminosity /G 5 0 R >> >> >> >>",
            {form});
        StarRasterImage img;
        bool ok = testRenderPdf(bytes, img);
        TestPixel left = testPixelAt(img, 25, 50);
        TestPixel right = testPixelAt(img, 75, 50);
        ctx.check(ok && left.r > 200 && right.r > 240 && right.g > 240,
                  "pdf ExtGState soft mask",
                  "left=" + testPixelStr(left) +
                      " right=" + testPixelStr(right) + " " + img.error);
    }
    // --- real font rendering + shaping ---
    std::shared_ptr<starfont::Font> font = starfont::findAnyFont();
    if (!font) {
        ctx.skip("real-font text render",
                 "no system font found in search dirs");
        ctx.skip("font shaping hebrew rtl", "no system font found");
    } else {
        std::string family = font->familyName();
        std::string safeFamily;
        for (char c : family)
            safeFamily += (std::isalnum((unsigned char)c) || c == ' ' ||
                           c == '-')
                              ? c
                              : ' ';
        StarRasterImage img;
        bool ok = testRenderSvg(
            testSvgWrap("<text x='5' y='65' font-family='" + safeFamily +
                        "' font-size='48' fill='#000000'>Ag</text>"),
            img);
        int realInk = testInkCount(img);
        // Stroke-font rendering of the same text for coverage comparison.
        Canvas strokeCanvas;
        strokeCanvas.init(100, 100, false);
        Paint black;
        black.kind = PaintSpec::Solid;
        black.color = Color{0, 0, 0, 1};
        double unit = 48.0 / 7.0;
        Mat mat = matMul(matScale(strokeCanvas.SS, strokeCanvas.SS),
                         matMul(matTranslate(5, 65), matScale(unit, -unit)));
        drawText(strokeCanvas, "Ag", mat, black,
                 0.55 * unit * strokeCanvas.SS, 1.0);
        StarRasterImage strokeImg;
        strokeCanvas.finish(strokeImg);
        int strokeInk = testInkCount(strokeImg);
        ctx.check(ok && realInk > 100 && strokeInk > 0 &&
                      std::abs(realInk - strokeInk) >
                          std::max(30, std::min(realInk, strokeInk) / 5),
                  "real-font text render vs stroke font",
                  "family='" + family + "' path='" + font->sourcePath() +
                      "' upem=" + std::to_string(font->unitsPerEm()) +
                      " glyphs=" + std::to_string(font->numGlyphs()) +
                      " realInk=" + std::to_string(realInk) +
                      " strokeInk=" + std::to_string(strokeInk) + " " +
                      img.error);
        struct CountSink : starfont::OutlineSink {
            int moves = 0, lines = 0, curves = 0;
            double minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
            void track(double x, double y) {
                minX = std::min(minX, x); maxX = std::max(maxX, x);
                minY = std::min(minY, y); maxY = std::max(maxY, y);
            }
            void moveTo(double x, double y) override { ++moves; track(x, y); }
            void lineTo(double x, double y) override { ++lines; track(x, y); }
            void quadTo(double cx, double cy, double x, double y) override {
                ++curves; track(cx, cy); track(x, y);
            }
            void cubicTo(double a, double b, double c, double d, double x,
                         double y) override {
                ++curves; track(a, b); track(c, d); track(x, y);
            }
            void closePath() override {}
        };
        CountSink sink;
        uint32_t gidA = font->glyphId('A');
        bool outlineOk = gidA != 0 && font->outline(gidA, sink);
        ctx.check(outlineOk && sink.moves >= 1 &&
                      sink.lines + sink.curves >= 3 && sink.maxX > sink.minX,
                  "font glyph outline",
                  "gidA=" + std::to_string(gidA) +
                      " moves=" + std::to_string(sink.moves) +
                      " lines=" + std::to_string(sink.lines) +
                      " curves=" + std::to_string(sink.curves));
        // @font-face with the system font file as a data URI (read at test
        // time; nothing is embedded in the binary).
        {
            std::vector<uint8_t> fontBytes;
            if (std::FILE* f = std::fopen(font->sourcePath().c_str(), "rb")) {
                uint8_t buf[65536];
                size_t got;
                while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0 &&
                       fontBytes.size() < (4u << 20))
                    fontBytes.insert(fontBytes.end(), buf, buf + got);
                std::fclose(f);
            }
            if (fontBytes.empty() || fontBytes.size() >= (4u << 20)) {
                ctx.skip("svg @font-face data-uri",
                         "system font file not readable or too large");
            } else {
                std::string uri = "data:font/ttf;base64," +
                                  base64Encode(fontBytes.data(),
                                               fontBytes.size());
                StarRasterImage faceImg;
                bool faceOk = testRenderSvg(
                    testSvgWrap(
                        "<style>@font-face { font-family: 'StarTestFace'; "
                        "src: url(" + uri + "); }</style>"
                        "<text x='5' y='65' font-family='StarTestFace' "
                        "font-size='48' fill='#000000'>Ag</text>"),
                    faceImg);
                ctx.check(faceOk && testInkCount(faceImg) > 100,
                          "svg @font-face data-uri",
                          "ink=" + std::to_string(testInkCount(faceImg)) +
                              " " + faceImg.error);
            }
        }
        // Hebrew RTL visual ordering (logical alef-bet-gimel displays
        // gimel-bet-alef left to right).
        std::vector<uint32_t> hebrew = {0x05D0, 0x05D1, 0x05D2};
        std::vector<uint32_t> visual = starfont::bidiVisualOrder(hebrew);
        auto shaped = starfont::shape(*font, hebrew);
        bool shapedOrder = shaped.size() == 3 &&
                           shaped[0].codepoint == 0x05D2 &&
                           shaped[1].codepoint == 0x05D1 &&
                           shaped[2].codepoint == 0x05D0;
        ctx.check(visual == std::vector<uint32_t>({0x05D2, 0x05D1, 0x05D0}) &&
                      shapedOrder,
                  "font shaping hebrew rtl",
                  "visualSize=" + std::to_string(visual.size()) +
                      " shaped=" + std::to_string(shaped.size()));
        // Arabic joining: three beh in logical order display final,
        // medial, initial left to right.
        auto arabic = starfont::shape(
            *font, std::vector<uint32_t>({0x0628, 0x0628, 0x0628}));
        ctx.check(arabic.size() == 3 && arabic[0].joinForm == 3 &&
                      arabic[1].joinForm == 2 && arabic[2].joinForm == 1,
                  "font shaping arabic joining forms",
                  arabic.size() == 3
                      ? "forms=" + std::to_string(arabic[0].joinForm) + "," +
                            std::to_string(arabic[1].joinForm) + "," +
                            std::to_string(arabic[2].joinForm)
                      : "glyphs=" + std::to_string(arabic.size()));
        // Combining mark: zero advance.
        auto combining = starfont::shape(
            *font, std::vector<uint32_t>({'e', 0x0301}));
        ctx.check(combining.size() == 2 && combining[0].xAdvance > 0 &&
                      combining[1].xAdvance == 0,
                  "font shaping combining mark",
                  "glyphs=" + std::to_string(combining.size()));
        // Kerning / ligature when the system font provides them.
        double kern = font->kern(font->glyphId('A'), font->glyphId('V'));
        if (kern != 0)
            ctx.check(kern < 0, "font kern AV",
                      "kern=" + std::to_string((int)kern));
        else
            ctx.skip("font kern AV", "system font has no AV kern pair");
        auto ligature = starfont::shapeUtf8(*font, "fi");
        if (ligature.size() == 1)
            ctx.check(true, "font GSUB liga fi",
                      "gid=" + std::to_string(ligature[0].gid));
        else
            ctx.skip("font GSUB liga fi",
                     "system font has no fi ligature");
    }
    // --- COLR/CPAL + sbix color font, synthesized in-test ---
    // Glyphs: 1='A' COLR base (red left half, blue right half, foreground
    // bottom strip), 2/3/4 = layer rects, 5='B' sbix magenta PNG strike.
    // upem=1000, every advance 1000, glyph box 1000x700.
    {
        auto put16 = [](std::vector<uint8_t>& v, uint32_t x) {
            v.push_back((uint8_t)(x >> 8));
            v.push_back((uint8_t)x);
        };
        auto put32 = [&](std::vector<uint8_t>& v, uint32_t x) {
            put16(v, x >> 16);
            put16(v, x);
        };
        auto rectGlyph = [&](int x0, int y0, int x1, int y1) {
            std::vector<uint8_t> g;
            put16(g, 1);  // one contour
            put16(g, (uint32_t)(int16_t)x0);
            put16(g, (uint32_t)(int16_t)y0);
            put16(g, (uint32_t)(int16_t)x1);
            put16(g, (uint32_t)(int16_t)y1);
            put16(g, 3);  // endPtsOfContours
            put16(g, 0);  // instruction length
            for (int i = 0; i < 4; ++i) g.push_back(1);  // on-curve, int16 deltas
            const int xs[4] = {x0, x1, x1, x0};
            const int ys[4] = {y0, y0, y1, y1};
            int px = 0, py = 0;
            for (int x : xs) { put16(g, (uint32_t)(int16_t)(x - px)); px = x; }
            for (int y : ys) { put16(g, (uint32_t)(int16_t)(y - py)); py = y; }
            if (g.size() % 2) g.push_back(0);
            return g;
        };
        std::vector<std::vector<uint8_t>> glyphs(6);
        glyphs[2] = rectGlyph(0, 0, 500, 700);
        glyphs[3] = rectGlyph(500, 0, 1000, 700);
        glyphs[4] = rectGlyph(0, 0, 1000, 200);
        std::vector<uint8_t> glyf, loca;
        for (const auto& g : glyphs) {
            put32(loca, (uint32_t)glyf.size());
            glyf.insert(glyf.end(), g.begin(), g.end());
        }
        put32(loca, (uint32_t)glyf.size());
        std::vector<uint8_t> head(54, 0), hhea(36, 0), maxp(32, 0), hmtx;
        head[18] = 1000 >> 8; head[19] = 1000 & 0xFF;  // unitsPerEm
        head[51] = 1;                                   // indexToLocFormat=long
        hhea[4] = 800 >> 8; hhea[5] = 800 & 0xFF;
        hhea[6] = 0xFF; hhea[7] = 0x38;                 // descent -200
        hhea[35] = 6;                                   // numHMetrics
        maxp[1] = 1;                                    // version 1.0
        maxp[5] = 6;                                    // numGlyphs
        for (int i = 0; i < 6; ++i) { put16(hmtx, 1000); put16(hmtx, 0); }
        // cmap format 4: 'A'->1, 'B'->5, terminator segment.
        std::vector<uint8_t> cmap;
        put16(cmap, 0); put16(cmap, 1);                 // version, numTables
        put16(cmap, 3); put16(cmap, 1); put32(cmap, 12);
        std::vector<uint8_t> sub;
        put16(sub, 4); put16(sub, 40); put16(sub, 0);   // format, length, lang
        put16(sub, 6); put16(sub, 4); put16(sub, 1); put16(sub, 0);
        put16(sub, 0x41); put16(sub, 0x42); put16(sub, 0xFFFF);  // endCodes
        put16(sub, 0);                                           // reservedPad
        put16(sub, 0x41); put16(sub, 0x42); put16(sub, 0xFFFF);  // startCodes
        put16(sub, (uint32_t)(int16_t)(1 - 0x41));               // idDeltas
        put16(sub, (uint32_t)(int16_t)(5 - 0x42));
        put16(sub, 1);
        put16(sub, 0); put16(sub, 0); put16(sub, 0);             // idRangeOffsets
        cmap.insert(cmap.end(), sub.begin(), sub.end());
        // name: family/full "StarTestColor" (platform 3,1, lang 0x409)
        std::vector<uint8_t> name;
        const char* family = "StarTestColor";
        int familyLen = (int)std::strlen(family) * 2;
        put16(name, 0); put16(name, 2); put16(name, 6 + 24);
        for (int id : {1, 4}) {
            put16(name, 3); put16(name, 1); put16(name, 0x409);
            put16(name, (uint32_t)id); put16(name, (uint32_t)familyLen);
            put16(name, 0);
        }
        for (const char* p = family; *p; ++p) put16(name, (uint8_t)*p);
        // COLR v0 + CPAL (red, blue; third layer = foreground)
        std::vector<uint8_t> colr, cpal;
        put16(colr, 0); put16(colr, 1); put32(colr, 14); put32(colr, 20);
        put16(colr, 3);
        put16(colr, 1); put16(colr, 0); put16(colr, 3);          // base 'A'
        put16(colr, 2); put16(colr, 0);                          // red
        put16(colr, 3); put16(colr, 1);                          // blue
        put16(colr, 4); put16(colr, 0xFFFF);                     // foreground
        put16(cpal, 0); put16(cpal, 2); put16(cpal, 1); put16(cpal, 2);
        put32(cpal, 14); put16(cpal, 0);
        cpal.insert(cpal.end(), {0, 0, 255, 255});               // BGRA red
        cpal.insert(cpal.end(), {255, 0, 0, 255});               // BGRA blue
        // sbix: one strike, ppem=10, glyph 5 = 10x7 magenta PNG.
        std::vector<uint8_t> magenta;
        for (int i = 0; i < 10 * 7; ++i)
            magenta.insert(magenta.end(), {255, 0, 255, 255});
        std::vector<uint8_t> png = testPngEncode(10, 7, magenta);
        std::vector<uint8_t> sbix;
        put16(sbix, 1); put16(sbix, 0); put32(sbix, 1); put32(sbix, 12);
        put16(sbix, 10); put16(sbix, 72);                        // ppem, ppi
        uint32_t glyphDataAt = 4 + 7 * 4;                        // rel. to strike
        for (int i = 0; i < 6; ++i) put32(sbix, glyphDataAt);
        put32(sbix, glyphDataAt + 8 + (uint32_t)png.size());
        put16(sbix, 0); put16(sbix, 0);                          // origin x/y
        sbix.insert(sbix.end(), {'p', 'n', 'g', ' '});
        sbix.insert(sbix.end(), png.begin(), png.end());
        // Assemble SFNT.
        struct TableDef { const char* tag; const std::vector<uint8_t>* data; };
        std::vector<TableDef> tables = {
            {"COLR", &colr}, {"CPAL", &cpal}, {"cmap", &cmap},
            {"glyf", &glyf}, {"head", &head}, {"hhea", &hhea},
            {"hmtx", &hmtx}, {"loca", &loca}, {"maxp", &maxp},
            {"name", &name}, {"sbix", &sbix}};
        std::vector<uint8_t> ttf;
        put32(ttf, 0x00010000);
        put16(ttf, (uint32_t)tables.size());
        put16(ttf, 0); put16(ttf, 0); put16(ttf, 0);
        size_t dirAt = ttf.size();
        ttf.resize(dirAt + tables.size() * 16, 0);
        for (size_t i = 0; i < tables.size(); ++i) {
            while (ttf.size() % 4) ttf.push_back(0);
            size_t off = ttf.size();
            ttf.insert(ttf.end(), tables[i].data->begin(),
                       tables[i].data->end());
            size_t rec = dirAt + i * 16;
            std::memcpy(&ttf[rec], tables[i].tag, 4);
            for (int k = 0; k < 4; ++k) {
                ttf[rec + 8 + k] = (uint8_t)(off >> (24 - 8 * k));
                ttf[rec + 12 + k] =
                    (uint8_t)(tables[i].data->size() >> (24 - 8 * k));
            }
        }
        starfont::Font colorFont;
        bool loaded = colorFont.loadFromMemory(ttf.data(), ttf.size());
        std::vector<starfont::ColorLayer> layers;
        bool layersOk = loaded && colorFont.hasColorLayers() &&
                        colorFont.colorLayers(colorFont.glyphId('A'), layers) &&
                        layers.size() == 3 && layers[0].color.r == 255 &&
                        layers[1].color.b == 255 && layers[2].useForeground;
        starfont::BitmapGlyph bm;
        bool bitmapOk = loaded && colorFont.hasBitmapGlyphs() &&
                        colorFont.bitmapGlyph(colorFont.glyphId('B'), 40, bm) &&
                        bm.width == 10 && bm.height == 7 && bm.ppem == 10 &&
                        bm.rgba.size() >= 4 && bm.rgba[0] == 255 &&
                        bm.rgba[1] == 0 && bm.rgba[2] == 255;
        ctx.check(layersOk && bitmapOk, "font COLR/CPAL + sbix decode",
                  "loaded=" + std::to_string(loaded) +
                      " layers=" + std::to_string(layers.size()) +
                      " bitmap=" + std::to_string(bm.width) + "x" +
                      std::to_string(bm.height));
        // WOFF wrap (stored tables) of the same font.
        {
            std::vector<uint8_t> woff;
            put32(woff, 0x774F4646);  // 'wOFF'
            put32(woff, 0x00010000);  // flavor
            put32(woff, 0);           // length, patched below
            put16(woff, (uint32_t)tables.size());
            put16(woff, 0);           // reserved
            put32(woff, (uint32_t)ttf.size());  // totalSfntSize
            put16(woff, 1); put16(woff, 0);     // major/minor version
            put32(woff, 0); put32(woff, 0); put32(woff, 0);  // meta
            put32(woff, 0); put32(woff, 0);                  // priv
            size_t wdirAt = woff.size();
            woff.resize(wdirAt + tables.size() * 20, 0);
            for (size_t i = 0; i < tables.size(); ++i) {
                while (woff.size() % 4) woff.push_back(0);
                size_t off = woff.size();
                woff.insert(woff.end(), tables[i].data->begin(),
                            tables[i].data->end());
                size_t rec = wdirAt + i * 20;
                std::memcpy(&woff[rec], tables[i].tag, 4);
                uint32_t vals[4] = {(uint32_t)off,
                                    (uint32_t)tables[i].data->size(),
                                    (uint32_t)tables[i].data->size(), 0};
                for (int f = 0; f < 4; ++f)
                    for (int k = 0; k < 4; ++k)
                        woff[rec + 4 + f * 4 + k] =
                            (uint8_t)(vals[f] >> (24 - 8 * k));
            }
            for (int k = 0; k < 4; ++k)
                woff[8 + k] = (uint8_t)(woff.size() >> (24 - 8 * k));
            starfont::Font woffFont;
            std::vector<starfont::ColorLayer> woffLayers;
            bool woffOk = woffFont.loadFromMemory(woff.data(), woff.size()) &&
                          woffFont.container() == "woff" &&
                          woffFont.colorLayers(woffFont.glyphId('A'),
                                               woffLayers) &&
                          woffLayers.size() == 3;
            ctx.check(woffOk, "font WOFF container (stored tables)",
                      "container=" + woffFont.container());
        }
        if (starfont::woff2BrotliAvailable())
            ctx.check(true, "font WOFF2 brotli decoder available",
                      "brotlidec loaded");
        else
            ctx.skip("font WOFF2 brotli decoder available",
                     "no brotlidec.dll beside exe / STARPLAYER_BROTLI_DLL");
        // Render through SVG, PDF (embedded FontFile2) and EPS. 'A' at
        // x=5 (40px em: red 5-25, blue 25-45, green foreground strip at
        // the bottom), 'B' bitmap at x=55 (magenta 55-95).
        starfont::registerFontData("StarTestColor", ttf.data(), ttf.size());
        auto colorPixelsOk = [&](const StarRasterImage& img, int baseY) {
            // baseY = image row of the baseline; glyph top is 28px above.
            TestPixel red = testPixelAt(img, 15, baseY - 20);
            TestPixel blue = testPixelAt(img, 35, baseY - 20);
            TestPixel fg = testPixelAt(img, 15, baseY - 4);
            TestPixel mag = testPixelAt(img, 75, baseY - 14);
            return red.r > 200 && red.g < 80 && red.b < 80 && blue.b > 200 &&
                   blue.r < 80 && fg.g > 150 && fg.r < 80 && fg.b < 80 &&
                   mag.r > 200 && mag.b > 200 && mag.g < 80;
        };
        auto colorDetail = [&](const StarRasterImage& img, int baseY) {
            return "red=" + testPixelStr(testPixelAt(img, 15, baseY - 20)) +
                   " blue=" + testPixelStr(testPixelAt(img, 35, baseY - 20)) +
                   " fg=" + testPixelStr(testPixelAt(img, 15, baseY - 4)) +
                   " bitmap=" + testPixelStr(testPixelAt(img, 75, baseY - 14)) +
                   " " + img.error;
        };
        {
            StarRasterImage img;
            bool ok = testRenderSvg(
                testSvgWrap(
                    "<text x='5' y='90' font-family='StarTestColor' "
                    "font-size='40' fill='#00ff00'>A</text>"
                    "<text x='55' y='90' font-family='StarTestColor' "
                    "font-size='40' fill='#00ff00'>B</text>"),
                img);
            ctx.check(ok && colorPixelsOk(img, 90),
                      "svg COLR + sbix color text", colorDetail(img, 90));
        }
        {
            // testPagePdf: 1 catalog, 2 pages, 3 page, 4 content,
            // extras from 5: font, descriptor, font file.
            std::string pdf = testPagePdf(
                "BT /F1 40 Tf 0 1 0 rg 5 10 Td (A) Tj ET "
                "BT /F1 40 Tf 0 1 0 rg 55 10 Td (B) Tj ET",
                "<< /Font << /F1 5 0 R >> >>",
                {"<< /Type /Font /Subtype /TrueType "
                 "/BaseFont /StarTestColor /Encoding /WinAnsiEncoding "
                 "/FirstChar 65 /LastChar 66 /Widths [1000 1000] "
                 "/FontDescriptor 6 0 R >>",
                 "<< /Type /FontDescriptor /FontName /StarTestColor "
                 "/Flags 4 /FontBBox [0 0 1000 700] /Ascent 800 "
                 "/Descent -200 /CapHeight 700 /StemV 80 "
                 "/FontFile2 7 0 R >>",
                 TestPdf::streamObj(
                     "/Length1 " + std::to_string(ttf.size()), ttf)});
            StarRasterImage img;
            bool ok = testRenderPdf(pdf, img);
            ctx.check(ok && colorPixelsOk(img, 90),
                      "pdf COLR + sbix color text (embedded font)",
                      colorDetail(img, 90));
        }
        {
            std::string eps =
                "%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 100 100\n"
                "/StarTestColor findfont 40 scalefont setfont\n"
                "0 1 0 setrgbcolor\n"
                "5 10 moveto (A) show\n"
                "55 10 moveto (B) show\n"
                "showpage\n%%EOF\n";
            StarRasterImage img;
            bool ok = StarRenderEps((const uint8_t*)eps.data(), eps.size(),
                                    100, 100, img);
            ctx.check(ok && colorPixelsOk(img, 90),
                      "eps COLR + sbix color text", colorDetail(img, 90));
        }
    }
    // --- bare CFF (Type1C) generated in-test ---
    {
        // Minimal CFF: .notdef + 'A' triangle, charset SID 34 = "A".
        std::vector<uint8_t> cff = {1, 0, 4, 1};  // header
        // Name INDEX "Test"
        cff.insert(cff.end(), {0, 1, 1, 1, 5, 'T', 'e', 's', 't'});
        // TopDict INDEX: charset @37, CharStrings @40, CharstringType 2.
        auto int32Operand = [&](std::vector<uint8_t>& out, int32_t v) {
            out.push_back(29);
            for (int i = 3; i >= 0; --i) out.push_back((uint8_t)(v >> (8 * i)));
        };
        std::vector<uint8_t> topDict;
        int32Operand(topDict, 37);
        topDict.push_back(15);  // charset
        int32Operand(topDict, 40);
        topDict.push_back(17);  // CharStrings
        topDict.push_back(141); // integer 2
        topDict.push_back(12);
        topDict.push_back(6);   // CharstringType
        cff.insert(cff.end(), {0, 1, 1, 1,
                               (uint8_t)(1 + topDict.size())});
        cff.insert(cff.end(), topDict.begin(), topDict.end());
        cff.insert(cff.end(), {0, 0});  // String INDEX (empty)
        cff.insert(cff.end(), {0, 0});  // GlobalSubr INDEX (empty)
        // Charset format 0 at offset 37: one SID (34 = "A").
        cff.insert(cff.end(), {0, 0, 34});
        // CharStrings INDEX at offset 40: .notdef = endchar; A = triangle.
        std::vector<uint8_t> glyphA = {189, 139, 21,        // 50 0 rmoveto
                                       248, 136, 139, 5,    // 500 0 rlineto
                                       251, 142, 249, 80, 5,// -250 700 rlineto
                                       14};                 // endchar
        cff.insert(cff.end(), {0, 2, 1, 1, 2,
                               (uint8_t)(2 + glyphA.size()), 14});
        cff.insert(cff.end(), glyphA.begin(), glyphA.end());
        starfont::Font cffFont;
        bool loaded = cffFont.loadFromMemory(cff.data(), cff.size());
        struct CountSink : starfont::OutlineSink {
            int moves = 0, lines = 0;
            void moveTo(double, double) override { ++moves; }
            void lineTo(double, double) override { ++lines; }
            void quadTo(double, double, double, double) override {}
            void cubicTo(double, double, double, double, double,
                         double) override {}
            void closePath() override {}
        };
        CountSink sink;
        uint32_t gid = loaded ? cffFont.glyphIdByName("A") : 0;
        bool outlineOk = gid != 0 && cffFont.outline(gid, sink);
        ctx.check(loaded && cffFont.isCff() && cffFont.numGlyphs() == 2 &&
                      gid == 1 && outlineOk && sink.moves >= 1 &&
                      sink.lines >= 2,
                  "font bare CFF Type2 charstring",
                  "loaded=" + std::to_string(loaded) +
                      " glyphs=" + std::to_string(cffFont.numGlyphs()) +
                      " gidA=" + std::to_string(gid) +
                      " moves=" + std::to_string(sink.moves) +
                      " lines=" + std::to_string(sink.lines));
    }
    {
        std::lock_guard<std::mutex> lock(g_pdfPasswordMutex);
        g_pdfPassword = savedPassword;
        g_pdfPasswordSet = savedPasswordSet;
    }
    ctx.line("SUMMARY", "starplayer 3.2.0 self-test",
             "pass=" + std::to_string(ctx.passed) +
                 " fail=" + std::to_string(ctx.failed) +
                 " skip=" + std::to_string(ctx.skipped));
    return ctx.failed == 0;
}

}  // namespace

// ---------------------------------------------------------------- public API
bool StarIsSvgz(const uint8_t* d, size_t n) {
    return d && n >= 3 && d[0] == 0x1F && d[1] == 0x8B && d[2] == 8;
}
bool StarIsSvg(const uint8_t* d, size_t n) {
    if (!d || n == 0) return false;
    size_t scan = std::min(n, (size_t)4096);
    std::string head((const char*)d, scan);
    size_t lt = head.find('<');
    if (lt == std::string::npos) return false;
    // <svg ...> anywhere in the head (after XML prolog / comments / doctype)
    std::string low = lowerStr(head);
    size_t p = 0;
    while ((p = low.find("<svg", p)) != std::string::npos) {
        size_t after = p + 4;
        if (after >= low.size() || std::isspace((unsigned char)low[after]) ||
            low[after] == '>' || low[after] == '/')
            return true;
        p = after;
    }
    return false;
}
bool StarIsPdf(const uint8_t* d, size_t n) {
    if (!d) return false;
    size_t scan = std::min(n, (size_t)1024);
    for (size_t i = 0; i + 5 <= scan; ++i)
        if (std::memcmp(d + i, "%PDF-", 5) == 0) return true;
    return false;
}
int StarPdfPageCount(const uint8_t* d, size_t n, std::string& err) {
    err.clear();
    if (!d || n == 0) { err = "PDF: empty input"; return -1; }
    PdfDoc doc;
    if (!loadPdf(d, n, doc)) { err = doc.error; return -1; }
    std::vector<PdfPage> pages;
    if (!pdfPages(doc, pages, err)) return -1;
    return (int)pages.size();
}
bool StarRenderSvg(const uint8_t* d, size_t n, int reqW, int reqH, StarRasterImage& out) {
    out = StarRasterImage();
    if (!d || n == 0) { out.error = "SVG: empty input"; return false; }
    if (StarIsSvgz(d, n)) {
        std::vector<uint8_t> inflated;
        if (!inflateGzip(d, n, inflated)) {
            out.error = "SVGZ: gzip decompression failed";
            return false;
        }
        return renderSvgBytes(inflated.data(), inflated.size(), reqW, reqH, out);
    }
    return renderSvgBytes(d, n, reqW, reqH, out);
}
bool StarRenderPdfPage(const uint8_t* d, size_t n, int page, int reqW, int reqH,
                       StarRasterImage& out) {
    out = StarRasterImage();
    if (!d || n == 0) { out.error = "PDF: empty input"; return false; }
    PdfDoc doc;
    if (!loadPdf(d, n, doc)) { out.error = doc.error; return false; }
    std::vector<PdfPage> pages;
    std::string err;
    if (!pdfPages(doc, pages, err)) { out.error = err; return false; }
    if (page < 0 || page >= (int)pages.size()) {
        out.error = "PDF: page index out of range";
        return false;
    }
    return renderPdfPageInternal(doc, pages[page], reqW, reqH, out);
}
bool StarRenderEps(const uint8_t* d, size_t n, int reqW, int reqH, StarRasterImage& out) {
    out = StarRasterImage();
    if (!d || n == 0) { out.error = "EPS: empty input"; return false; }
    return renderEpsBytes(d, n, reqW, reqH, out);
}

void StarSvgPdfSetPassword(const wchar_t* password) {
    std::lock_guard<std::mutex> lock(g_pdfPasswordMutex);
    if (!password || !*password) {
        g_pdfPassword.clear();
        g_pdfPasswordSet = false;
        return;
    }
    // Decode to codepoints (UTF-16 surrogate pairs on Windows, UTF-32
    // wchar_t elsewhere).
    std::vector<uint32_t> cps;
    for (const wchar_t* p = password; *p; ++p) {
        uint32_t cp = (uint32_t)*p;
        if (cp >= 0xD800 && cp <= 0xDBFF && p[1] >= 0xDC00 && p[1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + ((uint32_t)p[1] - 0xDC00);
            ++p;
        }
        cps.push_back(cp);
    }
    bool latin1 = true;
    for (uint32_t cp : cps)
        if (cp >= 256) latin1 = false;
    g_pdfPassword.clear();
    if (latin1) {
        // R<=4 passwords are byte strings; Latin-1 preserves them exactly.
        for (uint32_t cp : cps) g_pdfPassword += (char)cp;
    } else {
        for (uint32_t cp : cps) {
            if (cp < 0x80) {
                g_pdfPassword += (char)cp;
            } else if (cp < 0x800) {
                g_pdfPassword += (char)(0xC0 | (cp >> 6));
                g_pdfPassword += (char)(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                g_pdfPassword += (char)(0xE0 | (cp >> 12));
                g_pdfPassword += (char)(0x80 | ((cp >> 6) & 0x3F));
                g_pdfPassword += (char)(0x80 | (cp & 0x3F));
            } else {
                g_pdfPassword += (char)(0xF0 | (cp >> 18));
                g_pdfPassword += (char)(0x80 | ((cp >> 12) & 0x3F));
                g_pdfPassword += (char)(0x80 | ((cp >> 6) & 0x3F));
                g_pdfPassword += (char)(0x80 | (cp & 0x3F));
            }
        }
    }
    g_pdfPasswordSet = true;
}
bool StarSvgPdf29SelfTest(std::wstring& report) {
    return starSvgPdf29SelfTestInternal(report);
}
