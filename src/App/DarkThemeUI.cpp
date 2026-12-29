#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include "DarkThemeUI.h"
#include "../FontSystem.h"
#include <algorithm>

namespace DarkUI {

namespace {

static const wchar_t* kPropVariant = L"StarDarkUI_Var";
static const wchar_t* kPropHover   = L"StarDarkUI_Hov";
static const wchar_t* kPropOrig    = L"StarDarkUI_OrigProc";

static LRESULT CALLBACK DarkBtnSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    WNDPROC orig = reinterpret_cast<WNDPROC>(GetPropW(hwnd, kPropOrig));
    switch (msg) {
    case WM_MOUSEMOVE: {
        if (!GetPropW(hwnd, kPropHover)) {
            SetPropW(hwnd, kPropHover, (HANDLE)1);
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    }
    case WM_MOUSELEAVE: {
        if (GetPropW(hwnd, kPropHover)) {
            RemovePropW(hwnd, kPropHover);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    }
    case WM_NCDESTROY: {
        RemovePropW(hwnd, kPropVariant);
        RemovePropW(hwnd, kPropHover);
        RemovePropW(hwnd, kPropOrig);
        if (orig) SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
        break;
    }
    }
    return orig ? CallWindowProcW(orig, hwnd, msg, wParam, lParam)
                : DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void FillRoundedRect(HDC hdc, const RECT& rc, int radius, COLORREF fill, COLORREF border, int borderW = 1) {
    HBRUSH hBr = CreateSolidBrush(fill);
    HPEN hPen = (borderW > 0) ? CreatePen(PS_SOLID, borderW, border)
                              : (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ oldB = SelectObject(hdc, hBr);
    HGDIOBJ oldP = SelectObject(hdc, hPen);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hBr);
    if (borderW > 0) DeleteObject(hPen);
}

} // namespace

void ApplyDarkTitleBar(HWND hwnd) {
    if (!hwnd) return;
    HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
    if (!hDwm) return;
    using FnDwmSetWindowAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<FnDwmSetWindowAttribute>(
        GetProcAddress(hDwm, "DwmSetWindowAttribute"));
    if (fn) {
        BOOL dark = TRUE;
        // DWMWA_USE_IMMERSIVE_DARK_MODE = 20 (Win11 / Win10 20H1+), fallback 19
        if (FAILED(fn(hwnd, 20, &dark, sizeof(dark)))) {
            fn(hwnd, 19, &dark, sizeof(dark));
        }
        // DWMWA_CAPTION_COLOR = 35 (Win11)
        COLORREF captionClr = RGB(14, 18, 26);
        fn(hwnd, 35, &captionClr, sizeof(captionClr));
        // DWMWA_BORDER_COLOR = 34 (Win11)
        COLORREF borderClr = RGB(40, 50, 70);
        fn(hwnd, 34, &borderClr, sizeof(borderClr));
    }
    FreeLibrary(hDwm);
}

HFONT MakeFont(int pixelHeight, int weight, const wchar_t* face) {
    if (face && *face) {
        return CreateFontW(
            -pixelHeight, 0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    }
    return StarFont::MakeUi(pixelHeight, weight);
}

HFONT MakeDisplayFont(int pixelHeight, int weight) {
    return StarFont::MakeDisplay(pixelHeight, weight);
}

HFONT MakeMonoFont(int pixelHeight, int weight) {
    return StarFont::MakeMono(pixelHeight, weight);
}

void StyleButton(HWND hBtn, ButtonVariant variant, HFONT font) {
    if (!hBtn) return;
    LONG_PTR style = GetWindowLongPtrW(hBtn, GWL_STYLE);
    style &= ~BS_TYPEMASK;
    style |= BS_OWNERDRAW;
    SetWindowLongPtrW(hBtn, GWL_STYLE, style);
    SetPropW(hBtn, kPropVariant, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(variant)));
    if (!GetPropW(hBtn, kPropOrig)) {
        WNDPROC orig = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(hBtn, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(DarkBtnSubclassProc)));
        SetPropW(hBtn, kPropOrig, reinterpret_cast<HANDLE>(orig));
    }
    if (font) SendMessageW(hBtn, WM_SETFONT, (WPARAM)font, TRUE);
    InvalidateRect(hBtn, nullptr, TRUE);
}

HWND CreateButton(HWND parent, int id, const wchar_t* text,
                  int x, int y, int w, int h,
                  ButtonVariant variant, HFONT font) {
    HWND hBtn = CreateWindowW(
        L"BUTTON", text,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        x, y, w, h, parent, (HMENU)(INT_PTR)id,
        GetModuleHandleW(nullptr), nullptr);
    StyleButton(hBtn, variant, font);
    return hBtn;
}

bool HandleDrawButton(const DRAWITEMSTRUCT* dis) {
    if (!dis || dis->CtlType != ODT_BUTTON) return false;
    HWND hwnd = dis->hwndItem;
    if (!GetPropW(hwnd, kPropOrig) && !GetPropW(hwnd, kPropVariant)) return false;

    auto variant = static_cast<ButtonVariant>(reinterpret_cast<INT_PTR>(GetPropW(hwnd, kPropVariant)));
    bool hovered  = GetPropW(hwnd, kPropHover) != nullptr;
    bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool focused  = (dis->itemState & ODS_FOCUS) != 0;

    RECT rc = dis->rcItem;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return true;

    // Double-buffer for crisp flicker-free edges
    HDC memDC = CreateCompatibleDC(dis->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(dis->hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, bmp);

    RECT local = { 0, 0, w, h };

    // Paint outer corners using parent background estimate
    HBRUSH hOuter = CreateSolidBrush(kBgWindow);
    FillRect(memDC, &local, hOuter);
    DeleteObject(hOuter);

    COLORREF bg = kBgSurface;
    COLORREF bd = kBorderSubtle;
    COLORREF fg = kTextPrimary;

    if (disabled) {
        bg = RGB(24, 28, 36);
        bd = RGB(40, 46, 58);
        fg = kTextMuted;
    } else {
        switch (variant) {
        case ButtonVariant::Primary:
            bg = pressed ? kAccentCyanPrs : (hovered ? kAccentCyanHov : kAccentCyan);
            bd = hovered ? RGB(125, 211, 252) : RGB(56, 189, 248);
            fg = RGB(8, 14, 24);
            break;
        case ButtonVariant::Success:
            bg = pressed ? RGB(22, 163, 74) : (hovered ? kAccentGreenHov : kAccentGreen);
            bd = hovered ? RGB(134, 239, 172) : RGB(74, 222, 128);
            fg = RGB(8, 18, 12);
            break;
        case ButtonVariant::Danger:
            bg = pressed ? RGB(165, 40, 40) : (hovered ? kAccentDangerHv : RGB(58, 28, 34));
            bd = hovered ? RGB(248, 113, 113) : kAccentDanger;
            fg = RGB(255, 235, 235);
            break;
        case ButtonVariant::Subtle:
            bg = pressed ? kBgSurfacePress : (hovered ? kBgSurface : kBgCard);
            bd = hovered ? kBorderStrong : RGB(38, 46, 62);
            fg = hovered ? kTextPrimary : kTextSecondary;
            break;
        case ButtonVariant::Secondary:
        default:
            bg = pressed ? kBgSurfacePress : (hovered ? kBgSurfaceHover : kBgSurface);
            bd = focused ? kAccentCyan : (hovered ? kBorderStrong : kBorderSubtle);
            fg = kTextPrimary;
            break;
        }
    }

    RECT rBtn = { 0, 0, w, h };
    FillRoundedRect(memDC, rBtn, 8, bg, bd, 1);

    // Subtle top sheen line on enabled buttons
    if (!disabled && !pressed) {
        HPEN hSheen = CreatePen(PS_SOLID, 1,
            (variant == ButtonVariant::Primary) ? RGB(110, 218, 255) :
            (variant == ButtonVariant::Success) ? RGB(120, 245, 165) : RGB(58, 70, 92));
        HGDIOBJ oldP = SelectObject(memDC, hSheen);
        MoveToEx(memDC, 4, 1, nullptr);
        LineTo(memDC, w - 4, 1);
        SelectObject(memDC, oldP);
        DeleteObject(hSheen);
    }

    wchar_t text[256] = {};
    GetWindowTextW(hwnd, text, 255);
    HFONT hFont = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
    HGDIOBJ oldF = hFont ? SelectObject(memDC, hFont) : nullptr;
    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, fg);
    RECT rTxt = { 6, pressed ? 1 : 0, w - 6, h };
    DrawTextW(memDC, text, -1, &rTxt, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (oldF) SelectObject(memDC, oldF);

    BitBlt(dis->hDC, rc.left, rc.top, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDC);
    return true;
}

void DrawCard(HDC hdc, const RECT& rc, COLORREF fill, COLORREF border, int radius) {
    FillRoundedRect(hdc, rc, radius, fill, border, 1);
}

void DrawDialogHeader(HDC hdc, int width, int height,
                      const wchar_t* title, const wchar_t* subtitle,
                      const wchar_t* rightBadge,
                      HFONT titleFont, HFONT subFont) {
    // Sleek subtle navy-to-onyx horizontal gradient header
    TRIVERTEX v[2] = {};
    v[0].x = 0; v[0].y = 0;
    v[0].Red = 0x1000; v[0].Green = 0x1700; v[0].Blue = 0x2600;
    v[1].x = width; v[1].y = height;
    v[1].Red = 0x1600; v[1].Green = 0x2000; v[1].Blue = 0x3300;
    GRADIENT_RECT gr = { 0, 1 };
    GradientFill(hdc, v, 2, &gr, 1, GRADIENT_FILL_RECT_H);

    // Bottom accent hairline
    HPEN hLine = CreatePen(PS_SOLID, 1, RGB(38, 62, 92));
    HGDIOBJ oldP = SelectObject(hdc, hLine);
    MoveToEx(hdc, 0, height - 1, nullptr);
    LineTo(hdc, width, height - 1);
    SelectObject(hdc, oldP);
    DeleteObject(hLine);

    // Left cyan accent bar
    RECT rcBar = { 0, 0, 4, height - 1 };
    HBRUSH hBar = CreateSolidBrush(kAccentCyan);
    FillRect(hdc, &rcBar, hBar);
    DeleteObject(hBar);

    SetBkMode(hdc, TRANSPARENT);
    if (title && *title) {
        HGDIOBJ oldF = titleFont ? SelectObject(hdc, titleFont) : nullptr;
        SetTextColor(hdc, kTextPrimary);
        RECT rcT = { 18, subtitle && *subtitle ? 8 : 0, width - 170, subtitle && *subtitle ? 32 : height };
        DrawTextW(hdc, title, -1, &rcT, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (oldF) SelectObject(hdc, oldF);
    }
    if (subtitle && *subtitle) {
        HGDIOBJ oldF = subFont ? SelectObject(hdc, subFont) : nullptr;
        SetTextColor(hdc, kTextSecondary);
        RECT rcS = { 18, 32, width - 170, height - 6 };
        DrawTextW(hdc, subtitle, -1, &rcS, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (oldF) SelectObject(hdc, oldF);
    }
    if (rightBadge && *rightBadge) {
        HGDIOBJ oldF = subFont ? SelectObject(hdc, subFont) : nullptr;
        SetTextColor(hdc, kTextMuted);
        RECT rcR = { width - 190, 0, width - 16, height };
        DrawTextW(hdc, rightBadge, -1, &rcR, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (oldF) SelectObject(hdc, oldF);
    }
}

} // namespace DarkUI
