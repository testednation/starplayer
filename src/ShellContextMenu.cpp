// ShellContextMenu.cpp  –  Explorer "Play / Enqueue in StarPlayer" handler
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ShellContextMenu.h"
#include <shellapi.h>
#include <shlwapi.h>
#include <strsafe.h>

extern LONG g_cDllRef;

// Command offsets from idCmdFirst
enum { CMD_PLAY = 0, CMD_ENQUEUE = 1 };

// Enqueue payload magic for WM_COPYDATA in StarPlayerApp
#define STARPLAYER_ENQUEUE_MAGIC 0x53504A45UL  // 'SPJE'

static const wchar_t* MEDIA_EXTS[] = {
    L".mp4", L".mkv", L".webm", L".avi", L".mov", L".flv", L".wmv", L".ts",
    L".m2ts", L".mts", L".m4v", L".vob", L".ogv", L".3gp", L".3g2", L".f4v",
    L".rm", L".rmvb", L".ra", L".ram", L".rv", L".rpm",
    L".mp3", L".wav", L".flac", L".m4a", L".aac", L".ogg", L".oga", L".opus",
    L".wma", L".ape", L".wv", L".wvc", L".mpc", L".mpp", L".tta", L".ofr",
    L".shn", L".mka", L".ac3", L".dts", L".dtshd", L".eac3",
    L".m3u", L".m3u8", L".pls", L".xspf", L".cda"
};

bool CStarPlayerContextMenu::IsMediaFile(const std::wstring& path) {
    wchar_t ext[64] = {};
    _wsplitpath_s(path.c_str(), nullptr, 0, nullptr, 0, nullptr, 0, ext, 64);
    for (auto e : MEDIA_EXTS) {
        if (_wcsicmp(ext, e) == 0) return true;
    }
    return false;
}

// ---------------- IUnknown ----------------
STDMETHODIMP CStarPlayerContextMenu::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IContextMenu)) *ppv = static_cast<IContextMenu*>(this);
    else if (riid == __uuidof(IShellExtInit)) *ppv = static_cast<IShellExtInit*>(this);
    else { *ppv = nullptr; return E_NOINTERFACE; }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) CStarPlayerContextMenu::AddRef() {
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CStarPlayerContextMenu::Release() {
    ULONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

// ---------------- IShellExtInit ----------------
STDMETHODIMP CStarPlayerContextMenu::Initialize(PCIDLIST_ABSOLUTE, IDataObject* pdtobj, HKEY) {
    if (!pdtobj) return E_INVALIDARG;

    FORMATETC fe = { CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM stm = {};
    if (FAILED(pdtobj->GetData(&fe, &stm))) return E_INVALIDARG;

    HDROP hDrop = (HDROP)GlobalLock(stm.hGlobal);
    if (hDrop) {
        UINT n = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; i++) {
            wchar_t path[MAX_PATH * 2] = {};
            if (DragQueryFileW(hDrop, i, path, MAX_PATH * 2)) {
                if (IsMediaFile(path)) m_files.push_back(path);
            }
        }
        GlobalUnlock(stm.hGlobal);
    }
    ReleaseStgMedium(&stm);
    return m_files.empty() ? E_FAIL : S_OK;
}

// ---------------- IContextMenu ----------------
STDMETHODIMP CStarPlayerContextMenu::QueryContextMenu(HMENU hmenu, UINT indexMenu,
                                                      UINT idCmdFirst, UINT idCmdLast,
                                                      UINT uFlags) {
    if (uFlags & CMF_DEFAULTONLY) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);

    MENUITEMINFOW mii = {};
    wchar_t playText[64] = L"Play with StarPlayer";
    wchar_t enqText[64] = L"Enqueue in StarPlayer";

    wchar_t countBuf[96];
    swprintf_s(countBuf, L"Play with StarPlayer  (%zu file%s)",
               m_files.size(), m_files.size() == 1 ? L"" : L"s");
    wcscpy_s(playText, countBuf);

    InsertMenuW(hmenu, indexMenu++, MF_SEPARATOR | MF_BYPOSITION, 0, nullptr);

    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_ID | MIIM_STRING | MIIM_STATE;
    mii.wID = idCmdFirst + CMD_PLAY;
    mii.dwTypeData = playText;
    mii.fState = MFS_ENABLED;
    InsertMenuItemW(hmenu, indexMenu++, TRUE, &mii);

    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_ID | MIIM_STRING | MIIM_STATE;
    mii.wID = idCmdFirst + CMD_ENQUEUE;
    mii.dwTypeData = enqText;
    InsertMenuItemW(hmenu, indexMenu++, TRUE, &mii);

    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, CMD_ENQUEUE + 1);
}

bool CStarPlayerContextMenu::Launch(const std::wstring& args) {
    // Resolve StarPlayer.exe next to this DLL
    wchar_t exePath[MAX_PATH] = {};
    HMODULE hSelf = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&CStarPlayerContextMenu::IsMediaFile, &hSelf);
    if (hSelf) GetModuleFileNameW(hSelf, exePath, MAX_PATH);
    std::wstring dir(exePath);
    size_t slash = dir.find_last_of(L'\\');
    if (slash != std::wstring::npos) dir = dir.substr(0, slash + 1);
    dir += L"StarPlayer.exe";

    std::wstring cmd = L"\"" + dir + L"\" " + args;
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE,
                             0, nullptr, nullptr, &si, &pi);
    if (ok) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    return ok != FALSE;
}

STDMETHODIMP CStarPlayerContextMenu::InvokeCommand(LPCMINVOKECOMMANDINFO pici) {
    if (!pici) return E_POINTER;

    int cmd = -1;
    if (HIWORD(pici->lpVerb) == 0) cmd = LOWORD(pici->lpVerb);
    else if (_stricmp(pici->lpVerb, "StarPlayerPlay") == 0) cmd = CMD_PLAY;
    else if (_stricmp(pici->lpVerb, "StarPlayerEnqueue") == 0) cmd = CMD_ENQUEUE;
    if (cmd < CMD_PLAY || cmd > CMD_ENQUEUE) return E_FAIL;

    std::wstring args;
    if (cmd == CMD_ENQUEUE) args = L"/enqueue";
    for (const auto& f : m_files) {
        args += L" \"" + f + L"\"";
    }
    return Launch(args) ? S_OK : E_FAIL;
}

STDMETHODIMP CStarPlayerContextMenu::GetCommandString(UINT_PTR idCmd, UINT uType,
                                                      UINT*, CHAR* pszName, UINT cchMax) {
    if (idCmd > CMD_ENQUEUE) return E_INVALIDARG;
    HRESULT hr = E_FAIL;
    if (uType == GCS_HELPTEXTW || uType == GCS_VERBW) {
        wchar_t help[128];
        if (idCmd == CMD_PLAY)
            StringCchCopyW(help, 128, L"Play the selected media files in StarPlayer (replaces the playlist)");
        else
            StringCchCopyW(help, 128, L"Add the selected media files to the running StarPlayer playlist");
        wcscpy_s((wchar_t*)pszName, cchMax, help);
        hr = S_OK;
    }
    return hr;
}
