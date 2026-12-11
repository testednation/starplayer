// SmartLibraryDialog.cpp - Fast Native Smart Media Library with Search, Filters, Ratings & Favorites
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "SmartLibraryDialog.h"

#define IDC_SL_SEARCH     2701
#define IDC_SL_FILTER     2702
#define IDC_SL_LIST       2703
#define IDC_SL_ADDFOLDER  2704
#define IDC_SL_RESCAN     2705
#define IDC_SL_PLAY       2706
#define IDC_SL_ENQUEUE    2707
#define IDC_SL_FAV        2708
#define IDC_SL_RATE       2709
#define IDC_SL_STATUS     2710

namespace {

struct LibItem {
    std::wstring path;
    std::wstring title;
    std::wstring ext;
    std::wstring folder;
    bool isAudio = false;
    bool isVideo = false;
    bool isLossless = false;
    int rating = 0;
    bool favorite = false;
};

struct SmartLibCtx {
    std::vector<LibItem> allItems;
    std::vector<int> filteredIdx;
    std::vector<std::wstring> folders;
    SmartLibraryAction result;
    HFONT hFont = nullptr;
    HFONT hBold = nullptr;
};

std::wstring ToLowerW(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

std::wstring GetCacheFilePath() {
    wchar_t appData[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        std::wstring dir = std::wstring(appData) + L"\\StarPlayer";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\library_index.tsv";
    }
    return L"library_index.tsv";
}

bool ClassifyExt(const std::wstring& extLower, bool& isAudio, bool& isVideo, bool& isLossless) {
    isAudio = isVideo = isLossless = false;
    static const wchar_t* kLossless[] = {
        L".flac", L".wav", L".aif", L".aiff", L".ape", L".wv", L".tta", L".alac", L".dsf", L".dff", L".caf", L".bwf", L".shn", L".ofr"
    };
    static const wchar_t* kAudio[] = {
        L".mp3", L".m4a", L".aac", L".ogg", L".oga", L".opus", L".wma", L".mpc", L".mpp", L".mka", L".ac3", L".dts", L".eac3", L".ra"
    };
    static const wchar_t* kVideo[] = {
        L".mp4", L".mkv", L".webm", L".avi", L".mov", L".qt", L".mxf", L".m4v", L".wmv", L".flv", L".ts", L".m2ts", L".mts", L".mpg", L".mpeg", L".rmvb", L".rm"
    };
    for (auto e : kLossless) { if (extLower == e) { isAudio = true; isLossless = true; return true; } }
    for (auto e : kAudio)    { if (extLower == e) { isAudio = true; return true; } }
    for (auto e : kVideo)    { if (extLower == e) { isVideo = true; return true; } }
    return false;
}

std::vector<std::wstring> LoadLibraryFolders() {
    std::vector<std::wstring> out;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Library", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t buf[4096] = {};
        DWORD cb = sizeof(buf);
        if (RegQueryValueExW(hKey, L"Folders", nullptr, nullptr, (LPBYTE)buf, &cb) == ERROR_SUCCESS) {
            std::wstringstream ss(buf);
            std::wstring seg;
            while (std::getline(ss, seg, L'|')) {
                if (!seg.empty()) out.push_back(seg);
            }
        }
        RegCloseKey(hKey);
    }
    if (out.empty()) {
        wchar_t p[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYMUSIC, nullptr, 0, p)) && p[0]) out.push_back(p);
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYVIDEO, nullptr, 0, p)) && p[0]) out.push_back(p);
    }
    return out;
}

void SaveLibraryFolders(const std::vector<std::wstring>& folders) {
    std::wstring joined;
    for (size_t i = 0; i < folders.size(); ++i) {
        if (i > 0) joined += L"|";
        joined += folders[i];
    }
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Library", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(hKey, L"Folders", 0, REG_SZ, (const BYTE*)joined.c_str(), (DWORD)(joined.size() + 1) * sizeof(wchar_t));
        RegCloseKey(hKey);
    }
}

void ScanFoldersToCache(const std::vector<std::wstring>& folders, std::vector<LibItem>& outItems) {
    outItems.clear();
    const size_t kMaxItems = 8000;
    for (const auto& root : folders) {
        std::error_code ec;
        if (!std::filesystem::exists(root, ec)) continue;
        std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec);
        std::filesystem::recursive_directory_iterator end;
        for (; it != end && outItems.size() < kMaxItems; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (!it->is_regular_file(ec)) continue;
            auto p = it->path();
            std::wstring ext = ToLowerW(p.extension().wstring());
            bool isA = false, isV = false, isL = false;
            if (!ClassifyExt(ext, isA, isV, isL)) continue;
            LibItem item;
            item.path = p.wstring();
            item.title = p.filename().wstring();
            item.ext = ext.empty() ? L"" : ext.substr(1);
            std::transform(item.ext.begin(), item.ext.end(), item.ext.begin(), ::towupper);
            item.folder = p.parent_path().filename().wstring();
            item.isAudio = isA;
            item.isVideo = isV;
            item.isLossless = isL;
            item.rating = CSmartLibraryDialog::GetFileRating(item.path);
            item.favorite = CSmartLibraryDialog::IsFileFavorite(item.path);
            outItems.push_back(std::move(item));
        }
    }

    // Save UTF-8 TSV cache
    std::ofstream f(std::filesystem::path(GetCacheFilePath()), std::ios::binary);
    if (f.is_open()) {
        for (const auto& it : outItems) {
            int n = WideCharToMultiByte(CP_UTF8, 0, it.path.c_str(), -1, nullptr, 0, nullptr, nullptr);
            if (n > 1) {
                std::string u8(n - 1, 0);
                WideCharToMultiByte(CP_UTF8, 0, it.path.c_str(), -1, &u8[0], n, nullptr, nullptr);
                f << u8 << "\n";
            }
        }
    }
}

void LoadFromCacheOrScan(SmartLibCtx* ctx, bool forceRescan) {
    ctx->allItems.clear();
    if (!forceRescan) {
        std::ifstream f{ std::filesystem::path(GetCacheFilePath()) };
        if (f.is_open()) {
            std::string line;
            while (std::getline(f, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) continue;
                int wn = MultiByteToWideChar(CP_UTF8, 0, line.c_str(), -1, nullptr, 0);
                if (wn <= 1) continue;
                std::wstring wp(wn - 1, 0);
                MultiByteToWideChar(CP_UTF8, 0, line.c_str(), -1, &wp[0], wn);
                std::filesystem::path p(wp);
                std::wstring ext = ToLowerW(p.extension().wstring());
                bool isA = false, isV = false, isL = false;
                if (!ClassifyExt(ext, isA, isV, isL)) continue;
                LibItem item;
                item.path = wp;
                item.title = p.filename().wstring();
                item.ext = ext.empty() ? L"" : ext.substr(1);
                std::transform(item.ext.begin(), item.ext.end(), item.ext.begin(), ::towupper);
                item.folder = p.parent_path().filename().wstring();
                item.isAudio = isA;
                item.isVideo = isV;
                item.isLossless = isL;
                item.rating = CSmartLibraryDialog::GetFileRating(item.path);
                item.favorite = CSmartLibraryDialog::IsFileFavorite(item.path);
                ctx->allItems.push_back(std::move(item));
            }
        }
    }
    if (ctx->allItems.empty() || forceRescan) {
        ScanFoldersToCache(ctx->folders, ctx->allItems);
    }
}

void RefreshListView(HWND hwnd, SmartLibCtx* ctx) {
    HWND hList = GetDlgItem(hwnd, IDC_SL_LIST);
    HWND hEdit = GetDlgItem(hwnd, IDC_SL_SEARCH);
    HWND hFilt = GetDlgItem(hwnd, IDC_SL_FILTER);
    if (!hList) return;

    wchar_t qBuf[256] = {};
    if (hEdit) GetWindowTextW(hEdit, qBuf, 255);
    std::wstring q = ToLowerW(qBuf);
    int filt = hFilt ? (int)SendMessageW(hFilt, CB_GETCURSEL, 0, 0) : 0;

    ctx->filteredIdx.clear();
    SendMessageW(hList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(hList);

    for (size_t i = 0; i < ctx->allItems.size(); ++i) {
        const auto& it = ctx->allItems[i];
        if (filt == 1 && !it.isAudio) continue;
        if (filt == 2 && !it.isVideo) continue;
        if (filt == 3 && !it.isLossless) continue;
        if (filt == 4 && !it.favorite) continue;
        if (filt == 5 && it.rating < 4) continue;

        if (!q.empty()) {
            std::wstring hay = ToLowerW(it.title + L" " + it.folder + L" " + it.ext);
            if (hay.find(q) == std::wstring::npos) continue;
        }

        int row = (int)ctx->filteredIdx.size();
        ctx->filteredIdx.push_back((int)i);

        LVITEMW lvi = {};
        lvi.mask = LVIF_TEXT;
        lvi.iItem = row;
        lvi.pszText = const_cast<LPWSTR>(it.title.c_str());
        SendMessageW(hList, LVM_INSERTITEMW, 0, (LPARAM)&lvi);

        auto setCol = [&](int sub, const std::wstring& txt) {
            LVITEMW subItem = {};
            subItem.iSubItem = sub;
            subItem.pszText = const_cast<LPWSTR>(txt.c_str());
            SendMessageW(hList, LVM_SETITEMTEXTW, (WPARAM)row, (LPARAM)&subItem);
        };

        setCol(1, it.ext);

        std::wstring stars;
        for (int s = 0; s < 5; ++s) stars += (s < it.rating) ? L"\x2605" : L"\x2606";
        setCol(2, stars);
        setCol(3, it.favorite ? L"\x2665" : L"");
        setCol(4, it.folder);
    }

    SendMessageW(hList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hList, nullptr, TRUE);

    wchar_t st[128];
    swprintf_s(st, L"Showing %zu of %zu indexed media items across %zu folder(s)",
        ctx->filteredIdx.size(), ctx->allItems.size(), ctx->folders.size());
    SetWindowTextW(GetDlgItem(hwnd, IDC_SL_STATUS), st);
}

std::vector<int> GetSelectedItemIndices(HWND hwnd, SmartLibCtx* ctx) {
    std::vector<int> out;
    HWND hList = GetDlgItem(hwnd, IDC_SL_LIST);
    if (!hList) return out;
    int idx = -1;
    while ((idx = ListView_GetNextItem(hList, idx, LVNI_SELECTED)) != -1) {
        if (idx >= 0 && idx < (int)ctx->filteredIdx.size()) {
            out.push_back(ctx->filteredIdx[idx]);
        }
    }
    return out;
}

LRESULT CALLBACK SmartLibWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SmartLibCtx* ctx = reinterpret_cast<SmartLibCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    case WM_CREATE: {
        if (!ctx) return -1;
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
        InitCommonControlsEx(&icc);

        ctx->hFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hBold = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        auto setF = [&](HWND h, HFONT f) { if (h) SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE); };

        HWND hL = CreateWindowExW(0, L"STATIC", L"Search:", WS_CHILD | WS_VISIBLE, 12, 14, 52, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hSearch = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 66, 11, 290, 24, hwnd, (HMENU)(UINT_PTR)IDC_SL_SEARCH, nullptr, nullptr);
        HWND hFilter = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, 366, 11, 185, 200, hwnd, (HMENU)(UINT_PTR)IDC_SL_FILTER, nullptr, nullptr);
        const wchar_t* filters[] = {
            L"All Media", L"Audio Only", L"Video Only", L"Lossless / Hi-Res / DSD", L"Favorites (\x2665)", L"Top Rated (\x2605 4+)"
        };
        for (auto f : filters) SendMessageW(hFilter, CB_ADDSTRING, 0, (LPARAM)f);
        SendMessageW(hFilter, CB_SETCURSEL, 0, 0);

        HWND hAddF = CreateWindowExW(0, L"BUTTON", L"+ Add Folder...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            560, 10, 108, 26, hwnd, (HMENU)(UINT_PTR)IDC_SL_ADDFOLDER, nullptr, nullptr);
        HWND hRescan = CreateWindowExW(0, L"BUTTON", L"Rescan", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            674, 10, 74, 26, hwnd, (HMENU)(UINT_PTR)IDC_SL_RESCAN, nullptr, nullptr);

        HWND hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS,
            12, 44, 736, 368, hwnd, (HMENU)(UINT_PTR)IDC_SL_LIST, nullptr, nullptr);
        ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

        LVCOLUMNW col = {};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        const wchar_t* headers[] = { L"Title / Filename", L"Format", L"Rating", L"Fav", L"Folder" };
        const int widths[] = { 340, 72, 92, 46, 164 };
        for (int c = 0; c < 5; ++c) {
            col.pszText = const_cast<LPWSTR>(headers[c]);
            col.cx = widths[c];
            SendMessageW(hList, LVM_INSERTCOLUMNW, (WPARAM)c, (LPARAM)&col);
        }

        HWND hStatus = CreateWindowExW(0, L"STATIC", L"Indexing...", WS_CHILD | WS_VISIBLE,
            12, 420, 360, 20, hwnd, (HMENU)(UINT_PTR)IDC_SL_STATUS, nullptr, nullptr);

        HWND hFav = CreateWindowExW(0, L"BUTTON", L"\x2665 Favorite", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            382, 417, 84, 28, hwnd, (HMENU)(UINT_PTR)IDC_SL_FAV, nullptr, nullptr);
        HWND hRate = CreateWindowExW(0, L"BUTTON", L"\x2605 Rate +1", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            472, 417, 84, 28, hwnd, (HMENU)(UINT_PTR)IDC_SL_RATE, nullptr, nullptr);
        HWND hEnq = CreateWindowExW(0, L"BUTTON", L"Enqueue", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            562, 417, 86, 28, hwnd, (HMENU)(UINT_PTR)IDC_SL_ENQUEUE, nullptr, nullptr);
        HWND hPlay = CreateWindowExW(0, L"BUTTON", L"Play Now", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            654, 417, 94, 28, hwnd, (HMENU)(UINT_PTR)IDC_SL_PLAY, nullptr, nullptr);

        HWND ctrls[] = { hL, hSearch, hFilter, hAddF, hRescan, hList, hStatus, hFav, hRate, hEnq };
        for (HWND h : ctrls) setF(h, ctx->hFont);
        setF(hPlay, ctx->hBold);

        ctx->folders = LoadLibraryFolders();
        LoadFromCacheOrScan(ctx, false);
        RefreshListView(hwnd, ctx);
        SetFocus(hSearch);
        return 0;
    }
    case WM_NOTIFY: {
        NMHDR* nm = reinterpret_cast<NMHDR*>(lParam);
        if (nm && nm->idFrom == IDC_SL_LIST && nm->code == NM_DBLCLK && ctx) {
            SendMessageW(hwnd, WM_COMMAND, IDC_SL_PLAY, 0);
            return 0;
        }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (!ctx) break;
        if ((id == IDC_SL_SEARCH && code == EN_CHANGE) || (id == IDC_SL_FILTER && code == CBN_SELCHANGE)) {
            RefreshListView(hwnd, ctx);
            return 0;
        }
        if (id == IDC_SL_ADDFOLDER) {
            BROWSEINFOW bi = {};
            bi.hwndOwner = hwnd;
            bi.lpszTitle = L"Select Music or Video Folder to Index in StarPlayer Library";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
            if (pidl) {
                wchar_t path[MAX_PATH] = {};
                if (SHGetPathFromIDListW(pidl, path) && path[0]) {
                    if (std::find(ctx->folders.begin(), ctx->folders.end(), std::wstring(path)) == ctx->folders.end()) {
                        ctx->folders.push_back(path);
                        SaveLibraryFolders(ctx->folders);
                    }
                    LoadFromCacheOrScan(ctx, true);
                    RefreshListView(hwnd, ctx);
                }
                CoTaskMemFree(pidl);
            }
            return 0;
        }
        if (id == IDC_SL_RESCAN) {
            LoadFromCacheOrScan(ctx, true);
            RefreshListView(hwnd, ctx);
            return 0;
        }
        if (id == IDC_SL_FAV) {
            auto sel = GetSelectedItemIndices(hwnd, ctx);
            for (int idx : sel) {
                ctx->allItems[idx].favorite = !ctx->allItems[idx].favorite;
                CSmartLibraryDialog::SetFileFavorite(ctx->allItems[idx].path, ctx->allItems[idx].favorite);
            }
            if (!sel.empty()) RefreshListView(hwnd, ctx);
            return 0;
        }
        if (id == IDC_SL_RATE) {
            auto sel = GetSelectedItemIndices(hwnd, ctx);
            for (int idx : sel) {
                ctx->allItems[idx].rating = (ctx->allItems[idx].rating + 1) % 6;
                CSmartLibraryDialog::SetFileRating(ctx->allItems[idx].path, ctx->allItems[idx].rating);
            }
            if (!sel.empty()) RefreshListView(hwnd, ctx);
            return 0;
        }
        if (id == IDC_SL_PLAY || id == IDC_SL_ENQUEUE) {
            auto sel = GetSelectedItemIndices(hwnd, ctx);
            if (!sel.empty()) {
                for (int idx : sel) ctx->result.selectedPaths.push_back(ctx->allItems[idx].path);
                ctx->result.playSelected = (id == IDC_SL_PLAY);
                ctx->result.enqueueSelected = (id == IDC_SL_ENQUEUE);
                DestroyWindow(hwnd);
            }
            return 0;
        }
        if (id == IDCANCEL) { DestroyWindow(hwnd); return 0; }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (ctx) {
            if (ctx->hFont) DeleteObject(ctx->hFont);
            if (ctx->hBold) DeleteObject(ctx->hBold);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

/*static*/ int CSmartLibraryDialog::GetFileRating(const std::wstring& path) {
    if (path.empty()) return 0;
    HKEY hKey = nullptr;
    DWORD val = 0, cb = sizeof(DWORD);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Ratings", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegQueryValueExW(hKey, path.c_str(), nullptr, nullptr, (LPBYTE)&val, &cb);
        RegCloseKey(hKey);
    }
    return (int)(std::min)((DWORD)5, val);
}

/*static*/ void CSmartLibraryDialog::SetFileRating(const std::wstring& path, int stars) {
    if (path.empty()) return;
    DWORD val = (DWORD)(std::max)(0, (std::min)(5, stars));
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Ratings", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        if (val == 0) RegDeleteValueW(hKey, path.c_str());
        else RegSetValueExW(hKey, path.c_str(), 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

/*static*/ bool CSmartLibraryDialog::IsFileFavorite(const std::wstring& path) {
    if (path.empty()) return false;
    HKEY hKey = nullptr;
    DWORD val = 0, cb = sizeof(DWORD);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Favorites", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegQueryValueExW(hKey, path.c_str(), nullptr, nullptr, (LPBYTE)&val, &cb);
        RegCloseKey(hKey);
    }
    return (val != 0);
}

/*static*/ void CSmartLibraryDialog::SetFileFavorite(const std::wstring& path, bool fav) {
    if (path.empty()) return;
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Favorites", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        if (fav) {
            DWORD v = 1;
            RegSetValueExW(hKey, path.c_str(), 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
        } else {
            RegDeleteValueW(hKey, path.c_str());
        }
        RegCloseKey(hKey);
    }
}

/*static*/ SmartLibraryAction CSmartLibraryDialog::Show(HWND hParent) {
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerSmartLibrary", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SmartLibWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"StarPlayerSmartLibrary";
        RegisterClassExW(&wc);
    }

    SmartLibCtx ctx;
    const int W = 776, H = 492;
    int x = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerSmartLibrary",
        L"Smart Media Library  \x2014  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, W, H, hParent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!hwnd) return ctx.result;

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
    return ctx.result;
}
