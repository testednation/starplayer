#pragma once
#include "../Common.h"
#include "../PlayerEngine.h"
#include "../UIOverlay.h"

class CQuickControlDialog {
public:
    static void Show(HWND hParent, CPlayerEngine* pEngine, CUIOverlay* pOverlay);
    static void Toggle(HWND hParent, CPlayerEngine* pEngine, CUIOverlay* pOverlay);
    static bool IsOpen();
    static void Close();
};
