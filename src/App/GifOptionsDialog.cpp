// GifOptionsDialog.cpp  –  animated GIF export options
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include "GifOptionsDialog.h"

#define IDC_GO_FPS    2501
#define IDC_GO_WIDTH  2502
#define IDC_GO_SPEED  2503
#define IDC_GO_EXPORT 2504
#define IDC_GO_CANCEL 2505

namespace {

// Returns combo index for a value, or adds it if missing
int FindOrAdd(HWND hCombo, const wchar_t* text) {
    int n = (int)SendMessageW(hCombo, CB_GETCOUNT, 0, 0);
    wchar_t buf[64];
    for (int i = 0; i < n; i++) {
        SendMessageW(hCombo, CB_GETLBTEXT, i, (LPARAM)buf);
        if (wcscmp(buf, text) == 0) return i;
    }
    int idx = (int)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)text);
    return idx;
}

int SelectValue(HWND hCombo, const wchar_t* text) {
    return FindOrAdd(hCombo, text);
}

std::wstring ComboText(HWND hCombo) {
    int sel = (int)SendMessageW(hCombo, CB_GETCURSEL, 0, 0);
    if (sel < 0) return L"";
    wchar_t buf[64] = {};
    SendMessageW(hCombo, CB_GETLBTEXT, sel, (LPARAM)buf);
    return buf;
}

LRESULT CALLBACK GifWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static GifOptions* opts = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        opts = (GifOptions*)cs->lpCreateParams;
        return TRUE;
    }
    case WM_CREATE: {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        struct Row { const wchar_t* label; int id; int y; const wchar_t* items[6]; };
        // fps
        HWND hL1 = CreateWindowExW(0, L"STATIC", L"Frame rate:", WS_CHILD | WS_VISIBLE,
            12, 14, 90, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hFps = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            105, 11, 120, 220, hwnd, (HMENU)(UINT_PTR)IDC_GO_FPS, nullptr, nullptr);
        for (auto s : { L"8 fps", L"10 fps", L"12 fps", L"15 fps", L"20 fps", L"24 fps" })
            SendMessageW(hFps, CB_ADDSTRING, 0, (LPARAM)s);

        HWND hL2 = CreateWindowExW(0, L"STATIC", L"Width:", WS_CHILD | WS_VISIBLE,
            12, 46, 90, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hWidth = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            105, 43, 120, 220, hwnd, (HMENU)(UINT_PTR)IDC_GO_WIDTH, nullptr, nullptr);
        for (auto s : { L"256 px", L"320 px", L"480 px", L"640 px", L"800 px", L"960 px" })
            SendMessageW(hWidth, CB_ADDSTRING, 0, (LPARAM)s);

        HWND hL3 = CreateWindowExW(0, L"STATIC", L"Speed:", WS_CHILD | WS_VISIBLE,
            12, 78, 90, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hSpeed = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            105, 75, 120, 220, hwnd, (HMENU)(UINT_PTR)IDC_GO_SPEED, nullptr, nullptr);
        for (auto s : { L"0.5x (slow)", L"1.0x (normal)", L"1.5x", L"2.0x (fast)" })
            SendMessageW(hSpeed, CB_ADDSTRING, 0, (LPARAM)s);

        // Preselect from the caller's current options
        wchar_t tmp[32];
        swprintf_s(tmp, L"%d fps", opts->fps);
        SendMessageW(hFps, CB_SETCURSEL, SelectValue(hFps, tmp), 0);
        swprintf_s(tmp, L"%d px", opts->width);
        SendMessageW(hWidth, CB_SETCURSEL, SelectValue(hWidth, tmp), 0);
        int spIdx = (opts->speed <= 0.75) ? 0 : (opts->speed <= 1.25) ? 1 : (opts->speed <= 1.75) ? 2 : 3;
        SendMessageW(hSpeed, CB_SETCURSEL, spIdx, 0);

        HWND hInfo = CreateWindowExW(0, L"STATIC",
            L"Exports the A-B loop, or 5 s from the current position.",
            WS_CHILD | WS_VISIBLE, 12, 108, 320, 20, hwnd, nullptr, nullptr, nullptr);

        HWND hOk = CreateWindowExW(0, L"BUTTON", L"Export GIF",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            140, 134, 110, 28, hwnd, (HMENU)(UINT_PTR)IDC_GO_EXPORT, nullptr, nullptr);
        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            258, 134, 80, 28, hwnd, (HMENU)(UINT_PTR)IDC_GO_CANCEL, nullptr, nullptr);

        HWND ctrls[] = { hL1, hFps, hL2, hWidth, hL3, hSpeed, hInfo, hOk, hCancel };
        for (HWND h : ctrls) SendMessageW(h, WM_SETFONT, (WPARAM)hFont, TRUE);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_GO_EXPORT || id == IDC_GO_CANCEL || id == IDCANCEL) {
            if (id == IDC_GO_EXPORT) {
                std::wstring fpsS = ComboText(GetDlgItem(hwnd, IDC_GO_FPS));
                std::wstring wS = ComboText(GetDlgItem(hwnd, IDC_GO_WIDTH));
                int sp = (int)SendMessageW(GetDlgItem(hwnd, IDC_GO_SPEED), CB_GETCURSEL, 0, 0);
                swscanf_s(fpsS.c_str(), L"%d", &opts->fps);
                swscanf_s(wS.c_str(), L"%d", &opts->width);
                opts->speed = (sp == 0) ? 0.5 : (sp == 1) ? 1.0 : (sp == 2) ? 1.5 : 2.0;
                opts->confirmed = true;
            }
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (wParam == VK_RETURN) { SendMessageW(hwnd, WM_COMMAND, IDC_GO_EXPORT, 0); return 0; }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

/*static*/ bool CGifOptionsDialog::Show(HWND hParent, GifOptions& opts) {
    opts.confirmed = false;

    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerGifOptions", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = GifWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerGifOptions";
        RegisterClassExW(&wc);
    }

    int x = (GetSystemMetrics(SM_CXSCREEN) - 350) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 200) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerGifOptions",
        L"GIF Export Options  –  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, 350, 200, hParent, nullptr, GetModuleHandleW(nullptr), &opts);
    if (!hwnd) return false;

    if (hParent) EnableWindow(hParent, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (IsWindow(hwnd)) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) break;
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (hParent) {
        EnableWindow(hParent, TRUE);
        SetForegroundWindow(hParent);
    }
    return opts.confirmed;
}
