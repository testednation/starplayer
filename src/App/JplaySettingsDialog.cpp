// JplaySettingsDialog.cpp - JPLAY Audiophile Engine Control Panel & Registry Persistence
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <cstdio>
#include "JplaySettingsDialog.h"

#define IDC_JP_STATUS      2601
#define IDC_JP_ENGINE      2602
#define IDC_JP_DACLINK     2603
#define IDC_JP_RAMCAP      2604
#define IDC_JP_EXCLUSIVE   2605
#define IDC_JP_BITPERFECT  2606
#define IDC_JP_MEMPLAY     2607
#define IDC_JP_POLARITY    2608
#define IDC_JP_AFFINITY    2609
#define IDC_JP_LOCKRAM     2610
#define IDC_JP_TIMER       2611
#define IDC_JP_PRESET_PRO  2612
#define IDC_JP_PRESET_STD  2613
#define IDC_JP_HIBERNATE   2614
#define IDC_JP_APPLY       2615
#define IDC_JP_CANCEL      2616

namespace {

const int kDacLinkValues[] = { 10, 40, 100, 200, 350, 500, 700, 1000 };
const int kDacLinkCount = (int)(sizeof(kDacLinkValues) / sizeof(kDacLinkValues[0]));

const int kRamCapValues[] = { 128, 256, 512, 1024, 2048 };
const int kRamCapCount = (int)(sizeof(kRamCapValues) / sizeof(kRamCapValues[0]));

struct JplayDlgCtx {
    JplayConfig cfg;
    JplayTelemetry tel;
    JplayDialogResult result;
    HFONT hFont = nullptr;
    HFONT hBoldFont = nullptr;
    HFONT hMonoFont = nullptr;
};

int FindDacLinkIndex(int hz) {
    int bestIdx = 0;
    int bestDiff = 100000;
    for (int i = 0; i < kDacLinkCount; ++i) {
        int d = abs(kDacLinkValues[i] - hz);
        if (d < bestDiff) { bestDiff = d; bestIdx = i; }
    }
    return bestIdx;
}

int FindRamCapIndex(int mb) {
    int bestIdx = 2; // 512 MB
    int bestDiff = 100000;
    for (int i = 0; i < kRamCapCount; ++i) {
        int d = abs(kRamCapValues[i] - mb);
        if (d < bestDiff) { bestDiff = d; bestIdx = i; }
    }
    return bestIdx;
}

std::wstring BuildTelemetryText(const JplayTelemetry& t) {
    wchar_t buf[512];
    const wchar_t* outMode = t.exclusiveActive
        ? L"WASAPI Exclusive (Event-Driven)"
        : (t.eventDrivenActive ? L"WASAPI Shared (Event-Driven)" : L"WASAPI Shared (Standard)");
    const wchar_t* fmtType = t.outputIsFloat ? L"Float" : L"PCM";

    wchar_t ramStr[96];
    if (t.memoryPlaybackActive && t.ramTrackBytes > 0) {
        swprintf_s(ramStr, L"%.1f MB in RAM (%s, 0 Disk I/O)",
                   (double)t.ramTrackBytes / (1024.0 * 1024.0),
                   t.ramPinned ? L"Pinned" : L"Resident");
    } else {
        swprintf_s(ramStr, L"Streaming from Disk (%s)", t.ramPinned ? L"Ring Pinned" : L"Standard");
    }

    wchar_t coreStr[64];
    if (t.pinnedCoreIndex >= 0) {
        swprintf_s(coreStr, L"Core #%d | MMCSS: %s", t.pinnedCoreIndex, t.mmcssActive ? L"Pro Audio" : L"Off");
    } else {
        swprintf_s(coreStr, L"OS Auto | MMCSS: %s", t.mmcssActive ? L"Pro Audio" : L"Off");
    }

    swprintf_s(buf,
        L"Signal Path:  %s  |  Engine: %s\r\n"
        L"Output Format: %d Hz / %d-bit %s (%d ch)  |  Buffer: %.2f ms (DAC Link %d Hz)\r\n"
        L"Data Source:  %s\r\n"
        L"DSP Path:     %s  |  Polarity: %s  |  Thread: %s",
        outMode,
        CAudioRenderer::GetJplayEngineName(t.engine),
        t.outputSampleRate, t.outputBitDepth, fmtType, t.outputChannels,
        t.actualBufferMs, t.dacLinkHz,
        ramStr,
        t.bitPerfectActive ? L"BIT-PERFECT PURE DIRECT" : L"Standard DSP Active",
        t.polarityInverted ? L"Inverted (180\x00B0)" : L"Normal (0\x00B0)",
        coreStr);
    return buf;
}

void SyncControlsFromConfig(HWND hwnd, const JplayConfig& cfg) {
    SendMessageW(GetDlgItem(hwnd, IDC_JP_ENGINE), CB_SETCURSEL, (WPARAM)cfg.engine, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_JP_DACLINK), CB_SETCURSEL, (WPARAM)FindDacLinkIndex(cfg.dacLinkHz), 0);
    SendMessageW(GetDlgItem(hwnd, IDC_JP_RAMCAP), CB_SETCURSEL, (WPARAM)FindRamCapIndex(cfg.memoryCapMb), 0);
    SendMessageW(GetDlgItem(hwnd, IDC_JP_EXCLUSIVE), BM_SETCHECK, cfg.exclusiveMode ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_JP_BITPERFECT), BM_SETCHECK, cfg.bitPerfect ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_JP_MEMPLAY), BM_SETCHECK, cfg.memoryPlayback ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_JP_POLARITY), BM_SETCHECK, cfg.polarityInvert ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_JP_AFFINITY), BM_SETCHECK, cfg.pinCpuAffinity ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_JP_LOCKRAM), BM_SETCHECK, cfg.lockMemoryPages ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_JP_TIMER), BM_SETCHECK, cfg.ultraTimerRes ? BST_CHECKED : BST_UNCHECKED, 0);
}

JplayConfig ReadConfigFromControls(HWND hwnd) {
    JplayConfig cfg;
    int engSel = (int)SendMessageW(GetDlgItem(hwnd, IDC_JP_ENGINE), CB_GETCURSEL, 0, 0);
    if (engSel < 0 || engSel >= JPLAY_ENGINE_COUNT) engSel = 0;
    cfg.engine = (JplayEngineMode)engSel;

    int dacSel = (int)SendMessageW(GetDlgItem(hwnd, IDC_JP_DACLINK), CB_GETCURSEL, 0, 0);
    cfg.dacLinkHz = (dacSel >= 0 && dacSel < kDacLinkCount) ? kDacLinkValues[dacSel] : 10;

    int capSel = (int)SendMessageW(GetDlgItem(hwnd, IDC_JP_RAMCAP), CB_GETCURSEL, 0, 0);
    cfg.memoryCapMb = (capSel >= 0 && capSel < kRamCapCount) ? kRamCapValues[capSel] : 512;

    cfg.exclusiveMode   = (SendMessageW(GetDlgItem(hwnd, IDC_JP_EXCLUSIVE), BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.bitPerfect      = (SendMessageW(GetDlgItem(hwnd, IDC_JP_BITPERFECT), BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.memoryPlayback  = (SendMessageW(GetDlgItem(hwnd, IDC_JP_MEMPLAY), BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.polarityInvert  = (SendMessageW(GetDlgItem(hwnd, IDC_JP_POLARITY), BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.pinCpuAffinity  = (SendMessageW(GetDlgItem(hwnd, IDC_JP_AFFINITY), BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.lockMemoryPages = (SendMessageW(GetDlgItem(hwnd, IDC_JP_LOCKRAM), BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.ultraTimerRes   = (SendMessageW(GetDlgItem(hwnd, IDC_JP_TIMER), BM_GETCHECK, 0, 0) == BST_CHECKED);
    return cfg;
}

LRESULT CALLBACK JplayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    JplayDlgCtx* ctx = reinterpret_cast<JplayDlgCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    case WM_CREATE: {
        if (!ctx) return -1;
        ctx->hFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hBoldFont = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hMonoFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");

        auto setF = [&](HWND h, HFONT f) { if (h) SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE); };

        // Live Signal Path Telemetry Box
        HWND hGrpTel = CreateWindowExW(0, L"BUTTON", L"Live JPLAY Signal Path Telemetry",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 12, 10, 516, 94, hwnd, nullptr, nullptr, nullptr);
        setF(hGrpTel, ctx->hBoldFont);

        std::wstring telText = BuildTelemetryText(ctx->tel);
        HWND hStatus = CreateWindowExW(0, L"STATIC", telText.c_str(),
            WS_CHILD | WS_VISIBLE | SS_LEFT, 24, 30, 492, 68, hwnd, (HMENU)(UINT_PTR)IDC_JP_STATUS, nullptr, nullptr);
        setF(hStatus, ctx->hMonoFont);

        // Engine & DAC Link Group
        HWND hGrpEng = CreateWindowExW(0, L"BUTTON", L"Audiophile Transport Engine & Clock",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 12, 112, 516, 114, hwnd, nullptr, nullptr, nullptr);
        setF(hGrpEng, ctx->hBoldFont);

        HWND hL1 = CreateWindowExW(0, L"STATIC", L"Playback Engine:",
            WS_CHILD | WS_VISIBLE, 24, 137, 130, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hEng = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            160, 134, 354, 220, hwnd, (HMENU)(UINT_PTR)IDC_JP_ENGINE, nullptr, nullptr);
        const wchar_t* engines[] = {
            L"Standard (Default StarPlayer Smooth Engine)",
            L"Classic (Event-Driven WASAPI + MMCSS Pro Audio)",
            L"River (Low-Latency + RAM Ring + CPU Core Pinning)",
            L"Xtream (20s VirtualLock RAM Pre-Buffer + 0.5ms Timer)",
            L"ULTRAstream (Lowest-Jitter DAC Link Direct Feed)"
        };
        for (auto s : engines) SendMessageW(hEng, CB_ADDSTRING, 0, (LPARAM)s);

        HWND hL2 = CreateWindowExW(0, L"STATIC", L"DAC Link Frequency:",
            WS_CHILD | WS_VISIBLE, 24, 167, 130, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hDac = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            160, 164, 354, 220, hwnd, (HMENU)(UINT_PTR)IDC_JP_DACLINK, nullptr, nullptr);
        const wchar_t* dacItems[] = {
            L"10 Hz  (100 ms - Maximum Compatibility)",
            L"40 Hz  (25 ms - Balanced Low Latency)",
            L"100 Hz  (10 ms - Tight Sync)",
            L"200 Hz  (5.0 ms - High Precision)",
            L"350 Hz  (2.86 ms - Audiophile USB DAC)",
            L"500 Hz  (2.0 ms - Ultra-Low Latency)",
            L"700 Hz  (1.43 ms - JPLAY Sweet Spot)",
            L"1000 Hz (1.0 ms - Minimum Hardware Period)"
        };
        for (auto s : dacItems) SendMessageW(hDac, CB_ADDSTRING, 0, (LPARAM)s);

        HWND hL3 = CreateWindowExW(0, L"STATIC", L"RAM Pre-Load Cap:",
            WS_CHILD | WS_VISIBLE, 24, 196, 130, 20, hwnd, nullptr, nullptr, nullptr);
        HWND hCap = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            160, 193, 354, 200, hwnd, (HMENU)(UINT_PTR)IDC_JP_RAMCAP, nullptr, nullptr);
        const wchar_t* capItems[] = {
            L"128 MB max track size",
            L"256 MB max track size",
            L"512 MB max track size (Recommended)",
            L"1024 MB max track size (Hi-Res Albums / DSD)",
            L"2048 MB max track size (Maximum RAM Cache)"
        };
        for (auto s : capItems) SendMessageW(hCap, CB_ADDSTRING, 0, (LPARAM)s);

        setF(hL1, ctx->hFont); setF(hEng, ctx->hFont);
        setF(hL2, ctx->hFont); setF(hDac, ctx->hFont);
        setF(hL3, ctx->hFont); setF(hCap, ctx->hFont);

        // Purist Options Group
        HWND hGrpOpt = CreateWindowExW(0, L"BUTTON", L"Bit-Perfect, Memory Playback && OS Noise Reduction",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 12, 234, 516, 196, hwnd, nullptr, nullptr, nullptr);
        setF(hGrpOpt, ctx->hBoldFont);

        auto mkChk = [&](int id, const wchar_t* label, int y) {
            HWND h = CreateWindowExW(0, L"BUTTON", label,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                24, y, 492, 22, hwnd, (HMENU)(UINT_PTR)id, nullptr, nullptr);
            setF(h, ctx->hFont);
            return h;
        };

        mkChk(IDC_JP_EXCLUSIVE,  L"WASAPI Exclusive Mode (Bypass Windows Mixer, Lock Native DAC Sample Rate)", 256);
        mkChk(IDC_JP_BITPERFECT, L"Bit-Perfect Pure Direct Path (Bypass All EQ, DSP, Smoother, Limiter && WSOLA)", 280);
        mkChk(IDC_JP_MEMPLAY,    L"Memory Playback (Pre-Load Entire Track to RAM \x2014 Zero Disk I/O During Play)", 304);
        mkChk(IDC_JP_POLARITY,   L"Invert Absolute Polarity (180\x00B0 Phase Flip for Inverted Masters)", 328);
        mkChk(IDC_JP_AFFINITY,   L"Pin Audio Render Thread Off Core 0 (Dedicated CPU Core Affinity)", 352);
        mkChk(IDC_JP_LOCKRAM,    L"Lock Audio Ring && RAM Track in Physical Memory (VirtualLock, Zero Paging)", 376);
        mkChk(IDC_JP_TIMER,      L"Sub-Millisecond Kernel Clock (0.5 ms NtSetTimerResolution)", 400);

        // Action Buttons Row 1: Presets & Hibernate
        HWND hPro = CreateWindowExW(0, L"BUTTON", L"Purist Audiophile Preset",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            12, 440, 166, 28, hwnd, (HMENU)(UINT_PTR)IDC_JP_PRESET_PRO, nullptr, nullptr);
        HWND hStd = CreateWindowExW(0, L"BUTTON", L"Reset Standard",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            186, 440, 120, 28, hwnd, (HMENU)(UINT_PTR)IDC_JP_PRESET_STD, nullptr, nullptr);
        HWND hHib = CreateWindowExW(0, L"BUTTON", L"Enter JPLAY Hibernate Mode...",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            314, 440, 214, 28, hwnd, (HMENU)(UINT_PTR)IDC_JP_HIBERNATE, nullptr, nullptr);

        // Action Buttons Row 2: Apply / Cancel
        HWND hApply = CreateWindowExW(0, L"BUTTON", L"Apply && Save",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            326, 478, 104, 30, hwnd, (HMENU)(UINT_PTR)IDC_JP_APPLY, nullptr, nullptr);
        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            438, 478, 90, 30, hwnd, (HMENU)(UINT_PTR)IDC_JP_CANCEL, nullptr, nullptr);

        setF(hPro, ctx->hFont);
        setF(hStd, ctx->hFont);
        setF(hHib, ctx->hBoldFont);
        setF(hApply, ctx->hBoldFont);
        setF(hCancel, ctx->hFont);

        SyncControlsFromConfig(hwnd, ctx->cfg);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (!ctx) break;
        if (id == IDC_JP_PRESET_PRO) {
            JplayConfig pro;
            pro.engine = JPLAY_ENGINE_ULTRASTREAM;
            pro.exclusiveMode = true;
            pro.dacLinkHz = 700;
            pro.bitPerfect = true;
            pro.memoryPlayback = true;
            pro.memoryCapMb = 1024;
            pro.polarityInvert = false;
            pro.pinCpuAffinity = true;
            pro.lockMemoryPages = true;
            pro.ultraTimerRes = true;
            SyncControlsFromConfig(hwnd, pro);
            return 0;
        }
        if (id == IDC_JP_PRESET_STD) {
            JplayConfig stdCfg;
            SyncControlsFromConfig(hwnd, stdCfg);
            return 0;
        }
        if (id == IDC_JP_HIBERNATE) {
            ctx->result.config = ReadConfigFromControls(hwnd);
            ctx->result.applied = true;
            ctx->result.enterHibernate = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_JP_APPLY) {
            ctx->result.config = ReadConfigFromControls(hwnd);
            ctx->result.applied = true;
            ctx->result.enterHibernate = false;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_JP_CANCEL || id == IDCANCEL) {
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

} // namespace

/*static*/ JplayDialogResult CJplaySettingsDialog::Show(HWND hParent, const JplayConfig& currentCfg, const JplayTelemetry& telemetry) {
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerJplaySettings", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = JplayWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"StarPlayerJplaySettings";
        RegisterClassExW(&wc);
    }

    JplayDlgCtx ctx;
    ctx.cfg = currentCfg;
    ctx.tel = telemetry;
    ctx.result.config = currentCfg;

    const int W = 556;
    const int H = 558;
    int x = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerJplaySettings",
        L"JPLAY Audiophile Engine  \x2014  StarPlayer",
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

/*static*/ JplayConfig CJplaySettingsDialog::LoadFromRegistry() {
    JplayConfig cfg;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\JPLAY", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        auto readDw = [&](const wchar_t* name, DWORD defVal) -> DWORD {
            DWORD val = defVal, cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, name, nullptr, nullptr, (LPBYTE)&val, &cb) == ERROR_SUCCESS)
                return val;
            return defVal;
        };
        DWORD eng = readDw(L"Engine", 0);
        cfg.engine = (eng < (DWORD)JPLAY_ENGINE_COUNT) ? (JplayEngineMode)eng : JPLAY_ENGINE_STANDARD;
        cfg.exclusiveMode   = (readDw(L"ExclusiveMode", 0) != 0);
        cfg.dacLinkHz       = (int)readDw(L"DacLinkHz", 10);
        cfg.bitPerfect      = (readDw(L"BitPerfect", 0) != 0);
        cfg.memoryPlayback  = (readDw(L"MemoryPlayback", 0) != 0);
        cfg.memoryCapMb     = (int)readDw(L"MemoryCapMb", 512);
        cfg.polarityInvert  = (readDw(L"PolarityInvert", 0) != 0);
        cfg.pinCpuAffinity  = (readDw(L"PinCpuAffinity", 1) != 0);
        cfg.lockMemoryPages = (readDw(L"LockMemoryPages", 1) != 0);
        cfg.ultraTimerRes   = (readDw(L"UltraTimerRes", 1) != 0);
        cfg.upsampleFactor  = (int)readDw(L"UpsampleFactor", 1);
        RegCloseKey(hKey);
    }
    return cfg;
}

/*static*/ void CJplaySettingsDialog::SaveToRegistry(const JplayConfig& cfg) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\JPLAY", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        auto writeDw = [&](const wchar_t* name, DWORD val) {
            RegSetValueExW(hKey, name, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        };
        writeDw(L"Engine",          (DWORD)cfg.engine);
        writeDw(L"ExclusiveMode",   cfg.exclusiveMode ? 1 : 0);
        writeDw(L"DacLinkHz",       (DWORD)cfg.dacLinkHz);
        writeDw(L"BitPerfect",      cfg.bitPerfect ? 1 : 0);
        writeDw(L"MemoryPlayback",  cfg.memoryPlayback ? 1 : 0);
        writeDw(L"MemoryCapMb",     (DWORD)cfg.memoryCapMb);
        writeDw(L"PolarityInvert",  cfg.polarityInvert ? 1 : 0);
        writeDw(L"PinCpuAffinity",  cfg.pinCpuAffinity ? 1 : 0);
        writeDw(L"LockMemoryPages", cfg.lockMemoryPages ? 1 : 0);
        writeDw(L"UltraTimerRes",   cfg.ultraTimerRes ? 1 : 0);
        writeDw(L"UpsampleFactor",  (DWORD)cfg.upsampleFactor);
        RegCloseKey(hKey);
    }
}
