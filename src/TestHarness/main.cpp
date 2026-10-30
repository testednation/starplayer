#include "../Common.h"
#include "../PreviewHandler.h"
#include "../ThumbnailProvider.h"
#include <commdlg.h>

LONG g_cDllRef = 0;
HMODULE g_hModule = NULL;

static CStarPlayerPreviewHandler* g_pPreviewHandler = nullptr;

LRESULT CALLBACK TestWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_SIZE: {
        if (g_pPreviewHandler) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            g_pPreviewHandler->SetRect(&rc);
        }
        return 0;
    }
    case WM_DESTROY: {
        if (g_pPreviewHandler) {
            g_pPreviewHandler->Unload();
            g_pPreviewHandler->Release();
            g_pPreviewHandler = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    g_hModule = hInstance;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    std::wstring targetFile;
    if (lpCmdLine && wcslen(lpCmdLine) > 0) {
        std::wstring raw = lpCmdLine;
        // Trim quotes if present
        if (raw.front() == L'"' && raw.back() == L'"' && raw.length() >= 2) {
            targetFile = raw.substr(1, raw.length() - 2);
        } else {
            targetFile = raw;
        }
    } else {
        wchar_t szFile[MAX_PATH] = {};
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFile = szFile;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrFilter = L"Media Files (*.mp4;*.mkv;*.webm;*.avi;*.mov;*.flv;*.rm;*.rmvb)\0*.mp4;*.mkv;*.webm;*.avi;*.mov;*.flv;*.rm;*.rmvb;*.ra;*.ram;*.rv;*.rpm\0All Files (*.*)\0*.*\0";
        ofn.nFilterIndex = 1;
        ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
        ofn.lpstrTitle = L"StarPlayer - Select Media File for Explorer Preview";

        if (GetOpenFileNameW(&ofn)) {
            targetFile = szFile;
        } else {
            CoUninitialize();
            return 0;
        }
    }

    // Register test window class
    WNDCLASSEXW wcex = {};
    wcex.cbSize = sizeof(WNDCLASSEXW);
    wcex.style = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc = TestWndProc;
    wcex.hInstance = hInstance;
    wcex.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wcex.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wcex.lpszClassName = L"StarPlayerTestHarnessWnd";
    RegisterClassExW(&wcex);

    std::wstring title = L"StarPlayer - Explorer Preview Test Host [" + targetFile + L"]";
    HWND hwnd = CreateWindowExW(
        0,
        L"StarPlayerTestHarnessWnd",
        title.c_str(),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        854, 480,
        nullptr, nullptr,
        hInstance, nullptr);

    if (!hwnd) {
        CoUninitialize();
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // Test Thumbnail generation
    CStarPlayerThumbnailProvider* pThumb = new CStarPlayerThumbnailProvider();
    pThumb->Initialize(targetFile.c_str(), 0);
    HBITMAP hBmp = NULL;
    WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
    if (SUCCEEDED(pThumb->GetThumbnail(256, &hBmp, &alpha))) {
        LogDebug(L"Successfully generated 256x256 thumbnail for %s", targetFile.c_str());
        DeleteObject(hBmp);
    }
    pThumb->Release();

    // Create and host Preview Handler
    RECT rc;
    GetClientRect(hwnd, &rc);

    g_pPreviewHandler = new CStarPlayerPreviewHandler();
    g_pPreviewHandler->Initialize(targetFile.c_str(), 0);
    g_pPreviewHandler->SetWindow(hwnd, &rc);
    g_pPreviewHandler->DoPreview();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (g_pPreviewHandler && g_pPreviewHandler->TranslateAccelerator(&msg) == S_OK) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    CoUninitialize();
    return 0;
}
