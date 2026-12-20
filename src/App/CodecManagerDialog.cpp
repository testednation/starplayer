#include "CodecManagerDialog.h"
#include "../SystemCodecs.h"
#include "../Version.h"
#include <commctrl.h>
#include <shellapi.h>

static const wchar_t* SZ_CODEC_MGR_CLASS = L"StarPlayerCodecManagerClass";

enum {
    IDC_CM_CHK_WIC       = 3001,
    IDC_CM_CHK_MFT       = 3002,
    IDC_CM_CHK_SHELL     = 3003,
    IDC_CM_CHK_PATH      = 3004,
    IDC_CM_CHK_DSHOW_LAV = 3005,
    IDC_CM_CHK_NAMESPACE = 3006,
    IDC_CM_CHK_ALIAS     = 3007,
    IDC_CM_CHK_OPENWITH  = 3008,
    IDC_CM_CHK_WMP_ALIAS = 3009,
    IDC_CM_BTN_APPLY     = 3010,
    IDC_CM_BTN_UNINSTALL = 3011,
    IDC_CM_BTN_TEST_WIC  = 3012,
    IDC_CM_BTN_CLOSE     = 3013,
    IDC_CM_BTN_STAR_ONLY = 3014,
    IDC_CM_BTN_RESTORE_STOCK = 3015,
    IDC_CM_BTN_TEST_MF   = 3016,
    IDC_CM_EDIT_STATUS   = 3020
};

struct CodecMgrData {
    HWND hParent;
    HWND hChkWic;
    HWND hChkMft;
    HWND hChkShell;
    HWND hChkNamespace;
    HWND hChkAlias;
    HWND hChkWmpAlias;
    HWND hChkOpenWith;
    HWND hChkPath;
    HWND hChkDShow;
    HWND hEditStatus;
    HFONT hFontTitle;
    HFONT hFontBody;
    HFONT hFontSmall;
    HBRUSH hBrBg;
    HBRUSH hBrEdit;
};

static void RefreshStatusUI(CodecMgrData* d, const std::wstring& extraNote = L"") {
    if (!d) return;
    SystemCodecStatus st = SystemCodecs::QueryStatus();

    SendMessageW(d->hChkWic,       BM_SETCHECK, st.wicInstalled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d->hChkMft,       BM_SETCHECK, st.mftInstalled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d->hChkShell,     BM_SETCHECK, st.shellThumbsInstalled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d->hChkNamespace, BM_SETCHECK, st.shellNamespaceInstalled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d->hChkAlias,     BM_SETCHECK, st.cliAliasInstalled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d->hChkWmpAlias,  BM_SETCHECK, st.wmpAliasInstalled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d->hChkOpenWith,  BM_SETCHECK, st.openWithMediaInstalled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d->hChkPath,      BM_SETCHECK, st.systemPathInstalled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(d->hChkDShow,     BM_SETCHECK, st.directShowLavInstalled ? BST_CHECKED : BST_UNCHECKED, 0);

    std::wstring info;
    info += L"Privilege: ";
    info += st.isAdmin ? L"Administrator (Direct Machine-Wide Install)\r\n"
                       : L"Standard User (Will prompt for UAC when applying HKLM codecs)\r\n";
    info += L"WIC="; info += st.wicInstalled ? L"[ON]" : L"[OFF]";
    info += L" | MF="; info += st.mftInstalled ? L"[ON]" : L"[OFF]";
    info += L" | Namespace="; info += st.shellNamespaceInstalled ? L"[ON]" : L"[OFF]";
    info += L" | Alias="; info += st.cliAliasInstalled ? L"[ON]" : L"[OFF]";
    info += L" | WMP->SP="; info += st.wmpAliasInstalled ? L"[ON]" : L"[OFF]";
    info += L" | OpenWith="; info += st.openWithMediaInstalled ? L"[ON]" : L"[OFF]";
    info += L" | PATH="; info += st.systemPathInstalled ? L"[ON]" : L"[OFF]";
    info += L" | DShow="; info += st.directShowLavInstalled ? L"[ON]" : L"[OFF]";
    if (!extraNote.empty()) {
        info += L"\r\n\r\n" + extraNote;
    }
    SetWindowTextW(d->hEditStatus, info.c_str());
}

static bool RunElevatedCodecCommand(HWND hwnd, const std::wstring& arg) {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = hwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = exePath;
    sei.lpParameters = arg.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) return false;
    WaitForSingleObject(sei.hProcess, 90000);
    DWORD exitCode = 1;
    GetExitCodeProcess(sei.hProcess, &exitCode);
    CloseHandle(sei.hProcess);
    return (exitCode == 0);
}

static LRESULT CALLBACK CodecMgrWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    CodecMgrData* d = (CodecMgrData*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        d = (CodecMgrData*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)d);

        HINSTANCE hInst = cs->hInstance;

        RECT rcP;
        GetWindowRect(d->hParent ? d->hParent : GetDesktopWindow(), &rcP);
        int dw = 690, dh = 772;
        int dx = rcP.left + ((rcP.right - rcP.left) - dw) / 2;
        int dy = rcP.top + ((rcP.bottom - rcP.top) - dh) / 2;
        SetWindowPos(hwnd, nullptr, dx, dy, dw, dh, SWP_NOZORDER);

        int y = 58;
        auto makeChk = [&](int id, const wchar_t* title, const wchar_t* desc) -> HWND {
            HWND hC = CreateWindowExW(0, L"BUTTON", title,
                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                22, y, 635, 21, hwnd, (HMENU)(INT_PTR)id, hInst, nullptr);
            SendMessageW(hC, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
            HWND hS = CreateWindowExW(0, L"STATIC", desc,
                WS_CHILD | WS_VISIBLE,
                42, y + 21, 615, 28, hwnd, nullptr, hInst, nullptr);
            SendMessageW(hS, WM_SETFONT, (WPARAM)d->hFontSmall, TRUE);
            y += 52;
            return hC;
        };

        d->hChkWic = makeChk(IDC_CM_CHK_WIC,
            L"WIC Everything: Decoder + Encoder + SVG/PDF/EPS + EXIF/XMP/ICC metadata (85+ Formats)",
            L"Decode + encode PNG/JPEG/BMP/GIF/TIFF/WebP/AVIF/HEIC/JXL/QOI/EXR/DPX/TGA + PSD/DDS/KTX2/XCF/DICOM && full Camera RAW. Metadata reader included.");

        d->hChkMft = makeChk(IDC_CM_CHK_MFT,
            L"Replace Media Foundation: Per-Codec + Generic Decoders, Encoders, Handlers (MFT)",
            L"MF apps open MKV/WebM/AVI/MOV/FLV/TS/OGG/RM/MXF/ASF + FLAC/APE/DSD... via Star byte-stream/scheme handlers; H264/HEVC/AV1/VP9 + AAC/Opus/FLAC encoders.");

        d->hChkShell = makeChk(IDC_CM_CHK_SHELL,
            L"Windows Explorer Thumbnails, Icons, Preview Pane && Context Menu (112+ Formats)",
            L"Generates live Explorer thumbnails, album-art icons, transparent RAW/VFX previews && interactive Preview Pane for all video, audio && image codecs.");

        d->hChkNamespace = makeChk(IDC_CM_CHK_NAMESPACE,
            L"Windows Explorer Shell Namespace ('StarPlayer' in This PC && Sidebar)",
            L"Mounts StarPlayer Media Library as a native Explorer virtual folder with Recent Media & Quick Actions.");

        d->hChkAlias = makeChk(IDC_CM_CHK_ALIAS,
            L"Command Alias: 'starplayer' (Win+R, CMD, PowerShell && Terminal)",
            L"Registers App Paths + WindowsApps alias so typing 'starplayer [file]' works from anywhere.");

        d->hChkWmpAlias = makeChk(IDC_CM_CHK_WMP_ALIAS,
            L"Replace Windows Media Player: Set 'wmplayer' Alias && Redirect wmplayer.exe",
            L"Maps 'wmplayer' (Win+R, CLI & IFEO redirect) to StarPlayer so legacy WMP shortcuts open StarPlayer (100% reversible).");

        d->hChkOpenWith = makeChk(IDC_CM_CHK_OPENWITH,
            L"Register as Media Player in Windows 'Open With' && Default Apps",
            L"Adds 'StarPlayer Media Player' to Windows Open With, Clients\\Media, and Default Video/Music Player settings.");

        d->hChkPath = makeChk(IDC_CM_CHK_PATH,
            L"Expose Shared FFmpeg Libraries to System PATH",
            L"Adds StarPlayer's FFmpeg shared DLL directory to Windows PATH & STARPLAYER_FFMPEG_DIR for external tools.");

        d->hChkDShow = makeChk(IDC_CM_CHK_DSHOW_LAV,
            L"DirectShow Legacy Filter Pack (LAV Splitter / Video / Audio)",
            L"Downloads & registers DirectShow .ax filters for legacy DirectShow apps (WMP Legacy, VirtualDub, GraphEdit).");

        // Status box
        d->hEditStatus = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
            22, y + 4, 635, 92, hwnd, (HMENU)(INT_PTR)IDC_CM_EDIT_STATUS, hInst, nullptr);
        SendMessageW(d->hEditStatus, WM_SETFONT, (WPARAM)d->hFontSmall, TRUE);

        int btnY = y + 106;
        HWND bApply = CreateWindowExW(0, L"BUTTON", L"Apply / Install Selected",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 22, btnY, 210, 32, hwnd, (HMENU)(INT_PTR)IDC_CM_BTN_APPLY, hInst, nullptr);
        HWND bTest  = CreateWindowExW(0, L"BUTTON", L"Test WIC Codec Live",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 244, btnY, 155, 32, hwnd, (HMENU)(INT_PTR)IDC_CM_BTN_TEST_WIC, hInst, nullptr);
        HWND bUnin  = CreateWindowExW(0, L"BUTTON", L"Uninstall All",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 411, btnY, 125, 32, hwnd, (HMENU)(INT_PTR)IDC_CM_BTN_UNINSTALL, hInst, nullptr);
        HWND bClose = CreateWindowExW(0, L"BUTTON", L"Close",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 548, btnY, 109, 32, hwnd, (HMENU)(INT_PTR)IDC_CM_BTN_CLOSE, hInst, nullptr);

        HWND bStarOnly = CreateWindowExW(0, L"BUTTON", L"Replace MF: Star Only (backup stock handlers)",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 22, btnY + 40, 300, 32, hwnd, (HMENU)(INT_PTR)IDC_CM_BTN_STAR_ONLY, hInst, nullptr);
        HWND bRestore = CreateWindowExW(0, L"BUTTON", L"Restore Stock Codecs",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 334, btnY + 40, 165, 32, hwnd, (HMENU)(INT_PTR)IDC_CM_BTN_RESTORE_STOCK, hInst, nullptr);
        HWND bTestMf = CreateWindowExW(0, L"BUTTON", L"Test MF Live",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 511, btnY + 40, 146, 32, hwnd, (HMENU)(INT_PTR)IDC_CM_BTN_TEST_MF, hInst, nullptr);
        SendMessageW(bStarOnly, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
        SendMessageW(bRestore, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
        SendMessageW(bTestMf, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
        SendMessageW(bApply, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
        SendMessageW(bTest,  WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
        SendMessageW(bUnin,  WM_SETFONT, (WPARAM)d->hFontBody, TRUE);
        SendMessageW(bClose, WM_SETFONT, (WPARAM)d->hFontBody, TRUE);

        RefreshStatusUI(d);
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (!d) return 0;

        if (id == IDC_CM_BTN_APPLY) {
            DWORD flags = CODEC_NONE;
            if (SendMessageW(d->hChkWic,       BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= CODEC_WIC;
            if (SendMessageW(d->hChkMft,       BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= CODEC_MFT;
            if (SendMessageW(d->hChkShell,     BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= CODEC_SHELL_THUMBS;
            if (SendMessageW(d->hChkNamespace, BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= CODEC_SHELL_NAMESPACE;
            if (SendMessageW(d->hChkAlias,     BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= CODEC_CLI_ALIAS;
            if (SendMessageW(d->hChkWmpAlias,  BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= CODEC_WMP_ALIAS;
            if (SendMessageW(d->hChkOpenWith,  BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= CODEC_OPEN_WITH_MEDIA;
            if (SendMessageW(d->hChkPath,      BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= CODEC_SYSTEM_PATH;
            if (SendMessageW(d->hChkDShow,     BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= CODEC_DIRECTSHOW_LAV;

            SetWindowTextW(d->hEditStatus, L"Applying Windows system integration & codecs... Please wait.");
            UpdateWindow(hwnd);

            if (SystemCodecs::IsProcessElevated()) {
                std::wstring summary;
                SystemCodecs::ApplySelection(flags, summary);
                RefreshStatusUI(d, summary);
            } else {
                wchar_t arg[64];
                swprintf_s(arg, L"--apply-codecs=%lu", (unsigned long)flags);
                bool ok = RunElevatedCodecCommand(hwnd, arg);
                RefreshStatusUI(d, ok ? L"Elevated system integration & codec setup completed!"
                                      : L"Elevation was cancelled or one or more items failed to register.");
            }
            return 0;
        }
        if (id == IDC_CM_BTN_UNINSTALL) {
            if (SystemCodecs::IsProcessElevated()) {
                std::wstring summary;
                SystemCodecs::UninstallAll(summary);
                RefreshStatusUI(d, summary);
            } else {
                bool ok = RunElevatedCodecCommand(hwnd, L"--uninstall-codecs");
                RefreshStatusUI(d, ok ? L"All StarPlayer system codecs & Shell Namespace removed."
                                      : L"Elevation was cancelled.");
            }
            return 0;
        }
        if (id == IDC_CM_BTN_TEST_WIC) {
            std::wstring report;
            SystemCodecs::TestWicCodecLive(report);
            RefreshStatusUI(d, report);
            return 0;
        }
        if (id == IDC_CM_BTN_STAR_ONLY) {
            if (MessageBoxW(hwnd, L"Star Only backs up then disables stock Media Foundation byte-stream/scheme handlers for formats StarPlayer claims, so MF apps use StarPlayer first. Stock decoder MFTs stay registered. System32 MF/WIC DLLs are never touched and DRM playback is not replaced. Continue?",
                            L"Replace Media Foundation — Star Only", MB_YESNO | MB_ICONWARNING) == IDYES) {
                if (SystemCodecs::IsProcessElevated()) {
                    std::wstring summary;
                    SystemCodecs::ApplyReplaceMode(SystemCodecs::ReplaceMode::StarOnly, summary);
                    RefreshStatusUI(d, summary);
                } else {
                    bool ok = RunElevatedCodecCommand(hwnd, L"--replace-mode=star-only");
                    RefreshStatusUI(d, ok ? L"Star Only mode applied (stock handlers backed up)." : L"Elevation was cancelled or registration failed.");
                }
            }
            return 0;
        }
        if (id == IDC_CM_BTN_RESTORE_STOCK) {
            if (SystemCodecs::IsProcessElevated()) {
                std::wstring summary;
                SystemCodecs::RestoreStockCodecs(summary);
                RefreshStatusUI(d, summary);
            } else {
                bool ok = RunElevatedCodecCommand(hwnd, L"--restore-stock-codecs");
                RefreshStatusUI(d, ok ? L"Stock MF handlers restored from backup." : L"Elevation was cancelled or no backup found.");
            }
            return 0;
        }
        if (id == IDC_CM_BTN_TEST_MF) {
            std::wstring report;
            SystemCodecs::TestMfLive(report);
            RefreshStatusUI(d, report);
            return 0;
        }
        if (id == IDC_CM_BTN_CLOSE || id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, d->hBrBg);

        RECT rcHdr = { 0, 0, rc.right, 46 };
        HBRUSH hHdr = CreateSolidBrush(RGB(14, 24, 44));
        FillRect(hdc, &rcHdr, hHdr);
        DeleteObject(hHdr);

        HPEN hLine = CreatePen(PS_SOLID, 1, RGB(0, 180, 240));
        HGDIOBJ oldP = SelectObject(hdc, hLine);
        MoveToEx(hdc, 0, 46, nullptr);
        LineTo(hdc, rc.right, 46);
        SelectObject(hdc, oldP);
        DeleteObject(hLine);

        HGDIOBJ oldF = SelectObject(hdc, d->hFontTitle);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 225, 255));
        RECT rcTitle = { 20, 0, rc.right - 20, 46 };
        DrawTextW(hdc, L"StarPlayer System Codecs, Shell Namespace, Alias & Open With", -1, &rcTitle, DT_SINGLELINE | DT_VCENTER);
        SelectObject(hdc, oldF);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdcS = (HDC)wParam;
        SetTextColor(hdcS, RGB(220, 228, 240));
        SetBkColor(hdcS, RGB(22, 24, 30));
        return (LRESULT)d->hBrBg;
    }

    case WM_CTLCOLOREDIT: {
        HDC hdcE = (HDC)wParam;
        SetTextColor(hdcE, RGB(140, 235, 255));
        SetBkColor(hdcE, RGB(14, 16, 22));
        return (LRESULT)d->hBrEdit;
    }

    case WM_DESTROY: {
        if (d) {
            if (d->hFontTitle) DeleteObject(d->hFontTitle);
            if (d->hFontBody)  DeleteObject(d->hFontBody);
            if (d->hFontSmall) DeleteObject(d->hFontSmall);
            if (d->hBrBg)      DeleteObject(d->hBrBg);
            if (d->hBrEdit)    DeleteObject(d->hBrEdit);
            delete d;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void CCodecManagerDialog::Show(HWND hParent) {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(hInst, SZ_CODEC_MGR_CLASS, &wc)) {
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = CodecMgrWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = CreateSolidBrush(RGB(22, 24, 30));
        wc.lpszClassName = SZ_CODEC_MGR_CLASS;
        RegisterClassExW(&wc);
    }

    CodecMgrData* d = new CodecMgrData();
    ZeroMemory(d, sizeof(*d));
    d->hParent = hParent;
    d->hFontTitle = CreateFontW(18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    d->hFontBody  = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    d->hFontSmall = CreateFontW(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    d->hBrBg   = CreateSolidBrush(RGB(22, 24, 30));
    d->hBrEdit = CreateSolidBrush(RGB(14, 16, 22));

    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        SZ_CODEC_MGR_CLASS,
        L"System Codecs, Shell Namespace & Open With — StarPlayer",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 690, 665,
        hParent, nullptr, hInst, d);

    if (hDlg) {
        if (hParent) EnableWindow(hParent, FALSE);
        MSG msg;
        while (IsWindow(hDlg) && GetMessageW(&msg, nullptr, 0, 0)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (hParent) {
            EnableWindow(hParent, TRUE);
            SetForegroundWindow(hParent);
        }
    }
}
