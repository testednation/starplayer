#include "VideoRenderer.h"
#include <objidl.h>
#include <ole2.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>
#include <sstream>
#include <filesystem>

CVideoRenderer::CVideoRenderer()
    : m_hwnd(NULL), m_windowWidth(0), m_windowHeight(0),
      m_videoWidth(0), m_videoHeight(0),
      m_brightness(0), m_contrast(1.0f), m_saturation(1.0f),
      m_colorFilter(FILTER_NORMAL),
      m_pixelShader(SHADER_NONE),
      m_rotationDegrees(0), m_flipHorizontal(false),
      m_aspectRatioMode(ASPECT_ORIGINAL),
      m_deinterlaceMode(DEINTERLACE_OFF),
      m_zoomFactor(1.0f), m_panOffsetX(0), m_panOffsetY(0),
      m_stabMode(STAB_OFF), m_stabHasPrev(false),
      m_stabOffsetX(0.0f), m_stabOffsetY(0.0f),
      m_hdrToneMapMode(HDR_TM_AUTO_ACES), m_hdrPeakNits(400.0f),
      m_hdrContentDetected(false), m_lastHdrTrc(0),
      m_lutMode(HDR_TM_OFF), m_lutNits(0.0f), m_lutTrc(-1),
      m_motionInterpEnabled(false), m_interpPrevW(0), m_interpPrevH(0),
      m_svpHasFlow(false), m_svpSceneCut(false),
      m_svpLastFrameSec(0.0), m_svpSrcIntervalSec(1.0 / 24.0),
      m_svpSourceFps(24.0), m_svpAvgMotionPx(0.0), m_svpScreenHz(60),
      m_svpPlaying(false),
      m_bbTop(0), m_bbBottom(0), m_bbLeft(0), m_bbRight(0), m_bbFrameCounter(0),
      m_lightInitialized(false),
      m_cubeLutSize(0), m_cubeLutEnabled(false), m_scopesVisible(false),
      m_cachedGamma(1.0f) {
    for (int i = 0; i < 256; ++i) { m_hdrLut[i] = (uint8_t)i; m_gammaLut[i] = (uint8_t)i; }
    for (int i = 0; i < SVP_GRID_X * SVP_GRID_Y; ++i) {
        m_svpMvX[i] = 0.0f; m_svpMvY[i] = 0.0f; m_svpMvSad[i] = 0;
    }
    for (int z = 0; z < SVP_LIGHT_ZONES; ++z) {
        for (int c = 0; c < 3; ++c) {
            m_lightTop[z][c] = m_lightBot[z][c] = m_lightLeft[z][c] = m_lightRight[z][c] = 0.0f;
        }
    }
    ZeroMemory(&m_bmi, sizeof(m_bmi));
    m_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    m_bmi.bmiHeader.biPlanes = 1;
    m_bmi.bmiHeader.biBitCount = 32;
    m_bmi.bmiHeader.biCompression = BI_RGB;
}

CVideoRenderer::~CVideoRenderer() {
    Cleanup();
}

bool CVideoRenderer::Initialize(HWND hwnd) {
    std::lock_guard<std::mutex> lock(m_renderLock);
    m_hwnd = hwnd;
    RECT rc;
    GetClientRect(hwnd, &rc);
    m_windowWidth = (std::max)(1, (int)(rc.right - rc.left));
    m_windowHeight = (std::max)(1, (int)(rc.bottom - rc.top));
    return true;
}

void CVideoRenderer::Resize(int width, int height) {
    std::lock_guard<std::mutex> lock(m_renderLock);
    m_windowWidth = (std::max)(1, width);
    m_windowHeight = (std::max)(1, height);
}

void CVideoRenderer::SetVideoDimensions(int width, int height) {
    std::lock_guard<std::mutex> lock(m_renderLock);
    m_videoWidth = width;
    m_videoHeight = height;

    m_bmi.bmiHeader.biWidth = m_videoWidth;
    m_bmi.bmiHeader.biHeight = -m_videoHeight; // Top-down DIB
}

void CVideoRenderer::Rotate90() {
    m_rotationDegrees = (m_rotationDegrees.load() + 90) % 360;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CVideoRenderer::ToggleFlipHorizontal() {
    m_flipHorizontal = !m_flipHorizontal.load();
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CVideoRenderer::SetAspectRatioMode(AspectRatioMode mode) {
    m_aspectRatioMode = mode;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

const wchar_t* CVideoRenderer::CycleAspectRatioMode() {
    int next = ((int)m_aspectRatioMode.load() + 1) % ASPECT_COUNT;
    m_aspectRatioMode = (AspectRatioMode)next;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    return GetAspectRatioName((AspectRatioMode)next);
}

const wchar_t* CVideoRenderer::GetAspectRatioName(AspectRatioMode mode) {
    switch (mode) {
    case ASPECT_ORIGINAL: return L"Original (Auto)";
    case ASPECT_16_9: return L"16:9 (Widescreen)";
    case ASPECT_4_3: return L"4:3 (Standard TV)";
    case ASPECT_21_9: return L"21:9 (UltraWide Cinema)";
    case ASPECT_CINEMASCOPE_235: return L"CinemaScope 2.35:1 (Anamorphic)";
    case ASPECT_CINEMASCOPE_240: return L"CinemaScope 2.40:1 (Theatrical)";
    case ASPECT_TRUETHEATER_STRETCH: return L"PowerDVD TrueTheater Stretch (Smart 4:3->16:9)";
    case ASPECT_FILL: return L"Fill / Stretch to Window";
    default: return L"Original (Auto)";
    }
}

RECT CVideoRenderer::CalculateLetterboxRect(int destW, int destH, int srcW, int srcH) {
    RECT r = { 0, 0, destW, destH };
    if (srcW <= 0 || srcH <= 0 || destW <= 0 || destH <= 0) return r;

    AspectRatioMode ar = m_aspectRatioMode.load();
    if (ar == ASPECT_FILL) {
        return r;
    }

    int rot = m_rotationDegrees.load();
    if (rot == 90 || rot == 270) {
        std::swap(srcW, srcH);
    }

    double srcAspect = (double)srcW / (double)srcH;
    if (ar == ASPECT_16_9) srcAspect = 16.0 / 9.0;
    else if (ar == ASPECT_4_3) srcAspect = 4.0 / 3.0;
    else if (ar == ASPECT_21_9) srcAspect = 21.0 / 9.0;
    else if (ar == ASPECT_CINEMASCOPE_235) srcAspect = 2.35;
    else if (ar == ASPECT_CINEMASCOPE_240) srcAspect = 2.40;
    else if (ar == ASPECT_TRUETHEATER_STRETCH) srcAspect = 16.0 / 9.0;

    double destAspect = (double)destW / (double)destH;

    if (destAspect > srcAspect) {
        int w = (int)(destH * srcAspect);
        r.left = (destW - w) / 2;
        r.right = r.left + w;
        r.top = 0;
        r.bottom = destH;
    } else {
        int h = (int)(destW / srcAspect);
        r.top = (destH - h) / 2;
        r.bottom = r.top + h;
        r.left = 0;
        r.right = destW;
    }
    return r;
}

void CVideoRenderer::AdjustBrightness(int delta) {
    int b = (std::max)(-100, (std::min)(100, m_brightness.load() + delta));
    m_brightness = b;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CVideoRenderer::AdjustContrast(float delta) {
    float c = (std::max)(0.2f, (std::min)(2.5f, m_contrast.load() + delta));
    m_contrast = c;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CVideoRenderer::AdjustSaturation(float delta) {
    float s = (std::max)(0.0f, (std::min)(3.0f, m_saturation.load() + delta));
    m_saturation = s;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CVideoRenderer::ResetColorAdjustments() {
    m_brightness = 0;
    m_contrast = 1.0f;
    m_saturation = 1.0f;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CVideoRenderer::SetColorFilter(ColorFilterPreset filter) {
    m_colorFilter = filter;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

const wchar_t* CVideoRenderer::GetColorFilterName(ColorFilterPreset filter) {
    switch (filter) {
    case FILTER_TEAL_ORANGE: return L"Teal & Orange (Cinematic)";
    case FILTER_VINTAGE_WARM: return L"Vintage Warm";
    case FILTER_TECHNICOLOR: return L"Technicolor 3-Strip";
    case FILTER_FILM_NOIR: return L"Film Noir (B&W)";
    default: return L"Normal (Default)";
    }
}

const wchar_t* CVideoRenderer::CycleColorFilter() {
    int next = ((int)m_colorFilter.load() + 1) % (int)FILTER_COUNT;
    m_colorFilter = (ColorFilterPreset)next;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    return GetColorFilterName((ColorFilterPreset)next);
}

void CVideoRenderer::SetPixelShader(PixelShaderEffect shader) {
    m_pixelShader = shader;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

const wchar_t* CVideoRenderer::GetPixelShaderName(PixelShaderEffect shader) {
    switch (shader) {
    case SHADER_SHARPEN: return L"PotPlayer 3x3 Sharpen";
    case SHADER_DENOISE: return L"PotPlayer Spatial Denoise";
    case SHADER_TEMPORAL_DENOISE: return L"PotPlayer Temporal Noise Reducer (Ctrl+M)";
    case SHADER_3DNR: return L"PotPlayer 3D Noise Reduction (3DNR) (Ctrl+N)";
    case SHADER_WARP_SHARP: return L"PotPlayer WarpSharp Edge Clarity";
    case SHADER_DEBLOCK: return L"PotPlayer Adaptive Deblocking Filter";
    case SHADER_NIGHT_VISION: return L"PotPlayer Night Vision";
    case SHADER_INVERT: return L"PotPlayer Invert / Negative";
    case SHADER_EMBOSS: return L"PotPlayer Emboss Relief";
    case SHADER_REMAP_16_235: return L"KMPlayer Remap 16-235 (Full Range)";
    case SHADER_CONTOUR: return L"KMPlayer Contour (Cartoon Outline)";
    case SHADER_BRAVIA_ENGINE: return L"Sony Mobile BRAVIA Engine (Contrast & Triluminos)";
    case SHADER_BRAVIA_ENGINE_2: return L"Sony Mobile BRAVIA Engine 2 (Adaptive Tone Curve & Clarity)";
    case SHADER_X_REALITY: return L"Sony X-Reality (Super Resolution & Detail)";
    case SHADER_TRUETHEATER_LIGHTING: return L"PowerDVD TrueTheater Lighting & CLEV (Dynamic Contrast)";
    case SHADER_35MM_FILM_GRAIN: return L"CinePlayer 35mm Celluloid Film Grain Simulation";
    case SHADER_AMD_CAS: return L"AMD FidelityFX CAS (Contrast-Adaptive Upscaler)";
    case SHADER_ANIME4K_RESTORE: return L"Anime4K Edge Restore & Line Clarity";
    default: return L"None (Disabled)";
    }
}

const wchar_t* CVideoRenderer::CyclePixelShader() {
    int next = ((int)m_pixelShader.load() + 1) % (int)SHADER_COUNT;
    SetPixelShader((PixelShaderEffect)next);
    return GetPixelShaderName((PixelShaderEffect)next);
}

void CVideoRenderer::ApplyPixelShader(uint8_t* pData, int width, int height) {
    PixelShaderEffect shader = m_pixelShader.load();
    if (shader == SHADER_NONE || width < 3 || height < 3) return;

    size_t totalBytes = (size_t)width * height * 4;
    if (m_shaderTempBuf.size() != totalBytes) {
        m_shaderTempBuf.resize(totalBytes);
    }
    memcpy(m_shaderTempBuf.data(), pData, totalBytes);

    const uint32_t* src = reinterpret_cast<const uint32_t*>(m_shaderTempBuf.data());
    uint32_t* dst = reinterpret_cast<uint32_t*>(pData);

    if (shader == SHADER_INVERT) {
        int total = width * height;
        for (int i = 0; i < total; i++) {
            uint32_t px = src[i];
            uint8_t a = (px >> 24) & 0xFF;
            uint8_t r = 255 - ((px >> 16) & 0xFF);
            uint8_t g = 255 - ((px >> 8) & 0xFF);
            uint8_t b = 255 - (px & 0xFF);
            dst[i] = (a << 24) | (r << 16) | (g << 8) | b;
        }
        return;
    }

    if (shader == SHADER_REMAP_16_235) {
        int total = width * height;
        for (int i = 0; i < total; i++) {
            uint32_t px = src[i];
            uint8_t a = (px >> 24) & 0xFF;
            int r = (int)((((px >> 16) & 0xFF) - 16) * 255 / 219);
            int g = (int)((((px >> 8) & 0xFF) - 16) * 255 / 219);
            int b = (int)(((px & 0xFF) - 16) * 255 / 219);
            r = (std::max)(0, (std::min)(255, r));
            g = (std::max)(0, (std::min)(255, g));
            b = (std::max)(0, (std::min)(255, b));
            dst[i] = (a << 24) | (r << 16) | (g << 8) | b;
        }
        return;
    }

    if (shader == SHADER_NIGHT_VISION) {
        for (int y = 0; y < height; y++) {
            int rowOffset = y * width;
            float scanline = (y % 3 == 0) ? 0.82f : 1.0f;
            for (int x = 0; x < width; x++) {
                uint32_t px = src[rowOffset + x];
                uint8_t a = (px >> 24) & 0xFF;
                float r = (float)((px >> 16) & 0xFF);
                float g = (float)((px >> 8) & 0xFF);
                float b = (float)(px & 0xFF);
                float lum = 0.299f * r + 0.587f * g + 0.114f * b;

                int ng = (std::min)(255, (int)((lum * 1.6f + 35.0f) * scanline));
                int nr = (int)(lum * 0.15f);
                int nb = (int)(lum * 0.15f);
                dst[rowOffset + x] = (a << 24) | (nr << 16) | (ng << 8) | nb;
            }
        }
        return;
    }

    if (shader == SHADER_TEMPORAL_DENOISE) {
        // PotPlayer Temporal Noise Reducer (Temporal frame averaging with motion threshold)
        int totalPixels = width * height;
        bool hasHistory = (m_prevFrameWidth == width && m_prevFrameHeight == height && m_prevFrameBuf.size() == totalBytes);
        const uint32_t* pPrev = hasHistory ? reinterpret_cast<const uint32_t*>(m_prevFrameBuf.data()) : nullptr;

        for (int i = 0; i < totalPixels; i++) {
            uint32_t curPx = src[i];
            if (!pPrev) {
                dst[i] = curPx;
                continue;
            }
            uint32_t prevPx = pPrev[i];

            int cr = (curPx >> 16) & 0xFF, cg = (curPx >> 8) & 0xFF, cb = curPx & 0xFF;
            int pr = (prevPx >> 16) & 0xFF, pg = (prevPx >> 8) & 0xFF, pb = prevPx & 0xFF;

            int diff = (std::abs(cr - pr) + std::abs(cg - pg) + std::abs(cb - pb)) / 3;
            if (diff < 32) {
                // Static / slow-moving noisy area: temporal blend 65% current + 35% previous
                int nr = (cr * 65 + pr * 35) / 100;
                int ng = (cg * 65 + pg * 35) / 100;
                int nb = (cb * 65 + pb * 35) / 100;
                dst[i] = (curPx & 0xFF000000) | (nr << 16) | (ng << 8) | nb;
            } else {
                // High motion: preserve sharp edges without ghosting
                dst[i] = curPx;
            }
        }

        // Save current frame for next temporal iteration
        if (m_prevFrameBuf.size() != totalBytes) m_prevFrameBuf.resize(totalBytes);
        memcpy(m_prevFrameBuf.data(), pData, totalBytes);
        m_prevFrameWidth = width;
        m_prevFrameHeight = height;
        return;
    }

    if (shader == SHADER_DEBLOCK) {
        // PotPlayer Adaptive In-Loop Deblocking Filter:
        // Smooths 8x8 block boundary compression artifacts across macroblock edges
        memcpy(pData, m_shaderTempBuf.data(), totalBytes);
        for (int y = 4; y < height - 4; y += 8) {
            for (int x = 1; x < width - 1; x++) {
                int idxA = (y - 1) * width + x;
                int idxB = y * width + x;
                uint32_t pxA = src[idxA], pxB = src[idxB];
                int diff = std::abs((int)((pxA >> 8) & 0xFF) - (int)((pxB >> 8) & 0xFF));
                if (diff > 2 && diff < 22) { // Macroblock boundary step artifact
                    int rA = (pxA >> 16) & 0xFF, gA = (pxA >> 8) & 0xFF, bA = pxA & 0xFF;
                    int rB = (pxB >> 16) & 0xFF, gB = (pxB >> 8) & 0xFF, bB = pxB & 0xFF;
                    dst[idxA] = (pxA & 0xFF000000) | (((rA * 3 + rB) >> 2) << 16) | (((gA * 3 + gB) >> 2) << 8) | ((bA * 3 + bB) >> 2);
                    dst[idxB] = (pxB & 0xFF000000) | (((rB * 3 + rA) >> 2) << 16) | (((gB * 3 + gA) >> 2) << 8) | ((bB * 3 + bA) >> 2);
                }
            }
        }
        for (int x = 4; x < width - 4; x += 8) {
            for (int y = 1; y < height - 1; y++) {
                int idxA = y * width + x - 1;
                int idxB = y * width + x;
                uint32_t pxA = src[idxA], pxB = src[idxB];
                int diff = std::abs((int)((pxA >> 8) & 0xFF) - (int)((pxB >> 8) & 0xFF));
                if (diff > 2 && diff < 22) {
                    int rA = (pxA >> 16) & 0xFF, gA = (pxA >> 8) & 0xFF, bA = pxA & 0xFF;
                    int rB = (pxB >> 16) & 0xFF, gB = (pxB >> 8) & 0xFF, bB = pxB & 0xFF;
                    dst[idxA] = (pxA & 0xFF000000) | (((rA * 3 + rB) >> 2) << 16) | (((gA * 3 + gB) >> 2) << 8) | ((bA * 3 + bB) >> 2);
                    dst[idxB] = (pxB & 0xFF000000) | (((rB * 3 + rA) >> 2) << 16) | (((gB * 3 + gA) >> 2) << 8) | ((bB * 3 + bA) >> 2);
                }
            }
        }
        return;
    }

    // 3x3 Convolution Kernels (Sharpen, Denoise, Emboss)
    for (int y = 1; y < height - 1; y++) {
        int rowPrev = (y - 1) * width;
        int rowCurr = y * width;
        int rowNext = (y + 1) * width;

        for (int x = 1; x < width - 1; x++) {
            uint32_t c00 = src[rowPrev + x - 1], c01 = src[rowPrev + x], c02 = src[rowPrev + x + 1];
            uint32_t c10 = src[rowCurr + x - 1], c11 = src[rowCurr + x], c12 = src[rowCurr + x + 1];
            uint32_t c20 = src[rowNext + x - 1], c21 = src[rowNext + x], c22 = src[rowNext + x + 1];

            uint8_t a = (c11 >> 24) & 0xFF;

            if (shader == SHADER_SHARPEN) {
                // PotPlayer 3x3 Sharpen Kernel from Sharpen.txt:
                // [-0.125, -0.125, -0.125]
                // [-0.125,  2.000, -0.125]
                // [-0.125, -0.125, -0.125]
                #define EXTRACT_CH_F(c, s) (float)((c >> s) & 0xFF)
                float rSum = EXTRACT_CH_F(c11, 16) * 2.0f - 0.125f * (
                    EXTRACT_CH_F(c00, 16) + EXTRACT_CH_F(c01, 16) + EXTRACT_CH_F(c02, 16) +
                    EXTRACT_CH_F(c10, 16)                          + EXTRACT_CH_F(c12, 16) +
                    EXTRACT_CH_F(c20, 16) + EXTRACT_CH_F(c21, 16) + EXTRACT_CH_F(c22, 16));

                float gSum = EXTRACT_CH_F(c11, 8) * 2.0f - 0.125f * (
                    EXTRACT_CH_F(c00, 8) + EXTRACT_CH_F(c01, 8) + EXTRACT_CH_F(c02, 8) +
                    EXTRACT_CH_F(c10, 8)                         + EXTRACT_CH_F(c12, 8) +
                    EXTRACT_CH_F(c20, 8) + EXTRACT_CH_F(c21, 8) + EXTRACT_CH_F(c22, 8));

                float bSum = EXTRACT_CH_F(c11, 0) * 2.0f - 0.125f * (
                    EXTRACT_CH_F(c00, 0) + EXTRACT_CH_F(c01, 0) + EXTRACT_CH_F(c02, 0) +
                    EXTRACT_CH_F(c10, 0)                         + EXTRACT_CH_F(c12, 0) +
                    EXTRACT_CH_F(c20, 0) + EXTRACT_CH_F(c21, 0) + EXTRACT_CH_F(c22, 0));
                #undef EXTRACT_CH_F

                int r = (std::max)(0, (std::min)(255, (int)rSum));
                int g = (std::max)(0, (std::min)(255, (int)gSum));
                int b = (std::max)(0, (std::min)(255, (int)bSum));
                dst[rowCurr + x] = (a << 24) | (r << 16) | (g << 8) | b;
            } else if (shader == SHADER_DENOISE) {
                // PotPlayer 3x3 Spatial Denoise / Smoothing Kernel from Denoise.txt:
                #define EXTRACT_CH_I(c, s) ((c >> s) & 0xFF)
                int rSum = EXTRACT_CH_I(c00, 16) + EXTRACT_CH_I(c01, 16)*2 + EXTRACT_CH_I(c02, 16) +
                           EXTRACT_CH_I(c10, 16)*2 + EXTRACT_CH_I(c11, 16)*4 + EXTRACT_CH_I(c12, 16)*2 +
                           EXTRACT_CH_I(c20, 16) + EXTRACT_CH_I(c21, 16)*2 + EXTRACT_CH_I(c22, 16);

                int gSum = EXTRACT_CH_I(c00, 8) + EXTRACT_CH_I(c01, 8)*2 + EXTRACT_CH_I(c02, 8) +
                           EXTRACT_CH_I(c10, 8)*2 + EXTRACT_CH_I(c11, 8)*4 + EXTRACT_CH_I(c12, 8)*2 +
                           EXTRACT_CH_I(c20, 8) + EXTRACT_CH_I(c21, 8)*2 + EXTRACT_CH_I(c22, 8);

                int bSum = EXTRACT_CH_I(c00, 0) + EXTRACT_CH_I(c01, 0)*2 + EXTRACT_CH_I(c02, 0) +
                           EXTRACT_CH_I(c10, 0)*2 + EXTRACT_CH_I(c11, 0)*4 + EXTRACT_CH_I(c12, 0)*2 +
                           EXTRACT_CH_I(c20, 0) + EXTRACT_CH_I(c21, 0)*2 + EXTRACT_CH_I(c22, 0);
                #undef EXTRACT_CH_I

                dst[rowCurr + x] = (a << 24) | ((rSum >> 4) << 16) | ((gSum >> 4) << 8) | (bSum >> 4);
            } else if (shader == SHADER_3DNR) {
                // PotPlayer 3D Noise Reduction (3DNR):
                // Spatial bilateral Gaussian low-pass + Temporal recursive integration
                #define EXTRACT_CH_I(c, s) ((c >> s) & 0xFF)
                int rSpatial = (EXTRACT_CH_I(c00, 16) + EXTRACT_CH_I(c01, 16)*2 + EXTRACT_CH_I(c02, 16) +
                                EXTRACT_CH_I(c10, 16)*2 + EXTRACT_CH_I(c11, 16)*4 + EXTRACT_CH_I(c12, 16)*2 +
                                EXTRACT_CH_I(c20, 16) + EXTRACT_CH_I(c21, 16)*2 + EXTRACT_CH_I(c22, 16)) >> 4;
                int gSpatial = (EXTRACT_CH_I(c00, 8)  + EXTRACT_CH_I(c01, 8)*2  + EXTRACT_CH_I(c02, 8)  +
                                EXTRACT_CH_I(c10, 8)*2  + EXTRACT_CH_I(c11, 8)*4  + EXTRACT_CH_I(c12, 8)*2  +
                                EXTRACT_CH_I(c20, 8)  + EXTRACT_CH_I(c21, 8)*2  + EXTRACT_CH_I(c22, 8)) >> 4;
                int bSpatial = (EXTRACT_CH_I(c00, 0)  + EXTRACT_CH_I(c01, 0)*2  + EXTRACT_CH_I(c02, 0)  +
                                EXTRACT_CH_I(c10, 0)*2  + EXTRACT_CH_I(c11, 0)*4  + EXTRACT_CH_I(c12, 0)*2  +
                                EXTRACT_CH_I(c20, 0)  + EXTRACT_CH_I(c21, 0)*2  + EXTRACT_CH_I(c22, 0)) >> 4;
                #undef EXTRACT_CH_I

                int currIdx = rowCurr + x;
                bool hasHistory = (m_prevFrameWidth == width && m_prevFrameHeight == height && m_prevFrameBuf.size() == totalBytes);
                if (hasHistory) {
                    const uint32_t* pPrev = reinterpret_cast<const uint32_t*>(m_prevFrameBuf.data());
                    uint32_t pPx = pPrev[currIdx];
                    int pr = (pPx >> 16) & 0xFF, pg = (pPx >> 8) & 0xFF, pb = pPx & 0xFF;
                    int diff = (std::abs(rSpatial - pr) + std::abs(gSpatial - pg) + std::abs(bSpatial - pb)) / 3;
                    if (diff < 40) {
                        rSpatial = (rSpatial * 60 + pr * 40) / 100;
                        gSpatial = (gSpatial * 60 + pg * 40) / 100;
                        bSpatial = (bSpatial * 60 + pb * 40) / 100;
                    }
                }
                dst[currIdx] = (a << 24) | (rSpatial << 16) | (gSpatial << 8) | bSpatial;
            } else if (shader == SHADER_WARP_SHARP) {
                // PotPlayer WarpSharp Edge Clarity:
                // Gradient-adaptive sharpening that enhances line clarity without adding noise to flat areas
                #define EXTRACT_CH_D(c, s) ((int)((c >> s) & 0xFF))
                int gxR = (EXTRACT_CH_D(c02, 16) + 2*EXTRACT_CH_D(c12, 16) + EXTRACT_CH_D(c22, 16)) -
                          (EXTRACT_CH_D(c00, 16) + 2*EXTRACT_CH_D(c10, 16) + EXTRACT_CH_D(c20, 16));
                int gyR = (EXTRACT_CH_D(c20, 16) + 2*EXTRACT_CH_D(c21, 16) + EXTRACT_CH_D(c22, 16)) -
                          (EXTRACT_CH_D(c00, 16) + 2*EXTRACT_CH_D(c01, 16) + EXTRACT_CH_D(c02, 16));
                int grad = (std::abs(gxR) + std::abs(gyR)) >> 2;

                int r11 = EXTRACT_CH_D(c11, 16), g11 = EXTRACT_CH_D(c11, 8), b11 = EXTRACT_CH_D(c11, 0);
                if (grad > 8 && grad < 90) { // Enhance true contours, skip flat noise
                    int lapR = 4*r11 - EXTRACT_CH_D(c01, 16) - EXTRACT_CH_D(c10, 16) - EXTRACT_CH_D(c12, 16) - EXTRACT_CH_D(c21, 16);
                    int lapG = 4*g11 - EXTRACT_CH_D(c01, 8)  - EXTRACT_CH_D(c10, 8)  - EXTRACT_CH_D(c12, 8)  - EXTRACT_CH_D(c21, 8);
                    int lapB = 4*b11 - EXTRACT_CH_D(c01, 0)  - EXTRACT_CH_D(c10, 0)  - EXTRACT_CH_D(c12, 0)  - EXTRACT_CH_D(c21, 0);
                    int r = (std::max)(0, (std::min)(255, r11 + (lapR * 35) / 100));
                    int g = (std::max)(0, (std::min)(255, g11 + (lapG * 35) / 100));
                    int b = (std::max)(0, (std::min)(255, b11 + (lapB * 35) / 100));
                    dst[rowCurr + x] = (a << 24) | (r << 16) | (g << 8) | b;
                } else {
                    dst[rowCurr + x] = c11;
                }
                #undef EXTRACT_CH_D
            } else if (shader == SHADER_EMBOSS) {
                // PotPlayer Emboss Relief Kernel from Emboss.txt:
                #define EXTRACT_CH_D(c, s) ((int)((c >> s) & 0xFF))
                int rDiff = (EXTRACT_CH_D(c00, 16)*2 + EXTRACT_CH_D(c01, 16) + EXTRACT_CH_D(c10, 16)) -
                            (EXTRACT_CH_D(c22, 16)*2 + EXTRACT_CH_D(c21, 16) + EXTRACT_CH_D(c12, 16)) + 128;
                int gDiff = (EXTRACT_CH_D(c00, 8)*2 + EXTRACT_CH_D(c01, 8) + EXTRACT_CH_D(c10, 8)) -
                            (EXTRACT_CH_D(c22, 8)*2 + EXTRACT_CH_D(c21, 8) + EXTRACT_CH_D(c12, 8)) + 128;
                int bDiff = (EXTRACT_CH_D(c00, 0)*2 + EXTRACT_CH_D(c01, 0) + EXTRACT_CH_D(c10, 0)) -
                            (EXTRACT_CH_D(c22, 0)*2 + EXTRACT_CH_D(c21, 0) + EXTRACT_CH_D(c12, 0)) + 128;
                #undef EXTRACT_CH_D

                int r = (std::max)(0, (std::min)(255, rDiff));
                int g = (std::max)(0, (std::min)(255, gDiff));
                int b = (std::max)(0, (std::min)(255, bDiff));
                dst[rowCurr + x] = (a << 24) | (r << 16) | (g << 8) | b;
            } else if (shader == SHADER_CONTOUR) {
                // KMPlayer Contour / Cartoon Outline Kernel (Laplacian differential)
                #define EXTRACT_CH_D(c, s) ((int)((c >> s) & 0xFF))
                int rDiff = std::abs(4 * EXTRACT_CH_D(c11, 16) - EXTRACT_CH_D(c01, 16) - EXTRACT_CH_D(c10, 16) - EXTRACT_CH_D(c12, 16) - EXTRACT_CH_D(c21, 16));
                int gDiff = std::abs(4 * EXTRACT_CH_D(c11, 8)  - EXTRACT_CH_D(c01, 8)  - EXTRACT_CH_D(c10, 8)  - EXTRACT_CH_D(c12, 8)  - EXTRACT_CH_D(c21, 8));
                int bDiff = std::abs(4 * EXTRACT_CH_D(c11, 0)  - EXTRACT_CH_D(c01, 0)  - EXTRACT_CH_D(c10, 0)  - EXTRACT_CH_D(c12, 0)  - EXTRACT_CH_D(c21, 0));
                #undef EXTRACT_CH_D
                int edge = (rDiff + gDiff + bDiff) / 3;
                if (edge > 28) {
                    dst[rowCurr + x] = (a << 24) | 0x000000; // Deep ink outline
                } else {
                    dst[rowCurr + x] = (a << 24) | (c11 & 0x00FFFFFF); // Cel fill
                }
            } else if (shader == SHADER_BRAVIA_ENGINE) {
                // SONY MOBILE BRAVIA ENGINE 1:
                // 1. Dynamic S-Curve Contrast + 2. Live Colour Saturation + 3. Unsharp Masking
                #define EXTRACT_CH_F(c, s) (float)((c >> s) & 0xFF)
                float r11 = EXTRACT_CH_F(c11, 16), g11 = EXTRACT_CH_F(c11, 8), b11 = EXTRACT_CH_F(c11, 0);

                // High-pass edge detail
                float rNeighbors = (EXTRACT_CH_F(c00, 16) + EXTRACT_CH_F(c01, 16) + EXTRACT_CH_F(c02, 16) +
                                    EXTRACT_CH_F(c10, 16)                          + EXTRACT_CH_F(c12, 16) +
                                    EXTRACT_CH_F(c20, 16) + EXTRACT_CH_F(c21, 16) + EXTRACT_CH_F(c22, 16));
                float gNeighbors = (EXTRACT_CH_F(c00, 8)  + EXTRACT_CH_F(c01, 8)  + EXTRACT_CH_F(c02, 8)  +
                                    EXTRACT_CH_F(c10, 8)                           + EXTRACT_CH_F(c12, 8)  +
                                    EXTRACT_CH_F(c20, 8)  + EXTRACT_CH_F(c21, 8)  + EXTRACT_CH_F(c22, 8));
                float bNeighbors = (EXTRACT_CH_F(c00, 0)  + EXTRACT_CH_F(c01, 0)  + EXTRACT_CH_F(c02, 0)  +
                                    EXTRACT_CH_F(c10, 0)                           + EXTRACT_CH_F(c12, 0)  +
                                    EXTRACT_CH_F(c20, 0)  + EXTRACT_CH_F(c21, 0)  + EXTRACT_CH_F(c22, 0));

                float rSharp = r11 * 1.35f - 0.04375f * rNeighbors;
                float gSharp = g11 * 1.35f - 0.04375f * gNeighbors;
                float bSharp = b11 * 1.35f - 0.04375f * bNeighbors;

                // Dynamic S-Curve Luminance Mapping
                float Y = 0.299f * rSharp + 0.587f * gSharp + 0.114f * bSharp;
                float Ynorm = (std::max)(0.0f, (std::min)(1.0f, Y / 255.0f));
                float Ycurved = Ynorm * Ynorm * (3.0f - 2.0f * Ynorm); // S-curve smoothstep
                float cScale = (Ynorm > 0.001f) ? (Ycurved / Ynorm) : 1.0f;

                float rTone = rSharp * cScale;
                float gTone = gSharp * cScale;
                float bTone = bSharp * cScale;
                float Yt = 0.299f * rTone + 0.587f * gTone + 0.114f * bTone;

                // Live Colour Creation / Saturation (boost greens and blues, protect skin tones)
                bool isSkinTone = (r11 > g11 && g11 > b11 && (r11 - b11) < 85.0f && Y > 45.0f && Y < 215.0f);
                float satBoost = isSkinTone ? 1.05f : 1.22f;

                float rFinal = (rTone - Yt) * satBoost + Yt;
                float gFinal = (gTone - Yt) * (isSkinTone ? 1.05f : 1.25f) + Yt;
                float bFinal = (bTone - Yt) * (isSkinTone ? 1.05f : 1.26f) + Yt;

                int r = (std::max)(0, (std::min)(255, (int)(rFinal + 0.5f)));
                int g = (std::max)(0, (std::min)(255, (int)(gFinal + 0.5f)));
                int b = (std::max)(0, (std::min)(255, (int)(bFinal + 0.5f)));
                dst[rowCurr + x] = (a << 24) | (r << 16) | (g << 8) | b;
                #undef EXTRACT_CH_F
            } else if (shader == SHADER_BRAVIA_ENGINE_2) {
                // SONY MOBILE BRAVIA ENGINE 2 (IQI2 Engine from Xperia Album):
                // Adaptive 256-level Tone Curve + Triluminos Vivid Gamut + Noise Filtered Edge Sharpening
                #define EXTRACT_CH_F(c, s) (float)((c >> s) & 0xFF)
                float r11 = EXTRACT_CH_F(c11, 16), g11 = EXTRACT_CH_F(c11, 8), b11 = EXTRACT_CH_F(c11, 0);

                // Local contrast & texture variance check
                float rLap = std::abs(4.0f * r11 - EXTRACT_CH_F(c01, 16) - EXTRACT_CH_F(c10, 16) - EXTRACT_CH_F(c12, 16) - EXTRACT_CH_F(c21, 16));
                float gLap = std::abs(4.0f * g11 - EXTRACT_CH_F(c01, 8)  - EXTRACT_CH_F(c10, 8)  - EXTRACT_CH_F(c12, 8)  - EXTRACT_CH_F(c21, 8));
                float bLap = std::abs(4.0f * b11 - EXTRACT_CH_F(c01, 0)  - EXTRACT_CH_F(c10, 0)  - EXTRACT_CH_F(c12, 0)  - EXTRACT_CH_F(c21, 0));
                float edgeMag = (rLap + gLap + bLap) / 3.0f;

                float rSharp, gSharp, bSharp;
                if (edgeMag > 8.0f) {
                    // True edge / texture detail: enhance sharpness
                    rSharp = r11 * 1.48f - 0.06f * (EXTRACT_CH_F(c01, 16) + EXTRACT_CH_F(c10, 16) + EXTRACT_CH_F(c12, 16) + EXTRACT_CH_F(c21, 16));
                    gSharp = g11 * 1.48f - 0.06f * (EXTRACT_CH_F(c01, 8)  + EXTRACT_CH_F(c10, 8)  + EXTRACT_CH_F(c12, 8)  + EXTRACT_CH_F(c21, 8));
                    bSharp = b11 * 1.48f - 0.06f * (EXTRACT_CH_F(c01, 0)  + EXTRACT_CH_F(c10, 0)  + EXTRACT_CH_F(c12, 0)  + EXTRACT_CH_F(c21, 0));
                } else {
                    // Flat gradient surface: gentle noise reduction to eliminate compression blocking
                    rSharp = (r11 * 2.0f + EXTRACT_CH_F(c01, 16) + EXTRACT_CH_F(c10, 16) + EXTRACT_CH_F(c12, 16) + EXTRACT_CH_F(c21, 16)) / 6.0f;
                    gSharp = (g11 * 2.0f + EXTRACT_CH_F(c01, 8)  + EXTRACT_CH_F(c10, 8)  + EXTRACT_CH_F(c12, 8)  + EXTRACT_CH_F(c21, 8)) / 6.0f;
                    bSharp = (b11 * 2.0f + EXTRACT_CH_F(c01, 0)  + EXTRACT_CH_F(c10, 0)  + EXTRACT_CH_F(c12, 0)  + EXTRACT_CH_F(c21, 0)) / 6.0f;
                }

                // Dynamic Black Level Expansion + High-Key Tone Preservation (BRAVIA 2 S-Curve)
                float Y = 0.299f * rSharp + 0.587f * gSharp + 0.114f * bSharp;
                float Ynorm = (std::max)(0.0f, (std::min)(1.0f, Y / 255.0f));
                float Ycurved;
                if (Ynorm < 0.25f) {
                    Ycurved = Ynorm * Ynorm * 2.0f; // Deep rich blacks
                } else if (Ynorm > 0.75f) {
                    float inv = 1.0f - Ynorm;
                    Ycurved = 1.0f - (inv * inv * 2.0f); // High-key contrast
                } else {
                    Ycurved = Ynorm * Ynorm * (3.15f - 2.15f * Ynorm);
                }
                float cScale = (Ynorm > 0.001f) ? (Ycurved / Ynorm) : 1.0f;

                float rTone = rSharp * cScale;
                float gTone = gSharp * cScale;
                float bTone = bSharp * cScale;
                float Yt = 0.299f * rTone + 0.587f * gTone + 0.114f * bTone;

                // Sony Triluminos Color Engine (Selective Memory Color Enhancement)
                bool isSkinTone = (r11 > g11 && g11 > b11 && (r11 - b11) < 80.0f && Y > 50.0f && Y < 220.0f);
                bool isFoliage = (g11 > r11 && g11 > b11);
                bool isSkyBlue = (b11 > r11 && (b11 - r11) > 20.0f);

                float rBoost = isSkinTone ? 1.03f : (isSkyBlue ? 1.15f : 1.25f);
                float gBoost = isSkinTone ? 1.03f : (isFoliage ? 1.34f : 1.25f);
                float bBoost = isSkinTone ? 1.03f : (isSkyBlue ? 1.35f : 1.25f);

                float rFinal = (rTone - Yt) * rBoost + Yt;
                float gFinal = (gTone - Yt) * gBoost + Yt;
                float bFinal = (bTone - Yt) * bBoost + Yt;

                int r = (std::max)(0, (std::min)(255, (int)(rFinal + 0.5f)));
                int g = (std::max)(0, (std::min)(255, (int)(gFinal + 0.5f)));
                int b = (std::max)(0, (std::min)(255, (int)(bFinal + 0.5f)));
                dst[rowCurr + x] = (a << 24) | (r << 16) | (g << 8) | b;
                #undef EXTRACT_CH_F
            } else if (shader == SHADER_X_REALITY) {
                // SONY X-REALITY FOR MOBILE:
                // Super Resolution Texture Synthesis + Multi-Band Detail Reconstruction + Anti-Ringing
                #define EXTRACT_CH_F(c, s) (float)((c >> s) & 0xFF)
                float r11 = EXTRACT_CH_F(c11, 16), g11 = EXTRACT_CH_F(c11, 8), b11 = EXTRACT_CH_F(c11, 0);

                // Laplacian 2nd order high-pass filter for micro-texture detail
                float rLap = 4.0f * r11 - EXTRACT_CH_F(c01, 16) - EXTRACT_CH_F(c10, 16) - EXTRACT_CH_F(c12, 16) - EXTRACT_CH_F(c21, 16);
                float gLap = 4.0f * g11 - EXTRACT_CH_F(c01, 8)  - EXTRACT_CH_F(c10, 8)  - EXTRACT_CH_F(c12, 8)  - EXTRACT_CH_F(c21, 8);
                float bLap = 4.0f * b11 - EXTRACT_CH_F(c01, 0)  - EXTRACT_CH_F(c10, 0)  - EXTRACT_CH_F(c12, 0)  - EXTRACT_CH_F(c21, 0);

                // Anti-ringing clamp: don't let sharpened micro-detail exceed local min/max
                float rMin = (std::min)({ EXTRACT_CH_F(c01, 16), EXTRACT_CH_F(c10, 16), EXTRACT_CH_F(c12, 16), EXTRACT_CH_F(c21, 16) });
                float rMax = (std::max)({ EXTRACT_CH_F(c01, 16), EXTRACT_CH_F(c10, 16), EXTRACT_CH_F(c12, 16), EXTRACT_CH_F(c21, 16) });
                float gMin = (std::min)({ EXTRACT_CH_F(c01, 8),  EXTRACT_CH_F(c10, 8),  EXTRACT_CH_F(c12, 8),  EXTRACT_CH_F(c21, 8) });
                float gMax = (std::max)({ EXTRACT_CH_F(c01, 8),  EXTRACT_CH_F(c10, 8),  EXTRACT_CH_F(c12, 8),  EXTRACT_CH_F(c21, 8) });
                float bMin = (std::min)({ EXTRACT_CH_F(c01, 0),  EXTRACT_CH_F(c10, 0),  EXTRACT_CH_F(c12, 0),  EXTRACT_CH_F(c21, 0) });
                float bMax = (std::max)({ EXTRACT_CH_F(c01, 0),  EXTRACT_CH_F(c10, 0),  EXTRACT_CH_F(c12, 0),  EXTRACT_CH_F(c21, 0) });

                float rDetail = (std::max)(rMin - 8.0f, (std::min)(rMax + 8.0f, r11 + rLap * 0.42f));
                float gDetail = (std::max)(gMin - 8.0f, (std::min)(gMax + 8.0f, g11 + gLap * 0.42f));
                float bDetail = (std::max)(bMin - 8.0f, (std::min)(bMax + 8.0f, b11 + bLap * 0.42f));

                // Super Resolution Contrast Curve
                float Y = 0.299f * rDetail + 0.587f * gDetail + 0.114f * bDetail;
                float Ynorm = (std::max)(0.0f, (std::min)(1.0f, Y / 255.0f));
                float Ycurved = Ynorm * Ynorm * (3.12f - 2.12f * Ynorm);
                float cScale = (Ynorm > 0.001f) ? (Ycurved / Ynorm) : 1.0f;

                float rTone = rDetail * cScale;
                float gTone = gDetail * cScale;
                float bTone = bDetail * cScale;
                float Yt = 0.299f * rTone + 0.587f * gTone + 0.114f * bTone;

                // Triluminos Memory Color Creation
                bool isSkinTone = (r11 > g11 && g11 > b11 && (r11 - b11) < 80.0f && Y > 50.0f && Y < 220.0f);
                float sat = isSkinTone ? 1.04f : 1.28f;

                float rFinal = (rTone - Yt) * sat + Yt;
                float gFinal = (gTone - Yt) * sat + Yt;
                float bFinal = (bTone - Yt) * sat + Yt;

                int r = (std::max)(0, (std::min)(255, (int)(rFinal + 0.5f)));
                int g = (std::max)(0, (std::min)(255, (int)(gFinal + 0.5f)));
                int b = (std::max)(0, (std::min)(255, (int)(bFinal + 0.5f)));
                dst[rowCurr + x] = (a << 24) | (r << 16) | (g << 8) | b;
                #undef EXTRACT_CH_F
            }
        }
    }

    if (shader == SHADER_TRUETHEATER_LIGHTING) {
        // CyberLink PowerDVD TrueTheater Lighting & CLEV (Dynamic Contrast & Shadow Detail)
        int total = width * height;
        for (int i = 0; i < total; i++) {
            uint32_t px = src[i];
            uint8_t a = (px >> 24) & 0xFF;
            float r = (float)((px >> 16) & 0xFF);
            float g = (float)((px >> 8) & 0xFF);
            float b = (float)(px & 0xFF);

            float Y = 0.299f * r + 0.587f * g + 0.114f * b;
            float yNorm = Y / 255.0f;
            // Adaptive S-curve with midtone luma lift
            float yBoost = yNorm + 0.16f * sinf(3.14159265f * yNorm) * (1.0f - 0.45f * yNorm);
            float scale = (Y > 1.0f) ? (yBoost * 255.0f / Y) : 1.0f;

            // 8% vibrance lift
            float rOut = (r - Y) * 1.08f + Y * scale;
            float gOut = (g - Y) * 1.08f + Y * scale;
            float bOut = (b - Y) * 1.08f + Y * scale;

            int ir = (std::max)(0, (std::min)(255, (int)(rOut + 0.5f)));
            int ig = (std::max)(0, (std::min)(255, (int)(gOut + 0.5f)));
            int ib = (std::max)(0, (std::min)(255, (int)(bOut + 0.5f)));
            dst[i] = (a << 24) | (ir << 16) | (ig << 8) | ib;
        }
        return;
    }

    if (shader == SHADER_35MM_FILM_GRAIN) {
        // Sonic CinePlayer 35mm Celluloid Film Grain Simulation
        static uint32_t s_grainFrame = 0;
        s_grainFrame++;
        uint32_t fSeed = s_grainFrame * 1664525u + 1013904223u;

        for (int y = 0; y < height; y++) {
            int rowOffset = y * width;
            uint32_t ySeed = fSeed ^ (uint32_t)(y * 1999);
            for (int x = 0; x < width; x++) {
                uint32_t px = src[rowOffset + x];
                uint8_t a = (px >> 24) & 0xFF;
                int r = (px >> 16) & 0xFF;
                int g = (px >> 8) & 0xFF;
                int b = px & 0xFF;

                // High-performance Xorshift hash
                uint32_t h = ySeed ^ (uint32_t)(x * 7919);
                h ^= (h << 13); h ^= (h >> 17); h ^= (h << 5);
                int grain = ((int)(h & 0x1F) - 15); // -15 to +16

                // Film grain is most prominent in midtones, subtle in highlights
                int Y = (r * 77 + g * 150 + b * 29) >> 8;
                float weight = 1.0f - fabsf((float)Y - 110.0f) / 140.0f;
                if (weight < 0.2f) weight = 0.2f;

                int gVal = (int)(grain * weight);
                r = (std::max)(0, (std::min)(255, r + gVal));
                g = (std::max)(0, (std::min)(255, g + gVal));
                b = (std::max)(0, (std::min)(255, b + gVal));
                dst[rowOffset + x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
        return;
    }

    if (shader == SHADER_AMD_CAS) {
        // AMD FidelityFX Contrast-Adaptive Sharpening (5-tap cross kernel, halo-free)
        const float sharpness = 0.78f;
        for (int y = 1; y < height - 1; y++) {
            int row = y * width;
            for (int x = 1; x < width - 1; x++) {
                uint32_t pc = src[row + x];
                uint32_t pn = src[row - width + x];
                uint32_t ps = src[row + width + x];
                uint32_t pw = src[row + x - 1];
                uint32_t pe = src[row + x + 1];

                uint8_t a = (pc >> 24) & 0xFF;
                int outCh[3];
                for (int ch = 0; ch < 3; ch++) {
                    int shift = (2 - ch) * 8;
                    int c = (int)((pc >> shift) & 0xFF);
                    int n = (int)((pn >> shift) & 0xFF);
                    int s = (int)((ps >> shift) & 0xFF);
                    int w = (int)((pw >> shift) & 0xFF);
                    int e = (int)((pe >> shift) & 0xFF);

                    int mn = (std::min)(c, (std::min)((std::min)(n, s), (std::min)(w, e)));
                    int mx = (std::max)(c, (std::max)((std::max)(n, s), (std::max)(w, e)));
                    float distToEdge = (float)(std::min)(mn, 255 - mx) / (float)(std::max)(1, mx);
                    float wFactor = -sqrtf((std::max)(0.0f, distToEdge)) * (sharpness * 0.22f);
                    float val = (c + wFactor * (float)(n + s + w + e)) / (1.0f + 4.0f * wFactor);
                    outCh[ch] = (std::max)(0, (std::min)(255, (int)(val + 0.5f)));
                }
                dst[row + x] = (a << 24) | (outCh[0] << 16) | (outCh[1] << 8) | outCh[2];
            }
        }
        return;
    }

    if (shader == SHADER_ANIME4K_RESTORE) {
        // Anime4K-style thin-line edge restoration + vibrant clean chroma clarity
        for (int y = 1; y < height - 1; y++) {
            int row = y * width;
            for (int x = 1; x < width - 1; x++) {
                auto lumaAt = [&](int idx) -> int {
                    uint32_t p = src[idx];
                    return ((((p >> 16) & 0xFF) * 77) + (((p >> 8) & 0xFF) * 150) + ((p & 0xFF) * 29)) >> 8;
                };
                int yc = lumaAt(row + x);
                int yn = lumaAt(row - width + x);
                int ys = lumaAt(row + width + x);
                int yw = lumaAt(row + x - 1);
                int ye = lumaAt(row + x + 1);
                int gx = ye - yw;
                int gy = ys - yn;
                int grad = (int)sqrtf((float)(gx * gx + gy * gy));

                uint32_t pc = src[row + x];
                uint8_t a = (pc >> 24) & 0xFF;
                int r = (pc >> 16) & 0xFF;
                int g = (pc >> 8) & 0xFF;
                int b = pc & 0xFF;

                // Darken ink outlines slightly & crisp bright edges (line-thinning feel)
                if (grad > 24) {
                    int avgNbr = (yn + ys + yw + ye) >> 2;
                    int delta = (yc < avgNbr) ? -(std::min)(28, grad / 3) : (std::min)(22, grad / 4);
                    r = (std::max)(0, (std::min)(255, r + delta));
                    g = (std::max)(0, (std::min)(255, g + delta));
                    b = (std::max)(0, (std::min)(255, b + delta));
                } else {
                    // Subtle anime cel vibrancy on flat shaded regions
                    int avg = (r + g + b) / 3;
                    r = (std::max)(0, (std::min)(255, avg + (int)((r - avg) * 1.12f)));
                    g = (std::max)(0, (std::min)(255, avg + (int)((g - avg) * 1.12f)));
                    b = (std::max)(0, (std::min)(255, avg + (int)((b - avg) * 1.12f)));
                }
                dst[row + x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
        return;
    }

    if (shader == SHADER_3DNR) {
        if (m_prevFrameBuf.size() != totalBytes) m_prevFrameBuf.resize(totalBytes);
        memcpy(m_prevFrameBuf.data(), pData, totalBytes);
        m_prevFrameWidth = width;
        m_prevFrameHeight = height;
    }
}

const wchar_t* CVideoRenderer::GetDeinterlaceModeName(DeinterlaceMode mode) {
    switch (mode) {
    case DEINTERLACE_BLEND:  return L"KMPlayer Field Blend";
    case DEINTERLACE_BOB:    return L"KMPlayer Bob (Line Doubler)";
    case DEINTERLACE_LINEAR: return L"KMPlayer Linear Adaptive";
    default: return L"Off (Progressive)";
    }
}

const wchar_t* CVideoRenderer::CycleDeinterlaceMode() {
    int next = ((int)m_deinterlaceMode.load() + 1) % (int)DEINTERLACE_COUNT;
    SetDeinterlaceMode((DeinterlaceMode)next);
    return GetDeinterlaceModeName((DeinterlaceMode)next);
}

void CVideoRenderer::AdjustZoom(float delta) {
    float cur = m_zoomFactor.load() + delta;
    m_zoomFactor = (std::max)(0.25f, (std::min)(10.0f, cur));
    if (fabs(m_zoomFactor.load() - 1.0f) < 0.01f) {
        m_zoomFactor = 1.0f;
        m_panOffsetX = 0;
        m_panOffsetY = 0;
    }
}

void CVideoRenderer::AdjustZoomAt(float delta, int mouseX, int mouseY, int winW, int winH) {
    float oldZoom = m_zoomFactor.load();
    float newZoom = (std::max)(0.25f, (std::min)(10.0f, oldZoom + delta));
    if (fabs(newZoom - 1.0f) < 0.01f) {
        ResetPanAndScan();
        return;
    }
    if (oldZoom > 0.001f) {
        int cx = winW / 2;
        int cy = winH / 2;
        int curPanX = m_panOffsetX.load();
        int curPanY = m_panOffsetY.load();
        float ratio = newZoom / oldZoom;
        int newPanX = (int)((mouseX - cx) - (float)(mouseX - cx - curPanX) * ratio);
        int newPanY = (int)((mouseY - cy) - (float)(mouseY - cy - curPanY) * ratio);
        m_panOffsetX = newPanX;
        m_panOffsetY = newPanY;
    }
    m_zoomFactor = newZoom;
}

void CVideoRenderer::SetZoom(float zoom) {
    m_zoomFactor = (std::max)(0.25f, (std::min)(10.0f, zoom));
    if (fabs(m_zoomFactor.load() - 1.0f) < 0.01f) {
        m_zoomFactor = 1.0f;
        m_panOffsetX = 0;
        m_panOffsetY = 0;
    }
}

void CVideoRenderer::AdjustPan(int deltaX, int deltaY) {
    m_panOffsetX += deltaX;
    m_panOffsetY += deltaY;
}

void CVideoRenderer::ResetPanAndScan() {
    m_zoomFactor = 1.0f;
    m_panOffsetX = 0;
    m_panOffsetY = 0;
}

void CVideoRenderer::SetStabilizationMode(StabilizationMode mode) {
    m_stabMode = mode;
    if (mode == STAB_OFF) {
        ResetStabilizer();
    }
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

const wchar_t* CVideoRenderer::CycleStabilizationMode() {
    int next = ((int)m_stabMode.load() + 1) % (int)STAB_COUNT;
    SetStabilizationMode((StabilizationMode)next);
    return GetStabilizationModeName((StabilizationMode)next);
}

const wchar_t* CVideoRenderer::GetStabilizationModeName(StabilizationMode mode) {
    switch (mode) {
    case STAB_SMOOTH: return L"Smooth Handheld (10% Overscan)";
    case STAB_STRONG: return L"Cinema Tripod / Strong (18% Overscan)";
    default:          return L"Off";
    }
}

void CVideoRenderer::ResetStabilizer() {
    std::lock_guard<std::mutex> lock(m_renderLock);
    m_stabHasPrev = false;
    m_stabOffsetX = 0.0f;
    m_stabOffsetY = 0.0f;
    m_interpPrevFrame.clear();
    m_svpInterpOut.clear();
    m_svpPrevLuma.clear();
    m_svpCurLuma.clear();
    m_svpHasFlow = false;
    m_svpSceneCut = false;
    m_bbTop = m_bbBottom = m_bbLeft = m_bbRight = 0;
    m_lightInitialized = false;
}

void CVideoRenderer::UpdateStabilization(const uint8_t* pData, int width, int height) {
    StabilizationMode mode = m_stabMode.load();
    if (mode == STAB_OFF || !pData || width < 64 || height < 64) {
        m_stabHasPrev = false;
        m_stabOffsetX = 0.0f;
        m_stabOffsetY = 0.0f;
        return;
    }

    const int W = STAB_W;
    const int H = STAB_H;
    const int HW = W / 2; // 48
    const int HH = H / 2; // 27

    if ((int)m_stabCurLuma.size() != W * H) {
        m_stabCurLuma.resize(W * H);
        m_stabPrevLuma.resize(W * H);
        m_stabCurHalf.resize(HW * HH);
        m_stabPrevHalf.resize(HW * HH);
        m_stabHasPrev = false;
    }

    // 1. Downsample BGRA frame to 96x54 grayscale luma grid (2x2 box sample for noise immunity)
    const uint32_t* src32 = reinterpret_cast<const uint32_t*>(pData);
    for (int y = 0; y < H; y++) {
        int sy0 = (y * height) / H;
        int sy1 = (std::min)(height - 1, sy0 + (std::max)(1, height / (H * 2)));
        const uint32_t* row0 = src32 + (size_t)sy0 * width;
        const uint32_t* row1 = src32 + (size_t)sy1 * width;
        uint8_t* dstRow = m_stabCurLuma.data() + y * W;
        for (int x = 0; x < W; x++) {
            int sx0 = (x * width) / W;
            int sx1 = (std::min)(width - 1, sx0 + (std::max)(1, width / (W * 2)));
            auto pxLuma = [](uint32_t px) -> int {
                int r = (px >> 16) & 0xFF;
                int g = (px >> 8) & 0xFF;
                int b = px & 0xFF;
                return (r + (g << 1) + b) >> 2;
            };
            int sum = pxLuma(row0[sx0]) + pxLuma(row0[sx1]) + pxLuma(row1[sx0]) + pxLuma(row1[sx1]);
            dstRow[x] = (uint8_t)(sum >> 2);
        }
    }

    // 2. Build 48x27 coarse pyramid level
    for (int y = 0; y < HH; y++) {
        const uint8_t* r0 = m_stabCurLuma.data() + (y * 2) * W;
        const uint8_t* r1 = m_stabCurLuma.data() + (y * 2 + 1) * W;
        uint8_t* d = m_stabCurHalf.data() + y * HW;
        for (int x = 0; x < HW; x++) {
            int x2 = x * 2;
            d[x] = (uint8_t)((r0[x2] + r0[x2 + 1] + r1[x2] + r1[x2 + 1]) >> 2);
        }
    }

    if (!m_stabHasPrev) {
        m_stabPrevLuma.swap(m_stabCurLuma);
        m_stabPrevHalf.swap(m_stabCurHalf);
        m_stabHasPrev = true;
        m_stabOffsetX = 0.0f;
        m_stabOffsetY = 0.0f;
        return;
    }

    // 3. Coarse 2D global motion search on 48x27 (dx in [-7..7], dy in [-5..5])
    int coarseDx = 0, coarseDy = 0;
    int bestCoarseSad = 0x7FFFFFFF;
    const int cX0 = 9, cX1 = HW - 9;
    const int cY0 = 6, cY1 = HH - 6;

    for (int dy = -5; dy <= 5; dy++) {
        for (int dx = -7; dx <= 7; dx++) {
            int sad = 0;
            for (int y = cY0; y < cY1; y++) {
                const uint8_t* curRow = m_stabCurHalf.data() + y * HW;
                const uint8_t* prevRow = m_stabPrevHalf.data() + (y - dy) * HW;
                for (int x = cX0; x < cX1; x++) {
                    sad += std::abs((int)curRow[x] - (int)prevRow[x - dx]);
                }
            }
            // Tiny preference for zero motion to avoid wandering on static shots
            sad += (std::abs(dx) + std::abs(dy)) * 8;
            if (sad < bestCoarseSad) {
                bestCoarseSad = sad;
                coarseDx = dx;
                coarseDy = dy;
            }
        }
    }

    // 4. Multi-patch fine 96x54 refinement with parabolic sub-pixel estimation & median outlier rejection
    int baseDx = coarseDx * 2;
    int baseDy = coarseDy * 2;

    const int patchCX[3] = { 28, 48, 68 };
    const int patchCY[3] = { 17, 27, 37 };
    const int rx = 8, ry = 5;

    float vecDx[9], vecDy[9];
    int validPatches = 0;
    float totalMeanErr = 0.0f;

    for (int py = 0; py < 3; py++) {
        for (int px = 0; px < 3; px++) {
            int cx = patchCX[px];
            int cy = patchCY[py];

            // Skip low-contrast flat patches (sky, solid wall)
            int minL = 255, maxL = 0;
            for (int y = cy - ry; y <= cy + ry; y += 2) {
                const uint8_t* r = m_stabCurLuma.data() + y * W;
                for (int x = cx - rx; x <= cx + rx; x += 2) {
                    int v = r[x];
                    if (v < minL) minL = v;
                    if (v > maxL) maxL = v;
                }
            }
            if (maxL - minL < 14) continue;

            int gridSad[5][5];
            int bestOx = 0, bestOy = 0;
            int bestSad = 0x7FFFFFFF;

            for (int oy = -2; oy <= 2; oy++) {
                int dy = baseDy + oy;
                for (int ox = -2; ox <= 2; ox++) {
                    int dx = baseDx + ox;
                    if (cx - rx - dx < 0 || cx + rx - dx >= W || cy - ry - dy < 0 || cy + ry - dy >= H) {
                        gridSad[oy + 2][ox + 2] = 0x3FFFFFFF;
                        continue;
                    }
                    int sad = 0;
                    for (int y = cy - ry; y <= cy + ry; y++) {
                        const uint8_t* cRow = m_stabCurLuma.data() + y * W;
                        const uint8_t* pRow = m_stabPrevLuma.data() + (y - dy) * W;
                        for (int x = cx - rx; x <= cx + rx; x++) {
                            sad += std::abs((int)cRow[x] - (int)pRow[x - dx]);
                        }
                    }
                    gridSad[oy + 2][ox + 2] = sad;
                    if (sad < bestSad) {
                        bestSad = sad;
                        bestOx = ox;
                        bestOy = oy;
                    }
                }
            }

            if (bestSad >= 0x3FFFFFFF) continue;

            // Parabolic sub-pixel interpolation around integer minimum
            float subX = 0.0f, subY = 0.0f;
            int bi = bestOx + 2, bj = bestOy + 2;
            if (bi > 0 && bi < 4) {
                float sL = (float)gridSad[bj][bi - 1];
                float sC = (float)gridSad[bj][bi];
                float sR = (float)gridSad[bj][bi + 1];
                float denom = sL - 2.0f * sC + sR;
                if (denom > 1.0f) {
                    subX = (std::max)(-0.5f, (std::min)(0.5f, 0.5f * (sL - sR) / denom));
                }
            }
            if (bj > 0 && bj < 4) {
                float sU = (float)gridSad[bj - 1][bi];
                float sC = (float)gridSad[bj][bi];
                float sD = (float)gridSad[bj + 1][bi];
                float denom = sU - 2.0f * sC + sD;
                if (denom > 1.0f) {
                    subY = (std::max)(-0.5f, (std::min)(0.5f, 0.5f * (sU - sD) / denom));
                }
            }

            vecDx[validPatches] = (float)(baseDx + bestOx) + subX;
            vecDy[validPatches] = (float)(baseDy + bestOy) + subY;
            totalMeanErr += (float)bestSad / (float)((2 * rx + 1) * (2 * ry + 1));
            validPatches++;
        }
    }

    // Swap current into previous for next frame
    m_stabPrevLuma.swap(m_stabCurLuma);
    m_stabPrevHalf.swap(m_stabCurHalf);

    if (validPatches == 0) {
        m_stabOffsetX *= 0.88f;
        m_stabOffsetY *= 0.88f;
        return;
    }

    // Scene cut / sudden flash rejection: gently center instead of snapping on a false vector
    float avgErr = totalMeanErr / (float)validPatches;
    if (avgErr > 28.0f) {
        m_stabOffsetX *= 0.50f;
        m_stabOffsetY *= 0.50f;
        return;
    }

    // Take robust median across patches (ignores foreground moving subjects!)
    std::sort(vecDx, vecDx + validPatches);
    std::sort(vecDy, vecDy + validPatches);
    float medDx = vecDx[validPatches / 2];
    float medDy = vecDy[validPatches / 2];

    // Convert motion from 96x54 thumb coordinates into full source video pixels
    float frameDx = medDx * ((float)width / (float)W);
    float frameDy = medDy * ((float)height / (float)H);

    // Virtual gimbal high-pass shake filter with smooth soft-tanh border clamping
    float stabZoom = (mode == STAB_STRONG) ? 1.18f : 1.10f;
    float decay = (mode == STAB_STRONG) ? 0.94f : 0.87f;

    // Max shift guaranteed to keep video covering 100% of viewRect with zero black edges
    float maxShiftX = (float)width  * (stabZoom - 1.0f) / (2.0f * stabZoom) * 0.94f;
    float maxShiftY = (float)height * (stabZoom - 1.0f) / (2.0f * stabZoom) * 0.94f;
    if (maxShiftX < 2.0f) maxShiftX = 2.0f;
    if (maxShiftY < 2.0f) maxShiftY = 2.0f;

    float rawX = (m_stabOffsetX - frameDx) * decay;
    float rawY = (m_stabOffsetY - frameDy) * decay;

    m_stabOffsetX = maxShiftX * tanhf(rawX / maxShiftX);
    m_stabOffsetY = maxShiftY * tanhf(rawY / maxShiftY);
}

void CVideoRenderer::ApplyDeinterlacing(uint8_t* pData, int width, int height) {
    DeinterlaceMode mode = m_deinterlaceMode.load();
    if (mode == DEINTERLACE_OFF || width <= 0 || height <= 2) return;

    uint32_t* pPixels = reinterpret_cast<uint32_t*>(pData);

    if (mode == DEINTERLACE_BLEND) {
        // KMPlayer Field Blending:
        // Averages even and odd scanlines to cancel horizontal comb artifacts
        for (int y = 0; y < height - 1; y += 2) {
            int rowEven = y * width;
            int rowOdd  = (y + 1) * width;
            for (int x = 0; x < width; x++) {
                uint32_t pxE = pPixels[rowEven + x];
                uint32_t pxO = pPixels[rowOdd + x];

                int r = (((pxE >> 16) & 0xFF) + ((pxO >> 16) & 0xFF)) >> 1;
                int g = (((pxE >> 8)  & 0xFF) + ((pxO >> 8)  & 0xFF)) >> 1;
                int b = ((pxE & 0xFF)         + (pxO & 0xFF))         >> 1;
                uint32_t blended = (pxE & 0xFF000000) | (r << 16) | (g << 8) | b;
                pPixels[rowEven + x] = blended;
                pPixels[rowOdd + x]  = blended;
            }
        }
    } else if (mode == DEINTERLACE_BOB) {
        // KMPlayer Bob (Line Doubling):
        // Reconstructs odd fields by interpolating adjacent even scanlines
        for (int y = 1; y < height - 1; y += 2) {
            int rowPrev = (y - 1) * width;
            int rowCurr = y * width;
            int rowNext = (y + 1) * width;
            for (int x = 0; x < width; x++) {
                uint32_t pPrev = pPixels[rowPrev + x];
                uint32_t pNext = pPixels[rowNext + x];

                int r = (((pPrev >> 16) & 0xFF) + ((pNext >> 16) & 0xFF)) >> 1;
                int g = (((pPrev >> 8)  & 0xFF) + ((pNext >> 8)  & 0xFF)) >> 1;
                int b = ((pPrev & 0xFF)         + (pNext & 0xFF))         >> 1;
                pPixels[rowCurr + x] = (pPrev & 0xFF000000) | (r << 16) | (g << 8) | b;
            }
        }
    } else if (mode == DEINTERLACE_LINEAR) {
        // KMPlayer Directional Motion-Adaptive Edge Interpolation
        for (int y = 1; y < height - 1; y += 2) {
            int rowPrev = (y - 1) * width;
            int rowCurr = y * width;
            int rowNext = (y + 1) * width;
            for (int x = 1; x < width - 1; x++) {
                // Check vertical vs diagonal gradients to track slanted edge motion
                int dVert = std::abs((int)((pPixels[rowPrev + x] >> 8) & 0xFF) - (int)((pPixels[rowNext + x] >> 8) & 0xFF));
                int dLeft = std::abs((int)((pPixels[rowPrev + x - 1] >> 8) & 0xFF) - (int)((pPixels[rowNext + x + 1] >> 8) & 0xFF));
                int dRight = std::abs((int)((pPixels[rowPrev + x + 1] >> 8) & 0xFF) - (int)((pPixels[rowNext + x - 1] >> 8) & 0xFF));

                uint32_t pA, pB;
                if (dLeft < dVert && dLeft < dRight) {
                    pA = pPixels[rowPrev + x - 1]; pB = pPixels[rowNext + x + 1];
                } else if (dRight < dVert && dRight < dLeft) {
                    pA = pPixels[rowPrev + x + 1]; pB = pPixels[rowNext + x - 1];
                } else {
                    pA = pPixels[rowPrev + x]; pB = pPixels[rowNext + x];
                }

                int r = (((pA >> 16) & 0xFF) + ((pB >> 16) & 0xFF)) >> 1;
                int g = (((pA >> 8)  & 0xFF) + ((pB >> 8)  & 0xFF)) >> 1;
                int b = ((pA & 0xFF)         + (pB & 0xFF))         >> 1;
                pPixels[rowCurr + x] = (pA & 0xFF000000) | (r << 16) | (g << 8) | b;
            }
        }
    }
}

void CVideoRenderer::ApplyColorAdjustments(uint8_t* pData, int width, int height) {
    int b = m_brightness.load();
    float c = m_contrast.load();
    float s = m_saturation.load();
    ColorFilterPreset filter = m_colorFilter.load();

    // Skip if all at defaults and no filter
    if (b == 0 && c == 1.0f && s == 1.0f && filter == FILTER_NORMAL) return;

    int totalPixels = width * height;
    uint32_t* pPixel = reinterpret_cast<uint32_t*>(pData);

    for (int i = 0; i < totalPixels; ++i) {
        uint32_t bgra = pPixel[i];
        int blue  = (bgra) & 0xFF;
        int green = (bgra >> 8) & 0xFF;
        int red   = (bgra >> 16) & 0xFF;
        uint32_t alpha = (bgra >> 24) & 0xFF;

        // Apply contrast & brightness
        if (c != 1.0f || b != 0) {
            red   = (int)((red - 128) * c + 128 + b);
            green = (int)((green - 128) * c + 128 + b);
            blue  = (int)((blue - 128) * c + 128 + b);
        }

        // Apply saturation
        if (s != 1.0f) {
            int gray = (red * 38 + green * 75 + blue * 15) >> 7; // Fast approx: 0.299R + 0.587G + 0.114B
            red   = (int)(gray + (red - gray) * s);
            green = (int)(gray + (green - gray) * s);
            blue  = (int)(gray + (blue - gray) * s);
        }

        // Apply Cinematic Color Filter Presets
        switch (filter) {
        case FILTER_TEAL_ORANGE: {
            int lum = (red * 54 + green * 183 + blue * 19) >> 8;
            if (lum < 128) { // Teal shadows
                int diff = 128 - lum;
                blue  = (std::min)(255, blue + diff / 4);
                green = (std::min)(255, green + diff / 8);
                red   = (std::max)(0, red - diff / 6);
            } else { // Orange highlights
                int diff = lum - 128;
                red   = (std::min)(255, red + diff / 3);
                green = (std::min)(255, green + diff / 8);
                blue  = (std::max)(0, blue - diff / 4);
            }
            break;
        }
        case FILTER_VINTAGE_WARM: {
            int r = (int)(red * 0.393f + green * 0.769f + blue * 0.189f);
            int g = (int)(red * 0.349f + green * 0.686f + blue * 0.168f);
            int bl = (int)(red * 0.272f + green * 0.534f + blue * 0.131f);
            red   = (red + r) / 2;
            green = (green + g) / 2;
            blue  = (blue + bl) / 2;
            break;
        }
        case FILTER_TECHNICOLOR: {
            red   = (std::min)(255, (int)(red * 1.25f - 10));
            green = (std::min)(255, (int)(green * 1.15f - 5));
            blue  = (std::max)(0, (int)(blue * 0.90f));
            break;
        }
        case FILTER_FILM_NOIR: {
            int gray = (red * 77 + green * 150 + blue * 29) >> 8;
            // High-contrast S-curve
            if (gray < 128) gray = (gray * gray) / 128;
            else gray = 255 - ((255 - gray) * (255 - gray)) / 128;
            red = green = blue = (std::max)(0, (std::min)(255, gray));
            break;
        }
        default:
            break;
        }

        // Clamp
        red   = (std::max)(0, (std::min)(255, red));
        green = (std::max)(0, (std::min)(255, green));
        blue  = (std::max)(0, (std::min)(255, blue));

        pPixel[i] = (alpha << 24) | (red << 16) | (green << 8) | blue;
    }
}

const wchar_t* CVideoRenderer::GetHdrToneMapModeName(HdrToneMapMode mode) {
    switch (mode) {
    case HDR_TM_AUTO_ACES:  return L"Auto HDR -> ACES Filmic";
    case HDR_TM_HABLE:      return L"HDR -> Hable / Uncharted-2";
    case HDR_TM_REINHARD:   return L"HDR -> Reinhard Extended";
    case HDR_TM_FORCE_ACES: return L"Force ACES Filmic (All Video)";
    default:                return L"Off (Pass-through)";
    }
}

const wchar_t* CVideoRenderer::CycleHdrToneMapMode() {
    int next = ((int)m_hdrToneMapMode.load() + 1) % (int)HDR_TM_COUNT;
    m_hdrToneMapMode = (HdrToneMapMode)next;
    return GetHdrToneMapModeName((HdrToneMapMode)next);
}

void CVideoRenderer::SetHdrPeakNits(float nits) {
    m_hdrPeakNits = (std::max)(200.0f, (std::min)(1000.0f, nits));
}

void CVideoRenderer::AdjustHdrPeakNits(float deltaNits) {
    SetHdrPeakNits(m_hdrPeakNits.load() + deltaNits);
}

void CVideoRenderer::RebuildHdrLut(HdrToneMapMode mode, float peakNits, int trc) {
    m_lutMode = mode;
    m_lutNits = peakNits;
    m_lutTrc = trc;

    // PQ (ST.2084) inverse EOTF constants
    const float m1 = 2610.0f / 16384.0f;
    const float m2 = 2523.0f / 32.0f;
    const float c1 = 3424.0f / 4096.0f;
    const float c2 = 2413.0f / 128.0f;
    const float c3 = 2392.0f / 128.0f;
    float exposure = 1000.0f / (std::max)(200.0f, peakNits);

    for (int i = 0; i < 256; ++i) {
        float v = (float)i / 255.0f;
        float lin = v;
        if (trc == AVCOL_TRC_SMPTE2084) {
            float vp = powf((std::max)(1e-6f, v), 1.0f / m2);
            float num = (std::max)(0.0f, vp - c1);
            float den = (std::max)(1e-6f, c2 - c3 * vp);
            lin = powf(num / den, 1.0f / m1) * 10.0f * exposure;
        } else if (trc == AVCOL_TRC_ARIB_STD_B67) {
            // HLG inverse OETF approximation
            lin = (v <= 0.5f) ? (v * v / 3.0f) : ((expf((v - 0.55991073f) / 0.17883277f) + 0.28466892f) / 12.0f);
            lin *= 2.2f * exposure;
        } else {
            // Forced ACES on SDR/untagged HDR
            lin = powf(v, 2.2f) * (exposure * 0.65f);
        }

        float mapped = lin;
        if (mode == HDR_TM_HABLE) {
            auto hable = [](float x) -> float {
                const float A = 0.15f, B = 0.50f, C = 0.10f, D = 0.20f, E = 0.02f, F = 0.30f;
                return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
            };
            float w = hable(4.0f);
            mapped = hable(lin * 2.0f) / (std::max)(1e-5f, w);
        } else if (mode == HDR_TM_REINHARD) {
            float wp2 = 9.0f;
            mapped = (lin * (1.0f + lin / wp2)) / (1.0f + lin);
        } else {
            // ACES Filmic (Narkowicz)
            mapped = (lin * (2.51f * lin + 0.03f)) / (lin * (2.43f * lin + 0.59f) + 0.14f);
        }

        mapped = (std::max)(0.0f, (std::min)(1.0f, mapped));
        // Encode to sRGB gamma
        float srgb = (mapped <= 0.0031308f) ? (12.92f * mapped) : (1.055f * powf(mapped, 1.0f / 2.4f) - 0.055f);
        int out = (int)(srgb * 255.0f + 0.5f);
        m_hdrLut[i] = (uint8_t)(std::max)(0, (std::min)(255, out));
    }
}

void CVideoRenderer::ApplyHdrToneMapping(uint8_t* pData, int width, int height, int trc) {
    HdrToneMapMode mode = m_hdrToneMapMode.load();
    if (mode == HDR_TM_OFF) return;
    bool isHdrMeta = (trc == AVCOL_TRC_SMPTE2084 || trc == AVCOL_TRC_ARIB_STD_B67);
    if (!isHdrMeta && mode != HDR_TM_FORCE_ACES) return;

    float nits = m_hdrPeakNits.load();
    if (m_lutMode != mode || fabsf(m_lutNits - nits) > 0.5f || m_lutTrc != trc) {
        RebuildHdrLut(mode, nits, trc);
    }

    int total = width * height;
    for (int i = 0; i < total; ++i) {
        uint8_t* px = pData + i * 4;
        int b = m_hdrLut[px[0]];
        int g = m_hdrLut[px[1]];
        int r = m_hdrLut[px[2]];
        // Gentle BT.2020 -> BT.709 chroma saturation lift so HDR reds/greens stay rich
        if (isHdrMeta) {
            int l = (r * 77 + g * 150 + b * 29) >> 8;
            r = (std::max)(0, (std::min)(255, l + (int)((r - l) * 1.15f)));
            g = (std::max)(0, (std::min)(255, l + (int)((g - l) * 1.15f)));
            b = (std::max)(0, (std::min)(255, l + (int)((b - l) * 1.15f)));
        }
        px[0] = (uint8_t)b;
        px[1] = (uint8_t)g;
        px[2] = (uint8_t)r;
    }
}

void CVideoRenderer::ApplyMotionInterpolation(uint8_t* pData, int width, int height) {
    SvpConfig cfg = GetSvpConfig();
    if (cfg.blackBarsMode != SVP_BB_OFF || cfg.outerLightMode != SVP_LIGHT_OFF) {
        DetectBlackBarsAndLight(pData, width, height, cfg);
    } else {
        m_bbTop = m_bbBottom = m_bbLeft = m_bbRight = 0;
    }

    if (!cfg.enabled && !m_motionInterpEnabled.load()) {
        m_svpHasFlow = false;
        return;
    }

    UpdateSvpOpticalFlow(pData, width, height);
}

void CVideoRenderer::RenderFrame(AVFrame* frame, SwsContext*& swsCtx) {
    if (!frame) return;

    int srcW = frame->width;
    int srcH = frame->height;
    if (srcW <= 0 || srcH <= 0) return;

    int trc = (int)frame->color_trc;
    bool hdrDetected = (trc == AVCOL_TRC_SMPTE2084 || trc == AVCOL_TRC_ARIB_STD_B67 ||
                        frame->color_primaries == AVCOL_PRI_BT2020);
    m_hdrContentDetected = hdrDetected;
    m_lastHdrTrc = trc;

    {
        std::lock_guard<std::mutex> lock(m_renderLock);

        bool sameSize = (m_videoWidth == srcW && m_videoHeight == srcH);
        if (!sameSize) {
            m_videoWidth = srcW;
            m_videoHeight = srcH;
            m_bmi.bmiHeader.biWidth = srcW;
            m_bmi.bmiHeader.biHeight = -srcH;
            m_interpPrevFrame.clear();
            m_interpPrevW = 0;
            m_interpPrevH = 0;
            m_svpHasFlow = false;
            if (swsCtx) {
                sws_freeContext(swsCtx);
                swsCtx = nullptr;
            }
        }

        if (!swsCtx) {
            AVPixelFormat srcFormat = (AVPixelFormat)frame->format;
            swsCtx = sws_getContext(
                srcW, srcH, srcFormat,
                srcW, srcH, AV_PIX_FMT_BGRA,
                SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        }

        if (!swsCtx) return;

        int linesize = srcW * 4;
        int bufSize = linesize * srcH;

        // Preserve previous rendered frame for SVP Optical Flow MEMC synthesis
        SvpConfig svpPre = GetSvpConfig();
        if (sameSize && (svpPre.enabled || m_motionInterpEnabled.load()) && (int)m_frameData.size() == bufSize) {
            m_interpPrevFrame = m_frameData;
            m_interpPrevW = srcW;
            m_interpPrevH = srcH;
        }

        if ((int)m_frameData.size() != bufSize) {
            m_frameData.resize(bufSize);
        }

        uint8_t* dstData[4] = { m_frameData.data(), nullptr, nullptr, nullptr };
        int dstLinesize[4] = { linesize, 0, 0, 0 };

        sws_scale(swsCtx, frame->data, frame->linesize, 0, srcH, dstData, dstLinesize);
        ApplyHdrToneMapping(m_frameData.data(), srcW, srcH, trc);
        ApplyDeinterlacing(m_frameData.data(), srcW, srcH);
        UpdateStabilization(m_frameData.data(), srcW, srcH);
        ApplyColorAdjustments(m_frameData.data(), srcW, srcH);
        ApplyVlcHueGamma(m_frameData.data(), srcW, srcH);
        ApplyCubeLut(m_frameData.data(), srcW, srcH);
        ApplyPixelShader(m_frameData.data(), srcW, srcH);
        ApplyTrueTheaterSuite(m_frameData.data(), srcW, srcH);
        ApplyMotionInterpolation(m_frameData.data(), srcW, srcH);
    }

    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CVideoRenderer::Paint(HDC hdc, int destWidth, int destHeight, int dstX, int dstW) {
    if (dstW <= 0 || dstX < 0 || dstX + dstW > destWidth) { dstX = 0; dstW = destWidth; }
    std::lock_guard<std::mutex> lock(m_renderLock);

    if (m_frameData.empty() || m_videoWidth <= 0 || m_videoHeight <= 0) {
        RECT rc = { dstX, 0, dstX + dstW, destHeight };
        FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
        return;
    }

    SvpConfig svpCfg = GetSvpConfig();
    VlcVideoConfig vlcCfg = GetVlcVideoConfig();

    // Active video dimensions (accounting for SVP Black Bars Auto-Crop & VLC Interactive Crop)
    int cropL = 0, cropR = 0, cropT = 0, cropB = 0;
    if (!vlcCfg.vr360Enabled && m_rotationDegrees.load() == 0) {
        if (svpCfg.blackBarsMode == SVP_BB_AUTOCROP) {
            cropL = m_bbLeft; cropR = m_bbRight;
            cropT = m_bbTop;  cropB = m_bbBottom;
        }
        if (vlcCfg.cropMode == VLC_CROP_CUSTOM) {
            cropL = (std::max)(cropL, vlcCfg.cropLeft);
            cropR = (std::max)(cropR, vlcCfg.cropRight);
            cropT = (std::max)(cropT, vlcCfg.cropTop);
            cropB = (std::max)(cropB, vlcCfg.cropBottom);
        } else if (vlcCfg.cropMode != VLC_CROP_ORIGINAL) {
            double targetAR = 16.0 / 9.0;
            switch (vlcCfg.cropMode) {
            case VLC_CROP_16_9:  targetAR = 16.0 / 9.0; break;
            case VLC_CROP_16_10: targetAR = 16.0 / 10.0; break;
            case VLC_CROP_4_3:   targetAR = 4.0 / 3.0; break;
            case VLC_CROP_235_1: targetAR = 2.35; break;
            case VLC_CROP_239_1: targetAR = 2.39; break;
            case VLC_CROP_1_1:   targetAR = 1.0; break;
            default: break;
            }
            double srcAR = (double)m_videoWidth / (double)m_videoHeight;
            if (srcAR > targetAR + 0.01) {
                int newW = (int)(m_videoHeight * targetAR);
                int cut = (std::max)(0, (m_videoWidth - newW) / 2);
                cropL = (std::max)(cropL, cut);
                cropR = (std::max)(cropR, cut);
            } else if (srcAR < targetAR - 0.01) {
                int newH = (int)(m_videoWidth / targetAR);
                int cut = (std::max)(0, (m_videoHeight - newH) / 2);
                cropT = (std::max)(cropT, cut);
                cropB = (std::max)(cropB, cut);
            }
        }
        if (cropL + cropR >= m_videoWidth - 32)  { cropL = cropR = 0; }
        if (cropT + cropB >= m_videoHeight - 32) { cropT = cropB = 0; }
    }
    int activeW = (std::max)(16, m_videoWidth - cropL - cropR);
    int activeH = (std::max)(16, m_videoHeight - cropT - cropB);

    RECT viewRect = CalculateLetterboxRect(dstW, destHeight, activeW, activeH);
    viewRect.left  += dstX;
    viewRect.right += dstX;

    // SVPlight Outer / Ambient Lighting or classic black letterbox bars
    if (svpCfg.outerLightMode != SVP_LIGHT_OFF && m_lightInitialized) {
        DrawSvpOuterLighting(hdc, dstX, dstW, destHeight, viewRect, svpCfg);
    } else {
        if (viewRect.left > dstX) {
            RECT rLeft = { dstX, 0, viewRect.left, destHeight };
            RECT rRight = { viewRect.right, 0, dstX + dstW, destHeight };
            FillRect(hdc, &rLeft, (HBRUSH)GetStockObject(BLACK_BRUSH));
            FillRect(hdc, &rRight, (HBRUSH)GetStockObject(BLACK_BRUSH));
        }
        if (viewRect.top > 0) {
            RECT rTop = { dstX, 0, dstX + dstW, viewRect.top };
            RECT rBottom = { dstX, viewRect.bottom, dstX + dstW, destHeight };
            FillRect(hdc, &rTop, (HBRUSH)GetStockObject(BLACK_BRUSH));
            FillRect(hdc, &rBottom, (HBRUSH)GetStockObject(BLACK_BRUSH));
        }
    }

    int effW = m_videoWidth;
    int effH = m_videoHeight;
    int rot = m_rotationDegrees.load();
    bool flipH = m_flipHorizontal.load();
    if (rot == 90 || rot == 270) {
        std::swap(effW, effH);
    }

    const uint8_t* pSrc = m_frameData.data();

    // SVP Real-Time Optical Flow MEMC Sub-Frame Synthesis at display refresh rate!
    if ((svpCfg.enabled || m_motionInterpEnabled.load()) && m_svpHasFlow && !m_svpSceneCut &&
        m_svpPlaying.load() && rot == 0 &&
        m_interpPrevW == m_videoWidth && m_interpPrevH == m_videoHeight &&
        m_interpPrevFrame.size() == m_frameData.size()) {
        double nowSec = NowQpcSeconds();
        double dt = nowSec - m_svpLastFrameSec;
        double interval = (std::max)(0.008, (std::min)(0.125, m_svpSrcIntervalSec));
        double alpha = (std::max)(0.0, (std::min)(1.0, dt / interval));
        // Only synthesize when genuinely between Prev and Cur frames
        if (alpha > 0.04 && alpha < 0.96) {
            SynthesizeSvpFrame(alpha, svpCfg, m_videoWidth, m_videoHeight, m_svpInterpOut);
            if (m_svpInterpOut.size() == m_frameData.size()) {
                pSrc = m_svpInterpOut.data();
            }
        }
    }

    // VLC 3.0 Interactive 360-degree Equirectangular VR Projection
    if (vlcCfg.vr360Enabled && rot == 0 && m_videoWidth >= 64 && m_videoHeight >= 32) {
        RenderVr360Projection(pSrc, m_videoWidth, m_videoHeight, vlcCfg, m_vrOutBuf);
        if (m_vrOutBuf.size() == m_frameData.size()) {
            pSrc = m_vrOutBuf.data();
        }
    }

    BITMAPINFO bmi = m_bmi;
    bmi.bmiHeader.biWidth = effW;
    bmi.bmiHeader.biHeight = -effH;

    if (rot != 0) {
        m_transformedFrameData.resize(effW * effH * 4);
        const uint32_t* src32 = (const uint32_t*)m_frameData.data();
        uint32_t* dst32 = (uint32_t*)m_transformedFrameData.data();
        int W = m_videoWidth;
        int H = m_videoHeight;

        if (rot == 90) {
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    dst32[x * H + (H - 1 - y)] = src32[y * W + x];
                }
            }
        } else if (rot == 180) {
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    dst32[(H - 1 - y) * W + (W - 1 - x)] = src32[y * W + x];
                }
            }
        } else if (rot == 270) {
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    dst32[(W - 1 - x) * H + y] = src32[y * W + x];
                }
            }
        }
        pSrc = m_transformedFrameData.data();
    }

    // CyberLink TrueTheater Smart Non-linear Stretch (center undistorted, edges stretched)
    if (m_aspectRatioMode.load() == ASPECT_TRUETHEATER_STRETCH && effW > 10 && effH > 10) {
        if (m_transformedFrameData.size() != (size_t)effW * effH * 4) {
            m_transformedFrameData.resize((size_t)effW * effH * 4);
        }
        const uint32_t* srcRow = (const uint32_t*)pSrc;
        uint32_t* dstRow = (uint32_t*)m_transformedFrameData.data();
        float halfW = (float)effW * 0.5f;

        std::vector<int> srcXMap(effW);
        for (int x = 0; x < effW; ++x) {
            float xNorm = ((float)x - halfW) / halfW;
            float srcNorm = xNorm * (0.72f + 0.28f * xNorm * xNorm);
            float sx = (srcNorm * halfW) + halfW;
            srcXMap[x] = (std::max)(0, (std::min)(effW - 1, (int)roundf(sx)));
        }

        for (int y = 0; y < effH; ++y) {
            const uint32_t* sLine = srcRow + (size_t)y * effW;
            uint32_t* dLine = dstRow + (size_t)y * effW;
            for (int x = 0; x < effW; ++x) {
                dLine[x] = sLine[srcXMap[x]];
            }
        }
        pSrc = m_transformedFrameData.data();
    }

    SetStretchBltMode(hdc, COLORONCOLOR);
    int dw = viewRect.right - viewRect.left;
    int dh = viewRect.bottom - viewRect.top;

    // KMPlayer Pan & Scan Zoom & Offsets + Real-Time Shaky Footage Stabilization
    float zoom = m_zoomFactor.load();
    int panX = m_panOffsetX.load();
    int panY = m_panOffsetY.load();

    StabilizationMode stabMode = m_stabMode.load();
    float stabZoom = 1.0f;
    if (stabMode == STAB_SMOOTH) stabZoom = 1.10f;
    else if (stabMode == STAB_STRONG) stabZoom = 1.18f;

    float effZoom = zoom * stabZoom;
    int targetW = (int)(dw * effZoom);
    int targetH = (int)(dh * effZoom);
    int targetX = viewRect.left + (dw - targetW) / 2 + panX;
    int targetY = viewRect.top  + (dh - targetH) / 2 + panY;

    if (stabMode != STAB_OFF && effW > 0 && effH > 0) {
        float offX = m_stabOffsetX;
        float offY = m_stabOffsetY;
        // Align stabilizing vector with any active rotation or horizontal mirror
        if (rot == 90) {
            float tmp = offX; offX = -offY; offY = tmp;
        } else if (rot == 180) {
            offX = -offX; offY = -offY;
        } else if (rot == 270) {
            float tmp = offX; offX = offY; offY = -tmp;
        }
        if (flipH) offX = -offX;

        int stabDestX = (int)roundf(offX * ((float)targetW / (float)effW));
        int stabDestY = (int)roundf(offY * ((float)targetH / (float)effH));
        targetX += stabDestX;
        targetY += stabDestY;
    }

    int savedDC = SaveDC(hdc);
    if (stabMode != STAB_OFF) {
        // Clip overscanned stabilized frame cleanly to the video letterbox viewport (zero border bleed)
        IntersectClipRect(hdc, viewRect.left, viewRect.top, viewRect.right, viewRect.bottom);
    }

    // Note: top-down DIB (biHeight < 0), StretchDIBits ySrc=cropB selects top-down slice from bottom-up DIB coords
    int srcX = (rot == 0) ? cropL : 0;
    int srcY = (rot == 0) ? cropB : 0;
    int srcW = (rot == 0) ? activeW : effW;
    int srcH = (rot == 0) ? activeH : effH;

    if (flipH) {
        StretchDIBits(
            hdc,
            targetX + targetW, targetY, -targetW, targetH,
            srcX, srcY, srcW, srcH,
            pSrc,
            &bmi,
            DIB_RGB_COLORS,
            SRCCOPY);
    } else {
        StretchDIBits(
            hdc,
            targetX, targetY, targetW, targetH,
            srcX, srcY, srcW, srcH,
            pSrc,
            &bmi,
            DIB_RGB_COLORS,
            SRCCOPY);
    }

    if (savedDC) {
        RestoreDC(hdc, savedDC);
    }

    if ((svpCfg.enabled || m_motionInterpEnabled.load()) && (svpCfg.demoSplit || svpCfg.showVectors)) {
        DrawSvpOverlays(hdc, viewRect, svpCfg);
    }

    DrawTrueTheaterAndVlcOverlays(hdc, viewRect);

    if (m_scopesVisible.load()) {
        DrawVideoScopes(hdc, destWidth, destHeight);
    }
}

void CVideoRenderer::Clear(COLORREF bgColor) {
    if (!m_hwnd) return;
    HDC hdc = GetDC(m_hwnd);
    if (hdc) {
        RECT rc = { 0, 0, m_windowWidth, m_windowHeight };
        HBRUSH hbr = CreateSolidBrush(bgColor);
        FillRect(hdc, &rc, hbr);
        DeleteObject(hbr);
        ReleaseDC(m_hwnd, hdc);
    }
}

void CVideoRenderer::Cleanup() {
    std::lock_guard<std::mutex> lock(m_renderLock);
    m_frameData.clear();
    m_prevFrameBuf.clear();
    m_prevFrameWidth = 0;
    m_prevFrameHeight = 0;
    m_stabHasPrev = false;
    m_stabOffsetX = 0.0f;
    m_stabOffsetY = 0.0f;
    m_interpPrevFrame.clear();
    m_svpInterpOut.clear();
    m_svpPrevLuma.clear();
    m_svpCurLuma.clear();
    m_svpHasFlow = false;
    m_svpSceneCut = false;
    m_bbTop = m_bbBottom = m_bbLeft = m_bbRight = 0;
    m_lightInitialized = false;
}

bool CVideoRenderer::GetThumbnail(int outW, int outH, std::vector<uint8_t>& outBgra) {
    std::lock_guard<std::mutex> lock(m_renderLock);
    if (m_frameData.empty() || m_videoWidth <= 0 || m_videoHeight <= 0 || outW <= 0 || outH <= 0) {
        return false;
    }

    outBgra.resize(outW * outH * 4);
    const uint32_t* srcPixels = reinterpret_cast<const uint32_t*>(m_frameData.data());
    uint32_t* dstPixels = reinterpret_cast<uint32_t*>(outBgra.data());

    for (int y = 0; y < outH; ++y) {
        int srcY = (y * m_videoHeight) / outH;
        if (srcY >= m_videoHeight) srcY = m_videoHeight - 1;
        const uint32_t* srcRow = srcPixels + srcY * m_videoWidth;
        uint32_t* dstRow = dstPixels + y * outW;

        for (int x = 0; x < outW; ++x) {
            int srcX = (x * m_videoWidth) / outW;
            if (srcX >= m_videoWidth) srcX = m_videoWidth - 1;
            dstRow[x] = srcRow[srcX];
        }
    }
    return true;
}

bool CVideoRenderer::GetCurrentFrameCopy(std::vector<uint8_t>& outBgra, int& outW, int& outH) {
    std::lock_guard<std::mutex> lock(m_renderLock);
    if (m_frameData.empty() || m_videoWidth <= 0 || m_videoHeight <= 0) {
        return false;
    }
    outW = m_videoWidth;
    outH = m_videoHeight;
    outBgra = m_frameData;
    return true;
}

// ---------------- v2.4.0: Adobe .cube 3D LUT & Broadcast Video Scopes ----------------

bool CVideoRenderer::LoadCubeLut(const std::wstring& cubePath) {
    std::ifstream f{ std::filesystem::path(cubePath) };
    if (!f.is_open()) return false;

    int lutSize = 0;
    std::vector<float> vals;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (line.rfind("LUT_3D_SIZE", 0) == 0) {
            std::istringstream iss(line.substr(11));
            iss >> lutSize;
            if (lutSize >= 2 && lutSize <= 65) {
                vals.reserve((size_t)lutSize * lutSize * lutSize * 3);
            }
            continue;
        }
        if (line.rfind("TITLE", 0) == 0 || line.rfind("DOMAIN_", 0) == 0 || line.rfind("LUT_1D", 0) == 0)
            continue;
        float r = 0, g = 0, b = 0;
        std::istringstream iss(line);
        if (iss >> r >> g >> b) {
            vals.push_back((std::max)(0.0f, (std::min)(1.0f, r)));
            vals.push_back((std::max)(0.0f, (std::min)(1.0f, g)));
            vals.push_back((std::max)(0.0f, (std::min)(1.0f, b)));
        }
    }

    if (lutSize < 2 || lutSize > 65) return false;
    size_t expected = (size_t)lutSize * lutSize * lutSize * 3;
    if (vals.size() < expected) return false;
    vals.resize(expected);

    {
        std::lock_guard<std::mutex> lk(m_lutLock);
        m_cubeLutSize = lutSize;
        m_cubeLutData = std::move(vals);
        m_cubeLutName = std::filesystem::path(cubePath).filename().wstring();
    }
    m_cubeLutEnabled = true;
    return true;
}

void CVideoRenderer::ClearCubeLut() {
    m_cubeLutEnabled = false;
    std::lock_guard<std::mutex> lk(m_lutLock);
    m_cubeLutSize = 0;
    m_cubeLutData.clear();
    m_cubeLutName.clear();
}

std::wstring CVideoRenderer::GetCubeLutName() const {
    std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(m_lutLock));
    return m_cubeLutName;
}

void CVideoRenderer::ApplyCubeLut(uint8_t* pData, int width, int height) {
    if (!m_cubeLutEnabled.load() || !pData || width <= 0 || height <= 0) return;
    std::lock_guard<std::mutex> lk(m_lutLock);
    int N = m_cubeLutSize;
    if (N < 2 || m_cubeLutData.size() < (size_t)N * N * N * 3) return;

    const float* lut = m_cubeLutData.data();
    const float scale = (float)(N - 1) / 255.0f;
    const int N2 = N * N;
    const size_t totalPx = (size_t)width * (size_t)height;

    auto sampleAt = [&](int ri, int gi, int bi, float& oR, float& oG, float& oB) {
        size_t idx = ((size_t)bi * N2 + (size_t)gi * N + (size_t)ri) * 3;
        oR = lut[idx + 0]; oG = lut[idx + 1]; oB = lut[idx + 2];
    };

    for (size_t i = 0; i < totalPx; ++i) {
        uint8_t* px = pData + i * 4;
        float bf = px[0] * scale;
        float gf = px[1] * scale;
        float rf = px[2] * scale;

        int r0 = (int)rf, g0 = (int)gf, b0 = (int)bf;
        int r1 = (std::min)(N - 1, r0 + 1);
        int g1 = (std::min)(N - 1, g0 + 1);
        int b1 = (std::min)(N - 1, b0 + 1);
        float dr = rf - r0, dg = gf - g0, db = bf - b0;

        float c000R, c000G, c000B, c100R, c100G, c100B;
        float c010R, c010G, c010B, c110R, c110G, c110B;
        float c001R, c001G, c001B, c101R, c101G, c101B;
        float c011R, c011G, c011B, c111R, c111G, c111B;
        sampleAt(r0, g0, b0, c000R, c000G, c000B);
        sampleAt(r1, g0, b0, c100R, c100G, c100B);
        sampleAt(r0, g1, b0, c010R, c010G, c010B);
        sampleAt(r1, g1, b0, c110R, c110G, c110B);
        sampleAt(r0, g0, b1, c001R, c001G, c001B);
        sampleAt(r1, g0, b1, c101R, c101G, c101B);
        sampleAt(r0, g1, b1, c011R, c011G, c011B);
        sampleAt(r1, g1, b1, c111R, c111G, c111B);

        auto trilerp = [&](float c000, float c100, float c010, float c110,
                           float c001, float c101, float c011, float c111) {
            float c00 = c000 + (c100 - c000) * dr;
            float c10 = c010 + (c110 - c010) * dr;
            float c01 = c001 + (c101 - c001) * dr;
            float c11 = c011 + (c111 - c011) * dr;
            float c0 = c00 + (c10 - c00) * dg;
            float c1 = c01 + (c11 - c01) * dg;
            return c0 + (c1 - c0) * db;
        };

        float outR = trilerp(c000R, c100R, c010R, c110R, c001R, c101R, c011R, c111R);
        float outG = trilerp(c000G, c100G, c010G, c110G, c001G, c101G, c011G, c111G);
        float outB = trilerp(c000B, c100B, c010B, c110B, c001B, c101B, c011B, c111B);

        px[2] = (uint8_t)(std::max)(0, (std::min)(255, (int)(outR * 255.0f + 0.5f)));
        px[1] = (uint8_t)(std::max)(0, (std::min)(255, (int)(outG * 255.0f + 0.5f)));
        px[0] = (uint8_t)(std::max)(0, (std::min)(255, (int)(outB * 255.0f + 0.5f)));
    }
}

void CVideoRenderer::DrawVideoScopes(HDC hdc, int destWidth, int destHeight) {
    if (m_frameData.empty() || m_videoWidth <= 0 || m_videoHeight <= 0) return;
    if (destWidth < 340 || destHeight < 200) return;

    const int sw = 288;
    const int sh = 112;
    const int ox = destWidth - sw - 14;
    const int oy = 14;

    RECT rcBox = { ox, oy, ox + sw, oy + sh };
    HBRUSH hBg = CreateSolidBrush(RGB(10, 12, 16));
    FillRect(hdc, &rcBox, hBg);
    DeleteObject(hBg);

    HPEN hGrid = CreatePen(PS_SOLID, 1, RGB(34, 42, 54));
    HGDIOBJ oldP = SelectObject(hdc, hGrid);
    HGDIOBJ oldB = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, ox, oy, ox + sw, oy + sh);
    for (int g = 1; g <= 3; ++g) {
        int gy = oy + 16 + ((sh - 20) * g) / 4;
        MoveToEx(hdc, ox + 2, gy, nullptr);
        LineTo(hdc, ox + sw - 2, gy);
    }
    // Split divider: left half = Luma Waveform, right half = RGB Parade
    int midX = ox + sw / 2;
    MoveToEx(hdc, midX, oy + 16, nullptr);
    LineTo(hdc, midX, oy + sh - 2);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hGrid);

    SetBkMode(hdc, TRANSPARENT);
    HFONT hF = CreateFontW(-10, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldF = SelectObject(hdc, hF);
    SetTextColor(hdc, RGB(155, 195, 235));
    RECT rLbl1 = { ox + 6, oy + 2, midX - 2, oy + 15 };
    RECT rLbl2 = { midX + 6, oy + 2, ox + sw - 4, oy + 15 };
    DrawTextW(hdc, L"LUMA WAVEFORM", -1, &rLbl1, DT_LEFT | DT_SINGLELINE);
    DrawTextW(hdc, L"RGB PARADE", -1, &rLbl2, DT_LEFT | DT_SINGLELINE);
    SelectObject(hdc, oldF);
    DeleteObject(hF);

    const int plotTop = oy + 17;
    const int plotH = sh - 21;
    const int halfW = (sw / 2) - 4;
    const int thirdW = (halfW - 4) / 3;
    const int stepY = (std::max)(1, m_videoHeight / 48);

    // Sample video pixels into Luma Waveform & RGB Parade
    for (int col = 0; col < halfW; col += 2) {
        int sx = (col * m_videoWidth) / halfW;
        for (int y = 0; y < m_videoHeight; y += stepY) {
            const uint8_t* px = m_frameData.data() + ((size_t)y * m_videoWidth + sx) * 4;
            int b = px[0], g = px[1], r = px[2];
            int luma = (77 * r + 150 * g + 29 * b) >> 8;
            int ly = plotTop + plotH - 1 - (luma * (plotH - 1)) / 255;
            SetPixelV(hdc, ox + 2 + col, ly, RGB(95, 225, 175));

            int pc = (col * thirdW) / halfW;
            int ry = plotTop + plotH - 1 - (r * (plotH - 1)) / 255;
            int gy = plotTop + plotH - 1 - (g * (plotH - 1)) / 255;
            int by = plotTop + plotH - 1 - (b * (plotH - 1)) / 255;
            SetPixelV(hdc, midX + 2 + pc, ry, RGB(235, 70, 70));
            SetPixelV(hdc, midX + 3 + thirdW + pc, gy, RGB(70, 225, 95));
            SetPixelV(hdc, midX + 4 + thirdW * 2 + pc, by, RGB(75, 145, 245));
        }
    }
}

// ============================================================================
// v2.5.0: SVP (SmoothVideo Project) Real-Time Optical Flow MEMC,
//         Black Bars Auto-Crop & SVPlight Outer/Ambient Lighting Suite
// ============================================================================

double CVideoRenderer::NowQpcSeconds() {
    static LARGE_INTEGER freq = {};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    return (freq.QuadPart > 0) ? ((double)now.QuadPart / (double)freq.QuadPart) : 0.0;
}

int CVideoRenderer::QueryScreenRefreshHz() const {
    DEVMODEW dm = {};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 24 && dm.dmDisplayFrequency <= 360) {
        return (int)dm.dmDisplayFrequency;
    }
    return 60;
}

void CVideoRenderer::SetMotionInterpEnabled(bool on) {
    m_motionInterpEnabled = on;
    std::lock_guard<std::mutex> lk(m_svpCfgLock);
    m_svpConfig.enabled = on;
    if (on && m_svpConfig.targetFpsMode == SVP_FPS_OFF) {
        m_svpConfig.targetFpsMode = SVP_FPS_SCREEN_REFRESH;
    }
}

bool CVideoRenderer::ToggleMotionInterp() {
    bool next = !m_motionInterpEnabled.load();
    SetMotionInterpEnabled(next);
    return next;
}

void CVideoRenderer::SetSvpConfig(const SvpConfig& cfg) {
    {
        std::lock_guard<std::mutex> lk(m_svpCfgLock);
        m_svpConfig = cfg;
    }
    m_motionInterpEnabled = (cfg.enabled && cfg.targetFpsMode != SVP_FPS_OFF);
    m_svpScreenHz = QueryScreenRefreshHz();
}

SvpConfig CVideoRenderer::GetSvpConfig() const {
    std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(m_svpCfgLock));
    return m_svpConfig;
}

void CVideoRenderer::SetSvpPlaybackInfo(double sourceFps, bool isPlaying) {
    if (sourceFps >= 5.0 && sourceFps <= 240.0) {
        m_svpSourceFps = sourceFps;
    }
    m_svpPlaying = isPlaying;
}

int CVideoRenderer::GetSvpRefreshIntervalMs() const {
    SvpConfig cfg = GetSvpConfig();
    if (!cfg.enabled || cfg.targetFpsMode == SVP_FPS_OFF || !m_svpPlaying.load()) {
        return 40; // Standard UI timer 25Hz
    }
    double targetFps = 60.0;
    double src = (m_svpSourceFps > 5.0) ? m_svpSourceFps : 24.0;
    switch (cfg.targetFpsMode) {
    case SVP_FPS_SCREEN_REFRESH: targetFps = (double)(std::max)(60, m_svpScreenHz); break;
    case SVP_FPS_2X:             targetFps = src * 2.0; break;
    case SVP_FPS_3X:             targetFps = src * 3.0; break;
    case SVP_FPS_60:             targetFps = 60.0; break;
    case SVP_FPS_120:            targetFps = 120.0; break;
    case SVP_FPS_144:            targetFps = 144.0; break;
    default:                     targetFps = 60.0; break;
    }
    int ms = (int)(1000.0 / (std::max)(25.0, (std::min)(144.0, targetFps)));
    return (std::max)(7, (std::min)(20, ms));
}

SvpTelemetry CVideoRenderer::GetSvpTelemetry() const {
    SvpTelemetry t;
    SvpConfig cfg = GetSvpConfig();
    t.active = (cfg.enabled && cfg.targetFpsMode != SVP_FPS_OFF);
    t.sourceFps = (m_svpSourceFps > 1.0) ? m_svpSourceFps : 24.0;
    t.screenRefreshHz = (m_svpScreenHz >= 24) ? m_svpScreenHz : 60;
    switch (cfg.targetFpsMode) {
    case SVP_FPS_SCREEN_REFRESH: t.targetFps = (double)t.screenRefreshHz; break;
    case SVP_FPS_2X:             t.targetFps = t.sourceFps * 2.0; break;
    case SVP_FPS_3X:             t.targetFps = t.sourceFps * 3.0; break;
    case SVP_FPS_60:             t.targetFps = 60.0; break;
    case SVP_FPS_120:            t.targetFps = 120.0; break;
    case SVP_FPS_144:            t.targetFps = 144.0; break;
    default:                     t.targetFps = t.sourceFps; break;
    }
    if (cfg.profile == SVP_PROFILE_AUTO) {
        if (m_videoWidth >= 3000) t.effectiveProfile = SVP_PROFILE_4K_PERF;
        else if (t.sourceFps <= 16.0) t.effectiveProfile = SVP_PROFILE_ANIME;
        else if (t.sourceFps >= 29.0) t.effectiveProfile = SVP_PROFILE_SPORTS;
        else t.effectiveProfile = SVP_PROFILE_CINEMA;
    } else {
        t.effectiveProfile = cfg.profile;
    }
    t.sceneCutDetected = m_svpSceneCut;
    t.cropTop = m_bbTop;
    t.cropBottom = m_bbBottom;
    t.cropLeft = m_bbLeft;
    t.cropRight = m_bbRight;
    t.avgMotionPx = m_svpAvgMotionPx;
    t.outerLightActive = (cfg.outerLightMode != SVP_LIGHT_OFF);
    return t;
}

const wchar_t* CVideoRenderer::GetSvpTargetFpsName(SvpTargetFpsMode m) {
    switch (m) {
    case SVP_FPS_SCREEN_REFRESH: return L"To Screen Refresh Rate (Auto)";
    case SVP_FPS_2X:             return L"2x Source FPS";
    case SVP_FPS_3X:             return L"3x Source FPS";
    case SVP_FPS_60:             return L"Fixed 60 fps";
    case SVP_FPS_120:            return L"Fixed 120 fps";
    case SVP_FPS_144:            return L"Fixed 144 fps";
    default:                     return L"Off";
    }
}

const wchar_t* CVideoRenderer::GetSvpProfileName(SvpProfileMode p) {
    switch (p) {
    case SVP_PROFILE_CINEMA:     return L"Cinema (24fps Adaptive Film)";
    case SVP_PROFILE_ANIME:      return L"Anime / Animation (Sharp Cel-Edge)";
    case SVP_PROFILE_SPORTS:     return L"Sports & Action (Fast Motion)";
    case SVP_PROFILE_4K_PERF:    return L"4K / UHD Performance";
    case SVP_PROFILE_MAX_SMOOTH: return L"Uniform Max Smoothness (120/144Hz)";
    default:                     return L"Auto (Smart Match by Resolution & FPS)";
    }
}

const wchar_t* CVideoRenderer::GetSvpMaskName(SvpArtifactMask m) {
    switch (m) {
    case SVP_MASK_DISABLED: return L"Disabled (Max Fluidity)";
    case SVP_MASK_WEAK:     return L"Weak";
    case SVP_MASK_STRONG:   return L"Strong (Minimum Artifacts)";
    default:                return L"Normal (Balanced)";
    }
}

const wchar_t* CVideoRenderer::GetSvpBlackBarsName(SvpBlackBarsMode b) {
    switch (b) {
    case SVP_BB_DETECT_ONLY: return L"Detect Only (For Outer Lighting)";
    case SVP_BB_AUTOCROP:    return L"Auto-Crop Black Bars (Fill Screen)";
    default:                 return L"Off";
    }
}

const wchar_t* CVideoRenderer::GetSvpOuterLightName(SvpOuterLightMode l) {
    switch (l) {
    case SVP_LIGHT_BLACKBARS:     return L"Fill Black Bars (SVPlight Glow)";
    case SVP_LIGHT_AMBIENT_4SIDE: return L"4-Side Full Ambient Frame Glow";
    default:                      return L"Off";
    }
}

void CVideoRenderer::UpdateSvpOpticalFlow(const uint8_t* pData, int width, int height) {
    if (!pData || width < 32 || height < 32) return;
    size_t totalBytes = (size_t)width * (size_t)height * 4;
    double nowSec = NowQpcSeconds();
    if (m_svpLastFrameSec > 0.0) {
        double dt = nowSec - m_svpLastFrameSec;
        if (dt >= 0.006 && dt <= 0.125) {
            m_svpSrcIntervalSec = m_svpSrcIntervalSec * 0.75 + dt * 0.25;
        }
    }
    m_svpLastFrameSec = nowSec;

    // 1. Downsample BGRA frame to 160x90 luma for ultra-fast (<0.4ms) optical flow estimation
    m_svpCurLuma.resize(SVP_FLOW_W * SVP_FLOW_H);
    for (int fy = 0; fy < SVP_FLOW_H; ++fy) {
        int sy = (fy * height) / SVP_FLOW_H;
        const uint8_t* row = pData + (size_t)sy * width * 4;
        uint8_t* dst = m_svpCurLuma.data() + fy * SVP_FLOW_W;
        for (int fx = 0; fx < SVP_FLOW_W; ++fx) {
            int sx = (fx * width) / SVP_FLOW_W;
            const uint8_t* px = row + sx * 4;
            dst[fx] = (uint8_t)((77 * px[2] + 150 * px[1] + 29 * px[0]) >> 8);
        }
    }

    bool canEstimate = (m_svpPrevLuma.size() == (size_t)(SVP_FLOW_W * SVP_FLOW_H) &&
                        m_interpPrevW == width && m_interpPrevH == height &&
                        m_interpPrevFrame.size() == totalBytes);

    if (canEstimate) {
        const int bw = SVP_FLOW_W / SVP_GRID_X; // 8
        const int bh = SVP_FLOW_H / SVP_GRID_Y; // 8
        int highSadBlocks = 0;
        double totalSad = 0.0;
        double totalMotion = 0.0;

        auto blockSad = [&](int bx0, int by0, int dx, int dy) -> int {
            int sad = 0;
            for (int y = 0; y < bh; y += 2) {
                int y0 = by0 + y;
                int y1 = (std::max)(0, (std::min)(SVP_FLOW_H - 1, y0 + dy));
                const uint8_t* r0 = m_svpPrevLuma.data() + y0 * SVP_FLOW_W;
                const uint8_t* r1 = m_svpCurLuma.data() + y1 * SVP_FLOW_W;
                for (int x = 0; x < bw; x += 2) {
                    int x0 = bx0 + x;
                    int x1 = (std::max)(0, (std::min)(SVP_FLOW_W - 1, x0 + dx));
                    sad += abs((int)r0[x0] - (int)r1[x1]);
                }
            }
            return sad; // 16 sample points per block
        };

        for (int gy = 0; gy < SVP_GRID_Y; ++gy) {
            int by0 = gy * bh;
            for (int gx = 0; gx < SVP_GRID_X; ++gx) {
                int bx0 = gx * bw;
                int bestDx = 0, bestDy = 0;
                int bestSad = blockSad(bx0, by0, 0, 0);

                // Stage 1: Coarse search (step 3, radius +-6)
                if (bestSad > 32) {
                    static const int kCoarse[][2] = {
                        {-3,0},{3,0},{0,-3},{0,3},{-3,-3},{3,-3},{-3,3},{3,3},
                        {-6,0},{6,0},{0,-6},{0,6}
                    };
                    for (const auto& d : kCoarse) {
                        int s = blockSad(bx0, by0, d[0], d[1]);
                        if (s < bestSad) { bestSad = s; bestDx = d[0]; bestDy = d[1]; }
                    }
                    // Stage 2: Fine 1-pixel refinement around best match
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0) continue;
                            int s = blockSad(bx0, by0, bestDx + dx, bestDy + dy);
                            if (s < bestSad) { bestSad = s; bestDx += dx; bestDy += dy; }
                        }
                    }
                }

                int idx = gy * SVP_GRID_X + gx;
                // Temporal vector damping for smooth, coherent motion field
                m_svpMvX[idx] = m_svpMvX[idx] * 0.20f + (float)bestDx * 0.80f;
                m_svpMvY[idx] = m_svpMvY[idx] * 0.20f + (float)bestDy * 0.80f;
                m_svpMvSad[idx] = bestSad;
                totalSad += bestSad;
                totalMotion += sqrt((double)bestDx * bestDx + (double)bestDy * bestDy);
                if (bestSad > 460) highSadBlocks++;
            }
        }

        const int totalBlocks = SVP_GRID_X * SVP_GRID_Y;
        double avgSadPerPx = totalSad / (double)(totalBlocks * 16);
        m_svpAvgMotionPx = (totalMotion / (double)totalBlocks) * ((double)width / (double)SVP_FLOW_W);
        // Scene-cut protection: hard cuts never morph/ghost
        m_svpSceneCut = (avgSadPerPx > 34.0 || highSadBlocks > (totalBlocks * 62) / 100);
        m_svpHasFlow = true;
    } else {
        m_svpHasFlow = false;
        m_svpSceneCut = true;
    }

    // Preserve previous frame & luma BEFORE overwriting for next sub-frame synthesis
    // Note: Keep m_interpPrevFrame holding the PREVIOUS full frame until the NEXT RenderFrame!
    // Wait: during Paint() we interpolate between m_interpPrevFrame (prev) and m_frameData (cur).
    // So here we copy the OLD cur frame? No—RenderFrame already wrote new frame into m_frameData!
    // We swap at the END of UpdateSvpOpticalFlow only if we keep a separate backup—Wait:
    // Notice m_frameData was JUST overwritten by sws_scale BEFORE ApplyMotionInterpolation!
    // So m_interpPrevFrame STILL holds the true PREVIOUS frame right now!
    // We only need to save the new frame for the NEXT call—Wait: if we overwrite m_interpPrevFrame
    // right now, Paint() would have prev == cur!
    // Solution: keep m_svpPrevLuma updated now, and keep m_interpPrevFrame as prev; wait—then where
    // does prev come from next time? Let's use a 2-slot ring: copy m_frameData into m_interpPrevFrame
    // at the START of RenderFrame BEFORE sws_scale overwrites m_frameData!
    m_svpPrevLuma = m_svpCurLuma;
}

void CVideoRenderer::SynthesizeSvpFrame(double alpha, const SvpConfig& cfg, int width, int height, std::vector<uint8_t>& outBuf) {
    size_t totalBytes = (size_t)width * (size_t)height * 4;
    if (m_interpPrevFrame.size() != totalBytes || m_frameData.size() != totalBytes) return;
    if (outBuf.size() != totalBytes) outBuf.resize(totalBytes);

    // Resolve effective SVP profile
    SvpProfileMode prof = cfg.profile;
    if (prof == SVP_PROFILE_AUTO) {
        if (width >= 3000) prof = SVP_PROFILE_4K_PERF;
        else if (m_svpSourceFps <= 16.0) prof = SVP_PROFILE_ANIME;
        else if (m_svpSourceFps >= 29.0) prof = SVP_PROFILE_SPORTS;
        else prof = SVP_PROFILE_CINEMA;
    }

    // Artifact masking pixel-difference threshold (sum of |dR|+|dG|+|dB|)
    int maskThresh = 95;
    if (cfg.artifactMask == SVP_MASK_DISABLED) maskThresh = 400;
    else if (cfg.artifactMask == SVP_MASK_WEAK) maskThresh = 145;
    else if (cfg.artifactMask == SVP_MASK_STRONG) maskThresh = 58;
    if (prof == SVP_PROFILE_ANIME) maskThresh = (std::min)(maskThresh, 68);

    float mvScale = (prof == SVP_PROFILE_CINEMA) ? 0.85f :
                    (prof == SVP_PROFILE_MAX_SMOOTH) ? 1.0f : 0.92f;
    float scaleX = ((float)width / (float)SVP_FLOW_W) * mvScale;
    float scaleY = ((float)height / (float)SVP_FLOW_H) * mvScale;

    int wCur = (int)(alpha * 256.0 + 0.5);
    int wPrev = 256 - wCur;
    const uint8_t* prevPtr = m_interpPrevFrame.data();
    const uint8_t* curPtr  = m_frameData.data();
    uint8_t* dstPtr = outBuf.data();

    int splitX = cfg.demoSplit ? (width / 2) : 0;
    bool fast4k = (prof == SVP_PROFILE_4K_PERF && width >= 2560);

    for (int y = 0; y < height; ++y) {
        int gy = (std::min)(SVP_GRID_Y - 1, (y * SVP_GRID_Y) / height);
        const uint8_t* curRow = curPtr + (size_t)y * width * 4;
        uint8_t* dstRow = dstPtr + (size_t)y * width * 4;

        // Left half of Demo Split = pristine un-interpolated original frame
        if (splitX > 0) {
            memcpy(dstRow, curRow, (size_t)splitX * 4);
        }

        for (int gx = 0; gx < SVP_GRID_X; ++gx) {
            int x0 = (gx * width) / SVP_GRID_X;
            int x1 = ((gx + 1) * width) / SVP_GRID_X;
            if (x1 <= splitX) continue;
            if (x0 < splitX) x0 = splitX;

            int bIdx = gy * SVP_GRID_X + gx;
            float vx = m_svpMvX[bIdx] * scaleX;
            float vy = m_svpMvY[bIdx] * scaleY;
            bool highSad = (cfg.artifactMask != SVP_MASK_DISABLED && m_svpMvSad[bIdx] > (maskThresh * 4));

            int dxPrev = highSad ? 0 : (int)roundf(-(float)alpha * vx);
            int dyPrev = highSad ? 0 : (int)roundf(-(float)alpha * vy);
            int dxCur  = highSad ? 0 : (int)roundf((float)(1.0 - alpha) * vx);
            int dyCur  = highSad ? 0 : (int)roundf((float)(1.0 - alpha) * vy);

            int pyPrev = (std::max)(0, (std::min)(height - 1, y + dyPrev));
            int pyCur  = (std::max)(0, (std::min)(height - 1, y + dyCur));
            const uint8_t* pRow = prevPtr + (size_t)pyPrev * width * 4;
            const uint8_t* cRow = curPtr  + (size_t)pyCur  * width * 4;

            if (fast4k) {
                // 2x horizontal stride synthesis for ultra-fast 4K 60fps CPU performance
                for (int x = x0; x < x1; x += 2) {
                    int pxP = (std::max)(0, (std::min)(width - 1, x + dxPrev));
                    int pxC = (std::max)(0, (std::min)(width - 1, x + dxCur));
                    const uint8_t* a = pRow + (size_t)pxP * 4;
                    const uint8_t* b = cRow + (size_t)pxC * 4;
                    uint8_t* d = dstRow + (size_t)x * 4;
                    d[0] = (uint8_t)((a[0] * wPrev + b[0] * wCur) >> 8);
                    d[1] = (uint8_t)((a[1] * wPrev + b[1] * wCur) >> 8);
                    d[2] = (uint8_t)((a[2] * wPrev + b[2] * wCur) >> 8);
                    d[3] = 255;
                    if (x + 1 < x1) {
                        d[4] = d[0]; d[5] = d[1]; d[6] = d[2]; d[7] = 255;
                    }
                }
            } else {
                for (int x = x0; x < x1; ++x) {
                    int pxP = (std::max)(0, (std::min)(width - 1, x + dxPrev));
                    int pxC = (std::max)(0, (std::min)(width - 1, x + dxCur));
                    const uint8_t* a = pRow + (size_t)pxP * 4;
                    const uint8_t* b = cRow + (size_t)pxC * 4;
                    int diff = abs((int)a[0] - (int)b[0]) + abs((int)a[1] - (int)b[1]) + abs((int)a[2] - (int)b[2]);
                    uint8_t* d = dstRow + (size_t)x * 4;
                    if (diff > maskThresh) {
                        // Artifact masking: fall back cleanly to nearest unwarped pixel on occlusions
                        const uint8_t* fallback = (alpha >= 0.5) ? (curRow + (size_t)x * 4) : (prevPtr + ((size_t)y * width + x) * 4);
                        d[0] = (uint8_t)((fallback[0] * 3 + ((a[0] * wPrev + b[0] * wCur) >> 8)) >> 2);
                        d[1] = (uint8_t)((fallback[1] * 3 + ((a[1] * wPrev + b[1] * wCur) >> 8)) >> 2);
                        d[2] = (uint8_t)((fallback[2] * 3 + ((a[2] * wPrev + b[2] * wCur) >> 8)) >> 2);
                        d[3] = 255;
                    } else {
                        d[0] = (uint8_t)((a[0] * wPrev + b[0] * wCur) >> 8);
                        d[1] = (uint8_t)((a[1] * wPrev + b[1] * wCur) >> 8);
                        d[2] = (uint8_t)((a[2] * wPrev + b[2] * wCur) >> 8);
                        d[3] = 255;
                    }
                }
            }
        }
    }
}

void CVideoRenderer::DetectBlackBarsAndLight(const uint8_t* pData, int width, int height, const SvpConfig& cfg) {
    if (!pData || width < 64 || height < 64) return;
    m_bbFrameCounter++;

    // 1. Fast Black Bars scan every 8 frames (with dark-scene safety guard)
    if (cfg.blackBarsMode != SVP_BB_OFF && (m_bbFrameCounter % 8 == 1)) {
        // Guard: skip scan if center of frame is pitch black (fade-to-black)
        int centerSum = 0;
        for (int i = 0; i < 16; ++i) {
            int cx = width / 4 + (i * (width / 2)) / 16;
            int cy = height / 4 + ((i * 5) % 16) * (height / 2) / 16;
            const uint8_t* px = pData + ((size_t)cy * width + cx) * 4;
            centerSum += (px[0] + px[1] + px[2]);
        }
        if (centerSum > 16 * 30) {
            const int lumaThresh = 20;
            int maxV = height / 4;
            int maxH = width / 4;

            auto isRowBlack = [&](int y) -> bool {
                const uint8_t* row = pData + (size_t)y * width * 4;
                for (int k = 1; k <= 12; ++k) {
                    int x = (k * width) / 13;
                    const uint8_t* p = row + (size_t)x * 4;
                    if (((p[0] + p[1] + p[2]) / 3) > lumaThresh) return false;
                }
                return true;
            };
            auto isColBlack = [&](int x) -> bool {
                for (int k = 1; k <= 12; ++k) {
                    int y = (k * height) / 13;
                    const uint8_t* p = pData + ((size_t)y * width + x) * 4;
                    if (((p[0] + p[1] + p[2]) / 3) > lumaThresh) return false;
                }
                return true;
            };

            int top = 0;    while (top < maxV && isRowBlack(top)) top += 2;
            int bot = 0;    while (bot < maxV && isRowBlack(height - 1 - bot)) bot += 2;
            int left = 0;   while (left < maxH && isColBlack(left)) left += 2;
            int right = 0;  while (right < maxH && isColBlack(width - 1 - right)) right += 2;

            // Require minimum 8px bar to avoid jittering on 1-2px encoding edge noise
            if (top < 8) top = 0;
            if (bot < 8) bot = 0;
            if (left < 8) left = 0;
            if (right < 8) right = 0;

            m_bbTop    = (m_bbTop * 3 + top) / 4;
            m_bbBottom = (m_bbBottom * 3 + bot) / 4;
            m_bbLeft   = (m_bbLeft * 3 + left) / 4;
            m_bbRight  = (m_bbRight * 3 + right) / 4;
        }
    }

    // 2. SVPlight Edge Color Zone Sampling (16 zones per edge, smooth temporal decay)
    if (cfg.outerLightMode != SVP_LIGHT_OFF) {
        int ax0 = (std::min)(width / 3, m_bbLeft);
        int ax1 = (std::max)(ax0 + 16, width - (std::min)(width / 3, m_bbRight));
        int ay0 = (std::min)(height / 3, m_bbTop);
        int ay1 = (std::max)(ay0 + 16, height - (std::min)(height / 3, m_bbBottom));
        int aw = ax1 - ax0;
        int ah = ay1 - ay0;
        int depthY = (std::max)(4, ah / 14);
        int depthX = (std::max)(4, aw / 14);
        float blend = m_lightInitialized ? 0.18f : 1.0f;

        for (int z = 0; z < SVP_LIGHT_ZONES; ++z) {
            int zx = ax0 + ((z * 2 + 1) * aw) / (SVP_LIGHT_ZONES * 2);
            int zy = ay0 + ((z * 2 + 1) * ah) / (SVP_LIGHT_ZONES * 2);
            const uint8_t* pT = pData + ((size_t)(ay0 + depthY / 2) * width + zx) * 4;
            const uint8_t* pB = pData + ((size_t)(ay1 - 1 - depthY / 2) * width + zx) * 4;
            const uint8_t* pL = pData + ((size_t)zy * width + (ax0 + depthX / 2)) * 4;
            const uint8_t* pR = pData + ((size_t)zy * width + (ax1 - 1 - depthX / 2)) * 4;

            for (int c = 0; c < 3; ++c) {
                m_lightTop[z][c]   = m_lightTop[z][c]   * (1.0f - blend) + pT[2 - c] * blend;
                m_lightBot[z][c]   = m_lightBot[z][c]   * (1.0f - blend) + pB[2 - c] * blend;
                m_lightLeft[z][c]  = m_lightLeft[z][c]  * (1.0f - blend) + pL[2 - c] * blend;
                m_lightRight[z][c] = m_lightRight[z][c] * (1.0f - blend) + pR[2 - c] * blend;
            }
        }
        m_lightInitialized = true;
    }
}

void CVideoRenderer::DrawSvpOuterLighting(HDC hdc, int dstX, int dstW, int destHeight, const RECT& viewRect, const SvpConfig& cfg) {
    float scale = (float)(std::max)(15, (std::min)(100, cfg.outerLightIntensity)) / 100.0f * 0.72f;

    auto drawHorizStrip = [&](int yTop, int yBot, const float zones[SVP_LIGHT_ZONES][3], bool fadeUp) {
        int h = yBot - yTop;
        if (h <= 0) return;
        const int steps = (std::min)(12, (std::max)(2, h / 6));
        for (int z = 0; z < SVP_LIGHT_ZONES; ++z) {
            int x0 = dstX + (z * dstW) / SVP_LIGHT_ZONES;
            int x1 = dstX + ((z + 1) * dstW) / SVP_LIGHT_ZONES;
            for (int s = 0; s < steps; ++s) {
                float t = (float)(s + 0.5f) / (float)steps;
                float falloff = fadeUp ? (t * t) : ((1.0f - t) * (1.0f - t));
                float k = scale * (0.18f + 0.82f * falloff);
                int r = (std::min)(255, (int)(zones[z][0] * k));
                int g = (std::min)(255, (int)(zones[z][1] * k));
                int b = (std::min)(255, (int)(zones[z][2] * k));
                RECT rc = { x0, yTop + (s * h) / steps, x1, yTop + ((s + 1) * h) / steps };
                HBRUSH br = CreateSolidBrush(RGB(r, g, b));
                FillRect(hdc, &rc, br);
                DeleteObject(br);
            }
        }
    };

    auto drawVertStrip = [&](int xLeft, int xRight, const float zones[SVP_LIGHT_ZONES][3], bool fadeLeft) {
        int w = xRight - xLeft;
        if (w <= 0) return;
        const int steps = (std::min)(12, (std::max)(2, w / 6));
        for (int z = 0; z < SVP_LIGHT_ZONES; ++z) {
            int y0 = (z * destHeight) / SVP_LIGHT_ZONES;
            int y1 = ((z + 1) * destHeight) / SVP_LIGHT_ZONES;
            for (int s = 0; s < steps; ++s) {
                float t = (float)(s + 0.5f) / (float)steps;
                float falloff = fadeLeft ? (t * t) : ((1.0f - t) * (1.0f - t));
                float k = scale * (0.18f + 0.82f * falloff);
                int r = (std::min)(255, (int)(zones[z][0] * k));
                int g = (std::min)(255, (int)(zones[z][1] * k));
                int b = (std::min)(255, (int)(zones[z][2] * k));
                RECT rc = { xLeft + (s * w) / steps, y0, xLeft + ((s + 1) * w) / steps, y1 };
                HBRUSH br = CreateSolidBrush(RGB(r, g, b));
                FillRect(hdc, &rc, br);
                DeleteObject(br);
            }
        }
    };

    if (viewRect.top > 0) {
        drawHorizStrip(0, viewRect.top, m_lightTop, true);
        drawHorizStrip(viewRect.bottom, destHeight, m_lightBot, false);
    }
    if (viewRect.left > dstX) {
        drawVertStrip(dstX, viewRect.left, m_lightLeft, true);
        drawVertStrip(viewRect.right, dstX + dstW, m_lightRight, false);
    }

    // Full 4-side ambient frame halo even when video fills the window cleanly
    if (cfg.outerLightMode == SVP_LIGHT_AMBIENT_4SIDE) {
        const int pad = 18;
        if (viewRect.top <= 0 && destHeight > pad * 4) {
            drawHorizStrip(0, pad, m_lightTop, false);
            drawHorizStrip(destHeight - pad, destHeight, m_lightBot, true);
        }
        if (viewRect.left <= dstX && dstW > pad * 4) {
            drawVertStrip(dstX, dstX + pad, m_lightLeft, false);
            drawVertStrip(dstX + dstW - pad, dstX + dstW, m_lightRight, true);
        }
    }
}

void CVideoRenderer::DrawSvpOverlays(HDC hdc, const RECT& viewRect, const SvpConfig& cfg) {
    int vw = viewRect.right - viewRect.left;
    int vh = viewRect.bottom - viewRect.top;
    if (vw < 120 || vh < 80) return;

    // 1. Live Optical Flow Motion Vector Arrows
    if (cfg.showVectors && m_svpHasFlow) {
        HPEN hVecPen = CreatePen(PS_SOLID, 1, RGB(0, 235, 165));
        HGDIOBJ oldP = SelectObject(hdc, hVecPen);
        float sx = (float)vw / (float)SVP_FLOW_W;
        float sy = (float)vh / (float)SVP_FLOW_H;
        for (int gy = 0; gy < SVP_GRID_Y; ++gy) {
            int cy = viewRect.top + ((gy * 2 + 1) * vh) / (SVP_GRID_Y * 2);
            for (int gx = 0; gx < SVP_GRID_X; ++gx) {
                int cx = viewRect.left + ((gx * 2 + 1) * vw) / (SVP_GRID_X * 2);
                int idx = gy * SVP_GRID_X + gx;
                int dx = (int)(m_svpMvX[idx] * sx * 1.5f);
                int dy = (int)(m_svpMvY[idx] * sy * 1.5f);
                if (abs(dx) + abs(dy) >= 2) {
                    MoveToEx(hdc, cx, cy, nullptr);
                    LineTo(hdc, cx + dx, cy + dy);
                }
            }
        }
        SelectObject(hdc, oldP);
        DeleteObject(hVecPen);
    }

    // 2. SVP Demo Mode Split-Screen Divider & Live FPS Badges
    if (cfg.demoSplit) {
        int midX = (viewRect.left + viewRect.right) / 2;
        HPEN hDiv = CreatePen(PS_SOLID, 2, RGB(0, 210, 255));
        HGDIOBJ oldP = SelectObject(hdc, hDiv);
        MoveToEx(hdc, midX, viewRect.top, nullptr);
        LineTo(hdc, midX, viewRect.bottom);
        SelectObject(hdc, oldP);
        DeleteObject(hDiv);

        SvpTelemetry tel = GetSvpTelemetry();
        wchar_t lblL[64], lblR[96];
        swprintf_s(lblL, L"ORIGINAL  %.1f fps", tel.sourceFps);
        swprintf_s(lblR, L"SVP MEMC  %.0f fps  (%s)", tel.targetFps, GetSvpProfileName(tel.effectiveProfile));

        SetBkMode(hdc, TRANSPARENT);
        HFONT hF = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ oldF = SelectObject(hdc, hF);

        RECT rL = { viewRect.left + 12, viewRect.top + 12, midX - 12, viewRect.top + 36 };
        RECT rR = { midX + 12, viewRect.top + 12, viewRect.right - 12, viewRect.top + 36 };
        SetTextColor(hdc, RGB(215, 222, 232));
        DrawTextW(hdc, lblL, -1, &rL, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(hdc, RGB(0, 225, 255));
        DrawTextW(hdc, lblR, -1, &rR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        SelectObject(hdc, oldF);
        DeleteObject(hF);
    }
}

bool CVideoRenderer::CaptureSvpCastJpeg(std::vector<uint8_t>& outJpeg, int maxWidth) {
    outJpeg.clear();
    bool svpOn = GetSvpConfig().enabled || m_motionInterpEnabled.load();
    std::vector<uint8_t> pixels;
    int srcW = 0, srcH = 0;
    {
        std::lock_guard<std::mutex> lock(m_renderLock);
        if (m_frameData.empty() || m_videoWidth <= 0 || m_videoHeight <= 0) return false;
        srcW = m_videoWidth;
        srcH = m_videoHeight;
        // Prefer the latest SVP optical-flow interpolated frame if present
        if (svpOn && m_svpInterpOut.size() == m_frameData.size()) {
            pixels = m_svpInterpOut;
        } else {
            pixels = m_frameData;
        }
    }

    int outW = srcW;
    int outH = srcH;
    if (maxWidth > 0 && srcW > maxWidth) {
        outW = maxWidth;
        outH = (std::max)(16, (srcH * maxWidth) / srcW);
    }

    static std::once_flag s_gdipInit;
    static ULONG_PTR s_gdipToken = 0;
    std::call_once(s_gdipInit, []() {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&s_gdipToken, &input, nullptr);
    });

    Gdiplus::Bitmap srcBmp(srcW, srcH, srcW * 4, PixelFormat32bppRGB, pixels.data());
    if (srcBmp.GetLastStatus() != Gdiplus::Ok) return false;

    std::unique_ptr<Gdiplus::Bitmap> scaled;
    Gdiplus::Bitmap* toSave = &srcBmp;
    if (outW != srcW || outH != srcH) {
        scaled.reset(new Gdiplus::Bitmap(outW, outH, PixelFormat24bppRGB));
        Gdiplus::Graphics g(scaled.get());
        g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
        g.DrawImage(&srcBmp, 0, 0, outW, outH);
        toSave = scaled.get();
    }

    CLSID jpgClsid = {};
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return false;
    std::vector<uint8_t> encBuf(size);
    auto* encoders = reinterpret_cast<Gdiplus::ImageCodecInfo*>(encBuf.data());
    if (Gdiplus::GetImageEncoders(num, size, encoders) != Gdiplus::Ok) return false;
    bool found = false;
    for (UINT i = 0; i < num; ++i) {
        if (encoders[i].MimeType && wcscmp(encoders[i].MimeType, L"image/jpeg") == 0) {
            jpgClsid = encoders[i].Clsid;
            found = true;
            break;
        }
    }
    if (!found) return false;

    IStream* pStream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &pStream)) || !pStream) return false;

    Gdiplus::EncoderParameters params = {};
    params.Count = 1;
    ULONG quality = 76;
    params.Parameter[0].Guid = Gdiplus::EncoderQuality;
    params.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
    params.Parameter[0].NumberOfValues = 1;
    params.Parameter[0].Value = &quality;

    bool ok = (toSave->Save(pStream, &jpgClsid, &params) == Gdiplus::Ok);
    if (ok) {
        HGLOBAL hMem = nullptr;
        if (SUCCEEDED(GetHGlobalFromStream(pStream, &hMem)) && hMem) {
            SIZE_T sz = GlobalSize(hMem);
            void* ptr = GlobalLock(hMem);
            if (ptr && sz > 0) {
                outJpeg.resize(sz);
                memcpy(outJpeg.data(), ptr, sz);
            }
            if (ptr) GlobalUnlock(hMem);
        }
    }
    pStream->Release();
    return !outJpeg.empty();
}

// ============================================================================
// v2.6.0: CyberLink PowerDVD TrueTheater Suite & VLC Video/360 VR/Marquee Engine
// ============================================================================
void CVideoRenderer::SetTrueTheaterConfig(const TrueTheaterConfig& cfg) {
    std::lock_guard<std::mutex> lk(m_ttCfgLock);
    m_ttConfig = cfg;
}

TrueTheaterConfig CVideoRenderer::GetTrueTheaterConfig() const {
    std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(m_ttCfgLock));
    return m_ttConfig;
}

void CVideoRenderer::SetVlcVideoConfig(const VlcVideoConfig& cfg) {
    std::lock_guard<std::mutex> lk(m_vlcCfgLock);
    m_vlcConfig = cfg;
    m_vlcConfig.hueDegrees = (std::max)(-180.0f, (std::min)(180.0f, m_vlcConfig.hueDegrees));
    m_vlcConfig.gamma = (std::max)(0.25f, (std::min)(3.0f, m_vlcConfig.gamma));
    m_vlcConfig.vrPitchDeg = (std::max)(-85.0f, (std::min)(85.0f, m_vlcConfig.vrPitchDeg));
    m_vlcConfig.vrFovDeg = (std::max)(45.0f, (std::min)(120.0f, m_vlcConfig.vrFovDeg));
}

VlcVideoConfig CVideoRenderer::GetVlcVideoConfig() const {
    std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(m_vlcCfgLock));
    return m_vlcConfig;
}

const wchar_t* CVideoRenderer::GetVlcCropModeName(VlcCropMode m) {
    switch (m) {
    case VLC_CROP_ORIGINAL: return L"Original (No Crop)";
    case VLC_CROP_16_9:     return L"16:9 Widescreen";
    case VLC_CROP_16_10:    return L"16:10 Monitor";
    case VLC_CROP_4_3:      return L"4:3 Classic";
    case VLC_CROP_235_1:    return L"2.35:1 CinemaScope";
    case VLC_CROP_239_1:    return L"2.39:1 Anamorphic";
    case VLC_CROP_1_1:      return L"1:1 Square";
    case VLC_CROP_CUSTOM:   return L"Custom Pixel Crop";
    default:                return L"Original";
    }
}

const wchar_t* CVideoRenderer::CycleVlcCropMode() {
    std::lock_guard<std::mutex> lk(m_vlcCfgLock);
    int next = ((int)m_vlcConfig.cropMode + 1) % (int)VLC_CROP_CUSTOM; // cycle presets
    m_vlcConfig.cropMode = (VlcCropMode)next;
    return GetVlcCropModeName(m_vlcConfig.cropMode);
}

void CVideoRenderer::AdjustVr360View(float dYaw, float dPitch, float dFov) {
    std::lock_guard<std::mutex> lk(m_vlcCfgLock);
    m_vlcConfig.vrYawDeg += dYaw;
    while (m_vlcConfig.vrYawDeg > 180.0f)  m_vlcConfig.vrYawDeg -= 360.0f;
    while (m_vlcConfig.vrYawDeg < -180.0f) m_vlcConfig.vrYawDeg += 360.0f;
    m_vlcConfig.vrPitchDeg = (std::max)(-85.0f, (std::min)(85.0f, m_vlcConfig.vrPitchDeg + dPitch));
    if (fabsf(dFov) > 0.01f) {
        m_vlcConfig.vrFovDeg = (std::max)(45.0f, (std::min)(120.0f, m_vlcConfig.vrFovDeg + dFov));
    }
}

void CVideoRenderer::ResetVr360View() {
    std::lock_guard<std::mutex> lk(m_vlcCfgLock);
    m_vlcConfig.vrYawDeg = 0.0f;
    m_vlcConfig.vrPitchDeg = 0.0f;
    m_vlcConfig.vrFovDeg = 90.0f;
}

bool CVideoRenderer::IsVr360Enabled() const {
    std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(m_vlcCfgLock));
    return m_vlcConfig.vr360Enabled;
}

void CVideoRenderer::ApplyVlcHueGamma(uint8_t* pData, int width, int height) {
    VlcVideoConfig cfg = GetVlcVideoConfig();
    bool needHue = fabsf(cfg.hueDegrees) > 0.5f;
    bool needGamma = fabsf(cfg.gamma - 1.0f) > 0.01f;
    if (!needHue && !needGamma) return;

    if (needGamma && fabsf(m_cachedGamma - cfg.gamma) > 0.005f) {
        float invG = 1.0f / (std::max)(0.25f, cfg.gamma);
        for (int i = 0; i < 256; ++i) {
            float v = powf((float)i / 255.0f, invG) * 255.0f;
            m_gammaLut[i] = (uint8_t)(std::max)(0, (std::min)(255, (int)(v + 0.5f)));
        }
        m_cachedGamma = cfg.gamma;
    }

    float rad = cfg.hueDegrees * 3.14159265f / 180.0f;
    float cosA = cosf(rad), sinA = sinf(rad);
    // Standard 3x3 luminance-preserving RGB hue rotation matrix
    float m00 = 0.213f + cosA * 0.787f - sinA * 0.213f;
    float m01 = 0.715f - cosA * 0.715f - sinA * 0.715f;
    float m02 = 0.072f - cosA * 0.072f + sinA * 0.928f;
    float m10 = 0.213f - cosA * 0.213f + sinA * 0.143f;
    float m11 = 0.715f + cosA * 0.285f + sinA * 0.140f;
    float m12 = 0.072f - cosA * 0.072f - sinA * 0.283f;
    float m20 = 0.213f - cosA * 0.213f - sinA * 0.787f;
    float m21 = 0.715f - cosA * 0.715f + sinA * 0.715f;
    float m22 = 0.072f + cosA * 0.928f + sinA * 0.072f;

    int total = width * height;
    for (int i = 0; i < total; ++i) {
        uint8_t* px = pData + (size_t)i * 4;
        int b = px[0], g = px[1], r = px[2];
        if (needGamma) {
            b = m_gammaLut[b]; g = m_gammaLut[g]; r = m_gammaLut[r];
        }
        if (needHue) {
            int nr = (int)(r * m00 + g * m01 + b * m02);
            int ng = (int)(r * m10 + g * m11 + b * m12);
            int nb = (int)(r * m20 + g * m21 + b * m22);
            r = (std::max)(0, (std::min)(255, nr));
            g = (std::max)(0, (std::min)(255, ng));
            b = (std::max)(0, (std::min)(255, nb));
        }
        px[0] = (uint8_t)b; px[1] = (uint8_t)g; px[2] = (uint8_t)r;
    }
}

void CVideoRenderer::ApplyTrueTheaterSuite(uint8_t* pData, int width, int height) {
    TrueTheaterConfig cfg = GetTrueTheaterConfig();
    if (!cfg.enabled) return;
    if (!cfg.hdrEnabled && !cfg.colorEnabled && !cfg.lightingEnabled && !cfg.hdEnabled && !cfg.denoiseEnabled) return;

    const int startX = cfg.splitCompare ? (width / 2) : 0;
    const size_t totalBytes = (size_t)width * height * 4;

    // 1. Spatial pass: TrueTheater Denoise or TrueTheater HD (Edge-Directed Super-Resolution Detail)
    if ((cfg.denoiseEnabled || cfg.hdEnabled) && width >= 16 && height >= 16) {
        if (m_ttTempBuf.size() != totalBytes) m_ttTempBuf.resize(totalBytes);
        memcpy(m_ttTempBuf.data(), pData, totalBytes);
        const uint8_t* src = m_ttTempBuf.data();
        const float hdGain = cfg.hdEnabled ? (0.35f + 0.85f * (cfg.hdStrength / 100.0f)) : 0.0f;

        for (int y = 1; y < height - 1; ++y) {
            const uint8_t* rP = src + (size_t)(y - 1) * width * 4;
            const uint8_t* rC = src + (size_t)y * width * 4;
            const uint8_t* rN = src + (size_t)(y + 1) * width * 4;
            uint8_t* dRow = pData + (size_t)y * width * 4;
            int x0 = (std::max)(1, startX);
            for (int x = x0; x < width - 1; ++x) {
                int o = x * 4;
                for (int c = 0; c < 3; ++c) {
                    int center = rC[o + c];
                    int avg4 = (rP[o + c] + rN[o + c] + rC[o - 4 + c] + rC[o + 4 + c]) >> 2;
                    int val = center;
                    if (cfg.denoiseEnabled) {
                        int diff = abs(center - avg4);
                        if (diff < 18) {
                            val = (center * 5 + avg4 * 3) >> 3;
                        }
                    }
                    if (cfg.hdEnabled) {
                        // TrueTheater HD: edge-aware adaptive micro-contrast detail lift (suppresses noise halo)
                        int detail = val - avg4;
                        if (abs(detail) >= 3 && abs(detail) <= 64) {
                            val = val + (int)(detail * hdGain);
                        }
                    }
                    dRow[o + c] = (uint8_t)(std::max)(0, (std::min)(255, val));
                }
            }
        }
    }

    // 2. Per-pixel tone & color pass: TrueTheater Lighting (CLEV) + TrueTheater HDR + TrueTheater Color
    if (cfg.lightingEnabled || cfg.hdrEnabled || cfg.colorEnabled) {
        // Compute frame average luma for adaptive CLEV shadow lift
        int avgLum = 128;
        if (cfg.lightingEnabled) {
            int64_t lSum = 0; int cnt = 0;
            int stepY = (std::max)(1, height / 32);
            int stepX = (std::max)(1, width / 32);
            for (int y = 0; y < height; y += stepY) {
                const uint8_t* row = pData + (size_t)y * width * 4;
                for (int x = startX; x < width; x += stepX) {
                    const uint8_t* p = row + (size_t)x * 4;
                    lSum += (p[2] * 77 + p[1] * 150 + p[0] * 29) >> 8;
                    cnt++;
                }
            }
            if (cnt > 0) avgLum = (int)(lSum / cnt);
        }

        // Build fast 256-entry luminance curve for CLEV Lighting + TrueTheater HDR
        uint8_t ttLut[256];
        const float lightK = cfg.lightingEnabled ? (cfg.lightingStrength / 100.0f) : 0.0f;
        const float shadowLift = (avgLum < 110) ? ((110.0f - avgLum) / 110.0f * 0.28f * lightK) : (0.08f * lightK);
        for (int i = 0; i < 256; ++i) {
            float v = (float)i / 255.0f;
            if (cfg.lightingEnabled) {
                // Shadow recovery + gentle S-curve micro-contrast
                v = v + shadowLift * (1.0f - v) * sqrtf(v);
                float s = v * v * (3.0f - 2.0f * v);
                v = v * (1.0f - 0.25f * lightK) + s * (0.25f * lightK);
            }
            if (cfg.hdrEnabled) {
                // TrueTheater HDR: expand dynamic range with crisp specular pop and deep blacks
                float expV = powf((std::max)(0.0f, (std::min)(1.0f, v)), 1.08f) * 1.18f;
                v = expV / (1.0f + 0.18f * expV);
                if (v > 0.72f) v = 0.72f + (v - 0.72f) * 1.14f;
            }
            int out = (int)(v * 255.0f + 0.5f);
            ttLut[i] = (uint8_t)(std::max)(0, (std::min)(255, out));
        }

        const float colorBoostBase = cfg.colorEnabled ? (1.0f + 0.52f * (cfg.colorStrength / 100.0f)) : 1.0f;
        const float hdrGamutBoost = cfg.hdrEnabled ? 1.14f : 1.0f;

        for (int y = 0; y < height; ++y) {
            uint8_t* row = pData + (size_t)y * width * 4;
            for (int x = startX; x < width; ++x) {
                uint8_t* p = row + (size_t)x * 4;
                int b = ttLut[p[0]];
                int g = ttLut[p[1]];
                int r = ttLut[p[2]];

                if (cfg.colorEnabled || cfg.hdrEnabled) {
                    int l = (r * 77 + g * 150 + b * 29) >> 8;
                    float boost = colorBoostBase * hdrGamutBoost;
                    // TrueTheater Color Skin-Tone Protection: damp saturation boost in human skin hue band
                    if (cfg.colorEnabled && r > 75 && g > 40 && b > 20 && r > g && g > b && (r - b) > 15 && (r - g) < 85) {
                        boost = 1.0f + (boost - 1.0f) * 0.25f;
                    }
                    r = (std::max)(0, (std::min)(255, l + (int)((r - l) * boost)));
                    g = (std::max)(0, (std::min)(255, l + (int)((g - l) * boost)));
                    b = (std::max)(0, (std::min)(255, l + (int)((b - l) * boost)));
                }
                p[0] = (uint8_t)b; p[1] = (uint8_t)g; p[2] = (uint8_t)r;
            }
        }
    }
}

void CVideoRenderer::RenderVr360Projection(const uint8_t* src, int w, int h, const VlcVideoConfig& cfg, std::vector<uint8_t>& outBuf) {
    if (!src || w < 32 || h < 16) return;
    outBuf.resize((size_t)w * h * 4);

    // Precompute camera orientation basis (yaw around Y, pitch around X)
    const float PI = 3.14159265f;
    const float yaw = cfg.vrYawDeg * PI / 180.0f;
    const float pitch = cfg.vrPitchDeg * PI / 180.0f;
    const float cosY = cosf(yaw), sinY = sinf(yaw);
    const float cosP = cosf(pitch), sinP = sinf(pitch);

    const float aspect = (float)w / (float)h;
    const float tanHalfH = tanf((cfg.vrFovDeg * 0.5f) * PI / 180.0f);
    const float tanHalfV = tanHalfH / (std::max)(0.4f, aspect);
    const float invW = 2.0f / (float)w;
    const float invH = 2.0f / (float)h;
    const float inv2Pi = 1.0f / (2.0f * PI);
    const float invPi = 1.0f / PI;

    const uint32_t* src32 = reinterpret_cast<const uint32_t*>(src);
    uint32_t* dst32 = reinterpret_cast<uint32_t*>(outBuf.data());

    // Fast 2x2 step when >1080p to keep 60fps silky smooth on CPU
    int step = (w >= 1920) ? 2 : 1;
    for (int y = 0; y < h; y += step) {
        float ny = (1.0f - (y + 0.5f) * invH) * tanHalfV;
        uint32_t* dRow = dst32 + (size_t)y * w;
        for (int x = 0; x < w; x += step) {
            float nx = ((x + 0.5f) * invW - 1.0f) * tanHalfH;
            // Camera ray (nx, ny, 1.0) -> rotate by pitch then yaw
            float ry = ny * cosP + 1.0f * sinP;
            float rz = -ny * sinP + 1.0f * cosP;
            float wx = nx * cosY + rz * sinY;
            float wz = -nx * sinY + rz * cosY;
            float wy = ry;

            float len = sqrtf(wx * wx + wy * wy + wz * wz);
            float lon = atan2f(wx, wz);                       // -pi..pi
            float lat = asinf((std::max)(-1.0f, (std::min)(1.0f, wy / (len + 1e-6f)))); // -pi/2..pi/2

            float u = (lon * inv2Pi + 0.5f) * (float)(w - 1);
            float v = (0.5f - lat * invPi) * (float)(h - 1);
            int sx = ((int)u % w + w) % w;
            int sy = (std::max)(0, (std::min)(h - 1, (int)v));
            uint32_t px = src32[(size_t)sy * w + sx];
            dRow[x] = px;
            if (step == 2) {
                if (x + 1 < w) dRow[x + 1] = px;
                if (y + 1 < h) {
                    dst32[(size_t)(y + 1) * w + x] = px;
                    if (x + 1 < w) dst32[(size_t)(y + 1) * w + x + 1] = px;
                }
            }
        }
    }
}

void CVideoRenderer::DrawTrueTheaterAndVlcOverlays(HDC hdc, const RECT& viewRect) {
    int vw = viewRect.right - viewRect.left;
    int vh = viewRect.bottom - viewRect.top;
    if (vw < 120 || vh < 80) return;

    TrueTheaterConfig tt = GetTrueTheaterConfig();
    if (tt.enabled && tt.splitCompare) {
        int midX = (viewRect.left + viewRect.right) / 2;
        HPEN hDiv = CreatePen(PS_SOLID, 2, RGB(255, 195, 0));
        HGDIOBJ oldP = SelectObject(hdc, hDiv);
        MoveToEx(hdc, midX, viewRect.top, nullptr);
        LineTo(hdc, midX, viewRect.bottom);
        SelectObject(hdc, oldP);
        DeleteObject(hDiv);

        SetBkMode(hdc, TRANSPARENT);
        HFONT hF = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ oldF = SelectObject(hdc, hF);
        RECT rL = { viewRect.left + 12, viewRect.bottom - 34, midX - 12, viewRect.bottom - 10 };
        RECT rR = { midX + 12, viewRect.bottom - 34, viewRect.right - 12, viewRect.bottom - 10 };
        SetTextColor(hdc, RGB(220, 225, 232));
        DrawTextW(hdc, L"ORIGINAL", -1, &rL, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(hdc, RGB(255, 210, 50));
        DrawTextW(hdc, L"PowerDVD TrueTheater", -1, &rR, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldF);
        DeleteObject(hF);
    }

    VlcVideoConfig vlc = GetVlcVideoConfig();
    if (vlc.vr360Enabled) {
        wchar_t vrBuf[96];
        swprintf_s(vrBuf, L"360\x00B0 VR  Yaw:%+.0f\x00B0  Pitch:%+.0f\x00B0  FOV:%.0f\x00B0  (Drag to Look)",
            vlc.vrYawDeg, vlc.vrPitchDeg, vlc.vrFovDeg);
        SetBkMode(hdc, TRANSPARENT);
        HFONT hF = CreateFontW(-12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ oldF = SelectObject(hdc, hF);
        RECT r = { viewRect.left + 12, viewRect.top + 40, viewRect.right - 12, viewRect.top + 62 };
        SetTextColor(hdc, RGB(0, 230, 255));
        DrawTextW(hdc, vrBuf, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldF);
        DeleteObject(hF);
    }

    if (vlc.marqueeEnabled && !vlc.marqueeText.empty()) {
        // Expand VLC-style %H, %M, %S, %Y, %m, %d time tokens
        SYSTEMTIME st; GetLocalTime(&st);
        std::wstring txt = vlc.marqueeText;
        auto repl = [&](const wchar_t* tok, const wchar_t* val) {
            size_t pos = 0;
            while ((pos = txt.find(tok, pos)) != std::wstring::npos) {
                txt.replace(pos, wcslen(tok), val);
                pos += wcslen(val);
            }
        };
        wchar_t tH[8], tM[8], tS[8], tY[8], tMo[8], tD[8];
        swprintf_s(tH, L"%02d", st.wHour);
        swprintf_s(tM, L"%02d", st.wMinute);
        swprintf_s(tS, L"%02d", st.wSecond);
        swprintf_s(tY, L"%04d", st.wYear);
        swprintf_s(tMo, L"%02d", st.wMonth);
        swprintf_s(tD, L"%02d", st.wDay);
        repl(L"%H", tH); repl(L"%M", tM); repl(L"%S", tS);
        repl(L"%Y", tY); repl(L"%m", tMo); repl(L"%d", tD);

        SetBkMode(hdc, TRANSPARENT);
        HFONT hF = CreateFontW(-18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ oldF = SelectObject(hdc, hF);
        UINT flags = DT_SINGLELINE;
        RECT r = { viewRect.left + 16, viewRect.top + 14, viewRect.right - 16, viewRect.bottom - 14 };
        if (vlc.marqueePos == 1) flags |= DT_RIGHT | DT_TOP;
        else if (vlc.marqueePos == 2) flags |= DT_LEFT | DT_BOTTOM;
        else if (vlc.marqueePos == 3) flags |= DT_RIGHT | DT_BOTTOM;
        else flags |= DT_LEFT | DT_TOP;

        // Subtle drop shadow + crisp white foreground
        RECT rSh = { r.left + 1, r.top + 1, r.right + 1, r.bottom + 1 };
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawTextW(hdc, txt.c_str(), -1, &rSh, flags);
        SetTextColor(hdc, RGB(245, 248, 255));
        DrawTextW(hdc, txt.c_str(), -1, &r, flags);
        SelectObject(hdc, oldF);
        DeleteObject(hF);
    }
}
