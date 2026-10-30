#include "FFmpegDownloader.h"
#include <shlobj.h>
#include <commctrl.h>
#include <urlmon.h>
#include <filesystem>
#include <thread>
#include <atomic>
#include <vector>
#include <string>

#pragma comment(lib, "urlmon.lib")
#pragma comment(lib, "comctl32.lib")

namespace FFmpegDownloader {

#if defined(STARPLAYER_X86) || !defined(_WIN64)
static const wchar_t* FFMPEG_PRIMARY_DLL = L"avcodec-lav-63.dll";
static const wchar_t* FFMPEG_DOWNLOAD_URLS[] = {
    L"https://github.com/AnimMouse/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win32-gpl-shared.zip",
    L"https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip"
};
#else
static const wchar_t* FFMPEG_PRIMARY_DLL = L"avcodec-63.dll";
static const wchar_t* FFMPEG_DOWNLOAD_URLS[] = {
    L"https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl-shared.zip",
    L"https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip"
};
#endif

std::wstring GetInlineFFmpegBinDir() {
    wchar_t localApp[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localApp))) {
        return std::wstring(localApp) + L"\\StarPlayer\\ffmpeg\\bin";
    }
    return L"";
}

bool IsFFmpegAvailable() {
    // 1. Try default search path / already loaded
    HMODULE hMod = LoadLibraryExW(FFMPEG_PRIMARY_DLL, NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (hMod) {
        FreeLibrary(hMod);
        return true;
    }

    // 2. Check inline LocalAppData directory
    std::wstring binDir = GetInlineFFmpegBinDir();
    if (!binDir.empty()) {
        std::wstring dllPath = binDir + L"\\" + FFMPEG_PRIMARY_DLL;
        if (std::filesystem::exists(dllPath)) {
            SetDllDirectoryW(binDir.c_str());
            hMod = LoadLibraryExW(dllPath.c_str(), NULL, LOAD_LIBRARY_AS_DATAFILE);
            if (hMod) {
                FreeLibrary(hMod);
                return true;
            }
        }
    }

    // 3. Check application directory
    wchar_t exePath[MAX_PATH] = {};
    if (GetModuleFileNameW(NULL, exePath, MAX_PATH)) {
        std::filesystem::path p(exePath);
        std::wstring exeDir = p.parent_path().wstring();
        std::wstring dllPath = exeDir + L"\\" + FFMPEG_PRIMARY_DLL;
        if (std::filesystem::exists(dllPath)) {
            SetDllDirectoryW(exeDir.c_str());
            return true;
        }
    }

    return false;
}

// Custom IBindStatusCallback for real-time download progress tracking
class CDownloadCallback : public IBindStatusCallback {
private:
    LONG m_cRef;
    HWND m_hwndProgress;
    HWND m_hwndStatus;
    std::atomic<bool>* m_pCancelFlag;

public:
    CDownloadCallback(HWND hwndProgress, HWND hwndStatus, std::atomic<bool>* pCancelFlag)
        : m_cRef(1), m_hwndProgress(hwndProgress), m_hwndStatus(hwndStatus), m_pCancelFlag(pCancelFlag) {}

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IBindStatusCallback)) {
            *ppv = static_cast<IBindStatusCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG ul = InterlockedDecrement(&m_cRef);
        if (ul == 0) delete this;
        return ul;
    }

    IFACEMETHODIMP OnStartBinding(DWORD, IBinding*) override { return S_OK; }
    IFACEMETHODIMP GetPriority(LONG*) override { return S_OK; }
    IFACEMETHODIMP OnLowResource(DWORD) override { return S_OK; }
    IFACEMETHODIMP OnStopBinding(HRESULT, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP GetBindInfo(DWORD* grfBINDF, BINDINFO* pbindInfo) override {
        if (grfBINDF) *grfBINDF = BINDF_ASYNCHRONOUS | BINDF_PULLDATA | BINDF_NOWRITECACHE;
        return S_OK;
    }
    IFACEMETHODIMP OnDataAvailable(DWORD, DWORD, FORMATETC*, STGMEDIUM*) override { return S_OK; }
    IFACEMETHODIMP OnObjectAvailable(REFIID, IUnknown*) override { return S_OK; }

    IFACEMETHODIMP OnProgress(ULONG ulProgress, ULONG ulProgressMax, ULONG ulStatusCode, LPCWSTR szStatusText) override {
        if (m_pCancelFlag && m_pCancelFlag->load()) {
            return E_ABORT;
        }

        if (ulProgressMax > 0 && m_hwndProgress && IsWindow(m_hwndProgress)) {
            int pct = (int)(((double)ulProgress / (double)ulProgressMax) * 100.0);
            SendMessageW(m_hwndProgress, PBM_SETPOS, pct, 0);

            if (m_hwndStatus && IsWindow(m_hwndStatus)) {
                double curMB = (double)ulProgress / (1024.0 * 1024.0);
                double maxMB = (double)ulProgressMax / (1024.0 * 1024.0);
                wchar_t buf[128];
                swprintf_s(buf, L"Downloading: %.1f MB / %.1f MB (%d%%)", curMB, maxMB, pct);
                SetWindowTextW(m_hwndStatus, buf);
            }
        }
        return S_OK;
    }
};

struct DownloadDialogData {
    HWND hwndDlg;
    HWND hwndProgress;
    HWND hwndStatus;
    HWND hwndBtnCancel;
    std::atomic<bool> isCancelled;
    std::atomic<bool> isDone;
    bool success;
};

static LRESULT CALLBACK DownloadWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    DownloadDialogData* pData = reinterpret_cast<DownloadDialogData*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCT* cs = reinterpret_cast<CREATESTRUCT*>(lParam);
        pData = reinterpret_cast<DownloadDialogData*>(cs->lpCreateParams);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pData));
        return 0;
    }
    case WM_COMMAND: {
        if (LOWORD(wParam) == IDCANCEL || LOWORD(wParam) == 1002) { // Cancel button
            if (pData) pData->isCancelled = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE: {
        if (pData) pData->isCancelled = true;
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY: {
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

bool DownloadAndInstallInline(HWND hwndParent) {
    INITCOMMONCONTROLSEX icex = { sizeof(INITCOMMONCONTROLSEX), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icex);

    static const wchar_t* DLG_CLASS = L"StarPlayerFFmpegDownloadClass";
    WNDCLASSEXW wc = { sizeof(WNDCLASSEXW) };
    wc.lpfnWndProc = DownloadWndProc;
    wc.hInstance = GetModuleHandle(NULL);
    wc.lpszClassName = DLG_CLASS;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassExW(&wc);

    DownloadDialogData data = {};
    data.isCancelled = false;
    data.isDone = false;
    data.success = false;

    int dlgW = 460;
    int dlgH = 180;
    int dlgX = CW_USEDEFAULT;
    int dlgY = CW_USEDEFAULT;

    if (hwndParent && IsWindow(hwndParent)) {
        RECT rcParent;
        GetWindowRect(hwndParent, &rcParent);
        dlgX = rcParent.left + ((rcParent.right - rcParent.left) - dlgW) / 2;
        dlgY = rcParent.top + ((rcParent.bottom - rcParent.top) - dlgH) / 2;
    }

    HWND hwndDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
        DLG_CLASS,
        L"StarPlayer - FFmpeg Runtime Downloader",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        dlgX, dlgY, dlgW, dlgH,
        hwndParent, nullptr, GetModuleHandle(NULL), &data);

    if (!hwndDlg) return false;
    data.hwndDlg = hwndDlg;

    // Create Title / Info Label
    HWND hwndTitle = CreateWindowExW(
        0, L"STATIC",
        L"Downloading required FFmpeg playback runtime libraries...",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        24, 18, 410, 22,
        hwndDlg, nullptr, GetModuleHandle(NULL), nullptr);

    // Create Status Label
    HWND hwndStatus = CreateWindowExW(
        0, L"STATIC",
        L"Connecting to download server...",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        24, 44, 410, 20,
        hwndDlg, (HMENU)1001, GetModuleHandle(NULL), nullptr);
    data.hwndStatus = hwndStatus;

    // Create Progress Bar
    HWND hwndProgress = CreateWindowExW(
        0, PROGRESS_CLASSW,
        nullptr,
        WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
        24, 70, 400, 24,
        hwndDlg, (HMENU)1000, GetModuleHandle(NULL), nullptr);
    data.hwndProgress = hwndProgress;
    SendMessageW(hwndProgress, PBM_SETRANGE32, 0, 100);
    SendMessageW(hwndProgress, PBM_SETPOS, 0, 0);

    // Create Cancel Button
    HWND hwndBtnCancel = CreateWindowExW(
        0, L"BUTTON",
        L"Cancel",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        324, 106, 100, 28,
        hwndDlg, (HMENU)1002, GetModuleHandle(NULL), nullptr);
    data.hwndBtnCancel = hwndBtnCancel;

    // Apply default GUI font to controls
    HFONT hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    SendMessageW(hwndTitle, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(hwndStatus, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(hwndBtnCancel, WM_SETFONT, (WPARAM)hFont, TRUE);

    ShowWindow(hwndDlg, SW_SHOW);
    UpdateWindow(hwndDlg);

    // Run download on background worker thread
    std::thread worker([&data]() {
        wchar_t tempDir[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempDir);
        std::wstring zipPath = std::wstring(tempDir) + L"StarPlayer_FFmpeg_Download.zip";
        std::wstring extractDir = std::wstring(tempDir) + L"StarPlayer_FFmpeg_Extract";

        bool downloadSuccess = false;

        for (const wchar_t* url : FFMPEG_DOWNLOAD_URLS) {
            if (data.isCancelled) break;

            CDownloadCallback* pCallback = new CDownloadCallback(data.hwndProgress, data.hwndStatus, &data.isCancelled);
            pCallback->AddRef();

            SetWindowTextW(data.hwndStatus, L"Connecting to download server...");
            HRESULT hr = URLDownloadToFileW(nullptr, url, zipPath.c_str(), 0, pCallback);
            pCallback->Release();

            if (SUCCEEDED(hr) && std::filesystem::exists(zipPath)) {
                downloadSuccess = true;
                break;
            }
        }

        if (downloadSuccess && !data.isCancelled) {
            SetWindowTextW(data.hwndStatus, L"Extracting FFmpeg libraries...");
            SendMessageW(data.hwndProgress, PBM_SETPOS, 100, 0);

            // Create target directory in %LOCALAPPDATA%\StarPlayer\ffmpeg\bin
            std::wstring targetBinDir = GetInlineFFmpegBinDir();
            std::filesystem::create_directories(targetBinDir);

            // Execute PowerShell Expand-Archive (native in Windows 7/8/10/11)
            wchar_t cmd[1024];
            swprintf_s(cmd, L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -Path '%s' -DestinationPath '%s' -Force\"",
                       zipPath.c_str(), extractDir.c_str());

            STARTUPINFOW si = { sizeof(STARTUPINFOW) };
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi = {};

            if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                WaitForSingleObject(pi.hProcess, 60000); // Wait up to 60s
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }

            // Locate all .dll files in extractDir and copy them to targetBinDir
            try {
                if (std::filesystem::exists(extractDir)) {
                    for (const auto& entry : std::filesystem::recursive_directory_iterator(extractDir)) {
                        if (entry.is_regular_file() && entry.path().extension() == L".dll") {
                            std::wstring destFile = targetBinDir + L"\\" + entry.path().filename().wstring();
                            std::filesystem::copy_file(entry.path(), destFile, std::filesystem::copy_options::overwrite_existing);
                        }
                    }
                }
            } catch (...) {}

            // Clean up temporary files
            std::error_code ec;
            std::filesystem::remove(zipPath, ec);
            std::filesystem::remove_all(extractDir, ec);

            // Activate new DLL directory
            SetDllDirectoryW(targetBinDir.c_str());
            data.success = IsFFmpegAvailable();
        }

        data.isDone = true;
        PostMessageW(data.hwndDlg, WM_CLOSE, 0, 0);
    });

    // Pump dialog message loop
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (worker.joinable()) {
        worker.join();
    }

    return data.success;
}

bool EnsureFFmpegAvailable(HWND hwndParent) {
    if (IsFFmpegAvailable()) {
        return true;
    }

    int res = MessageBoxW(
        hwndParent,
        L"StarPlayer requires the FFmpeg runtime libraries to play video and audio.\n\n"
        L"FFmpeg was not detected on this system.\n"
        L"Would you like StarPlayer to automatically download and install it now?",
        L"StarPlayer - FFmpeg Required",
        MB_YESNO | MB_ICONQUESTION);

    if (res == IDYES) {
        bool ok = DownloadAndInstallInline(hwndParent);
        if (ok) {
            MessageBoxW(
                hwndParent,
                L"FFmpeg runtime libraries downloaded and installed successfully!\nPlayback is ready.",
                L"StarPlayer",
                MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            MessageBoxW(
                hwndParent,
                L"Failed to download or install FFmpeg libraries.\n"
                L"Please verify your internet connection or install FFmpeg manually.",
                L"StarPlayer",
                MB_OK | MB_ICONERROR);
            return false;
        }
    }

    return false;
}

} // namespace FFmpegDownloader
