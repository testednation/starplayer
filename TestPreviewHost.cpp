#include <windows.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <stdio.h>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")

static const GUID CLSID_StarPlayerPreview = { 0xD85A7E20, 0x3A2B, 0x4F1E, { 0x9C, 0x3E, 0xA5, 0xB2, 0xD1, 0xC8, 0xE9, 0x01 } };

static IPreviewHandler* g_pHandler = nullptr;

LRESULT CALLBACK HostWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg == WM_SIZE && g_pHandler) {
        RECT rc;
        GetClientRect(hwnd, &rc);
        g_pHandler->SetRect(&rc);
        return 0;
    }
    if (uMsg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

int wmain(int argc, wchar_t* argv[]) {
    const wchar_t* targetFile = (argc > 1) ? argv[1] : L"C:\\StarPlayer\\test_sample.mp4";
    wprintf(L"Testing preview for file: %ls\n", targetFile);

    HRESULT hr = CoInitialize(nullptr);
    printf("CoInitialize: 0x%08X\n", (unsigned int)hr);

    // Register simple window class
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = HostWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"TestHostWnd";
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassExW(&wc);

    HWND hwndHost = CreateWindowExW(
        0, L"TestHostWnd", L"StarPlayer Preview Host Test",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        100, 100, 800, 600,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);

    if (!hwndHost) {
        printf("Failed to create host window\n");
        return 1;
    }

    IPreviewHandler* pHandler = nullptr;
    // Test out of process (surrogate prevhost) just like Explorer!
    hr = CoCreateInstance(CLSID_StarPlayerPreview, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&pHandler));
    printf("CoCreateInstance (CLSCTX_LOCAL_SERVER): hr=0x%08X, pHandler=%p\n", (unsigned int)hr, pHandler);
    if (FAILED(hr) || !pHandler) {
        printf("Trying CLSCTX_INPROC_SERVER...\n");
        hr = CoCreateInstance(CLSID_StarPlayerPreview, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pHandler));
        printf("CoCreateInstance (INPROC): hr=0x%08X, pHandler=%p\n", (unsigned int)hr, pHandler);
    }

    if (!pHandler) {
        printf("Could not create IPreviewHandler\n");
        return 1;
    }

    g_pHandler = pHandler;

    IStream* pStream = nullptr;
    // Try IInitializeWithStream
    IInitializeWithStream* pInitStream = nullptr;
    if (SUCCEEDED(pHandler->QueryInterface(IID_PPV_ARGS(&pInitStream)))) {
        hr = SHCreateStreamOnFileEx(targetFile, STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &pStream);
        printf("SHCreateStreamOnFileEx: hr=0x%08X, pStream=%p\n", (unsigned int)hr, pStream);
        if (pStream) {
            hr = pInitStream->Initialize(pStream, STGM_READ);
            printf("IInitializeWithStream::Initialize: hr=0x%08X\n", (unsigned int)hr);
        }
        pInitStream->Release();
    } else {
        printf("QueryInterface for IInitializeWithStream failed!\n");
    }

    RECT rcClient;
    GetClientRect(hwndHost, &rcClient);
    printf("Host client rect: (%d, %d, %d, %d)\n", rcClient.left, rcClient.top, rcClient.right, rcClient.bottom);

    hr = pHandler->SetWindow(hwndHost, &rcClient);
    printf("SetWindow: hr=0x%08X\n", (unsigned int)hr);

    hr = pHandler->DoPreview();
    printf("DoPreview: hr=0x%08X\n", (unsigned int)hr);

    printf("Interactive preview running. Close the window to exit.\n");
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (pHandler && pHandler->TranslateAccelerator(&msg) == S_OK) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    printf("Calling Unload...\n");
    g_pHandler = nullptr;
    pHandler->Unload();
    pHandler->Release();
    if (pStream) {
        pStream->Release();
    }

    DestroyWindow(hwndHost);
    CoUninitialize();
    printf("Test finished successfully.\n");
    return 0;
}
