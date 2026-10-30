#pragma once
#include <windows.h>
#include <string>

namespace FFmpegDownloader {

// Checks whether FFmpeg runtime DLLs are available in the EXE folder,
// in %LOCALAPPDATA%\StarPlayer\ffmpeg\bin\, or in the system search path.
// If found in LocalAppData, it adds that path to the DLL search directory.
bool IsFFmpegAvailable();

// Prompts the user to download FFmpeg inline if missing.
// Returns true if FFmpeg is available (already present or successfully downloaded).
bool EnsureFFmpegAvailable(HWND hwndParent = NULL);

// Performs the inline download and extraction of FFmpeg runtime libraries
// with a native progress bar dialog.
bool DownloadAndInstallInline(HWND hwndParent = NULL);

// Gets the directory where inline FFmpeg is installed (%LOCALAPPDATA%\StarPlayer\ffmpeg\bin).
std::wstring GetInlineFFmpegBinDir();

} // namespace FFmpegDownloader
