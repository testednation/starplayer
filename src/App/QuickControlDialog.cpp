#include "QuickControlDialog.h"
#include <commctrl.h>

static const wchar_t* SZ_QUICKCTRL_CLASS = L"StarPlayerQuickControlClass";
static HWND s_hQuickCtrlWnd = NULL;

struct QuickControlData {
    HWND hParent;
    CPlayerEngine* pEngine;
    CUIOverlay* pOverlay;
    HFONT hTitleFont;
    HFONT hBodyFont;
};

static LRESULT CALLBACK QuickControlWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    QuickControlData* pData = (QuickControlData*)GetWindowLongPtr(hwnd, GWLP_USERDATA);

    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCT* cs = (CREATESTRUCT*)lParam;
        pData = (QuickControlData*)cs->lpCreateParams;
        SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)pData);

        // Center on parent
        RECT rcParent;
        GetWindowRect(cs->hwndParent ? cs->hwndParent : GetDesktopWindow(), &rcParent);
        int pw = rcParent.right - rcParent.left;
        int ph = rcParent.bottom - rcParent.top;
        int dw = 480;
        int dh = 635;
        int dx = rcParent.left + (pw - dw) / 2;
        int dy = rcParent.top + (ph - dh) / 2;
        SetWindowPos(hwnd, NULL, dx, dy, dw, dh, SWP_NOZORDER);

        HINSTANCE hInst = cs->hInstance;

        // Group 1: Video Color Adjustments
        CreateWindowExW(0, L"BUTTON", L"Color Adjustments", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                        15, 45, 435, 115, hwnd, NULL, hInst, NULL);

        // Brightness
        CreateWindowExW(0, L"STATIC", L"Brightness:", WS_CHILD | WS_VISIBLE, 30, 70, 85, 20, hwnd, NULL, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"-5", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 120, 67, 45, 24, hwnd, (HMENU)2001, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"+5", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 170, 67, 45, 24, hwnd, (HMENU)2002, hInst, NULL);

        // Contrast
        CreateWindowExW(0, L"STATIC", L"Contrast:", WS_CHILD | WS_VISIBLE, 240, 70, 75, 20, hwnd, NULL, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"-5%", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 320, 67, 45, 24, hwnd, (HMENU)2003, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"+5%", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 370, 67, 45, 24, hwnd, (HMENU)2004, hInst, NULL);

        // Saturation
        CreateWindowExW(0, L"STATIC", L"Saturation:", WS_CHILD | WS_VISIBLE, 30, 100, 85, 20, hwnd, NULL, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"-5%", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 120, 97, 45, 24, hwnd, (HMENU)2005, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"+5%", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 170, 97, 45, 24, hwnd, (HMENU)2006, hInst, NULL);

        // Reset Colors & Geometry
        CreateWindowExW(0, L"BUTTON", L"Reset Colors (100%)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 240, 97, 130, 24, hwnd, (HMENU)2007, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Rotate 90", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 30, 127, 85, 24, hwnd, (HMENU)2008, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Flip Horiz", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 120, 127, 85, 24, hwnd, (HMENU)2009, hInst, NULL);

        // Group 2: Playback Speed & Audio/Video Sync
        CreateWindowExW(0, L"BUTTON", L"Speed & Synchronization", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                        15, 170, 435, 110, hwnd, NULL, hInst, NULL);

        CreateWindowExW(0, L"STATIC", L"Speed:", WS_CHILD | WS_VISIBLE, 30, 195, 60, 20, hwnd, NULL, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"0.5x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 95, 192, 50, 24, hwnd, (HMENU)2101, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"0.75x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 150, 192, 50, 24, hwnd, (HMENU)2102, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"1.0x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 205, 192, 50, 24, hwnd, (HMENU)2103, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"1.25x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 260, 192, 50, 24, hwnd, (HMENU)2104, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"1.5x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 315, 192, 50, 24, hwnd, (HMENU)2105, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"2.0x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 370, 192, 50, 24, hwnd, (HMENU)2106, hInst, NULL);

        CreateWindowExW(0, L"STATIC", L"Audio Sync:", WS_CHILD | WS_VISIBLE, 30, 230, 85, 20, hwnd, NULL, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"+50ms", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 120, 227, 60, 24, hwnd, (HMENU)2110, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"-50ms", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 185, 227, 60, 24, hwnd, (HMENU)2111, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Reset (0ms)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 250, 227, 90, 24, hwnd, (HMENU)2112, hInst, NULL);

        // Group 3: Shaders & Visual Filters
        CreateWindowExW(0, L"BUTTON", L"PotPlayer Video Noise Reduction & Enhancement Shaders", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                        15, 290, 435, 120, hwnd, NULL, hInst, NULL);

        CreateWindowExW(0, L"BUTTON", L"Sharpen", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 30, 315, 85, 24, hwnd, (HMENU)2201, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Spatial Denoise", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 120, 315, 105, 24, hwnd, (HMENU)2202, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Temporal NR", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 230, 315, 95, 24, hwnd, (HMENU)2208, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"3DNR (3D Noise)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 330, 315, 105, 24, hwnd, (HMENU)2209, hInst, NULL);

        CreateWindowExW(0, L"BUTTON", L"WarpSharp", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 30, 345, 85, 24, hwnd, (HMENU)2211, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Deblock Filter", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 120, 345, 105, 24, hwnd, (HMENU)2212, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Remap Full Range", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 230, 345, 115, 24, hwnd, (HMENU)2206, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Disable Shaders", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 30, 375, 120, 24, hwnd, (HMENU)2200, hInst, NULL);

        // Group 4: Audio Clarity & Enhancement DSP
        CreateWindowExW(0, L"BUTTON", L"PotPlayer Audio Noise Reduction & Clarity DSP", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                        15, 410, 435, 75, hwnd, NULL, hInst, NULL);

        CreateWindowExW(0, L"BUTTON", L"Normalizer (Night)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 30, 432, 120, 24, hwnd, (HMENU)2210, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Noise Reducer (Hiss)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 155, 432, 130, 24, hwnd, (HMENU)2220, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Voice Emphasis", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 290, 432, 110, 24, hwnd, (HMENU)2221, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Crystality", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 30, 458, 95, 22, hwnd, (HMENU)2222, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Dolby 3D Sound", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 130, 458, 125, 22, hwnd, (HMENU)2223, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Audio Smoother", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 260, 458, 140, 22, hwnd, (HMENU)2224, hInst, NULL);

        // Group 5: KMPlayer Deinterlacing, Stabilization & Pan / Scan Zoom
        CreateWindowExW(0, L"BUTTON", L"Deinterlacing, Stabilization && Pan / Scan Zoom", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                        15, 490, 435, 75, hwnd, NULL, hInst, NULL);

        CreateWindowExW(0, L"STATIC", L"Deinterlace:", WS_CHILD | WS_VISIBLE, 30, 512, 80, 20, hwnd, NULL, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Off", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 115, 509, 45, 24, hwnd, (HMENU)2230, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Blend", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 165, 509, 50, 24, hwnd, (HMENU)2231, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Bob", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 220, 509, 45, 24, hwnd, (HMENU)2232, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Linear", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 270, 509, 55, 24, hwnd, (HMENU)2233, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"Stabilize EIS", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 330, 509, 105, 24, hwnd, (HMENU)2237, hInst, NULL);

        CreateWindowExW(0, L"STATIC", L"Zoom:", WS_CHILD | WS_VISIBLE, 30, 538, 45, 20, hwnd, NULL, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"-10%", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 80, 535, 45, 22, hwnd, (HMENU)2234, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"+10%", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 130, 535, 45, 22, hwnd, (HMENU)2235, hInst, NULL);
        CreateWindowExW(0, L"BUTTON", L"100% (Reset)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 180, 535, 90, 22, hwnd, (HMENU)2236, hInst, NULL);

        // Close Button
        CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                        335, 570, 115, 30, hwnd, (HMENU)IDCANCEL, hInst, NULL);
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (!pData || !pData->pEngine) return 0;
        CPlayerEngine* pe = pData->pEngine;
        CUIOverlay* ui = pData->pOverlay;

        switch (id) {
        // Brightness
        case 2001: pe->AdjustBrightness(-5); { wchar_t b[32]; swprintf_s(b, L"Brightness: %d", pe->GetBrightness()); ui->ShowOSD(b); } break;
        case 2002: pe->AdjustBrightness(+5); { wchar_t b[32]; swprintf_s(b, L"Brightness: %d", pe->GetBrightness()); ui->ShowOSD(b); } break;
        // Contrast
        case 2003: pe->AdjustContrast(-0.05f); { wchar_t b[32]; swprintf_s(b, L"Contrast: %d%%", (int)(pe->GetContrast()*100)); ui->ShowOSD(b); } break;
        case 2004: pe->AdjustContrast(+0.05f); { wchar_t b[32]; swprintf_s(b, L"Contrast: %d%%", (int)(pe->GetContrast()*100)); ui->ShowOSD(b); } break;
        // Saturation
        case 2005: pe->AdjustSaturation(-0.05f); { wchar_t b[32]; swprintf_s(b, L"Saturation: %d%%", (int)(pe->GetSaturation()*100)); ui->ShowOSD(b); } break;
        case 2006: pe->AdjustSaturation(+0.05f); { wchar_t b[32]; swprintf_s(b, L"Saturation: %d%%", (int)(pe->GetSaturation()*100)); ui->ShowOSD(b); } break;
        // Reset & Geometry
        case 2007: pe->ResetColorAdjustments(); ui->ShowOSD(L"Colors Reset (100%)"); break;
        case 2008: pe->Rotate90(); { wchar_t b[32]; swprintf_s(b, L"Rotate: %d deg", pe->GetRotationDegrees()); ui->ShowOSD(b); } break;
        case 2009: pe->ToggleFlipHorizontal(); ui->ShowOSD(pe->IsFlippedHorizontal() ? L"Flip Horizontal: ON" : L"Flip Horizontal: OFF"); break;

        // Speed
        case 2101: pe->SetSpeed(0.5f); ui->ShowOSD(L"Speed: 0.50x"); break;
        case 2102: pe->SetSpeed(0.75f); ui->ShowOSD(L"Speed: 0.75x"); break;
        case 2103: pe->SetSpeed(1.0f); ui->ShowOSD(L"Speed: 1.00x"); break;
        case 2104: pe->SetSpeed(1.25f); ui->ShowOSD(L"Speed: 1.25x"); break;
        case 2105: pe->SetSpeed(1.5f); ui->ShowOSD(L"Speed: 1.50x"); break;
        case 2106: pe->SetSpeed(2.0f); ui->ShowOSD(L"Speed: 2.00x"); break;

        // Audio Sync
        case 2110: pe->AdjustAudioSync(+50); { wchar_t b[32]; swprintf_s(b, L"Audio Sync: %+lldms", pe->GetAudioSyncOffsetMs()); ui->ShowOSD(b); } break;
        case 2111: pe->AdjustAudioSync(-50); { wchar_t b[32]; swprintf_s(b, L"Audio Sync: %+lldms", pe->GetAudioSyncOffsetMs()); ui->ShowOSD(b); } break;
        case 2112: pe->ResetAudioSync(); ui->ShowOSD(L"Audio Sync Reset (0ms)"); break;

        // Shaders
        case 2200: pe->GetVideoRenderer()->SetPixelShader(SHADER_NONE); ui->ShowOSD(L"Pixel Shader: None"); break;
        case 2201: pe->GetVideoRenderer()->SetPixelShader(SHADER_SHARPEN); ui->ShowOSD(L"Pixel Shader: PotPlayer Sharpen"); break;
        case 2202: pe->GetVideoRenderer()->SetPixelShader(SHADER_DENOISE); ui->ShowOSD(L"Pixel Shader: PotPlayer Spatial Denoise"); break;
        case 2208: pe->GetVideoRenderer()->SetPixelShader(SHADER_TEMPORAL_DENOISE); ui->ShowOSD(L"Pixel Shader: PotPlayer Temporal NR"); break;
        case 2209: pe->GetVideoRenderer()->SetPixelShader(SHADER_3DNR); ui->ShowOSD(L"Pixel Shader: PotPlayer 3DNR"); break;
        case 2211: pe->GetVideoRenderer()->SetPixelShader(SHADER_WARP_SHARP); ui->ShowOSD(L"Pixel Shader: PotPlayer WarpSharp"); break;
        case 2212: pe->GetVideoRenderer()->SetPixelShader(SHADER_DEBLOCK); ui->ShowOSD(L"Pixel Shader: PotPlayer Deblock"); break;
        case 2203: pe->GetVideoRenderer()->SetPixelShader(SHADER_NIGHT_VISION); ui->ShowOSD(L"Pixel Shader: Night Vision"); break;
        case 2204: pe->GetVideoRenderer()->SetPixelShader(SHADER_INVERT); ui->ShowOSD(L"Pixel Shader: Invert"); break;
        case 2205: pe->GetVideoRenderer()->SetPixelShader(SHADER_EMBOSS); ui->ShowOSD(L"Pixel Shader: Emboss"); break;
        case 2206: pe->GetVideoRenderer()->SetPixelShader(SHADER_REMAP_16_235); ui->ShowOSD(L"Pixel Shader: Remap 16-235 (Full Range)"); break;
        case 2207: pe->GetVideoRenderer()->SetPixelShader(SHADER_CONTOUR); ui->ShowOSD(L"Pixel Shader: Contour (Edge)"); break;

        // Audio DSP
        case 2210: pe->ToggleNormalizer(); ui->ShowOSD(pe->IsNormalizerEnabled() ? L"Normalizer: ON" : L"Normalizer: OFF"); break;
        case 2220: pe->ToggleNoiseReduction(); ui->ShowOSD(pe->IsNoiseReductionEnabled() ? L"Audio Noise Reduction: ON" : L"Audio Noise Reduction: OFF"); break;
        case 2221: pe->ToggleVoiceEmphasis(); ui->ShowOSD(pe->IsVoiceEmphasisEnabled() ? L"Voice Emphasis: ON" : L"Voice Emphasis: OFF"); break;
        case 2222: pe->ToggleCrystality(); ui->ShowOSD(pe->IsCrystalityEnabled() ? L"Crystality: ON" : L"Crystality: OFF"); break;
        case 2223: {
            const wchar_t* dName = pe->CycleDolby3DMode();
            std::wstring osd = L"Dolby 3D Sound: ";
            osd += dName;
            ui->ShowOSD(osd);
            break;
        }
        case 2224:
            pe->ToggleAudioSmoother();
            ui->ShowOSD(pe->IsAudioSmootherEnabled() ? L"Audio Artifact Smoother: ON" : L"Audio Artifact Smoother: OFF");
            break;

        // KMPlayer Deinterlace & Shaky Footage Stabilization
        case 2230: pe->GetVideoRenderer()->SetDeinterlaceMode(DEINTERLACE_OFF); ui->ShowOSD(L"Deinterlace: Off"); break;
        case 2231: pe->GetVideoRenderer()->SetDeinterlaceMode(DEINTERLACE_BLEND); ui->ShowOSD(L"Deinterlace: KMPlayer Field Blend"); break;
        case 2232: pe->GetVideoRenderer()->SetDeinterlaceMode(DEINTERLACE_BOB); ui->ShowOSD(L"Deinterlace: KMPlayer Bob (Line Doubler)"); break;
        case 2233: pe->GetVideoRenderer()->SetDeinterlaceMode(DEINTERLACE_LINEAR); ui->ShowOSD(L"Deinterlace: KMPlayer Linear Adaptive"); break;
        case 2237: {
            const wchar_t* sName = pe->CycleStabilizationMode();
            std::wstring osd = L"Video Stabilization: ";
            osd += sName;
            ui->ShowOSD(osd);
            break;
        }

        // KMPlayer Zoom
        case 2234: {
            pe->GetVideoRenderer()->AdjustZoom(-0.10f);
            wchar_t zb[32]; swprintf_s(zb, L"Zoom: %d%%", (int)(pe->GetVideoRenderer()->GetZoomFactor() * 100));
            ui->ShowOSD(zb);
            break;
        }
        case 2235: {
            pe->GetVideoRenderer()->AdjustZoom(+0.10f);
            wchar_t zb[32]; swprintf_s(zb, L"Zoom: %d%%", (int)(pe->GetVideoRenderer()->GetZoomFactor() * 100));
            ui->ShowOSD(zb);
            break;
        }
        case 2236: {
            pe->GetVideoRenderer()->ResetPanAndScan();
            ui->ShowOSD(L"Zoom: 100% (Reset)");
            break;
        }

        case IDCANCEL:
            DestroyWindow(hwnd);
            return 0;
        }

        if (pData->hParent) InvalidateRect(pData->hParent, NULL, FALSE);
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);

        // Header background
        RECT rcHeader = { 0, 0, rc.right, 38 };
        HBRUSH hHeaderBrush = CreateSolidBrush(RGB(18, 14, 26));
        FillRect(hdc, &rcHeader, hHeaderBrush);
        DeleteObject(hHeaderBrush);

        HPEN hSep = CreatePen(PS_SOLID, 1, RGB(130, 74, 255));
        HGDIOBJ hOldP = SelectObject(hdc, hSep);
        MoveToEx(hdc, 0, 38, NULL);
        LineTo(hdc, rc.right, 38);
        SelectObject(hdc, hOldP);
        DeleteObject(hSep);

        // Title text
        SelectObject(hdc, pData->hTitleFont);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(180, 130, 255));
        RECT rcTitle = { 15, 0, rc.right, 38 };
        DrawTextW(hdc, L"KMPlayer Quick Control Center (Alt+G)", -1, &rcTitle, DT_SINGLELINE | DT_VCENTER);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdcStatic = (HDC)wParam;
        SetTextColor(hdcStatic, RGB(220, 220, 230));
        SetBkMode(hdcStatic, TRANSPARENT);
        return (LRESULT)GetStockObject(NULL_BRUSH);
    }

    case WM_DESTROY: {
        if (pData) {
            if (pData->hTitleFont) DeleteObject(pData->hTitleFont);
            if (pData->hBodyFont) DeleteObject(pData->hBodyFont);
            delete pData;
        }
        SetWindowLongPtr(hwnd, GWLP_USERDATA, 0);
        s_hQuickCtrlWnd = NULL;
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void CQuickControlDialog::Show(HWND hParent, CPlayerEngine* pEngine, CUIOverlay* pOverlay) {
    if (s_hQuickCtrlWnd && IsWindow(s_hQuickCtrlWnd)) {
        SetForegroundWindow(s_hQuickCtrlWnd);
        return;
    }

    HINSTANCE hInst = GetModuleHandleW(NULL);
    WNDCLASSEXW wcex = { sizeof(WNDCLASSEXW) };
    if (!GetClassInfoExW(hInst, SZ_QUICKCTRL_CLASS, &wcex)) {
        wcex.cbSize = sizeof(WNDCLASSEXW);
        wcex.style = CS_HREDRAW | CS_VREDRAW;
        wcex.lpfnWndProc = QuickControlWndProc;
        wcex.hInstance = hInst;
        wcex.hCursor = LoadCursor(NULL, IDC_ARROW);
        wcex.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wcex.lpszClassName = SZ_QUICKCTRL_CLASS;
        RegisterClassExW(&wcex);
    }

    QuickControlData* pData = new QuickControlData();
    pData->hParent = hParent;
    pData->pEngine = pEngine;
    pData->pOverlay = pOverlay;
    pData->hTitleFont = CreateFontW(18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    pData->hBodyFont = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    s_hQuickCtrlWnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        SZ_QUICKCTRL_CLASS,
        L"Quick Control Center",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 480, 520,
        hParent, NULL, hInst, pData);

    ShowWindow(s_hQuickCtrlWnd, SW_SHOW);
    UpdateWindow(s_hQuickCtrlWnd);
}

void CQuickControlDialog::Toggle(HWND hParent, CPlayerEngine* pEngine, CUIOverlay* pOverlay) {
    if (s_hQuickCtrlWnd && IsWindow(s_hQuickCtrlWnd)) {
        DestroyWindow(s_hQuickCtrlWnd);
        s_hQuickCtrlWnd = NULL;
    } else {
        Show(hParent, pEngine, pOverlay);
    }
}

bool CQuickControlDialog::IsOpen() {
    return (s_hQuickCtrlWnd && IsWindow(s_hQuickCtrlWnd));
}

void CQuickControlDialog::Close() {
    if (s_hQuickCtrlWnd && IsWindow(s_hQuickCtrlWnd)) {
        DestroyWindow(s_hQuickCtrlWnd);
        s_hQuickCtrlWnd = NULL;
    }
}
