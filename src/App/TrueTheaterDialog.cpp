// TrueTheaterDialog.cpp - CyberLink PowerDVD TrueTheater Video & Audio Suite Control Center
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <cstdint>
#include <string>
#include <cstdio>
#include <cstdlib>
#include "TrueTheaterDialog.h"

#define IDC_TT_MASTER     2801
#define IDC_TT_HDR        2802
#define IDC_TT_COLOR      2803
#define IDC_TT_COLOR_STR  2804
#define IDC_TT_LIGHT      2805
#define IDC_TT_LIGHT_STR  2806
#define IDC_TT_HD         2807
#define IDC_TT_HD_STR     2808
#define IDC_TT_DENOISE    2809
#define IDC_TT_SPLIT      2810
#define IDC_TT_AUDIO_ENV  2811
#define IDC_TT_BASS       2812
#define IDC_TT_VOCAL      2813
#define IDC_TT_SURROUND   2814
#define IDC_TT_PRESET_CIN 2815
#define IDC_TT_PRESET_VIV 2816
#define IDC_TT_PRESET_OFF 2817
#define IDC_TT_APPLY      2818
#define IDC_TT_CANCEL     2819

namespace {

const int kStrengths[] = { 20, 40, 55, 75, 100 };
const int kStrengthCount = (int)(sizeof(kStrengths) / sizeof(kStrengths[0]));

int FindStrIdx(int v) {
    int best = 2, diff = 1000;
    for (int i = 0; i < kStrengthCount; ++i) {
        int d = abs(kStrengths[i] - v);
        if (d < diff) { diff = d; best = i; }
    }
    return best;
}

struct TtDlgCtx {
    TrueTheaterFullConfig cfg;
    TrueTheaterDialogResult res;
    HFONT hFont = nullptr;
    HFONT hBoldFont = nullptr;
};

void SyncControls(HWND hwnd, const TrueTheaterFullConfig& c) {
    SendMessageW(GetDlgItem(hwnd, IDC_TT_MASTER), BM_SETCHECK, c.video.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_HDR), BM_SETCHECK, c.video.hdrEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_COLOR), BM_SETCHECK, c.video.colorEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_COLOR_STR), CB_SETCURSEL, (WPARAM)FindStrIdx(c.video.colorStrength), 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_LIGHT), BM_SETCHECK, c.video.lightingEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_LIGHT_STR), CB_SETCURSEL, (WPARAM)FindStrIdx(c.video.lightingStrength), 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_HD), BM_SETCHECK, c.video.hdEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_HD_STR), CB_SETCURSEL, (WPARAM)FindStrIdx(c.video.hdStrength), 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_DENOISE), BM_SETCHECK, c.video.denoiseEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_SPLIT), BM_SETCHECK, c.video.splitCompare ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_AUDIO_ENV), CB_SETCURSEL, (WPARAM)c.audioEnv, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_BASS), BM_SETCHECK, c.bassBoost ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_VOCAL), BM_SETCHECK, c.vocalClarifier ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_TT_SURROUND), BM_SETCHECK, c.virtualSurround ? BST_CHECKED : BST_UNCHECKED, 0);
}

TrueTheaterFullConfig ReadControls(HWND hwnd) {
    TrueTheaterFullConfig c;
    c.video.enabled = (SendMessageW(GetDlgItem(hwnd, IDC_TT_MASTER), BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.video.hdrEnabled = (SendMessageW(GetDlgItem(hwnd, IDC_TT_HDR), BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.video.colorEnabled = (SendMessageW(GetDlgItem(hwnd, IDC_TT_COLOR), BM_GETCHECK, 0, 0) == BST_CHECKED);
    int cs = (int)SendMessageW(GetDlgItem(hwnd, IDC_TT_COLOR_STR), CB_GETCURSEL, 0, 0);
    c.video.colorStrength = (cs >= 0 && cs < kStrengthCount) ? kStrengths[cs] : 55;
    c.video.lightingEnabled = (SendMessageW(GetDlgItem(hwnd, IDC_TT_LIGHT), BM_GETCHECK, 0, 0) == BST_CHECKED);
    int ls = (int)SendMessageW(GetDlgItem(hwnd, IDC_TT_LIGHT_STR), CB_GETCURSEL, 0, 0);
    c.video.lightingStrength = (ls >= 0 && ls < kStrengthCount) ? kStrengths[ls] : 55;
    c.video.hdEnabled = (SendMessageW(GetDlgItem(hwnd, IDC_TT_HD), BM_GETCHECK, 0, 0) == BST_CHECKED);
    int hs = (int)SendMessageW(GetDlgItem(hwnd, IDC_TT_HD_STR), CB_GETCURSEL, 0, 0);
    c.video.hdStrength = (hs >= 0 && hs < kStrengthCount) ? kStrengths[hs] : 50;
    c.video.denoiseEnabled = (SendMessageW(GetDlgItem(hwnd, IDC_TT_DENOISE), BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.video.splitCompare = (SendMessageW(GetDlgItem(hwnd, IDC_TT_SPLIT), BM_GETCHECK, 0, 0) == BST_CHECKED);

    int env = (int)SendMessageW(GetDlgItem(hwnd, IDC_TT_AUDIO_ENV), CB_GETCURSEL, 0, 0);
    if (env < 0 || env >= TT_ENV_COUNT) env = 0;
    c.audioEnv = (TrueTheaterAudioEnv)env;
    c.bassBoost = (SendMessageW(GetDlgItem(hwnd, IDC_TT_BASS), BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.vocalClarifier = (SendMessageW(GetDlgItem(hwnd, IDC_TT_VOCAL), BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.virtualSurround = (SendMessageW(GetDlgItem(hwnd, IDC_TT_SURROUND), BM_GETCHECK, 0, 0) == BST_CHECKED);
    return c;
}

LRESULT CALLBACK TtWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TtDlgCtx* ctx = (TtDlgCtx*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (TtDlgCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ctx);

        ctx->hFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hBoldFont = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        auto setF = [&](HWND h, HFONT f) { if (h) SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE); };

        HWND hGrpV = CreateWindowExW(0, L"BUTTON", L"CyberLink PowerDVD TrueTheater Video Enhancements",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 14, 12, 496, 226, hwnd, nullptr, nullptr, nullptr);
        setF(hGrpV, ctx->hBoldFont);

        HWND hM = CreateWindowExW(0, L"BUTTON", L"Enable TrueTheater Real-Time Video Engine (Master Switch)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 34, 460, 22, hwnd, (HMENU)(UINT_PTR)IDC_TT_MASTER, nullptr, nullptr);
        setF(hM, ctx->hBoldFont);

        HWND hHdr = CreateWindowExW(0, L"BUTTON", L"TrueTheater HDR (SDR-to-HDR Luminance Expansion && BT.2020 Vivid Gamut)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 62, 470, 22, hwnd, (HMENU)(UINT_PTR)IDC_TT_HDR, nullptr, nullptr);
        setF(hHdr, ctx->hFont);

        auto addCheckCombo = [&](const wchar_t* label, int y, int idChk, int idCb) {
            HWND hC = CreateWindowExW(0, L"BUTTON", label,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, y, 340, 22, hwnd, (HMENU)(UINT_PTR)idChk, nullptr, nullptr);
            setF(hC, ctx->hFont);
            HWND hCb = CreateWindowExW(0, L"COMBOBOX", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, 380, y - 2, 114, 140, hwnd, (HMENU)(UINT_PTR)idCb, nullptr, nullptr);
            setF(hCb, ctx->hFont);
            for (int i = 0; i < kStrengthCount; ++i) {
                wchar_t s[16]; swprintf_s(s, L"%d%%", kStrengths[i]);
                SendMessageW(hCb, CB_ADDSTRING, 0, (LPARAM)s);
            }
        };

        addCheckCombo(L"TrueTheater Color (Skin-Tone-Safe Vibrancy)", 92, IDC_TT_COLOR, IDC_TT_COLOR_STR);
        addCheckCombo(L"TrueTheater Lighting / CLEV (Adaptive Shadow Lift)", 122, IDC_TT_LIGHT, IDC_TT_LIGHT_STR);
        addCheckCombo(L"TrueTheater HD (Edge-Directed Super-Resolution)", 152, IDC_TT_HD, IDC_TT_HD_STR);

        HWND hDn = CreateWindowExW(0, L"BUTTON", L"TrueTheater Video Noise Reduction",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 182, 240, 22, hwnd, (HMENU)(UINT_PTR)IDC_TT_DENOISE, nullptr, nullptr);
        HWND hSp = CreateWindowExW(0, L"BUTTON", L"Split-Screen Demo (Original | TrueTheater)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 208, 320, 22, hwnd, (HMENU)(UINT_PTR)IDC_TT_SPLIT, nullptr, nullptr);
        setF(hDn, ctx->hFont); setF(hSp, ctx->hFont);

        HWND hGrpA = CreateWindowExW(0, L"BUTTON", L"CyberLink TrueTheater Audio (Acoustics, Bass && Dialogue)",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 14, 246, 496, 134, hwnd, nullptr, nullptr, nullptr);
        setF(hGrpA, ctx->hBoldFont);

        HWND hEL = CreateWindowExW(0, L"STATIC", L"Acoustic Environment:", WS_CHILD | WS_VISIBLE,
            26, 272, 150, 20, hwnd, nullptr, nullptr, nullptr);
        setF(hEL, ctx->hFont);
        HWND hEC = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, 182, 268, 312, 150, hwnd, (HMENU)(UINT_PTR)IDC_TT_AUDIO_ENV, nullptr, nullptr);
        setF(hEC, ctx->hFont);
        for (int i = 0; i < TT_ENV_COUNT; ++i)
            SendMessageW(hEC, CB_ADDSTRING, 0, (LPARAM)CAudioRenderer::GetTrueTheaterAudioEnvName((TrueTheaterAudioEnv)i));

        HWND hBass = CreateWindowExW(0, L"BUTTON", L"TrueTheater Bass Boost (+5.5 dB Low-Shelf Warmth)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 300, 450, 22, hwnd, (HMENU)(UINT_PTR)IDC_TT_BASS, nullptr, nullptr);
        HWND hVoc = CreateWindowExW(0, L"BUTTON", L"TrueTheater Dialogue Clarifier (Center Speech Isolation)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 325, 450, 22, hwnd, (HMENU)(UINT_PTR)IDC_TT_VOCAL, nullptr, nullptr);
        HWND hSur = CreateWindowExW(0, L"BUTTON", L"CyberLink Headphone 3D Virtual Surround (CLHP)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 350, 450, 22, hwnd, (HMENU)(UINT_PTR)IDC_TT_SURROUND, nullptr, nullptr);
        setF(hBass, ctx->hFont); setF(hVoc, ctx->hFont); setF(hSur, ctx->hFont);

        HWND hP1 = CreateWindowExW(0, L"BUTTON", L"Cinema HDR", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            14, 392, 98, 28, hwnd, (HMENU)(UINT_PTR)IDC_TT_PRESET_CIN, nullptr, nullptr);
        HWND hP2 = CreateWindowExW(0, L"BUTTON", L"Vivid HD", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            118, 392, 86, 28, hwnd, (HMENU)(UINT_PTR)IDC_TT_PRESET_VIV, nullptr, nullptr);
        HWND hP3 = CreateWindowExW(0, L"BUTTON", L"All Off", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            210, 392, 72, 28, hwnd, (HMENU)(UINT_PTR)IDC_TT_PRESET_OFF, nullptr, nullptr);

        HWND hApply = CreateWindowExW(0, L"BUTTON", L"Apply && Save", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            306, 390, 108, 30, hwnd, (HMENU)(UINT_PTR)IDC_TT_APPLY, nullptr, nullptr);
        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            420, 390, 90, 30, hwnd, (HMENU)(UINT_PTR)IDC_TT_CANCEL, nullptr, nullptr);
        setF(hP1, ctx->hFont); setF(hP2, ctx->hFont); setF(hP3, ctx->hFont);
        setF(hApply, ctx->hBoldFont); setF(hCancel, ctx->hFont);

        SyncControls(hwnd, ctx->cfg);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (!ctx) break;
        if (id == IDC_TT_PRESET_CIN) {
            TrueTheaterFullConfig c;
            c.video.enabled = true; c.video.hdrEnabled = true; c.video.colorEnabled = true; c.video.colorStrength = 55;
            c.video.lightingEnabled = true; c.video.lightingStrength = 55; c.video.hdEnabled = true; c.video.hdStrength = 40;
            c.audioEnv = TT_ENV_CINEMA_THEATER; c.bassBoost = true; c.vocalClarifier = true;
            SyncControls(hwnd, c);
            return 0;
        }
        if (id == IDC_TT_PRESET_VIV) {
            TrueTheaterFullConfig c;
            c.video.enabled = true; c.video.colorEnabled = true; c.video.colorStrength = 75;
            c.video.lightingEnabled = true; c.video.lightingStrength = 40; c.video.hdEnabled = true; c.video.hdStrength = 75;
            c.audioEnv = TT_ENV_LIVING_ROOM; c.bassBoost = true;
            SyncControls(hwnd, c);
            return 0;
        }
        if (id == IDC_TT_PRESET_OFF) {
            TrueTheaterFullConfig c;
            SyncControls(hwnd, c);
            return 0;
        }
        if (id == IDC_TT_APPLY) {
            ctx->res.config = ReadControls(hwnd);
            ctx->res.applied = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_TT_CANCEL || id == IDCANCEL) {
            ctx->res.applied = false;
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
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

/*static*/ TrueTheaterDialogResult CTrueTheaterDialog::Show(HWND hParent, const TrueTheaterFullConfig& currentCfg) {
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerTrueTheaterDlg", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = TtWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"StarPlayerTrueTheaterDlg";
        RegisterClassExW(&wc);
    }

    TtDlgCtx ctx;
    ctx.cfg = currentCfg;
    ctx.res.config = currentCfg;

    const int W = 538, H = 468;
    int x = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"StarPlayerTrueTheaterDlg",
        L"CyberLink PowerDVD TrueTheater Suite  \x2014  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, x, y, W, H, hParent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!hwnd) return ctx.res;

    if (hParent) EnableWindow(hParent, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (IsWindow(hwnd)) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) break;
        if (!IsDialogMessageW(hwnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (hParent) { EnableWindow(hParent, TRUE); SetForegroundWindow(hParent); }
    return ctx.res;
}

/*static*/ TrueTheaterFullConfig CTrueTheaterDialog::LoadFromRegistry() {
    TrueTheaterFullConfig c;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\TrueTheater", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        auto rd = [&](const wchar_t* n, DWORD d) -> DWORD {
            DWORD v = d, cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, n, nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS) return v;
            return d;
        };
        c.video.enabled          = (rd(L"Enabled", 0) != 0);
        c.video.hdrEnabled       = (rd(L"Hdr", 0) != 0);
        c.video.colorEnabled     = (rd(L"Color", 0) != 0);
        c.video.colorStrength    = (int)rd(L"ColorStr", 55);
        c.video.lightingEnabled  = (rd(L"Lighting", 0) != 0);
        c.video.lightingStrength = (int)rd(L"LightingStr", 55);
        c.video.hdEnabled        = (rd(L"Hd", 0) != 0);
        c.video.hdStrength       = (int)rd(L"HdStr", 50);
        c.video.denoiseEnabled   = (rd(L"Denoise", 0) != 0);
        c.video.splitCompare     = (rd(L"SplitCompare", 0) != 0);
        DWORD env = rd(L"AudioEnv", 0);
        c.audioEnv               = (env < (DWORD)TT_ENV_COUNT) ? (TrueTheaterAudioEnv)env : TT_ENV_OFF;
        c.bassBoost              = (rd(L"BassBoost", 0) != 0);
        c.vocalClarifier         = (rd(L"VocalClarifier", 0) != 0);
        c.virtualSurround        = (rd(L"VirtualSurround", 0) != 0);
        RegCloseKey(hKey);
    }
    return c;
}

/*static*/ void CTrueTheaterDialog::SaveToRegistry(const TrueTheaterFullConfig& c) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\TrueTheater", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        auto wr = [&](const wchar_t* n, DWORD v) {
            RegSetValueExW(hKey, n, 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
        };
        wr(L"Enabled",         c.video.enabled ? 1 : 0);
        wr(L"Hdr",             c.video.hdrEnabled ? 1 : 0);
        wr(L"Color",           c.video.colorEnabled ? 1 : 0);
        wr(L"ColorStr",        (DWORD)c.video.colorStrength);
        wr(L"Lighting",        c.video.lightingEnabled ? 1 : 0);
        wr(L"LightingStr",     (DWORD)c.video.lightingStrength);
        wr(L"Hd",              c.video.hdEnabled ? 1 : 0);
        wr(L"HdStr",           (DWORD)c.video.hdStrength);
        wr(L"Denoise",         c.video.denoiseEnabled ? 1 : 0);
        wr(L"SplitCompare",    c.video.splitCompare ? 1 : 0);
        wr(L"AudioEnv",        (DWORD)c.audioEnv);
        wr(L"BassBoost",       c.bassBoost ? 1 : 0);
        wr(L"VocalClarifier",  c.vocalClarifier ? 1 : 0);
        wr(L"VirtualSurround", c.virtualSurround ? 1 : 0);
        RegCloseKey(hKey);
    }
}
