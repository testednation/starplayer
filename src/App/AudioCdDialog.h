#pragma once
// AudioCdDialog.h  –  Audio CD track list + digital extraction playback
// Lists audio tracks via IOCTL_CDROM_READ_TOC; playing a track extracts it
// digitally (IOCTL_CDROM_RAW_READ, 2352-byte CDDA sectors) into a temporary
// WAV and opens it in the player engine. Works on XP and modern Windows.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

class CStarPlayerApp;

class CAudioCdDialog {
public:
    // drivePath like L"D:\\"
    static void Show(HWND hParent, CStarPlayerApp* pApp, const std::wstring& drivePath);

    // Returns the first CD-ROM drive root (L"X:\\") or empty string if none
    static std::wstring FindFirstCdDrive();
};
