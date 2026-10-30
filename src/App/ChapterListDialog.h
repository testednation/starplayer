#pragma once
// ChapterListDialog.h  –  MKV/MP4 chapter navigation list (Ctrl+Shift+H)
// Lists embedded chapters with start times; double-click or Play seeks.
#include <windows.h>
#include "../PlayerEngine.h"

class CChapterListDialog {
public:
    static void Show(HWND hParent, CPlayerEngine* pEngine);
};
