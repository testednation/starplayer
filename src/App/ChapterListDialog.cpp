// ChapterListDialog.cpp  –  Chapter navigation list dialog
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include "ChapterListDialog.h"

#define IDC_CH_LIST   2101
#define IDC_CH_PLAY   2102
#define IDC_CH_CLOSE  2103

namespace {

struct ChapterCtx {
    CPlayerEngine* pEngine;
    std::vector<ChapterInfo> chapters;
    HWND hList;
    int pendingSeek;
};

std::wstring FormatHMS(double sec) {
    wchar_t b[32];
    int s = (int)sec;
    swprintf_s(b, L"%02d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    return b;
}

int GetSelectedChapter(ChapterCtx* ctx) {
    int sel = (int)SendMessageW(ctx->hList, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel >= (int)ctx->chapters.size()) return -1;
    return sel;
}

LRESULT CALLBACK ChapterWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static ChapterCtx* ctx = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (ChapterCtx*)cs->lpCreateParams;
        return TRUE;
    }
    case WM_CREATE: {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_HASSTRINGS,
            10, 10, 400, 340, hwnd, (HMENU)(UINT_PTR)IDC_CH_LIST, nullptr, nullptr);
        SendMessageW(ctx->hList, WM_SETFONT, (WPARAM)hFont, TRUE);

        for (size_t i = 0; i < ctx->chapters.size(); i++) {
            const ChapterInfo& ch = ctx->chapters[i];
            std::wstring title = ch.title.empty() ? L"(Untitled)" : ch.title;
            if (title.size() > 52) title = title.substr(0, 52) + L"…";
            wchar_t row[256];
            swprintf_s(row, L"%02zu   [%s]   %s", i + 1, FormatHMS(ch.startSec).c_str(), title.c_str());
            int idx = (int)SendMessageW(ctx->hList, LB_ADDSTRING, 0, (LPARAM)row);
            SendMessageW(ctx->hList, LB_SETITEMDATA, idx, (LPARAM)i);
        }
        if (!ctx->chapters.empty()) {
            // Highlight the chapter currently playing
            int cur = ctx->pEngine->GetChapterIndexAt(ctx->pEngine->GetPosition());
            SendMessageW(ctx->hList, LB_SETCURSEL, cur >= 0 ? cur : 0, 0);
        }

        HWND hPlay = CreateWindowExW(0, L"BUTTON", L"Play Chapter",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            200, 360, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_CH_PLAY, nullptr, nullptr);
        HWND hClose = CreateWindowExW(0, L"BUTTON", L"Close",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            310, 360, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_CH_CLOSE, nullptr, nullptr);
        SendMessageW(hPlay, WM_SETFONT, (WPARAM)hFont, TRUE);
        SendMessageW(hClose, WM_SETFONT, (WPARAM)hFont, TRUE);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int note = HIWORD(wParam);
        if (id == IDC_CH_LIST && note == LBN_DBLCLK) {
            SendMessageW(hwnd, WM_COMMAND, IDC_CH_PLAY, 0);
            return 0;
        }
        if (id == IDC_CH_PLAY) {
            int sel = GetSelectedChapter(ctx);
            if (sel >= 0) ctx->pendingSeek = sel;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_CH_CLOSE || id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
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

/*static*/ void CChapterListDialog::Show(HWND hParent, CPlayerEngine* pEngine) {
    if (!pEngine) return;

    ChapterCtx ctx = {};
    ctx.pEngine = pEngine;
    ctx.pendingSeek = -1;
    ctx.chapters = pEngine->GetChapters();
    if (ctx.chapters.empty()) {
        MessageBoxW(hParent,
            L"This media file contains no embedded chapters.\n\n"
            L"MKV (Matroska) and MP4 chapter atoms are supported.",
            L"Chapter List", MB_ICONINFORMATION);
        return;
    }

    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerChapterList", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ChapterWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerChapterList";
        RegisterClassExW(&wc);
    }

    int x = (GetSystemMetrics(SM_CXSCREEN) - 430) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 430) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerChapterList",
        L"Chapters  –  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, 430, 430, hParent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!hwnd) return;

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

    if (ctx.pendingSeek >= 0) {
        pEngine->SeekToChapter(ctx.pendingSeek);
    }
}
