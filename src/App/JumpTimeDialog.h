#pragma once
// JumpTimeDialog.h  –  "Jump to time" dialog (MPC-HC / VLC Ctrl+G style)
// Parses HH:MM:SS, MM:SS or plain seconds and seeks the player engine.
#include <windows.h>
#include "../PlayerEngine.h"

class CJumpTimeDialog {
public:
    // Shows a modal jump-to-time dialog. Returns true if a seek was issued.
    static bool Show(HWND hParent, CPlayerEngine* pEngine);
};
