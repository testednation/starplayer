#include "Common.h"
#include "ClassFactory.h"
#include "SystemCodecs.h"

LONG g_cDllRef = 0;
HMODULE g_hModule = NULL;

static const wchar_t* SZ_CLSID_PREVIEW = L"{D85A7E20-3A2B-4F1E-9C3E-A5B2D1C8E901}";
static const wchar_t* SZ_CLSID_THUMB = L"{E72C3B14-98C1-4D6F-B9D0-2C5E7A8B9F02}";
static const wchar_t* SZ_CLSID_CONTEXTMENU = L"{7F5A2C10-6E3D-4B8A-9C21-5D4E8F0A1B33}";

static const wchar_t* SUPPORTED_EXTS[] = {
    L".mp4", L".mkv", L".webm", L".avi", L".mov", L".flv", L".ts", L".wmv", L".m4v",
    L".mxf", L".mpg", L".mpeg", L".m2ts", L".mts", L".dv", L".gxf", L".braw", L".r3d", L".prores"
};

static const wchar_t* KNOWN_PROGIDS[] = {
    L"WMP11.AssocFile.MP4",
    L"WMP11.AssocFile.AVI",
    L"WMP11.AssocFile.WMV",
    L"WMP11.AssocFile.TTS",
    L"WMP11.AssocFile.MKV",
    L"WMP11.AssocFile.MOV",
    L"WMP11.AssocFile.M4V"
};

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);

        // Crucial for prevhost.exe: add the directory where StarPlayer and FFmpeg DLLs reside
        // to the DLL search path so delay-loaded avcodec, avformat, etc. resolve immediately
        wchar_t moduleDir[MAX_PATH];
        GetModuleFileNameW(hModule, moduleDir, MAX_PATH);
        PathRemoveFileSpecW(moduleDir);
        SetDllDirectoryW(moduleDir);
        SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
        AddDllDirectory(moduleDir);
    }
    return TRUE;
}

STDAPI DllCanUnloadNow() {
    return (g_cDllRef == 0) ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    *ppv = NULL;

    if (IsEqualCLSID(rclsid, CLSID_StarPlayerPreviewHandler) ||
        IsEqualCLSID(rclsid, CLSID_StarPlayerThumbnailProvider) ||
        IsEqualCLSID(rclsid, CLSID_StarPlayerContextMenu) ||
        IsEqualCLSID(rclsid, CLSID_StarPlayerWicDecoder) ||
        IsEqualCLSID(rclsid, CLSID_StarPlayerMftVideoDecoder) ||
        IsEqualCLSID(rclsid, CLSID_StarPlayerMftAudioDecoder) ||
        IsEqualCLSID(rclsid, CLSID_StarPlayerNamespace) ||
        IsEqualCLSID(rclsid, CLSID_WMPRichPreviewHandler)) {
        CClassFactory *pFactory = new (std::nothrow) CClassFactory(rclsid);
        if (!pFactory) return E_OUTOFMEMORY;
        HRESULT hr = pFactory->QueryInterface(riid, ppv);
        pFactory->Release();
        return hr;
    }

    return CLASS_E_CLASSNOTAVAILABLE;
}

static HRESULT SetRegValue(HKEY hRoot, const std::wstring& subKey, const wchar_t* valName, const std::wstring& valData) {
    HKEY hKey;
    LONG lRes = RegCreateKeyExW(hRoot, subKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr);
    if (lRes != ERROR_SUCCESS) return HRESULT_FROM_WIN32(lRes);

    lRes = RegSetValueExW(hKey, valName, 0, REG_SZ, (const BYTE*)valData.c_str(), (DWORD)((valData.length() + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);
    return HRESULT_FROM_WIN32(lRes);
}

static std::wstring GetRegDefaultValue(HKEY hRoot, const std::wstring& subKey) {
    HKEY hKey;
    if (RegOpenKeyExW(hRoot, subKey.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) return L"";
    wchar_t buf[256] = {};
    DWORD dwSize = sizeof(buf);
    DWORD dwType = 0;
    if (RegQueryValueExW(hKey, nullptr, nullptr, &dwType, (LPBYTE)buf, &dwSize) == ERROR_SUCCESS && dwType == REG_SZ) {
        RegCloseKey(hKey);
        return buf;
    }
    RegCloseKey(hKey);
    return L"";
}

STDAPI DllRegisterServer() {
    wchar_t modulePath[MAX_PATH];
    GetModuleFileNameW(g_hModule, modulePath, MAX_PATH);

    // 1. Register StarPlayer Preview Handler COM Class
    std::wstring clsidPreviewKey = L"CLSID\\" + std::wstring(SZ_CLSID_PREVIEW);
    SetRegValue(HKEY_CLASSES_ROOT, clsidPreviewKey, nullptr, L"StarPlayer Media Preview Handler");
    SetRegValue(HKEY_CLASSES_ROOT, clsidPreviewKey, L"AppID", SZ_PREVHOST_APPID);
    SetRegValue(HKEY_CLASSES_ROOT, clsidPreviewKey, L"DisplayName", L"StarPlayer Media Preview Handler");
    SetRegValue(HKEY_CLASSES_ROOT, clsidPreviewKey + L"\\InProcServer32", nullptr, modulePath);
    SetRegValue(HKEY_CLASSES_ROOT, clsidPreviewKey + L"\\InProcServer32", L"ThreadingModel", L"Apartment");
    
    // Disable LowIL sandbox isolation to grant standard MediumIL permissions
    HKEY hClsidKey;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, clsidPreviewKey.c_str(), 0, KEY_SET_VALUE, &hClsidKey) == ERROR_SUCCESS) {
        DWORD dwDisable = 1;
        RegSetValueExW(hClsidKey, L"DisableLowILProcessIsolation", 0, REG_DWORD, (const BYTE*)&dwDisable, sizeof(dwDisable));
        RegCloseKey(hClsidKey);
    }

    // 2. Register StarPlayer Thumbnail Provider COM Class
    std::wstring clsidThumbKey = L"CLSID\\" + std::wstring(SZ_CLSID_THUMB);
    SetRegValue(HKEY_CLASSES_ROOT, clsidThumbKey, nullptr, L"StarPlayer Video Thumbnail Provider");
    SetRegValue(HKEY_CLASSES_ROOT, clsidThumbKey + L"\\InProcServer32", nullptr, modulePath);
    SetRegValue(HKEY_CLASSES_ROOT, clsidThumbKey + L"\\InProcServer32", L"ThreadingModel", L"Apartment");

        // 2b. Register StarPlayer Context Menu Handler COM Class ("Play / Enqueue")
    std::wstring clsidMenuKey = L"CLSID\\" + std::wstring(SZ_CLSID_CONTEXTMENU);
    SetRegValue(HKEY_CLASSES_ROOT, clsidMenuKey, nullptr, L"StarPlayer Context Menu Handler");
    SetRegValue(HKEY_CLASSES_ROOT, clsidMenuKey + L"\\InProcServer32", nullptr, modulePath);
    SetRegValue(HKEY_CLASSES_ROOT, clsidMenuKey + L"\\InProcServer32", L"ThreadingModel", L"Apartment");

    // Hook it for every filesystem object (the handler filters media extensions itself)
    SetRegValue(HKEY_CLASSES_ROOT, L"AllFilesystemObjects\\ShellEx\\ContextMenuHandlers\\StarPlayer", nullptr, SZ_CLSID_CONTEXTMENU);
    SetRegValue(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved",
                SZ_CLSID_CONTEXTMENU, L"StarPlayer Context Menu Handler");

// 3. Register under Explorer's PreviewHandlers list
    SetRegValue(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers", SZ_CLSID_PREVIEW, L"StarPlayer Media Preview Handler");

    // 4. Associate extensions, SystemFileAssociations, and ProgIDs
    for (const wchar_t* ext : SUPPORTED_EXTS) {
        // Direct extension mapping
        std::wstring previewExtKey = std::wstring(ext) + L"\\ShellEx\\" + SZ_IID_IPREVIEW_HANDLER;
        SetRegValue(HKEY_CLASSES_ROOT, previewExtKey, nullptr, SZ_CLSID_PREVIEW);

        std::wstring thumbExtKey = std::wstring(ext) + L"\\ShellEx\\" + SZ_IID_ITHUMBNAIL_PROVIDER;
        SetRegValue(HKEY_CLASSES_ROOT, thumbExtKey, nullptr, SZ_CLSID_THUMB);

        // SystemFileAssociations mapping (Explorer fallback)
        std::wstring sysAssocKey = L"SystemFileAssociations\\" + std::wstring(ext) + L"\\ShellEx\\" + SZ_IID_IPREVIEW_HANDLER;
        SetRegValue(HKEY_CLASSES_ROOT, sysAssocKey, nullptr, SZ_CLSID_PREVIEW);

        // Dynamic ProgID mapping (e.g. WMP11.AssocFile.MP4)
        std::wstring progId = GetRegDefaultValue(HKEY_CLASSES_ROOT, ext);
        if (!progId.empty()) {
            std::wstring progPreviewKey = progId + L"\\ShellEx\\" + SZ_IID_IPREVIEW_HANDLER;
            SetRegValue(HKEY_CLASSES_ROOT, progPreviewKey, nullptr, SZ_CLSID_PREVIEW);
        }
    }

    // Explicit known WMP ProgIDs override
    for (const wchar_t* prog : KNOWN_PROGIDS) {
        std::wstring progPreviewKey = std::wstring(prog) + L"\\ShellEx\\" + SZ_IID_IPREVIEW_HANDLER;
        SetRegValue(HKEY_CLASSES_ROOT, progPreviewKey, nullptr, SZ_CLSID_PREVIEW);
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

STDAPI DllUnregisterServer() {
    // Clean context menu handler
    RegDeleteTreeW(HKEY_CLASSES_ROOT, L"AllFilesystemObjects\\ShellEx\\ContextMenuHandlers\\StarPlayer");
    RegDeleteTreeW(HKEY_CLASSES_ROOT, (L"CLSID\\" + std::wstring(SZ_CLSID_CONTEXTMENU)).c_str());

    // Clean PreviewHandlers list
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, SZ_CLSID_PREVIEW);
        RegCloseKey(hKey);
    }

    // Clean extension associations
    for (const wchar_t* ext : SUPPORTED_EXTS) {
        std::wstring previewExtKey = std::wstring(ext) + L"\\ShellEx\\" + SZ_IID_IPREVIEW_HANDLER;
        RegDeleteKeyW(HKEY_CLASSES_ROOT, previewExtKey.c_str());

        std::wstring thumbExtKey = std::wstring(ext) + L"\\ShellEx\\" + SZ_IID_ITHUMBNAIL_PROVIDER;
        RegDeleteKeyW(HKEY_CLASSES_ROOT, thumbExtKey.c_str());

        std::wstring sysAssocKey = L"SystemFileAssociations\\" + std::wstring(ext) + L"\\ShellEx\\" + SZ_IID_IPREVIEW_HANDLER;
        RegDeleteKeyW(HKEY_CLASSES_ROOT, sysAssocKey.c_str());
    }

    // Clean CLSIDs
    std::wstring clsidPreviewKey = L"CLSID\\" + std::wstring(SZ_CLSID_PREVIEW);
    RegDeleteKeyW(HKEY_CLASSES_ROOT, (clsidPreviewKey + L"\\InProcServer32").c_str());
    RegDeleteKeyW(HKEY_CLASSES_ROOT, clsidPreviewKey.c_str());

    std::wstring clsidThumbKey = L"CLSID\\" + std::wstring(SZ_CLSID_THUMB);
    RegDeleteKeyW(HKEY_CLASSES_ROOT, (clsidThumbKey + L"\\InProcServer32").c_str());
    RegDeleteKeyW(HKEY_CLASSES_ROOT, clsidThumbKey.c_str());

    // Also clean WIC, Media Foundation & Shell Namespace registrations on uninstall
    SystemCodecs::UnregisterWicCodecs();
    SystemCodecs::UnregisterMftCodecs();
    SystemCodecs::UnregisterShellNamespace();

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

// Standard regsvr32 /i:<cmd> hook for selective system codec & namespace registration:
//   regsvr32 /s /n /i:wic StarPlayerShellExt.dll
//   regsvr32 /s /n /i:mft StarPlayerShellExt.dll
//   regsvr32 /s /n /i:namespace StarPlayerShellExt.dll
//   regsvr32 /s /n /i:codecs StarPlayerShellExt.dll
//   regsvr32 /u /s /n /i:all StarPlayerShellExt.dll
STDAPI DllInstall(BOOL bInstall, LPCWSTR pszCmdLine) {
    wchar_t modulePath[MAX_PATH] = {};
    GetModuleFileNameW(g_hModule, modulePath, MAX_PATH);
    std::wstring dllPath(modulePath);
    wchar_t dirPath[MAX_PATH] = {};
    wcscpy_s(dirPath, modulePath);
    PathRemoveFileSpecW(dirPath);
    std::wstring exePath = std::wstring(dirPath) + L"\\StarPlayer.exe";

    std::wstring cmd = pszCmdLine ? pszCmdLine : L"";
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), ::towlower);

    bool wantWic = (cmd.find(L"wic") != std::wstring::npos || cmd.find(L"codecs") != std::wstring::npos || cmd.find(L"all") != std::wstring::npos);
    bool wantMft = (cmd.find(L"mft") != std::wstring::npos || cmd.find(L"codecs") != std::wstring::npos || cmd.find(L"all") != std::wstring::npos);
    bool wantNs  = (cmd.find(L"namespace") != std::wstring::npos || cmd.find(L"all") != std::wstring::npos);

    std::wstring err;
    if (bInstall) {
        if (wantWic && !SystemCodecs::RegisterWicCodecs(dllPath, err)) return E_FAIL;
        if (wantMft && !SystemCodecs::RegisterMftCodecs(dllPath, err)) return E_FAIL;
        if (wantNs  && !SystemCodecs::RegisterShellNamespace(dllPath, exePath, err)) return E_FAIL;
    } else {
        if (wantWic) SystemCodecs::UnregisterWicCodecs();
        if (wantMft) SystemCodecs::UnregisterMftCodecs();
        if (wantNs)  SystemCodecs::UnregisterShellNamespace();
    }
    return S_OK;
}


