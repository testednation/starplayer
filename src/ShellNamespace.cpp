#include "ShellNamespace.h"
#ifdef __MINGW32__
#include <propkey.h>
#ifndef PKEY_ItemNameDisplay
DEFINE_PROPERTYKEY(PKEY_ItemNameDisplay, 0xB725F130, 0x47EF, 0x101A, 0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC, 10);
#endif
#ifndef PKEY_ItemTypeText
DEFINE_PROPERTYKEY(PKEY_ItemTypeText, 0xB725F130, 0x47EF, 0x101A, 0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC, 4);
#endif
#ifndef PKEY_ItemPathDisplay
DEFINE_PROPERTYKEY(PKEY_ItemPathDisplay, 0xB725F130, 0x47EF, 0x101A, 0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC, 7);
#endif
#endif
#include <filesystem>
#include <cstring>

static const DWORD STAR_PIDL_MAGIC = 0x4C505453; // 'STPL'

enum StarNsKind : BYTE {
    NS_KIND_ACTION = 0,
    NS_KIND_RECENT = 1,
    NS_KIND_FOLDER = 2
};

enum StarNsFolderId : BYTE {
    NS_FOLDER_ROOT     = 0,
    NS_FOLDER_CONTINUE = 1,
    NS_FOLDER_FAVS     = 2,
    NS_FOLDER_RECENT   = 3,
    NS_FOLDER_ACTIONS  = 4
};

#pragma pack(push, 1)
struct StarNsPidlData {
    USHORT cb;
    DWORD magic;
    BYTE kind;
    BYTE actionId;
    WCHAR displayName[128];
    WCHAR targetPath[MAX_PATH];
};
#pragma pack(pop)

static const StarNsPidlData* ValidateStarPidl(PCUIDLIST_RELATIVE pidl) {
    if (!pidl) return nullptr;
    if (pidl->mkid.cb < sizeof(StarNsPidlData)) return nullptr;
    const StarNsPidlData* d = reinterpret_cast<const StarNsPidlData*>(&pidl->mkid);
    if (d->magic != STAR_PIDL_MAGIC) return nullptr;
    return d;
}

static PITEMID_CHILD CreateStarPidl(BYTE kind, BYTE actionId, const std::wstring& name, const std::wstring& target) {
    size_t totalBytes = sizeof(StarNsPidlData) + sizeof(USHORT);
    PITEMID_CHILD pidl = (PITEMID_CHILD)CoTaskMemAlloc(totalBytes);
    if (!pidl) return nullptr;
    ZeroMemory(pidl, totalBytes);
    StarNsPidlData* d = reinterpret_cast<StarNsPidlData*>(pidl);
    d->cb = (USHORT)sizeof(StarNsPidlData);
    d->magic = STAR_PIDL_MAGIC;
    d->kind = kind;
    d->actionId = actionId;
    wcsncpy_s(d->displayName, name.c_str(), _TRUNCATE);
    wcsncpy_s(d->targetPath, target.c_str(), _TRUNCATE);
    return pidl;
}

static std::wstring GetStarPlayerExePathFromDll() {
    wchar_t path[MAX_PATH] = {};
    HMODULE hMod = g_hModule ? g_hModule : GetModuleHandleW(nullptr);
    GetModuleFileNameW(hMod, path, MAX_PATH);
    PathRemoveFileSpecW(path);
    std::wstring exe = std::wstring(path) + L"\\StarPlayer.exe";
    return exe;
}

static HRESULT SetStrRetW(STRRET* pStr, const std::wstring& text) {
    if (!pStr) return E_INVALIDARG;
    pStr->uType = STRRET_WSTR;
    return SHStrDupW(text.c_str(), &pStr->pOleStr);
}

// ============================================================================
// IEnumIDList implementation for StarPlayer Shell Namespace
// ============================================================================
class CStarEnumIDList : public IEnumIDList {
private:
    LONG m_cRef;
    std::vector<PITEMID_CHILD> m_items;
    size_t m_idx;

public:
    CStarEnumIDList(BYTE folderId, bool wantFolders, bool wantItems) : m_cRef(1), m_idx(0) {
        DllAddRef();

        if (folderId == NS_FOLDER_ROOT) {
            if (wantFolders) {
                m_items.push_back(CreateStarPidl(NS_KIND_FOLDER, NS_FOLDER_CONTINUE, L"Continue Watching", L""));
                m_items.push_back(CreateStarPidl(NS_KIND_FOLDER, NS_FOLDER_FAVS,     L"Favorites",         L""));
                m_items.push_back(CreateStarPidl(NS_KIND_FOLDER, NS_FOLDER_RECENT,   L"Recently Played",   L""));
                m_items.push_back(CreateStarPidl(NS_KIND_FOLDER, NS_FOLDER_ACTIONS,  L"Quick Actions",     L""));
            }
            if (wantItems) {
                m_items.push_back(CreateStarPidl(NS_KIND_ACTION, 0, L"Launch StarPlayer", L""));
            }
            return;
        }

        if (!wantItems) return;

        if (folderId == NS_FOLDER_ACTIONS) {
            m_items.push_back(CreateStarPidl(NS_KIND_ACTION, 0, L"Launch StarPlayer", L""));
            m_items.push_back(CreateStarPidl(NS_KIND_ACTION, 1, L"Open URL or Live Stream...", L"--open-url"));
            m_items.push_back(CreateStarPidl(NS_KIND_ACTION, 2, L"Internet Radio Browser", L"--radio"));
            m_items.push_back(CreateStarPidl(NS_KIND_ACTION, 3, L"Batch Transcoder, Remuxer & Joiner...", L"--batch"));
            m_items.push_back(CreateStarPidl(NS_KIND_ACTION, 4, L"System Codecs & Shell Manager...", L"--codecs-ui"));
            return;
        }

        if (folderId == NS_FOLDER_FAVS) {
            HKEY hKey = NULL;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Favorites", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
                for (int i = 0; i < 40; i++) {
                    wchar_t valName[20];
                    swprintf_s(valName, L"Fav%d", i);
                    wchar_t val[MAX_PATH] = {};
                    DWORD cb = sizeof(val);
                    if (RegQueryValueExW(hKey, valName, nullptr, nullptr, (LPBYTE)val, &cb) == ERROR_SUCCESS && wcslen(val) > 0) {
                        std::wstring fullPath(val);
                        if (std::filesystem::exists(fullPath)) {
                            std::wstring fname = std::filesystem::path(fullPath).filename().wstring();
                            m_items.push_back(CreateStarPidl(NS_KIND_RECENT, 0, fname, fullPath));
                        }
                    }
                }
                RegCloseKey(hKey);
            }
            return;
        }

        // Recently Played OR Continue Watching (matched against saved Resume timestamps)
        HKEY hKey = NULL;
        HKEY hResume = NULL;
        if (folderId == NS_FOLDER_CONTINUE) {
            RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Resume", 0, KEY_READ, &hResume);
        }
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\RecentFiles", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            for (int i = 0; i < 20; i++) {
                wchar_t valName[16];
                swprintf_s(valName, L"File%d", i);
                wchar_t val[MAX_PATH] = {};
                DWORD cb = sizeof(val);
                if (RegQueryValueExW(hKey, valName, nullptr, nullptr, (LPBYTE)val, &cb) == ERROR_SUCCESS && wcslen(val) > 0) {
                    std::wstring fullPath(val);
                    if (!std::filesystem::exists(fullPath)) continue;
                    std::wstring fname = std::filesystem::path(fullPath).filename().wstring();
                    if (folderId == NS_FOLDER_CONTINUE) {
                        std::wstring sanitized = fullPath;
                        for (auto& ch : sanitized) {
                            if (ch == L'\\' || ch == L'/' || ch == L':') ch = L'_';
                        }
                        DWORD posSec = 0, rcb = sizeof(DWORD);
                        if (hResume && RegQueryValueExW(hResume, sanitized.c_str(), nullptr, nullptr, (LPBYTE)&posSec, &rcb) == ERROR_SUCCESS && posSec > 5) {
                            wchar_t lbl[128];
                            swprintf_s(lbl, L"[%02u:%02u] %s", posSec / 60, posSec % 60, fname.c_str());
                            m_items.push_back(CreateStarPidl(NS_KIND_RECENT, 0, lbl, fullPath));
                        }
                    } else {
                        m_items.push_back(CreateStarPidl(NS_KIND_RECENT, 0, fname, fullPath));
                    }
                }
            }
            RegCloseKey(hKey);
        }
        if (hResume) RegCloseKey(hResume);
    }

    ~CStarEnumIDList() {
        for (PITEMID_CHILD p : m_items) {
            if (p) CoTaskMemFree(p);
        }
        DllRelease();
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IEnumIDList)) {
            *ppv = static_cast<IEnumIDList*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
    IFACEMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_cRef);
        if (c == 0) delete this;
        return c;
    }

    IFACEMETHODIMP Next(ULONG celt, PITEMID_CHILD* rgelt, ULONG* pceltFetched) override {
        if (!rgelt) return E_POINTER;
        ULONG fetched = 0;
        while (fetched < celt && m_idx < m_items.size()) {
            rgelt[fetched] = ILCloneFirst(m_items[m_idx]);
            fetched++;
            m_idx++;
        }
        if (pceltFetched) *pceltFetched = fetched;
        return (fetched == celt) ? S_OK : S_FALSE;
    }

    IFACEMETHODIMP Skip(ULONG celt) override {
        m_idx = (std::min)(m_items.size(), m_idx + static_cast<size_t>(celt));
        return (m_idx < m_items.size()) ? S_OK : S_FALSE;
    }

    IFACEMETHODIMP Reset() override {
        m_idx = 0;
        return S_OK;
    }

    IFACEMETHODIMP Clone(IEnumIDList** ppenum) override {
        if (!ppenum) return E_POINTER;
        *ppenum = nullptr;
        return E_NOTIMPL;
    }
};

// ============================================================================
// IExtractIconW implementation for Namespace items
// ============================================================================
class CStarNamespaceIcon : public IExtractIconW {
private:
    LONG m_cRef;
    std::wstring m_exePath;
    int m_iconIndex;

public:
    CStarNamespaceIcon(const std::wstring& exePath, int idx)
        : m_cRef(1), m_exePath(exePath), m_iconIndex(idx) {
        DllAddRef();
    }
    ~CStarNamespaceIcon() { DllRelease(); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IExtractIconW)) {
            *ppv = static_cast<IExtractIconW*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
    IFACEMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_cRef);
        if (c == 0) delete this;
        return c;
    }

    IFACEMETHODIMP GetIconLocation(UINT, PWSTR pszIconFile, UINT cchMax, int* piIndex, UINT* pwFlags) override {
        if (!pszIconFile || !piIndex || !pwFlags) return E_INVALIDARG;
        wcsncpy_s(pszIconFile, cchMax, m_exePath.c_str(), _TRUNCATE);
        *piIndex = m_iconIndex;
        *pwFlags = GIL_PERINSTANCE;
        return S_OK;
    }

    IFACEMETHODIMP Extract(PCWSTR, UINT, HICON*, HICON*, UINT) override {
        // S_FALSE tells Explorer to extract directly from pszIconFile using its native high-DPI loader
        return S_FALSE;
    }
};

// ============================================================================
// IContextMenu implementation for double-click & right-click inside Namespace
// ============================================================================
class CStarNamespaceMenu : public IContextMenu {
private:
    LONG m_cRef;
    BYTE m_kind;
    std::wstring m_targetPath;

public:
    CStarNamespaceMenu(BYTE kind, const std::wstring& target)
        : m_cRef(1), m_kind(kind), m_targetPath(target) {
        DllAddRef();
    }
    ~CStarNamespaceMenu() { DllRelease(); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IContextMenu)) {
            *ppv = static_cast<IContextMenu*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
    IFACEMETHODIMP_(ULONG) Release() override {
        LONG c = InterlockedDecrement(&m_cRef);
        if (c == 0) delete this;
        return c;
    }

    IFACEMETHODIMP QueryContextMenu(HMENU hmenu, UINT indexMenu, UINT idCmdFirst, UINT, UINT uFlags) override {
        if (uFlags & CMF_DEFAULTONLY) {
            InsertMenuW(hmenu, indexMenu, MF_BYPOSITION | MF_STRING, idCmdFirst,
                        (m_kind == NS_KIND_RECENT) ? L"Play in StarPlayer" : L"Open");
            SetMenuDefaultItem(hmenu, idCmdFirst, FALSE);
            return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 1);
        }
        UINT count = 0;
        InsertMenuW(hmenu, indexMenu + count, MF_BYPOSITION | MF_STRING, idCmdFirst + count,
                    (m_kind == NS_KIND_RECENT) ? L"Play in StarPlayer" : L"Open in StarPlayer");
        SetMenuDefaultItem(hmenu, idCmdFirst, FALSE);
        count++;
        if (m_kind == NS_KIND_RECENT && !m_targetPath.empty()) {
            InsertMenuW(hmenu, indexMenu + count, MF_BYPOSITION | MF_STRING, idCmdFirst + count, L"Open File Location");
            count++;
        }
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, count);
    }

    IFACEMETHODIMP InvokeCommand(CMINVOKECOMMANDINFO* pici) override {
        if (!pici) return E_INVALIDARG;
        UINT cmd = 0;
        if (HIWORD(pici->lpVerb) == 0) {
            cmd = LOWORD(pici->lpVerb);
        } else {
            if (_stricmp(pici->lpVerb, "open") == 0) cmd = 0;
            else return E_INVALIDARG;
        }

        if (cmd == 0) {
            std::wstring exe = GetStarPlayerExePathFromDll();
            std::wstring params;
            if (m_kind == NS_KIND_RECENT && !m_targetPath.empty()) {
                params = L"\"" + m_targetPath + L"\"";
            } else {
                params = m_targetPath; // CLI flag like --open-url / --radio / --codecs-ui or empty
            }
            ShellExecuteW(pici->hwnd, L"open", exe.c_str(), params.empty() ? nullptr : params.c_str(), nullptr, SW_SHOWNORMAL);
            return S_OK;
        }
        if (cmd == 1 && m_kind == NS_KIND_RECENT && !m_targetPath.empty()) {
            std::wstring arg = L"/select,\"" + m_targetPath + L"\"";
            ShellExecuteW(pici->hwnd, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
            return S_OK;
        }
        return E_INVALIDARG;
    }

    IFACEMETHODIMP GetCommandString(UINT_PTR idCmd, UINT uType, UINT*, CHAR* pszName, UINT cchMax) override {
        if (idCmd == 0 && (uType == GCS_VERBA || uType == GCS_VERBW)) {
            if (uType == GCS_VERBA) strcpy_s(pszName, cchMax, "open");
            else wcscpy_s((LPWSTR)pszName, cchMax, L"open");
            return S_OK;
        }
        return E_NOTIMPL;
    }
};

// ============================================================================
// CStarShellNamespace
// ============================================================================
CStarShellNamespace::CStarShellNamespace(BYTE folderId) : m_cRef(1), m_pidlRoot(nullptr), m_folderId(folderId) {
    DllAddRef();
}

CStarShellNamespace::~CStarShellNamespace() {
    if (m_pidlRoot) {
        CoTaskMemFree(m_pidlRoot);
        m_pidlRoot = nullptr;
    }
    DllRelease();
}

IFACEMETHODIMP CStarShellNamespace::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IShellFolder) || riid == __uuidof(IShellFolder2)) {
        *ppv = static_cast<IShellFolder2*>(this);
        AddRef();
        return S_OK;
    }
    if (riid == __uuidof(IPersist) || riid == __uuidof(IPersistFolder) || riid == __uuidof(IPersistFolder2)) {
        *ppv = static_cast<IPersistFolder2*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) CStarShellNamespace::AddRef() { return InterlockedIncrement(&m_cRef); }
IFACEMETHODIMP_(ULONG) CStarShellNamespace::Release() {
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

IFACEMETHODIMP CStarShellNamespace::GetClassID(CLSID* pClassID) {
    if (!pClassID) return E_POINTER;
    *pClassID = CLSID_StarPlayerNamespace;
    return S_OK;
}

IFACEMETHODIMP CStarShellNamespace::Initialize(PCIDLIST_ABSOLUTE pidl) {
    if (m_pidlRoot) {
        CoTaskMemFree(m_pidlRoot);
        m_pidlRoot = nullptr;
    }
    if (pidl) {
        m_pidlRoot = ILCloneFull(pidl);
        if (!m_pidlRoot) return E_OUTOFMEMORY;
    }
    return S_OK;
}

IFACEMETHODIMP CStarShellNamespace::GetCurFolder(PIDLIST_ABSOLUTE* ppidl) {
    if (!ppidl) return E_POINTER;
    *ppidl = m_pidlRoot ? ILCloneFull(m_pidlRoot) : nullptr;
    return m_pidlRoot ? S_OK : S_FALSE;
}

IFACEMETHODIMP CStarShellNamespace::ParseDisplayName(HWND, IBindCtx*, LPWSTR, ULONG*, PIDLIST_RELATIVE*, ULONG*) {
    return E_NOTIMPL;
}

IFACEMETHODIMP CStarShellNamespace::EnumObjects(HWND, SHCONTF grfFlags, IEnumIDList** ppenumIDList) {
    if (!ppenumIDList) return E_POINTER;
    bool wantFolders = (grfFlags & SHCONTF_FOLDERS) != 0;
    bool wantNonFolders = (grfFlags & SHCONTF_NONFOLDERS) != 0;
    CStarEnumIDList* pEnum = new (std::nothrow) CStarEnumIDList(m_folderId, wantFolders, wantNonFolders);
    if (!pEnum) return E_OUTOFMEMORY;
    HRESULT hr = pEnum->QueryInterface(IID_PPV_ARGS(ppenumIDList));
    pEnum->Release();
    return hr;
}

IFACEMETHODIMP CStarShellNamespace::BindToObject(PCUIDLIST_RELATIVE pidl, IBindCtx*, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    const StarNsPidlData* d = ValidateStarPidl(pidl);
    if (!d || d->kind != NS_KIND_FOLDER) return E_INVALIDARG;

    CStarShellNamespace* sub = new (std::nothrow) CStarShellNamespace(d->actionId);
    if (!sub) return E_OUTOFMEMORY;
    if (m_pidlRoot) {
        PITEMID_CHILD first = ILCloneFirst(pidl);
        if (first) {
            PIDLIST_ABSOLUTE combined = ILCombine(m_pidlRoot, first);
            if (combined) {
                sub->Initialize(combined);
                CoTaskMemFree(combined);
            }
            CoTaskMemFree(first);
        }
    }
    HRESULT hr = sub->QueryInterface(riid, ppv);
    sub->Release();
    return hr;
}

IFACEMETHODIMP CStarShellNamespace::BindToStorage(PCUIDLIST_RELATIVE, IBindCtx*, REFIID, void** ppv) {
    if (ppv) *ppv = nullptr;
    return E_NOTIMPL;
}

IFACEMETHODIMP CStarShellNamespace::CompareIDs(LPARAM, PCUIDLIST_RELATIVE pidl1, PCUIDLIST_RELATIVE pidl2) {
    const StarNsPidlData* d1 = ValidateStarPidl(pidl1);
    const StarNsPidlData* d2 = ValidateStarPidl(pidl2);
    if (!d1 || !d2) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, (USHORT)(d1 < d2 ? -1 : (d1 > d2 ? 1 : 0)));
    if (d1->kind != d2->kind) {
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, (USHORT)(d1->kind < d2->kind ? -1 : 1));
    }
    int cmp = _wcsicmp(d1->displayName, d2->displayName);
    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, (USHORT)(cmp < 0 ? -1 : (cmp > 0 ? 1 : 0)));
}

IFACEMETHODIMP CStarShellNamespace::CreateViewObject(HWND, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IShellView)) {
        SFV_CREATE sfvc = { sizeof(SFV_CREATE) };
        sfvc.pshf = static_cast<IShellFolder*>(this);
        return SHCreateShellFolderView(&sfvc, reinterpret_cast<IShellView**>(ppv));
    }
    if (riid == __uuidof(IContextMenu)) {
        CStarNamespaceMenu* pMenu = new (std::nothrow) CStarNamespaceMenu(NS_KIND_ACTION, L"");
        if (!pMenu) return E_OUTOFMEMORY;
        HRESULT hr = pMenu->QueryInterface(riid, ppv);
        pMenu->Release();
        return hr;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP CStarShellNamespace::GetAttributesOf(UINT cidl, PCUITEMID_CHILD_ARRAY apidl, SFGAOF* rgfInOut) {
    if (!rgfInOut) return E_INVALIDARG;
    if (cidl == 0 || !apidl) {
        *rgfInOut &= (SFGAO_FOLDER | SFGAO_HASSUBFOLDER | SFGAO_BROWSABLE);
        return S_OK;
    }
    const StarNsPidlData* d = ValidateStarPidl(apidl[0]);
    if (d && d->kind == NS_KIND_FOLDER) {
        *rgfInOut &= (SFGAO_FOLDER | SFGAO_BROWSABLE | SFGAO_CANLINK);
        return S_OK;
    }
    *rgfInOut &= (SFGAO_CANLINK);
    return S_OK;
}

IFACEMETHODIMP CStarShellNamespace::GetUIObjectOf(HWND, UINT cidl, PCUITEMID_CHILD_ARRAY apidl, REFIID riid, UINT*, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (cidl == 0 || !apidl) return E_INVALIDARG;
    const StarNsPidlData* d = ValidateStarPidl(apidl[0]);
    if (!d) return E_INVALIDARG;

    if (riid == __uuidof(IExtractIconW)) {
        std::wstring iconFile = (d->kind == NS_KIND_FOLDER) ? L"shell32.dll" : GetStarPlayerExePathFromDll();
        int iconIdx = (d->kind == NS_KIND_FOLDER) ? 3 : 0;
        CStarNamespaceIcon* pIcon = new (std::nothrow) CStarNamespaceIcon(iconFile, iconIdx);
        if (!pIcon) return E_OUTOFMEMORY;
        HRESULT hr = pIcon->QueryInterface(riid, ppv);
        pIcon->Release();
        return hr;
    }
    if (riid == __uuidof(IContextMenu)) {
        CStarNamespaceMenu* pMenu = new (std::nothrow) CStarNamespaceMenu(d->kind, d->targetPath);
        if (!pMenu) return E_OUTOFMEMORY;
        HRESULT hr = pMenu->QueryInterface(riid, ppv);
        pMenu->Release();
        return hr;
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP CStarShellNamespace::GetDisplayNameOf(PCUITEMID_CHILD pidl, SHGDNF uFlags, STRRET* pName) {
    if (!pName) return E_INVALIDARG;
    const StarNsPidlData* d = ValidateStarPidl(pidl);
    if (!d) return E_INVALIDARG;
    if ((uFlags & SHGDN_FORPARSING) && d->kind == NS_KIND_RECENT && wcslen(d->targetPath) > 0) {
        return SetStrRetW(pName, d->targetPath);
    }
    return SetStrRetW(pName, d->displayName);
}

IFACEMETHODIMP CStarShellNamespace::SetNameOf(HWND, PCUITEMID_CHILD, LPCWSTR, SHGDNF, PITEMID_CHILD*) {
    return E_NOTIMPL;
}

IFACEMETHODIMP CStarShellNamespace::GetDefaultSearchGUID(GUID*) { return E_NOTIMPL; }
IFACEMETHODIMP CStarShellNamespace::EnumSearches(IEnumExtraSearch** pp) { if (pp) *pp = nullptr; return E_NOTIMPL; }

IFACEMETHODIMP CStarShellNamespace::GetDefaultColumn(DWORD, ULONG* pSort, ULONG* pDisplay) {
    if (pSort) *pSort = 0;
    if (pDisplay) *pDisplay = 0;
    return S_OK;
}

IFACEMETHODIMP CStarShellNamespace::GetDefaultColumnState(UINT iColumn, SHCOLSTATEF* pcsFlags) {
    if (!pcsFlags) return E_INVALIDARG;
    if (iColumn > 2) return E_INVALIDARG;
    *pcsFlags = SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT;
    return S_OK;
}

IFACEMETHODIMP CStarShellNamespace::GetDetailsEx(PCUITEMID_CHILD pidl, const SHCOLUMNID* pscid, VARIANT* pv) {
    if (!pscid || !pv) return E_INVALIDARG;
    VariantInit(pv);
    const StarNsPidlData* d = ValidateStarPidl(pidl);
    if (!d) return E_INVALIDARG;

    if (IsEqualPropertyKey(*pscid, PKEY_ItemNameDisplay)) {
        pv->vt = VT_BSTR;
        pv->bstrVal = SysAllocString(d->displayName);
        return S_OK;
    }
    if (IsEqualPropertyKey(*pscid, PKEY_ItemTypeText)) {
        pv->vt = VT_BSTR;
        pv->bstrVal = SysAllocString(d->kind == NS_KIND_FOLDER ? L"StarPlayer Library Folder" :
                                     (d->kind == NS_KIND_RECENT ? L"Media File" : L"StarPlayer Action"));
        return S_OK;
    }
    if (IsEqualPropertyKey(*pscid, PKEY_ItemPathDisplay)) {
        pv->vt = VT_BSTR;
        pv->bstrVal = SysAllocString(d->kind == NS_KIND_RECENT ? d->targetPath : L"StarPlayer Smart Media Library");
        return S_OK;
    }
    return E_FAIL;
}

IFACEMETHODIMP CStarShellNamespace::GetDetailsOf(PCUITEMID_CHILD pidl, UINT iColumn, SHELLDETAILS* psd) {
    if (!psd || iColumn > 2) return E_INVALIDARG;
    psd->fmt = LVCFMT_LEFT;
    if (!pidl) {
        switch (iColumn) {
        case 0: psd->cxChar = 34; return SetStrRetW(&psd->str, L"Name");
        case 1: psd->cxChar = 22; return SetStrRetW(&psd->str, L"Type");
        case 2: psd->cxChar = 48; return SetStrRetW(&psd->str, L"Location");
        }
        return E_INVALIDARG;
    }
    const StarNsPidlData* d = ValidateStarPidl(pidl);
    if (!d) return E_INVALIDARG;
    switch (iColumn) {
    case 0: return SetStrRetW(&psd->str, d->displayName);
    case 1: return SetStrRetW(&psd->str, d->kind == NS_KIND_FOLDER ? L"Smart Library Folder" :
                                         (d->kind == NS_KIND_RECENT ? L"Media File" : L"StarPlayer Action"));
    case 2: return SetStrRetW(&psd->str, d->kind == NS_KIND_RECENT ? d->targetPath : L"StarPlayer Smart Library");
    }
    return E_INVALIDARG;
}

IFACEMETHODIMP CStarShellNamespace::MapColumnToSCID(UINT iColumn, SHCOLUMNID* pscid) {
    if (!pscid) return E_INVALIDARG;
    switch (iColumn) {
    case 0: *pscid = PKEY_ItemNameDisplay; return S_OK;
    case 1: *pscid = PKEY_ItemTypeText;    return S_OK;
    case 2: *pscid = PKEY_ItemPathDisplay; return S_OK;
    }
    return E_INVALIDARG;
}
