#pragma once
#include <windows.h>
#include <string>
#include <vector>

// Native Win32 Batch Transcoder, Instant Lossless Remuxer (MKV <-> MP4) & Lossless Joiner
class CBatchTranscoderDialog {
public:
    static void Show(HWND hwndParent, const std::wstring& initialFile = L"");
    static bool RemuxLosslessNative(const std::wstring& inPath, const std::wstring& outPath, std::wstring& outErr);
    static bool ConcatLosslessNative(const std::vector<std::wstring>& inPaths, const std::wstring& outPath, std::wstring& outErr);
};
