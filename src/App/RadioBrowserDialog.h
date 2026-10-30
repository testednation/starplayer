#pragma once
// RadioBrowserDialog.h  –  Winamp-style SHOUTcast / Icecast radio browser
// Fetches the public Icecast YP directory (dir.xiph.org/yp.xml) via WinINet,
// caches it under %APPDATA%\StarPlayer, and hands stream URLs back to the
// player through a play callback. Also accepts manual stream URLs.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <functional>

class CRadioBrowserDialog {
public:
    // playCb(ctx, url) is invoked with the selected stream URL.
    // recordCb(url) starts recording the selected station (Stop is handled
    // internally via CVideoRecorder).
    static void Show(HWND hParent,
                     std::function<void(const std::wstring&)> playCb,
                     std::function<void(const std::wstring&)> recordCb = nullptr);
};
