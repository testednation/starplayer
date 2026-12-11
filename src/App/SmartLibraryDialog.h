#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct SmartLibraryAction {
    bool playSelected = false;
    bool enqueueSelected = false;
    std::vector<std::wstring> selectedPaths;
};

class CSmartLibraryDialog {
public:
    static SmartLibraryAction Show(HWND hParent);

    // Per-file Star Ratings (0..5) persisted under HKCU\Software\StarPlayer\Ratings
    static int GetFileRating(const std::wstring& path);
    static void SetFileRating(const std::wstring& path, int stars);
    static bool IsFileFavorite(const std::wstring& path);
    static void SetFileFavorite(const std::wstring& path, bool fav);
};
