#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#ifdef __MINGW32__
// mingw header-order workaround: mfapi/strmif must precede audioclient/ksmedia
// or TIMECODE_SAMPLE/DDPIXELFORMAT are redefined.
#include <mfapi.h>
#include <mfidl.h>
#endif
#include <windowsx.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlobj.h>
#include "thumbcache.h"
#include <shlwapi.h>
#include <timeapi.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#include <wrl/client.h>
#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <cmath>

// FFmpeg headers
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libavutil/imgutils.h>
#include <libavutil/time.h>
#include <libavutil/opt.h>
#include <libavutil/hwcontext.h>
}

#include "StarPlayerGUIDs.h"

using Microsoft::WRL::ComPtr;

extern LONG g_cDllRef;
extern HMODULE g_hModule;

inline void DllAddRef() { InterlockedIncrement(&g_cDllRef); }
inline void DllRelease() { InterlockedDecrement(&g_cDllRef); }

inline std::string WideToUtf8(const std::wstring& wideStr) {
    if (wideStr.empty()) return std::string();
    int sizeNeeded = WideCharToMultiByte(CP_UTF8, 0, wideStr.c_str(), (int)wideStr.length(), NULL, 0, NULL, NULL);
    std::string strTo(sizeNeeded, 0);
    WideCharToMultiByte(CP_UTF8, 0, wideStr.c_str(), (int)wideStr.length(), &strTo[0], sizeNeeded, NULL, NULL);
    return strTo;
}

inline std::wstring Utf8ToWide(const std::string& utf8Str) {
    if (utf8Str.empty()) return std::wstring();
    int sizeNeeded = MultiByteToWideChar(CP_UTF8, 0, utf8Str.c_str(), (int)utf8Str.length(), NULL, 0);
    std::wstring wstrTo(sizeNeeded, 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8Str.c_str(), (int)utf8Str.length(), &wstrTo[0], sizeNeeded);
    return wstrTo;
}

inline void LogDebug(const wchar_t* format, ...) {
    va_list args;
    va_start(args, format);
    wchar_t buffer[1024];
    vswprintf_s(buffer, format, args);
    va_end(args);
    OutputDebugStringW(L"[StarPlayer] ");
    OutputDebugStringW(buffer);
    OutputDebugStringW(L"\n");

    FILE* f = nullptr;
    if (_wfopen_s(&f, L"C:\\StarPlayer\\starplayer_debug.log", L"a, ccs=UTF-8") == 0 && f) {
        fwprintf(f, L"[PID %lu] %s\n", GetCurrentProcessId(), buffer);
        fclose(f);
    }
}
