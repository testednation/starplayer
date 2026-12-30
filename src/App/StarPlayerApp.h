#pragma once
#include "../Common.h"
#include "../PlayerEngine.h"
#include "../UIOverlay.h"
#include "TaskbarIntegration.h"
#include "TaskbarPlayerBar.h"
#include "JplaySettingsDialog.h"
#include "SvpControlDialog.h"
#include "TrueTheaterDialog.h"
#include "VlcEffectsDialog.h"
#include "SmartLibraryDialog.h"
#include "RemoteControlServer.h"
#include <vector>
#include <string>

#define WM_TRAYICON (WM_USER + 101)

class CStarPlayerApp {
private:
    HWND m_hwnd;
    HINSTANCE m_hInst;
    CPlayerEngine m_playerEngine;
    CUIOverlay m_uiOverlay;

    std::wstring m_currentFile;
    std::vector<std::wstring> m_playlist;
    int m_playlistIndex;

    bool m_isAlwaysOnTop;
    bool m_isFullscreen;
    bool m_isMiniPlayer;
    RECT m_rcRestore;
    RECT m_rcNormalPlacement;

    // System Tray & Audio Ripper
    NOTIFYICONDATAW m_nid;
    bool m_inTray;

    // Chapter transition OSD tracking
    int m_lastChapterIndex;

public:
    CStarPlayerApp(HINSTANCE hInst);
    ~CStarPlayerApp();

    bool Create(int nCmdShow, int initialW = 960, int initialH = 540);
    void OpenFile(const std::wstring& path, double startTime = 0.0, float startVol = 1.0f, bool forceAutoPlay = false);
    // Append files to the running playlist (shell "Enqueue" / second instance)
    void EnqueueFiles(const std::vector<std::wstring>& files);
    // Audio CD track list (also invoked by AutoPlay on CD arrival)
    void ShowAudioCDDialog();
    void LaunchOpenUrl() { OpenUrlDialog(); }
    void LaunchRadioBrowser() { ShowRadioBrowser(); }
    void LaunchBatchTranscoder();
    void LaunchVideoMerger(bool preloadPlaylist = false);
    void ExportABSegmentLossless();
    void RemoveABSectionLossless();
    void SetVideoPeekVisible(bool show) { m_uiOverlay.SetVideoPeekVisible(show); if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE); }

    HWND GetHwnd() const { return m_hwnd; }
    void RunMessageLoop();

private:
    void BuildPlaylistFromFolder(const std::wstring& filePath);
    void PlayIndex(int index);
    void NextTrack();
    void PrevTrack();
    void ToggleAlwaysOnTop();
    void ToggleFullscreen();
    void CycleMultiMonitorFullscreen();
    void OpenSubtitleFileDialog();
    std::vector<HMONITOR> GetMonitors();

    // VideoPeek & RealPlayer Features: File Operations, Storyboard, GIF, MediaInfo, Video Trimmer
    void RenameCurrentFile();
    void DeleteCurrentFile();
    void CopyFileToClipboard();
    void RevealInExplorer();
    void GenerateStoryboard();
    void ExportAnimatedGif();
    void TrimCurrentVideo();
    void ShowMediaInfo();

    // System Tray & Audio Ripper
    void MinimizeToTray();
    void RestoreFromTray();
    void ShowTrayNotification(const std::wstring& title, const std::wstring& msg);
    void RipAudioTrack();

    void SaveWindowSettings();
    void LoadWindowSettings(int& outW, int& outH, int& outX, int& outY);

    // KMPlayer Suite: URL / Streamer and Quick Control Box
    void OpenUrlDialog();
    void ToggleQuickControlBox();
    std::wstring ResolveStreamUrl(const std::wstring& inputUrl);

    // RealDownloader: download streaming video / audio via FFmpeg
    void ShowDownloadDialog();

    // Playback Suite: Jump-to-Time, Chapters, Recorder
    void JumpToTime();
    void ShowChapterList();
    void ToggleRecording();

    // PotPlayer-style Mouse Gestures (right-button drag)
    void ToggleMouseGestures();
    void HandleGestureAction(const std::wstring& gesture);
    bool m_gesturesEnabled;
    bool m_gestureTracking;
    POINT m_gestureLastSample;
    std::wstring m_gestureSequence;

    // Winamp-style Radio Browser (SHOUTcast / Icecast)
    void ShowRadioBrowser();

    // MilkDrop-style Fullscreen Visualizer
    void ToggleFullscreenVisualizer();
    void CycleVisualizerPreset();
    bool m_showFullscreenVis;
    class CFullscreenVisualizer* m_pVis;

    // Online Subtitle Auto-Search (SubDB)
    void SearchSubtitlesOnline();

    // v1.10 Suite: Sleep Timer, Bookmarks, Burst, Lyrics, Refresh Rate
    void ShowSleepTimerDialog();
    void ExecuteSleepAction();
    void ShowBookmarkManager();
    void AddNamedBookmark();
    void SaveBookmarks();
    void LoadBookmarks();
    void CaptureBurstFrames();
    void LoadLyricsForCurrentFile();
    void OpenLyricsFileDialog();
    void ApplyFullscreenRefresh();
    void RestoreDisplayMode();

    // Screen Recording & Auto-Deinterlace Detection
    void ToggleScreenRecording();
    void TriggerAutoDeinterlaceCheck();
    bool m_autoDeinterlace;
    bool m_userDeinterlaceSet;
    bool m_autoPlayOnOpen;
    bool m_previewAutoPlay;
    bool m_highVisibilityUI;

    // v2.2.0: Async Open, Taskbar SMTC, Wi-Fi Remote & Watch-Party, Image Slideshow, Favorites
    double m_pendingStartTime;
    float m_pendingStartVol;
    bool m_pendingAutoPlay;
    int m_slideshowIntervalSec; // 0=off, 3, 5, 10
    DWORD m_lastSlideTick;
    CTaskbarIntegration m_taskbar;
    CRemoteControlServer m_remoteServer;
    void OnAsyncMediaOpened(bool success);
    void OpenSecondarySubtitleDialog();
    void ToggleFavoriteCurrentFile();
    bool IsCurrentFileFavorite() const;
    void ToggleRemoteControlServer();
    void JoinWatchPartyPrompt();

    // v2.3.0 KitSlate Pro Production Suite (Camera Cards, _Proxy.mov, EDL, Transcript, Scene Search, Keep-Awake)
    bool m_preventSleep;
    bool m_awakeActive;
    std::wstring m_masterFileBeforeProxy;
    void UpdateKeepAwakeState();
    void OpenCameraCardFolder();
    void GenerateEditingProxyAsync();
    void ToggleMasterProxySwitch();
    void ExportEdlDialog();
    void ExportTranscriptDialog(int fmtKind);
    void ShowSceneSearchSpotlight();
    void ClaimCameraMxfAssociations();

    // Dual-Video Comparison (A|B split screen)
    void StartVideoComparison();
    void StopVideoComparison();
    void SyncComparisonEngine();
    bool m_compareMode;
    CPlayerEngine* m_compareEngine;
    std::wstring m_compareFile;

    // v1.14: AppBar dock, Taskbar mode (@Max Tray Player style), Audio CD, Update check
    void ToggleAppbarDock(bool toTaskbar = false);
    void ToggleTaskbarDock();
    void LayoutAppbar();
    bool m_appbarDocked;
    bool m_taskbarDocked;
    UINT m_appbarEdge;
    void CheckForUpdates(bool manual);

    // v2.4: True In-Taskbar Player Bar (@MAX Tray Player) & JPLAY Audiophile Engine
    CTaskbarPlayerBar m_taskbarPlayerBar;
    bool m_jplayHibernateActive;
    HWND m_hwndHibernateCurtain;
    DWORD m_preHibernatePriority;
    bool m_preHibernateMainVisible;
    bool m_preHibernateTaskbarBarVisible;
    bool m_globalHotkeysEnabled;
    bool m_autoSkipIntroCredits;
    bool m_smartDeviceAutoSwitch;
    DWORD m_lastDevCheckTick;
    std::wstring m_lastActiveAudioDev;
    std::vector<AudioOutputDevice> m_cachedAudioDevs;
    void InitTaskbarPlayerBar();
    void ToggleTaskbarPlayerBar(bool hideMainWindow = false);
    void SyncTaskbarPlayerBarState();
    std::wstring BuildJplayShortBadge() const;
    void ShowJplaySettingsDialog();
    void ApplyJplayConfig(const JplayConfig& cfg, bool showOsd = true);
    void EnterJplayHibernateMode();
    void ExitJplayHibernateMode();
    void OpenMediaFileDialog();
    void SetGlobalHotkeys(bool enable);
    void ShowSmartLibraryDialog();
    void LoadCubeLutDialog();
    void LoadConvolverIrDialog();
    void CheckSmartAudioDeviceProfile();
    static LRESULT CALLBACK HibernateCurtainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // v2.5: SVP (SmoothVideo Project) Full Suite (MEMC, Profiles, Black Bars, SVPlight, SVPcode, SVPcast)
    int m_uiTimerMs;
    void ShowSvpControlDialog();
    void ApplySvpConfig(const SvpConfig& cfg, bool showOsd = true);
    void LaunchSvpCode(int targetFps);
    void OpenSvpCastLanStream();
    std::wstring BuildSvpShortBadge();

    // v2.6.0: CyberLink PowerDVD TrueTheater Suite, TV Mode, Say-It-Again, DVD/BD & VLC Parity
    bool m_tvCinemaMode;
    bool m_sayItAgainActive;
    DWORD m_sayItAgainEndTick;
    bool m_sayItAgainPrevDialogue;
    bool m_sayItAgainPrevSubs;
    void ShowTrueTheaterDialog();
    void ApplyTrueTheaterFullConfig(const TrueTheaterFullConfig& cfg, bool showOsd = true);
    void ShowVlcEffectsDialog();
    void ShowVlcMessagesLog();
    void TriggerPowerDvdSayItAgain();
    void TogglePowerDvdTvMode();
    void OpenDvdBlurayDiscOrIso();
    void OpenVlcCaptureDevice();

    // v1.15 LosslessCut Canvas Drag & Zoom
    bool m_isDraggingCanvas;
    POINT m_dragLastMouse;

    // CinePlayer, PowerDVD & WinDVD Suite
    void ToggleBossKey();
    bool m_isBossHidden;
    bool m_bossPrePaused;
    float m_bossPreVolume;

    void SaveSmartResume();
    void CheckAndApplySmartResume();

    // Subtitle styling & Custom EQ (v1.13)
    void ShowEqEditor();
    void ToggleSubtitleBold();
    void CycleSubtitleOutline();
    void ApplySubtitleStyleToOverlay();
    void SaveSubtitleStyle();

    // Sleep timer state (0=off, 1=timed, 2=after file)
    int m_sleepMode;
    int m_sleepAction;
    DWORD m_sleepDeadlineTick;
    bool m_sleepWarned;

    // Fullscreen refresh-rate switching (0=off, 1=auto, else Hz)
    int m_refreshRateMode;
    DEVMODEW m_savedDevMode;
    bool m_displayModeChanged;

    // Next-Gen Features: Context Menu, Shell Associations, Playlist Drawer, Resume History, PiP
    void ShowContextMenu(int screenX, int screenY);
    void TogglePlaylistDrawer();
    void ToggleMiniPlayer();
    void SavePlaybackPosition();
    double CheckAndResumePlayback(const std::wstring& path);
    void AddRecentFile(const std::wstring& path);
    std::vector<std::wstring> GetRecentFiles();
public:
    static void RegisterFileAssociations();
    static void UnregisterFileAssociations();
private:

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
    bool HandleShortcut(WPARAM key, LPARAM lParam);
};
