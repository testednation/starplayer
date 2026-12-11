#pragma once
#include <windows.h>
#ifdef STARPLAYER_XP
#include "../AudioRendererDSound.h"
typedef CAudioRendererDSound CAudioRenderer;
#else
#include "../AudioRenderer.h"
#endif

struct JplayDialogResult {
    bool applied = false;
    bool enterHibernate = false;
    JplayConfig config;
};

class CJplaySettingsDialog {
public:
    static JplayDialogResult Show(HWND hParent, const JplayConfig& currentCfg, const JplayTelemetry& telemetry);
    static JplayConfig LoadFromRegistry();
    static void SaveToRegistry(const JplayConfig& cfg);
};
