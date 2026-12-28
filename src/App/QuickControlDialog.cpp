#include "QuickControlDialog.h"
#include "DarkThemeUI.h"
#include <commctrl.h>

static const wchar_t* SZ_QUICKCTRL_CLASS = L"StarPlayerQuickControlClass";
static HWND s_hQuickCtrlWnd = NULL;

struct QuickControlData {
    HWND hParent = nullptr;
    CPlayerEngine* pEngine = nullptr;
    CUIOverlay* pOverlay = nullptr;
    HFONT hTitleFont = nullptr;
    HFONT hSectionFont = nullptr;
    HFONT hBodyFont = nullptr;
    HBRUSH hBrBg = nullptr;
    HBRUSH hBrCard = nullptr;
};

static LRESULT CALLBACK QuickControlWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    QuickControlData* pData = (QuickControlData*)GetWindowLongPtr(hwnd, GWLP_USERDATA);

    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCT* cs = (CREATESTRUCT*)lParam;
        pData = (QuickControlData*)cs->lpCreateParams;
        SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)pData);
        DarkUI::ApplyDarkTitleBar(hwnd);

        pData->hBrBg = CreateSolidBrush(DarkUI::kBgWindow);
        pData->hBrCard = CreateSolidBrush(DarkUI::kBgCard);

        RECT rcParent;
        GetWindowRect(cs->hwndParent ? cs->hwndParent : GetDesktopWindow(), &rcParent);
        int pw = rcParent.right - rcParent.left;
        int ph = rcParent.bottom - rcParent.top;
        int dw = 486;
        int dh = 666;
        int dx = rcParent.left + (pw - dw) / 2;
        int dy = rcParent.top + (ph - dh) / 2;
        SetWindowPos(hwnd, NULL, dx, dy, dw, dh, SWP_NOZORDER);

        HINSTANCE hInst = cs->hInstance;
        auto lbl = [&](const wchar_t* text, int x, int y, int w) {
            HWND h = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE, x, y, w, 20, hwnd, NULL, hInst, NULL);
            SendMessageW(h, WM_SETFONT, (WPARAM)pData->hBodyFont, TRUE);
            return h;
        };
        auto btn = [&](int id, const wchar_t* text, int x, int y, int w, int h = 26, DarkUI::ButtonVariant v = DarkUI::ButtonVariant::Secondary) {
            return DarkUI::CreateButton(hwnd, id, text, x, y, w, h, v, pData->hBodyFont);
        };

        // Card 1: Video Color Adjustments (y = 52..166)
        lbl(L"Brightness:", 28, 82, 82);
        btn(2001, L"-5", 114, 78, 46);
        btn(2002, L"+5", 166, 78, 46);

        lbl(L"Contrast:", 234, 82, 72);
        btn(2003, L"-5%", 310, 78, 48);
        btn(2004, L"+5%", 364, 78, 48);

        lbl(L"Saturation:", 28, 114, 82);
        btn(2005, L"-5%", 114, 110, 46);
        btn(2006, L"+5%", 166, 110, 46);

        btn(2007, L"Reset Colors", 234, 110, 108, 26, DarkUI::ButtonVariant::Subtle);
        btn(2008, L"Rotate 90", 28, 140, 92, 24);
        btn(2009, L"Flip Horiz", 126, 140, 92, 24);

        // Card 2: Playback Speed & Audio/Video Sync (y = 176..278)
        lbl(L"Speed:", 28, 206, 56);
        btn(2101, L"0.5x", 90, 202, 52);
        btn(2102, L"0.75x", 148, 202, 54);
        btn(2103, L"1.0x", 208, 202, 52, 26, DarkUI::ButtonVariant::Primary);
        btn(2104, L"1.25x", 266, 202, 54);
        btn(2105, L"1.5x", 326, 202, 52);
        btn(2106, L"2.0x", 384, 202, 52);

        lbl(L"Audio Sync:", 28, 240, 82);
        btn(2110, L"+50ms", 114, 236, 66);
        btn(2111, L"-50ms", 186, 236, 66);
        btn(2112, L"Reset (0ms)", 258, 236, 98, 26, DarkUI::ButtonVariant::Subtle);

        // Card 3: Shaders & Visual Filters (y = 288..406)
        btn(2201, L"Sharpen", 28, 316, 88);
        btn(2202, L"Spatial NR", 122, 316, 96);
        btn(2208, L"Temporal NR", 224, 316, 102);
        btn(2209, L"3DNR", 332, 316, 104);

        btn(2211, L"WarpSharp", 28, 348, 88);
        btn(2212, L"Deblock", 122, 348, 96);
        btn(2206, L"Full Range", 224, 348, 102);
        btn(2200, L"Disable Shaders", 332, 348, 104, 26, DarkUI::ButtonVariant::Subtle);

        // Card 4: Audio Clarity & Enhancement DSP (y = 416..500)
        btn(2210, L"Normalizer", 28, 442, 126, 24);
        btn(2220, L"Noise Reducer", 162, 442, 132, 24);
        btn(2221, L"Voice Emphasis", 302, 442, 134, 24);
        btn(2222, L"Crystality", 28, 470, 126, 24);
        btn(2223, L"Dolby 3D Sound", 162, 470, 132, 24);
        btn(2224, L"Audio Smoother", 302, 470, 134, 24);

        // Card 5: Deinterlacing, Stabilization & Zoom (y = 510..582)
        lbl(L"Deint:", 28, 536, 46);
        btn(2230, L"Off", 78, 532, 42, 24);
        btn(2231, L"Blend", 124, 532, 52, 24);
        btn(2232, L"Bob", 180, 532, 44, 24);
        btn(2233, L"Linear", 228, 532, 54, 24);
        btn(2237, L"Stabilize EIS", 288, 532, 96, 24);

        lbl(L"Zoom:", 28, 560, 46);
        btn(2234, L"-10%", 78, 558, 54, 22);
        btn(2235, L"+10%", 138, 558, 54, 22);
        btn(2236, L"100% Reset", 198, 558, 92, 22, DarkUI::ButtonVariant::Subtle);

        // Close Button
        btn(IDCANCEL, L"Close", 342, 588, 114, 30, DarkUI::ButtonVariant::Primary);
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

    case WM_DRAWITEM: {
        if (DarkUI::HandleDrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam))) return TRUE;
        break;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, pData->hBrBg);

        DarkUI::DrawDialogHeader(
            hdc, rc.right, 44,
            L"Quick Control Center",
            nullptr, L"Alt+G / F5",
            pData->hTitleFont, pData->hBodyFont);

        auto drawSectionCard = [&](int yTop, int yBot, const wchar_t* title) {
            RECT rCard = { 14, yTop, rc.right - 14, yBot };
            DarkUI::DrawCard(hdc, rCard, DarkUI::kBgCard, DarkUI::kBorderSubtle, 8);
            SetBkMode(hdc, TRANSPARENT);
            HGDIOBJ oldF = SelectObject(hdc, pData->hSectionFont);
            SetTextColor(hdc, DarkUI::kTextAccent);
            RECT rLbl = { 26, yTop + 6, rc.right - 26, yTop + 24 };
            DrawTextW(hdc, title, -1, &rLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(hdc, oldF);
        };

        drawSectionCard(52,  170, L"COLOR & GEOMETRY");
        drawSectionCard(178, 272, L"PLAYBACK SPEED & AUDIO SYNC");
        drawSectionCard(280, 386, L"VIDEO ENHANCEMENT SHADERS");
        drawSectionCard(394, 500, L"AUDIO CLARITY & DSP");
        drawSectionCard(508, 584, L"DEINTERLACE, STABILIZATION & ZOOM");

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        HDC hdcStatic = (HDC)wParam;
        SetTextColor(hdcStatic, DarkUI::kTextPrimary);
        SetBkColor(hdcStatic, DarkUI::kBgCard);
        return (LRESULT)pData->hBrCard;
    }

    case WM_DESTROY: {
        if (pData) {
            if (pData->hTitleFont) DeleteObject(pData->hTitleFont);
            if (pData->hSectionFont) DeleteObject(pData->hSectionFont);
            if (pData->hBodyFont) DeleteObject(pData->hBodyFont);
            if (pData->hBrBg) DeleteObject(pData->hBrBg);
            if (pData->hBrCard) DeleteObject(pData->hBrCard);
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
        wcex.hbrBackground = NULL;
        wcex.lpszClassName = SZ_QUICKCTRL_CLASS;
        RegisterClassExW(&wcex);
    }

    QuickControlData* pData = new QuickControlData();
    pData->hParent = hParent;
    pData->pEngine = pEngine;
    pData->pOverlay = pOverlay;
    pData->hTitleFont = DarkUI::MakeFont(17, FW_BOLD);
    pData->hSectionFont = DarkUI::MakeFont(11, FW_BOLD);
    pData->hBodyFont = DarkUI::MakeFont(13, FW_NORMAL);

    s_hQuickCtrlWnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        SZ_QUICKCTRL_CLASS,
        L"Quick Control Center — StarPlayer",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 486, 650,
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
