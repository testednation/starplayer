#pragma once
#include "Common.h"
#include <string>

struct MediaStats;

enum SkinType {
    SKIN_MODERN_DARK = 0,
    SKIN_WMP_CLASSIC,
    SKIN_MINIMAL_COMPACT,
    SKIN_REALPLAYER,
    SKIN_POTPLAYER,
    SKIN_KMPLAYER,
    SKIN_WINAMP,
    SKIN_VLC,
    SKIN_QUICKTIME,
    SKIN_SONY_XPERIA,
    SKIN_POWERDVD,
    SKIN_CINEPLAYER,
    SKIN_COUNT
};

struct UIPeekTile {
    double ratio = 0.0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;
    bool ready = false;
};

class CUIOverlay {
public:
    enum Action {
        ACTION_NONE,
        ACTION_TOGGLE_PLAY,
        ACTION_STOP,
        ACTION_SEEK,
        ACTION_TOGGLE_MUTE,
        ACTION_CYCLE_SPEED,
        ACTION_TOGGLE_FULLSCREEN,
        ACTION_CYCLE_AUDIO,
        ACTION_TOGGLE_SUBTITLES,
        ACTION_SNAPSHOT,
        ACTION_VOLUME_SLIDER,
        ACTION_CYCLE_SKIN,
        ACTION_POPOUT,
        ACTION_PREV_TRACK,
        ACTION_NEXT_TRACK,
        ACTION_PLAYLIST_TOGGLE,
        ACTION_PLAYLIST_ITEM_CLICKED,
        ACTION_TOGGLE_REPEAT,
        ACTION_TOGGLE_SHUFFLE,
        ACTION_MINI_PLAYER_TOGGLE,
        ACTION_TOGGLE_HW_ACCEL,
        ACTION_OPEN_URL,
        ACTION_CYCLE_BRAVIA_ENGINE,
        ACTION_OPEN_FILE,
        ACTION_OPEN_MERGER,
        ACTION_OPEN_CODECS,
        ACTION_MERGE_PLAYLIST,
        ACTION_PEEK_TOGGLE,
        ACTION_PEEK_SEEK,
        ACTION_PEEK_ZOOM_IN,
        ACTION_PEEK_ZOOM_OUT,
        ACTION_PEEK_ZOOM_RESET
    };

    enum RepeatMode {
        REPEAT_OFF = 0,
        REPEAT_ALL,
        REPEAT_ONE,
        REPEAT_COUNT
    };

private:
    SkinType m_skinType;
    bool m_visible;
    bool m_isScrubbing;
    bool m_isDraggingVolume;
    DWORD m_lastMouseMoveTime;
    int m_overlayHeight;
    bool m_showPopOut; // true if running inside preview handler

    // Hit test rectangles
    RECT m_rcPlayButton;
    RECT m_rcStopButton;
    RECT m_rcPrevButton;
    RECT m_rcNextButton;
    RECT m_rcSeekBar;
    RECT m_rcMuteButton;
    RECT m_rcVolumeSlider;
    RECT m_rcSpeedButton;
    RECT m_rcAudioButton;
    RECT m_rcSubButton;
    RECT m_rcSnapButton;
    RECT m_rcSkinButton;
    RECT m_rcPopoutButton;
    RECT m_rcFullscreenButton;
    RECT m_rcTimeText;
    RECT m_rcHwButton;
    RECT m_rcHdrButton;
    RECT m_rcUrlButton;
    RECT m_rc3DButton;
    RECT m_rcMergeButton;
    RECT m_rcPeekButton;
    RECT m_rcPlaylistMergeBtn;
    RECT m_rcWelcomeOpen;
    RECT m_rcWelcomeMerge;
    RECT m_rcWelcomeUrl;
    RECT m_rcWelcomeCodecs;

    // Current state
    bool m_isPlaying;
    bool m_isMuted;
    float m_volume;
    double m_currentSec;
    double m_durationSec;
    double m_scrubRatio;
    float m_playbackSpeed;
    std::wstring m_hwAccelName;
    bool m_isHdr;

    // Hover state
    bool m_isHoveringSeek;
    bool m_isHoveringVolume;
    int m_hoverMouseX;
    int m_hoverMouseY;
    int m_mouseX;
    int m_mouseY;
    double m_hoverRatio;

    // OSD Badge
    std::wstring m_osdText;
    DWORD m_osdExpireTime;

    // Subtitle text and styling (Primary + Secondary Dual-Subtitles & ASS color)
    std::wstring m_subtitleText;
    bool m_subHasOverrideColor;
    COLORREF m_subOverrideColor;
    std::wstring m_subtitleSecondaryText;
    int m_subtitleVerticalOffset; // pixels above bottom (default 0)
    int m_subtitleFontSize;       // pt size (default 28)
    COLORREF m_subtitleColor;     // subtitle text color
    bool m_subBold;               // bold subtitle font (default on)
    int m_subOutlinePx;           // readability outline width 0..4 (default 3)

    // Async Loading Indicator
    bool m_isLoading;
    std::wstring m_loadingLabel;

    // Timeline Audio Waveform & Broadcast Loudness Meter (LUFS / True-Peak)
    bool m_showTimelineWaveform;
    std::vector<float> m_timelineWaveform;
    bool m_showLoudnessMeter;
    float m_momentaryLufs;
    float m_truePeakDb;

    // Pro SMPTE Timecode display (HH:MM:SS:FF)
    bool m_showSmpteTimecode;
    double m_smpteFps;
    double m_smpteStartSec;

    // .lrc Synced Lyrics (Winamp heritage)
    std::wstring m_lyricsText;
    std::wstring m_lyricsNextText;

    // Chapters & Bookmarks
    std::vector<double> m_chapterRatios;
    std::vector<std::wstring> m_chapterTitles;
    std::vector<double> m_bookmarkRatios;
    std::vector<std::wstring> m_bookmarkNames;
    std::vector<std::wstring> m_bookmarkNotes;

    // PotPlayer Stats HUD
    bool m_showStatsHUD;
    std::wstring m_statsText;

    // A-B Loop markers (0.0 to 1.0, or -1.0 if unset)
    double m_loopRatioA;
    double m_loopRatioB;

    HFONT m_hFont;
    HFONT m_hMonoFont;
    HFONT m_hThumbFont;
    HFONT m_hOsdFont;
    HFONT m_hSubFont;
    HFONT m_hWmpFont;

    // Interactive Video Peek Filmstrip Overlay
    bool m_showVideoPeek;
    RECT m_rcPeekStrip;
    RECT m_rcPeekClose;
    RECT m_rcPeekZoomOut;
    RECT m_rcPeekZoomReset;
    RECT m_rcPeekZoomIn;
    std::vector<RECT> m_peekTileRects;
    std::vector<UIPeekTile> m_peekTiles;
    int m_peekHoverIdx;
    double m_peekClickedRatio;

    // Real-Time Audio Spectrum
    bool m_showVisualizer;
    float m_spectrumBands[16];
    bool m_highVisibility;

    // Slide-Out Playlist Drawer
    bool m_showPlaylist;
    int m_playlistWidth;
    int m_playlistScrollY;
    std::vector<std::wstring> m_playlistFiles;
    int m_activePlaylistIndex;
    int m_clickedPlaylistItem;
    RepeatMode m_repeatMode;
    bool m_isShuffle;

    RECT m_rcPlaylistPanel;
    RECT m_rcPlaylistHeader;
    RECT m_rcPlaylistClose;
    RECT m_rcRepeatBtn;
    RECT m_rcShuffleBtn;
    RECT m_rcPlaylistToggleBtn;

    // Mini-Player PiP Mode
    bool m_isMiniPlayer;
    RECT m_rcMiniRestoreBtn;
    RECT m_rcMiniCloseBtn;

    // LosslessCut Timeline Zoom
    float m_timelineZoom;

    // AppBar Dock & Taskbar Mode (slim edge bar, @Max Tray Player style)
    bool m_isAppbarMode;
    bool m_isTaskbarMode;
    RECT m_rcAppbarPrev;
    RECT m_rcAppbarPlay;
    RECT m_rcAppbarStop;
    RECT m_rcAppbarNext;
    RECT m_rcAppbarSeek;
    RECT m_rcAppbarMute;
    RECT m_rcAppbarUndock;
    RECT m_rcAppbarClose;
    std::wstring m_mediaTitle;

    // Sony Bravia Engine Badge
    RECT m_rcBraviaBadge;
    std::wstring m_braviaEngineMode;

public:
    CUIOverlay();
    ~CUIOverlay();

    void SetBraviaEngineMode(const std::wstring& mode) { m_braviaEngineMode = mode; }
    const std::wstring& GetBraviaEngineMode() const { return m_braviaEngineMode; }
    const RECT& GetBraviaBadgeRect() const { return m_rcBraviaBadge; }

    void SetPlaybackState(bool isPlaying, bool isMuted, float volume, double currentSec, double durationSec, float speed = 1.0f);
    void SetSubtitleText(const std::wstring& subText) { m_subtitleText = subText; }
    void SetLyricsText(const std::wstring& cur, const std::wstring& next) {
        m_lyricsText = cur;
        m_lyricsNextText = next;
    }
    void AdjustSubtitlePosition(int deltaY) { m_subtitleVerticalOffset = (std::max)(-100, (std::min)(500, m_subtitleVerticalOffset + deltaY)); }
    void AdjustSubtitleFontSize(int deltaPt) { m_subtitleFontSize = (std::max)(12, (std::min)(48, m_subtitleFontSize + deltaPt)); }
    int GetSubtitlePosition() const { return m_subtitleVerticalOffset; }
    int GetSubtitleFontSize() const { return m_subtitleFontSize; }
    void SetSubtitleColor(COLORREF c) { m_subtitleColor = c; }
    COLORREF GetSubtitleColor() const { return m_subtitleColor; }
    COLORREF CycleSubtitleColor();
    void SetSubtitleBold(bool b) { m_subBold = b; }
    bool IsSubtitleBold() const { return m_subBold; }
    void SetSubtitleOutline(int px) { m_subOutlinePx = (std::max)(0, (std::min)(4, px)); }
    int GetSubtitleOutline() const { return m_subOutlinePx; }

    void SetMarkers(const std::vector<double>& chapters, const std::vector<std::wstring>& titles, const std::vector<double>& bookmarks) {
        m_chapterRatios = chapters;
        m_chapterTitles = titles;
        m_bookmarkRatios = bookmarks;
    }
    void SetBookmarkLabels(const std::vector<std::wstring>& names, const std::vector<std::wstring>& notes) {
        m_bookmarkNames = names;
        m_bookmarkNotes = notes;
    }

    void ToggleStatsHUD() { m_showStatsHUD = !m_showStatsHUD; }
    bool IsStatsHUDVisible() const { return m_showStatsHUD; }
    void SetStatsText(const std::wstring& text) { m_statsText = text; }
    void SetLoopRatios(double rA, double rB) { m_loopRatioA = rA; m_loopRatioB = rB; }
    void ShowOSD(const std::wstring& text, DWORD durationMs = 1500);

    void SetVisible(bool visible);
    bool IsVisible() const { return m_visible; }
    bool IsScrubbing() const { return m_isScrubbing; }
    bool IsDraggingVolume() const { return m_isDraggingVolume; }
    double GetScrubRatio() const { return m_scrubRatio; }
    double GetHoverRatio() const { return m_hoverRatio; }
    bool IsHoveringSeek() const { return m_isHoveringSeek; }
    float GetVolume() const { return m_volume; }
    void SetSeekPositionImmediate(double sec) {
        m_currentSec = (std::max)(0.0, (m_durationSec > 0.0) ? (std::min)(m_durationSec, sec) : sec);
        m_visible = true;
        m_lastMouseMoveTime = GetTickCount();
    }
    bool IsPointInPeekStrip(int x, int y) const {
        if (!m_showVideoPeek || m_rcPeekStrip.bottom <= m_rcPeekStrip.top) return false;
        POINT pt = { x, y };
        return PtInRect(&m_rcPeekStrip, pt) != FALSE;
    }
    bool IsPointInTransportBar(int y, int winHeight) const {
        if (!m_visible) return false;
        if (y >= winHeight - m_overlayHeight) return true;
        if (m_showVideoPeek && m_rcPeekStrip.bottom > m_rcPeekStrip.top && y >= m_rcPeekStrip.top) return true;
        return false;
    }

    // Video Peek Filmstrip API
    void ToggleVideoPeek() {
        m_showVideoPeek = !m_showVideoPeek;
        if (m_showVideoPeek) { m_visible = true; m_lastMouseMoveTime = GetTickCount(); }
    }
    void SetVideoPeekVisible(bool show) {
        m_showVideoPeek = show;
        if (show) { m_visible = true; m_lastMouseMoveTime = GetTickCount(); }
    }
    bool IsVideoPeekVisible() const { return m_showVideoPeek; }
    void SetVideoPeekTiles(std::vector<UIPeekTile> tiles) { m_peekTiles = std::move(tiles); }
    double GetPeekClickedRatio() const { return m_peekClickedRatio; }
    int GetRecommendedPeekCount(int winWidth) const {
        int avail = winWidth - 36;
        if (avail < 320) return 3;
        int n = avail / 148;
        return (std::max)(4, (std::min)(8, n));
    }

    void SetSkin(SkinType skin);
    SkinType GetSkin() const { return m_skinType; }
    void CycleSkin();
    void SetShowPopOut(bool show) { m_showPopOut = show; }
    void SetHWAccelName(const std::wstring& name) { m_hwAccelName = name; }
    void SetIsHdr(bool hdr) { m_isHdr = hdr; }

    // Real-Time Spectrum Visualizer
    void SetSpectrum(const float* bands, int count) {
        int n = (std::min)(16, count);
        for (int i = 0; i < n; i++) m_spectrumBands[i] = bands[i];
    }
    void ToggleVisualizer() { m_showVisualizer = !m_showVisualizer; }
    bool IsVisualizerEnabled() const { return m_showVisualizer; }

    // Slide-Out Playlist Drawer
    void SetPlaylist(const std::vector<std::wstring>& files, int activeIdx) {
        m_playlistFiles = files;
        m_activePlaylistIndex = activeIdx;
    }
    void TogglePlaylist() { m_showPlaylist = !m_showPlaylist; }
    bool IsPlaylistVisible() const { return m_showPlaylist; }
    void ScrollPlaylist(int delta) {
        m_playlistScrollY = (std::max)(0, m_playlistScrollY - delta * 30);
    }
    int GetClickedPlaylistItem() const { return m_clickedPlaylistItem; }
    RepeatMode CycleRepeatMode() {
        m_repeatMode = (RepeatMode)((m_repeatMode + 1) % REPEAT_COUNT);
        return m_repeatMode;
    }
    RepeatMode GetRepeatMode() const { return m_repeatMode; }
    bool ToggleShuffle() { m_isShuffle = !m_isShuffle; return m_isShuffle; }
    bool IsShuffle() const { return m_isShuffle; }

    // Mini-Player PiP Mode
    void SetMiniPlayerMode(bool isMini) { m_isMiniPlayer = isMini; }
    bool IsMiniPlayerMode() const { return m_isMiniPlayer; }

    // LosslessCut Timeline Zoom
    float GetTimelineZoom() const { return m_timelineZoom; }
    void SetTimelineZoom(float zoom);
    void ZoomInTimeline();
    void ZoomOutTimeline();
    void ResetTimelineZoom();
    void ToggleTimelineZoom();
    void ZoomToRange(double startSec, double endSec);
    bool IsTimelineZoomed() const { return m_timelineZoom > 1.001f; }
    void GetTimelineWindow(double& startSec, double& endSec) const;
    double WindowRatioToMediaRatio(double winRatio) const;
    double MediaRatioToWindowRatio(double mediaRatio) const;

    // AppBar Dock Mode
    void SetAppbarMode(bool isDocked) { m_isAppbarMode = isDocked; }
    bool IsAppbarMode() const { return m_isAppbarMode; }
    void SetTaskbarMode(bool isTaskbar) { m_isTaskbarMode = isTaskbar; }
    bool IsTaskbarMode() const { return m_isTaskbarMode; }
    void SetMediaTitle(const std::wstring& title) { m_mediaTitle = title; }
    const std::wstring& GetMediaTitle() const { return m_mediaTitle; }
    const RECT& GetMiniRestoreRect() const { return m_rcMiniRestoreBtn; }
    const RECT& GetMiniCloseRect() const { return m_rcMiniCloseBtn; }

    void SetHighVisibility(bool enabled);
    bool IsHighVisibility() const { return m_highVisibility; }
    void SetHdrActive(bool hdr) { m_isHdr = hdr; }

    // Async Loading, Dual-Subtitles, Timeline Waveform & Broadcast LUFS Meter
    void SetLoadingState(bool loading, const std::wstring& label = L"") { m_isLoading = loading; m_loadingLabel = label; }
    bool IsLoading() const { return m_isLoading; }
    void SetSubtitleStyled(const std::wstring& primary, bool hasColor, COLORREF color, const std::wstring& secondary) {
        m_subtitleText = primary;
        m_subHasOverrideColor = hasColor;
        m_subOverrideColor = color;
        m_subtitleSecondaryText = secondary;
    }
    void SetTimelineWaveform(const std::vector<float>& peaks) { m_timelineWaveform = peaks; }
    void ToggleTimelineWaveform() { m_showTimelineWaveform = !m_showTimelineWaveform; }
    bool IsTimelineWaveformVisible() const { return m_showTimelineWaveform; }
    void SetLoudnessStats(float lufs, float truePeakDb) { m_momentaryLufs = lufs; m_truePeakDb = truePeakDb; }
    void ToggleLoudnessMeter() { m_showLoudnessMeter = !m_showLoudnessMeter; }
    bool IsLoudnessMeterVisible() const { return m_showLoudnessMeter; }
    void ToggleSmpteTimecode() { m_showSmpteTimecode = !m_showSmpteTimecode; }
    bool IsSmpteTimecodeEnabled() const { return m_showSmpteTimecode; }
    void SetSmpteInfo(double fps, double startSec) { m_smpteFps = (fps >= 1.0 && fps <= 240.0) ? fps : 24.0; m_smpteStartSec = startSec; }

    void UpdateLayout(int winWidth, int winHeight);
    Action OnMouseMove(int x, int y, int winWidth, int winHeight);
    Action OnMouseDown(int x, int y);
    Action OnMouseUp(int x, int y);
    void OnMouseLeave();
    bool CheckIdleTimeout(DWORD currentTick);

    void Paint(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra = nullptr, int thumbW = 224, int thumbH = 126);

private:
    void RebuildFonts();
    void DrawPausedOrIdleBanner(HDC hdc, int winWidth, int winHeight);
    void DrawVideoPeekStrip(HDC hdc, int winWidth, int winHeight);
    void DrawLoudnessMeter(HDC hdc, int winWidth, int winHeight);
    void DrawTimelineWaveformOnSeekbar(HDC hdc, const RECT& rcBar);
    void PaintModernDark(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintWmpClassic(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintMinimalCompact(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintRealPlayer(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintPotPlayer(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintKMPlayer(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintWinamp(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintVLC(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintQuickTime(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintSonyXperia(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintPowerDVD(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);
    void PaintCinePlayer(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH);

    void DrawStatsHUD(HDC hdc, int winWidth, int winHeight);
    std::wstring GetHoverMarkerLabel(double hoverRatio) const;
    void DrawSpectrumVisualizer(HDC hdc, int winWidth, int winHeight);
    void DrawPlaylistDrawer(HDC hdc, int winWidth, int winHeight);
    void DrawMiniPlayerOverlay(HDC hdc, int winWidth, int winHeight);
    void DrawAppbarBar(HDC hdc, int winWidth, int winHeight);
    void DrawPlayPauseIcon(HDC hdc, const RECT& rc);
    void DrawWmpPlayPauseButton(HDC hdc, const RECT& rc);
    void DrawRealPlayerPlayPauseButton(HDC hdc, const RECT& rc);
    void DrawRealPlayerLogo(HDC hdc, const RECT& rc);
    void DrawPotPlayerPlayButton(HDC hdc, const RECT& rc);
    void DrawPotPlayerLogo(HDC hdc, const RECT& rc);
    void DrawKMPLogo(HDC hdc, const RECT& rc);
    void DrawKMPOpenUrlButton(HDC hdc, const RECT& rc);
    void DrawWinampLogo(HDC hdc, const RECT& rc);
    void DrawVlcCone(HDC hdc, const RECT& rc);
    void DrawQuickTimeLogo(HDC hdc, const RECT& rc);
    void DrawQuickTimePlayButton(HDC hdc, const RECT& rc);
    void DrawSonyAlbumLogo(HDC hdc, const RECT& rc);
    void DrawSonyPlayButton(HDC hdc, const RECT& rc);
    void DrawBraviaBadge(HDC hdc, const RECT& rc);
    void DrawStopIcon(HDC hdc, const RECT& rc);
    void DrawSpeakerIcon(HDC hdc, const RECT& rc);
    void DrawFullscreenIcon(HDC hdc, const RECT& rc);
    void DrawCameraIcon(HDC hdc, const RECT& rc);
    void DrawPopoutIcon(HDC hdc, const RECT& rc);
    void DrawPrevNextIcon(HDC hdc, const RECT& rc, bool isNext);
    std::wstring FormatTime(double seconds);
};
