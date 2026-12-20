// WicSvgPdf.cpp - dependency-free SVG/SVGZ/PDF/EPS rasterizer.
// Pure C++17: own DEFLATE inflate, scanline rasterizer with 4x4
// supersampling, built-in stroke font. See WicSvgPdf.h for the contract.
#include "WicSvgPdf.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <utility>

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
    Mat transform;                        // gradientTransform
    std::vector<std::pair<double, Color>> stops;
};
struct PaintSpec {
    enum Kind { None, Solid, Gradient } kind = None;
    Color color;
    std::shared_ptr<GradientDef> grad;
};
struct Paint {  // resolved against a CTM + bbox, ready to sample in device px
    PaintSpec::Kind kind = PaintSpec::None;
    Color color;
    std::shared_ptr<GradientDef> grad;
    Mat devToGrad;
    Color at(double dx, double dy) const {
        if (kind == PaintSpec::Solid) return color;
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
    Color color{0, 0, 0, 1};
    std::string clipPathId;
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
    void index(const XmlNode& node, int& order) {
        if (const std::string* id = node.attr("id")) byId[*id] = &node;
        if (node.name == "style") parseCss(node.text, rules, order);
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
                if (it != byId.end() && it->second->name == "pattern")
                    warn("SVG pattern fill approximated as solid");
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
        st.displayNone = false;
        // presentation attributes (lowest priority)
        static const char* presAttrs[] = {
            "fill", "fill-opacity", "fill-rule", "stroke", "stroke-opacity",
            "stroke-width", "stroke-linecap", "stroke-linejoin", "stroke-miterlimit",
            "stroke-dasharray", "stroke-dashoffset", "opacity", "color",
            "font-size", "text-anchor", "letter-spacing", "display", "visibility",
            "clip-path", "clip-rule"};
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
    void paintShape(const Path& path, const Mat& ctm, const SvgStyle& st, double alpha) {
        if (path.empty() || st.visibilityHidden) return;
        double bx, by, bw, bh;
        pathUserBBox(path, ctm, bx, by, bw, bh);
        if (st.fill.kind != PaintSpec::None) {
            Paint p = resolvePaint(st.fill, ctm, bx, by, bw, bh);
            cv.fillPath(path, p, st.fillEvenOdd, alpha * st.fillOpacity);
        }
        if (st.stroke.kind != PaintSpec::None && st.strokeWidth > 0) {
            Paint p = resolvePaint(st.stroke, ctm, bx, by, bw, bh);
            double scale = ctm.scaleFactor();
            std::vector<double> dashDev;
            for (double v : st.dash) dashDev.push_back(v * scale);
            strokePathOn(cv, path, p, st.strokeWidth * scale, st.linecap, st.linejoin,
                         st.miterLimit, dashDev, st.dashOffset * scale,
                         alpha * st.strokeOpacity);
        }
    }
    Path buildPathData(const std::string& d, const Mat& ctm);
    Path buildShapePath(const XmlNode& node, const Mat& ctm, const SvgStyle& st);
    void renderText(const XmlNode& node, const Mat& ctm, const SvgStyle& st,
                    double alpha, const std::vector<const XmlNode*>& ancestors);
    void renderNode(const XmlNode& node, const Mat& ctm, const SvgStyle& parentStyle,
                    double alpha, std::vector<const XmlNode*>& ancestors, int depth);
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
    if (st.visibilityHidden || st.fill.kind == PaintSpec::None) return;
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
    for (const Run& run : runs) {
        double unit = run.style.fontSize / 7.0;  // glyph grid unit in user units
        if (unit <= 0) continue;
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
            // text stroke approximated by re-drawing thicker underneath is
            // wrong order; draw stroke paint on top with its width.
            Paint sp = resolvePaint(run.style.stroke, ctm, bx, by, widthUser, run.style.fontSize);
            drawText(cv, run.text, mat, sp,
                     std::max(strokeW, run.style.strokeWidth * ctm.scaleFactor()),
                     alpha * run.style.strokeOpacity);
        }
    }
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
    ancestors.push_back(&node);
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
        paintShape(path, ctm, st, alpha);
    } else if (nm == "text") {
        renderText(node, ctm, st, alpha, ancestors);
    } else if (nm == "image") {
        warn("SVG <image> skipped (no embedded raster decoder)");
    } else if (nm == "defs" || nm == "title" || nm == "desc" || nm == "metadata" ||
               nm == "style" || nm == "linearGradient" || nm == "radialGradient" ||
               nm == "clipPath" || nm == "pattern" || nm == "marker" ||
               nm == "filter" || nm == "mask") {
        if (nm == "filter" || nm == "mask")
            warn("SVG filter/mask not applied");
        // definitions only; markers not rendered (limitation)
    } else {
        // Unknown container: render children (foreignObject etc. skipped
        // naturally since their children are HTML, shapes still drawn).
        for (const XmlNode& c : node.children)
            renderNode(c, ctm, st, alpha, ancestors, depth + 1);
    }
    ancestors.pop_back();
    if (clipped) cv.clip = savedClip;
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

struct PdfDoc {
    std::map<int, PdfObject> objs;
    PdfValue trailer;
    bool encrypted = false;
    bool hasObjStm = false;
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
        (void)num2;
        p += 3;
        PdfParser parser(s.c_str() + p, n - p);
        PdfValue value = parser.parseValue();
        size_t afterValue = p + parser.pos;
        PdfObject obj;
        obj.value = value;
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
            doc.trailer = value;  // xref stream dict doubles as trailer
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
        if (t.type == PdfValue::Dict) doc.trailer = t;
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
    if (doc.encrypted) { err = "PDF: encrypted documents are not supported"; return false; }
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
        err = doc.hasObjStm ? "PDF: object streams (/ObjStm) are not supported"
                            : "PDF: no document catalog found";
        return false;
    }
    PdfPage inherited;
    walkPages(doc, root->get("Pages"), inherited, pages, 0);
    if (pages.empty()) {
        err = doc.hasObjStm ? "PDF: page tree is inside object streams (/ObjStm), not supported"
                            : "PDF: no pages found";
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
    std::map<uint32_t, uint32_t> toUnicode;
    std::map<int, std::string> differences;
    std::vector<double> widths;
    int firstChar = 0;
    double defaultWidth = 600;
    std::map<uint32_t, double> cidWidths;  // /W array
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
            font.cid = subtype == "Type0";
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
        // text state
        std::string fontName;
        double fontSize = 0, charSpace = 0, wordSpace = 0, hScale = 100;
        double leading = 0, rise = 0;
        int renderMode = 0;
    };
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
    std::vector<uint8_t> data;
    std::string err;
    if (!decodePdfStream(doc, dict, rawStream, data, err)) {
        if (err.find("DCTDecode") != std::string::npos)
            warn("PDF JPEG (DCTDecode) image skipped - no JPEG decoder");
        else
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
    auto paintFill = [&](bool evenOdd) {
        PaintSpec spec; spec.kind = PaintSpec::Solid; spec.color = gs.fill;
        Paint p = resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
        cv.fillPath(pb.path, p, evenOdd, gs.fillAlpha);
    };
    auto paintStroke = [&]() {
        PaintSpec spec; spec.kind = PaintSpec::Solid; spec.color = gs.stroke;
        Paint p = resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
        double scale = gs.ctm.scaleFactor();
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
            if (gs.fontSize == 0 || gs.renderMode == 3) {
                // still advance below via width computation when possible
                if (gs.fontSize == 0) return;
            }
            const PdfValue* fonts = resDict("Font");
            const PdfValue* fontDictV = fonts ? fonts->get(gs.fontName.c_str()) : nullptr;
            const PdfFont& font = fontFor(fontDictV);
            double penEm = 0;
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
                uint32_t uni = font.unicodeOf(code);
                std::string ascii = unicodeToAscii(uni);
                double advanceEm = font.widthOf(code) / 1000.0;
                if (gs.renderMode != 3 && !ascii.empty() && ascii != " ") {
                    double widthUnits = textWidthUnits(ascii);
                    double scaleX = widthUnits > 0 ? advanceEm / widthUnits : advanceEm / 5;
                    Mat mat = matMul(gs.ctm, matMul(textMat,
                        matMul(matScale(gs.fontSize * gs.hScale / 100.0, gs.fontSize),
                               matMul(matTranslate(penEm, gs.rise / gs.fontSize),
                                      matScale(scaleX, 1.0 / 7.0)))));
                    double strokeW = 0.55 * mat.scaleFactor();
                    if (gs.renderMode == 1 || gs.renderMode == 2) {
                        PaintSpec spec; spec.kind = PaintSpec::Solid; spec.color = gs.stroke;
                        Paint p = resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
                        double w = std::max(strokeW, gs.lineWidth * gs.ctm.scaleFactor());
                        drawText(cv, ascii, mat, p, w, gs.strokeAlpha);
                    }
                    if (gs.renderMode != 1) {
                        PaintSpec spec; spec.kind = PaintSpec::Solid; spec.color = gs.fill;
                        Paint p = resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
                        drawText(cv, ascii, mat, p, strokeW, gs.fillAlpha);
                    }
                }
                penEm += advanceEm + gs.charSpace / gs.fontSize;
                if (code == 32 && !font.cid) penEm += gs.wordSpace / gs.fontSize;
            }
            penEm += extraAdjustEm;
            textMat = matMul(textMat,
                             matTranslate(penEm * gs.fontSize * gs.hScale / 100.0, 0));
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
            }
        }
        // --- color
        else if (op == "rg" && operands.size() >= 3) {
            gs.fill = Color{clampd(num(0), 0, 1), clampd(num(1), 0, 1), clampd(num(2), 0, 1), 1};
            gs.fillCS = "DeviceRGB";
        } else if (op == "RG" && operands.size() >= 3) {
            gs.stroke = Color{clampd(num(0), 0, 1), clampd(num(1), 0, 1), clampd(num(2), 0, 1), 1};
            gs.strokeCS = "DeviceRGB";
        } else if (op == "g") {
            double v = clampd(num(0), 0, 1);
            gs.fill = Color{v, v, v, 1}; gs.fillCS = "DeviceGray";
        } else if (op == "G") {
            double v = clampd(num(0), 0, 1);
            gs.stroke = Color{v, v, v, 1}; gs.strokeCS = "DeviceGray";
        } else if (op == "k" && operands.size() >= 4) {
            gs.fill = cmykToRgb(num(0), num(1), num(2), num(3));
            gs.fillCS = "DeviceCMYK";
        } else if (op == "K" && operands.size() >= 4) {
            gs.stroke = cmykToRgb(num(0), num(1), num(2), num(3));
            gs.strokeCS = "DeviceCMYK";
        } else if ((op == "cs" || op == "CS") && !operands.empty()) {
            std::string csName = operands[0].str;
            const PdfValue* css = resDict("ColorSpace");
            const PdfValue* csDef = css ? doc.resolve(css->get(csName.c_str())) : nullptr;
            if (csDef && csDef->type == PdfValue::Array && !csDef->arr.empty())
                csName = doc.nameOf(&csDef->arr[0]);
            else if (csDef && csDef->type == PdfValue::Name)
                csName = csDef->str;
            if (op == "cs") gs.fillCS = csName; else gs.strokeCS = csName;
            if (csName == "Pattern") warn("PDF pattern color approximated");
        } else if (op == "sc" || op == "SC" || op == "scn" || op == "SCN") {
            bool fill = op == "sc" || op == "scn";
            std::string csName = fill ? gs.fillCS : gs.strokeCS;
            Color c{0, 0, 0, 1};
            std::vector<double> comps;
            for (size_t i = 0; i < operands.size(); ++i)
                if (operands[i].type == PdfValue::Num) comps.push_back(operands[i].num);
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
            if (fill) gs.fill = c; else gs.stroke = c;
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
            const PdfValue* sh = shadings ? doc.resolve(shadings->get(operands[0].str.c_str())) : nullptr;
            if (sh && sh->type == PdfValue::Dict) {
                int shType = (int)doc.numOf(sh->get("ShadingType"));
                const PdfValue* coords = doc.resolve(sh->get("Coords"));
                const PdfValue* func = doc.resolve(sh->get("Function"));
                if ((shType == 2 || shType == 3) && coords &&
                    coords->type == PdfValue::Array && func &&
                    func->type == PdfValue::Dict) {
                    auto grad = std::make_shared<GradientDef>();
                    grad->userSpace = true;
                    grad->radial = shType == 3;
                    std::vector<double> co;
                    for (const PdfValue& e : coords->arr) co.push_back(doc.numOf(&e));
                    if (!grad->radial && co.size() >= 4) {
                        grad->x1 = co[0]; grad->y1 = co[1]; grad->x2 = co[2]; grad->y2 = co[3];
                    } else if (grad->radial && co.size() >= 6) {
                        grad->fx = co[0]; grad->fy = co[1];
                        grad->cx = co[3]; grad->cy = co[4]; grad->r = co[5];
                    }
                    // Function type 2 (exponential) or type 3 (stitching,
                    // approximated by its end functions' C0/C1).
                    const PdfValue* f0 = func;
                    if ((int)doc.numOf(func->get("FunctionType")) == 3) {
                        const PdfValue* funcs = doc.resolve(func->get("Functions"));
                        if (funcs && funcs->type == PdfValue::Array && !funcs->arr.empty())
                            f0 = doc.resolve(&funcs->arr[0]);
                    }
                    auto colorOf = [&](const PdfValue* arrV) {
                        Color c{0, 0, 0, 1};
                        const PdfValue* arr = doc.resolve(arrV);
                        if (arr && arr->type == PdfValue::Array) {
                            std::vector<double> v;
                            for (const PdfValue& e : arr->arr) v.push_back(doc.numOf(&e));
                            if (v.size() == 1) c = Color{v[0], v[0], v[0], 1};
                            else if (v.size() == 3) c = Color{v[0], v[1], v[2], 1};
                            else if (v.size() == 4) c = cmykToRgb(v[0], v[1], v[2], v[3]);
                        }
                        return c;
                    };
                    Color c0 = colorOf(f0 ? f0->get("C0") : nullptr);
                    Color c1 = colorOf(f0 ? f0->get("C1") : nullptr);
                    double exponent = f0 ? doc.numOf(f0->get("N"), 1) : 1;
                    for (int i = 0; i <= 8; ++i) {
                        double t = i / 8.0;
                        double f = std::pow(t, exponent);
                        grad->stops.push_back({t, Color{
                            c0.r + (c1.r - c0.r) * f, c0.g + (c1.g - c0.g) * f,
                            c0.b + (c1.b - c0.b) * f, 1}});
                    }
                    PaintSpec spec;
                    spec.kind = PaintSpec::Gradient;
                    spec.grad = grad;
                    Paint p = resolvePaint(spec, gs.ctm, 0, 0, 1, 1);
                    Path pageRect;
                    SubPath sp; sp.closed = true;
                    sp.pts = {{0, 0}, {(double)cv.sw(), 0},
                              {(double)cv.sw(), (double)cv.sh()}, {0, (double)cv.sh()}};
                    pageRect.subs.push_back(sp);
                    cv.fillPath(pageRect, p, false, gs.fillAlpha);
                } else {
                    warn("PDF shading type not supported");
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
        if (!stack.empty()) stack.pop_back();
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
        if (!stack.empty()) stack.pop_back();
    } else if (w == "show" || w == "ashow" || w == "widthshow" || w == "awidthshow") {
        std::string text;
        if (w == "ashow") { double x, y; pop2(x, y); }
        if (w == "widthshow") { double x, y, ch; popNum(y); popNum(x); popNum(ch); }
        if (!stack.empty() && stack.back().type == PsValue::Str) {
            text = stack.back().str;
            stack.pop_back();
        }
        if (!text.empty() && hasCurrent) {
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
            double unit = gs.fontSize / 7.0;
            Mat mat = matMul(gs.ctm, matMul(matTranslate(current.x, current.y),
                                            matScale(unit, unit)));
            double advUnits = drawText(cv, utf8, mat, solidPaint(),
                                       0.55 * unit * gs.ctm.scaleFactor(), 1);
            current.x += advUnits * unit;
            warn("EPS text rendered with built-in stroke font (best-effort)");
        }
    } else if (w == "stringwidth") {
        std::string text;
        if (!stack.empty() && stack.back().type == PsValue::Str) {
            text = stack.back().str;
            stack.pop_back();
        }
        double unit = gs.fontSize / 7.0;
        PsValue wx; wx.type = PsValue::Num;
        wx.num = textWidthUnits(text) * unit;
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
