#pragma once
#include <windows.h>
#include <string>

class CTutorialDialog {
public:
    static void Show(HWND hwndParent, int initialTopicIndex = 0);
};
