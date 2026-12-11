#pragma once
#include "Common.h"

enum ColorFilterPreset {
    FILTER_NORMAL = 0,
    FILTER_TEAL_ORANGE = 1,
    FILTER_VINTAGE_WARM = 2,
    FILTER_TECHNICOLOR = 3,
    FILTER_FILM_NOIR = 4,
    FILTER_COUNT = 5
};

enum PixelShaderEffect {
    SHADER_NONE = 0,
    SHADER_SHARPEN,         // PotPlayer 3x3 Unsharp Mask
    SHADER_DENOISE,         // PotPlayer 3x3 Spatial Smoothing
    SHADER_TEMPORAL_DENOISE,// PotPlayer Temporal Frame-Averaging Noise Reduction (Ctrl+M)
    SHADER_3DNR,            // PotPlayer 3D Noise Reduction (Spatial + Temporal 3DNR) (Ctrl+N)
    SHADER_WARP_SHARP,      // PotPlayer WarpSharp Edge Clarity
    SHADER_DEBLOCK,         // PotPlayer Adaptive Deblocking Filter
    SHADER_NIGHT_VISION,    // PotPlayer Night Vision Phosphor Green
    SHADER_INVERT,          // PotPlayer Invert / Negative
    SHADER_EMBOSS,          // PotPlayer Emboss Relief
    SHADER_REMAP_16_235,    // KMPlayer 16-235 TV to 0-255 PC Dynamic Range Expander
    SHADER_CONTOUR,         // KMPlayer Contour / Cartoon Edge Outline Filter
    SHADER_BRAVIA_ENGINE,   // Sony Mobile BRAVIA Engine (Contrast S-Curve + Live Colour)
    SHADER_BRAVIA_ENGINE_2, // Sony Mobile BRAVIA Engine 2 (Adaptive Tone Curve + Edge Sharpen + Triluminos)
    SHADER_X_REALITY,       // Sony X-Reality for Mobile (Super Resolution + Texture Detail Reconstruction)
    SHADER_TRUETHEATER_LIGHTING, // CyberLink PowerDVD TrueTheater Lighting & CLEV (Dynamic Contrast & Detail)
    SHADER_35MM_FILM_GRAIN,      // Sonic CinePlayer 35mm Celluloid Film Grain Simulation
    SHADER_AMD_CAS,              // AMD FidelityFX Contrast-Adaptive Sharpening (CAS) Upscaler
    SHADER_ANIME4K_RESTORE,      // Anime4K Edge Restoration & Line Thinning Upscaler
    SHADER_COUNT
};

enum HdrToneMapMode {
    HDR_TM_OFF = 0,
    HDR_TM_AUTO_ACES,    // Auto-detect HDR10/HLG/Dolby Vision -> ACES Filmic
    HDR_TM_HABLE,        // Uncharted 2 / Hable Filmic Tone-Mapping
    HDR_TM_REINHARD,     // Reinhard Extended Luminance Tone-Mapping
    HDR_TM_FORCE_ACES,   // Force ACES Filmic even without HDR metadata
    HDR_TM_COUNT
};

enum AspectRatioMode {
    ASPECT_ORIGINAL = 0,
    ASPECT_16_9,
    ASPECT_4_3,
    ASPECT_21_9,
    ASPECT_CINEMASCOPE_235,     // Sonic CinePlayer 2.35:1 Anamorphic CinemaScope
    ASPECT_CINEMASCOPE_240,     // Modern Theatrical 2.40:1 Anamorphic
    ASPECT_TRUETHEATER_STRETCH, // CyberLink PowerDVD TrueTheater Smart Non-linear Stretch
    ASPECT_FILL,
    ASPECT_COUNT
};

enum DeinterlaceMode {
    DEINTERLACE_OFF = 0,
    DEINTERLACE_BLEND,   // Field blending (comb artifact cancellation)
    DEINTERLACE_BOB,     // Line doubling / Field interpolation
    DEINTERLACE_LINEAR,  // Linear directional motion-adaptive
    DEINTERLACE_COUNT
};

enum StabilizationMode {
    STAB_OFF = 0,
    STAB_SMOOTH,         // Real-time Handheld Smooth (10% overscan, responsive jitter cancellation)
    STAB_STRONG,         // Real-time Cinema Tripod (18% overscan, heavy gimbal damping)
    STAB_COUNT
};

class CVideoRenderer {
private:
    HWND m_hwnd;
    int m_windowWidth;
    int m_windowHeight;
    int m_videoWidth;
    int m_videoHeight;

    std::vector<uint8_t> m_frameData;
    BITMAPINFO m_bmi;
    std::mutex m_renderLock;

    // Color processing (Brightness, Contrast, Saturation)
    std::atomic<int> m_brightness; // -100 to +100, default 0
    std::atomic<float> m_contrast; // 0.0 to 2.0, default 1.0f
    std::atomic<float> m_saturation; // 0.0 to 2.0, default 1.0f
    std::atomic<ColorFilterPreset> m_colorFilter; // Cinematic LUT / Filter Presets

    // PotPlayer Pixel Shaders (PxShader)
    std::atomic<PixelShaderEffect> m_pixelShader;
    std::vector<uint8_t> m_shaderTempBuf;
    std::vector<uint8_t> m_prevFrameBuf;
    int m_prevFrameWidth = 0;
    int m_prevFrameHeight = 0;

    // Option D: Rotation & Flip
    std::atomic<int> m_rotationDegrees; // 0, 90, 180, 270
    std::atomic<bool> m_flipHorizontal;
    std::vector<uint8_t> m_transformedFrameData;

    // Aspect Ratio Overrides
    std::atomic<AspectRatioMode> m_aspectRatioMode;

    // KMPlayer Motion-Adaptive Deinterlacer
    std::atomic<DeinterlaceMode> m_deinterlaceMode;

    // KMPlayer Digital Pan & Scan (Zoom: 50% - 300%, Pan X/Y offsets)
    std::atomic<float> m_zoomFactor; // 0.5f to 3.0f, default 1.0f
    std::atomic<int> m_panOffsetX;  // in pixels
    std::atomic<int> m_panOffsetY;  // in pixels

    // Real-Time Shaky Footage Video Stabilizer (Electronic Image Stabilization)
    static const int STAB_W = 96;
    static const int STAB_H = 54;
    std::atomic<StabilizationMode> m_stabMode;
    std::vector<uint8_t> m_stabPrevLuma;
    std::vector<uint8_t> m_stabCurLuma;
    std::vector<uint8_t> m_stabPrevHalf;
    std::vector<uint8_t> m_stabCurHalf;
    bool m_stabHasPrev;
    float m_stabOffsetX;
    float m_stabOffsetY;

    // HDR10 / HLG / Dolby Vision Tone-Mapping (ACES / Hable / Reinhard)
    std::atomic<HdrToneMapMode> m_hdrToneMapMode;
    std::atomic<float> m_hdrPeakNits; // 200..1000 nits, default 400
    std::atomic<bool> m_hdrContentDetected;
    int m_lastHdrTrc;
    HdrToneMapMode m_lutMode;
    float m_lutNits;
    int m_lutTrc;
    uint8_t m_hdrLut[256];

    // Motion Interpolation (Smooth Motion temporal frame blend)
    std::atomic<bool> m_motionInterpEnabled;
    std::vector<uint8_t> m_interpPrevFrame;
    int m_interpPrevW;
    int m_interpPrevH;

    // v2.4.0: Adobe .cube 3D LUT Color Grading & Broadcast Video Scopes (Luma Waveform + RGB Parade)
    std::mutex m_lutLock;
    int m_cubeLutSize;
    std::vector<float> m_cubeLutData; // N*N*N*3 (R,G,B)
    std::wstring m_cubeLutName;
    std::atomic<bool> m_cubeLutEnabled;
    std::atomic<bool> m_scopesVisible;

public:
    CVideoRenderer();
    ~CVideoRenderer();

    bool Initialize(HWND hwnd);
    void Resize(int width, int height);
    void SetVideoDimensions(int width, int height);
    void RenderFrame(AVFrame* frame, SwsContext*& swsCtx);
    void Paint(HDC hdc, int destWidth, int destHeight, int dstX = 0, int dstW = -1);
    void Clear(COLORREF bgColor);
    void Cleanup();
    bool GetThumbnail(int outW, int outH, std::vector<uint8_t>& outBgra);
    bool GetCurrentFrameCopy(std::vector<uint8_t>& outBgra, int& outW, int& outH);

    // Color Adjustments
    void AdjustBrightness(int delta);
    void AdjustContrast(float delta);
    void AdjustSaturation(float delta);
    void ResetColorAdjustments();
    int GetBrightness() const { return m_brightness.load(); }
    float GetContrast() const { return m_contrast.load(); }
    float GetSaturation() const { return m_saturation.load(); }

    // Cinematic Color Grading Presets
    void SetColorFilter(ColorFilterPreset filter);
    const wchar_t* CycleColorFilter();
    ColorFilterPreset GetColorFilter() const { return m_colorFilter.load(); }
    static const wchar_t* GetColorFilterName(ColorFilterPreset filter);

    // PotPlayer Pixel Shaders
    void SetPixelShader(PixelShaderEffect shader);
    const wchar_t* CyclePixelShader();
    PixelShaderEffect GetPixelShader() const { return m_pixelShader.load(); }
    const wchar_t* GetPixelShaderName() const { return GetPixelShaderName(m_pixelShader.load()); }
    static const wchar_t* GetPixelShaderName(PixelShaderEffect shader);

    // Option D: Video Rotation & Mirror
    void Rotate90();
    void ToggleFlipHorizontal();
    int GetRotationDegrees() const { return m_rotationDegrees.load(); }
    bool IsFlippedHorizontal() const { return m_flipHorizontal.load(); }

    // Aspect Ratio Overrides
    void SetAspectRatioMode(AspectRatioMode mode);
    const wchar_t* CycleAspectRatioMode();
    AspectRatioMode GetAspectRatioMode() const { return m_aspectRatioMode.load(); }
    const wchar_t* GetAspectRatioName() const { return GetAspectRatioName(m_aspectRatioMode.load()); }
    static const wchar_t* GetAspectRatioName(AspectRatioMode mode);

    RECT CalculateLetterboxRect(int destW, int destH, int srcW, int srcH);

    // KMPlayer Deinterlacer API
    void SetDeinterlaceMode(DeinterlaceMode mode) { m_deinterlaceMode = mode; }
    DeinterlaceMode GetDeinterlaceMode() const { return m_deinterlaceMode.load(); }
    const wchar_t* CycleDeinterlaceMode();
    static const wchar_t* GetDeinterlaceModeName(DeinterlaceMode mode);

    // LosslessCut & KMPlayer Digital Pan & Scan (Zoom & Pan)
    void AdjustZoom(float delta);
    void AdjustZoomAt(float delta, int mouseX, int mouseY, int winW, int winH);
    void SetZoom(float zoom);
    void AdjustPan(int deltaX, int deltaY);
    void ResetPanAndScan();
    float GetZoomFactor() const { return m_zoomFactor.load(); }
    int GetPanOffsetX() const { return m_panOffsetX.load(); }
    int GetPanOffsetY() const { return m_panOffsetY.load(); }

    // Real-Time Shaky Footage Stabilization (EIS)
    void SetStabilizationMode(StabilizationMode mode);
    StabilizationMode GetStabilizationMode() const { return m_stabMode.load(); }
    const wchar_t* CycleStabilizationMode();
    static const wchar_t* GetStabilizationModeName(StabilizationMode mode);
    void ResetStabilizer();

    // HDR10 / HLG / Dolby Vision Tone-Mapping
    void SetHdrToneMapMode(HdrToneMapMode mode) { m_hdrToneMapMode = mode; }
    HdrToneMapMode GetHdrToneMapMode() const { return m_hdrToneMapMode.load(); }
    const wchar_t* CycleHdrToneMapMode();
    static const wchar_t* GetHdrToneMapModeName(HdrToneMapMode mode);
    void SetHdrPeakNits(float nits);
    void AdjustHdrPeakNits(float deltaNits);
    float GetHdrPeakNits() const { return m_hdrPeakNits.load(); }
    bool IsHdrContentDetected() const { return m_hdrContentDetected.load(); }

    // Motion Interpolation (24->60fps Smooth Motion)
    void SetMotionInterpEnabled(bool on) { m_motionInterpEnabled = on; }
    bool IsMotionInterpEnabled() const { return m_motionInterpEnabled.load(); }
    bool ToggleMotionInterp() { bool n = !m_motionInterpEnabled.load(); m_motionInterpEnabled = n; return n; }

    // 3D LUT (.cube) Color Grading & Broadcast Video Scopes
    bool LoadCubeLut(const std::wstring& cubePath);
    void ClearCubeLut();
    bool IsCubeLutEnabled() const { return m_cubeLutEnabled.load(); }
    std::wstring GetCubeLutName() const;
    void ToggleVideoScopes() { m_scopesVisible = !m_scopesVisible.load(); }
    bool IsVideoScopesVisible() const { return m_scopesVisible.load(); }

private:
    void RebuildHdrLut(HdrToneMapMode mode, float peakNits, int trc);
    void ApplyHdrToneMapping(uint8_t* pData, int width, int height, int trc);
    void ApplyCubeLut(uint8_t* pData, int width, int height);
    void DrawVideoScopes(HDC hdc, int destWidth, int destHeight);
    void ApplyMotionInterpolation(uint8_t* pData, int width, int height);
    void ApplyDeinterlacing(uint8_t* pData, int width, int height);
    void ApplyColorAdjustments(uint8_t* pData, int width, int height);
    void ApplyPixelShader(uint8_t* pData, int width, int height);
    void UpdateStabilization(const uint8_t* pData, int width, int height);
};
