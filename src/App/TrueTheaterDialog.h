#pragma once
#include <windows.h>
#include "../VideoRenderer.h"
#ifdef STARPLAYER_XP
#include "../AudioRendererDSound.h"
typedef CAudioRendererDSound CAudioRenderer;
#else
#include "../AudioRenderer.h"
#endif

struct TrueTheaterFullConfig {
    TrueTheaterConfig video;
    TrueTheaterAudioEnv audioEnv = TT_ENV_OFF;
    bool bassBoost = false;
    bool vocalClarifier = false;
    bool virtualSurround = false;
};

struct TrueTheaterDialogResult {
    bool applied = false;
    TrueTheaterFullConfig config;
};

class CTrueTheaterDialog {
public:
    static TrueTheaterDialogResult Show(HWND hParent, const TrueTheaterFullConfig& currentCfg);
    static TrueTheaterFullConfig LoadFromRegistry();
    static void SaveToRegistry(const TrueTheaterFullConfig& cfg);
};
