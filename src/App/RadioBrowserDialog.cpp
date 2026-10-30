// RadioBrowserDialog.cpp  –  SHOUTcast / Icecast radio station browser
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wininet.h>
#include <shlobj.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include <functional>
#include <atomic>
#include <cstdio>
#include "RadioBrowserDialog.h"
#include "VideoRecorder.h"

#pragma comment(lib, "wininet.lib")

#define IDC_RB_LIST    2201
#define IDC_RB_GENRE   2202
#define IDC_RB_REFRESH 2203
#define IDC_RB_PLAY    2204
#define IDC_RB_URL     2205
#define IDC_RB_PLAYURL 2206
#define IDC_RB_STATUS  2207
#define IDC_RB_CLOSE   2208
#define IDC_RB_RECORD  2209

namespace {

struct Station {
    std::wstring name;
    std::wstring url;
    std::wstring genre;
    int bitrate;
};

struct RadioCtx {
    HWND hwnd;
    HWND hList;
    HWND hGenre;
    HWND hStatus;
    HWND hRecord;
    std::vector<Station> stations;      // all fetched
    std::vector<int>     viewIndices;   // filtered indices into stations
    std::function<void(const std::wstring&)> playCb;
    std::function<void(const std::wstring&)> recordCb;
    std::atomic<bool> fetching{ false };
    volatile LONG workers = 0;          // in-flight fetch threads
    std::wstring cachePath;
};

// ---------------- tiny attribute extractor for yp.xml ----------------
// yp.xml rows look like: <entry listener_start="..." bitrate="128"
//   genre="Rock Pop" server_name="My Station" listen_url="http://..."/>
std::wstring GetAttr(const std::string& tag, const char* attr) {
    std::string key = attr;
    key += "=\"";
    size_t p = tag.find(key);
    if (p == std::string::npos) return L"";
    p += key.size();
    size_t e = tag.find('"', p);
    if (e == std::string::npos) return L"";
    std::string v = tag.substr(p, e - p);
    // basic XML entity decode
    auto rep = [&](const std::string& f, const std::string& r) {
        size_t q;
        while ((q = v.find(f)) != std::string::npos) v.replace(q, f.size(), r);
    };
    rep("&amp;", "&"); rep("&quot;", "\""); rep("&apos;", "'"); rep("&lt;", "<"); rep("&gt;", ">");
    int wlen = MultiByteToWideChar(CP_UTF8, 0, v.c_str(), (int)v.size(), nullptr, 0);
    std::wstring w((size_t)wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, v.c_str(), (int)v.size(), &w[0], wlen);
    return w;
}

void ParseYpXml(const std::string& xml, std::vector<Station>& out) {
    size_t pos = 0;
    while (true) {
        size_t s = xml.find("<entry", pos);
        if (s == std::string::npos) break;
        size_t e = xml.find('>', s);
        if (e == std::string::npos) break;
        std::string tag = xml.substr(s, e - s);
        pos = e + 1;
        Station st;
        st.name = GetAttr(tag, "server_name");
        st.url = GetAttr(tag, "listen_url");
        st.genre = GetAttr(tag, "genre");
        std::wstring br = GetAttr(tag, "bitrate");
        st.bitrate = wcstod(br.c_str(), nullptr) > 0 ? (int)wcstod(br.c_str(), nullptr) : 0;
        if (!st.url.empty() && !st.name.empty())
            out.push_back(st);
        if (out.size() >= 500) break; // cap the list
    }
}

std::wstring GetCacheDir() {
    wchar_t appData[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData)))
        return L".";
    std::wstring dir = std::wstring(appData) + L"\\StarPlayer";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::string HttpGet(const std::wstring& url, int timeoutMs) {
    std::string result;
    HINTERNET hInet = InternetOpenW(L"StarPlayer/1.8", INTERNET_OPEN_TYPE_PRECONFIG,
                                    nullptr, nullptr, 0);
    if (!hInet) return result;
    DWORD timeout = (DWORD)timeoutMs;
    InternetSetOptionW(hInet, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(hInet, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));

    HINTERNET hUrl = InternetOpenUrlW(hInet, url.c_str(), nullptr, 0,
                                      INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD, 0);
    if (hUrl) {
        char buf[8192];
        DWORD read = 0;
        while (InternetReadFile(hUrl, buf, sizeof(buf), &read) && read > 0) {
            result.append(buf, read);
            if (result.size() > 8 * 1024 * 1024) break; // sanity cap
        }
        InternetCloseHandle(hUrl);
    }
    InternetCloseHandle(hInet);
    return result;
}

// ---------------- worker thread ----------------
enum { RB_FETCH_DONE = WM_APP + 320 };

struct FetchCtx { RadioCtx* ctx; };

DWORD WINAPI FetchThread(LPVOID lp) {
    FetchCtx* fc = (FetchCtx*)lp;
    RadioCtx* ctx = fc->ctx;
    delete fc;

    std::string xml = HttpGet(L"https://dir.xiph.org/yp.xml", 12000);
    bool ok = false;
    if (xml.find("<entry") != std::string::npos) {
        std::vector<Station> parsed;
        ParseYpXml(xml, parsed);
        if (!parsed.empty()) {
            // write cache
            FILE* f = _wfopen(ctx->cachePath.c_str(), L"wb");
            if (f) { fwrite(xml.data(), 1, xml.size(), f); fclose(f); }
            // hand over via heap vector
            PostMessageW(ctx->hwnd, RB_FETCH_DONE, 1,
                         (LPARAM)(new std::vector<Station>(std::move(parsed))));
            ok = true;
        }
    }
    if (!ok) PostMessageW(ctx->hwnd, RB_FETCH_DONE, 0, (LPARAM)nullptr);
    InterlockedDecrement(&ctx->workers);
    return 0;
}

void ApplyFilter(RadioCtx* ctx) {
    int gsel = (int)SendMessageW(ctx->hGenre, CB_GETCURSEL, 0, 0);
    wchar_t genre[64] = L"";
    if (gsel > 0)
        SendMessageW(ctx->hGenre, CB_GETLBTEXT, gsel, (LPARAM)genre);
    // lowercase genre for contains-match
    std::wstring gLower = genre;
    for (auto& c : gLower) c = towlower(c);

    SendMessageW(ctx->hList, LB_RESETCONTENT, 0, 0);
    ctx->viewIndices.clear();
    for (size_t i = 0; i < ctx->stations.size(); i++) {
        const Station& st = ctx->stations[i];
        if (gsel > 0) {
            std::wstring sg = st.genre;
            for (auto& c : sg) c = towlower(c);
            if (sg.find(gLower) == std::wstring::npos) continue;
        }
        std::wstring label = st.name;
        if (label.size() > 58) label = label.substr(0, 58) + L"…";
        wchar_t row[256];
        if (st.bitrate > 0)
            swprintf_s(row, L"%s  [%d kbps]", label.c_str(), st.bitrate);
        else
            swprintf_s(row, L"%s", label.c_str());
        int idx = (int)SendMessageW(ctx->hList, LB_ADDSTRING, 0, (LPARAM)row);
        SendMessageW(ctx->hList, LB_SETITEMDATA, idx, (LPARAM)i);
        ctx->viewIndices.push_back((int)i);
    }
    wchar_t status[128];
    swprintf_s(status, L"%zu stations listed", ctx->viewIndices.size());
    SetWindowTextW(ctx->hStatus, status);
}

void PlaySelection(RadioCtx* ctx) {
    int sel = (int)SendMessageW(ctx->hList, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel >= (int)ctx->viewIndices.size()) return;
    int stIdx = ctx->viewIndices[sel];
    if (stIdx < 0 || stIdx >= (int)ctx->stations.size()) return;
    if (ctx->playCb) ctx->playCb(ctx->stations[stIdx].url);
}

void RecordSelection(RadioCtx* ctx) {
    if (CVideoRecorder::IsRecording()) {
        CVideoRecorder::Stop();
        SetWindowTextW(ctx->hRecord, L"\x25CF Record");
        return;
    }
    if (!ctx->recordCb) return;
    int sel = (int)SendMessageW(ctx->hList, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel >= (int)ctx->viewIndices.size()) return;
    int stIdx = ctx->viewIndices[sel];
    if (stIdx < 0 || stIdx >= (int)ctx->stations.size()) return;
    ctx->recordCb(ctx->stations[stIdx].url);
    SetWindowTextW(ctx->hRecord, L"\x25A0 Stop Rec");
}

LRESULT CALLBACK RadioWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static RadioCtx* ctx = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (RadioCtx*)cs->lpCreateParams;
        ctx->hwnd = hwnd;
        return TRUE;
    }
    case WM_CREATE: {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        HWND hLbl = CreateWindowExW(0, L"STATIC", L"Genre:",
            WS_CHILD | WS_VISIBLE, 10, 10, 50, 20, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hLbl, WM_SETFONT, (WPARAM)hFont, TRUE);

        ctx->hGenre = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            62, 8, 180, 200, hwnd, (HMENU)(UINT_PTR)IDC_RB_GENRE, nullptr, nullptr);
        SendMessageW(ctx->hGenre, WM_SETFONT, (WPARAM)hFont, TRUE);
        const wchar_t* genres[] = { L"All Genres", L"Pop", L"Rock", L"Jazz",
            L"Electronic", L"Classical", L"Hip Hop", L"News", L"Talk", L"Oldies", L"Chill" };
        for (auto g : genres)
            SendMessageW(ctx->hGenre, CB_ADDSTRING, 0, (LPARAM)g);
        SendMessageW(ctx->hGenre, CB_SETCURSEL, 0, 0);

        HWND hRefresh = CreateWindowExW(0, L"BUTTON", L"Refresh List",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            255, 7, 90, 26, hwnd, (HMENU)(UINT_PTR)IDC_RB_REFRESH, nullptr, nullptr);
        SendMessageW(hRefresh, WM_SETFONT, (WPARAM)hFont, TRUE);

        ctx->hRecord = CreateWindowExW(0, L"BUTTON", L"\x25CF Record",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            352, 7, 90, 26, hwnd, (HMENU)(UINT_PTR)IDC_RB_RECORD, nullptr, nullptr);
        SendMessageW(ctx->hRecord, WM_SETFONT, (WPARAM)hFont, TRUE);
        if (!ctx->recordCb) EnableWindow(ctx->hRecord, FALSE);

        ctx->hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY,
            10, 42, 560, 300, hwnd, (HMENU)(UINT_PTR)IDC_RB_LIST, nullptr, nullptr);
        SendMessageW(ctx->hList, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hUrl = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            10, 350, 470, 24, hwnd, (HMENU)(UINT_PTR)IDC_RB_URL, nullptr, nullptr);
        SendMessageW(hUrl, WM_SETFONT, (WPARAM)hFont, TRUE);
        HWND hPlayUrl = CreateWindowExW(0, L"BUTTON", L"Open Stream URL",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            488, 349, 82, 26, hwnd, (HMENU)(UINT_PTR)IDC_RB_PLAYURL, nullptr, nullptr);
        SendMessageW(hPlayUrl, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hPlay = CreateWindowExW(0, L"BUTTON", L"\x25B6  Listen",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            10, 384, 100, 28, hwnd, (HMENU)(UINT_PTR)IDC_RB_PLAY, nullptr, nullptr);
        HWND hClose = CreateWindowExW(0, L"BUTTON", L"Close",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            490, 384, 80, 28, hwnd, (HMENU)(UINT_PTR)IDC_RB_CLOSE, nullptr, nullptr);
        SendMessageW(hPlay, WM_SETFONT, (WPARAM)hFont, TRUE);
        SendMessageW(hClose, WM_SETFONT, (WPARAM)hFont, TRUE);

        ctx->hStatus = CreateWindowExW(0, L"STATIC",
            L"Loading station directory from dir.xiph.org...",
            WS_CHILD | WS_VISIBLE, 120, 390, 360, 20, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(ctx->hStatus, WM_SETFONT, (WPARAM)hFont, TRUE);

        SetFocus(ctx->hList);

        // Kick off directory fetch (cache first for instant fill)
        HANDLE hCache = CreateFileW(ctx->cachePath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
        if (hCache != INVALID_HANDLE_VALUE) {
            char buf[65536];
            DWORD read = 0;
            std::string xml;
            while (ReadFile(hCache, buf, sizeof(buf), &read, nullptr) && read > 0)
                xml.append(buf, read);
            CloseHandle(hCache);
            if (xml.find("<entry") != std::string::npos) {
                ParseYpXml(xml, ctx->stations);
                ApplyFilter(ctx);
                SetWindowTextW(ctx->hStatus, L"Loaded cached list. Refresh for the latest.");
            }
        }
        if (!ctx->fetching.exchange(true)) {
            InterlockedIncrement(&ctx->workers);
            FetchCtx* fc = new FetchCtx{ ctx };
            CreateThread(nullptr, 0, FetchThread, fc, 0, nullptr);
        }
        return 0;
    }
    case RB_FETCH_DONE: {
        ctx->fetching = false;
        if (wParam) {
            auto* parsed = (std::vector<Station>*)lParam;
            ctx->stations = *parsed;
            delete parsed;
            ApplyFilter(ctx);
            SetWindowTextW(ctx->hStatus, L"Station directory updated.");
        } else if (ctx->stations.empty()) {
            SetWindowTextW(ctx->hStatus,
                L"Could not reach dir.xiph.org. Check connection or open a stream URL manually.");
        }
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int note = HIWORD(wParam);
        if (id == IDC_RB_GENRE && note == CBN_SELCHANGE) { ApplyFilter(ctx); return 0; }
        if (id == IDC_RB_LIST && note == LBN_DBLCLK) { PlaySelection(ctx); return 0; }
        if (id == IDC_RB_PLAY) { PlaySelection(ctx); return 0; }
        if (id == IDC_RB_RECORD) { RecordSelection(ctx); return 0; }
        if (id == IDC_RB_REFRESH) {
            if (!ctx->fetching.exchange(true)) {
                SetWindowTextW(ctx->hStatus, L"Refreshing...");
                InterlockedIncrement(&ctx->workers);
                FetchCtx* fc = new FetchCtx{ ctx };
                CreateThread(nullptr, 0, FetchThread, fc, 0, nullptr);
            }
            return 0;
        }
        if (id == IDC_RB_PLAYURL) {
            HWND hUrl = GetDlgItem(hwnd, IDC_RB_URL);
            int len = GetWindowTextLengthW(hUrl);
            if (len > 0) {
                std::wstring url((size_t)len + 1, L'\0');
                GetWindowTextW(hUrl, &url[0], len + 1);
                url.resize(len);
                if (ctx->playCb) ctx->playCb(url);
            }
            return 0;
        }
        if (id == IDC_RB_CLOSE || id == IDCANCEL) { DestroyWindow(hwnd); return 0; }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        // Free only when no fetch thread can still touch ctx; if one is in
        // flight the small ctx is intentionally left to leak (bounded).
        if (!ctx->fetching.load() && ctx->workers == 0) delete ctx;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

/*static*/ void CRadioBrowserDialog::Show(HWND hParent,
                                          std::function<void(const std::wstring&)> playCb,
                                          std::function<void(const std::wstring&)> recordCb)
{
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerRadioBrowser", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = RadioWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerRadioBrowser";
        RegisterClassExW(&wc);
    }

    RadioCtx* ctx = new RadioCtx();
    ctx->playCb = std::move(playCb);
    ctx->recordCb = std::move(recordCb);
    ctx->cachePath = GetCacheDir() + L"\\radio_cache.xml";

    int x = (GetSystemMetrics(SM_CXSCREEN) - 590) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 460) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerRadioBrowser",
        L"Radio Browser  –  SHOUTcast / Icecast Streams",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        x, y, 590, 460, hParent, nullptr, GetModuleHandleW(nullptr), ctx);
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
    // Note: fetch thread may still deliver RB_FETCH_DONE to a dead hwnd —
    // PostMessage to an invalid hwnd is a harmless no-op; the heap vector
    // leaks only in that rare race and is bounded to one entry.
}
