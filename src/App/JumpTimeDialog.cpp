// JumpTimeDialog.cpp  –  "Jump to time" modal dialog
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include <cstdlib>
#include "JumpTimeDialog.h"

#define IDC_JT_EDIT    2001
#define IDC_JT_OK      2002
#define IDC_JT_CANCEL  2003

namespace {

struct JumpCtx {
    HWND hEdit;
    CPlayerEngine* pEngine;
    bool seeked;
};

// Parse "HH:MM:SS(.ms)", "MM:SS" or "123.5" seconds
double ParseTimeString(const std::wstring& s) {
    std::wstring t;
    for (wchar_t c : s) {
        if (c == L':' || c == L'.' || (c >= L'0' && c <= L'9')) t += c;
    }
    if (t.empty()) return -1.0;

    // Count colons to decide format
    int colons = 0;
    for (wchar_t c : t) if (c == L':') colons++;

    double result = 0.0;
    if (colons == 0) {
        result = wcstod(t.c_str(), nullptr);
    } else if (colons == 1) {
        size_t p = t.find(L':');
        double m = wcstod(t.substr(0, p).c_str(), nullptr);
        double sec = wcstod(t.substr(p + 1).c_str(), nullptr);
        result = m * 60.0 + sec;
    } else {
        size_t p1 = t.find(L':');
        size_t p2 = t.find(L':', p1 + 1);
        double h = wcstod(t.substr(0, p1).c_str(), nullptr);
        double m = wcstod(t.substr(p1 + 1, p2 - p1 - 1).c_str(), nullptr);
        double sec = wcstod(t.substr(p2 + 1).c_str(), nullptr);
        result = h * 3600.0 + m * 60.0 + sec;
    }
    return (result >= 0.0) ? result : -1.0;
}

LRESULT CALLBACK JumpWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static JumpCtx* ctx = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (JumpCtx*)cs->lpCreateParams;
        return TRUE;
    }
    case WM_CREATE: {
        static HFONT hFont = nullptr;
        if (!hFont) {
            hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        }
        HWND hLabel = CreateWindowExW(0, L"STATIC", L"Jump to time (HH:MM:SS, MM:SS or seconds):",
            WS_CHILD | WS_VISIBLE, 12, 12, 290, 20, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hLabel, WM_SETFONT, (WPARAM)hFont, TRUE);
        ctx->hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            12, 36, 290, 24, hwnd, (HMENU)(UINT_PTR)IDC_JT_EDIT, nullptr, nullptr);
        SendMessageW(ctx->hEdit, WM_SETFONT, (WPARAM)hFont, TRUE);
        HWND hOk = CreateWindowExW(0, L"BUTTON", L"OK",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            130, 72, 80, 26, hwnd, (HMENU)(UINT_PTR)IDC_JT_OK, nullptr, nullptr);
        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            220, 72, 80, 26, hwnd, (HMENU)(UINT_PTR)IDC_JT_CANCEL, nullptr, nullptr);
        SendMessageW(hOk, WM_SETFONT, (WPARAM)hFont, TRUE);
        SendMessageW(hCancel, WM_SETFONT, (WPARAM)hFont, TRUE);
        SetFocus(ctx->hEdit);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_JT_OK || id == IDCANCEL || id == IDC_JT_CANCEL) {
            if (id == IDC_JT_OK && ctx && ctx->pEngine) {
                int len = GetWindowTextLengthW(ctx->hEdit);
                std::wstring buf((size_t)len + 1, L'\0');
                GetWindowTextW(ctx->hEdit, &buf[0], len + 1);
                buf.resize(len);
                double sec = ParseTimeString(buf);
                double dur = ctx->pEngine->GetDuration();
                if (sec >= 0.0 && dur > 0.0) {
                    if (sec > dur) sec = dur;
                    ctx->pEngine->Seek(sec / dur);
                    ctx->seeked = true;
                }
            }
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (wParam == VK_RETURN) { SendMessageW(hwnd, WM_COMMAND, IDC_JT_OK, 0); return 0; }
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

/*static*/ bool CJumpTimeDialog::Show(HWND hParent, CPlayerEngine* pEngine) {
    if (!pEngine || pEngine->GetDuration() <= 0.0) return false;

    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerJumpTime", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = JumpWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerJumpTime";
        RegisterClassExW(&wc);
    }

    JumpCtx ctx = {};
    ctx.pEngine = pEngine;
    ctx.seeked = false;

    int x = (GetSystemMetrics(SM_CXSCREEN) - 320) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 130) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerJumpTime",
        L"Jump to Time  –  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, 320, 130, hParent, nullptr, GetModuleHandleW(nullptr), &ctx);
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
    return ctx.seeked;
}
