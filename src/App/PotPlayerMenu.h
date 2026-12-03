#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <memory>

struct PotMenuItem {
    UINT id = 0;
    std::wstring label;
    std::wstring shortcut;
    bool isSeparator = false;
    bool isChecked = false;
    bool isDisabled = false;
    bool hasSubmenu = false;
    HMENU hSubMenu = NULL;
};

class CPotPlayerMenu {
private:
    HMENU m_hRootMenu;
    std::vector<HMENU> m_subMenus;
    std::vector<std::unique_ptr<PotMenuItem>> m_allItems;

    static HFONT s_hFont;
    static HFONT s_hFontShortcut;

public:
    CPotPlayerMenu();
    ~CPotPlayerMenu();

    HMENU GetRoot() const { return m_hRootMenu; }

    HMENU CreateSubMenu();
    void AddItem(HMENU hMenu, UINT id, const std::wstring& label, const std::wstring& shortcut = L"", bool checked = false, bool disabled = false);
    void AddSubMenu(HMENU hParentMenu, HMENU hChildSubMenu, const std::wstring& label, const std::wstring& shortcut = L"");
    void AddSeparator(HMENU hMenu);

    BOOL Track(HWND hwndParent, int screenX, int screenY, UINT flags = TPM_LEFTALIGN | TPM_RIGHTBUTTON);

    static bool OnMeasureItem(MEASUREITEMSTRUCT* pMIS);
    static bool OnDrawItem(DRAWITEMSTRUCT* pDIS);

    static void SetHighVisibility(bool enabled);
    static void EnableDarkThemeForMenus(HWND hwnd);

private:
    static bool s_highVisibility;
    static void EnsureFonts();
};
