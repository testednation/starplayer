// mingw-w64 import libraries omit some Media Foundation exports that exist
// in mfplat.dll on real Windows (e.g. MFCreateMediaEventQueue). Provide
// runtime-resolved shims so mingw builds link; MSVC builds use mfplat.lib.
#ifdef __MINGW32__
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <initializer_list>

extern "C" HRESULT WINAPI MFCreateMediaEventQueue(IMFMediaEventQueue** ppMediaEventQueue) {
    using Fn = HRESULT(WINAPI*)(IMFMediaEventQueue**);
    static Fn fn = []() -> Fn {
        for (const wchar_t* dll : { L"mfplat.dll", L"mfcore.dll", L"mf.dll" }) {
            HMODULE h = LoadLibraryW(dll);
            if (h) {
                auto p = (Fn)GetProcAddress(h, "MFCreateMediaEventQueue");
                if (p) return p;
            }
        }
        return nullptr;
    }();
    if (!fn) return E_NOTIMPL;
    return fn(ppMediaEventQueue);
}
#endif
