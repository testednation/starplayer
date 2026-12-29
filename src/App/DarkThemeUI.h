#pragma once
#include <windows.h>
#include <commctrl.h>
#include <string>

// Shared modern dark UI design tokens and owner-drawn Win32 control helpers
// for StarPlayer dialogs (zero external dependencies, XP/10/11/Wine safe).
namespace DarkUI {

// Midnight Onyx + Electric Cyan / Amber palette
inline constexpr COLORREF kBgWindow       = RGB(17, 20, 27);   // #11141B
inline constexpr COLORREF kBgCard         = RGB(24, 29, 39);   // #181D27
inline constexpr COLORREF kBgSurface      = RGB(31, 38, 52);   // #1F2634
inline constexpr COLORREF kBgSurfaceHover = RGB(42, 52, 71);   // #2A3447
inline constexpr COLORREF kBgSurfacePress = RGB(23, 29, 41);   // #171D29
inline constexpr COLORREF kBgInput        = RGB(13, 16, 23);   // #0D1017
inline constexpr COLORREF kBorderSubtle   = RGB(48, 58, 78);   // #303A4E
inline constexpr COLORREF kBorderStrong   = RGB(74, 90, 120);  // #4A5A78

inline constexpr COLORREF kAccentCyan     = RGB(14, 165, 233); // #0EA5E9
inline constexpr COLORREF kAccentCyanHov  = RGB(56, 189, 248); // #38BDF8
inline constexpr COLORREF kAccentCyanPrs  = RGB(2, 132, 199);  // #0284C7
inline constexpr COLORREF kAccentAmber    = RGB(245, 183, 38); // #F5B726
inline constexpr COLORREF kAccentGreen    = RGB(34, 197, 94);  // #22C55E
inline constexpr COLORREF kAccentGreenHov = RGB(74, 222, 128); // #4ADE80
inline constexpr COLORREF kAccentDanger   = RGB(220, 68, 68);  // #DC4444
inline constexpr COLORREF kAccentDangerHv = RGB(239, 92, 92);  // #EF5C5C

inline constexpr COLORREF kTextPrimary    = RGB(241, 245, 249);// #F1F5F9
inline constexpr COLORREF kTextSecondary  = RGB(164, 178, 200);// #A4B2C8
inline constexpr COLORREF kTextMuted      = RGB(114, 128, 152);// #728098
inline constexpr COLORREF kTextAccent     = RGB(72, 206, 255); // #48CEFF

enum class ButtonVariant {
    Secondary = 0,
    Primary   = 1,
    Success   = 2,
    Danger    = 3,
    Subtle    = 4
};

// Apply Windows 10/11 immersive dark title bar via runtime dwmapi lookup.
void ApplyDarkTitleBar(HWND hwnd);

// Create a modern rounded owner-drawn button with smooth hover/press states.
HWND CreateButton(HWND parent, int id, const wchar_t* text,
                  int x, int y, int w, int h,
                  ButtonVariant variant = ButtonVariant::Secondary,
                  HFONT font = nullptr);

// Convert an existing standard Win32 pushbutton into a styled DarkUI button.
void StyleButton(HWND hBtn, ButtonVariant variant = ButtonVariant::Secondary, HFONT font = nullptr);

// Handle WM_DRAWITEM for any button created/styled with DarkUI.
// Returns true if the item was painted.
bool HandleDrawButton(const DRAWITEMSTRUCT* dis);

// Draw a rounded card panel with 1px subtle border.
void DrawCard(HDC hdc, const RECT& rc, COLORREF fill = kBgCard,
              COLORREF border = kBorderSubtle, int radius = 8);

// Draw a gradient header banner at top of a dialog.
void DrawDialogHeader(HDC hdc, int width, int height,
                      const wchar_t* title, const wchar_t* subtitle,
                      const wchar_t* rightBadge = nullptr,
                      HFONT titleFont = nullptr, HFONT subFont = nullptr);

// Create professional UI / display / monospace fonts via StarFont (caller deletes on WM_DESTROY).
HFONT MakeFont(int pixelHeight, int weight = FW_NORMAL, const wchar_t* face = nullptr);
HFONT MakeDisplayFont(int pixelHeight, int weight = FW_SEMIBOLD);
HFONT MakeMonoFont(int pixelHeight, int weight = FW_MEDIUM);

} // namespace DarkUI
