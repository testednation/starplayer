// TaskbarPlayerBar.cpp - True Windows In-Taskbar Player (@MAX Tray Player style)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include "TaskbarPlayerBar.h"

namespace {
const UINT_PTR kTimerSync = 1;
const UINT_PTR kTimerInfo = 2;

const UINT kMenuPlayPause    = 9501;
const UINT kMenuStop         = 9502;
const UINT kMenuPrev         = 9503;
const UINT kMenuNext         = 9504;
const UINT kMenuMute         = 9505;
const UINT kMenuOpenFile     = 9506;
const UINT kMenuCompact      = 9507;
const UINT kMenuPlayInfo     = 9508;
const UINT kMenuStartTaskbar = 9509;
const UINT kMenuResetPos     = 9510;
const UINT kMenuJplay        = 9511;
const UINT kMenuToggleMain   = 9512;
const UINT kMenuHideBar      = 9513;
const UINT kMenuExit         = 9514;
const UINT kMenuMiniSpec     = 9515;
const UINT kMenuLibrary      = 9516;
const UINT kMenuPlaylistBase = 9600; // 9600..9639
}

CTaskbarPlayerBar::CTaskbarPlayerBar() {
    LoadSettingsFromRegistry();
}

CTaskbarPlayerBar::~CTaskbarPlayerBar() {
    Destroy();
}

std::wstring CTaskbarPlayerBar::FormatTimeShort(double sec) {
    if (sec < 0.0) sec = 0.0;
    int s = (int)sec;
    int h = s / 3600;
    int m = (s / 60) % 60;
    int rem = s % 60;
    wchar_t buf[32];
    if (h > 0) swprintf_s(buf, L"%d:%02d:%02d", h, m, rem);
    else swprintf_s(buf, L"%02d:%02d", m, rem);
    return buf;
}

bool CTaskbarPlayerBar::DetectLightTaskbar() const {
    HKEY hKey = nullptr;
    DWORD light = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD cb = sizeof(DWORD);
        if (RegQueryValueExW(hKey, L"SystemUsesLightTheme", nullptr, nullptr, (LPBYTE)&light, &cb) != ERROR_SUCCESS) {
            light = 0;
        }
        RegCloseKey(hKey);
    }
    return (light != 0);
}

bool CTaskbarPlayerBar::IsFullscreenAppActive() const {
    typedef HRESULT (WINAPI *PFN_SHQueryUserNotificationState)(int*);
    HMODULE hShell = GetModuleHandleW(L"shell32.dll");
    if (hShell) {
        auto pfn = reinterpret_cast<PFN_SHQueryUserNotificationState>(
            GetProcAddress(hShell, "SHQueryUserNotificationState"));
        int quns = 5;
        if (pfn && SUCCEEDED(pfn(&quns)) && quns == 3 /* QUNS_RUNNING_D3D_FULL_SCREEN */) {
            return true;
        }
    }

    HWND hFg = GetForegroundWindow();
    if (hFg && hFg != m_hwndBar && hFg != m_hwndInfo && hFg != m_hOwner) {
        HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (hFg == hTaskbar) return false;
        wchar_t cls[64] = {};
        GetClassNameW(hFg, cls, 64);
        if (wcscmp(cls, L"Progman") != 0 && wcscmp(cls, L"WorkerW") != 0 &&
            wcscmp(cls, L"Shell_TrayWnd") != 0 && wcscmp(cls, L"Shell_SecondaryTrayWnd") != 0) {
            LONG style = GetWindowLongW(hFg, GWL_STYLE);
            // Only treat borderless/popup fullscreen windows as true fullscreen apps (not maximized normal windows)
            if ((style & WS_CAPTION) == 0) {
                RECT rcFg = {};
                if (GetWindowRect(hFg, &rcFg)) {
                    HMONITOR hMon = MonitorFromWindow(hFg, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi = { sizeof(mi) };
                    if (GetMonitorInfoW(hMon, &mi)) {
                        if (rcFg.left <= mi.rcMonitor.left && rcFg.top <= mi.rcMonitor.top &&
                            rcFg.right >= mi.rcMonitor.right && rcFg.bottom >= mi.rcMonitor.bottom) {
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

bool CTaskbarPlayerBar::Create(HINSTANCE hInst, HWND hOwner, const TaskbarBarCallbacks& cb) {
    if (m_hwndBar && IsWindow(m_hwndBar)) return true;
    m_hInst = hInst;
    m_hOwner = hOwner;
    m_cb = cb;

    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(hInst, L"StarPlayerTaskbarBar", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc = BarWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"StarPlayerTaskbarBar";
        RegisterClassExW(&wc);
    }

    WNDCLASSEXW wci = { sizeof(wci) };
    if (!GetClassInfoExW(hInst, L"StarPlayerPlayInfoPopup", &wci)) {
        wci = {};
        wci.cbSize = sizeof(wci);
        wci.style = CS_HREDRAW | CS_VREDRAW;
        wci.lpfnWndProc = InfoWndProc;
        wci.hInstance = hInst;
        wci.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wci.lpszClassName = L"StarPlayerPlayInfoPopup";
        RegisterClassExW(&wci);
    }

    m_hwndBar = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"StarPlayerTaskbarBar",
        L"StarPlayer Taskbar",
        WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
        0, 0, 320, 38,
        nullptr, nullptr, hInst, this);
    if (!m_hwndBar) return false;

    DragAcceptFiles(m_hwndBar, TRUE);

    m_hwndInfo = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        L"StarPlayerPlayInfoPopup",
        L"StarPlayer Play Info",
        WS_POPUP,
        0, 0, 310, 74,
        nullptr, nullptr, hInst, this);
    if (m_hwndInfo) {
        SetLayeredWindowAttributes(m_hwndInfo, 0, m_infoAlpha, LWA_ALPHA);
    }

    SetTimer(m_hwndBar, kTimerSync, 250, nullptr);
    return true;
}

void CTaskbarPlayerBar::Destroy() {
    if (m_hwndBar && IsWindow(m_hwndBar)) {
        KillTimer(m_hwndBar, kTimerSync);
        KillTimer(m_hwndBar, kTimerInfo);
        DestroyWindow(m_hwndBar);
    }
    m_hwndBar = nullptr;
    if (m_hwndInfo && IsWindow(m_hwndInfo)) {
        DestroyWindow(m_hwndInfo);
    }
    m_hwndInfo = nullptr;
    m_visible = false;
}

void CTaskbarPlayerBar::SetVisible(bool visible) {
    m_visible = visible;
    if (!m_hwndBar || !IsWindow(m_hwndBar)) return;
    if (m_visible) {
        m_hiddenForFullscreen = false;
        UpdatePositionAndZOrder();
        ShowWindow(m_hwndBar, SW_SHOWNOACTIVATE);
        InvalidateRect(m_hwndBar, nullptr, FALSE);
        if (m_showPlayInfo) {
            FlashPlayInfo(2600);
        }
    } else {
        HidePlayInfoNow();
        ShowWindow(m_hwndBar, SW_HIDE);
    }
}

void CTaskbarPlayerBar::SetCompactMode(bool compact) {
    m_compactMode = compact;
    SaveSettingsToRegistry();
    if (m_visible && m_hwndBar) {
        UpdatePositionAndZOrder();
        InvalidateRect(m_hwndBar, nullptr, FALSE);
    }
}

void CTaskbarPlayerBar::SetShowPlayInfo(bool show) {
    m_showPlayInfo = show;
    SaveSettingsToRegistry();
    if (!show) HidePlayInfoNow();
    else if (m_visible) FlashPlayInfo(2400);
}

void CTaskbarPlayerBar::SetShowMiniSpectrum(bool show) {
    m_showMiniSpectrum = show;
    SaveSettingsToRegistry();
    if (m_visible && m_hwndBar) {
        UpdatePositionAndZOrder();
        InvalidateRect(m_hwndBar, nullptr, FALSE);
    }
}

void CTaskbarPlayerBar::SetStartInTaskbar(bool enable) {
    m_startInTaskbar = enable;
    SaveSettingsToRegistry();
}

void CTaskbarPlayerBar::SetPlayInfoAlpha(BYTE alpha) {
    m_infoAlpha = (std::max)((BYTE)120, alpha);
    if (m_hwndInfo && IsWindow(m_hwndInfo)) {
        SetLayeredWindowAttributes(m_hwndInfo, 0, m_infoAlpha, LWA_ALPHA);
    }
    SaveSettingsToRegistry();
}

void CTaskbarPlayerBar::ResetHorizontalOffset() {
    m_customOffsetX = 0;
    SaveSettingsToRegistry();
    if (m_visible) UpdatePositionAndZOrder();
}

void CTaskbarPlayerBar::UpdateState(const TaskbarBarState& st) {
    bool titleChanged = (!st.title.empty() && st.title != m_lastTitle);
    m_state = st;
    if (st.coverBgra && !st.coverBgra->empty() && st.coverW > 0 && st.coverH > 0) {
        if (titleChanged || m_coverCopy.empty()) {
            m_coverCopy = *st.coverBgra;
            m_coverW = st.coverW;
            m_coverH = st.coverH;
        }
    } else if (titleChanged) {
        m_coverCopy.clear();
        m_coverW = m_coverH = 0;
    }
    if (titleChanged) {
        m_lastTitle = st.title;
        if (m_visible && m_showPlayInfo && !m_hiddenForFullscreen) {
            FlashPlayInfo(3500);
        }
    }
    if (m_visible && m_hwndBar && IsWindow(m_hwndBar)) {
        InvalidateRect(m_hwndBar, nullptr, FALSE);
    }
    if (m_hwndInfo && IsWindow(m_hwndInfo) && IsWindowVisible(m_hwndInfo)) {
        InvalidateRect(m_hwndInfo, nullptr, FALSE);
    }
}

void CTaskbarPlayerBar::FlashPlayInfo(DWORD durationMs) {
    if (!m_visible || !m_showPlayInfo || m_hiddenForFullscreen) return;
    if (!m_hwndInfo || !IsWindow(m_hwndInfo)) return;
    m_infoHideTick = GetTickCount() + durationMs;
    ShowPlayInfoNow(false);
    SetTimer(m_hwndBar, kTimerInfo, 200, nullptr);
}

void CTaskbarPlayerBar::ShowPlayInfoNow(bool pinnedByHover) {
    if (!m_hwndInfo || !IsWindow(m_hwndInfo) || !m_showPlayInfo || !m_visible || m_hiddenForFullscreen) return;
    m_infoHovered = pinnedByHover;
    UpdatePlayInfoPosition();
    ShowWindow(m_hwndInfo, SW_SHOWNOACTIVATE);
    InvalidateRect(m_hwndInfo, nullptr, FALSE);
}

void CTaskbarPlayerBar::HidePlayInfoNow() {
    m_infoHovered = false;
    m_infoHideTick = 0;
    if (m_hwndInfo && IsWindow(m_hwndInfo)) {
        ShowWindow(m_hwndInfo, SW_HIDE);
    }
    if (m_hwndBar && IsWindow(m_hwndBar)) {
        KillTimer(m_hwndBar, kTimerInfo);
    }
}

void CTaskbarPlayerBar::UpdatePositionAndZOrder() {
    if (!m_hwndBar || !IsWindow(m_hwndBar) || !m_visible) return;

    bool fsNow = IsFullscreenAppActive();
    if (fsNow) {
        if (!m_hiddenForFullscreen) {
            m_hiddenForFullscreen = true;
            HidePlayInfoNow();
            ShowWindow(m_hwndBar, SW_HIDE);
        }
        return;
    } else if (m_hiddenForFullscreen) {
        m_hiddenForFullscreen = false;
        ShowWindow(m_hwndBar, SW_SHOWNOACTIVATE);
    }

    m_lightTaskbar = DetectLightTaskbar();

    HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    RECT rcTaskbar = {};
    bool haveTaskbarRect = (hTaskbar && IsWindowVisible(hTaskbar) && GetWindowRect(hTaskbar, &rcTaskbar) &&
                            (rcTaskbar.right - rcTaskbar.left) > 50 && (rcTaskbar.bottom - rcTaskbar.top) > 16);
    if (!haveTaskbarRect) {
        // Fallback when taskbar is auto-hidden or running a custom shell (e.g. StarDesktop)
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        rcTaskbar = { 0, sh - 44, sw, sh };
    }

    int tbW = rcTaskbar.right - rcTaskbar.left;
    int tbH = rcTaskbar.bottom - rcTaskbar.top;
    bool isHorizontal = (tbW >= tbH);

    int barW = m_compactMode ? 144 : (m_showMiniSpectrum ? 368 : 336);
    int barH = isHorizontal ? (std::max)(28, (std::min)(tbH - 4, 44)) : 36;
    if (isHorizontal && barW > tbW - 120) barW = (std::max)(128, tbW - 120);

    int x = rcTaskbar.right - barW - 180;
    int y = rcTaskbar.top + (tbH - barH) / 2;

    if (haveTaskbarRect && isHorizontal) {
        HWND hTrayNotify = FindWindowExW(hTaskbar, nullptr, L"TrayNotifyWnd", nullptr);
        RECT rcTray = {};
        if (hTrayNotify && GetWindowRect(hTrayNotify, &rcTray) && rcTray.left > rcTaskbar.left + 80) {
            x = rcTray.left - barW - 8;
        }
    } else if (!isHorizontal) {
        // Vertical taskbar fallback: anchor cleanly at bottom-right work area
        barW = m_compactMode ? 144 : 300;
        x = rcTaskbar.left;
        y = rcTaskbar.bottom - barH - 60;
    }

    x += m_customOffsetX;
    if (isHorizontal) {
        int minX = rcTaskbar.left + 4;
        int maxX = rcTaskbar.right - barW - 4;
        if (x < minX) x = minX;
        if (x > maxX) x = maxX;
    }

    SetWindowPos(m_hwndBar, HWND_TOPMOST, x, y, barW, barH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (m_hwndInfo && IsWindowVisible(m_hwndInfo)) {
        UpdatePlayInfoPosition();
    }
}

void CTaskbarPlayerBar::UpdatePlayInfoPosition() {
    if (!m_hwndBar || !m_hwndInfo) return;
    RECT rcBar = {};
    GetWindowRect(m_hwndBar, &rcBar);
    bool hasCover = (!m_coverCopy.empty() && m_coverW > 0 && m_coverH > 0);
    int infoW = hasCover ? 378 : 334;
    int infoH = m_state.audioBadge.empty() ? 86 : 104;

    HMONITOR hMon = MonitorFromWindow(m_hwndBar, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(hMon, &mi);

    int x = rcBar.right - infoW;
    if (x < mi.rcMonitor.left + 8) x = mi.rcMonitor.left + 8;
    if (x + infoW > mi.rcMonitor.right - 8) x = mi.rcMonitor.right - infoW - 8;

    int y = rcBar.top - infoH - 8;
    if (y < mi.rcMonitor.top + 8) {
        y = rcBar.bottom + 8; // Top taskbar: show below bar
    }

    SetWindowPos(m_hwndInfo, HWND_TOPMOST, x, y, infoW, infoH, SWP_NOACTIVATE);
}

void CTaskbarPlayerBar::ComputeLayout(int w, int h) {
    int cy = h / 2;
    auto mkR = [&](int x, int bw, int bh) {
        RECT r = { x, cy - bh / 2, x + bw, cy + bh / 2 };
        return r;
    };

    int bx = 3;
    m_rcGrip = mkR(bx, 10, h - 8); bx += 11;

    int btnSz = (std::min)(24, h - 6);
    m_rcPrev = mkR(bx, btnSz, btnSz); bx += btnSz + 1;
    m_rcPlay = mkR(bx, btnSz + 2, btnSz); bx += btnSz + 3;
    if (!m_compactMode) {
        m_rcStop = mkR(bx, btnSz, btnSz); bx += btnSz + 1;
    } else {
        m_rcStop = {};
    }
    m_rcNext = mkR(bx, btnSz, btnSz); bx += btnSz + 4;

    int rx = w - 4;
    m_rcRestore = mkR(rx - 22, 22, btnSz); rx -= 23;
    m_rcMenu    = mkR(rx - 22, 22, btnSz); rx -= 23;
    if (!m_compactMode) {
        m_rcMute = mkR(rx - 22, 22, btnSz); rx -= 25;
        if (m_showMiniSpectrum) rx -= 34; // reserve 32px for 8-bar mini-spectrum LED meter
        if (rx > bx + 36) {
            m_rcSeek = { bx + 2, h - 11, rx - 4, h - 2 };
        } else {
            m_rcSeek = {};
        }
    } else {
        m_rcMute = {};
        m_rcSeek = {};
    }
}

int CTaskbarPlayerBar::HitTest(int x, int y) const {
    POINT pt = { x, y };
    if (PtInRect(&m_rcGrip, pt))    return 0;
    if (PtInRect(&m_rcPrev, pt))    return 1;
    if (PtInRect(&m_rcPlay, pt))    return 2;
    if (PtInRect(&m_rcStop, pt))    return 3;
    if (PtInRect(&m_rcNext, pt))    return 4;
    if (PtInRect(&m_rcSeek, pt))    return 5;
    if (PtInRect(&m_rcMute, pt))    return 6;
    if (PtInRect(&m_rcMenu, pt))    return 7;
    if (PtInRect(&m_rcRestore, pt)) return 8;
    return -1;
}

void CTaskbarPlayerBar::PaintBar(HDC hdc, int w, int h) {
    ComputeLayout(w, h);

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP hBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, hBmp);

    // Palette matching Windows 10/11 Light or Dark Taskbar
    COLORREF cBg      = m_lightTaskbar ? RGB(238, 242, 248) : RGB(24, 27, 34);
    COLORREF cBorder  = m_lightTaskbar ? RGB(196, 206, 220) : RGB(52, 60, 74);
    COLORREF cHover   = m_lightTaskbar ? RGB(214, 224, 238) : RGB(44, 52, 68);
    COLORREF cText    = m_lightTaskbar ? RGB(24, 28, 36)    : RGB(232, 238, 248);
    COLORREF cSubText = m_lightTaskbar ? RGB(85, 98, 118)   : RGB(150, 165, 188);
    COLORREF cAccent  = RGB(0, 162, 255);
    COLORREF cTrackBg = m_lightTaskbar ? RGB(194, 204, 218) : RGB(56, 64, 80);

    RECT rcFull = { 0, 0, w, h };
    HBRUSH hBg = CreateSolidBrush(cBg);
    FillRect(memDC, &rcFull, hBg);
    DeleteObject(hBg);

    // Sleek rounded outline
    HPEN hBrdPen = CreatePen(PS_SOLID, 1, cBorder);
    HGDIOBJ oldPen = SelectObject(memDC, hBrdPen);
    HGDIOBJ oldBr = SelectObject(memDC, GetStockObject(NULL_BRUSH));
    RoundRect(memDC, 0, 0, w, h, 8, 8);
    SelectObject(memDC, oldBr);
    SelectObject(memDC, oldPen);
    DeleteObject(hBrdPen);

    // Left 6-dot drag grip
    HBRUSH hGrip = CreateSolidBrush(m_hoverBtn == 0 ? cAccent : cSubText);
    int gx = m_rcGrip.left + 2;
    int gy0 = (h / 2) - 5;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 2; ++col) {
            RECT dot = { gx + col * 4, gy0 + row * 4, gx + col * 4 + 2, gy0 + row * 4 + 2 };
            FillRect(memDC, &dot, hGrip);
        }
    }
    DeleteObject(hGrip);

    SetBkMode(memDC, TRANSPARENT);
    HFONT hSym = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI Symbol");
    HGDIOBJ oldFont = SelectObject(memDC, hSym);

    auto drawBtn = [&](const RECT& rc, const wchar_t* glyph, int btnIdx, bool isAccent) {
        if (rc.right <= rc.left) return;
        if (m_hoverBtn == btnIdx) {
            HBRUSH hHov = CreateSolidBrush(cHover);
            HPEN hNull = (HPEN)GetStockObject(NULL_PEN);
            HGDIOBJ ob = SelectObject(memDC, hHov);
            HGDIOBJ op = SelectObject(memDC, hNull);
            RoundRect(memDC, rc.left, rc.top, rc.right, rc.bottom, 6, 6);
            SelectObject(memDC, ob);
            SelectObject(memDC, op);
            DeleteObject(hHov);
        }
        SetTextColor(memDC, isAccent ? cAccent : cText);
        RECT r = rc;
        DrawTextW(memDC, glyph, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    };

    drawBtn(m_rcPrev,    L"\x23EE", 1, false);
    drawBtn(m_rcPlay,    m_state.isPlaying ? L"\x23F8" : L"\x25B6", 2, true);
    drawBtn(m_rcStop,    L"\x23F9", 3, false);
    drawBtn(m_rcNext,    L"\x23ED", 4, false);
    drawBtn(m_rcMute,    m_state.isMuted ? L"\xD83D\xDD07" : L"\xD83D\xDD0A", 6, m_state.isMuted);
    drawBtn(m_rcMenu,    L"\x2630", 7, false);
    drawBtn(m_rcRestore, L"\x2922", 8, false);

    // Center Track Title + Time + Seek Bar (Normal mode)
    if (!m_compactMode && m_rcSeek.right > m_rcSeek.left + 20) {
        HFONT hTitleFont = CreateFontW(-11, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        SelectObject(memDC, hTitleFont);

        std::wstring timeTxt = FormatTimeShort(m_state.currentSec);
        int timeW = 36;
        RECT rcTitle = { m_rcSeek.left, 3, m_rcSeek.right - timeW - 2, h - 11 };
        RECT rcTime  = { m_rcSeek.right - timeW, 3, m_rcSeek.right, h - 11 };

        std::wstring title = m_state.title.empty() ? L"StarPlayer Ready" : m_state.title;
        SetTextColor(memDC, cText);
        DrawTextW(memDC, title.c_str(), -1, &rcTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        SetTextColor(memDC, cSubText);
        DrawTextW(memDC, timeTxt.c_str(), -1, &rcTime, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        DeleteObject(hTitleFont);

        // Progress Track
        int barY = (m_rcSeek.top + m_rcSeek.bottom) / 2;
        RECT rcTrk = { m_rcSeek.left, barY - 2, m_rcSeek.right, barY + 2 };
        HBRUSH hTrk = CreateSolidBrush(cTrackBg);
        FillRect(memDC, &rcTrk, hTrk);
        DeleteObject(hTrk);

        double ratio = m_scrubbing ? m_scrubRatio
            : ((m_state.durationSec > 0.1) ? (std::max)(0.0, (std::min)(1.0, m_state.currentSec / m_state.durationSec)) : 0.0);
        int fillW = (int)((m_rcSeek.right - m_rcSeek.left) * ratio);
        if (fillW > 0) {
            RECT rcFill = { m_rcSeek.left, barY - 2, m_rcSeek.left + fillW, barY + 2 };
            HBRUSH hFill = CreateSolidBrush(cAccent);
            FillRect(memDC, &rcFill, hFill);
            DeleteObject(hFill);
        }
        if (m_hoverBtn == 5 || m_scrubbing) {
            int tx = m_rcSeek.left + fillW;
            HBRUSH hTh = CreateSolidBrush(cText);
            HGDIOBJ ob = SelectObject(memDC, hTh);
            HGDIOBJ op = SelectObject(memDC, GetStockObject(NULL_PEN));
            Ellipse(memDC, tx - 4, barY - 4, tx + 4, barY + 4);
            SelectObject(memDC, ob);
            SelectObject(memDC, op);
            DeleteObject(hTh);
        }
    }

    // Live 8-bar Mini-Spectrum LED Meter (between Seek area and Mute button)
    if (!m_compactMode && m_showMiniSpectrum && m_rcMute.left > m_rcSeek.right + 28) {
        int sx0 = m_rcSeek.right + 4;
        int maxH = (std::max)(8, h - 12);
        int baseBot = h - 6;
        for (int b = 0; b < 8; ++b) {
            float lvl = m_state.isPlaying ? (std::max)(0.08f, (std::min)(1.0f, m_state.spectrum8[b])) : 0.08f;
            int bh = (std::max)(2, (int)(lvl * maxH));
            COLORREF cBar = (lvl > 0.78f) ? RGB(255, 110, 65) : (lvl > 0.45f ? RGB(0, 210, 255) : RGB(40, 220, 150));
            RECT rb = { sx0 + b * 4, baseBot - bh, sx0 + b * 4 + 3, baseBot };
            HBRUSH hB = CreateSolidBrush(cBar);
            FillRect(memDC, &rb, hB);
            DeleteObject(hB);
        }
    }

    SelectObject(memDC, oldFont);
    DeleteObject(hSym);

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(memDC);
}

void CTaskbarPlayerBar::PaintPlayInfo(HDC hdc, int w, int h) {
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP hBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, hBmp);

    RECT rcFull = { 0, 0, w, h };
    HBRUSH hBg = CreateSolidBrush(RGB(16, 20, 28));
    FillRect(memDC, &rcFull, hBg);
    DeleteObject(hBg);

    HPEN hBrd = CreatePen(PS_SOLID, 1, RGB(0, 145, 235));
    HGDIOBJ oldP = SelectObject(memDC, hBrd);
    HGDIOBJ oldB = SelectObject(memDC, GetStockObject(NULL_BRUSH));
    Rectangle(memDC, 0, 0, w, h);
    SelectObject(memDC, oldB);
    SelectObject(memDC, oldP);
    DeleteObject(hBrd);

    // Top accent strip
    RECT rcTop = { 1, 1, w - 1, 3 };
    HBRUSH hAcc = CreateSolidBrush(RGB(0, 175, 255));
    FillRect(memDC, &rcTop, hAcc);
    DeleteObject(hAcc);

    SetBkMode(memDC, TRANSPARENT);
    HFONT hTitle = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT hSmall = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldF = SelectObject(memDC, hTitle);

    bool hasCover = (!m_coverCopy.empty() && m_coverW > 0 && m_coverH > 0);
    int tx = 12;
    if (hasCover) {
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = m_coverW;
        bmi.bmiHeader.biHeight = -m_coverH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(memDC, HALFTONE);
        StretchDIBits(memDC, 10, 12, 62, 62, 0, 0, m_coverW, m_coverH,
                      m_coverCopy.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        tx = 82;
    }

    std::wstring title = m_state.title.empty() ? L"StarPlayer (No Media Loaded)" : m_state.title;
    RECT rcT = { tx, 8, w - 12, 28 };
    SetTextColor(memDC, RGB(242, 246, 255));
    DrawTextW(memDC, title.c_str(), -1, &rcT, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    SelectObject(memDC, hSmall);
    wchar_t meta[128];
    int volPct = m_state.isMuted ? 0 : (int)(m_state.volume * 100.0f + 0.5f);
    if (m_state.playlistCount > 0 && m_state.playlistIndex >= 0) {
        swprintf_s(meta, L"%s  %s / %s   |   Track %d/%d   |   Vol %d%%%s",
            m_state.isPlaying ? L"\x25B6" : L"\x23F8",
            FormatTimeShort(m_state.currentSec).c_str(),
            FormatTimeShort(m_state.durationSec).c_str(),
            m_state.playlistIndex + 1, m_state.playlistCount,
            volPct, m_state.isMuted ? L" (Muted)" : L"");
    } else {
        swprintf_s(meta, L"%s  %s / %s   |   Vol %d%%%s",
            m_state.isPlaying ? L"\x25B6" : L"\x23F8",
            FormatTimeShort(m_state.currentSec).c_str(),
            FormatTimeShort(m_state.durationSec).c_str(),
            volPct, m_state.isMuted ? L" (Muted)" : L"");
    }
    RECT rcM = { tx, 30, w - 12, 46 };
    SetTextColor(memDC, RGB(156, 185, 222));
    DrawTextW(memDC, meta, -1, &rcM, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // Slim progress bar
    RECT rcProgBg = { tx, 50, w - 12, 55 };
    HBRUSH hPB = CreateSolidBrush(RGB(44, 52, 68));
    FillRect(memDC, &rcProgBg, hPB);
    DeleteObject(hPB);
    if (m_state.durationSec > 0.1) {
        double r = (std::max)(0.0, (std::min)(1.0, m_state.currentSec / m_state.durationSec));
        int fw = (int)((w - 12 - tx) * r);
        if (fw > 0) {
            RECT rcPF = { tx, 50, tx + fw, 55 };
            HBRUSH hPF = CreateSolidBrush(RGB(0, 175, 255));
            FillRect(memDC, &rcPF, hPF);
            DeleteObject(hPF);
        }
    }

    // Clickable Star Ratings (1..5) & Favorite Heart row
    int ry = 60;
    for (int s = 0; s < 5; ++s) {
        m_rcInfoStars[s] = { tx + s * 18, ry, tx + s * 18 + 16, ry + 18 };
        SetTextColor(memDC, (s < m_state.rating) ? RGB(255, 205, 45) : RGB(86, 98, 118));
        DrawTextW(memDC, (s < m_state.rating) ? L"\x2605" : L"\x2606", -1, &m_rcInfoStars[s], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    m_rcInfoFav = { tx + 102, ry, tx + 178, ry + 18 };
    SetTextColor(memDC, m_state.isFavorite ? RGB(255, 88, 128) : RGB(130, 145, 168));
    DrawTextW(memDC, m_state.isFavorite ? L"\x2665 Favorite" : L"\x2661 Favorite", -1, &m_rcInfoFav, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (!m_state.audioBadge.empty()) {
        RECT rcBadge = { tx, 82, w - 12, 98 };
        SetTextColor(memDC, RGB(110, 232, 180));
        DrawTextW(memDC, m_state.audioBadge.c_str(), -1, &rcBadge, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    SelectObject(memDC, oldF);
    DeleteObject(hTitle);
    DeleteObject(hSmall);

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(memDC);
}

void CTaskbarPlayerBar::ShowQuickMediaMenu(int screenX, int screenY) {
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;

    AppendMenuW(hMenu, MF_STRING, kMenuPlayPause, m_state.isPlaying ? L"Pause" : L"Play");
    AppendMenuW(hMenu, MF_STRING, kMenuStop, L"Stop");
    AppendMenuW(hMenu, MF_STRING, kMenuPrev, L"Previous Track");
    AppendMenuW(hMenu, MF_STRING, kMenuNext, L"Next Track");
    AppendMenuW(hMenu, m_state.isMuted ? (MF_STRING | MF_CHECKED) : MF_STRING, kMenuMute, L"Mute");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, kMenuOpenFile, L"Open Media File...");
    AppendMenuW(hMenu, MF_STRING, kMenuLibrary,  L"Smart Media Library...");

    // Start-menu style playlist browser submenu
    if (m_cb.getPlaylist) {
        auto list = m_cb.getPlaylist(m_cb.user);
        if (!list.empty()) {
            HMENU hPl = CreatePopupMenu();
            int count = (std::min)((int)list.size(), 36);
            for (int i = 0; i < count; ++i) {
                std::wstring name = std::filesystem::path(list[i]).filename().wstring();
                if (name.size() > 48) name = name.substr(0, 46) + L"...";
                UINT flags = MF_STRING | ((i == m_state.playlistIndex) ? MF_CHECKED : 0);
                AppendMenuW(hPl, flags, kMenuPlaylistBase + i, name.c_str());
            }
            AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hPl, L"My Playlist (Quick Jump)");
        }
    }

    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, m_compactMode ? (MF_STRING | MF_CHECKED) : MF_STRING, kMenuCompact, L"Compact Taskbar Bar (Icons Only)");
    AppendMenuW(hMenu, m_showMiniSpectrum ? (MF_STRING | MF_CHECKED) : MF_STRING, kMenuMiniSpec, L"Mini-Spectrum LED Meter in Taskbar");
    AppendMenuW(hMenu, m_showPlayInfo ? (MF_STRING | MF_CHECKED) : MF_STRING, kMenuPlayInfo, L"Floating \"Play Info\" Popup");
    AppendMenuW(hMenu, m_startInTaskbar ? (MF_STRING | MF_CHECKED) : MF_STRING, kMenuStartTaskbar, L"Show Taskbar Player on Startup");
    if (m_customOffsetX != 0) {
        AppendMenuW(hMenu, MF_STRING, kMenuResetPos, L"Reset Taskbar Position (Beside Clock)");
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, kMenuJplay, L"JPLAY Audiophile Engine...");
    bool mainVis = m_cb.isMainWindowVisible ? m_cb.isMainWindowVisible(m_cb.user) : true;
    AppendMenuW(hMenu, MF_STRING, kMenuToggleMain, mainVis ? L"Hide Main Window (Keep Taskbar Player)" : L"Show Main StarPlayer Window");
    AppendMenuW(hMenu, MF_STRING, kMenuHideBar, L"Close Taskbar Player Bar");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, kMenuExit, L"Exit StarPlayer");

    SetForegroundWindow(m_hwndBar);
    UINT cmd = (UINT)TrackPopupMenuEx(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
                                      screenX, screenY, m_hwndBar, nullptr);
    DestroyMenu(hMenu);

    if (cmd == kMenuPlayPause && m_cb.onTogglePlay) m_cb.onTogglePlay(m_cb.user);
    else if (cmd == kMenuStop && m_cb.onStop) m_cb.onStop(m_cb.user);
    else if (cmd == kMenuPrev && m_cb.onPrev) m_cb.onPrev(m_cb.user);
    else if (cmd == kMenuNext && m_cb.onNext) m_cb.onNext(m_cb.user);
    else if (cmd == kMenuMute && m_cb.onToggleMute) m_cb.onToggleMute(m_cb.user);
    else if (cmd == kMenuOpenFile && m_cb.onOpenFile) m_cb.onOpenFile(m_cb.user);
    else if (cmd == kMenuLibrary && m_cb.onOpenLibrary) m_cb.onOpenLibrary(m_cb.user);
    else if (cmd == kMenuCompact) SetCompactMode(!m_compactMode);
    else if (cmd == kMenuMiniSpec) SetShowMiniSpectrum(!m_showMiniSpectrum);
    else if (cmd == kMenuPlayInfo) SetShowPlayInfo(!m_showPlayInfo);
    else if (cmd == kMenuStartTaskbar) SetStartInTaskbar(!m_startInTaskbar);
    else if (cmd == kMenuResetPos) ResetHorizontalOffset();
    else if (cmd == kMenuJplay && m_cb.onOpenJplay) m_cb.onOpenJplay(m_cb.user);
    else if (cmd == kMenuToggleMain && m_cb.onToggleMainWindow) m_cb.onToggleMainWindow(m_cb.user);
    else if (cmd == kMenuHideBar && m_cb.onHideBar) m_cb.onHideBar(m_cb.user);
    else if (cmd == kMenuExit && m_cb.onExitApp) m_cb.onExitApp(m_cb.user);
    else if (cmd >= kMenuPlaylistBase && cmd < kMenuPlaylistBase + 40 && m_cb.onPlayIndex) {
        m_cb.onPlayIndex(m_cb.user, (int)(cmd - kMenuPlaylistBase));
    }
}

LRESULT CALLBACK CTaskbarPlayerBar::BarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    CTaskbarPlayerBar* self = reinterpret_cast<CTaskbarPlayerBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<CTaskbarPlayerBar*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        return TRUE;
    }
    return self ? self->HandleBarMsg(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK CTaskbarPlayerBar::InfoWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    CTaskbarPlayerBar* self = reinterpret_cast<CTaskbarPlayerBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<CTaskbarPlayerBar*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        return TRUE;
    }
    if (msg == WM_PAINT && self) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        self->PaintPlayInfo(hdc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_LBUTTONDOWN && self) {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        for (int s = 0; s < 5; ++s) {
            if (PtInRect(&self->m_rcInfoStars[s], pt) && self->m_cb.onSetRating) {
                self->m_cb.onSetRating(self->m_cb.user, s + 1);
                return 0;
            }
        }
        if (PtInRect(&self->m_rcInfoFav, pt) && self->m_cb.onToggleFavorite) {
            self->m_cb.onToggleFavorite(self->m_cb.user);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CTaskbarPlayerBar::HandleBarMsg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        PaintBar(hdc, rc.right - rc.left, rc.bottom - rc.top);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerSync && m_visible && !m_draggingBar) {
            UpdatePositionAndZOrder();
        } else if (wParam == kTimerInfo) {
            if (!m_infoHovered && m_infoHideTick != 0 && GetTickCount() >= m_infoHideTick) {
                HidePlayInfoNow();
            }
        }
        return 0;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lParam);
        int y = GET_Y_LPARAM(lParam);
        if (!m_mouseTracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            m_mouseTracking = true;
            if (m_showPlayInfo) ShowPlayInfoNow(true);
        }
        if (m_draggingBar) {
            POINT pt; GetCursorPos(&pt);
            m_customOffsetX = m_dragStartOffsetX + (pt.x - m_dragStartScreenX);
            UpdatePositionAndZOrder();
            return 0;
        }
        if (m_scrubbing && m_rcSeek.right > m_rcSeek.left) {
            int barW = (int)(m_rcSeek.right - m_rcSeek.left);
            m_scrubRatio = (double)(std::max)(0, (std::min)((int)(x - m_rcSeek.left), barW)) / (double)barW;
            if (m_cb.onSeekRatio) m_cb.onSeekRatio(m_cb.user, m_scrubRatio);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        int hit = HitTest(x, y);
        if (hit != m_hoverBtn) {
            m_hoverBtn = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        m_mouseTracking = false;
        m_hoverBtn = -1;
        m_infoHovered = false;
        if (m_infoHideTick == 0) HidePlayInfoNow();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDBLCLK: {
        int hit = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (hit == 0) {
            ResetHorizontalOffset();
        } else if (m_cb.onToggleMainWindow) {
            m_cb.onToggleMainWindow(m_cb.user);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lParam);
        int y = GET_Y_LPARAM(lParam);
        int hit = HitTest(x, y);
        if (hit == 0) {
            m_draggingBar = true;
            POINT pt; GetCursorPos(&pt);
            m_dragStartScreenX = pt.x;
            m_dragStartOffsetX = m_customOffsetX;
            SetCapture(hwnd);
        } else if (hit == 1 && m_cb.onPrev) {
            m_cb.onPrev(m_cb.user);
        } else if (hit == 2 && m_cb.onTogglePlay) {
            m_cb.onTogglePlay(m_cb.user);
        } else if (hit == 3 && m_cb.onStop) {
            m_cb.onStop(m_cb.user);
        } else if (hit == 4 && m_cb.onNext) {
            m_cb.onNext(m_cb.user);
        } else if (hit == 5 && m_rcSeek.right > m_rcSeek.left) {
            m_scrubbing = true;
            SetCapture(hwnd);
            int barW = (int)(m_rcSeek.right - m_rcSeek.left);
            m_scrubRatio = (double)(std::max)(0, (std::min)((int)(x - m_rcSeek.left), barW)) / (double)barW;
            if (m_cb.onSeekRatio) m_cb.onSeekRatio(m_cb.user, m_scrubRatio);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (hit == 6 && m_cb.onToggleMute) {
            m_cb.onToggleMute(m_cb.user);
        } else if (hit == 7) {
            POINT pt; GetCursorPos(&pt);
            ShowQuickMediaMenu(pt.x, pt.y);
        } else if (hit == 8 && m_cb.onToggleMainWindow) {
            m_cb.onToggleMainWindow(m_cb.user);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (m_draggingBar) {
            m_draggingBar = false;
            ReleaseCapture();
            SaveSettingsToRegistry();
        }
        if (m_scrubbing) {
            m_scrubbing = false;
            ReleaseCapture();
        }
        return 0;
    case WM_RBUTTONUP: {
        POINT pt; GetCursorPos(&pt);
        ShowQuickMediaMenu(pt.x, pt.y);
        return 0;
    }
    case WM_MBUTTONUP:
        SetCompactMode(!m_compactMode);
        return 0;
    case WM_MOUSEWHEEL: {
        short delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (m_cb.onVolumeDelta) {
            m_cb.onVolumeDelta(m_cb.user, delta > 0 ? 0.05f : -0.05f);
            FlashPlayInfo(1800);
        }
        return 0;
    }
    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wParam);
        wchar_t path[MAX_PATH] = {};
        if (DragQueryFileW(hDrop, 0, path, MAX_PATH) && path[0] && m_cb.onDropFile) {
            m_cb.onDropFile(m_cb.user, path);
        }
        DragFinish(hDrop);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CTaskbarPlayerBar::LoadSettingsFromRegistry() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\TaskbarBar", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        auto readDw = [&](const wchar_t* name, DWORD defVal) -> DWORD {
            DWORD val = defVal, cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, name, nullptr, nullptr, (LPBYTE)&val, &cb) == ERROR_SUCCESS)
                return val;
            return defVal;
        };
        m_compactMode      = (readDw(L"CompactMode", 0) != 0);
        m_showMiniSpectrum = (readDw(L"ShowMiniSpectrum", 1) != 0);
        m_showPlayInfo     = (readDw(L"ShowPlayInfo", 1) != 0);
        m_startInTaskbar = (readDw(L"StartInTaskbar", 0) != 0);
        m_infoAlpha      = (BYTE)(std::max)((DWORD)120, (std::min)((DWORD)255, readDw(L"PlayInfoAlpha", 236)));
        m_customOffsetX  = (int)readDw(L"OffsetX", 0);
        RegCloseKey(hKey);
    }
}

void CTaskbarPlayerBar::SaveSettingsToRegistry() {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\TaskbarBar", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        auto writeDw = [&](const wchar_t* name, DWORD val) {
            RegSetValueExW(hKey, name, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        };
        writeDw(L"CompactMode",      m_compactMode ? 1 : 0);
        writeDw(L"ShowMiniSpectrum", m_showMiniSpectrum ? 1 : 0);
        writeDw(L"ShowPlayInfo",     m_showPlayInfo ? 1 : 0);
        writeDw(L"StartInTaskbar", m_startInTaskbar ? 1 : 0);
        writeDw(L"PlayInfoAlpha",  (DWORD)m_infoAlpha);
        writeDw(L"OffsetX",        (DWORD)m_customOffsetX);
        RegCloseKey(hKey);
    }
}
