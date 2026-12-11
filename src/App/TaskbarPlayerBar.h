#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

// True In-Taskbar Player Bar (@MAX Tray Player style):
// - Lives directly inside the Windows Taskbar (Shell_TrayWnd), aligned beside TrayNotifyWnd
// - Normal & Compact (minimized) modes, light/dark Windows taskbar theme matching
// - Non-focus-stealing (WS_EX_NOACTIVATE), auto-hides during fullscreen apps
// - Click/drag seek bar, scroll-wheel volume, drag-and-drop media files, horizontal drag reposition
// - Floating translucent "Play Info" card (hover / track-change / volume feedback)
// - Start-menu style Quick Media / Playlist popup menu

struct TaskbarBarState {
    bool isPlaying = false;
    bool isMuted = false;
    float volume = 1.0f;
    double currentSec = 0.0;
    double durationSec = 0.0;
    std::wstring title;
    std::wstring audioBadge; // e.g. "JPLAY ULTRAstream • Exclusive • 96kHz/24-bit • RAM"
    int playlistIndex = -1;
    int playlistCount = 0;
    float spectrum8[8] = {};
    int rating = 0;          // 0..5 stars
    bool isFavorite = false;
    const std::vector<uint8_t>* coverBgra = nullptr;
    int coverW = 0;
    int coverH = 0;
};

struct TaskbarBarCallbacks {
    void (*onTogglePlay)(void* user) = nullptr;
    void (*onStop)(void* user) = nullptr;
    void (*onPrev)(void* user) = nullptr;
    void (*onNext)(void* user) = nullptr;
    void (*onToggleMute)(void* user) = nullptr;
    void (*onVolumeDelta)(void* user, float delta) = nullptr;
    void (*onSeekRatio)(void* user, double ratio) = nullptr;
    void (*onToggleMainWindow)(void* user) = nullptr;
    void (*onOpenFile)(void* user) = nullptr;
    void (*onOpenLibrary)(void* user) = nullptr;
    void (*onPlayIndex)(void* user, int idx) = nullptr;
    void (*onDropFile)(void* user, const std::wstring& path) = nullptr;
    void (*onOpenJplay)(void* user) = nullptr;
    void (*onSetRating)(void* user, int stars) = nullptr;
    void (*onToggleFavorite)(void* user) = nullptr;
    void (*onHideBar)(void* user) = nullptr;
    void (*onExitApp)(void* user) = nullptr;
    std::vector<std::wstring> (*getPlaylist)(void* user) = nullptr;
    bool (*isMainWindowVisible)(void* user) = nullptr;
    void* user = nullptr;
};

class CTaskbarPlayerBar {
public:
    CTaskbarPlayerBar();
    ~CTaskbarPlayerBar();

    bool Create(HINSTANCE hInst, HWND hOwner, const TaskbarBarCallbacks& cb);
    void Destroy();

    void SetVisible(bool visible);
    bool IsVisible() const { return m_visible; }

    void SetCompactMode(bool compact);
    bool IsCompactMode() const { return m_compactMode; }

    void SetShowPlayInfo(bool show);
    bool IsShowPlayInfo() const { return m_showPlayInfo; }

    void SetShowMiniSpectrum(bool show);
    bool IsShowMiniSpectrum() const { return m_showMiniSpectrum; }

    void SetStartInTaskbar(bool enable);
    bool IsStartInTaskbar() const { return m_startInTaskbar; }

    void SetPlayInfoAlpha(BYTE alpha);
    BYTE GetPlayInfoAlpha() const { return m_infoAlpha; }

    void ResetHorizontalOffset();

    void UpdateState(const TaskbarBarState& st);
    void FlashPlayInfo(DWORD durationMs = 3200);

    void LoadSettingsFromRegistry();
    void SaveSettingsToRegistry();

private:
    HINSTANCE m_hInst = nullptr;
    HWND m_hOwner = nullptr;
    HWND m_hwndBar = nullptr;
    HWND m_hwndInfo = nullptr;
    TaskbarBarCallbacks m_cb = {};
    TaskbarBarState m_state = {};

    bool m_visible = false;
    bool m_compactMode = false;
    bool m_showPlayInfo = true;
    bool m_showMiniSpectrum = true;
    bool m_startInTaskbar = false;
    std::vector<uint8_t> m_coverCopy;
    int m_coverW = 0;
    int m_coverH = 0;
    RECT m_rcInfoStars[5] = {};
    RECT m_rcInfoFav = {};
    BYTE m_infoAlpha = 236;
    int m_customOffsetX = 0; // 0 = auto-align beside TrayNotifyWnd
    bool m_hiddenForFullscreen = false;
    bool m_lightTaskbar = false;

    // Hover & drag state
    int m_hoverBtn = -1; // 0=grip,1=prev,2=play,3=stop,4=next,5=seek,6=mute,7=menu,8=restore
    bool m_mouseTracking = false;
    bool m_scrubbing = false;
    double m_scrubRatio = 0.0;
    bool m_draggingBar = false;
    int m_dragStartScreenX = 0;
    int m_dragStartOffsetX = 0;
    DWORD m_infoHideTick = 0;
    bool m_infoHovered = false;
    std::wstring m_lastTitle;

    // Hit-test rects
    RECT m_rcGrip = {};
    RECT m_rcPrev = {};
    RECT m_rcPlay = {};
    RECT m_rcStop = {};
    RECT m_rcNext = {};
    RECT m_rcSeek = {};
    RECT m_rcMute = {};
    RECT m_rcMenu = {};
    RECT m_rcRestore = {};

    void UpdatePositionAndZOrder();
    void UpdatePlayInfoPosition();
    void ShowPlayInfoNow(bool pinnedByHover);
    void HidePlayInfoNow();
    bool IsFullscreenAppActive() const;
    bool DetectLightTaskbar() const;
    void ComputeLayout(int w, int h);
    int HitTest(int x, int y) const;
    void PaintBar(HDC hdc, int w, int h);
    void PaintPlayInfo(HDC hdc, int w, int h);
    void ShowQuickMediaMenu(int screenX, int screenY);
    static std::wstring FormatTimeShort(double sec);

    static LRESULT CALLBACK BarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK InfoWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleBarMsg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
};
