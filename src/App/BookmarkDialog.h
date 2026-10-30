#pragma once
// BookmarkDialog.h  –  named bookmark manager (Ctrl+Shift+B) with notes
// Lists the current file's bookmarks (time / name / note) with jump, edit,
// delete and clear. Persistence lives in the app (registry); the engine
// holds the live list. ShowEdit is also used by the Ctrl+Alt+B quick flow.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include "../PlayerEngine.h"

class CBookmarkDialog {
public:
    // Manager window. outChanged = the user modified the list (caller persists).
    static void Show(HWND hParent, CPlayerEngine* pEngine, bool& outChanged);

    // Small name/note editor. Returns true on OK with updated strings.
    static bool ShowEdit(HWND hParent, std::wstring& name, std::wstring& note,
                         const wchar_t* title = L"Bookmark");

    // Writes "<video>_bookmarks.txt" next to the media file so notes travel
    // with it. Returns false when there is nothing to export.
    static bool ExportToTxt(CPlayerEngine* pEngine, std::wstring& outPath);
};
