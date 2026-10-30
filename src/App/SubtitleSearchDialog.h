#pragma once
// SubtitleSearchDialog.h  –  Online subtitle auto-search & download
// Uses the hash-based SubDB API (api.thesubdb.com): MD5 over the first and
// last 64 KiB of the media file identifies the movie; matching subtitles are
// downloaded as .srt next to the media file and loaded into the engine.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

class CPlayerEngine;

class CSubtitleSearchDialog {
public:
    // mediaPath must be a local file path.
    static void Show(HWND hParent, CPlayerEngine* pEngine,
                     const std::wstring& mediaPath);
};
