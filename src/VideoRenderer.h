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

// SVP (SmoothVideo Project) Motion Interpolation & Outer Lighting Suite
enum SvpTargetFpsMode {
    SVP_FPS_OFF = 0,
    SVP_FPS_SCREEN_REFRESH,  // Match monitor refresh rate (60/75/120/144/165/240Hz)
    SVP_FPS_2X,              // 2x source FPS (e.g. 24->48, 30->60)
    SVP_FPS_3X,              // 3x source FPS (e.g. 24->72)
    SVP_FPS_60,              // Fixed 60 fps
    SVP_FPS_120,             // Fixed 120 fps
    SVP_FPS_144,             // Fixed 144 fps
    SVP_FPS_COUNT
};

enum SvpProfileMode {
    SVP_PROFILE_AUTO = 0,    // Auto-select by resolution & source FPS
    SVP_PROFILE_CINEMA,      // 24fps Film (gentle anti-soap-opera adaptive flow)
    SVP_PROFILE_ANIME,       // 12/24fps Animation (sharp cel edges + duplicate-frame aware)
    SVP_PROFILE_SPORTS,      // High-motion sports/action (tight artifact masking)
    SVP_PROFILE_4K_PERF,     // 4K/UHD performance mode (fast coarse grid)
    SVP_PROFILE_MAX_SMOOTH,  // Uniform maximum smoothness (120/144Hz fluid flow)
    SVP_PROFILE_COUNT
};

enum SvpArtifactMask {
    SVP_MASK_DISABLED = 0,
    SVP_MASK_WEAK,
    SVP_MASK_NORMAL,
    SVP_MASK_STRONG,
    SVP_MASK_COUNT
};

enum SvpBlackBarsMode {
    SVP_BB_OFF = 0,
    SVP_BB_DETECT_ONLY,      // Detect active bounds for SVPlight without cropping
    SVP_BB_AUTOCROP,         // Automatically crop baked letterbox/pillarbox bars
    SVP_BB_COUNT
};

enum SvpOuterLightMode {
    SVP_LIGHT_OFF = 0,
    SVP_LIGHT_BLACKBARS,     // Illuminate letterbox / pillarbox bars with edge colors
    SVP_LIGHT_AMBIENT_4SIDE, // Full 4-side Ambilight outer frame glow
    SVP_LIGHT_COUNT
};

struct SvpConfig {
    bool enabled = false;
    SvpTargetFpsMode targetFpsMode = SVP_FPS_SCREEN_REFRESH;
    SvpProfileMode profile = SVP_PROFILE_AUTO;
    SvpArtifactMask artifactMask = SVP_MASK_NORMAL;
    SvpBlackBarsMode blackBarsMode = SVP_BB_OFF;
    SvpOuterLightMode outerLightMode = SVP_LIGHT_OFF;
    int outerLightIntensity = 70; // 20..100%
    bool demoSplit = false;       // Left=Original, Right=SVP Interpolated
    bool showVectors = false;     // Draw live optical flow motion vectors
};

struct SvpTelemetry {
    bool active = false;
    double sourceFps = 24.0;
    double targetFps = 60.0;
    int screenRefreshHz = 60;
    SvpProfileMode effectiveProfile = SVP_PROFILE_CINEMA;
    bool sceneCutDetected = false;
    int cropTop = 0;
    int cropBottom = 0;
    int cropLeft = 0;
    int cropRight = 0;
    double avgMotionPx = 0.0;
    bool outerLightActive = false;
};

// CyberLink PowerDVD TrueTheater Multi-Stage Video Suite
struct TrueTheaterConfig {
    bool enabled = false;          // Master TrueTheater toggle
    bool hdrEnabled = false;       // TrueTheater HDR (SDR->HDR luminance + BT.2020 boost)
    bool colorEnabled = false;     // TrueTheater Color (skin-tone-preserving vibrancy)
    int  colorStrength = 55;       // 0..100%
    bool lightingEnabled = false;  // TrueTheater Lighting / CLEV (adaptive shadow/contrast)
    int  lightingStrength = 55;    // 0..100%
    bool hdEnabled = false;        // TrueTheater HD (edge-directed super-resolution detail)
    int  hdStrength = 50;          // 0..100%
    bool denoiseEnabled = false;   // TrueTheater Video Noise Reduction
    bool splitCompare = false;     // Split-screen compare (Left: Original | Right: TrueTheater)
};

// VLC Feature Parity: Video Crop, Hue/Gamma, 360 VR Equirectangular Viewer & Marquee
enum VlcCropMode {
    VLC_CROP_ORIGINAL = 0,
    VLC_CROP_16_9,
    VLC_CROP_16_10,
    VLC_CROP_4_3,
    VLC_CROP_235_1,
    VLC_CROP_239_1,
    VLC_CROP_1_1,
    VLC_CROP_CUSTOM,
    VLC_CROP_COUNT
};

struct VlcVideoConfig {
    float hueDegrees = 0.0f;       // -180..+180 deg
    float gamma = 1.0f;            // 0.25..3.00
    VlcCropMode cropMode = VLC_CROP_ORIGINAL;
    int cropTop = 0;
    int cropBottom = 0;
    int cropLeft = 0;
    int cropRight = 0;
    bool vr360Enabled = false;     // Interactive 360-degree equirectangular VR viewer
    float vrYawDeg = 0.0f;         // -180..+180 deg
    float vrPitchDeg = 0.0f;       // -85..+85 deg
    float vrFovDeg = 90.0f;        // 45..120 deg
    bool marqueeEnabled = false;   // Live text / timestamp overlay
    std::wstring marqueeText = L"StarPlayer %H:%M:%S";
    int marqueePos = 0;            // 0=TopLeft, 1=TopRight, 2=BottomLeft, 3=BottomRight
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

    // Motion Interpolation & SVP (SmoothVideo Project) Optical Flow MEMC Engine
    std::atomic<bool> m_motionInterpEnabled;
    std::vector<uint8_t> m_interpPrevFrame;
    std::vector<uint8_t> m_svpInterpOut;
    int m_interpPrevW;
    int m_interpPrevH;

    SvpConfig m_svpConfig;
    std::mutex m_svpCfgLock;
    static const int SVP_FLOW_W = 160;
    static const int SVP_FLOW_H = 90;
    static const int SVP_GRID_X = 20;
    static const int SVP_GRID_Y = 11;
    std::vector<uint8_t> m_svpPrevLuma;
    std::vector<uint8_t> m_svpCurLuma;
    float m_svpMvX[SVP_GRID_X * SVP_GRID_Y];
    float m_svpMvY[SVP_GRID_X * SVP_GRID_Y];
    int   m_svpMvSad[SVP_GRID_X * SVP_GRID_Y];
    bool  m_svpHasFlow;
    bool  m_svpSceneCut;
    double m_svpLastFrameSec;
    double m_svpSrcIntervalSec;
    double m_svpSourceFps;
    double m_svpAvgMotionPx;
    int    m_svpScreenHz;
    std::atomic<bool> m_svpPlaying;

    // SVP Black Bars Detection & SVPlight Outer Lighting
    int m_bbTop;
    int m_bbBottom;
    int m_bbLeft;
    int m_bbRight;
    int m_bbFrameCounter;
    static const int SVP_LIGHT_ZONES = 16;
    float m_lightTop[SVP_LIGHT_ZONES][3];
    float m_lightBot[SVP_LIGHT_ZONES][3];
    float m_lightLeft[SVP_LIGHT_ZONES][3];
    float m_lightRight[SVP_LIGHT_ZONES][3];
    bool  m_lightInitialized;

    // v2.4.0: Adobe .cube 3D LUT Color Grading & Broadcast Video Scopes (Luma Waveform + RGB Parade)
    std::mutex m_lutLock;
    int m_cubeLutSize;
    std::vector<float> m_cubeLutData; // N*N*N*3 (R,G,B)
    std::wstring m_cubeLutName;
    std::atomic<bool> m_cubeLutEnabled;
    std::atomic<bool> m_scopesVisible;

    // v2.6.0: CyberLink PowerDVD TrueTheater Suite & VLC Video/360 VR/Marquee
    TrueTheaterConfig m_ttConfig;
    std::mutex m_ttCfgLock;
    std::vector<uint8_t> m_ttTempBuf;
    VlcVideoConfig m_vlcConfig;
    std::mutex m_vlcCfgLock;
    std::vector<uint8_t> m_vrOutBuf;
    uint8_t m_gammaLut[256];
    float m_cachedGamma;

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

    // Motion Interpolation & SVP (SmoothVideo Project) Full Suite API
    void SetMotionInterpEnabled(bool on);
    bool IsMotionInterpEnabled() const { return m_motionInterpEnabled.load(); }
    bool ToggleMotionInterp();
    void SetSvpConfig(const SvpConfig& cfg);
    SvpConfig GetSvpConfig() const;
    SvpTelemetry GetSvpTelemetry() const;
    void SetSvpPlaybackInfo(double sourceFps, bool isPlaying);
    int GetSvpRefreshIntervalMs() const;
    bool CaptureSvpCastJpeg(std::vector<uint8_t>& outJpeg, int maxWidth = 854);
    static const wchar_t* GetSvpTargetFpsName(SvpTargetFpsMode m);
    static const wchar_t* GetSvpProfileName(SvpProfileMode p);
    static const wchar_t* GetSvpMaskName(SvpArtifactMask m);
    static const wchar_t* GetSvpBlackBarsName(SvpBlackBarsMode b);
    static const wchar_t* GetSvpOuterLightName(SvpOuterLightMode l);

    // 3D LUT (.cube) Color Grading & Broadcast Video Scopes
    bool LoadCubeLut(const std::wstring& cubePath);
    void ClearCubeLut();
    bool IsCubeLutEnabled() const { return m_cubeLutEnabled.load(); }
    std::wstring GetCubeLutName() const;
    void ToggleVideoScopes() { m_scopesVisible = !m_scopesVisible.load(); }
    bool IsVideoScopesVisible() const { return m_scopesVisible.load(); }

    // v2.6.0: CyberLink PowerDVD TrueTheater Suite API
    void SetTrueTheaterConfig(const TrueTheaterConfig& cfg);
    TrueTheaterConfig GetTrueTheaterConfig() const;

    // v2.6.0: VLC Video Effects (Hue, Gamma, Crop, 360 VR, Marquee) API
    void SetVlcVideoConfig(const VlcVideoConfig& cfg);
    VlcVideoConfig GetVlcVideoConfig() const;
    const wchar_t* CycleVlcCropMode();
    static const wchar_t* GetVlcCropModeName(VlcCropMode m);
    void AdjustVr360View(float dYaw, float dPitch, float dFov = 0.0f);
    void ResetVr360View();
    bool IsVr360Enabled() const;

private:
    void ApplyTrueTheaterSuite(uint8_t* pData, int width, int height);
    void ApplyVlcHueGamma(uint8_t* pData, int width, int height);
    void RenderVr360Projection(const uint8_t* src, int w, int h, const VlcVideoConfig& cfg, std::vector<uint8_t>& outBuf);
    void DrawTrueTheaterAndVlcOverlays(HDC hdc, const RECT& viewRect);
    void RebuildHdrLut(HdrToneMapMode mode, float peakNits, int trc);
    void ApplyHdrToneMapping(uint8_t* pData, int width, int height, int trc);
    void ApplyCubeLut(uint8_t* pData, int width, int height);
    void DrawVideoScopes(HDC hdc, int destWidth, int destHeight);
    void UpdateSvpOpticalFlow(const uint8_t* pData, int width, int height);
    void SynthesizeSvpFrame(double alpha, const SvpConfig& cfg, int width, int height, std::vector<uint8_t>& outBuf);
    void DetectBlackBarsAndLight(const uint8_t* pData, int width, int height, const SvpConfig& cfg);
    void DrawSvpOuterLighting(HDC hdc, int dstX, int dstW, int destHeight, const RECT& viewRect, const SvpConfig& cfg);
    void DrawSvpOverlays(HDC hdc, const RECT& viewRect, const SvpConfig& cfg);
    int  QueryScreenRefreshHz() const;
    static double NowQpcSeconds();
    void ApplyMotionInterpolation(uint8_t* pData, int width, int height);
    void ApplyDeinterlacing(uint8_t* pData, int width, int height);
    void ApplyColorAdjustments(uint8_t* pData, int width, int height);
    void ApplyPixelShader(uint8_t* pData, int width, int height);
    void UpdateStabilization(const uint8_t* pData, int width, int height);
};
