// EqEditorDialog.cpp  –  10-band custom equalizer editor
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include "EqEditorDialog.h"

#pragma comment(lib, "comctl32.lib")

#define IDC_EQ_BAND(n)  (2800 + (n))     // 10 trackbars
#define IDC_EQ_PRESETS  2820             // saved custom presets combo
#define IDC_EQ_BASE     2821             // start-from-fixed-preset combo
#define IDC_EQ_DELETE   2822
#define IDC_EQ_NAME     2823             // save-as name edit
#define IDC_EQ_SAVE     2824
#define IDC_EQ_RESET    2825
#define IDC_EQ_CLOSE    2826

namespace {

const wchar_t* BAND_LABELS[10] = {
    L"31 Hz", L"62 Hz", L"125 Hz", L"250 Hz", L"500 Hz",
    L"1 kHz", L"2 kHz", L"4 kHz", L"8 kHz", L"16 kHz"
};
const wchar_t* FIXED_PRESETS[7] = {
    L"Flat", L"Rock", L"Pop", L"Bass Boost", L"Vocal", L"Cinema", L"Techno"
};

struct EqCtx {
    CPlayerEngine* pEngine;
    HWND hBand[10];
    HWND hBandVal[10];
    HWND hPresets;
    HWND hBase;
    HWND hName;
    float gains[10];
};

std::wstring GetRegEqKey() { return L"Software\\StarPlayer\\Equalizer\\Presets"; }

// Enumerate saved custom presets (names in registry value order)
std::vector<std::wstring> EnumeratePresets() {
    std::vector<std::wstring> names;
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GetRegEqKey().c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return names;
    DWORD maxName = 0;
    RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                     nullptr, &maxName, nullptr, nullptr, nullptr);
    if (maxName > 0 && maxName < 256) {
        wchar_t name[256];
        for (DWORD i = 0;; i++) {
            DWORD nameLen = 256;
            LONG r = RegEnumValueW(hKey, i, name, &nameLen, nullptr, nullptr, nullptr, nullptr);
            if (r != ERROR_SUCCESS) break;
            names.push_back(name);
        }
    }
    RegCloseKey(hKey);
    return names;
}

bool LoadPreset(const std::wstring& name, float gains[10]) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GetRegEqKey().c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return false;
    DWORD cb = 0, type = 0;
    bool ok = false;
    if (RegQueryValueExW(hKey, name.c_str(), nullptr, &type, nullptr, &cb) == ERROR_SUCCESS &&
        type == REG_BINARY && cb == 10 * sizeof(float)) {
        if (RegQueryValueExW(hKey, name.c_str(), nullptr, nullptr, (LPBYTE)gains, &cb) == ERROR_SUCCESS)
            ok = true;
    }
    RegCloseKey(hKey);
    return ok;
}

void SavePreset(const std::wstring& name, const float gains[10]) {
    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, GetRegEqKey().c_str(), 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(hKey, name.c_str(), 0, REG_BINARY,
                       (const BYTE*)gains, 10 * sizeof(float));
        RegCloseKey(hKey);
    }
}

void DeletePreset(const std::wstring& name) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GetRegEqKey().c_str(), 0, KEY_WRITE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, name.c_str());
        RegCloseKey(hKey);
    }
}

void ApplyGains(EqCtx* ctx) {
    if (!ctx->pEngine) return;
    ctx->pEngine->SetEqGains(ctx->gains);
    for (int i = 0; i < 10; i++) {
        int pos = (int)SendMessageW(ctx->hBand[i], TBM_GETPOS, 0, 0);
        int db = pos - 12;
        wchar_t v[16];
        swprintf_s(v, L"%+d dB", db);
        SetWindowTextW(ctx->hBandVal[i], v);
    }
}

void RefillPresetCombo(EqCtx* ctx) {
    SendMessageW(ctx->hPresets, CB_RESETCONTENT, 0, 0);
    for (const auto& n : EnumeratePresets())
        SendMessageW(ctx->hPresets, CB_ADDSTRING, 0, (LPARAM)n.c_str());
}

void SlidersFromGains(EqCtx* ctx) {
    for (int i = 0; i < 10; i++) {
        int pos = (int)(ctx->gains[i]) + 12;
        SendMessageW(ctx->hBand[i], TBM_SETPOS, TRUE, pos);
    }
}

LRESULT CALLBACK EqWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static EqCtx* ctx = nullptr;
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        ctx = (EqCtx*)cs->lpCreateParams;
        return TRUE;
    }
    case WM_CREATE: {
        HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        // Saved custom presets
        HWND hLp = CreateWindowExW(0, L"STATIC", L"Custom:",
            WS_CHILD | WS_VISIBLE, 10, 13, 52, 20, hwnd, nullptr, nullptr, nullptr);
        ctx->hPresets = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            64, 10, 170, 200, hwnd, (HMENU)(UINT_PTR)IDC_EQ_PRESETS, nullptr, nullptr);
        HWND hDel = CreateWindowExW(0, L"BUTTON", L"Delete",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            242, 9, 60, 25, hwnd, (HMENU)(UINT_PTR)IDC_EQ_DELETE, nullptr, nullptr);

        // Start from a fixed preset
        HWND hLb = CreateWindowExW(0, L"STATIC", L"From preset:",
            WS_CHILD | WS_VISIBLE, 320, 13, 78, 20, hwnd, nullptr, nullptr, nullptr);
        ctx->hBase = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            400, 10, 130, 200, hwnd, (HMENU)(UINT_PTR)IDC_EQ_BASE, nullptr, nullptr);
        for (auto p : FIXED_PRESETS)
            SendMessageW(ctx->hBase, CB_ADDSTRING, 0, (LPARAM)p);

        // 10 band rows
        for (int i = 0; i < 10; i++) {
            int y = 44 + i * 22;
            HWND hLab = CreateWindowExW(0, L"STATIC", BAND_LABELS[i],
                WS_CHILD | WS_VISIBLE, 10, y + 3, 52, 18, hwnd, nullptr, nullptr, nullptr);
            ctx->hBand[i] = CreateWindowExW(0, TRACKBAR_CLASSW, nullptr,
                WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS | TBS_FIXEDLENGTH,
                64, y, 360, 22, hwnd, (HMENU)(UINT_PTR)(IDC_EQ_BAND(i)), nullptr, nullptr);
            SendMessageW(ctx->hBand[i], TBM_SETRANGE, TRUE, MAKELPARAM(0, 24));
            SendMessageW(ctx->hBand[i], TBM_SETTICFREQ, 6, 0);
            SendMessageW(ctx->hBand[i], TBM_SETPOS, TRUE, 12);
            ctx->hBandVal[i] = CreateWindowExW(0, L"STATIC", L"0 dB",
                WS_CHILD | WS_VISIBLE, 432, y + 3, 60, 18, hwnd, nullptr, nullptr, nullptr);
            SendMessageW(hLab, WM_SETFONT, (WPARAM)hFont, TRUE);
            SendMessageW(ctx->hBandVal[i], WM_SETFONT, (WPARAM)hFont, TRUE);
        }

        // Bottom row: Save As + Apply/Reset/Close
        HWND hLs = CreateWindowExW(0, L"STATIC", L"Save as:",
            WS_CHILD | WS_VISIBLE, 10, 278, 52, 20, hwnd, nullptr, nullptr, nullptr);
        ctx->hName = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            64, 276, 140, 24, hwnd, (HMENU)(UINT_PTR)IDC_EQ_NAME, nullptr, nullptr);
        SendMessageW(ctx->hName, EM_SETLIMITTEXT, 40, 0);
        HWND hSave = CreateWindowExW(0, L"BUTTON", L"Save Preset",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            212, 275, 90, 26, hwnd, (HMENU)(UINT_PTR)IDC_EQ_SAVE, nullptr, nullptr);
        HWND hReset = CreateWindowExW(0, L"BUTTON", L"Reset (0 dB)",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            312, 275, 100, 26, hwnd, (HMENU)(UINT_PTR)IDC_EQ_RESET, nullptr, nullptr);
        HWND hClose = CreateWindowExW(0, L"BUTTON", L"Close",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            420, 275, 70, 26, hwnd, (HMENU)(UINT_PTR)IDC_EQ_CLOSE, nullptr, nullptr);

        HWND ctrls[] = { hLp, ctx->hPresets, hDel, hLb, ctx->hBase, hLs, ctx->hName,
                         hSave, hReset, hClose };
        for (HWND h : ctrls) SendMessageW(h, WM_SETFONT, (WPARAM)hFont, TRUE);

        // Start from the engine's current gains
        ctx->pEngine->GetEqGains(ctx->gains);
        SlidersFromGains(ctx);
        ApplyGains(ctx);
        RefillPresetCombo(ctx);
        SendMessageW(ctx->hBase, CB_SETCURSEL, 0, 0);
        return 0;
    }
    case WM_HSCROLL: {
        // Any trackbar moved → live apply
        ApplyGains(ctx);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int note = HIWORD(wParam);
        if (id == IDC_EQ_BASE && note == CBN_SELCHANGE) {
            int sel = (int)SendMessageW(ctx->hBase, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < 7) {
                // pull the fixed table via the engine: set preset then read gains
                ctx->pEngine->SetEqualizerPreset(sel);
                ctx->pEngine->GetEqGains(ctx->gains);
                SlidersFromGains(ctx);
                ApplyGains(ctx);
            }
            return 0;
        }
        if (id == IDC_EQ_PRESETS && note == CBN_SELCHANGE) {
            int sel = (int)SendMessageW(ctx->hPresets, CB_GETCURSEL, 0, 0);
            auto names = EnumeratePresets();
            if (sel >= 0 && sel < (int)names.size() && LoadPreset(names[sel], ctx->gains)) {
                SlidersFromGains(ctx);
                ApplyGains(ctx);
            }
            return 0;
        }
        if (id == IDC_EQ_DELETE) {
            int sel = (int)SendMessageW(ctx->hPresets, CB_GETCURSEL, 0, 0);
            auto names = EnumeratePresets();
            if (sel >= 0 && sel < (int)names.size()) {
                DeletePreset(names[sel]);
                RefillPresetCombo(ctx);
            }
            return 0;
        }
        if (id == IDC_EQ_SAVE) {
            int len = GetWindowTextLengthW(ctx->hName);
            if (len <= 0) {
                MessageBoxW(hwnd, L"Enter a preset name first.", L"Equalizer", MB_ICONINFORMATION);
                return 0;
            }
            std::wstring name((size_t)len + 1, L'\0');
            GetWindowTextW(ctx->hName, &name[0], len + 1);
            name.resize(len);
            SavePreset(name, ctx->gains);
            RefillPresetCombo(ctx);
            // select the saved entry
            int idx = (int)SendMessageW(ctx->hPresets, CB_FINDSTRINGEXACT, -1, (LPARAM)name.c_str());
            if (idx >= 0) SendMessageW(ctx->hPresets, CB_SETCURSEL, idx, 0);
            return 0;
        }
        if (id == IDC_EQ_RESET) {
            for (int i = 0; i < 10; i++) ctx->gains[i] = 0.0f;
            SlidersFromGains(ctx);
            ApplyGains(ctx);
            return 0;
        }
        if (id == IDC_EQ_CLOSE || id == IDCANCEL) {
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
        delete ctx;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

// Public wrappers shared with the app
/*static*/ std::vector<std::wstring> CEqEditorDialog::EnumeratePresets() {
    return ::EnumeratePresets();
}

/*static*/ bool CEqEditorDialog::LoadPresetGains(const std::wstring& name, float gains[10]) {
    return ::LoadPreset(name, gains);
}


/*static*/ void CEqEditorDialog::Show(HWND hParent, CPlayerEngine* pEngine) {
    if (!pEngine) return;

    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), L"StarPlayerEqEditor", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = EqWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"StarPlayerEqEditor";
        RegisterClassExW(&wc);
    }

    EqCtx* ctx = new EqCtx();
    ctx->pEngine = pEngine;
    for (int i = 0; i < 10; i++) { ctx->hBand[i] = nullptr; ctx->hBandVal[i] = nullptr; ctx->gains[i] = 0.0f; }
    ctx->hPresets = ctx->hBase = ctx->hName = nullptr;

    int x = (GetSystemMetrics(SM_CXSCREEN) - 510) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - 340) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"StarPlayerEqEditor",
        L"Equalizer Editor  \x2013  StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        x, y, 510, 340, hParent, nullptr, GetModuleHandleW(nullptr), ctx);
    if (!hwnd) { delete ctx; return; }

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
}
