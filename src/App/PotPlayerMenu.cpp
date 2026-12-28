#include "PotPlayerMenu.h"
#include <algorithm>

HFONT CPotPlayerMenu::s_hFont = NULL;
HFONT CPotPlayerMenu::s_hFontShortcut = NULL;
bool CPotPlayerMenu::s_highVisibility = true;

void CPotPlayerMenu::SetHighVisibility(bool enabled) {
    if (s_highVisibility == enabled && s_hFont && s_hFontShortcut) return;
    s_highVisibility = enabled;
    if (s_hFont) { DeleteObject(s_hFont); s_hFont = NULL; }
    if (s_hFontShortcut) { DeleteObject(s_hFontShortcut); s_hFontShortcut = NULL; }
    EnsureFonts();
}

CPotPlayerMenu::CPotPlayerMenu() {
    m_hRootMenu = CreatePopupMenu();
}

CPotPlayerMenu::~CPotPlayerMenu() {
    if (m_hRootMenu) {
        DestroyMenu(m_hRootMenu);
        m_hRootMenu = NULL;
    }
}

HMENU CPotPlayerMenu::CreateSubMenu() {
    HMENU hSub = CreatePopupMenu();
    m_subMenus.push_back(hSub);
    return hSub;
}

void CPotPlayerMenu::AddItem(HMENU hMenu, UINT id, const std::wstring& label, const std::wstring& shortcut, bool checked, bool disabled) {
    if (!hMenu) hMenu = m_hRootMenu;

    auto item = std::make_unique<PotMenuItem>();
    item->id = id;
    item->label = label;
    item->shortcut = shortcut;
    item->isChecked = checked;
    item->isDisabled = disabled;
    item->isSeparator = false;
    item->hasSubmenu = false;
    item->hSubMenu = NULL;

    PotMenuItem* pRaw = item.get();
    m_allItems.push_back(std::move(item));

    MENUITEMINFOW mii = { sizeof(MENUITEMINFOW) };
    mii.fMask = MIIM_FTYPE | MIIM_ID | MIIM_DATA | MIIM_STATE;
    mii.fType = MFT_OWNERDRAW;
    mii.fState = (disabled ? MFS_DISABLED : MFS_ENABLED) | (checked ? MFS_CHECKED : MFS_UNCHECKED);
    mii.wID = id;
    mii.dwItemData = reinterpret_cast<ULONG_PTR>(pRaw);

    InsertMenuItemW(hMenu, GetMenuItemCount(hMenu), TRUE, &mii);
}

void CPotPlayerMenu::AddSubMenu(HMENU hParentMenu, HMENU hChildSubMenu, const std::wstring& label, const std::wstring& shortcut) {
    if (!hParentMenu) hParentMenu = m_hRootMenu;

    auto item = std::make_unique<PotMenuItem>();
    item->id = 0;
    item->label = label;
    item->shortcut = shortcut;
    item->isChecked = false;
    item->isDisabled = false;
    item->isSeparator = false;
    item->hasSubmenu = true;
    item->hSubMenu = hChildSubMenu;

    PotMenuItem* pRaw = item.get();
    m_allItems.push_back(std::move(item));

    MENUITEMINFOW mii = { sizeof(MENUITEMINFOW) };
    mii.fMask = MIIM_FTYPE | MIIM_SUBMENU | MIIM_DATA;
    mii.fType = MFT_OWNERDRAW;
    mii.hSubMenu = hChildSubMenu;
    mii.dwItemData = reinterpret_cast<ULONG_PTR>(pRaw);

    InsertMenuItemW(hParentMenu, GetMenuItemCount(hParentMenu), TRUE, &mii);
}

void CPotPlayerMenu::AddSeparator(HMENU hMenu) {
    if (!hMenu) hMenu = m_hRootMenu;

    auto item = std::make_unique<PotMenuItem>();
    item->id = 0;
    item->isSeparator = true;

    PotMenuItem* pRaw = item.get();
    m_allItems.push_back(std::move(item));

    MENUITEMINFOW mii = { sizeof(MENUITEMINFOW) };
    mii.fMask = MIIM_FTYPE | MIIM_DATA;
    mii.fType = MFT_OWNERDRAW | MFT_SEPARATOR;
    mii.dwItemData = reinterpret_cast<ULONG_PTR>(pRaw);

    InsertMenuItemW(hMenu, GetMenuItemCount(hMenu), TRUE, &mii);
}

BOOL CPotPlayerMenu::Track(HWND hwndParent, int screenX, int screenY, UINT flags) {
    if (!m_hRootMenu) return FALSE;
    SetForegroundWindow(hwndParent);
    return TrackPopupMenuEx(m_hRootMenu, flags, screenX, screenY, hwndParent, NULL);
}

void CPotPlayerMenu::EnsureFonts() {
    if (!s_hFont) {
        s_hFont = CreateFontW(
            s_highVisibility ? -15 : -13, 0, 0, 0,
            s_highVisibility ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    }
    if (!s_hFontShortcut) {
        s_hFontShortcut = CreateFontW(
            s_highVisibility ? -13 : -11, 0, 0, 0,
            s_highVisibility ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    }
}

bool CPotPlayerMenu::OnMeasureItem(MEASUREITEMSTRUCT* pMIS) {
    if (!pMIS || pMIS->CtlType != ODT_MENU) return false;
    PotMenuItem* pItem = reinterpret_cast<PotMenuItem*>(pMIS->itemData);
    if (!pItem) return false;

    if (pItem->isSeparator) {
        pMIS->itemHeight = 10;
        pMIS->itemWidth = 100;
        return true;
    }

    EnsureFonts();
    pMIS->itemHeight = s_highVisibility ? 31 : 26; // Generous high-readability row height

    HDC hdc = GetDC(NULL);
    HGDIOBJ hOldFont = SelectObject(hdc, s_hFont);

    // Strip accelerator ampersands for width calculation
    std::wstring cleanLabel;
    cleanLabel.reserve(pItem->label.size());
    for (size_t i = 0; i < pItem->label.size(); ++i) {
        if (pItem->label[i] == L'&' && i + 1 < pItem->label.size() && pItem->label[i + 1] != L'&') {
            continue;
        }
        cleanLabel.push_back(pItem->label[i]);
    }

    SIZE szLabel = { 0, 0 };
    GetTextExtentPoint32W(hdc, cleanLabel.c_str(), (int)cleanLabel.length(), &szLabel);

    SIZE szShortcut = { 0, 0 };
    if (!pItem->shortcut.empty()) {
        SelectObject(hdc, s_hFontShortcut);
        GetTextExtentPoint32W(hdc, pItem->shortcut.c_str(), (int)pItem->shortcut.length(), &szShortcut);
    }

    SelectObject(hdc, hOldFont);
    ReleaseDC(NULL, hdc);

    // Total Width:
    // Left Gutter (34px) + Label + Gap (36px) + Shortcut + Submenu Margin (28px)
    int totalWidth = 34 + szLabel.cx + (szShortcut.cx > 0 ? (36 + szShortcut.cx) : 0) + 28;
    int minW = s_highVisibility ? 290 : 250;
    if (totalWidth < minW) totalWidth = minW;

    pMIS->itemWidth = totalWidth;
    return true;
}

bool CPotPlayerMenu::OnDrawItem(DRAWITEMSTRUCT* pDIS) {
    if (!pDIS || pDIS->CtlType != ODT_MENU) return false;
    PotMenuItem* pItem = reinterpret_cast<PotMenuItem*>(pDIS->itemData);
    if (!pItem) return false;

    EnsureFonts();

    RECT rc = pDIS->rcItem;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return true;

    // Double-buffering to eliminate any flicker
    HDC hdc = pDIS->hDC;
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    RECT localRc = { 0, 0, w, h };

    bool isSelected = (pDIS->itemState & ODS_SELECTED) != 0;
    bool isDisabled = (pDIS->itemState & ODS_DISABLED) != 0 || (pDIS->itemState & ODS_GRAYED) != 0 || pItem->isDisabled;
    bool isChecked = (pDIS->itemState & ODS_CHECKED) != 0 || pItem->isChecked;

    // Refined Midnight Onyx & Electric Amber/Cyan Palette
    const COLORREF CLR_BG_NORMAL     = RGB(17, 20, 27);     // Deep Midnight Onyx
    const COLORREF CLR_BG_HOVER      = RGB(32, 42, 58);     // Crisp elevated slate highlight
    const COLORREF CLR_AMBER_ACCENT  = RGB(56, 189, 248);   // Electric Cyan accent strip
    const COLORREF CLR_TEXT_NORMAL   = RGB(241, 245, 249);  // Crisp Primary White
    const COLORREF CLR_TEXT_HOVER    = RGB(145, 232, 255);  // Bright Cyan Highlight
    const COLORREF CLR_TEXT_DISABLED = RGB(114, 128, 152);  // Readable Muted Slate
    const COLORREF CLR_SHORTCUT_NORM = RGB(164, 178, 200);  // Soft Silver
    const COLORREF CLR_SHORTCUT_HOVR = RGB(245, 205, 92);   // Warm Gold Shortcut
    const COLORREF CLR_SEPARATOR     = RGB(46, 56, 76);     // Subtle Hairline Divider

    // 1. Draw Background
    COLORREF bgClr = (isSelected && !isDisabled) ? CLR_BG_HOVER : CLR_BG_NORMAL;
    HBRUSH hBrBg = CreateSolidBrush(bgClr);
    FillRect(memDC, &localRc, hBrBg);
    DeleteObject(hBrBg);

    // 2. Draw Left Accent Indicator Strip on Hover (3px)
    if (isSelected && !isDisabled && !pItem->isSeparator) {
        RECT rcBar = { 0, 2, 3, h - 2 };
        HBRUSH hBrBar = CreateSolidBrush(CLR_AMBER_ACCENT);
        FillRect(memDC, &rcBar, hBrBar);
        DeleteObject(hBrBar);
    }

    if (pItem->isSeparator) {
        int ySep = h / 2;
        HPEN hPenSep = CreatePen(PS_SOLID, 1, CLR_SEPARATOR);
        HGDIOBJ oldPen = SelectObject(memDC, hPenSep);
        MoveToEx(memDC, 16, ySep, NULL);
        LineTo(memDC, w - 16, ySep);
        SelectObject(memDC, oldPen);
        DeleteObject(hPenSep);
    } else {
        SetBkMode(memDC, TRANSPARENT);

        // 3. Draw Checkmark if Checked
        if (isChecked) {
            int cx = 15;
            int cy = h / 2;
            HPEN hPenCheck = CreatePen(PS_SOLID, 2, CLR_AMBER_ACCENT);
            HGDIOBJ oldPen = SelectObject(memDC, hPenCheck);

            // Draw crisp 2-pixel checkmark
            MoveToEx(memDC, cx - 4, cy, NULL);
            LineTo(memDC, cx - 1, cy + 3);
            LineTo(memDC, cx + 5, cy - 3);

            SelectObject(memDC, oldPen);
            DeleteObject(hPenCheck);
        }

        // 4. Draw Label
        COLORREF textClr = isDisabled ? CLR_TEXT_DISABLED : (isSelected ? CLR_TEXT_HOVER : CLR_TEXT_NORMAL);
        SetTextColor(memDC, textClr);
        HGDIOBJ oldFont = SelectObject(memDC, s_hFont);

        RECT rcLabel = { 30, 0, w - 30, h };
        DrawTextW(memDC, pItem->label.c_str(), -1, &rcLabel, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        // 5. Draw Right-Aligned Visible Shortcut String
        if (!pItem->shortcut.empty()) {
            COLORREF scClr = isDisabled ? RGB(70, 70, 78) : (isSelected ? CLR_SHORTCUT_HOVR : CLR_SHORTCUT_NORM);
            SetTextColor(memDC, scClr);
            SelectObject(memDC, s_hFontShortcut);

            int rightPad = pItem->hasSubmenu ? 24 : 14;
            RECT rcShortcut = { 30, 0, w - rightPad, h };
            DrawTextW(memDC, pItem->shortcut.c_str(), -1, &rcShortcut, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }

        // 6. Draw Submenu Arrow Chevron if hasSubmenu
        if (pItem->hasSubmenu) {
            COLORREF arrClr = isDisabled ? CLR_TEXT_DISABLED : (isSelected ? CLR_AMBER_ACCENT : CLR_SHORTCUT_NORM);
            HPEN hPenArr = CreatePen(PS_SOLID, 1, arrClr);
            HGDIOBJ oldPen = SelectObject(memDC, hPenArr);

            int ax = w - 14;
            int ay = h / 2;
            MoveToEx(memDC, ax - 3, ay - 4, NULL);
            LineTo(memDC, ax + 1, ay);
            LineTo(memDC, ax - 4, ay + 5);

            MoveToEx(memDC, ax - 2, ay - 4, NULL);
            LineTo(memDC, ax + 2, ay);
            LineTo(memDC, ax - 3, ay + 5);

            SelectObject(memDC, oldPen);
            DeleteObject(hPenArr);
        }

        SelectObject(memDC, oldFont);
    }

    // Blit from back-buffer to screen DC
    BitBlt(hdc, rc.left, rc.top, w, h, memDC, 0, 0, SRCCOPY);

    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);

    return true;
}

void CPotPlayerMenu::EnableDarkThemeForMenus(HWND hwnd) {
    HMODULE hUxTheme = GetModuleHandleW(L"uxtheme.dll");
    if (!hUxTheme) hUxTheme = LoadLibraryW(L"uxtheme.dll");
    if (hUxTheme) {
        typedef DWORD (WINAPI *fnSetPreferredAppMode)(DWORD mode);
        fnSetPreferredAppMode pSetPreferredAppMode = (fnSetPreferredAppMode)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(135));
        if (pSetPreferredAppMode) {
            pSetPreferredAppMode(2); // ForceDark
        } else {
            typedef BOOL (WINAPI *fnAllowDarkModeForApp)(BOOL allow);
            fnAllowDarkModeForApp pAllowDarkModeForApp = (fnAllowDarkModeForApp)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(132));
            if (pAllowDarkModeForApp) {
                pAllowDarkModeForApp(TRUE);
            }
        }
        typedef BOOL (WINAPI *fnAllowDarkModeForWindow)(HWND hwnd, BOOL allow);
        fnAllowDarkModeForWindow pAllowDarkModeForWindow = (fnAllowDarkModeForWindow)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(133));
        if (pAllowDarkModeForWindow && hwnd) {
            pAllowDarkModeForWindow(hwnd, TRUE);
        }
    }
}
