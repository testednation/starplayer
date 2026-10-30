#pragma once
#include "../Common.h"
#include "../PlayerEngine.h"

class CMediaInfoDialog {
public:
    static void Show(HWND hParent, CPlayerEngine* pEngine, const std::wstring& filePath);
};
