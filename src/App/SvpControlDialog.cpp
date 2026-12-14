// SvpControlDialog.cpp - SVP (SmoothVideo Project) Control Panel, Registry Persistence & SVPcode HFR Transcoder
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <cstdint>
#include <string>
#include <vector>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include "SvpControlDialog.h"
#include "RealDownloaderDialog.h"

#define IDC_SVP_STATUS      2701
#define IDC_SVP_ENABLE      2702
#define IDC_SVP_TARGETFPS   2703
#define IDC_SVP_PROFILE     2704
#define IDC_SVP_MASKING     2705
#define IDC_SVP_BLACKBARS   2706
#define IDC_SVP_OUTERLIGHT  2707
#define IDC_SVP_LIGHTINT    2708
#define IDC_SVP_DEMO        2709
#define IDC_SVP_VECTORS     2710
#define IDC_SVP_PRESET_CIN  2711
#define IDC_SVP_PRESET_ANI  2712
#define IDC_SVP_PRESET_DEF  2713
#define IDC_SVP_SVPCODE_60  2714
#define IDC_SVP_SVPCODE_120 2715
#define IDC_SVP_APPLY       2716
#define IDC_SVP_CANCEL      2717

namespace {

const int kLightIntensities[] = { 30, 50, 70, 85, 100 };
const int kLightIntensityCount = (int)(sizeof(kLightIntensities) / sizeof(kLightIntensities[0]));

int FindIntensityIdx(int val) {
    int best = 2; // 70%
    int bestDiff = 1000;
    for (int i = 0; i < kLightIntensityCount; ++i) {
        int d = abs(kLightIntensities[i] - val);
        if (d < bestDiff) { bestDiff = d; best = i; }
    }
    return best;
}

struct SvpDlgCtx {
    SvpConfig cfg;
    SvpTelemetry tel;
    bool hasMedia = false;
    SvpDialogResult result;
    HFONT hFont = nullptr;
    HFONT hBoldFont = nullptr;
    HFONT hMonoFont = nullptr;
};

std::wstring BuildSvpTelemetryText(const SvpTelemetry& t) {
    wchar_t buf[512];
    const wchar_t* stateStr = t.active ? L"ACTIVE (Real-Time Optical Flow MEMC)" : L"STANDBY (Off)";
    const wchar_t* sceneStr = t.sceneCutDetected ? L"Scene-Cut Guard" : L"Motion Tracking";
    wchar_t bbStr[96];
    if (t.cropTop > 0 || t.cropBottom > 0 || t.cropLeft > 0 || t.cropRight > 0) {
        swprintf_s(bbStr, L"T:%d B:%d L:%d R:%d px", t.cropTop, t.cropBottom, t.cropLeft, t.cropRight);
    } else {
        swprintf_s(bbStr, L"None detected");
    }

    swprintf_s(buf,
        L"SVP Engine:   %s  |  Monitor: %d Hz\r\n"
        L"Frame Rate:   %.2f fps  ->  %.1f fps  |  Profile: %s\r\n"
        L"Motion Flow:  %.1f px avg  (%s)\r\n"
        L"Black Bars:   %s  |  SVPlight: %s",
        stateStr, t.screenRefreshHz,
        t.sourceFps, t.targetFps, CVideoRenderer::GetSvpProfileName(t.effectiveProfile),
        t.avgMotionPx, sceneStr,
        bbStr, t.outerLightActive ? L"Active Ambient Glow" : L"Off");
    return buf;
}

void SyncSvpControls(HWND hwnd, const SvpConfig& cfg) {
    SendMessageW(GetDlgItem(hwnd, IDC_SVP_ENABLE), BM_SETCHECK, cfg.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_SVP_TARGETFPS), CB_SETCURSEL, (WPARAM)cfg.targetFpsMode, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_SVP_PROFILE), CB_SETCURSEL, (WPARAM)cfg.profile, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_SVP_MASKING), CB_SETCURSEL, (WPARAM)cfg.artifactMask, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_SVP_BLACKBARS), CB_SETCURSEL, (WPARAM)cfg.blackBarsMode, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_SVP_OUTERLIGHT), CB_SETCURSEL, (WPARAM)cfg.outerLightMode, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_SVP_LIGHTINT), CB_SETCURSEL, (WPARAM)FindIntensityIdx(cfg.outerLightIntensity), 0);
    SendMessageW(GetDlgItem(hwnd, IDC_SVP_DEMO), BM_SETCHECK, cfg.demoSplit ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_SVP_VECTORS), BM_SETCHECK, cfg.showVectors ? BST_CHECKED : BST_UNCHECKED, 0);
}

SvpConfig ReadSvpControls(HWND hwnd) {
    SvpConfig cfg;
    cfg.enabled = (SendMessageW(GetDlgItem(hwnd, IDC_SVP_ENABLE), BM_GETCHECK, 0, 0) == BST_CHECKED);

    int tf = (int)SendMessageW(GetDlgItem(hwnd, IDC_SVP_TARGETFPS), CB_GETCURSEL, 0, 0);
    if (tf < 0 || tf >= SVP_FPS_COUNT) tf = SVP_FPS_SCREEN_REFRESH;
    cfg.targetFpsMode = (SvpTargetFpsMode)tf;

    int pr = (int)SendMessageW(GetDlgItem(hwnd, IDC_SVP_PROFILE), CB_GETCURSEL, 0, 0);
    if (pr < 0 || pr >= SVP_PROFILE_COUNT) pr = SVP_PROFILE_AUTO;
    cfg.profile = (SvpProfileMode)pr;

    int mk = (int)SendMessageW(GetDlgItem(hwnd, IDC_SVP_MASKING), CB_GETCURSEL, 0, 0);
    if (mk < 0 || mk >= SVP_MASK_COUNT) mk = SVP_MASK_NORMAL;
    cfg.artifactMask = (SvpArtifactMask)mk;

    int bb = (int)SendMessageW(GetDlgItem(hwnd, IDC_SVP_BLACKBARS), CB_GETCURSEL, 0, 0);
    if (bb < 0 || bb >= SVP_BB_COUNT) bb = SVP_BB_OFF;
    cfg.blackBarsMode = (SvpBlackBarsMode)bb;

    int ol = (int)SendMessageW(GetDlgItem(hwnd, IDC_SVP_OUTERLIGHT), CB_GETCURSEL, 0, 0);
    if (ol < 0 || ol >= SVP_LIGHT_COUNT) ol = SVP_LIGHT_OFF;
    cfg.outerLightMode = (SvpOuterLightMode)ol;

    int li = (int)SendMessageW(GetDlgItem(hwnd, IDC_SVP_LIGHTINT), CB_GETCURSEL, 0, 0);
    if (li < 0 || li >= kLightIntensityCount) li = 2;
    cfg.outerLightIntensity = kLightIntensities[li];

    cfg.demoSplit = (SendMessageW(GetDlgItem(hwnd, IDC_SVP_DEMO), BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.showVectors = (SendMessageW(GetDlgItem(hwnd, IDC_SVP_VECTORS), BM_GETCHECK, 0, 0) == BST_CHECKED);
    return cfg;
}

LRESULT CALLBACK SvpWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SvpDlgCtx* ctx = (SvpDlgCtx*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (SvpDlgCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ctx);

        ctx->hFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hBoldFont = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hMonoFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");

        auto setF = [&](HWND h, HFONT f) { if (h) SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE); };

        // Live SVP Telemetry Group
        HWND hGrpTel = CreateWindowExW(0, L"BUTTON", L"Live SVP SmoothVideo Telemetry",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 14, 10, 520, 96, hwnd, nullptr, nullptr, nullptr);
        setF(hGrpTel, ctx->hBoldFont);

        std::wstring telText = BuildSvpTelemetryText(ctx->tel);
        HWND hTel = CreateWindowExW(0, L"EDIT", telText.c_str(),
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_BORDER,
            24, 30, 500, 68, hwnd, (HMENU)(UINT_PTR)IDC_SVP_STATUS, nullptr, nullptr);
        setF(hTel, ctx->hMonoFont);

        // Motion Interpolation Group
        HWND hGrpMemc = CreateWindowExW(0, L"BUTTON", L"Frame Rate Conversion (Optical Flow MEMC)",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 14, 114, 520, 148, hwnd, nullptr, nullptr, nullptr);
        setF(hGrpMemc, ctx->hBoldFont);

        HWND hEn = CreateWindowExW(0, L"BUTTON", L"Enable SVP Real-Time Motion Interpolation (60 / 120 / 144+ fps)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            26, 134, 490, 22, hwnd, (HMENU)(UINT_PTR)IDC_SVP_ENABLE, nullptr, nullptr);
        setF(hEn, ctx->hBoldFont);

        auto addLabelCombo = [&](const wchar_t* label, int y, int id, int comboW = 285) -> HWND {
            HWND hL = CreateWindowExW(0, L"STATIC", label, WS_CHILD | WS_VISIBLE,
                26, y + 3, 200, 20, hwnd, nullptr, nullptr, nullptr);
            setF(hL, ctx->hFont);
            HWND hC = CreateWindowExW(0, L"COMBOBOX", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                232, y, comboW, 180, hwnd, (HMENU)(UINT_PTR)id, nullptr, nullptr);
            setF(hC, ctx->hFont);
            return hC;
        };

        HWND hCbFps = addLabelCombo(L"Target Frame Rate:", 164, IDC_SVP_TARGETFPS);
        for (int i = 0; i < SVP_FPS_COUNT; ++i)
            SendMessageW(hCbFps, CB_ADDSTRING, 0, (LPARAM)CVideoRenderer::GetSvpTargetFpsName((SvpTargetFpsMode)i));

        HWND hCbProf = addLabelCombo(L"Video Profile:", 196, IDC_SVP_PROFILE);
        for (int i = 0; i < SVP_PROFILE_COUNT; ++i)
            SendMessageW(hCbProf, CB_ADDSTRING, 0, (LPARAM)CVideoRenderer::GetSvpProfileName((SvpProfileMode)i));

        HWND hCbMask = addLabelCombo(L"Artifact Masking:", 228, IDC_SVP_MASKING);
        for (int i = 0; i < SVP_MASK_COUNT; ++i)
            SendMessageW(hCbMask, CB_ADDSTRING, 0, (LPARAM)CVideoRenderer::GetSvpMaskName((SvpArtifactMask)i));

        // Black Bars & SVPlight Group
        HWND hGrpLight = CreateWindowExW(0, L"BUTTON", L"Black Bars Auto-Crop, SVPlight Ambient Lighting && Demo",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 14, 270, 520, 152, hwnd, nullptr, nullptr, nullptr);
        setF(hGrpLight, ctx->hBoldFont);

        HWND hCbBB = addLabelCombo(L"Black Bars Detection:", 292, IDC_SVP_BLACKBARS);
        for (int i = 0; i < SVP_BB_COUNT; ++i)
            SendMessageW(hCbBB, CB_ADDSTRING, 0, (LPARAM)CVideoRenderer::GetSvpBlackBarsName((SvpBlackBarsMode)i));

        HWND hCbOL = addLabelCombo(L"SVPlight Outer Lighting:", 324, IDC_SVP_OUTERLIGHT);
        for (int i = 0; i < SVP_LIGHT_COUNT; ++i)
            SendMessageW(hCbOL, CB_ADDSTRING, 0, (LPARAM)CVideoRenderer::GetSvpOuterLightName((SvpOuterLightMode)i));

        HWND hCbInt = addLabelCombo(L"SVPlight Glow Intensity:", 356, IDC_SVP_LIGHTINT, 130);
        for (int i = 0; i < kLightIntensityCount; ++i) {
            wchar_t s[16];
            swprintf_s(s, L"%d%%", kLightIntensities[i]);
            SendMessageW(hCbInt, CB_ADDSTRING, 0, (LPARAM)s);
        }

        HWND hDemo = CreateWindowExW(0, L"BUTTON", L"Demo Mode Split-Screen (Original | SVP)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            26, 390, 260, 22, hwnd, (HMENU)(UINT_PTR)IDC_SVP_DEMO, nullptr, nullptr);
        HWND hVec = CreateWindowExW(0, L"BUTTON", L"Show Optical Flow Motion Vectors",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            296, 390, 230, 22, hwnd, (HMENU)(UINT_PTR)IDC_SVP_VECTORS, nullptr, nullptr);
        setF(hDemo, ctx->hFont);
        setF(hVec, ctx->hFont);

        // Quick Presets + SVPcode Row
        HWND hCin = CreateWindowExW(0, L"BUTTON", L"Cinema 60fps",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            14, 432, 102, 28, hwnd, (HMENU)(UINT_PTR)IDC_SVP_PRESET_CIN, nullptr, nullptr);
        HWND hAni = CreateWindowExW(0, L"BUTTON", L"Anime Smooth",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            122, 432, 102, 28, hwnd, (HMENU)(UINT_PTR)IDC_SVP_PRESET_ANI, nullptr, nullptr);
        HWND hDef = CreateWindowExW(0, L"BUTTON", L"Reset",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            230, 432, 64, 28, hwnd, (HMENU)(UINT_PTR)IDC_SVP_PRESET_DEF, nullptr, nullptr);

        HWND hCode60 = CreateWindowExW(0, L"BUTTON", L"SVPcode 60fps...",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            304, 432, 112, 28, hwnd, (HMENU)(UINT_PTR)IDC_SVP_SVPCODE_60, nullptr, nullptr);
        HWND hCode120 = CreateWindowExW(0, L"BUTTON", L"SVPcode 120fps...",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            420, 432, 114, 28, hwnd, (HMENU)(UINT_PTR)IDC_SVP_SVPCODE_120, nullptr, nullptr);
        if (!ctx->hasMedia) {
            EnableWindow(hCode60, FALSE);
            EnableWindow(hCode120, FALSE);
        }

        // Apply / Cancel Row
        HWND hApply = CreateWindowExW(0, L"BUTTON", L"Apply && Save",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            330, 470, 106, 30, hwnd, (HMENU)(UINT_PTR)IDC_SVP_APPLY, nullptr, nullptr);
        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            444, 470, 90, 30, hwnd, (HMENU)(UINT_PTR)IDC_SVP_CANCEL, nullptr, nullptr);

        setF(hCin, ctx->hFont);
        setF(hAni, ctx->hFont);
        setF(hDef, ctx->hFont);
        setF(hCode60, ctx->hBoldFont);
        setF(hCode120, ctx->hFont);
        setF(hApply, ctx->hBoldFont);
        setF(hCancel, ctx->hFont);

        SyncSvpControls(hwnd, ctx->cfg);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (!ctx) break;
        if (id == IDC_SVP_PRESET_CIN) {
            SvpConfig c;
            c.enabled = true;
            c.targetFpsMode = SVP_FPS_SCREEN_REFRESH;
            c.profile = SVP_PROFILE_CINEMA;
            c.artifactMask = SVP_MASK_NORMAL;
            c.blackBarsMode = SVP_BB_DETECT_ONLY;
            c.outerLightMode = SVP_LIGHT_BLACKBARS;
            c.outerLightIntensity = 70;
            SyncSvpControls(hwnd, c);
            return 0;
        }
        if (id == IDC_SVP_PRESET_ANI) {
            SvpConfig c;
            c.enabled = true;
            c.targetFpsMode = SVP_FPS_60;
            c.profile = SVP_PROFILE_ANIME;
            c.artifactMask = SVP_MASK_STRONG;
            c.blackBarsMode = SVP_BB_OFF;
            c.outerLightMode = SVP_LIGHT_AMBIENT_4SIDE;
            c.outerLightIntensity = 50;
            SyncSvpControls(hwnd, c);
            return 0;
        }
        if (id == IDC_SVP_PRESET_DEF) {
            SvpConfig c;
            SyncSvpControls(hwnd, c);
            return 0;
        }
        if (id == IDC_SVP_SVPCODE_60 || id == IDC_SVP_SVPCODE_120) {
            ctx->result.config = ReadSvpControls(hwnd);
            ctx->result.applied = true;
            ctx->result.launchSvpCode = true;
            ctx->result.svpCodeTargetFps = (id == IDC_SVP_SVPCODE_120) ? 120 : 60;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_SVP_APPLY) {
            ctx->result.config = ReadSvpControls(hwnd);
            ctx->result.applied = true;
            ctx->result.launchSvpCode = false;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_SVP_CANCEL || id == IDCANCEL) {
            ctx->result.applied = false;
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
        if (ctx) {
            if (ctx->hFont) DeleteObject(ctx->hFont);
            if (ctx->hBoldFont) DeleteObject(ctx->hBoldFont);
            if (ctx->hMonoFont) DeleteObject(ctx->hMonoFont);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool RunFfmpegSilent(const std::wstring& cmdLine, DWORD& exitCode) {
    exitCode = 1;
    std::vector<wchar_t> buf(cmdLine.begin(), cmdLine.end());
    buf.push_back(L'\0');

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (exitCode == 0);
}

} // namespace

/*static*/ SvpDialogResult CSvpControlDialog::Show(HWND hParent, const SvpConfig& currentCfg, const SvpTelemetry& telemetry, bool hasActiveMedia) {
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerSvpControl", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SvpWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"StarPlayerSvpControl";
        RegisterClassExW(&wc);
    }

    SvpDlgCtx ctx;
    ctx.cfg = currentCfg;
    ctx.tel = telemetry;
    ctx.hasMedia = hasActiveMedia;
    ctx.result.config = currentCfg;

    const int W = 560;
    const int H = 550;
    int x = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerSvpControl",
        L"SVP SmoothVideo Project Control Panel  \x2014  StarPlayer",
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

/*static*/ SvpConfig CSvpControlDialog::LoadFromRegistry() {
    SvpConfig cfg;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\SVP", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        auto readDw = [&](const wchar_t* name, DWORD defVal) -> DWORD {
            DWORD val = defVal, cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, name, nullptr, nullptr, (LPBYTE)&val, &cb) == ERROR_SUCCESS)
                return val;
            return defVal;
        };
        cfg.enabled = (readDw(L"Enabled", 0) != 0);
        DWORD tf = readDw(L"TargetFpsMode", (DWORD)SVP_FPS_SCREEN_REFRESH);
        cfg.targetFpsMode = (tf < (DWORD)SVP_FPS_COUNT) ? (SvpTargetFpsMode)tf : SVP_FPS_SCREEN_REFRESH;
        DWORD pr = readDw(L"Profile", (DWORD)SVP_PROFILE_AUTO);
        cfg.profile = (pr < (DWORD)SVP_PROFILE_COUNT) ? (SvpProfileMode)pr : SVP_PROFILE_AUTO;
        DWORD mk = readDw(L"ArtifactMask", (DWORD)SVP_MASK_NORMAL);
        cfg.artifactMask = (mk < (DWORD)SVP_MASK_COUNT) ? (SvpArtifactMask)mk : SVP_MASK_NORMAL;
        DWORD bb = readDw(L"BlackBarsMode", (DWORD)SVP_BB_OFF);
        cfg.blackBarsMode = (bb < (DWORD)SVP_BB_COUNT) ? (SvpBlackBarsMode)bb : SVP_BB_OFF;
        DWORD ol = readDw(L"OuterLightMode", (DWORD)SVP_LIGHT_OFF);
        cfg.outerLightMode = (ol < (DWORD)SVP_LIGHT_COUNT) ? (SvpOuterLightMode)ol : SVP_LIGHT_OFF;
        cfg.outerLightIntensity = (int)readDw(L"OuterLightIntensity", 70);
        cfg.demoSplit = (readDw(L"DemoSplit", 0) != 0);
        cfg.showVectors = (readDw(L"ShowVectors", 0) != 0);
        RegCloseKey(hKey);
    }
    return cfg;
}

/*static*/ void CSvpControlDialog::SaveToRegistry(const SvpConfig& cfg) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\SVP", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        auto writeDw = [&](const wchar_t* name, DWORD val) {
            RegSetValueExW(hKey, name, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        };
        writeDw(L"Enabled",             cfg.enabled ? 1 : 0);
        writeDw(L"TargetFpsMode",       (DWORD)cfg.targetFpsMode);
        writeDw(L"Profile",             (DWORD)cfg.profile);
        writeDw(L"ArtifactMask",        (DWORD)cfg.artifactMask);
        writeDw(L"BlackBarsMode",       (DWORD)cfg.blackBarsMode);
        writeDw(L"OuterLightMode",      (DWORD)cfg.outerLightMode);
        writeDw(L"OuterLightIntensity", (DWORD)cfg.outerLightIntensity);
        writeDw(L"DemoSplit",           cfg.demoSplit ? 1 : 0);
        writeDw(L"ShowVectors",         cfg.showVectors ? 1 : 0);
        RegCloseKey(hKey);
    }
}

/*static*/ bool CSvpControlDialog::LaunchSvpCodeTranscode(
    HWND hNotifyWnd, const std::wstring& srcPath, int targetFps,
    std::wstring& outDestPath, std::wstring& outErr)
{
    if (srcPath.empty()) {
        outErr = L"No active media file to transcode with SVPcode.";
        return false;
    }
    if (targetFps < 30 || targetFps > 240) targetFps = 60;

    std::wstring ffmpeg = CRealDownloaderDialog::FindFFmpegExe();
    if (ffmpeg.empty()) {
        outErr = L"ffmpeg.exe was not found. Install or place ffmpeg.exe next to StarPlayer.exe.";
        return false;
    }

    size_t dot = srcPath.rfind(L'.');
    std::wstring base = (dot != std::wstring::npos) ? srcPath.substr(0, dot) : srcPath;
    wchar_t suggested[MAX_PATH] = {};
    swprintf_s(suggested, L"%s_SVP_%dfps.mp4", base.c_str(), targetFps);

    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hNotifyWnd;
    ofn.lpstrFilter = L"MP4 High-Frame-Rate Video (*.mp4)\0*.mp4\0MKV Video (*.mkv)\0*.mkv\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = suggested;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = (targetFps >= 120)
        ? L"SVPcode: Save 120 fps Optical-Flow Video As..."
        : L"SVPcode: Save 60 fps Optical-Flow Video As...";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrDefExt = L"mp4";
    if (!GetSaveFileNameW(&ofn)) {
        return false; // User cancelled
    }
    outDestPath = suggested;

    std::wstring srcCopy = srcPath;
    std::wstring dstCopy = outDestPath;
    std::thread([hNotifyWnd, ffmpeg, srcCopy, dstCopy, targetFps]() {
        wchar_t vf[160];
        swprintf_s(vf, L"minterpolate=fps=%d:mi_mode=mci:mc_mode=aobmc:me_mode=bidir:vsbmc=1", targetFps);

        std::wstring cmdX264 = L"\"" + ffmpeg + L"\" -y -i \"" + srcCopy + L"\" -vf \"" + vf +
            L"\" -c:v libx264 -preset veryfast -crf 18 -pix_fmt yuv420p -c:a copy -movflags +faststart \"" + dstCopy + L"\"";
        DWORD code = 1;
        bool ok = RunFfmpegSilent(cmdX264, code);
        if (!ok) {
            // Fallback encoder if bundled ffmpeg was built without libx264
            std::wstring cmdMpeg4 = L"\"" + ffmpeg + L"\" -y -i \"" + srcCopy + L"\" -vf \"" + vf +
                L"\" -c:v mpeg4 -q:v 3 -c:a copy -movflags +faststart \"" + dstCopy + L"\"";
            ok = RunFfmpegSilent(cmdMpeg4, code);
        }
        if (hNotifyWnd && IsWindow(hNotifyWnd)) {
            PostMessageW(hNotifyWnd, WM_SVPCODE_DONE, ok ? 1 : 0, (LPARAM)(new std::wstring(dstCopy)));
        }
    }).detach();

    return true;
}
