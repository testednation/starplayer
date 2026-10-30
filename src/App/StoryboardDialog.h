#pragma once
#include "../Common.h"
#include "../PlayerEngine.h"
#include <vector>
#include <string>

class CStoryboardDialog {
public:
    static void Show(HWND hParent, CPlayerEngine* pEngine, const std::wstring& filePath);
};
