#include "MediaInfoDialog.h"
#include <sstream>
#include <iomanip>
#include <filesystem>

static const wchar_t* SZ_MEDIAINFO_CLASS = L"StarPlayerMediaInfoClass";

struct DialogData {
    CPlayerEngine* pEngine;
    std::wstring filePath;
    std::wstring infoText;
    HFONT hTitleFont;
    HFONT hBodyFont;
    HFONT hMonoFont;
    HWND hCopyBtn;
    HWND hCloseBtn;
};

static LRESULT CALLBACK MediaInfoWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    DialogData* pData = (DialogData*)GetWindowLongPtr(hwnd, GWLP_USERDATA);

    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCT* cs = (CREATESTRUCT*)lParam;
        pData = (DialogData*)cs->lpCreateParams;
        SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)pData);

        // Center on parent
        RECT rcParent;
        GetWindowRect(cs->hwndParent ? cs->hwndParent : GetDesktopWindow(), &rcParent);
        int pw = rcParent.right - rcParent.left;
        int ph = rcParent.bottom - rcParent.top;
        int dw = 520;
        int dh = 600;
        int dx = rcParent.left + (pw - dw) / 2;
        int dy = rcParent.top + (ph - dh) / 2;
        SetWindowPos(hwnd, NULL, dx, dy, dw, dh, SWP_NOZORDER);

        pData->hCopyBtn = CreateWindowExW(
            0, L"BUTTON", L"Copy Details",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            30, 515, 140, 32,
            hwnd, (HMENU)1001, cs->hInstance, nullptr);

        pData->hCloseBtn = CreateWindowExW(
            0, L"BUTTON", L"Close",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            350, 515, 140, 32,
            hwnd, (HMENU)1002, cs->hInstance, nullptr);
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == 1001) { // Copy Details
            if (pData && !pData->infoText.empty()) {
                if (OpenClipboard(hwnd)) {
                    EmptyClipboard();
                    size_t bytes = (pData->infoText.length() + 1) * sizeof(wchar_t);
                    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
                    if (hg) {
                        memcpy(GlobalLock(hg), pData->infoText.c_str(), bytes);
                        GlobalUnlock(hg);
                        SetClipboardData(CF_UNICODETEXT, hg);
                    }
                    CloseClipboard();
                    MessageBoxW(hwnd, L"Media information copied to clipboard!", L"StarPlayer", MB_OK | MB_ICONINFORMATION);
                }
            }
        } else if (id == 1002 || id == IDCANCEL) { // Close
            DestroyWindow(hwnd);
        }
        return 0;
    }

    case WM_KEYDOWN: {
        if (wParam == VK_ESCAPE || wParam == VK_RETURN) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);

        // Dark background
        HBRUSH hBg = CreateSolidBrush(RGB(16, 18, 24));
        FillRect(hdc, &rc, hBg);
        DeleteObject(hBg);

        // Header banner
        RECT rcHeader = { 0, 0, rc.right, 50 };
        HBRUSH hHeaderBg = CreateSolidBrush(RGB(22, 26, 36));
        FillRect(hdc, &rcHeader, hHeaderBg);
        DeleteObject(hHeaderBg);

        HPEN hLine = CreatePen(PS_SOLID, 1, RGB(0, 180, 240));
        SelectObject(hdc, hLine);
        MoveToEx(hdc, 0, 50, NULL);
        LineTo(hdc, rc.right, 50);
        DeleteObject(hLine);

        SetBkMode(hdc, TRANSPARENT);

        // Title
        SelectObject(hdc, pData->hTitleFont);
        SetTextColor(hdc, RGB(0, 220, 255));
        RECT rcTitleText = { 20, 10, rc.right - 20, 45 };
        DrawTextW(hdc, L"MEDIA INFORMATION INSPECTOR", -1, &rcTitleText, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        // Info Body
        if (pData && !pData->infoText.empty()) {
            SelectObject(hdc, pData->hMonoFont);
            SetTextColor(hdc, RGB(220, 230, 245));
            RECT rcBody = { 24, 65, rc.right - 24, 500 };
            DrawTextW(hdc, pData->infoText.c_str(), -1, &rcBody, DT_LEFT | DT_TOP);
        }

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DESTROY: {
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void CMediaInfoDialog::Show(HWND hParent, CPlayerEngine* pEngine, const std::wstring& filePath) {
    if (!pEngine) return;

    HINSTANCE hInst = GetModuleHandle(nullptr);

    WNDCLASSEXW wc = { sizeof(WNDCLASSEXW) };
    wc.lpfnWndProc = MediaInfoWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = SZ_MEDIAINFO_CLASS;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassExW(&wc);

    DialogData data;
    data.pEngine = pEngine;
    data.filePath = filePath;

    data.hTitleFont = CreateFontW(
        -16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    data.hBodyFont = CreateFontW(
        -13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    data.hMonoFont = CreateFontW(
        -12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    // Format metadata text
    MediaStats st = pEngine->GetStats();
    double duration = pEngine->GetDuration();
    int totalSec = (int)duration;
    int hh = totalSec / 3600;
    int mm = (totalSec % 3600) / 60;
    int ss = totalSec % 60;

    std::wstring fileName = L"Unknown";
    uint64_t fileSize = 0;
    try {
        if (!filePath.empty() && std::filesystem::exists(filePath)) {
            fileName = std::filesystem::path(filePath).filename().wstring();
            fileSize = std::filesystem::file_size(filePath);
        }
    } catch (...) {}

    double sizeMb = (double)fileSize / (1024.0 * 1024.0);

    std::wstringstream ssText;
    ssText << L"[GENERAL]\n";
    ssText << L"File Name   : " << fileName << L"\n";
    ssText << L"File Size   : " << std::fixed << std::setprecision(2) << sizeMb << L" MB (" << fileSize << L" bytes)\n";
    wchar_t durBuf[32]; swprintf_s(durBuf, L"%02d:%02d:%02d", hh, mm, ss);
    ssText << L"Duration    : " << durBuf << L" (" << std::fixed << std::setprecision(2) << duration << L" sec)\n";
    ssText << L"Overall Rate: " << (st.bitrate / 1000) << L" kbps\n\n";

    ssText << L"[VIDEO STREAM]\n";
    ssText << L"Codec       : " << st.videoCodec << L"\n";
    ssText << L"Resolution  : " << st.width << L" x " << st.height << L"\n";
    if (st.height > 0) {
        double ar = (double)st.width / (double)st.height;
        ssText << L"Aspect Ratio: " << std::fixed << std::setprecision(2) << ar << L":1\n";
    }
    ssText << L"Frame Rate  : " << std::fixed << std::setprecision(2) << st.fps << L" fps\n";
    ssText << L"Scan Type   : Progressive\n";
    ssText << L"Decoder     : " << st.decoder << L"\n";
    ssText << L"Rotation    : " << pEngine->GetRotationDegrees() << L" deg\n";
    ssText << L"Mirror Mode : " << (pEngine->IsFlippedHorizontal() ? L"Active (Mirrored)" : L"Normal") << L"\n\n";

    ssText << L"[AUDIO STREAM]\n";
    ssText << L"Codec       : " << st.audioCodec << L"\n";
    ssText << L"Channels    : " << st.channels << (st.channels == 2 ? L" (Stereo)" : (st.channels == 6 ? L" (5.1 Surround)" : L"")) << L"\n";
    ssText << L"Sample Rate : " << st.sampleRate << L" Hz\n";
    ssText << L"Normalizer  : " << (pEngine->IsNormalizerEnabled() ? L"Enabled (Night Mode Active)" : L"Disabled") << L"\n\n";

    ssText << L"[NAVIGATION & CHAPTERS]\n";
    ssText << L"Chapters    : " << pEngine->GetChapterRatios().size() << L" embedded\n";
    ssText << L"Bookmarks   : " << pEngine->GetBookmarkRatios().size() << L" saved\n";

    data.infoText = ssText.str();

    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        SZ_MEDIAINFO_CLASS,
        L"StarPlayer - Media Information",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 520, 600,
        hParent, nullptr, hInst, &data);

    if (hParent) EnableWindow(hParent, FALSE);

    MSG msg;
    while (IsWindow(hDlg) && GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (hParent) {
        EnableWindow(hParent, TRUE);
        SetFocus(hParent);
    }

    DeleteObject(data.hTitleFont);
    DeleteObject(data.hBodyFont);
    DeleteObject(data.hMonoFont);
}
