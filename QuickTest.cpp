#include <windows.h>
#include <shlwapi.h>
#include <stdio.h>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")

int main() {
    CoInitialize(nullptr);
    IStream* pStream = nullptr;
    HRESULT hr = SHCreateStreamOnFileEx(L"C:\\StarPlayer\\test_sample.mp4", STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &pStream);
    printf("SHCreateStreamOnFileEx hr = 0x%08X, pStream = %p\n", (unsigned int)hr, pStream);
    if (pStream) {
        STATSTG stat = {};
        if (SUCCEEDED(pStream->Stat(&stat, STATFLAG_DEFAULT))) {
            printf("stat.pwcsName = %ls\n", stat.pwcsName ? stat.pwcsName : L"(null)");
            if (stat.pwcsName) CoTaskMemFree(stat.pwcsName);
        }
        pStream->Release();
    }
    CoUninitialize();
    return 0;
}
