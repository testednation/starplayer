#include <windows.h>
#include <initguid.h>
#include <objbase.h>
#include <shlguid.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include "../Version.h"
#include "../resource.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")

#define IDR_INSTALLER_PAYLOAD 2001
#define IDC_BTN_INSTALL       1001
#define IDC_BTN_BROWSE        1002
#define IDC_EDIT_PATH         1003
#define IDC_CHK_SHELLEXT      1004
#define IDC_CHK_ASSOC         1005
#define IDC_CHK_DESKTOP       1006
#define IDC_CHK_STARTMENU     1007
#define IDC_CHK_LAUNCH        1008
#define IDC_PROGRESS          1009
#define IDC_STATIC_STATUS     1010

struct SetupState {
    HWND hwnd;
    HWND hEditPath;
    HWND hChkShellExt;
    HWND hChkAssoc;
    HWND hChkDesktop;
    HWND hChkStartMenu;
    HWND hChkLaunch;
    HWND hBtnInstall;
    HWND hBtnBrowse;
    HWND hProgress;
    HWND hStatus;

    HFONT hFontHeader;
    HFONT hFontUI;
    HBRUSH hBrDark;
    HBRUSH hBrEdit;

    std::wstring installPath;
    bool isInstalled;
    bool isSilent;
};

static SetupState* g_pState = nullptr;

static const GUID CLSID_ShellLink_Val = { 0x00021401, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID IID_IShellLinkW_Val = { 0x000214F9, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID IID_IPersistFile_Val = { 0x0000010b, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

static bool CreateShortcut(const std::wstring& targetPath, const std::wstring& shortcutPath, const std::wstring& iconPath, const std::wstring& desc) {
    IShellLinkW* psl = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink_Val, NULL, CLSCTX_INPROC_SERVER, IID_IShellLinkW_Val, (LPVOID*)&psl);
    if (SUCCEEDED(hr)) {
        psl->SetPath(targetPath.c_str());
        psl->SetDescription(desc.c_str());
        std::filesystem::path tp(targetPath);
        psl->SetWorkingDirectory(tp.parent_path().c_str());
        if (!iconPath.empty()) {
            psl->SetIconLocation(iconPath.c_str(), 0);
        }
        IPersistFile* ppf = nullptr;
        hr = psl->QueryInterface(IID_IPersistFile_Val, (LPVOID*)&ppf);
        if (SUCCEEDED(hr)) {
            ppf->Save(shortcutPath.c_str(), TRUE);
            ppf->Release();
        }
        psl->Release();
        return SUCCEEDED(hr);
    }
    return false;
}

static void RegisterFileAssoc(const std::wstring& exePath, const std::wstring& iconPath) {
    wchar_t cmdStr[MAX_PATH + 32];
    swprintf_s(cmdStr, L"\"%s\" \"%%1\"", exePath.c_str());
    wchar_t iconStr[MAX_PATH + 16];
    swprintf_s(iconStr, L"\"%s\",0", iconPath.c_str());

    HKEY hProgKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\StarPlayer.MediaFile", 0, NULL, 0, KEY_WRITE, NULL, &hProgKey, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(hProgKey, NULL, 0, REG_SZ, (const BYTE*)L"StarPlayer Media File", (DWORD)sizeof(L"StarPlayer Media File"));
        HKEY hIconKey = NULL;
        if (RegCreateKeyExW(hProgKey, L"DefaultIcon", 0, NULL, 0, KEY_WRITE, NULL, &hIconKey, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(hIconKey, NULL, 0, REG_SZ, (const BYTE*)iconStr, (DWORD)(wcslen(iconStr) + 1) * sizeof(wchar_t));
            RegCloseKey(hIconKey);
        }
        HKEY hCmdKey = NULL;
        if (RegCreateKeyExW(hProgKey, L"shell\\open\\command", 0, NULL, 0, KEY_WRITE, NULL, &hCmdKey, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(hCmdKey, NULL, 0, REG_SZ, (const BYTE*)cmdStr, (DWORD)(wcslen(cmdStr) + 1) * sizeof(wchar_t));
            RegCloseKey(hCmdKey);
        }
        RegCloseKey(hProgKey);
    }

    const wchar_t* extensions[] = {
        L".mp4", L".mkv", L".avi", L".webm", L".mov", L".wmv", L".flv", L".ts",
        L".m2ts", L".mts", L".vob", L".ogv", L".3gp", L".3g2", L".f4v",
        L".rm", L".rmvb", L".ra", L".ram", L".rv", L".rpm",
        L".mp3", L".wav", L".flac", L".m4a", L".aac", L".ogg", L".oga", L".opus",
        L".wma", L".ape", L".wv", L".ac3", L".dts", L".dtshd", L".eac3",
        L".m3u", L".m3u8", L".pls", L".xspf"
    };

    for (const wchar_t* ext : extensions) {
        HKEY hExtKey = NULL;
        std::wstring subKey = std::wstring(L"Software\\Classes\\") + ext;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, NULL, 0, KEY_WRITE, NULL, &hExtKey, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(hExtKey, NULL, 0, REG_SZ, (const BYTE*)L"StarPlayer.MediaFile", (DWORD)sizeof(L"StarPlayer.MediaFile"));
            RegCloseKey(hExtKey);
        }
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
}

static void RegisterUninstall(const std::wstring& installDir, const std::wstring& exePath, const std::wstring& iconPath) {
    HKEY hUnKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\StarPlayer", 0, NULL, 0, KEY_WRITE, NULL, &hUnKey, NULL) == ERROR_SUCCESS) {
        std::wstring dName = STARPLAYER_FULL_NAME_W;
        std::wstring dVer = STARPLAYER_VERSION_WSTR;
        std::wstring pub = L"StarPlayer Project";
        std::wstring unCmd = L"\"" + installDir + L"\\Uninstall.bat\"";

        RegSetValueExW(hUnKey, L"DisplayName", 0, REG_SZ, (const BYTE*)dName.c_str(), (DWORD)(dName.length() + 1) * sizeof(wchar_t));
        RegSetValueExW(hUnKey, L"DisplayVersion", 0, REG_SZ, (const BYTE*)dVer.c_str(), (DWORD)(dVer.length() + 1) * sizeof(wchar_t));
        RegSetValueExW(hUnKey, L"Publisher", 0, REG_SZ, (const BYTE*)pub.c_str(), (DWORD)(pub.length() + 1) * sizeof(wchar_t));
        RegSetValueExW(hUnKey, L"DisplayIcon", 0, REG_SZ, (const BYTE*)iconPath.c_str(), (DWORD)(iconPath.length() + 1) * sizeof(wchar_t));
        RegSetValueExW(hUnKey, L"InstallLocation", 0, REG_SZ, (const BYTE*)installDir.c_str(), (DWORD)(installDir.length() + 1) * sizeof(wchar_t));
        RegSetValueExW(hUnKey, L"UninstallString", 0, REG_SZ, (const BYTE*)unCmd.c_str(), (DWORD)(unCmd.length() + 1) * sizeof(wchar_t));
        RegCloseKey(hUnKey);
    }
}

static void CreateUninstallerBat(const std::wstring& installDir) {
    std::wstring batPath = installDir + L"\\Uninstall.bat";
    std::wofstream ofs;
    ofs.open(std::filesystem::path(batPath));
    if (ofs.is_open()) {
        ofs << L"@echo off\r\n";
        ofs << L"title StarPlayer Uninstaller\r\n";
        ofs << L"echo Unregistering Explorer Shell Extension...\r\n";
        ofs << L"regsvr32.exe /u /s \"" << installDir << L"\\StarPlayerShellExt.dll\"\r\n";
        ofs << L"echo Removing Registry Keys...\r\n";
        ofs << L"reg delete \"HKCU\\Software\\Classes\\StarPlayer.MediaFile\" /f >nul 2>&1\r\n";
        ofs << L"reg delete \"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\StarPlayer\" /f >nul 2>&1\r\n";
        ofs << L"reg delete \"HKCU\\Software\\StarPlayer\" /f >nul 2>&1\r\n";
        ofs << L"echo Removing Shortcuts...\r\n";
        ofs << L"del \"%USERPROFILE%\\Desktop\\StarPlayer.lnk\" >nul 2>&1\r\n";
        ofs << L"del \"%APPDATA%\\Microsoft\\Windows\\Start Menu\\Programs\\StarPlayer.lnk\" >nul 2>&1\r\n";
        ofs << L"echo StarPlayer uninstalled successfully.\r\n";
        ofs << L"pause\r\n";
        ofs.close();
    }
}

static bool PerformInstall(SetupState* st) {
    if (st->hStatus) SetWindowTextW(st->hStatus, L"Preparing installation directory...");
    if (st->hProgress) SendMessage(st->hProgress, PBM_SETPOS, 15, 0);

    std::filesystem::create_directories(st->installPath);

    // Extract or copy payload
    wchar_t exeModule[MAX_PATH];
    GetModuleFileNameW(NULL, exeModule, MAX_PATH);
    std::filesystem::path moduleDir = std::filesystem::path(exeModule).parent_path();

    // Locate source payload directory
    std::filesystem::path srcDir;
    try {
        for (const auto& entry : std::filesystem::directory_iterator(moduleDir)) {
            if (entry.is_directory()) {
#if defined(_WIN64)
                if (std::filesystem::exists(entry.path() / "StarPlayer_x64")) {
                    srcDir = entry.path() / "StarPlayer_x64";
                    break;
                }
#else
                if (std::filesystem::exists(entry.path() / "StarPlayer_x86")) {
                    srcDir = entry.path() / "StarPlayer_x86";
                    break;
                }
#endif
            }
        }
    } catch (...) {}

    if (srcDir.empty()) {
#if defined(_WIN64)
        if (std::filesystem::exists(moduleDir / "StarPlayer_x64")) {
            srcDir = moduleDir / "StarPlayer_x64";
        } else if (std::filesystem::exists(L"C:\\StarPlayer\\build\\Release")) {
            srcDir = L"C:\\StarPlayer\\build\\Release";
        }
#else
        if (std::filesystem::exists(moduleDir / "StarPlayer_x86")) {
            srcDir = moduleDir / "StarPlayer_x86";
        } else if (std::filesystem::exists(L"C:\\StarPlayer\\build32\\Release")) {
            srcDir = L"C:\\StarPlayer\\build32\\Release";
        }
#endif
    }

    if (st->hStatus) SetWindowTextW(st->hStatus, L"Copying program files and media engines...");
    if (st->hProgress) SendMessage(st->hProgress, PBM_SETPOS, 40, 0);

    try {
        if (!srcDir.empty() && std::filesystem::exists(srcDir)) {
            for (const auto& entry : std::filesystem::directory_iterator(srcDir)) {
                if (entry.is_regular_file()) {
                    auto ext = entry.path().extension().wstring();
                    if (ext == L".exe" || ext == L".dll" || ext == L".ico" || ext == L".txt") {
                        std::filesystem::copy_file(entry.path(), std::filesystem::path(st->installPath) / entry.path().filename(),
                                                   std::filesystem::copy_options::overwrite_existing);
                    }
                }
            }
        }
    } catch (...) {}

    // Copy icon and tutorial
    try {
        if (std::filesystem::exists(moduleDir / "starplayer.ico")) {
            std::filesystem::copy_file(moduleDir / "starplayer.ico", std::filesystem::path(st->installPath) / "starplayer.ico",
                                       std::filesystem::copy_options::overwrite_existing);
        }
        if (std::filesystem::exists(moduleDir / "TUTORIAL.txt")) {
            std::filesystem::copy_file(moduleDir / "TUTORIAL.txt", std::filesystem::path(st->installPath) / "TUTORIAL.txt",
                                       std::filesystem::copy_options::overwrite_existing);
        }
    } catch (...) {}

    std::wstring installedExe = st->installPath + L"\\StarPlayer.exe";
    std::wstring installedDll = st->installPath + L"\\StarPlayerShellExt.dll";
    std::wstring iconPath = st->installPath + L"\\starplayer.ico";
    if (!std::filesystem::exists(iconPath)) iconPath = installedExe;

    bool optShellExt = st->isSilent || (st->hChkShellExt && SendMessage(st->hChkShellExt, BM_GETCHECK, 0, 0) == BST_CHECKED);
    bool optAssoc    = st->isSilent || (st->hChkAssoc && SendMessage(st->hChkAssoc, BM_GETCHECK, 0, 0) == BST_CHECKED);
    bool optDesktop  = st->isSilent || (st->hChkDesktop && SendMessage(st->hChkDesktop, BM_GETCHECK, 0, 0) == BST_CHECKED);
    bool optStartMenu= st->isSilent || (st->hChkStartMenu && SendMessage(st->hChkStartMenu, BM_GETCHECK, 0, 0) == BST_CHECKED);

    // 1. Register Explorer Shell Extension
    if (optShellExt) {
        if (st->hStatus) SetWindowTextW(st->hStatus, L"Registering Windows Explorer Preview Handler...");
        if (st->hProgress) SendMessage(st->hProgress, PBM_SETPOS, 65, 0);
        wchar_t regCmd[MAX_PATH + 32];
        swprintf_s(regCmd, L"/s \"%s\"", installedDll.c_str());
        ShellExecuteW(NULL, L"open", L"regsvr32.exe", regCmd, NULL, SW_HIDE);
    }

    // 2. Register File Associations
    if (optAssoc) {
        if (st->hStatus) SetWindowTextW(st->hStatus, L"Configuring Windows file associations...");
        if (st->hProgress) SendMessage(st->hProgress, PBM_SETPOS, 75, 0);
        RegisterFileAssoc(installedExe, iconPath);
    }

    // 3. Desktop Shortcut
    if (optDesktop) {
        wchar_t desktopDir[MAX_PATH];
        SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desktopDir);
        std::wstring lnkPath = std::wstring(desktopDir) + L"\\StarPlayer.lnk";
        CreateShortcut(installedExe, lnkPath, iconPath, L"StarPlayer Media Player");
    }

    // 4. Start Menu Shortcut
    if (optStartMenu) {
        wchar_t programsDir[MAX_PATH];
        SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, programsDir);
        std::wstring lnkPath = std::wstring(programsDir) + L"\\StarPlayer.lnk";
        CreateShortcut(installedExe, lnkPath, iconPath, L"StarPlayer Media Player");
    }

    // 5. Create Uninstaller & Registry entry
    CreateUninstallerBat(st->installPath);
    RegisterUninstall(st->installPath, installedExe, iconPath);

    if (st->hProgress) SendMessage(st->hProgress, PBM_SETPOS, 100, 0);
    if (st->hStatus) SetWindowTextW(st->hStatus, L"Installation completed successfully!");

    st->isInstalled = true;
    if (st->hBtnInstall) SetWindowTextW(st->hBtnInstall, L"Finish");
    if (st->hBtnBrowse) EnableWindow(st->hBtnBrowse, FALSE);
    if (st->hEditPath) EnableWindow(st->hEditPath, FALSE);
    if (st->hChkLaunch) ShowWindow(st->hChkLaunch, SW_SHOW);

    return true;
}

static LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    SetupState* st = g_pState;
    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCT* cs = (CREATESTRUCT*)lParam;
        st->hwnd = hwnd;

        st->hFontHeader = CreateFontW(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        st->hFontUI = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        st->hBrDark = CreateSolidBrush(RGB(28, 28, 32));
        st->hBrEdit = CreateSolidBrush(RGB(36, 36, 42));

        // Header Title
        HWND hHdr = CreateWindowExW(0, L"STATIC", STARPLAYER_FULL_NAME_W L" Setup Wizard",
                                    WS_CHILD | WS_VISIBLE | SS_LEFT, 24, 20, 520, 26, hwnd, NULL, cs->hInstance, NULL);
        SendMessage(hHdr, WM_SETFONT, (WPARAM)st->hFontHeader, TRUE);

        HWND hSub = CreateWindowExW(0, L"STATIC", L"Select destination folder and installation components:",
                                    WS_CHILD | WS_VISIBLE | SS_LEFT, 24, 50, 520, 20, hwnd, NULL, cs->hInstance, NULL);
        SendMessage(hSub, WM_SETFONT, (WPARAM)st->hFontUI, TRUE);

        // Path Edit & Browse
        st->hEditPath = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st->installPath.c_str(),
                                        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                        24, 76, 420, 24, hwnd, (HMENU)IDC_EDIT_PATH, cs->hInstance, NULL);
        SendMessage(st->hEditPath, WM_SETFONT, (WPARAM)st->hFontUI, TRUE);

        st->hBtnBrowse = CreateWindowExW(0, L"BUTTON", L"Browse...",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                         452, 75, 80, 26, hwnd, (HMENU)IDC_BTN_BROWSE, cs->hInstance, NULL);
        SendMessage(st->hBtnBrowse, WM_SETFONT, (WPARAM)st->hFontUI, TRUE);

        // Checkboxes
        st->hChkShellExt = CreateWindowExW(0, L"BUTTON", L"Register Windows Explorer Preview Handler & Thumbnails",
                                           WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                           24, 116, 500, 20, hwnd, (HMENU)IDC_CHK_SHELLEXT, cs->hInstance, NULL);
        SendMessage(st->hChkShellExt, BM_SETCHECK, BST_CHECKED, 0);
        SendMessage(st->hChkShellExt, WM_SETFONT, (WPARAM)st->hFontUI, TRUE);

        st->hChkAssoc = CreateWindowExW(0, L"BUTTON", L"Set StarPlayer as default media player for common formats (.mp4, .mkv, .avi, etc.)",
                                        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                        24, 142, 520, 20, hwnd, (HMENU)IDC_CHK_ASSOC, cs->hInstance, NULL);
        SendMessage(st->hChkAssoc, BM_SETCHECK, BST_CHECKED, 0);
        SendMessage(st->hChkAssoc, WM_SETFONT, (WPARAM)st->hFontUI, TRUE);

        st->hChkDesktop = CreateWindowExW(0, L"BUTTON", L"Create Desktop shortcut",
                                          WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                          24, 168, 300, 20, hwnd, (HMENU)IDC_CHK_DESKTOP, cs->hInstance, NULL);
        SendMessage(st->hChkDesktop, BM_SETCHECK, BST_CHECKED, 0);
        SendMessage(st->hChkDesktop, WM_SETFONT, (WPARAM)st->hFontUI, TRUE);

        st->hChkStartMenu = CreateWindowExW(0, L"BUTTON", L"Create Start Menu shortcut",
                                            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                            24, 194, 300, 20, hwnd, (HMENU)IDC_CHK_STARTMENU, cs->hInstance, NULL);
        SendMessage(st->hChkStartMenu, BM_SETCHECK, BST_CHECKED, 0);
        SendMessage(st->hChkStartMenu, WM_SETFONT, (WPARAM)st->hFontUI, TRUE);

        st->hChkLaunch = CreateWindowExW(0, L"BUTTON", L"Launch StarPlayer now",
                                         WS_CHILD | BS_AUTOCHECKBOX,
                                         24, 222, 300, 20, hwnd, (HMENU)IDC_CHK_LAUNCH, cs->hInstance, NULL);
        SendMessage(st->hChkLaunch, BM_SETCHECK, BST_CHECKED, 0);
        SendMessage(st->hChkLaunch, WM_SETFONT, (WPARAM)st->hFontUI, TRUE);

        // Progress & Status
        st->hProgress = CreateWindowExW(0, PROGRESS_CLASSW, L"",
                                        WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                        24, 252, 508, 16, hwnd, (HMENU)IDC_PROGRESS, cs->hInstance, NULL);
        SendMessage(st->hProgress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        st->hStatus = CreateWindowExW(0, L"STATIC", L"Ready to install.",
                                      WS_CHILD | WS_VISIBLE | SS_LEFT,
                                      24, 274, 508, 20, hwnd, (HMENU)IDC_STATIC_STATUS, cs->hInstance, NULL);
        SendMessage(st->hStatus, WM_SETFONT, (WPARAM)st->hFontUI, TRUE);

        // Install Button
        st->hBtnInstall = CreateWindowExW(0, L"BUTTON", L"Install",
                                          WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                          412, 306, 120, 32, hwnd, (HMENU)IDC_BTN_INSTALL, cs->hInstance, NULL);
        SendMessage(st->hBtnInstall, WM_SETFONT, (WPARAM)st->hFontHeader, TRUE);

        return 0;
    }
    case WM_COMMAND: {
        WORD id = LOWORD(wParam);
        if (id == IDC_BTN_INSTALL) {
            if (st->isInstalled) {
                if (SendMessage(st->hChkLaunch, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                    std::wstring exeP = st->installPath + L"\\StarPlayer.exe";
                    ShellExecuteW(NULL, L"open", exeP.c_str(), NULL, NULL, SW_SHOWNORMAL);
                }
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }

            wchar_t pathBuf[MAX_PATH];
            GetWindowTextW(st->hEditPath, pathBuf, MAX_PATH);
            st->installPath = pathBuf;

            EnableWindow(st->hBtnInstall, FALSE);
            PerformInstall(st);
            EnableWindow(st->hBtnInstall, TRUE);
            return 0;
        } else if (id == IDC_BTN_BROWSE) {
            BROWSEINFOW bi = { 0 };
            bi.hwndOwner = hwnd;
            bi.lpszTitle = L"Select Installation Directory:";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
            if (pidl) {
                wchar_t selected[MAX_PATH];
                if (SHGetPathFromIDListW(pidl, selected)) {
                    std::wstring target = std::wstring(selected) + L"\\StarPlayer";
                    SetWindowTextW(st->hEditPath, target.c_str());
                }
                CoTaskMemFree(pidl);
            }
            return 0;
        }
        break;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORDLG: {
        HDC hdc = (HDC)wParam;
        SetBkColor(hdc, RGB(28, 28, 32));
        SetTextColor(hdc, RGB(234, 234, 234));
        return (LRESULT)st->hBrDark;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = (HDC)wParam;
        SetBkColor(hdc, RGB(36, 36, 42));
        SetTextColor(hdc, RGB(255, 255, 255));
        return (LRESULT)st->hBrEdit;
    }
    case WM_DESTROY: {
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR lpCmdLine, int nCmdShow) {
    CoInitialize(NULL);
    InitCommonControls();

    SetupState state = {};
    g_pState = &state;
    state.isInstalled = false;
    state.isSilent = (strstr(lpCmdLine, "/S") != nullptr || strstr(lpCmdLine, "/s") != nullptr || strstr(lpCmdLine, "/silent") != nullptr);

    wchar_t defPath[MAX_PATH];
    SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, defPath);
    state.installPath = std::wstring(defPath) + L"\\Programs\\StarPlayer";

    if (state.isSilent) {
        PerformInstall(&state);
        CoUninitialize();
        return 0;
    }

    WNDCLASSEXW wc = { sizeof(WNDCLASSEXW) };
    wc.lpfnWndProc = SetupWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"StarPlayerSetupClass";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.hIcon = LoadIcon(hInstance, MAKEINTRESOURCE(IDI_APP_ICON));
    RegisterClassExW(&wc);

    RECT rcScreen;
    GetWindowRect(GetDesktopWindow(), &rcScreen);
    int dw = 570, dh = 390;
    int x = (rcScreen.right - dw) / 2;
    int y = (rcScreen.bottom - dh) / 2;

    HWND hwnd = CreateWindowExW(
        0, L"StarPlayerSetupClass",
        STARPLAYER_FULL_NAME_W L" Setup",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
        x, y, dw, dh,
        NULL, NULL, hInstance, NULL);

    if (!hwnd) return 1;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    CoUninitialize();
    return 0;
}
