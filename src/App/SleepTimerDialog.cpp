// SleepTimerDialog.cpp  –  sleep timer / after-playback action dialog
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include "SleepTimerDialog.h"

#define IDC_ST_MODE    2401
#define IDC_ST_MINUTES 2402
#define IDC_ST_ACTION  2403
#define IDC_ST_OK      2404
#define IDC_ST_CANCEL  2405

namespace {

LRESULT CALLBACK SleepWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static SleepTimerConfig* cfg = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        cfg = (SleepTimerConfig*)cs->lpCreateParams;
        return TRUE;
    }
    case WM_CREATE: {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        HWND hL1 = CreateWindowExW(0, L"STATIC", L"When:",
            WS_CHILD | WS_VISIBLE, 12, 14, 80, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hMode = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            95, 11, 230, 200, hwnd, (HMENU)(UINT_PTR)IDC_ST_MODE, nullptr, nullptr);
        const wchar_t* modes[] = { L"Off", L"In 15 minutes", L"In 30 minutes",
            L"In 45 minutes", L"In 60 minutes", L"In 90 minutes", L"In 120 minutes",
            L"After current file finishes" };
        for (auto m : modes) SendMessageW(hMode, CB_ADDSTRING, 0, (LPARAM)m);
        SendMessageW(hMode, CB_SETCURSEL, cfg->mode == 2 ? 7 : cfg->minutes / 15, 0);

        HWND hL2 = CreateWindowExW(0, L"STATIC", L"Then:",
            WS_CHILD | WS_VISIBLE, 12, 46, 80, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hAction = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            95, 43, 230, 200, hwnd, (HMENU)(UINT_PTR)IDC_ST_ACTION, nullptr, nullptr);
        const wchar_t* actions[] = { L"Stop playback", L"Exit StarPlayer", L"Shut down the computer" };
        for (auto a : actions) SendMessageW(hAction, CB_ADDSTRING, 0, (LPARAM)a);
        SendMessageW(hAction, CB_SETCURSEL, cfg->action, 0);

        HWND hOk = CreateWindowExW(0, L"BUTTON", L"OK",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            145, 84, 86, 28, hwnd, (HMENU)(UINT_PTR)IDC_ST_OK, nullptr, nullptr);
        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            239, 84, 86, 28, hwnd, (HMENU)(UINT_PTR)IDC_ST_CANCEL, nullptr, nullptr);

        HWND ctrls[] = { hL1, hMode, hL2, hAction, hOk, hCancel };
        for (HWND h : ctrls) SendMessageW(h, WM_SETFONT, (WPARAM)hFont, TRUE);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_ST_OK || id == IDCANCEL || id == IDC_ST_CANCEL) {
            if (id == IDC_ST_OK) {
                int m = (int)SendMessageW(GetDlgItem(hwnd, IDC_ST_MODE), CB_GETCURSEL, 0, 0);
                int a = (int)SendMessageW(GetDlgItem(hwnd, IDC_ST_ACTION), CB_GETCURSEL, 0, 0);
                if (m == 0) { cfg->mode = 0; }
                else if (m == 7) { cfg->mode = 2; }
                else { cfg->mode = 1; cfg->minutes = m * 15; }
                cfg->action = a;
            }
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (wParam == VK_RETURN) { SendMessageW(hwnd, WM_COMMAND, IDC_ST_OK, 0); return 0; }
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

/*static*/ bool CSleepTimerDialog::Show(HWND hParent, SleepTimerConfig& cfg) {
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerSleepTimer", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SleepWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerSleepTimer";
        RegisterClassExW(&wc);
    }

    int x = (GetSystemMetrics(SM_CXSCREEN) - 340) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 150) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerSleepTimer",
        L"Sleep Timer  –  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, 340, 150, hParent, nullptr, GetModuleHandleW(nullptr), &cfg);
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
    return true;
}
