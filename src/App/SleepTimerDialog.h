#pragma once
// SleepTimerDialog.h  –  Sleep timer & after-playback actions (PotPlayer style)
// Modes: timed (15-120 min) or "end of current file"; actions: stop, exit,
// or shut down the computer.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct SleepTimerConfig {
    int  mode;    // 0 = off, 1 = N minutes, 2 = end of current file
    int  minutes; // for mode 1
    int  action;  // 0 = stop playback, 1 = exit StarPlayer, 2 = shut down PC
};

class CSleepTimerDialog {
public:
    // Shows the modal dialog; returns true if the user applied a config.
    static bool Show(HWND hParent, SleepTimerConfig& cfg);
};
