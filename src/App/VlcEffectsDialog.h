#pragma once
#include <windows.h>
#include <string>
#include "../VideoRenderer.h"
#ifdef STARPLAYER_XP
#include "../AudioRendererDSound.h"
typedef CAudioRendererDSound CAudioRenderer;
#else
#include "../AudioRenderer.h"
#endif

struct VlcFullEffectsConfig {
    VlcVideoConfig video;
    AudioStereoMode stereoMode = STEREO_NORMAL;
    bool audioCompressor = false;
    int audioSyncMs = 0;
    int subtitleSyncMs = 0;
};

struct VlcDialogResult {
    bool applied = false;
    VlcFullEffectsConfig config;
};

class CVlcEffectsDialog {
public:
    static VlcDialogResult Show(HWND hParent, const VlcFullEffectsConfig& currentCfg);
    static void ShowMessagesLog(HWND hParent, const std::wstring& logText);
};
