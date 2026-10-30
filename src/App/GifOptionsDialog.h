#pragma once
// GifOptionsDialog.h  –  options for the animated GIF exporter
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct GifOptions {
    int    fps;    // 8..30 (default 12)
    int    width;  // 256..1280 (default 480)
    double speed;  // 0.5 / 1.0 / 1.5 / 2.0
    bool   confirmed;
};

class CGifOptionsDialog {
public:
    // Shows the modal options dialog; returns true if the user chose Export.
    static bool Show(HWND hParent, GifOptions& opts);
};
