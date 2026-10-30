// SubtitleSearchDialog.cpp  –  online subtitle auto-search (SubDB hash API)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wininet.h>
#include <wincrypt.h>
#include <commctrl.h>
#include <cstdio>
#include <string>
#include <filesystem>
#include "SubtitleSearchDialog.h"
#include "../PlayerEngine.h"

#pragma comment(lib, "wininet.lib")
#pragma comment(lib, "advapi32.lib")

#define IDC_SS_LANGS   2301
#define IDC_SS_DOWN    2303
#define IDC_SS_CLOSE   2304
#define IDC_SS_STATUS  2305

// Worker → UI messages
#define SS_MSG_SEARCH_DONE (WM_APP + 330)  // wParam: 1 found / 0 fail; lParam: heap wstring
#define SS_MSG_DOWN_DONE   (WM_APP + 331)  // wParam: 1 ok / 0 fail; lParam: heap wstring
#define SS_MSG_STATUS      (WM_APP + 332)  // lParam: heap wstring status text

namespace {

std::string NarrowUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring WidenUtf8(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

// ---------------- SubDB hash: MD5(first 64 KiB + last 64 KiB) ----------------
bool ComputeSubDBHash(const std::wstring& path, std::string& hexOut, std::wstring& err) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, 0, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        err = L"Cannot open media file for hashing.";
        return false;
    }
    LARGE_INTEGER size = {};
    GetFileSizeEx(hFile, &size);

    const DWORD CHUNK = 65536;
    std::string blob;
    blob.reserve(CHUNK * 2);

    char buf[65536];
    DWORD read = 0;
    if (!ReadFile(hFile, buf, CHUNK, &read, nullptr)) { CloseHandle(hFile); err = L"Read failed."; return false; }
    blob.append(buf, read);
    if (size.QuadPart > CHUNK) {
        LARGE_INTEGER pos;
        pos.QuadPart = size.QuadPart - CHUNK;
        SetFilePointerEx(hFile, pos, nullptr, FILE_BEGIN);
        if (!ReadFile(hFile, buf, CHUNK, &read, nullptr)) read = 0;
        blob.append(buf, read);
    }
    CloseHandle(hFile);

    HCRYPTPROV hProv = 0;
    HCRYPTHASH hHash = 0;
    if (!CryptAcquireContext(&hProv, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        err = L"Crypto context failed.";
        return false;
    }
    bool ok = false;
    if (CryptCreateHash(hProv, CALG_MD5, 0, 0, &hHash)) {
        if (CryptHashData(hHash, (const BYTE*)blob.data(), (DWORD)blob.size(), 0)) {
            BYTE md5[16];
            DWORD md5Len = 16;
            if (CryptGetHashParam(hHash, HP_HASHVAL, md5, &md5Len, 0)) {
                static const char* hexDigits = "0123456789abcdef";
                hexOut.reserve(32);
                for (BYTE b : md5) {
                    hexOut += hexDigits[b >> 4];
                    hexOut += hexDigits[b & 0xF];
                }
                ok = true;
            }
        }
        CryptDestroyHash(hHash);
    }
    CryptReleaseContext(hProv, 0);
    if (!ok) err = L"MD5 computation failed.";
    return ok;
}

// ---------------- HTTP GET with the SubDB-required User-Agent ----------------
std::string SubDBGet(const char* pathAndQuery, bool* netOk) {
    std::string result;
    *netOk = false;
    HINTERNET hInet = InternetOpenA("SubDB/1.0/StarPlayer/1.8",
                                    INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    if (!hInet) return result;
    HINTERNET hConn = InternetConnectA(hInet, "api.thesubdb.com",
                                       INTERNET_DEFAULT_HTTP_PORT, nullptr, nullptr,
                                       INTERNET_SERVICE_HTTP, 0, 0);
    if (hConn) {
        DWORD flags = INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD;
        HINTERNET hReq = HttpOpenRequestA(hConn, "GET", pathAndQuery, "HTTP/1.1",
                                          nullptr, nullptr, flags, 0);
        if (hReq) {
            HttpAddRequestHeadersA(hReq,
                "User-Agent: SubDB/1.0/StarPlayer/1.8\r\n", (DWORD)-1,
                HTTP_ADDREQ_FLAG_ADD | HTTP_ADDREQ_FLAG_REPLACE);
            if (HttpSendRequestA(hReq, nullptr, 0, nullptr, 0)) {
                *netOk = true;
                char buf[8192];
                DWORD read = 0;
                while (InternetReadFile(hReq, buf, sizeof(buf), &read) && read > 0) {
                    result.append(buf, read);
                    if (result.size() > 4 * 1024 * 1024) break;
                }
            }
            InternetCloseHandle(hReq);
        }
        InternetCloseHandle(hConn);
    }
    InternetCloseHandle(hInet);
    return result;
}

const wchar_t* LangName(const std::string& code) {
    if (code == "en") return L"English";     if (code == "es") return L"Spanish";
    if (code == "de") return L"German";      if (code == "fr") return L"French";
    if (code == "it") return L"Italian";     if (code == "pt") return L"Portuguese";
    if (code == "ru") return L"Russian";     if (code == "ja") return L"Japanese";
    if (code == "ko") return L"Korean";      if (code == "zh") return L"Chinese";
    if (code == "ar") return L"Arabic";      if (code == "hi") return L"Hindi";
    if (code == "tr") return L"Turkish";     if (code == "nl") return L"Dutch";
    if (code == "pl") return L"Polish";      if (code == "sv") return L"Swedish";
    if (code == "no") return L"Norwegian";   if (code == "da") return L"Danish";
    if (code == "fi") return L"Finnish";     if (code == "cs") return L"Czech";
    if (code == "hu") return L"Hungarian";   if (code == "ro") return L"Romanian";
    if (code == "el") return L"Greek";       if (code == "he") return L"Hebrew";
    if (code == "id") return L"Indonesian";  if (code == "vi") return L"Vietnamese";
    if (code == "th") return L"Thai";        if (code == "uk") return L"Ukrainian";
    if (code == "fa") return L"Persian";     if (code == "hr") return L"Croatian";
    return nullptr;
}

struct SearchCtx {
    HWND hwnd;
    HWND hList;
    HWND hStatus;
    CPlayerEngine* pEngine;
    std::wstring mediaPath;
    std::string hash;
    std::wstring langCode;
    volatile LONG workers;   // in-flight worker threads (ctx freed in WM_DESTROY only if 0)
};

void FillLanguageList(HWND hList, const std::string& csv) {
    SendMessageW(hList, LB_RESETCONTENT, 0, 0);
    size_t start = 0;
    while (start <= csv.size()) {
        size_t comma = csv.find(',', start);
        std::string code = csv.substr(start,
            (comma == std::string::npos ? csv.size() : comma) - start);
        while (!code.empty() && (code.front() == ' ' || code.front() == '\r' || code.front() == '\n')) code.erase(code.begin());
        while (!code.empty() && (code.back() == ' ' || code.back() == '\r' || code.back() == '\n')) code.pop_back();
        if (!code.empty() && code.size() <= 6) {
            const wchar_t* name = LangName(code);
            wchar_t row[96];
            if (name) swprintf_s(row, L"%s  [%hs]", name, code.c_str());
            else swprintf_s(row, L"%hs  (unknown)", code.c_str());
            int idx = (int)SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)row);
            wchar_t* pv = new wchar_t[8] {};
            MultiByteToWideChar(CP_UTF8, 0, code.c_str(), -1, pv, 7);
            SendMessageW(hList, LB_SETITEMDATA, idx, (LPARAM)pv);
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
}

DWORD WINAPI SearchThread(LPVOID lp) {
    SearchCtx* sc = (SearchCtx*)lp;

    PostMessageW(sc->hwnd, SS_MSG_STATUS, 0,
                 (LPARAM)(new std::wstring(L"Computing media hash (first/last 64 KiB)...")));
    std::wstring err;
    if (!ComputeSubDBHash(sc->mediaPath, sc->hash, err)) {
        PostMessageW(sc->hwnd, SS_MSG_SEARCH_DONE, 0, (LPARAM)(new std::wstring(err)));
        InterlockedDecrement(&sc->workers);
        return 0;
    }

    PostMessageW(sc->hwnd, SS_MSG_STATUS, 0,
                 (LPARAM)(new std::wstring(L"Searching api.thesubdb.com ...")));
    std::string q = "/?action=search&hash=" + sc->hash;
    bool netOk = false;
    std::string resp = SubDBGet(q.c_str(), &netOk);
    if (!netOk) {
        PostMessageW(sc->hwnd, SS_MSG_SEARCH_DONE, 0,
            (LPARAM)(new std::wstring(L"Network error: could not reach api.thesubdb.com")));
    } else {
        PostMessageW(sc->hwnd, SS_MSG_SEARCH_DONE, 1, (LPARAM)(new std::wstring(WidenUtf8(resp))));
    }
    InterlockedDecrement(&sc->workers);
    return 0;
}

DWORD WINAPI DownloadThread(LPVOID lp) {
    SearchCtx* sc = (SearchCtx*)lp;

    std::string q = "/?action=download&hash=" + sc->hash + "&language=" + NarrowUtf8(sc->langCode);
    bool netOk = false;
    std::string srt = SubDBGet(q.c_str(), &netOk);

    if (!netOk || srt.size() < 32) {
        PostMessageW(sc->hwnd, SS_MSG_DOWN_DONE, 0,
            (LPARAM)(new std::wstring(L"No subtitle data returned (service may be unavailable).")));
        InterlockedDecrement(&sc->workers);
        return 0;
    }

    std::wstring base = sc->mediaPath;
    size_t dot = base.rfind(L'.');
    if (dot != std::wstring::npos) base = base.substr(0, dot);
    std::wstring outPath = base + L"." + sc->langCode + L".srt";

    FILE* f = _wfopen(outPath.c_str(), L"wb");
    if (!f) {
        PostMessageW(sc->hwnd, SS_MSG_DOWN_DONE, 0,
            (LPARAM)(new std::wstring(L"Cannot write subtitle file.")));
        InterlockedDecrement(&sc->workers);
        return 0;
    }
    fwrite(srt.data(), 1, srt.size(), f);
    fclose(f);

    PostMessageW(sc->hwnd, SS_MSG_DOWN_DONE, 1, (LPARAM)(new std::wstring(outPath)));
    InterlockedDecrement(&sc->workers);
    return 0;
}

LRESULT CALLBACK SubSearchWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static SearchCtx* ctx = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (SearchCtx*)cs->lpCreateParams;
        ctx->hwnd = hwnd;
        return TRUE;
    }
    case WM_CREATE: {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        std::wstring file = std::filesystem::path(ctx->mediaPath).filename().wstring();
        if (file.size() > 60) file = file.substr(0, 60) + L"…";
        HWND hTitle = CreateWindowExW(0, L"STATIC", (L"Media: " + file).c_str(),
            WS_CHILD | WS_VISIBLE, 10, 10, 420, 20, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hTitle, WM_SETFONT, (WPARAM)hFont, TRUE);

        ctx->hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY,
            10, 36, 420, 180, hwnd, (HMENU)(UINT_PTR)IDC_SS_LANGS, nullptr, nullptr);
        SendMessageW(ctx->hList, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hDown = CreateWindowExW(0, L"BUTTON", L"Download && Load Subtitle",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            10, 226, 180, 28, hwnd, (HMENU)(UINT_PTR)IDC_SS_DOWN, nullptr, nullptr);
        SendMessageW(hDown, WM_SETFONT, (WPARAM)hFont, TRUE);
        EnableWindow(hDown, FALSE);
        HWND hClose = CreateWindowExW(0, L"BUTTON", L"Close",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            350, 226, 80, 28, hwnd, (HMENU)(UINT_PTR)IDC_SS_CLOSE, nullptr, nullptr);
        SendMessageW(hClose, WM_SETFONT, (WPARAM)hFont, TRUE);

        ctx->hStatus = CreateWindowExW(0, L"STATIC", L"Preparing...",
            WS_CHILD | WS_VISIBLE, 10, 262, 420, 20, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(ctx->hStatus, WM_SETFONT, (WPARAM)hFont, TRUE);

        SetWindowTextW(ctx->hStatus, L"Searching online subtitles (SubDB)...");
        InterlockedIncrement(&ctx->workers);
        CreateThread(nullptr, 0, SearchThread, ctx, 0, nullptr);
        return 0;
    }
    case SS_MSG_STATUS: {
        std::wstring* p = (std::wstring*)lParam;
        if (p && ctx->hStatus) { SetWindowTextW(ctx->hStatus, p->c_str()); delete p; }
        return 0;
    }
    case SS_MSG_SEARCH_DONE: {
        std::wstring* p = (std::wstring*)lParam;
        bool found = (wParam == 1);
        if (found) {
            std::string csv = NarrowUtf8(*p);
            FillLanguageList(ctx->hList, csv);
            if (SendMessageW(ctx->hList, LB_GETCOUNT, 0, 0) > 0) {
                SendMessageW(ctx->hList, LB_SETCURSEL, 0, 0);
                EnableWindow(GetDlgItem(hwnd, IDC_SS_DOWN), TRUE);
                SetWindowTextW(ctx->hStatus, L"Select a language and click Download.");
            } else {
                SetWindowTextW(ctx->hStatus,
                    L"No subtitles found for this file hash on SubDB.");
            }
        } else {
            SetWindowTextW(ctx->hStatus, p ? p->c_str() : L"Search failed.");
        }
        delete p;
        return 0;
    }
    case SS_MSG_DOWN_DONE: {
        std::wstring* p = (std::wstring*)lParam;
        bool ok = (wParam == 1);
        if (ok) {
            SetWindowTextW(ctx->hStatus, L"Subtitle downloaded and loaded.");
            if (ctx->pEngine && ctx->pEngine->LoadSubtitleFile(*p)) {
                DestroyWindow(hwnd);
            } else {
                SetWindowTextW(ctx->hStatus, L"Downloaded, but loading into the player failed.");
            }
        } else {
            SetWindowTextW(ctx->hStatus, p ? p->c_str() : L"Download failed.");
        }
        delete p;
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_SS_DOWN) {
            int sel = (int)SendMessageW(ctx->hList, LB_GETCURSEL, 0, 0);
            if (sel == LB_ERR) return 0;
            wchar_t* pv = (wchar_t*)SendMessageW(ctx->hList, LB_GETITEMDATA, sel, 0);
            if (pv && pv != (wchar_t*)LB_ERR) {
                ctx->langCode = pv;
                EnableWindow(GetDlgItem(hwnd, IDC_SS_DOWN), FALSE);
                SetWindowTextW(ctx->hStatus, L"Downloading subtitle...");
                InterlockedIncrement(&ctx->workers);
                CreateThread(nullptr, 0, DownloadThread, ctx, 0, nullptr);
            }
            return 0;
        }
        if (id == IDC_SS_CLOSE || id == IDCANCEL) { DestroyWindow(hwnd); return 0; }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        // Workers decrement `workers` after their final PostMessage; if one is
        // still in flight the small ctx is intentionally left to leak (bounded).
        if (ctx->workers == 0) delete ctx;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

/*static*/ void CSubtitleSearchDialog::Show(HWND hParent, CPlayerEngine* pEngine,
                                            const std::wstring& mediaPath)
{
    if (!pEngine || mediaPath.empty()) {
        MessageBoxW(hParent, L"Open a local media file first.",
                    L"Subtitle Search", MB_ICONINFORMATION);
        return;
    }
    std::wstring lower = mediaPath;
    for (auto& c : lower) c = towlower(c);
    if (lower.find(L"http://") == 0 || lower.find(L"https://") == 0 ||
        lower.find(L"rtsp://") == 0 || lower.find(L"rtmp://") == 0) {
        MessageBoxW(hParent,
            L"Online subtitle search needs a local media file (not a stream).",
            L"Subtitle Search", MB_ICONINFORMATION);
        return;
    }

    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerSubSearch", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SubSearchWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerSubSearch";
        RegisterClassExW(&wc);
    }

    SearchCtx* ctx = new SearchCtx();
    ctx->pEngine = pEngine;
    ctx->mediaPath = mediaPath;

    int x = (GetSystemMetrics(SM_CXSCREEN) - 450) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 330) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerSubSearch",
        L"Online Subtitle Search  –  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, 450, 330, hParent, nullptr, GetModuleHandleW(nullptr), ctx);
    if (!hwnd) { delete ctx; return; }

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
}
