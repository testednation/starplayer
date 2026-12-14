// VlcEffectsDialog.cpp - VLC Video/Audio Effects, Geometry, 360 VR, Marquee, Track Sync & Messages Log
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <cstdint>
#include <string>
#include <cstdio>
#include <cstdlib>
#include "VlcEffectsDialog.h"

#define IDC_VLC_HUE        2901
#define IDC_VLC_GAMMA      2902
#define IDC_VLC_CROPMODE   2903
#define IDC_VLC_CROP_T     2904
#define IDC_VLC_CROP_B     2905
#define IDC_VLC_CROP_L     2906
#define IDC_VLC_CROP_R     2907
#define IDC_VLC_VR360      2908
#define IDC_VLC_VRFOV      2909
#define IDC_VLC_MARQUEE    2910
#define IDC_VLC_MARQ_TXT   2911
#define IDC_VLC_MARQ_POS   2912
#define IDC_VLC_STEREO     2913
#define IDC_VLC_COMP       2914
#define IDC_VLC_AUDSYNC    2915
#define IDC_VLC_SUBSYNC    2916
#define IDC_VLC_RESET      2917
#define IDC_VLC_APPLY      2918
#define IDC_VLC_CANCEL     2919

namespace {

struct VlcDlgCtx {
    VlcFullEffectsConfig cfg;
    VlcDialogResult res;
    HFONT hFont = nullptr;
    HFONT hBoldFont = nullptr;
};

void SetIntText(HWND hwnd, int id, int val) {
    wchar_t b[32]; swprintf_s(b, L"%d", val);
    SetWindowTextW(GetDlgItem(hwnd, id), b);
}

int GetIntText(HWND hwnd, int id, int defVal) {
    wchar_t b[64] = {};
    GetWindowTextW(GetDlgItem(hwnd, id), b, 64);
    if (!b[0]) return defVal;
    return _wtoi(b);
}

void SyncVlcControls(HWND hwnd, const VlcFullEffectsConfig& c) {
    SetIntText(hwnd, IDC_VLC_HUE, (int)c.video.hueDegrees);
    wchar_t gbuf[32]; swprintf_s(gbuf, L"%.2f", c.video.gamma);
    SetWindowTextW(GetDlgItem(hwnd, IDC_VLC_GAMMA), gbuf);
    SendMessageW(GetDlgItem(hwnd, IDC_VLC_CROPMODE), CB_SETCURSEL, (WPARAM)c.video.cropMode, 0);
    SetIntText(hwnd, IDC_VLC_CROP_T, c.video.cropTop);
    SetIntText(hwnd, IDC_VLC_CROP_B, c.video.cropBottom);
    SetIntText(hwnd, IDC_VLC_CROP_L, c.video.cropLeft);
    SetIntText(hwnd, IDC_VLC_CROP_R, c.video.cropRight);
    SendMessageW(GetDlgItem(hwnd, IDC_VLC_VR360), BM_SETCHECK, c.video.vr360Enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetIntText(hwnd, IDC_VLC_VRFOV, (int)c.video.vrFovDeg);
    SendMessageW(GetDlgItem(hwnd, IDC_VLC_MARQUEE), BM_SETCHECK, c.video.marqueeEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(GetDlgItem(hwnd, IDC_VLC_MARQ_TXT), c.video.marqueeText.c_str());
    SendMessageW(GetDlgItem(hwnd, IDC_VLC_MARQ_POS), CB_SETCURSEL, (WPARAM)c.video.marqueePos, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_VLC_STEREO), CB_SETCURSEL, (WPARAM)c.stereoMode, 0);
    SendMessageW(GetDlgItem(hwnd, IDC_VLC_COMP), BM_SETCHECK, c.audioCompressor ? BST_CHECKED : BST_UNCHECKED, 0);
    SetIntText(hwnd, IDC_VLC_AUDSYNC, c.audioSyncMs);
    SetIntText(hwnd, IDC_VLC_SUBSYNC, c.subtitleSyncMs);
}

VlcFullEffectsConfig ReadVlcControls(HWND hwnd, const VlcFullEffectsConfig& orig) {
    VlcFullEffectsConfig c = orig;
    c.video.hueDegrees = (float)GetIntText(hwnd, IDC_VLC_HUE, 0);
    wchar_t gb[32] = {}; GetWindowTextW(GetDlgItem(hwnd, IDC_VLC_GAMMA), gb, 32);
    float g = (float)_wtof(gb);
    c.video.gamma = (g >= 0.25f && g <= 3.0f) ? g : 1.0f;

    int cm = (int)SendMessageW(GetDlgItem(hwnd, IDC_VLC_CROPMODE), CB_GETCURSEL, 0, 0);
    c.video.cropMode = (cm >= 0 && cm < VLC_CROP_COUNT) ? (VlcCropMode)cm : VLC_CROP_ORIGINAL;
    c.video.cropTop = (std::max)(0, GetIntText(hwnd, IDC_VLC_CROP_T, 0));
    c.video.cropBottom = (std::max)(0, GetIntText(hwnd, IDC_VLC_CROP_B, 0));
    c.video.cropLeft = (std::max)(0, GetIntText(hwnd, IDC_VLC_CROP_L, 0));
    c.video.cropRight = (std::max)(0, GetIntText(hwnd, IDC_VLC_CROP_R, 0));

    c.video.vr360Enabled = (SendMessageW(GetDlgItem(hwnd, IDC_VLC_VR360), BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.video.vrFovDeg = (float)GetIntText(hwnd, IDC_VLC_VRFOV, 90);
    c.video.marqueeEnabled = (SendMessageW(GetDlgItem(hwnd, IDC_VLC_MARQUEE), BM_GETCHECK, 0, 0) == BST_CHECKED);
    wchar_t mb[256] = {}; GetWindowTextW(GetDlgItem(hwnd, IDC_VLC_MARQ_TXT), mb, 256);
    c.video.marqueeText = mb;
    int mp = (int)SendMessageW(GetDlgItem(hwnd, IDC_VLC_MARQ_POS), CB_GETCURSEL, 0, 0);
    c.video.marqueePos = (mp >= 0 && mp <= 3) ? mp : 0;

    int sm = (int)SendMessageW(GetDlgItem(hwnd, IDC_VLC_STEREO), CB_GETCURSEL, 0, 0);
    c.stereoMode = (sm >= 0 && sm < STEREO_MODE_COUNT) ? (AudioStereoMode)sm : STEREO_NORMAL;
    c.audioCompressor = (SendMessageW(GetDlgItem(hwnd, IDC_VLC_COMP), BM_GETCHECK, 0, 0) == BST_CHECKED);
    c.audioSyncMs = GetIntText(hwnd, IDC_VLC_AUDSYNC, 0);
    c.subtitleSyncMs = GetIntText(hwnd, IDC_VLC_SUBSYNC, 0);
    return c;
}

LRESULT CALLBACK VlcWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    VlcDlgCtx* ctx = (VlcDlgCtx*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (VlcDlgCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ctx);

        ctx->hFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hBoldFont = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        auto setF = [&](HWND h, HFONT f) { if (h) SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE); };
        auto lbl = [&](const wchar_t* t, int x, int y, int w) {
            HWND h = CreateWindowExW(0, L"STATIC", t, WS_CHILD | WS_VISIBLE, x, y, w, 20, hwnd, nullptr, nullptr, nullptr);
            setF(h, ctx->hFont);
        };
        auto edt = [&](int x, int y, int w, int id) {
            HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                x, y, w, 23, hwnd, (HMENU)(UINT_PTR)id, nullptr, nullptr);
            setF(h, ctx->hFont);
            return h;
        };

        // Group 1: Video Color, Crop & 360 VR
        HWND hG1 = CreateWindowExW(0, L"BUTTON", L"VLC Video Effects, Geometry, Crop && 360\x00B0 VR",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 14, 10, 512, 202, hwnd, nullptr, nullptr, nullptr);
        setF(hG1, ctx->hBoldFont);

        lbl(L"Hue (-180..+180 deg):", 26, 36, 140); edt(168, 33, 72, IDC_VLC_HUE);
        lbl(L"Gamma (0.25..3.00):", 264, 36, 130);  edt(398, 33, 72, IDC_VLC_GAMMA);

        lbl(L"Crop Preset:", 26, 68, 120);
        HWND hCbC = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            168, 65, 302, 160, hwnd, (HMENU)(UINT_PTR)IDC_VLC_CROPMODE, nullptr, nullptr);
        setF(hCbC, ctx->hFont);
        for (int i = 0; i < VLC_CROP_COUNT; ++i)
            SendMessageW(hCbC, CB_ADDSTRING, 0, (LPARAM)CVideoRenderer::GetVlcCropModeName((VlcCropMode)i));

        lbl(L"Custom Crop px  T:", 26, 100, 122); edt(150, 97, 56, IDC_VLC_CROP_T);
        lbl(L"B:", 214, 100, 18); edt(234, 97, 56, IDC_VLC_CROP_B);
        lbl(L"L:", 300, 100, 18); edt(320, 97, 56, IDC_VLC_CROP_L);
        lbl(L"R:", 386, 100, 18); edt(406, 97, 56, IDC_VLC_CROP_R);

        HWND hVr = CreateWindowExW(0, L"BUTTON", L"Enable Interactive 360\x00B0 VR Equirectangular Viewer (Drag Mouse to Look)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 130, 480, 22, hwnd, (HMENU)(UINT_PTR)IDC_VLC_VR360, nullptr, nullptr);
        setF(hVr, ctx->hFont);
        lbl(L"360\x00B0 VR Field of View (45..120 deg):", 46, 158, 220); edt(274, 155, 64, IDC_VLC_VRFOV);

        HWND hMq = CreateWindowExW(0, L"BUTTON", L"Marquee Text Overlay:",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 184, 155, 22, hwnd, (HMENU)(UINT_PTR)IDC_VLC_MARQUEE, nullptr, nullptr);
        setF(hMq, ctx->hFont);
        edt(184, 183, 210, IDC_VLC_MARQ_TXT);
        HWND hMp = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            400, 183, 114, 120, hwnd, (HMENU)(UINT_PTR)IDC_VLC_MARQ_POS, nullptr, nullptr);
        setF(hMp, ctx->hFont);
        SendMessageW(hMp, CB_ADDSTRING, 0, (LPARAM)L"Top-Left");
        SendMessageW(hMp, CB_ADDSTRING, 0, (LPARAM)L"Top-Right");
        SendMessageW(hMp, CB_ADDSTRING, 0, (LPARAM)L"Bottom-Left");
        SendMessageW(hMp, CB_ADDSTRING, 0, (LPARAM)L"Bottom-Right");

        // Group 2: Audio Stereo, Compressor & Track Synchronization
        HWND hG2 = CreateWindowExW(0, L"BUTTON", L"VLC Audio Routing, Dynamic Compressor && Track Synchronization",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 14, 220, 512, 126, hwnd, nullptr, nullptr, nullptr);
        setF(hG2, ctx->hBoldFont);

        lbl(L"Stereo Channel Mode:", 26, 246, 145);
        HWND hSm = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            178, 243, 292, 150, hwnd, (HMENU)(UINT_PTR)IDC_VLC_STEREO, nullptr, nullptr);
        setF(hSm, ctx->hFont);
        for (int i = 0; i < STEREO_MODE_COUNT; ++i)
            SendMessageW(hSm, CB_ADDSTRING, 0, (LPARAM)CAudioRenderer::GetStereoModeName((AudioStereoMode)i));

        HWND hCp = CreateWindowExW(0, L"BUTTON", L"Enable VLC 2-Stage Dynamic Range Compressor (Tame Loud Explosions)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 26, 276, 470, 22, hwnd, (HMENU)(UINT_PTR)IDC_VLC_COMP, nullptr, nullptr);
        setF(hCp, ctx->hFont);

        lbl(L"Audio Track Sync (ms):", 26, 308, 145); edt(174, 305, 82, IDC_VLC_AUDSYNC);
        lbl(L"Subtitle Sync (ms):", 276, 308, 120);   edt(400, 305, 82, IDC_VLC_SUBSYNC);

        HWND hRst = CreateWindowExW(0, L"BUTTON", L"Reset All", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            14, 356, 92, 30, hwnd, (HMENU)(UINT_PTR)IDC_VLC_RESET, nullptr, nullptr);
        HWND hAp = CreateWindowExW(0, L"BUTTON", L"Apply", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            326, 356, 98, 30, hwnd, (HMENU)(UINT_PTR)IDC_VLC_APPLY, nullptr, nullptr);
        HWND hCn = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            432, 356, 94, 30, hwnd, (HMENU)(UINT_PTR)IDC_VLC_CANCEL, nullptr, nullptr);
        setF(hRst, ctx->hFont); setF(hAp, ctx->hBoldFont); setF(hCn, ctx->hFont);

        SyncVlcControls(hwnd, ctx->cfg);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (!ctx) break;
        if (id == IDC_VLC_RESET) {
            VlcFullEffectsConfig def;
            SyncVlcControls(hwnd, def);
            return 0;
        }
        if (id == IDC_VLC_APPLY) {
            ctx->res.config = ReadVlcControls(hwnd, ctx->cfg);
            ctx->res.applied = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_VLC_CANCEL || id == IDCANCEL) {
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

struct LogDlgCtx {
    std::wstring text;
    HFONT hMono = nullptr;
};

LRESULT CALLBACK LogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    LogDlgCtx* ctx = (LogDlgCtx*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (LogDlgCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ctx);
        ctx->hMono = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        HWND hE = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", ctx->text.c_str(),
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            10, 10, 620, 380, hwnd, (HMENU)101, nullptr, nullptr);
        SendMessageW(hE, WM_SETFONT, (WPARAM)ctx->hMono, TRUE);
        HWND hB = CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            540, 398, 90, 28, hwnd, (HMENU)IDOK, nullptr, nullptr);
        SendMessageW(hB, WM_SETFONT, (WPARAM)ctx->hMono, TRUE);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        if (ctx && ctx->hMono) DeleteObject(ctx->hMono);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

/*static*/ VlcDialogResult CVlcEffectsDialog::Show(HWND hParent, const VlcFullEffectsConfig& currentCfg) {
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerVlcEffectsDlg", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = VlcWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"StarPlayerVlcEffectsDlg";
        RegisterClassExW(&wc);
    }

    VlcDlgCtx ctx;
    ctx.cfg = currentCfg;
    ctx.res.config = currentCfg;

    const int W = 554, H = 436;
    int x = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"StarPlayerVlcEffectsDlg",
        L"VLC Effects, Geometry, 360\x00B0 VR && Sync  \x2014  StarPlayer",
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

/*static*/ void CVlcEffectsDialog::ShowMessagesLog(HWND hParent, const std::wstring& logText) {
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerVlcLogDlg", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = LogWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"StarPlayerVlcLogDlg";
        RegisterClassExW(&wc);
    }
    LogDlgCtx ctx;
    ctx.text = logText;
    const int W = 656, H = 472;
    int x = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"StarPlayerVlcLogDlg",
        L"VLC Messages, Active Codecs && System MFT/WIC Inspector  \x2014  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, x, y, W, H, hParent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!hwnd) return;
    if (hParent) EnableWindow(hParent, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    MSG msg = {};
    while (IsWindow(hwnd)) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) break;
        if (!IsDialogMessageW(hwnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (hParent) { EnableWindow(hParent, TRUE); SetForegroundWindow(hParent); }
}
