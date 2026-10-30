#pragma once
// EqEditorDialog.h  –  10-band custom equalizer editor (Ctrl+Shift+E)
// Live-applies gains to the player engine; named custom presets persist in
// HKCU\Software\StarPlayer\Equalizer\Presets (REG_BINARY, 10 floats dB).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <vector>
#include "../PlayerEngine.h"

class CEqEditorDialog {
public:
    static void Show(HWND hParent, CPlayerEngine* pEngine);

    // Shared with the app for the Audio menu's "Custom EQ Presets" section
    static std::vector<std::wstring> EnumeratePresets();
    static bool LoadPresetGains(const std::wstring& name, float gains[10]);
};
