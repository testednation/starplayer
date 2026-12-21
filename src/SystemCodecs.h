#pragma once
#include "Common.h"
#include <string>

// ============================================================================
// StarPlayer System Codec Registration Engine
// ============================================================================
// Registers StarPlayer's FFmpeg codecs into Windows system-wide frameworks so
// OTHER Windows software (Windows Photos, Explorer, Paint, Office, Movies & TV,
// Media Foundation apps, DirectShow apps, CLI/FFmpeg tools) can use them.
// ============================================================================

enum SystemCodecFlags : DWORD {
    CODEC_NONE            = 0x00,
    CODEC_WIC             = 0x01, // Windows Imaging Component (WebP, AVIF, HEIC, JXL, EXR, QOI, PSD, DDS, HDR, PNM)
    CODEC_MFT             = 0x02, // Windows Media Foundation Decoders (HEVC, AV1, VP9, VP8, MPEG2/4, Opus, FLAC, Vorbis, AC3, EAC3, ALAC, DTS)
    CODEC_SHELL_THUMBS    = 0x04, // Windows Explorer Thumbnails & Preview for 30+ video & image formats
    CODEC_SYSTEM_PATH     = 0x08, // Expose StarPlayer's FFmpeg shared DLLs in PATH + STARPLAYER_FFMPEG_DIR
    CODEC_DIRECTSHOW_LAV  = 0x10, // DirectShow Legacy Filter Pack (LAVSplitter / LAVVideo / LAVAudio)
    CODEC_SHELL_NAMESPACE = 0x20, // Windows Explorer Shell Namespace ("StarPlayer" in This PC & Sidebar)
    CODEC_CLI_ALIAS       = 0x40, // "starplayer" command alias (App Paths + WindowsApps shim)
    CODEC_OPEN_WITH_MEDIA = 0x80, // Register as Media Player in Windows "Open With" & Default Apps
    CODEC_WMP_ALIAS       = 0x100,// Replace Windows Media Player ("wmplayer" alias + IFEO redirect, reversible)
    CODEC_MF_HANDLERS     = 0x200,// v2.7.0 MF byte-stream + scheme handlers (MKV/WebM/AVI/... containers, HLS/DASH/RTSP)
    CODEC_MFT_ENCODERS    = 0x400,// v2.7.0 MF encoder + video-processor MFTs
    CODEC_WIC_ENCODER     = 0x800,// v2.7.0 WIC bitmap encoder (PNG/JPEG/WebP/AVIF/JXL/...)
    CODEC_HW_MFT_SINKS    = 0x1000,// v2.9.0 async hardware MFTs + media sinks/muxers
    CODEC_ALL_NATIVE      = CODEC_WIC | CODEC_MFT | CODEC_SHELL_THUMBS | CODEC_SYSTEM_PATH | CODEC_SHELL_NAMESPACE | CODEC_CLI_ALIAS | CODEC_OPEN_WITH_MEDIA | CODEC_MF_HANDLERS | CODEC_MFT_ENCODERS | CODEC_WIC_ENCODER | CODEC_HW_MFT_SINKS
};

struct SystemCodecStatus {
    bool wicInstalled;
    bool mftInstalled;
    bool shellThumbsInstalled;
    bool systemPathInstalled;
    bool directShowLavInstalled;
    bool shellNamespaceInstalled;
    bool cliAliasInstalled;
    bool wmpAliasInstalled;
    bool openWithMediaInstalled;
    bool isAdmin;
};

namespace SystemCodecs {
    bool IsProcessElevated();
    std::wstring GetShellExtDllPath();
    std::wstring GetAppDirectory();

    SystemCodecStatus QueryStatus();

    // Register / unregister individual subsystems
    bool RegisterWicCodecs(const std::wstring& dllPath, std::wstring& errOut);
    bool UnregisterWicCodecs();

    bool RegisterMftCodecs(const std::wstring& dllPath, std::wstring& errOut);
    bool UnregisterMftCodecs();

    bool RegisterShellExtensions(const std::wstring& dllPath, std::wstring& errOut);
    bool UnregisterShellExtensions(const std::wstring& dllPath);

    bool RegisterSystemFFmpegPath(const std::wstring& appDir, std::wstring& errOut);
    bool UnregisterSystemFFmpegPath(const std::wstring& appDir);

    bool InstallDirectShowLavFilters(const std::wstring& appDir, std::wstring& errOut);
    bool UninstallDirectShowLavFilters(const std::wstring& appDir);

    bool RegisterShellNamespace(const std::wstring& dllPath, const std::wstring& exePath, std::wstring& errOut);
    bool UnregisterShellNamespace();

    bool RegisterStarPlayerAlias(const std::wstring& exePath, std::wstring& errOut);
    bool UnregisterStarPlayerAlias();

    bool RegisterWmplayerAlias(const std::wstring& exePath, std::wstring& errOut);
    bool UnregisterWmplayerAlias();

    bool RegisterOpenWithMediaPlayer(const std::wstring& exePath, std::wstring& errOut);
    bool UnregisterOpenWithMediaPlayer();

    // KitSlate-style one-click camera/pro-format claim (.mxf, .mov, .m4v, .braw, .r3d, .aiff, .dng)
    bool ClaimCameraAndMxfDefaults(const std::wstring& exePath, std::wstring& reportOut);

    // Apply a bitmask of desired subsystems (enables checked ones, removes unchecked ones)
    bool ApplySelection(DWORD desiredFlags, std::wstring& summaryOut);

    // Uninstall all system-wide codec registrations cleanly
    bool UninstallAll(std::wstring& summaryOut);

    // Live end-to-end verification: asks Windows WIC (IWICImagingFactory) to decode a test image
    // through the registered StarPlayer WIC COM codec.
    bool TestWicCodecLive(std::wstring& reportOut);

    // ---- v2.7.0 Media Foundation replacement + WIC encoder ----
    bool RegisterMfHandlers(const std::wstring& dllPath, std::wstring& errOut);
    bool UnregisterMfHandlers();
    bool RegisterMftEncoders(const std::wstring& dllPath, std::wstring& errOut);
    bool UnregisterMftEncoders();
    bool RegisterWicEncoder(const std::wstring& dllPath, std::wstring& errOut);
    bool UnregisterWicEncoder();

    enum class ReplaceMode { Stock, StarPreferred, StarOnly };
    // Stock: unregister Star MF/WIC. StarPreferred: register all Star codecs (stock fallback kept).
    // StarOnly: StarPreferred + back up then disable stock MF byte-stream/scheme handlers for
    // claimed extensions/schemes (backup file + RestoreStockCodecs). Stock decoder MFTs are
    // reported, not unregistered (no safely reversible documented mechanism). System32
    // mfplat.dll/mf.dll/windowscodecs.dll are never touched; no DRM replacement is claimed.
    bool ApplyReplaceMode(ReplaceMode mode, std::wstring& summaryOut);
    bool RestoreStockCodecs(std::wstring& summaryOut);
    std::wstring StockBackupPath();
    bool TestMfLive(std::wstring& reportOut);
    // v2.9.0 async hardware MFTs + media sinks
    bool RegisterHardwareAndSinks(const std::wstring& dllPath, std::wstring& errOut);
    bool UnregisterHardwareAndSinks();
}
