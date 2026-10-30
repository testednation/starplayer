// VisualizerPresets.cpp  –  MilkDrop-style GDI visualization engine
// Trail persistence via per-pixel-alpha black overlay (msimg32 AlphaBlend).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "VisualizerPresets.h"
#include <cmath>
#include <algorithm>

#pragma comment(lib, "msimg32.lib")

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace {

// HSL → COLORREF (h 0-360, s/l 0-1)
COLORREF Hsl(float h, float s, float l) {
    h = fmodf(h, 360.0f);
    if (h < 0) h += 360.0f;
    float c = (1.0f - fabsf(2.0f * l - 1.0f)) * s;
    float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
    float m = l - c * 0.5f;
    float r = 0, g = 0, b = 0;
    if (h < 60)      { r = c; g = x; }
    else if (h < 120){ r = x; g = c; }
    else if (h < 180){ g = c; b = x; }
    else if (h < 240){ g = x; b = c; }
    else if (h < 300){ r = x; b = c; }
    else             { r = c; b = x; }
    return RGB((int)((r + m) * 255), (int)((g + m) * 255), (int)((b + m) * 255));
}

float BandAt(const float* bands, float t01) {
    // Smooth interpolation across the 16 bands
    float pos = t01 * 15.0f;
    int i = (int)pos;
    if (i >= 15) return bands[15];
    float f = pos - i;
    return bands[i] * (1.0f - f) + bands[i + 1] * f;
}

} // namespace

CFullscreenVisualizer::CFullscreenVisualizer()
    : m_preset(0), m_hMemDC(nullptr), m_hMemBmp(nullptr),
      m_w(0), m_h(0), m_lastTick(0),
      m_bassPos(0), m_lastBeatTick(0), m_beatFlash(0.0f),
      m_tunnelAngle(0.0f), m_waveDrift(0.0f), m_particleCount(0) {
    for (int i = 0; i < 43; i++) m_bassHistory[i] = 0.0f;
    for (int i = 0; i < 48; i++) { m_rainY[i] = 0.0f; m_rainSpeed[i] = 40.0f; }
    for (int i = 0; i < 220; i++) m_particles[i] = { 0, 0, 0, 0, 0, 0 };
}

CFullscreenVisualizer::~CFullscreenVisualizer() {
    if (m_hMemBmp) DeleteObject(m_hMemBmp);
    if (m_hMemDC) DeleteDC(m_hMemDC);
}

void CFullscreenVisualizer::NextPreset() {
    m_preset = (m_preset + 1) % PresetCount();
}

const wchar_t* CFullscreenVisualizer::GetPresetName() const {
    switch (m_preset) {
    case 0: return L"Spectrum Tunnel";
    case 1: return L"Neon Oscilloscope";
    case 2: return L"Particle Storm";
    case 3: return L"Matrix Rain";
    case 4: return L"Plasma Bars";
    default: return L"?";
    }
}

void CFullscreenVisualizer::EnsureSurface(HDC hdcRef, int w, int h) {
    if (m_hMemDC && m_w == w && m_h == h) return;
    if (m_hMemBmp) { DeleteObject(m_hMemBmp); m_hMemBmp = nullptr; }
    if (m_hMemDC)  { DeleteDC(m_hMemDC); m_hMemDC = nullptr; }

    m_hMemDC = CreateCompatibleDC(hdcRef);
    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = w;
    bi.bV5Height = -h; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    m_hMemBmp = CreateDIBSection(m_hMemDC, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(m_hMemDC, m_hMemBmp);
    m_w = w;
    m_h = h;

    // Prime with black
    RECT rc = { 0, 0, w, h };
    HBRUSH hb = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(m_hMemDC, &rc, hb);
    DeleteObject(hb);
}

void CFullscreenVisualizer::FadeTrails(int w, int h, int alpha) {
    // 1x1 black source with constant alpha → dark veil = motion trails
    HDC hSrc = CreateCompatibleDC(m_hMemDC);
    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = 1;
    bi.bV5Height = -1;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    DWORD* px = nullptr;
    HBITMAP hBmp = (HBITMAP)CreateDIBSection(hSrc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0);
    if (hBmp && px) {
        px[0] = 0x00000000 | ((DWORD)alpha << 24); // black, alpha
        HGDIOBJ old = SelectObject(hSrc, hBmp);
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        AlphaBlend(m_hMemDC, 0, 0, w, h, hSrc, 0, 0, 1, 1, bf);
        SelectObject(hSrc, old);
        DeleteObject(hBmp);
    }
    DeleteDC(hSrc);
}

float CFullscreenVisualizer::BassEnergy(const float* bands) {
    return (bands[0] + bands[1] + bands[2]) / 3.0f;
}

bool CFullscreenVisualizer::UpdateBeat(const float* bands) {
    float e = BassEnergy(bands);
    float avg = 0.0f;
    for (int i = 0; i < 43; i++) avg += m_bassHistory[i];
    avg /= 43.0f;
    m_bassHistory[m_bassPos] = e;
    m_bassPos = (m_bassPos + 1) % 43;

    DWORD now = GetTickCount();
    if (e > avg * 1.40f + 0.02f && now - m_lastBeatTick > 220) {
        m_lastBeatTick = now;
        m_beatFlash = 1.0f;
        return true;
    }
    return false;
}

/*public*/ void CFullscreenVisualizer::Render(HDC hdcTarget, int w, int h,
                                              const float* bands16, const float* wave,
                                              int waveCount, bool isPlaying)
{
    EnsureSurface(hdcTarget, w, h);
    if (!m_hMemDC) return;

    DWORD now = GetTickCount();
    DWORD dt = m_lastTick ? (now - m_lastTick) : 16;
    if (dt > 100) dt = 100;
    m_lastTick = now;

    bool beat = UpdateBeat(bands16);
    if (m_beatFlash > 0.0f) m_beatFlash = std::max(0.0f, m_beatFlash - dt / 450.0f);

    int fade = (m_preset == 1) ? 90 : (m_preset == 4) ? 160 : 26;
    FadeTrails(w, h, fade);

    switch (m_preset) {
    case 0: DrawSpectrumTunnel(m_hMemDC, w, h, bands16, dt, beat); break;
    case 1: DrawOscilloscope(m_hMemDC, w, h, wave, waveCount, dt); break;
    case 2: DrawParticleStorm(m_hMemDC, w, h, bands16, dt, beat); break;
    case 3: DrawMatrixRain(m_hMemDC, w, h, bands16, dt, beat); break;
    case 4: DrawPlasmaBars(m_hMemDC, w, h, bands16, dt, beat); break;
    }

    if (m_beatFlash > 0.01f) {
        // Subtle bass vignette flash
        HBRUSH hb = CreateSolidBrush(RGB(0, 0, 0));
        SetBkColor(m_hMemDC, RGB(0, 0, 0));
        DeleteObject(hb);
    }

    BitBlt(hdcTarget, 0, 0, w, h, m_hMemDC, 0, 0, SRCCOPY);
}

// ---------------- Preset 0: Spectrum Tunnel ----------------
void CFullscreenVisualizer::DrawSpectrumTunnel(HDC hdc, int w, int h,
                                               const float* bands, DWORD dt, bool beat)
{
    float cx = w * 0.5f, cy = h * 0.5f;
    float maxR = (std::min)(w, h) * 0.42f;
    float bass = BassEnergy(bands);

    m_tunnelAngle += dt * 0.00045f * (1.0f + bass * 3.0f);

    const int SEG = 96;
    HPEN hPen = nullptr;
    HGDIOBJ oldPen = nullptr;
    for (int i = 0; i < SEG; i++) {
        float t = (float)i / SEG;
        float band = BandAt(bands, t);
        float ang = t * 2.0f * (float)M_PI + m_tunnelAngle;
        float len = maxR * (0.12f + band * 1.05f);
        float x1 = cx + cosf(ang) * maxR * 0.18f;
        float y1 = cy + sinf(ang) * maxR * 0.18f;
        float x2 = cx + cosf(ang) * (maxR * 0.18f + len);
        float y2 = cy + sinf(ang) * (maxR * 0.18f + len);

        if (hPen) DeleteObject(hPen);
        float hue = fmodf(t * 300.0f + m_tunnelAngle * 57.3f, 360.0f);
        hPen = CreatePen(PS_SOLID, 1 + (int)(band * 7.0f), Hsl(hue, 0.9f, 0.35f + band * 0.45f));
        if (!oldPen) oldPen = SelectObject(hdc, hPen); else SelectObject(hdc, hPen);
        MoveToEx(hdc, (int)x1, (int)y1, nullptr);
        LineTo(hdc, (int)x2, (int)y2);
    }
    if (oldPen) SelectObject(hdc, oldPen);
    if (hPen) DeleteObject(hPen);

    // Beat ring
    if (beat || m_beatFlash > 0.02f) {
        float rr = maxR * (0.35f + m_beatFlash * 0.6f);
        HPEN hRing = CreatePen(PS_SOLID, 2, Hsl(190.0f, 0.9f, m_beatFlash * 0.7f));
        HGDIOBJ old = SelectObject(hdc, hRing);
        HBRUSH hOldBr = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Ellipse(hdc, (int)(cx - rr), (int)(cy - rr), (int)(cx + rr), (int)(cy + rr));
        SelectObject(hdc, hOldBr);
        SelectObject(hdc, old);
        DeleteObject(hRing);
    }
}

// ---------------- Preset 1: Neon Oscilloscope ----------------
void CFullscreenVisualizer::DrawOscilloscope(HDC hdc, int w, int h,
                                             const float* wave, int waveCount, DWORD dt)
{
    if (!wave || waveCount < 16) return;
    m_waveDrift += dt * 0.02f;

    int cy = h / 2;
    const int STEPS = 220;
    POINT pts[220];

    // Three glow passes: fat dim, medium, thin bright
    struct Pass { int width; float light; float hueBase; } passes[3] = {
        { 9, 0.22f, 200.0f }, { 4, 0.5f, 190.0f }, { 1, 0.85f, 175.0f }
    };
    for (int p = 2; p >= 0; p--) {
        for (int i = 0; i < STEPS; i++) {
            float t = (float)i / (STEPS - 1);
            int wi = (int)(t * (waveCount - 1));
            float v = wave[wi];
            int y = cy + (int)(v * h * 0.38f);
            pts[i].x = (int)(t * w);
            pts[i].y = y;
        }
        HPEN hPen = CreatePen(PS_SOLID, passes[p].width,
                              Hsl(passes[p].hueBase + sinf(m_waveDrift * 0.05f) * 30.0f, 0.95f, passes[p].light));
        HGDIOBJ old = SelectObject(hdc, hPen);
        Polyline(hdc, pts, STEPS);
        SelectObject(hdc, old);
        DeleteObject(hPen);
    }

    // Center line
    HPEN hAxis = CreatePen(PS_SOLID, 1, RGB(40, 60, 70));
    HGDIOBJ old = SelectObject(hdc, hAxis);
    MoveToEx(hdc, 0, cy, nullptr); LineTo(hdc, w, cy);
    SelectObject(hdc, old);
    DeleteObject(hAxis);
}

// ---------------- Preset 2: Particle Storm ----------------
void CFullscreenVisualizer::DrawParticleStorm(HDC hdc, int w, int h,
                                              const float* bands, DWORD dt, bool beat)
{
    float cx = w * 0.5f, cy = h * 0.5f;
    float step = dt / 1000.0f;

    // Spawn on beat & continuous low-rate from bass
    int spawn = beat ? 26 : (BassEnergy(bands) > 0.25f ? 2 : 0);
    for (int s = 0; s < spawn && m_particleCount < 220; s++) {
        Particle& pt = m_particles[m_particleCount++];
        float ang = (float)rand() / RAND_MAX * 2.0f * (float)M_PI;
        float sp = 60.0f + 260.0f * BassEnergy(bands) * ((float)rand() / RAND_MAX);
        pt.x = cx; pt.y = cy;
        pt.vx = cosf(ang) * sp;
        pt.vy = sinf(ang) * sp;
        pt.life = 1.0f;
        pt.hue = fmodf(ang * 57.3f, 360.0f);
    }

    for (int i = m_particleCount - 1; i >= 0; i--) {
        Particle& pt = m_particles[i];
        pt.x += pt.vx * step;
        pt.y += pt.vy * step;
        pt.vx *= 0.985f; pt.vy *= 0.985f;
        pt.life -= step * 0.55f;
        if (pt.life <= 0.0f || pt.x < -20 || pt.x > w + 20 || pt.y < -20 || pt.y > h + 20) {
            m_particles[i] = m_particles[--m_particleCount];
            continue;
        }
        int r = (int)(2.0f + pt.life * 4.0f);
        HBRUSH hb = CreateSolidBrush(Hsl(pt.hue, 0.9f, pt.life * 0.65f));
        HBRUSH old = (HBRUSH)SelectObject(hdc, hb);
        HPEN hNull = (HPEN)GetStockObject(NULL_PEN);
        HGDIOBJ oldPen = SelectObject(hdc, hNull);
        Ellipse(hdc, (int)pt.x - r, (int)pt.y - r, (int)pt.x + r, (int)pt.y + r);
        SelectObject(hdc, oldPen);
        SelectObject(hdc, old);
        DeleteObject(hb);
    }

    // Bass meter bar at bottom center
    float bass = BassEnergy(bands);
    int bw = 240, bh = 8;
    int bx = (int)(cx - bw / 2), by = h - 34;
    HBRUSH hBack = CreateSolidBrush(RGB(20, 20, 28));
    RECT rcBack = { bx, by, bx + bw, by + bh };
    FillRect(hdc, &rcBack, hBack);
    DeleteObject(hBack);
    HBRUSH hBar = CreateSolidBrush(Hsl(0.0f, 0.9f, 0.2f + bass * 0.6f));
    RECT rcBar = { bx, by, bx + (int)(bw * std::min(1.0f, bass * 1.4f)), by + bh };
    FillRect(hdc, &rcBar, hBar);
    DeleteObject(hBar);
}

// ---------------- Preset 3: Matrix Rain ----------------
void CFullscreenVisualizer::DrawMatrixRain(HDC hdc, int w, int h,
                                           const float* bands, DWORD dt, bool beat)
{
    const int COLS = 48;
    float colW = (float)w / COLS;
    float step = dt / 1000.0f;

    for (int c = 0; c < COLS; c++) {
        float band = BandAt(bands, (float)c / COLS);
        float& y = m_rainY[c];
        float& sp = m_rainSpeed[c];
        sp = 60.0f + band * 900.0f;
        y += sp * step;
        if (y > h + 120) {
            y = -80.0f - (rand() % 200);
            sp = 60.0f + band * 900.0f;
        }
        int x = (int)(c * colW + colW * 0.25f);
        int len = (int)(60 + band * 260);
        // bright head + fading tail
        for (int seg = 0; seg < 6; seg++) {
            float t = seg / 6.0f;
            int sy = (int)(y - len * t);
            if (sy < -20 || sy > h) continue;
            int segLen = (int)(len / 6.0f) + 1;
            float lum = (seg == 0) ? 0.85f : (0.55f - t * 0.5f);
            HBRUSH hb = CreateSolidBrush(Hsl(120.0f, 0.95f, std::max(0.03f, lum)));
            RECT rcSeg = { x, sy, x + (int)(colW * 0.5f), sy + segLen };
            FillRect(hdc, &rcSeg, hb);
            DeleteObject(hb);
        }
    }
    if (beat) {
        // Green sweep line on beat
        HPEN hPen = CreatePen(PS_SOLID, 2, RGB(120, 255, 150));
        HGDIOBJ old = SelectObject(hdc, hPen);
        int yy = (int)((GetTickCount() % 2000) * h / 2000);
        MoveToEx(hdc, 0, yy, nullptr); LineTo(hdc, w, yy);
        SelectObject(hdc, old);
        DeleteObject(hPen);
    }
}

// ---------------- Preset 4: Plasma Bars ----------------
void CFullscreenVisualizer::DrawPlasmaBars(HDC hdc, int w, int h,
                                           const float* bands, DWORD dt, bool beat)
{
    const int N = 32;
    float barW = (float)w / N;
    int baseY = (int)(h * 0.78f);

    for (int i = 0; i < N; i++) {
        float t = (float)i / (N - 1);
        float band = BandAt(bands, t);
        int bh = (int)(band * h * 0.62f);
        if (bh < 2) bh = 2;
        int x = (int)(i * barW + 1);
        int bw = (int)(barW - 2);
        float hue = fmodf(260.0f - t * 230.0f + GetTickCount() * 0.02f, 360.0f);

        // upward bar
        HBRUSH hb = CreateSolidBrush(Hsl(hue, 0.95f, 0.30f + band * 0.4f));
        RECT rcBar = { x, baseY - bh, x + bw, baseY };
        FillRect(hdc, &rcBar, hb);
        // mirrored reflection (dimmer)
        HBRUSH hb2 = CreateSolidBrush(Hsl(hue, 0.95f, 0.10f + band * 0.15f));
        RECT rcMir = { x, baseY + 2, x + bw, baseY + 2 + bh / 3 };
        FillRect(hdc, &rcMir, hb2);
        DeleteObject(hb);
        DeleteObject(hb2);
    }

    if (beat) {
        // white floor flash line
        HBRUSH hb = CreateSolidBrush(Hsl(0, 0, 0.75f * m_beatFlash));
        RECT rc = { 0, baseY, w, baseY + 3 };
        FillRect(hdc, &rc, hb);
        DeleteObject(hb);
    }
}
