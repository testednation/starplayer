#pragma once
#include <windows.h>
#include <string>
#include "../VideoRenderer.h"

struct SvpDialogResult {
    bool applied = false;
    bool launchSvpCode = false;
    int  svpCodeTargetFps = 60;
    SvpConfig config;
};

class CSvpControlDialog {
public:
    static const UINT WM_SVPCODE_DONE = WM_APP + 345; // wParam: 1=ok, 0=err; lParam: std::wstring*

    static SvpDialogResult Show(HWND hParent, const SvpConfig& currentCfg, const SvpTelemetry& telemetry, bool hasActiveMedia);
    static SvpConfig LoadFromRegistry();
    static void SaveToRegistry(const SvpConfig& cfg);

    // SVPcode: One-click permanent HFR optical-flow transcode (60 / 120 fps) via ffmpeg minterpolate
    static bool LaunchSvpCodeTranscode(HWND hNotifyWnd, const std::wstring& srcPath, int targetFps, std::wstring& outDestPath, std::wstring& outErr);
};
