// BookmarkDialog.cpp  –  named bookmark manager (ListView) + note editor
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include <algorithm>
#include <fstream>
#include <filesystem>
#include "BookmarkDialog.h"

#pragma comment(lib, "comctl32.lib")

#define IDC_BM_LIST   2601
#define IDC_BM_ADD    2602
#define IDC_BM_JUMP   2603
#define IDC_BM_EDIT   2607
#define IDC_BM_DELETE 2604
#define IDC_BM_CLEAR  2605
#define IDC_BM_CLOSE  2606
#define IDC_BM_EXPORT 2608

// Edit dialog controls
#define IDC_BE_NAME   2651
#define IDC_BE_NOTE   2652
#define IDC_BE_OK     2653
#define IDC_BE_CANCEL 2654

namespace {

std::wstring FormatHMS(double sec) {
    wchar_t b[32];
    int s = (int)sec;
    swprintf_s(b, L"%02d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    return b;
}

struct BookmarkCtx {
    CPlayerEngine* pEngine;
    HWND hList;
    HWND hParent;
    bool changed;
    bool jumpRequested;
};

// ---------------- Name / Note editor ----------------
struct EditPayload {
    std::wstring* name;
    std::wstring* note;
    bool confirmed;
};

LRESULT CALLBACK BookmarkEditWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static EditPayload* data = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        data = (EditPayload*)cs->lpCreateParams;
        return TRUE;
    }
    case WM_CREATE: {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        HWND hL1 = CreateWindowExW(0, L"STATIC", L"Name:",
            WS_CHILD | WS_VISIBLE, 10, 12, 60, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hName = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", data->name->c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            75, 10, 245, 24, hwnd, (HMENU)(UINT_PTR)IDC_BE_NAME, nullptr, nullptr);
        SendMessageW(hName, EM_SETLIMITTEXT, 100, 0);

        HWND hL2 = CreateWindowExW(0, L"STATIC", L"Note:",
            WS_CHILD | WS_VISIBLE, 10, 42, 60, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hNote = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", data->note->c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL,
            75, 40, 245, 84, hwnd, (HMENU)(UINT_PTR)IDC_BE_NOTE, nullptr, nullptr);
        SendMessageW(hNote, EM_SETLIMITTEXT, 2000, 0);

        HWND hOk = CreateWindowExW(0, L"BUTTON", L"OK",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            148, 132, 82, 26, hwnd, (HMENU)(UINT_PTR)IDC_BE_OK, nullptr, nullptr);
        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            238, 132, 82, 26, hwnd, (HMENU)(UINT_PTR)IDC_BE_CANCEL, nullptr, nullptr);

        HWND ctrls[] = { hL1, hName, hL2, hNote, hOk, hCancel };
        for (HWND h : ctrls) SendMessageW(h, WM_SETFONT, (WPARAM)hFont, TRUE);
        SetFocus(hName);
        // Put the caret at the end of the prefilled name
        SendMessageW(hName, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_BE_OK || id == IDC_BE_CANCEL || id == IDCANCEL) {
            if (id == IDC_BE_OK) {
                auto grab = [&](int dlgId) {
                    HWND h = GetDlgItem(hwnd, dlgId);
                    int len = GetWindowTextLengthW(h);
                    std::wstring buf((size_t)(len > 0 ? len : 0) + 1, L'\0');
                    GetWindowTextW(h, &buf[0], len + 1);
                    buf.resize(len > 0 ? len : 0);
                    return buf;
                };
                *data->name = grab(IDC_BE_NAME);
                *data->note = grab(IDC_BE_NOTE);
                data->note->erase(std::remove(data->note->begin(), data->note->end(), L'\r'), data->note->end());
                data->confirmed = true;
            }
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        if (wParam == VK_RETURN && GetFocus() != GetDlgItem(hwnd, IDC_BE_NOTE)) {
            SendMessageW(hwnd, WM_COMMAND, IDC_BE_OK, 0);
            return 0;
        }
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

} // namespace (edit dialog)

// ---------------- Manager window ----------------
namespace {

void RefillList(BookmarkCtx* ctx) {
    SendMessageW(ctx->hList, LVM_DELETEALLITEMS, 0, 0);
    auto marks = ctx->pEngine->GetBookmarkList();
    int row = 0;
    for (size_t i = 0; i < marks.size(); i++) {
        const Bookmark& b = marks[i];
        wchar_t timeBuf[32];
        swprintf_s(timeBuf, L"%s  (%.1fs)", FormatHMS(b.posSec).c_str(), b.posSec);
        const std::wstring& name = b.name.empty() ? std::wstring(L"(unnamed)") : b.name;

        LVITEMW it = {};
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = row;
        it.iSubItem = 0;
        it.pszText = (LPWSTR)timeBuf;
        it.lParam = (LPARAM)i;
        int inserted = (int)SendMessageW(ctx->hList, LVM_INSERTITEMW, 0, (LPARAM)&it);
        auto setSub = [&](int col, const std::wstring& text) {
            LVITEMW sub = {};
            sub.iItem = inserted;
            sub.iSubItem = col;
            sub.pszText = (LPWSTR)text.c_str();
            SendMessageW(ctx->hList, LVM_SETITEMTEXTW, inserted, (LPARAM)&sub);
        };
        setSub(1, name);
        setSub(2, b.note);
        row++;
    }
    wchar_t title[128];
    swprintf_s(title, L"Bookmarks (%zu)  \x2013  StarPlayer", marks.size());
    if (ctx->hList) {
        HWND hFrame = GetParent(ctx->hList);
        if (hFrame) SetWindowTextW(hFrame, title);
    }
}

int GetSelectedIndex(BookmarkCtx* ctx) {
    int sel = (int)SendMessageW(ctx->hList, LVM_GETNEXTITEM, (WPARAM)-1, MAKELPARAM(LVNI_SELECTED, 0));
    if (sel < 0) return -1;
    LVITEMW it = {};
    it.mask = LVIF_PARAM;
    it.iItem = sel;
    if (!SendMessageW(ctx->hList, LVM_GETITEMW, 0, (LPARAM)&it)) return -1;
    return (int)it.lParam;
}

void JumpToSelected(BookmarkCtx* ctx) {
    int idx = GetSelectedIndex(ctx);
    if (idx < 0) return;
    auto marks = ctx->pEngine->GetBookmarkList();
    if (idx >= (int)marks.size()) return;
    double dur = ctx->pEngine->GetDuration();
    if (dur <= 0.0) return;
    ctx->pEngine->Seek(marks[idx].posSec / dur);
    ctx->jumpRequested = true;
    DestroyWindow(GetParent(ctx->hList));
}

LRESULT CALLBACK BookmarkWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static BookmarkCtx* ctx = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (BookmarkCtx*)cs->lpCreateParams;
        return TRUE;
    }
    case WM_CREATE: {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        ctx->hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL,
            10, 10, 440, 280, hwnd, (HMENU)(UINT_PTR)IDC_BM_LIST, nullptr, nullptr);
        ListView_SetExtendedListViewStyle(ctx->hList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
        SendMessageW(ctx->hList, WM_SETFONT, (WPARAM)hFont, TRUE);

        LVCOLUMNW col = {};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = (LPWSTR)L"Time";
        col.cx = 110;
        col.iSubItem = 0;
        SendMessageW(ctx->hList, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
        col.pszText = (LPWSTR)L"Name";
        col.cx = 140;
        col.iSubItem = 1;
        SendMessageW(ctx->hList, LVM_INSERTCOLUMNW, 1, (LPARAM)&col);
        col.pszText = (LPWSTR)L"Note";
        col.cx = 186;
        col.iSubItem = 2;
        SendMessageW(ctx->hList, LVM_INSERTCOLUMNW, 2, (LPARAM)&col);
        RefillList(ctx);

        struct Btn { const wchar_t* text; int id; int x; int y; int w; };
        Btn btns[] = {
            { L"Add Here", IDC_BM_ADD,    10, 298, 82 },
            { L"Jump",     IDC_BM_JUMP,  100, 298, 66 },
            { L"Edit...",  IDC_BM_EDIT,  174, 298, 66 },
            { L"Delete",   IDC_BM_DELETE,248, 298, 66 },
            { L"Clear All",IDC_BM_CLEAR, 322, 298, 74 },
            { L"Export .txt", IDC_BM_EXPORT, 10, 332, 96 },
            { L"Close",    IDC_BM_CLOSE, 450 - 10 - 66, 332, 66 },
        };
        for (auto& b : btns) {
            HWND hB = CreateWindowExW(0, L"BUTTON", b.text,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                b.x, b.y, b.w, 26, hwnd, (HMENU)(UINT_PTR)b.id, nullptr, nullptr);
            SendMessageW(hB, WM_SETFONT, (WPARAM)hFont, TRUE);
        }
        return 0;
    }
    case WM_NOTIFY: {
        NMHDR* nm = (NMHDR*)lParam;
        if (nm->idFrom == IDC_BM_LIST && nm->code == NM_DBLCLK) {
            SendMessageW(hwnd, WM_COMMAND, IDC_BM_JUMP, 0);
            return 0;
        }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_BM_ADD) {
            double cur = ctx->pEngine->GetPosition();
            std::wstring name, noteText;
            wchar_t defName[32];
            swprintf_s(defName, L"Bookmark %zu", ctx->pEngine->GetBookmarks().size() + 1);
            name = defName;
            if (CBookmarkDialog::ShowEdit(hwnd, name, noteText)) {
                ctx->pEngine->AddBookmark(cur, name, noteText);
                ctx->changed = true;
                RefillList(ctx);
            }
            return 0;
        }
        if (id == IDC_BM_JUMP) { JumpToSelected(ctx); return 0; }
        if (id == IDC_BM_EDIT) {
            int idx = GetSelectedIndex(ctx);
            if (idx < 0) return 0;
            auto marks = ctx->pEngine->GetBookmarkList();
            if (idx >= (int)marks.size()) return 0;
            std::wstring name = marks[idx].name;
            std::wstring noteText = marks[idx].note;
            if (CBookmarkDialog::ShowEdit(hwnd, name, noteText)) {
                ctx->pEngine->SetBookmarkMeta(idx, name, noteText);
                ctx->changed = true;
                RefillList(ctx);
            }
            return 0;
        }
        if (id == IDC_BM_DELETE) {
            int idx = GetSelectedIndex(ctx);
            if (idx >= 0) {
                ctx->pEngine->RemoveBookmarkAt(idx);
                ctx->changed = true;
                RefillList(ctx);
            }
            return 0;
        }
        if (id == IDC_BM_CLEAR) {
            ctx->pEngine->ClearBookmarks();
            ctx->changed = true;
            RefillList(ctx);
            return 0;
        }
        if (id == IDC_BM_EXPORT) {
            std::wstring outPath;
            if (CBookmarkDialog::ExportToTxt(ctx->pEngine, outPath)) {
                MessageBoxW(hwnd, (L"Bookmarks exported to:\n" + outPath).c_str(),
                            L"Export Bookmarks", MB_OK | MB_ICONINFORMATION);
            } else {
                MessageBoxW(hwnd, L"Nothing to export (no bookmarks, or media is a stream).",
                            L"Export Bookmarks", MB_ICONINFORMATION);
            }
            return 0;
        }
        if (id == IDC_BM_CLOSE || id == IDCANCEL) {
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

} // namespace (manager)

/*static*/ bool CBookmarkDialog::ShowEdit(HWND hParent, std::wstring& name, std::wstring& note,
                                          const wchar_t* title)
{
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerBookmarkEdit", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = BookmarkEditWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerBookmarkEdit";
        RegisterClassExW(&wc);
    }

    EditPayload data;
    data.name = &name;
    data.note = &note;
    data.confirmed = false;

    int x = (GetSystemMetrics(SM_CXSCREEN) - 340) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 200) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerBookmarkEdit", title,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, 340, 200, hParent, nullptr, GetModuleHandleW(nullptr), &data);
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
    return data.confirmed;
}

/*static*/ void CBookmarkDialog::Show(HWND hParent, CPlayerEngine* pEngine, bool& outChanged) {
    if (!pEngine) return;

    BookmarkCtx ctx = {};
    ctx.pEngine = pEngine;
    ctx.changed = false;
    ctx.jumpRequested = false;

    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerBookmarks", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = BookmarkWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerBookmarks";
        RegisterClassExW(&wc);
    }

    int x = (GetSystemMetrics(SM_CXSCREEN) - 480) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 400) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerBookmarks",
        L"Bookmarks  \x2013  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, 480, 400, hParent, nullptr, GetModuleHandleW(nullptr), &ctx);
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
    outChanged = ctx.changed;
}

/*static*/ bool CBookmarkDialog::ExportToTxt(CPlayerEngine* pEngine, std::wstring& outPath) {
    outPath.clear();
    if (!pEngine) return false;

    std::wstring media = pEngine->GetCurrentFilePath();
    if (media.empty() || media.find(L"://") != std::wstring::npos) return false;
    auto marks = pEngine->GetBookmarkList();
    if (marks.empty()) return false;

    try {
        std::filesystem::path orig(media);
        outPath = (orig.parent_path() / (orig.stem().wstring() + L"_bookmarks.txt")).wstring();

        std::wofstream f((std::filesystem::path(outPath)));
        if (!f.is_open()) return false;

        SYSTEMTIME st;
        GetLocalTime(&st);
        f << L"StarPlayer Bookmarks\n";
        f << L"File: " << orig.filename().wstring() << L"\n";
        f << L"Exported: " << st.wYear << L"-" << st.wMonth << L"-" << st.wDay
          << L" " << st.wHour << L":" << st.wMinute << L"\n";
        f << L"Bookmarks: " << marks.size() << L"\n\n";

        for (size_t i = 0; i < marks.size(); i++) {
            const Bookmark& b = marks[i];
            f << L"[" << FormatHMS(b.posSec) << L"." << (int)((b.posSec - (double)(int)b.posSec) * 10) << L"] "
              << (b.name.empty() ? std::wstring(L"Bookmark") : b.name) << L"\n";
            if (!b.note.empty()) {
                // Write multi-line notes indented
                std::wstring note = b.note;
                size_t start = 0;
                while (start <= note.size()) {
                    size_t nl = note.find(L'\n', start);
                    std::wstring line = note.substr(start,
                        (nl == std::wstring::npos ? note.size() : nl) - start);
                    if (!line.empty())
                        f << L"    " << line << L"\n";
                    if (nl == std::wstring::npos) break;
                    start = nl + 1;
                }
            }
            f << L"\n";
        }
        return true;
    } catch (...) {
        outPath.clear();
        return false;
    }
}
