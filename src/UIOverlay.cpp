#include "UIOverlay.h"
#include "FontSystem.h"
#include <type_traits>

template<typename T, typename U>
static inline typename std::common_type<T, U>::type min(T a, U b) { return a < b ? a : b; }
template<typename T, typename U>
static inline typename std::common_type<T, U>::type max(T a, U b) { return a > b ? a : b; }

CUIOverlay::CUIOverlay()
    : m_skinType(SKIN_MODERN_DARK),
      m_visible(true), m_isScrubbing(false), m_isDraggingVolume(false),
      m_lastMouseMoveTime(GetTickCount()), m_overlayHeight(58),
      m_showPopOut(false),
      m_isPlaying(false), m_isMuted(false), m_volume(1.0f),
      m_currentSec(0.0), m_durationSec(0.0), m_scrubRatio(0.0),
      m_playbackSpeed(1.0f),
      m_showStatsHUD(false), m_loopRatioA(-1.0), m_loopRatioB(-1.0),
      m_isHoveringSeek(false), m_isHoveringVolume(false),
      m_hoverMouseX(0), m_hoverMouseY(0), m_mouseX(-1), m_mouseY(-1), m_hoverRatio(0.0),
      m_osdExpireTime(0),
      m_subHasOverrideColor(false),
      m_subOverrideColor(RGB(255, 255, 255)),
      m_subtitleVerticalOffset(0),
      m_subtitleFontSize(28), m_subtitleColor(RGB(255, 255, 255)),
      m_isLoading(false),
      m_showTimelineWaveform(true),
      m_showLoudnessMeter(false),
      m_momentaryLufs(-70.0f),
      m_truePeakDb(-70.0f),
      m_showSmpteTimecode(false),
      m_smpteFps(24.0),
      m_smpteStartSec(0.0),
      m_showVideoPeek(false),
      m_peekHoverIdx(-1),
      m_peekClickedRatio(0.0),
      m_showVisualizer(true),
      m_highVisibility(true),
      m_showPlaylist(false),
      m_playlistWidth(320),
      m_playlistScrollY(0),
      m_activePlaylistIndex(-1),
      m_clickedPlaylistItem(-1),
      m_repeatMode(REPEAT_OFF),
      m_isShuffle(false),
      m_isMiniPlayer(false) {
    m_subBold = true;
    m_subOutlinePx = 3;
    m_isAppbarMode = false;
    m_isTaskbarMode = false;
    m_timelineZoom = 1.0f;
    m_hFont = m_hMonoFont = m_hThumbFont = m_hOsdFont = m_hSubFont = m_hWmpFont = nullptr;

    for (int i = 0; i < 16; i++) m_spectrumBands[i] = 0.0f;
    ZeroMemory(&m_rcPlaylistPanel, sizeof(RECT));
    ZeroMemory(&m_rcPlaylistHeader, sizeof(RECT));
    ZeroMemory(&m_rcPlaylistClose, sizeof(RECT));
    ZeroMemory(&m_rcRepeatBtn, sizeof(RECT));
    ZeroMemory(&m_rcShuffleBtn, sizeof(RECT));
    ZeroMemory(&m_rcPlaylistToggleBtn, sizeof(RECT));
    ZeroMemory(&m_rcMiniRestoreBtn, sizeof(RECT));
    ZeroMemory(&m_rcMiniCloseBtn, sizeof(RECT));
    ZeroMemory(&m_rcAppbarPrev, sizeof(RECT));
    ZeroMemory(&m_rcAppbarPlay, sizeof(RECT));
    ZeroMemory(&m_rcAppbarStop, sizeof(RECT));
    ZeroMemory(&m_rcAppbarNext, sizeof(RECT));
    ZeroMemory(&m_rcAppbarSeek, sizeof(RECT));
    ZeroMemory(&m_rcAppbarMute, sizeof(RECT));
    ZeroMemory(&m_rcAppbarUndock, sizeof(RECT));
    ZeroMemory(&m_rcAppbarClose, sizeof(RECT));
    ZeroMemory(&m_rcPlayButton, sizeof(RECT));
    ZeroMemory(&m_rcStopButton, sizeof(RECT));
    ZeroMemory(&m_rcPrevButton, sizeof(RECT));
    ZeroMemory(&m_rcNextButton, sizeof(RECT));
    ZeroMemory(&m_rcSeekBar, sizeof(RECT));
    ZeroMemory(&m_rcMuteButton, sizeof(RECT));
    ZeroMemory(&m_rcVolumeSlider, sizeof(RECT));
    ZeroMemory(&m_rcSpeedButton, sizeof(RECT));
    ZeroMemory(&m_rcAudioButton, sizeof(RECT));
    ZeroMemory(&m_rcSubButton, sizeof(RECT));
    ZeroMemory(&m_rcSnapButton, sizeof(RECT));
    ZeroMemory(&m_rcSkinButton, sizeof(RECT));
    ZeroMemory(&m_rcPopoutButton, sizeof(RECT));
    ZeroMemory(&m_rcFullscreenButton, sizeof(RECT));
    ZeroMemory(&m_rcTimeText, sizeof(RECT));
    ZeroMemory(&m_rcHwButton, sizeof(RECT));
    ZeroMemory(&m_rcHdrButton, sizeof(RECT));
    ZeroMemory(&m_rcMergeButton, sizeof(RECT));
    ZeroMemory(&m_rcPeekButton, sizeof(RECT));
    ZeroMemory(&m_rcPeekStrip, sizeof(RECT));
    ZeroMemory(&m_rcPeekClose, sizeof(RECT));
    ZeroMemory(&m_rcPeekZoomOut, sizeof(RECT));
    ZeroMemory(&m_rcPeekZoomReset, sizeof(RECT));
    ZeroMemory(&m_rcPeekZoomIn, sizeof(RECT));
    ZeroMemory(&m_rcPlaylistMergeBtn, sizeof(RECT));
    ZeroMemory(&m_rcWelcomeOpen, sizeof(RECT));
    ZeroMemory(&m_rcWelcomeMerge, sizeof(RECT));
    ZeroMemory(&m_rcWelcomeUrl, sizeof(RECT));
    ZeroMemory(&m_rcWelcomeCodecs, sizeof(RECT));
    m_hwAccelName = L"H/W";
    m_isHdr = false;

    RebuildFonts();
}

void CUIOverlay::RebuildFonts() {
    if (m_hFont) DeleteObject(m_hFont);
    if (m_hMonoFont) DeleteObject(m_hMonoFont);
    if (m_hThumbFont) DeleteObject(m_hThumbFont);
    if (m_hOsdFont) DeleteObject(m_hOsdFont);
    if (m_hSubFont) DeleteObject(m_hSubFont);
    if (m_hWmpFont) DeleteObject(m_hWmpFont);

    int mainSz  = m_highVisibility ? 14 : 12;
    int monoSz  = m_highVisibility ? 13 : 12;
    int thumbSz = m_highVisibility ? 12 : 11;
    int osdSz   = m_highVisibility ? 18 : 15;
    int subSz   = m_highVisibility ? 26 : 20;
    int wmpSz   = m_highVisibility ? 14 : 11;

    m_hFont      = StarFont::MakeUi(mainSz, m_highVisibility ? FW_SEMIBOLD : FW_MEDIUM);
    m_hMonoFont  = StarFont::MakeMono(monoSz, FW_MEDIUM);
    m_hThumbFont = StarFont::MakeUi(thumbSz, FW_SEMIBOLD);
    m_hOsdFont   = StarFont::MakeDisplay(osdSz, FW_SEMIBOLD);
    m_hSubFont   = StarFont::MakeUi(subSz, FW_BOLD);
    m_hWmpFont   = StarFont::MakeUi(wmpSz, m_highVisibility ? FW_MEDIUM : FW_NORMAL);
}

void CUIOverlay::SetHighVisibility(bool enabled) {
    m_highVisibility = enabled;
    m_playlistWidth = enabled ? 320 : 280;
    RebuildFonts();
    SetSkin(m_skinType); // Refresh overlay height for current mode
}

CUIOverlay::~CUIOverlay() {
    if (m_hFont) DeleteObject(m_hFont);
    if (m_hMonoFont) DeleteObject(m_hMonoFont);
    if (m_hThumbFont) DeleteObject(m_hThumbFont);
    if (m_hOsdFont) DeleteObject(m_hOsdFont);
    if (m_hSubFont) DeleteObject(m_hSubFont);
    if (m_hWmpFont) DeleteObject(m_hWmpFont);
}

void CUIOverlay::SetPlaybackState(bool isPlaying, bool isMuted, float volume, double currentSec, double durationSec, float speed) {
    m_isPlaying = isPlaying;
    m_isMuted = isMuted;
    if (!m_isDraggingVolume) {
        m_volume = max(0.0f, min(1.0f, volume));
    }
    if (!m_isScrubbing) {
        m_currentSec = currentSec;
    }
    m_durationSec = max(0.0, durationSec);
    m_playbackSpeed = speed;
}

void CUIOverlay::GetTimelineWindow(double& startSec, double& endSec) const {
    if (m_timelineZoom <= 1.001f || m_durationSec <= 0.0) {
        startSec = 0.0;
        endSec = m_durationSec;
        return;
    }
    double winDur = m_durationSec / m_timelineZoom;
    startSec = (std::max)(0.0, m_currentSec - winDur / 2.0);
    if (startSec + winDur > m_durationSec) {
        startSec = (std::max)(0.0, m_durationSec - winDur);
    }
    endSec = (std::min)(m_durationSec, startSec + winDur);
}

double CUIOverlay::WindowRatioToMediaRatio(double winRatio) const {
    if (m_timelineZoom <= 1.001f || m_durationSec <= 0.0) return winRatio;
    double startSec = 0.0, endSec = m_durationSec;
    GetTimelineWindow(startSec, endSec);
    double sec = startSec + winRatio * (endSec - startSec);
    return (std::max)(0.0, (std::min)(1.0, sec / m_durationSec));
}

double CUIOverlay::MediaRatioToWindowRatio(double mediaRatio) const {
    if (m_timelineZoom <= 1.001f || m_durationSec <= 0.0) return mediaRatio;
    double startSec = 0.0, endSec = m_durationSec;
    GetTimelineWindow(startSec, endSec);
    double winDur = endSec - startSec;
    if (winDur <= 0.0) return 0.0;
    double sec = mediaRatio * m_durationSec;
    return (sec - startSec) / winDur;
}

void CUIOverlay::ZoomInTimeline() {
    float next = m_timelineZoom * 2.0f;
    if (next > 128.0f) next = 128.0f;
    SetTimelineZoom(next);
}

void CUIOverlay::ZoomOutTimeline() {
    float next = m_timelineZoom / 2.0f;
    if (next < 1.0f) next = 1.0f;
    SetTimelineZoom(next);
}

void CUIOverlay::ResetTimelineZoom() {
    SetTimelineZoom(1.0f);
}

void CUIOverlay::ToggleTimelineZoom() {
    if (m_timelineZoom > 1.001f) {
        SetTimelineZoom(1.0f);
    } else {
        SetTimelineZoom(8.0f);
    }
}

void CUIOverlay::ZoomToRange(double startSec, double endSec) {
    if (m_durationSec <= 0.0) {
        ToggleTimelineZoom();
        return;
    }
    if (startSec < 0.0) startSec = 0.0;
    if (endSec <= startSec || endSec > m_durationSec) endSec = m_durationSec;
    double rangeDur = endSec - startSec;
    if (rangeDur <= 0.05) {
        SetTimelineZoom(16.0f);
        return;
    }
    // Set zoom factor so the selection comfortably occupies ~75% of the seekbar width
    float z = (float)(m_durationSec / (rangeDur * 1.35));
    if (z < 1.0f) z = 1.0f;
    if (z > 128.0f) z = 128.0f;
    m_timelineZoom = z;
    wchar_t buf[96];
    swprintf_s(buf, L"Timeline Zoom: %dx (Selection: %s - %s)",
               (int)m_timelineZoom,
               FormatTime(startSec).c_str(),
               FormatTime(endSec).c_str());
    ShowOSD(buf, 2500);
}

void CUIOverlay::SetTimelineZoom(float z) {
    m_timelineZoom = (std::max)(1.0f, (std::min)(128.0f, z));
    if (m_timelineZoom <= 1.001f) {
        m_timelineZoom = 1.0f;
        ShowOSD(L"Timeline Zoom: 1x (Full)", 1500);
    } else {
        double startSec = 0.0, endSec = m_durationSec;
        GetTimelineWindow(startSec, endSec);
        wchar_t buf[96];
        swprintf_s(buf, L"Timeline Zoom: %dx (%s - %s)",
                   (int)m_timelineZoom,
                   FormatTime(startSec).c_str(),
                   FormatTime(endSec).c_str());
        ShowOSD(buf, 2000);
    }
}

void CUIOverlay::ShowOSD(const std::wstring& text, DWORD durationMs) {
    m_osdText = text;
    m_osdExpireTime = GetTickCount() + durationMs;
}

void CUIOverlay::SetVisible(bool visible) {
    m_visible = visible;
    if (visible) {
        m_lastMouseMoveTime = GetTickCount();
    } else {
        m_isHoveringSeek = false;
        m_isHoveringVolume = false;
    }
}

void CUIOverlay::OnMouseLeave() {
    m_mouseX = -1;
    m_mouseY = -1;
    m_peekHoverIdx = -1;
    if (m_isScrubbing || m_isDraggingVolume) {
        // Never cancel an active slider drag or hide the transport bar while mouse capture is dragging!
        return;
    }
    m_isHoveringSeek = false;
    m_isHoveringVolume = false;
    if (m_isPlaying && m_durationSec > 0.0 && !m_showVideoPeek && !m_showPlaylist) {
        m_visible = false;
    }
}

COLORREF CUIOverlay::CycleSubtitleColor() {
    if (m_subtitleColor == RGB(255, 255, 255)) {
        m_subtitleColor = RGB(255, 220, 0); // Cinema Yellow
    } else if (m_subtitleColor == RGB(255, 220, 0)) {
        m_subtitleColor = RGB(0, 220, 255); // Cyan Blue
    } else {
        m_subtitleColor = RGB(255, 255, 255); // Pure White
    }
    return m_subtitleColor;
}

void CUIOverlay::SetSkin(SkinType skin) {
    m_skinType = skin;
    int bonus = m_highVisibility ? 8 : 0;
    if (skin == SKIN_WMP_CLASSIC) {
        m_overlayHeight = 56 + bonus;
    } else if (skin == SKIN_MINIMAL_COMPACT) {
        m_overlayHeight = 36 + bonus;
    } else if (skin == SKIN_REALPLAYER) {
        m_overlayHeight = 52 + bonus;
    } else if (skin == SKIN_POTPLAYER || skin == SKIN_KMPLAYER) {
        m_overlayHeight = 48 + bonus;
    } else if (skin == SKIN_WINAMP) {
        m_overlayHeight = 54 + bonus;
    } else if (skin == SKIN_VLC) {
        m_overlayHeight = 44 + bonus;
    } else if (skin == SKIN_QUICKTIME) {
        m_overlayHeight = 52 + bonus;
    } else if (skin == SKIN_SONY_XPERIA) {
        m_overlayHeight = 54 + bonus;
    } else if (skin == SKIN_POWERDVD) {
        m_overlayHeight = 56 + bonus;
    } else if (skin == SKIN_CINEPLAYER) {
        m_overlayHeight = 54 + bonus;
    } else {
        m_overlayHeight = 50 + bonus;
    }
}

void CUIOverlay::CycleSkin() {
    int next = ((int)m_skinType + 1) % (int)SKIN_COUNT;
    SetSkin((SkinType)next);
    if (m_skinType == SKIN_WMP_CLASSIC) ShowOSD(L"Skin: Windows Media Player");
    else if (m_skinType == SKIN_MODERN_DARK) ShowOSD(L"Skin: Modern Dark");
    else if (m_skinType == SKIN_MINIMAL_COMPACT) ShowOSD(L"Skin: Minimal Compact");
    else if (m_skinType == SKIN_REALPLAYER) ShowOSD(L"Skin: RealPlayer Carbon & Cyan");
    else if (m_skinType == SKIN_POTPLAYER) ShowOSD(L"Skin: PotPlayer Onyx & Amber");
    else if (m_skinType == SKIN_KMPLAYER) ShowOSD(L"Skin: KMPlayer Royal Violet & Obsidian");
    else if (m_skinType == SKIN_WINAMP) ShowOSD(L"Skin: Winamp Classic (Matrix Green)");
    else if (m_skinType == SKIN_VLC) ShowOSD(L"Skin: VLC Minimalist (Safety Orange)");
    else if (m_skinType == SKIN_QUICKTIME) ShowOSD(L"Skin: QuickTime 7 Pro (Brushed Metal & Cobalt)");
    else if (m_skinType == SKIN_SONY_XPERIA) ShowOSD(L"Skin: Sony Xperia Album (Obsidian & BRAVIA Engine)");
    else if (m_skinType == SKIN_POWERDVD) ShowOSD(L"Skin: CyberLink PowerDVD (Cobalt Chrome & LCD)");
    else if (m_skinType == SKIN_CINEPLAYER) ShowOSD(L"Skin: Sonic CinePlayer (Brushed Gunmetal Cinema)");
}

void CUIOverlay::UpdateLayout(int winWidth, int winHeight) {
    int top = winHeight - m_overlayHeight;
    int pad = 5;

    if (m_skinType == SKIN_WMP_CLASSIC) {
        // WMP 11 Layout: Center circular Play button with Prev/Next flanking it
        int cx = winWidth / 2;
        int playR = 17;
        m_rcPlayButton.left = cx - playR;
        m_rcPlayButton.right = cx + playR;
        m_rcPlayButton.top = top + (m_overlayHeight - playR * 2) / 2 + 3;
        m_rcPlayButton.bottom = m_rcPlayButton.top + playR * 2;

        m_rcPrevButton.right = m_rcPlayButton.left - 6;
        m_rcPrevButton.left = m_rcPrevButton.right - 22;
        m_rcPrevButton.top = top + (m_overlayHeight - 20) / 2 + 3;
        m_rcPrevButton.bottom = m_rcPrevButton.top + 20;

        m_rcNextButton.left = m_rcPlayButton.right + 6;
        m_rcNextButton.right = m_rcNextButton.left + 22;
        m_rcNextButton.top = top + (m_overlayHeight - 20) / 2 + 3;
        m_rcNextButton.bottom = m_rcNextButton.top + 20;

        // Top full-width seekbar in WMP style
        m_rcSeekBar.left = 12;
        m_rcSeekBar.right = winWidth - 12;
        m_rcSeekBar.top = top + 2;
        m_rcSeekBar.bottom = top + 10;

        // Left side: Time text & Speed
        m_rcTimeText.left = 12;
        m_rcTimeText.right = m_highVisibility ? 132 : 104;
        m_rcTimeText.top = top + 14;
        m_rcTimeText.bottom = winHeight;

        m_rcSpeedButton.left = m_rcTimeText.right + 4;
        m_rcSpeedButton.right = m_rcSpeedButton.left + (m_highVisibility ? 44 : 36);
        m_rcSpeedButton.top = top + 22;
        m_rcSpeedButton.bottom = m_rcSpeedButton.top + 20;

        // Right side: Volume, Mute, Fullscreen, Popout, Skin
        int rX = winWidth - pad;

        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - 22;
        m_rcFullscreenButton.top = top + 22;
        m_rcFullscreenButton.bottom = m_rcFullscreenButton.top + 22;
        rX = m_rcFullscreenButton.left - pad;

        if (m_showPopOut) {
            m_rcPopoutButton.right = rX;
            m_rcPopoutButton.left = rX - 22;
            m_rcPopoutButton.top = top + 22;
            m_rcPopoutButton.bottom = m_rcPopoutButton.top + 22;
            rX = m_rcPopoutButton.left - pad;
        }

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 32;
        m_rcSkinButton.top = top + 22;
        m_rcSkinButton.bottom = m_rcSkinButton.top + 20;
        rX = m_rcSkinButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 45;
        m_rcVolumeSlider.top = top + 28;
        m_rcVolumeSlider.bottom = m_rcVolumeSlider.top + 8;
        rX = m_rcVolumeSlider.left - 2;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 20;
        m_rcMuteButton.top = top + 22;
        m_rcMuteButton.bottom = m_rcMuteButton.top + 20;
    } else if (m_skinType == SKIN_REALPLAYER) {
        // RealPlayer Layout: Left badge, pill Play, Prev/Next, sleek Cyan Seekbar, LED Timecode
        int btnH = 24;

        // Left side: RealPlayer Badge at 8..30, Play button at 36..72, Prev at 76..98, Next at 102..124
        m_rcPlayButton.left = 36;
        m_rcPlayButton.right = 72;
        m_rcPlayButton.top = top + (m_overlayHeight - btnH) / 2;
        m_rcPlayButton.bottom = m_rcPlayButton.top + btnH;

        m_rcPrevButton.left = 76;
        m_rcPrevButton.right = 98;
        m_rcPrevButton.top = top + (m_overlayHeight - 20) / 2;
        m_rcPrevButton.bottom = m_rcPrevButton.top + 20;

        m_rcNextButton.left = 102;
        m_rcNextButton.right = 124;
        m_rcNextButton.top = top + (m_overlayHeight - 20) / 2;
        m_rcNextButton.bottom = m_rcNextButton.top + 20;

        // Right side buttons
        int rX = winWidth - pad;

        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - btnH;
        m_rcFullscreenButton.top = top + (m_overlayHeight - btnH) / 2;
        m_rcFullscreenButton.bottom = m_rcFullscreenButton.top + btnH;
        rX = m_rcFullscreenButton.left - pad;

        if (m_showPopOut) {
            m_rcPopoutButton.right = rX;
            m_rcPopoutButton.left = rX - btnH;
            m_rcPopoutButton.top = top + (m_overlayHeight - btnH) / 2;
            m_rcPopoutButton.bottom = m_rcPopoutButton.top + btnH;
            rX = m_rcPopoutButton.left - pad;
        }

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 36;
        m_rcSkinButton.top = top + (m_overlayHeight - 20) / 2;
        m_rcSkinButton.bottom = m_rcSkinButton.top + 20;
        rX = m_rcSkinButton.left - pad;

        m_rcSnapButton.right = rX;
        m_rcSnapButton.left = rX - btnH;
        m_rcSnapButton.top = top + (m_overlayHeight - btnH) / 2;
        m_rcSnapButton.bottom = m_rcSnapButton.top + btnH;
        rX = m_rcSnapButton.left - pad;

        m_rcSubButton.right = rX;
        m_rcSubButton.left = rX - 24;
        m_rcSubButton.top = top + (m_overlayHeight - 20) / 2;
        m_rcSubButton.bottom = m_rcSubButton.top + 20;
        rX = m_rcSubButton.left - pad;

        m_rcAudioButton.right = rX;
        m_rcAudioButton.left = rX - 24;
        m_rcAudioButton.top = top + (m_overlayHeight - 20) / 2;
        m_rcAudioButton.bottom = m_rcAudioButton.top + 20;
        rX = m_rcAudioButton.left - pad;

        m_rcSpeedButton.right = rX;
        m_rcSpeedButton.left = rX - 36;
        m_rcSpeedButton.top = top + (m_overlayHeight - 20) / 2;
        m_rcSpeedButton.bottom = m_rcSpeedButton.top + 20;
        rX = m_rcSpeedButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 44;
        m_rcVolumeSlider.top = top + (m_overlayHeight - 8) / 2;
        m_rcVolumeSlider.bottom = m_rcVolumeSlider.top + 8;
        rX = m_rcVolumeSlider.left - 2;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 22;
        m_rcMuteButton.top = top + (m_overlayHeight - 22) / 2;
        m_rcMuteButton.bottom = m_rcMuteButton.top + 22;
        rX = m_rcMuteButton.left - pad;

        m_rcTimeText.right = rX;
        m_rcTimeText.left = (std::max)(m_rcTimeText.right - 90, m_rcNextButton.right + 70);
        m_rcTimeText.top = top;
        m_rcTimeText.bottom = winHeight;

        m_rcSeekBar.left = m_rcNextButton.right + 8;
        m_rcSeekBar.right = (std::max)(m_rcSeekBar.left + 20, m_rcTimeText.left - pad);
        m_rcSeekBar.top = top + (m_overlayHeight - 10) / 2;
        m_rcSeekBar.bottom = m_rcSeekBar.top + 10;
    } else if (m_skinType == SKIN_WINAMP) {
        // Winamp Classic Zinc & Matrix Green Layout
        int cy = top + m_overlayHeight / 2;
        int btnH = 20;

        m_rcPlayButton.left = 34;
        m_rcPlayButton.right = 56;
        m_rcPlayButton.top = cy - 10;
        m_rcPlayButton.bottom = cy + 10;

        m_rcStopButton.left = 58;
        m_rcStopButton.right = 80;
        m_rcStopButton.top = cy - 10;
        m_rcStopButton.bottom = cy + 10;

        m_rcPrevButton.left = 82;
        m_rcPrevButton.right = 104;
        m_rcPrevButton.top = cy - 10;
        m_rcPrevButton.bottom = cy + 10;

        m_rcNextButton.left = 106;
        m_rcNextButton.right = 128;
        m_rcNextButton.top = cy - 10;
        m_rcNextButton.bottom = cy + 10;

        m_rcTimeText.left = 132;
        m_rcTimeText.right = 215;
        m_rcTimeText.top = top;
        m_rcTimeText.bottom = winHeight;

        // Right side buttons
        int rX = winWidth - pad;

        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - btnH;
        m_rcFullscreenButton.top = cy - 10;
        m_rcFullscreenButton.bottom = cy + 10;
        rX = m_rcFullscreenButton.left - pad;

        if (m_showPopOut) {
            m_rcPopoutButton.right = rX;
            m_rcPopoutButton.left = rX - btnH;
            m_rcPopoutButton.top = cy - 10;
            m_rcPopoutButton.bottom = cy + 10;
            rX = m_rcPopoutButton.left - pad;
        }

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 36;
        m_rcSkinButton.top = cy - 9;
        m_rcSkinButton.bottom = cy + 9;
        rX = m_rcSkinButton.left - pad;

        m_rcSnapButton.right = rX;
        m_rcSnapButton.left = rX - btnH;
        m_rcSnapButton.top = cy - 10;
        m_rcSnapButton.bottom = cy + 10;
        rX = m_rcSnapButton.left - pad;

        m_rcSubButton.right = rX;
        m_rcSubButton.left = rX - 24;
        m_rcSubButton.top = cy - 9;
        m_rcSubButton.bottom = cy + 9;
        rX = m_rcSubButton.left - pad;

        m_rcAudioButton.right = rX;
        m_rcAudioButton.left = rX - 24;
        m_rcAudioButton.top = cy - 9;
        m_rcAudioButton.bottom = cy + 9;
        rX = m_rcAudioButton.left - pad;

        m_rcSpeedButton.right = rX;
        m_rcSpeedButton.left = rX - 34;
        m_rcSpeedButton.top = cy - 9;
        m_rcSpeedButton.bottom = cy + 9;
        rX = m_rcSpeedButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 44;
        m_rcVolumeSlider.top = cy - 4;
        m_rcVolumeSlider.bottom = cy + 4;
        rX = m_rcVolumeSlider.left - 2;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 20;
        m_rcMuteButton.top = cy - 10;
        m_rcMuteButton.bottom = cy + 10;
        rX = m_rcMuteButton.left - pad;

        m_rcSeekBar.left = m_rcTimeText.right + 10;
        m_rcSeekBar.right = (std::max)((int)m_rcSeekBar.left + 20, (int)(rX - 8));
        m_rcSeekBar.top = cy - 5;
        m_rcSeekBar.bottom = cy + 5;
    } else if (m_skinType == SKIN_VLC) {
        // VLC Minimalist Slate & Safety Orange Layout
        int cy = top + m_overlayHeight / 2;
        int btnH = 20;

        m_rcPlayButton.left = 32;
        m_rcPlayButton.right = 54;
        m_rcPlayButton.top = cy - 10;
        m_rcPlayButton.bottom = cy + 10;

        m_rcStopButton.left = 56;
        m_rcStopButton.right = 78;
        m_rcStopButton.top = cy - 10;
        m_rcStopButton.bottom = cy + 10;

        m_rcPrevButton.left = 80;
        m_rcPrevButton.right = 100;
        m_rcPrevButton.top = cy - 9;
        m_rcPrevButton.bottom = cy + 9;

        m_rcNextButton.left = 102;
        m_rcNextButton.right = 122;
        m_rcNextButton.top = cy - 9;
        m_rcNextButton.bottom = cy + 9;

        m_rcTimeText.left = 126;
        m_rcTimeText.right = 210;
        m_rcTimeText.top = top;
        m_rcTimeText.bottom = winHeight;

        // Right side buttons
        int rX = winWidth - pad;

        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - btnH;
        m_rcFullscreenButton.top = cy - 10;
        m_rcFullscreenButton.bottom = cy + 10;
        rX = m_rcFullscreenButton.left - pad;

        if (m_showPopOut) {
            m_rcPopoutButton.right = rX;
            m_rcPopoutButton.left = rX - btnH;
            m_rcPopoutButton.top = cy - 10;
            m_rcPopoutButton.bottom = cy + 10;
            rX = m_rcPopoutButton.left - pad;
        }

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 34;
        m_rcSkinButton.top = cy - 9;
        m_rcSkinButton.bottom = cy + 9;
        rX = m_rcSkinButton.left - pad;

        m_rcSnapButton.right = rX;
        m_rcSnapButton.left = rX - btnH;
        m_rcSnapButton.top = cy - 10;
        m_rcSnapButton.bottom = cy + 10;
        rX = m_rcSnapButton.left - pad;

        m_rcSubButton.right = rX;
        m_rcSubButton.left = rX - 24;
        m_rcSubButton.top = cy - 9;
        m_rcSubButton.bottom = cy + 9;
        rX = m_rcSubButton.left - pad;

        m_rcAudioButton.right = rX;
        m_rcAudioButton.left = rX - 24;
        m_rcAudioButton.top = cy - 9;
        m_rcAudioButton.bottom = cy + 9;
        rX = m_rcAudioButton.left - pad;

        m_rcSpeedButton.right = rX;
        m_rcSpeedButton.left = rX - 34;
        m_rcSpeedButton.top = cy - 9;
        m_rcSpeedButton.bottom = cy + 9;
        rX = m_rcSpeedButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 44;
        m_rcVolumeSlider.top = cy - 4;
        m_rcVolumeSlider.bottom = cy + 4;
        rX = m_rcVolumeSlider.left - 2;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 20;
        m_rcMuteButton.top = cy - 10;
        m_rcMuteButton.bottom = cy + 10;
        rX = m_rcMuteButton.left - pad;

        m_rcSeekBar.left = m_rcTimeText.right + 10;
        m_rcSeekBar.right = (std::max)((int)m_rcSeekBar.left + 20, (int)(rX - 8));
        m_rcSeekBar.top = cy - 4;
        m_rcSeekBar.bottom = cy + 4;
    } else if (m_skinType == SKIN_QUICKTIME) {
        // QuickTime 7 Pro Brushed Aluminum Layout
        int cy = top + m_overlayHeight / 2;
        int cx = winWidth / 2;

        // Transport cluster around center
        m_rcPrevButton.left = cx - 50;
        m_rcPrevButton.right = cx - 26;
        m_rcPrevButton.top = cy - 10;
        m_rcPrevButton.bottom = cy + 10;

        m_rcPlayButton.left = cx - 22;
        m_rcPlayButton.right = cx + 22;
        m_rcPlayButton.top = cy - 14;
        m_rcPlayButton.bottom = cy + 14;

        m_rcNextButton.left = cx + 26;
        m_rcNextButton.right = cx + 50;
        m_rcNextButton.top = cy - 10;
        m_rcNextButton.bottom = cy + 10;

        // Timecode LCD box on the left side
        m_rcTimeText.left = 48;
        m_rcTimeText.right = 168;
        m_rcTimeText.top = top + 15;
        m_rcTimeText.bottom = top + 37;

        // Scrubber / Seek bar
        m_rcSeekBar.left = 180;
        m_rcSeekBar.right = (std::max)(180 + 30, winWidth - 190);
        m_rcSeekBar.top = cy - 5;
        m_rcSeekBar.bottom = cy + 5;

        // Volume slider
        m_rcVolumeSlider.left = winWidth - 175;
        m_rcVolumeSlider.right = winWidth - 95;
        m_rcVolumeSlider.top = cy - 5;
        m_rcVolumeSlider.bottom = cy + 5;

        // Right side buttons
        m_rcStopButton.left = winWidth - 85;
        m_rcStopButton.right = winWidth - 65;
        m_rcStopButton.top = cy - 10;
        m_rcStopButton.bottom = cy + 10;

        m_rcFullscreenButton.left = winWidth - 55;
        m_rcFullscreenButton.right = winWidth - 35;
        m_rcFullscreenButton.top = cy - 10;
        m_rcFullscreenButton.bottom = cy + 10;

        m_rcPopoutButton.left = winWidth - 25;
        m_rcPopoutButton.right = winWidth - 5;
        m_rcPopoutButton.top = cy - 10;
        m_rcPopoutButton.bottom = cy + 10;
    } else if (m_skinType == SKIN_SONY_XPERIA) {
        // Sony Xperia Album (Obsidian & BRAVIA Engine) Layout
        int cy = top + m_overlayHeight / 2;
        int btnH = 22;

        // Sony Album Floating Circular Play Button
        m_rcPlayButton.left = 44;
        m_rcPlayButton.right = 78;
        m_rcPlayButton.top = cy - 17;
        m_rcPlayButton.bottom = cy + 17;

        m_rcPrevButton.left = 84;
        m_rcPrevButton.right = 104;
        m_rcPrevButton.top = cy - 10;
        m_rcPrevButton.bottom = cy + 10;

        m_rcNextButton.left = 108;
        m_rcNextButton.right = 128;
        m_rcNextButton.top = cy - 10;
        m_rcNextButton.bottom = cy + 10;

        m_rcStopButton.left = 132;
        m_rcStopButton.right = 152;
        m_rcStopButton.top = cy - 10;
        m_rcStopButton.bottom = cy + 10;

        m_rcTimeText.left = 156;
        m_rcTimeText.right = 248;
        m_rcTimeText.top = top;
        m_rcTimeText.bottom = winHeight;

        // Right side buttons
        int rX = winWidth - pad;

        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - btnH;
        m_rcFullscreenButton.top = cy - 11;
        m_rcFullscreenButton.bottom = cy + 11;
        rX = m_rcFullscreenButton.left - pad;

        if (m_showPopOut) {
            m_rcPopoutButton.right = rX;
            m_rcPopoutButton.left = rX - btnH;
            m_rcPopoutButton.top = cy - 11;
            m_rcPopoutButton.bottom = cy + 11;
            rX = m_rcPopoutButton.left - pad;
        }

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 44;
        m_rcSkinButton.top = cy - 10;
        m_rcSkinButton.bottom = cy + 10;
        rX = m_rcSkinButton.left - pad;

        // BRAVIA Engine Badge (clickable)
        m_rcBraviaBadge.right = rX;
        m_rcBraviaBadge.left = rX - 78;
        m_rcBraviaBadge.top = cy - 10;
        m_rcBraviaBadge.bottom = cy + 10;
        rX = m_rcBraviaBadge.left - pad;

        m_rcPlaylistToggleBtn.right = rX;
        m_rcPlaylistToggleBtn.left = rX - 24;
        m_rcPlaylistToggleBtn.top = cy - 10;
        m_rcPlaylistToggleBtn.bottom = cy + 10;
        rX = m_rcPlaylistToggleBtn.left - pad;

        m_rcSnapButton.right = rX;
        m_rcSnapButton.left = rX - btnH;
        m_rcSnapButton.top = cy - 11;
        m_rcSnapButton.bottom = cy + 11;
        rX = m_rcSnapButton.left - pad;

        m_rcSubButton.right = rX;
        m_rcSubButton.left = rX - 24;
        m_rcSubButton.top = cy - 10;
        m_rcSubButton.bottom = cy + 10;
        rX = m_rcSubButton.left - pad;

        m_rcAudioButton.right = rX;
        m_rcAudioButton.left = rX - 24;
        m_rcAudioButton.top = cy - 10;
        m_rcAudioButton.bottom = cy + 10;
        rX = m_rcAudioButton.left - pad;

        m_rcSpeedButton.right = rX;
        m_rcSpeedButton.left = rX - 36;
        m_rcSpeedButton.top = cy - 10;
        m_rcSpeedButton.bottom = cy + 10;
        rX = m_rcSpeedButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 44;
        m_rcVolumeSlider.top = cy - 4;
        m_rcVolumeSlider.bottom = cy + 4;
        rX = m_rcVolumeSlider.left - 2;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 22;
        m_rcMuteButton.top = cy - 11;
        m_rcMuteButton.bottom = cy + 11;
        rX = m_rcMuteButton.left - pad;

        m_rcSeekBar.left = m_rcTimeText.right + 10;
        m_rcSeekBar.right = (std::max)((int)m_rcSeekBar.left + 20, (int)(rX - 8));
        m_rcSeekBar.top = cy - 5;
        m_rcSeekBar.bottom = cy + 5;
    } else if (m_skinType == SKIN_KMPLAYER) {
        // KMPlayer Royal Violet & Obsidian Layout
        int cy = top + m_overlayHeight / 2;
        int btnH = 22;

        m_rcPlayButton.left = 32;
        m_rcPlayButton.right = 56;
        m_rcPlayButton.top = cy - 12;
        m_rcPlayButton.bottom = cy + 12;

        m_rcStopButton.left = 60;
        m_rcStopButton.right = 84;
        m_rcStopButton.top = cy - 12;
        m_rcStopButton.bottom = cy + 12;

        m_rcPrevButton.left = 88;
        m_rcPrevButton.right = 108;
        m_rcPrevButton.top = cy - 10;
        m_rcPrevButton.bottom = cy + 10;

        m_rcNextButton.left = 112;
        m_rcNextButton.right = 132;
        m_rcNextButton.top = cy - 10;
        m_rcNextButton.bottom = cy + 10;

        m_rcTimeText.left = 136;
        m_rcTimeText.right = 224;
        m_rcTimeText.top = top;
        m_rcTimeText.bottom = winHeight;

        m_rcUrlButton.left = 228;
        m_rcUrlButton.right = 266;
        m_rcUrlButton.top = cy - 9;
        m_rcUrlButton.bottom = cy + 9;

        m_rc3DButton.left = 270;
        m_rc3DButton.right = 300;
        m_rc3DButton.top = cy - 9;
        m_rc3DButton.bottom = cy + 9;

        // Right side buttons
        int rX = winWidth - pad;

        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - btnH;
        m_rcFullscreenButton.top = cy - 11;
        m_rcFullscreenButton.bottom = cy + 11;
        rX = m_rcFullscreenButton.left - pad;

        if (m_showPopOut) {
            m_rcPopoutButton.right = rX;
            m_rcPopoutButton.left = rX - btnH;
            m_rcPopoutButton.top = cy - 11;
            m_rcPopoutButton.bottom = cy + 11;
            rX = m_rcPopoutButton.left - pad;
        }

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 36;
        m_rcSkinButton.top = cy - 10;
        m_rcSkinButton.bottom = cy + 10;
        rX = m_rcSkinButton.left - pad;

        m_rcSnapButton.right = rX;
        m_rcSnapButton.left = rX - btnH;
        m_rcSnapButton.top = cy - 11;
        m_rcSnapButton.bottom = cy + 11;
        rX = m_rcSnapButton.left - pad;

        m_rcSubButton.right = rX;
        m_rcSubButton.left = rX - 24;
        m_rcSubButton.top = cy - 10;
        m_rcSubButton.bottom = cy + 10;
        rX = m_rcSubButton.left - pad;

        m_rcAudioButton.right = rX;
        m_rcAudioButton.left = rX - 24;
        m_rcAudioButton.top = cy - 10;
        m_rcAudioButton.bottom = cy + 10;
        rX = m_rcAudioButton.left - pad;

        m_rcSpeedButton.right = rX;
        m_rcSpeedButton.left = rX - 36;
        m_rcSpeedButton.top = cy - 10;
        m_rcSpeedButton.bottom = cy + 10;
        rX = m_rcSpeedButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 44;
        m_rcVolumeSlider.top = cy - 4;
        m_rcVolumeSlider.bottom = cy + 4;
        rX = m_rcVolumeSlider.left - 2;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 22;
        m_rcMuteButton.top = cy - 11;
        m_rcMuteButton.bottom = cy + 11;
        rX = m_rcMuteButton.left - pad;

        m_rcSeekBar.left = m_rc3DButton.right + 10;
        m_rcSeekBar.right = (std::max)((int)m_rcSeekBar.left + 20, (int)(rX - 8));
        m_rcSeekBar.top = cy - 5;
        m_rcSeekBar.bottom = cy + 5;
    } else if (m_skinType == SKIN_POTPLAYER) {
        // PotPlayer Onyx & Amber Layout
        int cy = top + m_overlayHeight / 2;
        int btnH = 22;

        m_rcPlayButton.left = 32;
        m_rcPlayButton.right = 56;
        m_rcPlayButton.top = cy - 12;
        m_rcPlayButton.bottom = cy + 12;

        m_rcStopButton.left = 60;
        m_rcStopButton.right = 84;
        m_rcStopButton.top = cy - 12;
        m_rcStopButton.bottom = cy + 12;

        m_rcPrevButton.left = 88;
        m_rcPrevButton.right = 108;
        m_rcPrevButton.top = cy - 10;
        m_rcPrevButton.bottom = cy + 10;

        m_rcNextButton.left = 112;
        m_rcNextButton.right = 132;
        m_rcNextButton.top = cy - 10;
        m_rcNextButton.bottom = cy + 10;

        m_rcTimeText.left = 136;
        m_rcTimeText.right = 224;
        m_rcTimeText.top = top;
        m_rcTimeText.bottom = winHeight;

        m_rcHwButton.left = 228;
        m_rcHwButton.right = 266;
        m_rcHwButton.top = cy - 9;
        m_rcHwButton.bottom = cy + 9;

        m_rcHdrButton.left = 270;
        m_rcHdrButton.right = 304;
        m_rcHdrButton.top = cy - 9;
        m_rcHdrButton.bottom = cy + 9;

        // Right side buttons
        int rX = winWidth - pad;

        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - btnH;
        m_rcFullscreenButton.top = cy - 11;
        m_rcFullscreenButton.bottom = cy + 11;
        rX = m_rcFullscreenButton.left - pad;

        if (m_showPopOut) {
            m_rcPopoutButton.right = rX;
            m_rcPopoutButton.left = rX - btnH;
            m_rcPopoutButton.top = cy - 11;
            m_rcPopoutButton.bottom = cy + 11;
            rX = m_rcPopoutButton.left - pad;
        }

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 36;
        m_rcSkinButton.top = cy - 10;
        m_rcSkinButton.bottom = cy + 10;
        rX = m_rcSkinButton.left - pad;

        m_rcSnapButton.right = rX;
        m_rcSnapButton.left = rX - btnH;
        m_rcSnapButton.top = cy - 11;
        m_rcSnapButton.bottom = cy + 11;
        rX = m_rcSnapButton.left - pad;

        m_rcSubButton.right = rX;
        m_rcSubButton.left = rX - 24;
        m_rcSubButton.top = cy - 10;
        m_rcSubButton.bottom = cy + 10;
        rX = m_rcSubButton.left - pad;

        m_rcAudioButton.right = rX;
        m_rcAudioButton.left = rX - 24;
        m_rcAudioButton.top = cy - 10;
        m_rcAudioButton.bottom = cy + 10;
        rX = m_rcAudioButton.left - pad;

        m_rcSpeedButton.right = rX;
        m_rcSpeedButton.left = rX - 36;
        m_rcSpeedButton.top = cy - 10;
        m_rcSpeedButton.bottom = cy + 10;
        rX = m_rcSpeedButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 44;
        m_rcVolumeSlider.top = cy - 4;
        m_rcVolumeSlider.bottom = cy + 4;
        rX = m_rcVolumeSlider.left - 2;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 22;
        m_rcMuteButton.top = cy - 11;
        m_rcMuteButton.bottom = cy + 11;
        rX = m_rcMuteButton.left - pad;

        m_rcSeekBar.left = m_rcHdrButton.right + 10;
        m_rcSeekBar.right = (std::max)((int)m_rcSeekBar.left + 20, (int)(rX - 8));
        m_rcSeekBar.top = cy - 5;
        m_rcSeekBar.bottom = cy + 5;
    } else if (m_skinType == SKIN_POWERDVD) {
        // PowerDVD Layout: circular disc shuttle wheel on left, LCD segment display, center scrubber
        int cy = top + m_overlayHeight / 2;
        int btnH = 22;

        m_rcPlayButton.left = 18;
        m_rcPlayButton.right = 54;
        m_rcPlayButton.top = cy - 18;
        m_rcPlayButton.bottom = cy + 18;

        m_rcStopButton.left = 60;
        m_rcStopButton.right = 80;
        m_rcStopButton.top = cy - 10;
        m_rcStopButton.bottom = cy + 10;

        m_rcPrevButton.left = 84;
        m_rcPrevButton.right = 104;
        m_rcPrevButton.top = cy - 10;
        m_rcPrevButton.bottom = cy + 10;

        m_rcNextButton.left = 108;
        m_rcNextButton.right = 128;
        m_rcNextButton.top = cy - 10;
        m_rcNextButton.bottom = cy + 10;

        m_rcTimeText.left = 134;
        m_rcTimeText.right = 236;
        m_rcTimeText.top = cy - 12;
        m_rcTimeText.bottom = cy + 12;

        int rX = winWidth - pad;
        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - btnH;
        m_rcFullscreenButton.top = cy - 11;
        m_rcFullscreenButton.bottom = cy + 11;
        rX = m_rcFullscreenButton.left - pad;

        m_rcPlaylistToggleBtn.right = rX;
        m_rcPlaylistToggleBtn.left = rX - 24;
        m_rcPlaylistToggleBtn.top = cy - 10;
        m_rcPlaylistToggleBtn.bottom = cy + 10;
        rX = m_rcPlaylistToggleBtn.left - pad;

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 52;
        m_rcSkinButton.top = cy - 10;
        m_rcSkinButton.bottom = cy + 10;
        rX = m_rcSkinButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 44;
        m_rcVolumeSlider.top = cy - 4;
        m_rcVolumeSlider.bottom = cy + 4;
        rX = m_rcVolumeSlider.left - 2;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 22;
        m_rcMuteButton.top = cy - 11;
        m_rcMuteButton.bottom = cy + 11;
        rX = m_rcMuteButton.left - pad;

        m_rcSeekBar.left = m_rcTimeText.right + 12;
        m_rcSeekBar.right = (std::max)((int)m_rcSeekBar.left + 20, (int)(rX - 8));
        m_rcSeekBar.top = cy - 5;
        m_rcSeekBar.bottom = cy + 5;
    } else if (m_skinType == SKIN_CINEPLAYER) {
        // Sonic CinePlayer Layout: brushed gunmetal titanium with sapphire blue LED and cinema cluster
        int cy = top + m_overlayHeight / 2;
        int btnH = 22;

        m_rcPlayButton.left = 22;
        m_rcPlayButton.right = 52;
        m_rcPlayButton.top = cy - 15;
        m_rcPlayButton.bottom = cy + 15;

        m_rcPrevButton.left = 58;
        m_rcPrevButton.right = 78;
        m_rcPrevButton.top = cy - 10;
        m_rcPrevButton.bottom = cy + 10;

        m_rcStopButton.left = 82;
        m_rcStopButton.right = 102;
        m_rcStopButton.top = cy - 10;
        m_rcStopButton.bottom = cy + 10;

        m_rcNextButton.left = 106;
        m_rcNextButton.right = 126;
        m_rcNextButton.top = cy - 10;
        m_rcNextButton.bottom = cy + 10;

        m_rcTimeText.left = 132;
        m_rcTimeText.right = 230;
        m_rcTimeText.top = cy - 11;
        m_rcTimeText.bottom = cy + 11;

        int rX = winWidth - pad;
        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - btnH;
        m_rcFullscreenButton.top = cy - 11;
        m_rcFullscreenButton.bottom = cy + 11;
        rX = m_rcFullscreenButton.left - pad;

        m_rcPlaylistToggleBtn.right = rX;
        m_rcPlaylistToggleBtn.left = rX - 24;
        m_rcPlaylistToggleBtn.top = cy - 10;
        m_rcPlaylistToggleBtn.bottom = cy + 10;
        rX = m_rcPlaylistToggleBtn.left - pad;

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 52;
        m_rcSkinButton.top = cy - 10;
        m_rcSkinButton.bottom = cy + 10;
        rX = m_rcSkinButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 44;
        m_rcVolumeSlider.top = cy - 4;
        m_rcVolumeSlider.bottom = cy + 4;
        rX = m_rcVolumeSlider.left - 2;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 22;
        m_rcMuteButton.top = cy - 11;
        m_rcMuteButton.bottom = cy + 11;
        rX = m_rcMuteButton.left - pad;

        m_rcSeekBar.left = m_rcTimeText.right + 12;
        m_rcSeekBar.right = (std::max)((int)m_rcSeekBar.left + 20, (int)(rX - 8));
        m_rcSeekBar.top = cy - 5;
        m_rcSeekBar.bottom = cy + 5;
    } else {
        // Modern Dark / Minimal Layout
        int btnH = (m_skinType == SKIN_MINIMAL_COMPACT) ? 20 : 26;
        int btnW = btnH;
        ZeroMemory(&m_rcPrevButton, sizeof(RECT));
        ZeroMemory(&m_rcNextButton, sizeof(RECT));
        ZeroMemory(&m_rcMergeButton, sizeof(RECT));
        ZeroMemory(&m_rcPeekButton, sizeof(RECT));
        ZeroMemory(&m_rcPlaylistToggleBtn, sizeof(RECT));

        // Left side: Prev, Play, Next
        int lX = pad + 4;
        if (m_skinType != SKIN_MINIMAL_COMPACT && winWidth >= 560) {
            m_rcPrevButton = { lX, top + (m_overlayHeight - 22) / 2, lX + 22, top + (m_overlayHeight - 22) / 2 + 22 };
            lX = m_rcPrevButton.right + 4;
        }
        m_rcPlayButton.left = lX;
        m_rcPlayButton.top = top + (m_overlayHeight - btnH) / 2;
        m_rcPlayButton.right = m_rcPlayButton.left + btnW;
        m_rcPlayButton.bottom = m_rcPlayButton.top + btnH;
        lX = m_rcPlayButton.right + 4;
        if (m_skinType != SKIN_MINIMAL_COMPACT && winWidth >= 560) {
            m_rcNextButton = { lX, top + (m_overlayHeight - 22) / 2, lX + 22, top + (m_overlayHeight - 22) / 2 + 22 };
            lX = m_rcNextButton.right + 6;
        }

        // Right side buttons
        int rX = winWidth - pad - 2;

        m_rcFullscreenButton.right = rX;
        m_rcFullscreenButton.left = rX - btnW;
        m_rcFullscreenButton.top = top + (m_overlayHeight - btnH) / 2;
        m_rcFullscreenButton.bottom = m_rcFullscreenButton.top + btnH;
        rX = m_rcFullscreenButton.left - pad;

        if (m_showPopOut) {
            m_rcPopoutButton.right = rX;
            m_rcPopoutButton.left = rX - btnW;
            m_rcPopoutButton.top = top + (m_overlayHeight - btnH) / 2;
            m_rcPopoutButton.bottom = m_rcPopoutButton.top + btnH;
            rX = m_rcPopoutButton.left - pad;
        }

        m_rcSkinButton.right = rX;
        m_rcSkinButton.left = rX - 36;
        m_rcSkinButton.top = top + (m_overlayHeight - 22) / 2;
        m_rcSkinButton.bottom = m_rcSkinButton.top + 22;
        rX = m_rcSkinButton.left - pad;

        if (!m_showPopOut && m_skinType != SKIN_MINIMAL_COMPACT && winWidth >= 680) {
            m_rcPlaylistToggleBtn.right = rX;
            m_rcPlaylistToggleBtn.left = rX - 36;
            m_rcPlaylistToggleBtn.top = top + (m_overlayHeight - 22) / 2;
            m_rcPlaylistToggleBtn.bottom = m_rcPlaylistToggleBtn.top + 22;
            rX = m_rcPlaylistToggleBtn.left - pad;

            m_rcMergeButton.right = rX;
            m_rcMergeButton.left = rX - 48;
            m_rcMergeButton.top = top + (m_overlayHeight - 22) / 2;
            m_rcMergeButton.bottom = m_rcMergeButton.top + 22;
            rX = m_rcMergeButton.left - pad;

            if (winWidth >= 740) {
                m_rcPeekButton.right = rX;
                m_rcPeekButton.left = rX - 42;
                m_rcPeekButton.top = top + (m_overlayHeight - 22) / 2;
                m_rcPeekButton.bottom = m_rcPeekButton.top + 22;
                rX = m_rcPeekButton.left - pad;
            }
        }

        m_rcSnapButton.right = rX;
        m_rcSnapButton.left = rX - btnW;
        m_rcSnapButton.top = top + (m_overlayHeight - btnH) / 2;
        m_rcSnapButton.bottom = m_rcSnapButton.top + btnH;
        rX = m_rcSnapButton.left - pad;

        m_rcSubButton.right = rX;
        m_rcSubButton.left = rX - 26;
        m_rcSubButton.top = top + (m_overlayHeight - 22) / 2;
        m_rcSubButton.bottom = m_rcSubButton.top + 22;
        rX = m_rcSubButton.left - pad;

        m_rcAudioButton.right = rX;
        m_rcAudioButton.left = rX - 32;
        m_rcAudioButton.top = top + (m_overlayHeight - 22) / 2;
        m_rcAudioButton.bottom = m_rcAudioButton.top + 22;
        rX = m_rcAudioButton.left - pad;

        m_rcSpeedButton.right = rX;
        m_rcSpeedButton.left = rX - 38;
        m_rcSpeedButton.top = top + (m_overlayHeight - 22) / 2;
        m_rcSpeedButton.bottom = m_rcSpeedButton.top + 22;
        rX = m_rcSpeedButton.left - pad;

        m_rcVolumeSlider.right = rX;
        m_rcVolumeSlider.left = rX - 52;
        m_rcVolumeSlider.top = top + (m_overlayHeight - 14) / 2;
        m_rcVolumeSlider.bottom = m_rcVolumeSlider.top + 14;
        rX = m_rcVolumeSlider.left - 3;

        m_rcMuteButton.right = rX;
        m_rcMuteButton.left = rX - 22;
        m_rcMuteButton.top = top + (m_overlayHeight - 22) / 2;
        m_rcMuteButton.bottom = m_rcMuteButton.top + 22;
        rX = m_rcMuteButton.left - pad;

        int timeW = (m_highVisibility ? 124 : 104) + ((m_timelineZoom > 1.001f) ? 42 : 0);
        m_rcTimeText.right = rX;
        m_rcTimeText.left = max(m_rcTimeText.right - timeW, lX + 70);
        m_rcTimeText.top = top;
        m_rcTimeText.bottom = winHeight;

        m_rcSeekBar.left = lX + 4;
        m_rcSeekBar.right = max(m_rcSeekBar.left + 20, m_rcTimeText.left - pad - 2);
        m_rcSeekBar.top = top + (m_overlayHeight - 16) / 2;
        m_rcSeekBar.bottom = m_rcSeekBar.top + 16;
    }
}

CUIOverlay::Action CUIOverlay::OnMouseMove(int x, int y, int winWidth, int winHeight) {
    m_lastMouseMoveTime = GetTickCount();
    m_visible = true;
    m_mouseX = x;
    m_mouseY = y;

    POINT pt = { x, y };

    // Track Video Peek filmstrip tile hover
    m_peekHoverIdx = -1;
    if (m_showVideoPeek && m_durationSec > 0.0 && PtInRect(&m_rcPeekStrip, pt)) {
        for (size_t i = 0; i < m_peekTileRects.size(); ++i) {
            if (PtInRect(&m_peekTileRects[i], pt)) {
                m_peekHoverIdx = (int)i;
                break;
            }
        }
    }

    // Generous seekbar hover hit area (matches OnMouseDown)
    RECT rcSeekHit = { m_rcSeekBar.left - 8, m_rcSeekBar.top - 12, m_rcSeekBar.right + 8, m_rcSeekBar.bottom + 12 };
    if (PtInRect(&rcSeekHit, pt) || m_isScrubbing) {
        m_isHoveringSeek = true;
        m_hoverMouseX = max((int)m_rcSeekBar.left, min(x, (int)m_rcSeekBar.right));
        m_hoverMouseY = y;
        int barW = m_rcSeekBar.right - m_rcSeekBar.left;
        if (barW > 0) {
            int relX = max(0, min(x - m_rcSeekBar.left, barW));
            m_hoverRatio = WindowRatioToMediaRatio((double)relX / (double)barW);
        }
    } else {
        m_isHoveringSeek = false;
    }

    // Generous volume slider hover hit area
    RECT rcVolHit = { m_rcVolumeSlider.left - 6, m_rcVolumeSlider.top - 10, m_rcVolumeSlider.right + 6, m_rcVolumeSlider.bottom + 10 };
    m_isHoveringVolume = (PtInRect(&rcVolHit, pt) != FALSE) || m_isDraggingVolume;

    if (m_isDraggingVolume) {
        int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
        if (vW > 0) {
            int relX = max(0, min(x - m_rcVolumeSlider.left, vW));
            m_volume = (float)relX / (float)vW;
            return ACTION_VOLUME_SLIDER;
        }
    }

    if (m_isScrubbing) {
        RECT rcSeek = (m_isAppbarMode || m_isTaskbarMode) ? m_rcAppbarSeek : m_rcSeekBar;
        int barW = rcSeek.right - rcSeek.left;
        if (barW > 0) {
            int relX = max(0, min(x - rcSeek.left, barW));
            if (m_isAppbarMode || m_isTaskbarMode) {
                m_scrubRatio = (double)relX / (double)barW;
            } else {
                m_scrubRatio = WindowRatioToMediaRatio((double)relX / (double)barW);
            }
            m_hoverRatio = m_scrubRatio;
            m_hoverMouseX = rcSeek.left + relX;
            m_currentSec = m_scrubRatio * m_durationSec;
            return ACTION_SEEK;
        }
    }
    return ACTION_NONE;
}

CUIOverlay::Action CUIOverlay::OnMouseDown(int x, int y) {
    m_lastMouseMoveTime = GetTickCount();
    m_visible = true;
    m_mouseX = x;
    m_mouseY = y;
    POINT pt = { x, y };

    // 0. Appbar / Taskbar mode controls (@MAX Tray Player style)
    if (m_isAppbarMode || m_isTaskbarMode) {
        if (PtInRect(&m_rcAppbarPrev, pt)) return ACTION_PREV_TRACK;
        if (PtInRect(&m_rcAppbarPlay, pt)) return ACTION_TOGGLE_PLAY;
        if (PtInRect(&m_rcAppbarStop, pt)) return ACTION_STOP;
        if (PtInRect(&m_rcAppbarNext, pt)) return ACTION_NEXT_TRACK;
        if (PtInRect(&m_rcAppbarMute, pt)) return ACTION_TOGGLE_MUTE;
        if (PtInRect(&m_rcAppbarUndock, pt)) return ACTION_MINI_PLAYER_TOGGLE;
        if (PtInRect(&m_rcAppbarClose, pt)) return ACTION_STOP;
        RECT rcAppSeekHit = { m_rcAppbarSeek.left - 6, m_rcAppbarSeek.top - 8, m_rcAppbarSeek.right + 6, m_rcAppbarSeek.bottom + 8 };
        if (PtInRect(&rcAppSeekHit, pt)) {
            m_isScrubbing = true;
            int barW = m_rcAppbarSeek.right - m_rcAppbarSeek.left;
            if (barW > 0) {
                int relX = max(0, min(x - m_rcAppbarSeek.left, barW));
                m_scrubRatio = (double)relX / (double)barW;
                m_currentSec = m_scrubRatio * m_durationSec;
                return ACTION_SEEK;
            }
        }
        return ACTION_NONE;
    }

    // 1. Mini-player header controls
    if (m_isMiniPlayer) {
        if (PtInRect(&m_rcMiniRestoreBtn, pt)) return ACTION_MINI_PLAYER_TOGGLE;
        if (PtInRect(&m_rcMiniCloseBtn, pt)) return ACTION_STOP;
    }

    // 1.5 Video Peek Filmstrip Overlay controls
    if (m_showVideoPeek && m_durationSec > 0.0 && PtInRect(&m_rcPeekStrip, pt)) {
        if (PtInRect(&m_rcPeekClose, pt)) {
            m_showVideoPeek = false;
            return ACTION_PEEK_TOGGLE;
        }
        if (PtInRect(&m_rcPeekZoomOut, pt)) {
            ZoomOutTimeline();
            return ACTION_PEEK_ZOOM_OUT;
        }
        if (PtInRect(&m_rcPeekZoomReset, pt)) {
            ResetTimelineZoom();
            return ACTION_PEEK_ZOOM_RESET;
        }
        if (PtInRect(&m_rcPeekZoomIn, pt)) {
            ZoomInTimeline();
            return ACTION_PEEK_ZOOM_IN;
        }
        for (size_t i = 0; i < m_peekTileRects.size() && i < m_peekTiles.size(); ++i) {
            if (PtInRect(&m_peekTileRects[i], pt)) {
                m_peekClickedRatio = m_peekTiles[i].ratio;
                m_scrubRatio = m_peekClickedRatio;
                m_currentSec = m_peekClickedRatio * m_durationSec;
                return ACTION_PEEK_SEEK;
            }
        }
        return ACTION_NONE;
    }

    // 2. Playlist Drawer controls
    if (m_showPlaylist) {
        if (PtInRect(&m_rcPlaylistClose, pt)) {
            m_showPlaylist = false;
            return ACTION_PLAYLIST_TOGGLE;
        }
        if (PtInRect(&m_rcPlaylistMergeBtn, pt)) {
            return ACTION_MERGE_PLAYLIST;
        }
        if (PtInRect(&m_rcShuffleBtn, pt)) {
            ToggleShuffle();
            return ACTION_TOGGLE_SHUFFLE;
        }
        if (PtInRect(&m_rcRepeatBtn, pt)) {
            CycleRepeatMode();
            return ACTION_TOGGLE_REPEAT;
        }
        if (PtInRect(&m_rcPlaylistPanel, pt)) {
            int listY = m_rcPlaylistHeader.bottom + 6 - m_playlistScrollY;
            int itemH = m_highVisibility ? 40 : 34;
            if (y >= m_rcPlaylistHeader.bottom) {
                int clickedIdx = (y - listY) / itemH;
                if (clickedIdx >= 0 && clickedIdx < (int)m_playlistFiles.size()) {
                    m_clickedPlaylistItem = clickedIdx;
                    return ACTION_PLAYLIST_ITEM_CLICKED;
                }
            }
            return ACTION_NONE;
        }
    }

    // 2.5 Welcome Hub interactive quick-action cards (when idle)
    if (!m_showPopOut && m_durationSec <= 0.0 && m_mediaTitle.empty() && !m_isPlaying && !m_isLoading) {
        if (PtInRect(&m_rcWelcomeOpen, pt))   return ACTION_OPEN_FILE;
        if (PtInRect(&m_rcWelcomeMerge, pt))  return ACTION_OPEN_MERGER;
        if (PtInRect(&m_rcWelcomeUrl, pt))    return ACTION_OPEN_URL;
        if (PtInRect(&m_rcWelcomeCodecs, pt)) return ACTION_OPEN_CODECS;
    }

    if (PtInRect(&m_rcPlayButton, pt)) return ACTION_TOGGLE_PLAY;
    if (PtInRect(&m_rcStopButton, pt)) return ACTION_STOP;
    if (PtInRect(&m_rcPrevButton, pt)) return ACTION_PREV_TRACK;
    if (PtInRect(&m_rcHwButton, pt)) return ACTION_TOGGLE_HW_ACCEL;
    if (PtInRect(&m_rcUrlButton, pt)) return ACTION_OPEN_URL;
    if (PtInRect(&m_rcNextButton, pt)) return ACTION_NEXT_TRACK;
    if (PtInRect(&m_rcMuteButton, pt)) return ACTION_TOGGLE_MUTE;

    // Expanded volume slider hit area (matches hover visual)
    RECT rcVolHit = { m_rcVolumeSlider.left - 6, m_rcVolumeSlider.top - 10, m_rcVolumeSlider.right + 6, m_rcVolumeSlider.bottom + 10 };
    if (m_rcVolumeSlider.right > m_rcVolumeSlider.left && PtInRect(&rcVolHit, pt)) {
        m_isDraggingVolume = true;
        m_isHoveringVolume = true;
        int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
        if (vW > 0) {
            int relX = max(0, min(x - m_rcVolumeSlider.left, vW));
            m_volume = (float)relX / (float)vW;
            return ACTION_VOLUME_SLIDER;
        }
    }

    if (PtInRect(&m_rcSpeedButton, pt)) return ACTION_CYCLE_SPEED;
    if (PtInRect(&m_rcAudioButton, pt)) return ACTION_CYCLE_AUDIO;
    if (PtInRect(&m_rcSubButton, pt)) return ACTION_TOGGLE_SUBTITLES;
    if (PtInRect(&m_rcSnapButton, pt)) return ACTION_SNAPSHOT;
    if (m_rcPeekButton.right > m_rcPeekButton.left && PtInRect(&m_rcPeekButton, pt)) {
        ToggleVideoPeek();
        return ACTION_PEEK_TOGGLE;
    }
    if (m_rcMergeButton.right > m_rcMergeButton.left && PtInRect(&m_rcMergeButton, pt)) return ACTION_OPEN_MERGER;
    if (PtInRect(&m_rcSkinButton, pt)) return ACTION_CYCLE_SKIN;
    if (PtInRect(&m_rcBraviaBadge, pt)) return ACTION_CYCLE_BRAVIA_ENGINE;
    if (m_rcPlaylistToggleBtn.right > m_rcPlaylistToggleBtn.left && PtInRect(&m_rcPlaylistToggleBtn, pt)) {
        m_showPlaylist = !m_showPlaylist;
        return ACTION_PLAYLIST_TOGGLE;
    }
    if (m_showPopOut && PtInRect(&m_rcPopoutButton, pt)) return ACTION_POPOUT;
    if (PtInRect(&m_rcFullscreenButton, pt)) return ACTION_TOGGLE_FULLSCREEN;

    // Expanded seekbar hit area (identical to hover hit area so clicking anywhere on or near the track works!)
    RECT rcSeekHit = { m_rcSeekBar.left - 8, m_rcSeekBar.top - 12, m_rcSeekBar.right + 8, m_rcSeekBar.bottom + 12 };
    if (m_rcSeekBar.right > m_rcSeekBar.left && PtInRect(&rcSeekHit, pt)) {
        m_isScrubbing = true;
        m_isHoveringSeek = true;
        int barW = m_rcSeekBar.right - m_rcSeekBar.left;
        if (barW > 0) {
            int relX = max(0, min(x - m_rcSeekBar.left, barW));
            m_scrubRatio = WindowRatioToMediaRatio((double)relX / (double)barW);
            m_hoverRatio = m_scrubRatio;
            m_hoverMouseX = m_rcSeekBar.left + relX;
            m_currentSec = m_scrubRatio * m_durationSec;
            return ACTION_SEEK;
        }
    }
    return ACTION_NONE;
}

CUIOverlay::Action CUIOverlay::OnMouseUp(int x, int y) {
    if (m_isDraggingVolume) {
        int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
        if (vW > 0) {
            int relX = max(0, min(x - m_rcVolumeSlider.left, vW));
            m_volume = (float)relX / (float)vW;
        }
        m_isDraggingVolume = false;
        return ACTION_VOLUME_SLIDER;
    }
    if (m_isScrubbing) {
        RECT rcSeek = (m_isAppbarMode || m_isTaskbarMode) ? m_rcAppbarSeek : m_rcSeekBar;
        int barW = rcSeek.right - rcSeek.left;
        if (barW > 0) {
            int relX = max(0, min(x - rcSeek.left, barW));
            m_scrubRatio = (m_isAppbarMode || m_isTaskbarMode)
                ? ((double)relX / (double)barW)
                : WindowRatioToMediaRatio((double)relX / (double)barW);
            m_currentSec = m_scrubRatio * m_durationSec;
        }
        m_isScrubbing = false;
        return ACTION_SEEK;
    }
    return ACTION_NONE;
}

bool CUIOverlay::CheckIdleTimeout(DWORD currentTick) {
    if (m_isAppbarMode || m_isTaskbarMode || !m_isPlaying || m_durationSec <= 0.0 || m_showVideoPeek) {
        m_visible = true;
        return false;
    }
    if (m_visible && !m_isScrubbing && !m_isDraggingVolume && !m_isHoveringSeek && (currentTick - m_lastMouseMoveTime > 2500)) {
        m_visible = false;
        return true;
    }
    return false;
}

std::wstring CUIOverlay::FormatTime(double seconds) {
    if (m_showSmpteTimecode) {
        double fps = (m_smpteFps >= 1.0 && m_smpteFps <= 240.0) ? m_smpteFps : 24.0;
        double t = (std::max)(0.0, m_smpteStartSec + seconds);
        int64_t totalFr = (int64_t)(t * fps + 0.5);
        int fpsI = (std::max)(1, (int)(fps + 0.5));
        int ff = (int)(totalFr % fpsI);
        int64_t secs = totalFr / fpsI;
        wchar_t buf[32];
        swprintf_s(buf, L"%02lld:%02lld:%02lld:%02d",
                   (long long)(secs / 3600), (long long)((secs / 60) % 60), (long long)(secs % 60), ff);
        return buf;
    }
    int total = max(0, (int)seconds);
    int h = total / 3600;
    int m = (total / 60) % 60;
    int s = total % 60;
    wchar_t buf[32];
    if (h > 0) swprintf_s(buf, L"%d:%02d:%02d", h, m, s);
    else swprintf_s(buf, L"%02d:%02d", m, s);
    return buf;
}

void CUIOverlay::DrawPlayPauseIcon(HDC hdc, const RECT& rc) {
    HBRUSH hBrush = CreateSolidBrush(RGB(240, 240, 240));
    HGDIOBJ hOldBrush = SelectObject(hdc, hBrush);
    HPEN hPen = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ hOldPen = SelectObject(hdc, hPen);

    int cy = (rc.top + rc.bottom) / 2;
    int cx = (rc.left + rc.right) / 2;

    if (m_isPlaying) {
        int barW = 3;
        int barH = 12;
        RECT r1 = { cx - 5, cy - barH/2, cx - 5 + barW, cy + barH/2 };
        RECT r2 = { cx + 2, cy - barH/2, cx + 2 + barW, cy + barH/2 };
        FillRect(hdc, &r1, hBrush);
        FillRect(hdc, &r2, hBrush);
    } else {
        POINT pts[3] = {
            { cx - 4, cy - 6 },
            { cx - 4, cy + 6 },
            { cx + 6, cy }
        };
        Polygon(hdc, pts, 3);
    }

    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldPen);
    DeleteObject(hBrush);
}

void CUIOverlay::DrawWmpPlayPauseButton(HDC hdc, const RECT& rc) {
    // Large circular button with cyan glow / radial specular gradient
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int r = (rc.right - rc.left) / 2;

    // Outer glow / metallic ring
    HPEN hOuterRing = CreatePen(PS_SOLID, 2, RGB(40, 130, 210));
    HBRUSH hBtnGrad = CreateSolidBrush(RGB(20, 48, 85));
    SelectObject(hdc, hOuterRing);
    SelectObject(hdc, hBtnGrad);
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    DeleteObject(hBtnGrad);
    DeleteObject(hOuterRing);

    // Inner bright aqua circle
    HPEN hInnerPen = CreatePen(PS_SOLID, 1, RGB(100, 220, 255));
    HBRUSH hInnerBrush = CreateSolidBrush(RGB(0, 140, 230));
    SelectObject(hdc, hInnerPen);
    SelectObject(hdc, hInnerBrush);
    Ellipse(hdc, cx - r + 3, cy - r + 3, cx + r - 3, cy + r - 3);
    DeleteObject(hInnerBrush);
    DeleteObject(hInnerPen);

    // Play/Pause icon in crisp white
    HBRUSH hWhite = CreateSolidBrush(RGB(255, 255, 255));
    SelectObject(hdc, hWhite);
    SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
    if (m_isPlaying) {
        RECT r1 = { cx - 4, cy - 6, cx - 1, cy + 6 };
        RECT r2 = { cx + 2, cy - 6, cx + 5, cy + 6 };
        FillRect(hdc, &r1, hWhite);
        FillRect(hdc, &r2, hWhite);
    } else {
        POINT pts[3] = {
            { cx - 3, cy - 6 },
            { cx - 3, cy + 6 },
            { cx + 6, cy }
        };
        Polygon(hdc, pts, 3);
    }
    DeleteObject(hWhite);
}

void CUIOverlay::DrawSpeakerIcon(HDC hdc, const RECT& rc) {
    HBRUSH hBrush = CreateSolidBrush(RGB(220, 220, 220));
    HGDIOBJ hOldBrush = SelectObject(hdc, hBrush);
    HPEN hPen = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ hOldPen = SelectObject(hdc, hPen);

    int cy = (rc.top + rc.bottom) / 2;
    int cx = (rc.left + rc.right) / 2;

    RECT rBody = { cx - 5, cy - 3, cx - 2, cy + 3 };
    FillRect(hdc, &rBody, hBrush);

    POINT pts[3] = {
        { cx - 2, cy - 3 },
        { cx + 4, cy - 6 },
        { cx + 4, cy + 6 }
    };
    Polygon(hdc, pts, 3);

    if (m_isMuted || m_volume <= 0.001f) {
        HPEN hRedPen = CreatePen(PS_SOLID, 2, RGB(240, 60, 60));
        SelectObject(hdc, hRedPen);
        MoveToEx(hdc, cx - 5, cy - 5, NULL);
        LineTo(hdc, cx + 5, cy + 5);
        DeleteObject(hRedPen);
    }

    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldPen);
    DeleteObject(hBrush);
}

void CUIOverlay::DrawFullscreenIcon(HDC hdc, const RECT& rc) {
    HPEN hPen = CreatePen(PS_SOLID, 2, RGB(220, 220, 220));
    HGDIOBJ hOldPen = SelectObject(hdc, hPen);

    int cy = (rc.top + rc.bottom) / 2;
    int cx = (rc.left + rc.right) / 2;
    int d = 5;

    MoveToEx(hdc, cx - d, cy - d + 3, NULL); LineTo(hdc, cx - d, cy - d); LineTo(hdc, cx - d + 3, cy - d);
    MoveToEx(hdc, cx + d - 3, cy - d, NULL); LineTo(hdc, cx + d, cy - d); LineTo(hdc, cx + d, cy - d + 3);
    MoveToEx(hdc, cx - d, cy + d - 3, NULL); LineTo(hdc, cx - d, cy + d); LineTo(hdc, cx - d + 3, cy + d);
    MoveToEx(hdc, cx + d - 3, cy + d, NULL); LineTo(hdc, cx + d, cy + d); LineTo(hdc, cx + d, cy + d - 3);

    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);
}

void CUIOverlay::DrawPopoutIcon(HDC hdc, const RECT& rc) {
    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(220, 220, 220));
    HGDIOBJ hOldPen = SelectObject(hdc, hPen);

    int cy = (rc.top + rc.bottom) / 2;
    int cx = (rc.left + rc.right) / 2;

    // Small box with arrow pointing up-right
    RECT rBox = { cx - 5, cy - 2, cx + 2, cy + 5 };
    FrameRect(hdc, &rBox, (HBRUSH)GetStockObject(WHITE_BRUSH));

    MoveToEx(hdc, cx, cy - 5, NULL);
    LineTo(hdc, cx + 5, cy - 5);
    LineTo(hdc, cx + 5, cy);
    MoveToEx(hdc, cx + 5, cy - 5, NULL);
    LineTo(hdc, cx + 1, cy - 1);

    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);
}

void CUIOverlay::DrawPrevNextIcon(HDC hdc, const RECT& rc, bool isNext) {
    HBRUSH hBrush = CreateSolidBrush(RGB(180, 210, 240));
    HGDIOBJ hOldBrush = SelectObject(hdc, hBrush);
    HPEN hNullPen = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ hOldPen = SelectObject(hdc, hNullPen);

    int cy = (rc.top + rc.bottom) / 2;
    int cx = (rc.left + rc.right) / 2;

    if (isNext) {
        POINT pts[3] = { { cx - 4, cy - 5 }, { cx - 4, cy + 5 }, { cx + 2, cy } };
        Polygon(hdc, pts, 3);
        RECT r = { cx + 3, cy - 5, cx + 5, cy + 5 };
        FillRect(hdc, &r, hBrush);
    } else {
        RECT r = { cx - 5, cy - 5, cx - 3, cy + 5 };
        FillRect(hdc, &r, hBrush);
        POINT pts[3] = { { cx + 4, cy - 5 }, { cx + 4, cy + 5 }, { cx - 2, cy } };
        Polygon(hdc, pts, 3);
    }

    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldPen);
    DeleteObject(hBrush);
}

void CUIOverlay::DrawCameraIcon(HDC hdc, const RECT& rc) {
    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(220, 220, 220));
    HGDIOBJ hOldPen = SelectObject(hdc, hPen);
    HBRUSH hNullBrush = (HBRUSH)GetStockObject(NULL_BRUSH);
    HGDIOBJ hOldBrush = SelectObject(hdc, hNullBrush);

    int cy = (rc.top + rc.bottom) / 2;
    int cx = (rc.left + rc.right) / 2;

    RECT rBody = { cx - 6, cy - 3, cx + 6, cy + 5 };
    RoundRect(hdc, rBody.left, rBody.top, rBody.right, rBody.bottom, 2, 2);
    Ellipse(hdc, cx - 2, cy - 2, cx + 3, cy + 3);

    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);
}

// Shared seekbar-hover label: nearest bookmark (name + note) or chapter title
std::wstring CUIOverlay::GetHoverMarkerLabel(double hoverRatio) const {
    for (size_t i = 0; i < m_bookmarkRatios.size(); i++) {
        if (std::abs(hoverRatio - m_bookmarkRatios[i]) < 0.015) {
            std::wstring label = (i < m_bookmarkNames.size() && !m_bookmarkNames[i].empty())
                                 ? m_bookmarkNames[i] : L"Bookmark";
            if (i < m_bookmarkNotes.size() && !m_bookmarkNotes[i].empty()) {
                std::wstring note = m_bookmarkNotes[i];
                // collapse newlines, keep tooltips single-line
                std::replace(note.begin(), note.end(), L'\n', L' ');
                if (note.size() > 60) note = note.substr(0, 60) + L"…";
                label += L" \x2014 " + note;
            }
            return label;
        }
    }
    for (size_t ci = 0; ci < m_chapterRatios.size(); ci++) {
        if (std::abs(hoverRatio - m_chapterRatios[ci]) < 0.02 && ci < m_chapterTitles.size())
            return m_chapterTitles[ci];
    }
    return L"";
}

void CUIOverlay::Paint(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    DWORD now = GetTickCount();

    // 0. Render PotPlayer Tab Stats HUD
    DrawStatsHUD(hdc, winWidth, winHeight);

    // 0.5 Render .lrc Synced Lyrics (above subtitles, ~2/3 height)
    if (!m_lyricsText.empty()) {
        HFONT hCurFont = StarFont::MakeDisplay(30, FW_SEMIBOLD);
        HFONT hNextFont = StarFont::MakeUi(19, FW_NORMAL);
        SetBkMode(hdc, TRANSPARENT);
        int cy = (int)(winHeight * 0.62);

        RECT rcCur = { 30, cy - 22, winWidth - 30, cy + 22 };
        RECT rcNext = { 30, cy + 26, winWidth - 30, cy + 56 };
        // 4-direction shadow
        SetTextColor(hdc, RGB(0, 0, 0));
        for (int dx = -2; dx <= 2; dx += 2) {
            for (int dy = -2; dy <= 2; dy += 2) {
                if (dx || dy) {
                    RECT rcS = { rcCur.left + dx, rcCur.top + dy, rcCur.right + dx, rcCur.bottom + dy };
                    DrawTextW(hdc, m_lyricsText.c_str(), -1, &rcS, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    RECT rcSn = { rcNext.left + dx, rcNext.top + dy, rcNext.right + dx, rcNext.bottom + dy };
                    DrawTextW(hdc, m_lyricsNextText.c_str(), -1, &rcSn, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                }
            }
        }
        SelectObject(hdc, hCurFont);
        SetTextColor(hdc, RGB(0, 230, 255));
        DrawTextW(hdc, m_lyricsText.c_str(), -1, &rcCur, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(hdc, hNextFont);
        SetTextColor(hdc, RGB(150, 155, 170));
        DrawTextW(hdc, m_lyricsNextText.c_str(), -1, &rcNext, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(hdc, hNextFont);
        DeleteObject(hCurFont);
        DeleteObject(hNextFont);
    }

    // 1. Render Subtitles (Option C: Dynamic Font Size & Vertical Position)
    if (!m_subtitleText.empty()) {
        HFONT hDynSubFont = StarFont::MakeUi(m_subtitleFontSize, m_subBold ? FW_BOLD : FW_SEMIBOLD);
        HGDIOBJ hOldFont = SelectObject(hdc, hDynSubFont);
        SetBkMode(hdc, TRANSPARENT);
        int subMarginBottom = (m_visible ? (m_overlayHeight + 12) : 16) + m_subtitleVerticalOffset;
        int subBoxHeight = (std::max)(60, m_subtitleFontSize * 3);
        RECT rcSub = { 20, winHeight - subMarginBottom - subBoxHeight, winWidth - 20, winHeight - subMarginBottom };

        // Readability outline (user-configurable width)
        SetTextColor(hdc, RGB(0, 0, 0));
        int oMax = m_subOutlinePx;
        for (int dx = -oMax; dx <= oMax; dx++) {
            for (int dy = -oMax; dy <= oMax; dy++) {
                if (dx != 0 || dy != 0) {
                    RECT rcOutline = { rcSub.left + dx, rcSub.top + dy, rcSub.right + dx, rcSub.bottom + dy };
                    DrawTextW(hdc, m_subtitleText.c_str(), -1, &rcOutline, DT_CENTER | DT_BOTTOM | DT_WORDBREAK);
                }
            }
        }
        SetTextColor(hdc, m_subHasOverrideColor ? m_subOverrideColor : m_subtitleColor);
        DrawTextW(hdc, m_subtitleText.c_str(), -1, &rcSub, DT_CENTER | DT_BOTTOM | DT_WORDBREAK);
        SelectObject(hdc, hOldFont);
        DeleteObject(hDynSubFont);
    }

    // 1.2 Render Secondary Dual-Subtitle Track (top-center, gold/cyan outlined for language learning)
    if (!m_subtitleSecondaryText.empty()) {
        int secSz = (std::max)(18, m_subtitleFontSize - 2);
        HFONT hSecSubFont = StarFont::MakeUi(secSz, m_subBold ? FW_BOLD : FW_SEMIBOLD);
        HGDIOBJ hOldFont = SelectObject(hdc, hSecSubFont);
        SetBkMode(hdc, TRANSPARENT);
        RECT rcTopSub = { 24, 18, winWidth - 24, 18 + (std::max)(56, secSz * 3) };
        SetTextColor(hdc, RGB(0, 0, 0));
        int oMax = (std::max)(2, m_subOutlinePx);
        for (int dx = -oMax; dx <= oMax; dx++) {
            for (int dy = -oMax; dy <= oMax; dy++) {
                if (dx || dy) {
                    RECT rO = { rcTopSub.left + dx, rcTopSub.top + dy, rcTopSub.right + dx, rcTopSub.bottom + dy };
                    DrawTextW(hdc, m_subtitleSecondaryText.c_str(), -1, &rO, DT_CENTER | DT_TOP | DT_WORDBREAK);
                }
            }
        }
        SetTextColor(hdc, RGB(255, 226, 70));
        DrawTextW(hdc, m_subtitleSecondaryText.c_str(), -1, &rcTopSub, DT_CENTER | DT_TOP | DT_WORDBREAK);
        SelectObject(hdc, hOldFont);
        DeleteObject(hSecSubFont);
    }

    // 1.5 Render Broadcast Loudness Meter (LUFS / True-Peak dBTP)
    DrawLoudnessMeter(hdc, winWidth, winHeight);

    // 1.8 Render Idle Welcome Screen or Paused Ready Prompt (high readability)
    DrawPausedOrIdleBanner(hdc, winWidth, winHeight);

    // 2. Render OSD Badge
    if (now < m_osdExpireTime && !m_osdText.empty()) {
        HGDIOBJ hOldFont = SelectObject(hdc, m_hOsdFont);
        RECT rcCalc = { 0, 0, 0, 0 };
        DrawTextW(hdc, m_osdText.c_str(), -1, &rcCalc, DT_CALCRECT);
        int badgeW = (rcCalc.right - rcCalc.left) + (m_highVisibility ? 40 : 28);
        int badgeH = (rcCalc.bottom - rcCalc.top) + (m_highVisibility ? 20 : 14);
        int badgeX = (winWidth - badgeW) / 2;
        int badgeY = 24;

        RECT rcBadge = { badgeX, badgeY, badgeX + badgeW, badgeY + badgeH };
        HBRUSH hBadgeBg = CreateSolidBrush(m_skinType == SKIN_WMP_CLASSIC ? RGB(8, 24, 52) :
                                           m_skinType == SKIN_REALPLAYER ? RGB(10, 14, 22) :
                                           m_skinType == SKIN_POTPLAYER ? RGB(16, 16, 20) :
                                           m_skinType == SKIN_KMPLAYER ? RGB(12, 12, 18) :
                                           m_skinType == SKIN_WINAMP ? RGB(18, 20, 24) :
                                           m_skinType == SKIN_VLC ? RGB(26, 28, 34) : RGB(12, 15, 22));
        HPEN hBadgeBorder = CreatePen(PS_SOLID, m_highVisibility ? 2 : 1,
                                                   m_skinType == SKIN_WMP_CLASSIC ? RGB(60, 170, 255) :
                                                   m_skinType == SKIN_REALPLAYER ? RGB(0, 195, 255) :
                                                   m_skinType == SKIN_POTPLAYER ? RGB(255, 198, 26) :
                                                   m_skinType == SKIN_KMPLAYER ? RGB(155, 105, 255) :
                                                   m_skinType == SKIN_WINAMP ? RGB(40, 255, 100) :
                                                   m_skinType == SKIN_VLC ? RGB(255, 155, 30) :
                                                   m_skinType == SKIN_SONY_XPERIA ? RGB(0, 225, 245) : RGB(95, 150, 230));
        SelectObject(hdc, hBadgeBg);
        SelectObject(hdc, hBadgeBorder);
        RoundRect(hdc, rcBadge.left, rcBadge.top, rcBadge.right, rcBadge.bottom, 14, 14);
        DeleteObject(hBadgeBg);
        DeleteObject(hBadgeBorder);

        SetBkMode(hdc, TRANSPARENT);
        RECT rcSh = { rcBadge.left + 1, rcBadge.top + 1, rcBadge.right + 1, rcBadge.bottom + 1 };
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawTextW(hdc, m_osdText.c_str(), -1, &rcSh, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        SetTextColor(hdc, RGB(255, 255, 255));
        DrawTextW(hdc, m_osdText.c_str(), -1, &rcBadge, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        SelectObject(hdc, hOldFont);
    }

    if (m_isAppbarMode || m_isTaskbarMode) {
        DrawAppbarBar(hdc, winWidth, winHeight);
        return;
    }

    if (!m_visible) {
        if (m_isMiniPlayer) DrawMiniPlayerOverlay(hdc, winWidth, winHeight);
        if (m_showPlaylist) DrawPlaylistDrawer(hdc, winWidth, winHeight);
        return;
    }

    UpdateLayout(winWidth, winHeight);

    // Render active skin
    if (m_skinType == SKIN_WMP_CLASSIC) {
        PaintWmpClassic(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else if (m_skinType == SKIN_REALPLAYER) {
        PaintRealPlayer(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else if (m_skinType == SKIN_POTPLAYER) {
        PaintPotPlayer(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else if (m_skinType == SKIN_KMPLAYER) {
        PaintKMPlayer(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else if (m_skinType == SKIN_WINAMP) {
        PaintWinamp(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else if (m_skinType == SKIN_VLC) {
        PaintVLC(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else if (m_skinType == SKIN_QUICKTIME) {
        PaintQuickTime(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else if (m_skinType == SKIN_SONY_XPERIA) {
        PaintSonyXperia(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else if (m_skinType == SKIN_POWERDVD) {
        PaintPowerDVD(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else if (m_skinType == SKIN_CINEPLAYER) {
        PaintCinePlayer(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    } else {
        PaintModernDark(hdc, winWidth, winHeight, pThumbBgra, thumbW, thumbH);
    }

    DrawSpectrumVisualizer(hdc, winWidth, winHeight);
    DrawVideoPeekStrip(hdc, winWidth, winHeight);
    DrawPlaylistDrawer(hdc, winWidth, winHeight);
    DrawMiniPlayerOverlay(hdc, winWidth, winHeight);
}

void CUIOverlay::PaintWmpClassic(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;

    // 1. WMP Aero Glass Gradient Background: Deep blue steel gradient
    RECT rcBar = { 0, top, winWidth, winHeight };
    TRIVERTEX vertex[2];
    vertex[0].x     = 0;
    vertex[0].y     = top;
    vertex[0].Red   = 0x1400; // Deep Navy #141b2b
    vertex[0].Green = 0x1b00;
    vertex[0].Blue  = 0x2b00;
    vertex[0].Alpha = 0x0000;

    vertex[1].x     = winWidth;
    vertex[1].y     = winHeight;
    vertex[1].Red   = 0x2400; // Steel Blue #24354c
    vertex[1].Green = 0x3500;
    vertex[1].Blue  = 0x4c00;
    vertex[1].Alpha = 0x0000;

    GRADIENT_RECT gRect = { 0, 1 };
    GradientFill(hdc, vertex, 2, &gRect, 1, GRADIENT_FILL_RECT_V);

    // Top border highlight line (gloss glass edge)
    HPEN hGlassEdge = CreatePen(PS_SOLID, 1, RGB(70, 110, 160));
    SelectObject(hdc, hGlassEdge);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    DeleteObject(hGlassEdge);

    // 2. Buttons
    DrawWmpPlayPauseButton(hdc, m_rcPlayButton);
    DrawPrevNextIcon(hdc, m_rcPrevButton, false);
    DrawPrevNextIcon(hdc, m_rcNextButton, true);
    DrawSpeakerIcon(hdc, m_rcMuteButton);
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);
    if (m_showPopOut) DrawPopoutIcon(hdc, m_rcPopoutButton);

    // 3. WMP Glossy Cyan Seek Bar (spanning entire top of transport)
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = 5;
    int barY = (m_rcSeekBar.top + m_rcSeekBar.bottom - barH) / 2;
    RECT rcTrack = { m_rcSeekBar.left, barY, m_rcSeekBar.right, barY + barH };
    HBRUSH hTrackBg = CreateSolidBrush(RGB(18, 30, 48));
    FillRect(hdc, &rcTrack, hTrackBg);
    DeleteObject(hTrackBg);

    double ratio = (m_durationSec > 0.0) ? max(0.0, min(1.0, m_currentSec / m_durationSec)) : 0.0;
    int fillW = (int)(barW * ratio);
    if (fillW > 0) {
        RECT rcFill = { m_rcSeekBar.left, barY, m_rcSeekBar.left + fillW, barY + barH };
        HBRUSH hFillBrush = CreateSolidBrush(RGB(0, 190, 255)); // Glowing Cyan
        FillRect(hdc, &rcFill, hFillBrush);
        DeleteObject(hFillBrush);
    }

    // Chapter markers (WMP)
    for (double cr : m_chapterRatios) {
        if (cr >= 0.0 && cr <= 1.0) {
            int cx = m_rcSeekBar.left + (int)(cr * barW);
            RECT rcCh = { cx - 1, barY - 1, cx + 1, barY + barH + 1 };
            HBRUSH hChB = CreateSolidBrush(RGB(160, 220, 255));
            FillRect(hdc, &rcCh, hChB);
            DeleteObject(hChB);
        }
    }

    // Bookmark markers (WMP)
    for (double br : m_bookmarkRatios) {
        if (br >= 0.0 && br <= 1.0) {
            int bx = m_rcSeekBar.left + (int)(br * barW);
            POINT diamond[4] = { { bx, barY - 3 }, { bx + 3, barY + barH/2 }, { bx, barY + barH + 3 }, { bx - 3, barY + barH/2 } };
            HBRUSH hBmB = CreateSolidBrush(RGB(255, 205, 60));
            HGDIOBJ oldBmB = SelectObject(hdc, hBmB);
            HPEN hBmP = CreatePen(PS_SOLID, 1, RGB(180, 120, 0));
            HGDIOBJ oldBmP = SelectObject(hdc, hBmP);
            Polygon(hdc, diamond, 4);
            SelectObject(hdc, oldBmB);
            SelectObject(hdc, oldBmP);
            DeleteObject(hBmB);
            DeleteObject(hBmP);
        }
    }
    // Metallic cyan thumb
    int thumbX = m_rcSeekBar.left + fillW;
    int thumbY = barY + barH / 2;
    HBRUSH hThumbBrush = CreateSolidBrush(RGB(200, 245, 255));
    HPEN hThumbPen = CreatePen(PS_SOLID, 1, RGB(0, 140, 220));
    SelectObject(hdc, hThumbBrush);
    SelectObject(hdc, hThumbPen);
    RoundRect(hdc, thumbX - 4, thumbY - 5, thumbX + 4, thumbY + 5, 2, 2);
    DeleteObject(hThumbBrush);
    DeleteObject(hThumbPen);

    // 4. Volume Bar
    int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
    int vH = 4;
    int vY = (m_rcVolumeSlider.top + m_rcVolumeSlider.bottom - vH) / 2;
    RECT rcVTrack = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.right, vY + vH };
    HBRUSH hVTrackBg = CreateSolidBrush(RGB(20, 36, 56));
    FillRect(hdc, &rcVTrack, hVTrackBg);
    DeleteObject(hVTrackBg);

    float effectiveVol = m_isMuted ? 0.0f : m_volume;
    int vFillW = (int)(vW * effectiveVol);
    if (vFillW > 0) {
        RECT rcVFill = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.left + vFillW, vY + vH };
        HBRUSH hVFill = CreateSolidBrush(RGB(0, 180, 240));
        FillRect(hdc, &rcVFill, hVFill);
        DeleteObject(hVFill);
    }

    // 5. Badges: Speed & Skin
    HBRUSH hBadgeBg = CreateSolidBrush(RGB(30, 50, 78));
    HPEN hBadgeBorder = CreatePen(PS_SOLID, 1, RGB(50, 90, 140));
    SelectObject(hdc, hBadgeBg);
    SelectObject(hdc, hBadgeBorder);
    RoundRect(hdc, m_rcSpeedButton.left, m_rcSpeedButton.top, m_rcSpeedButton.right, m_rcSpeedButton.bottom, 4, 4);
    RoundRect(hdc, m_rcSkinButton.left, m_rcSkinButton.top, m_rcSkinButton.right, m_rcSkinButton.bottom, 4, 4);
    DeleteObject(hBadgeBg);
    DeleteObject(hBadgeBorder);

    HGDIOBJ hOldFont = SelectObject(hdc, m_hThumbFont);
    SetTextColor(hdc, RGB(210, 235, 255));
    SetBkMode(hdc, TRANSPARENT);
    wchar_t speedBuf[16];
    swprintf_s(speedBuf, L"%.2fx", m_playbackSpeed);
    if (m_playbackSpeed == 1.0f) swprintf_s(speedBuf, L"1.0x");
    DrawTextW(hdc, speedBuf, -1, &m_rcSpeedButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    DrawTextW(hdc, L"WMP", -1, &m_rcSkinButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // 6. Time Display
    std::wstring timeStr = FormatTime(m_currentSec) + L" / " + FormatTime(m_durationSec);
    SelectObject(hdc, m_hWmpFont);
    SetTextColor(hdc, RGB(200, 225, 255));
    DrawTextW(hdc, timeStr.c_str(), -1, &m_rcTimeText, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    // 7. Thumbnail hover scrubbing card
    if (m_isHoveringSeek && m_durationSec > 0.0) {
        int cardW = thumbW + 8;
        int cardH = thumbH + 24;
        int cardX = max(4, min(m_hoverMouseX - cardW / 2, winWidth - cardW - 4));
        int cardY = max(4, m_rcSeekBar.top - cardH - 6);

        RECT rcCard = { cardX, cardY, cardX + cardW, cardY + cardH };
        HBRUSH hCardBg = CreateSolidBrush(RGB(15, 30, 50));
        HPEN hCardBorder = CreatePen(PS_SOLID, 1, RGB(40, 140, 230));
        SelectObject(hdc, hCardBg);
        SelectObject(hdc, hCardBorder);
        RoundRect(hdc, rcCard.left, rcCard.top, rcCard.right, rcCard.bottom, 6, 6);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        if (pThumbBgra && !pThumbBgra->empty()) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            StretchDIBits(
                hdc, cardX + 4, cardY + 4, thumbW, thumbH,
                0, 0, thumbW, thumbH,
                pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        double hoverSec = m_hoverRatio * m_durationSec;
        std::wstring hoverTimeStr = FormatTime(hoverSec);
        std::wstring markerLabel = GetHoverMarkerLabel(m_hoverRatio);
        if (!markerLabel.empty()) {
            hoverTimeStr = markerLabel + L" (" + hoverTimeStr + L")";
        }
        RECT rcTimecode = { cardX, cardY + thumbH + 4, cardX + cardW, cardY + cardH };
        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(255, 255, 255));
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcTimecode, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    SelectObject(hdc, hOldFont);
}

void CUIOverlay::PaintModernDark(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;

    // Sleek Obsidian Gradient Transport Bar
    TRIVERTEX bv[2] = {};
    bv[0].x = 0; bv[0].y = top;
    bv[0].Red = 0x1300; bv[0].Green = 0x1800; bv[0].Blue = 0x2200;
    bv[1].x = winWidth; bv[1].y = winHeight;
    bv[1].Red = 0x0C00; bv[1].Green = 0x0F00; bv[1].Blue = 0x1700;
    GRADIENT_RECT bgr = { 0, 1 };
    GradientFill(hdc, bv, 2, &bgr, 1, GRADIENT_FILL_RECT_V);

    // Top subtle glass edge hairline
    HPEN hTopLine = CreatePen(PS_SOLID, 1, RGB(40, 52, 74));
    HGDIOBJ oTL = SelectObject(hdc, hTopLine);
    MoveToEx(hdc, 0, top, nullptr);
    LineTo(hdc, winWidth, top);
    SelectObject(hdc, oTL);
    DeleteObject(hTopLine);

    POINT mpt = { m_mouseX, m_mouseY };
    auto drawIconHover = [&](const RECT& rc, bool accent = false) {
        if (rc.right <= rc.left) return;
        bool hov = PtInRect(&rc, mpt) != FALSE;
        if (!hov && !accent) return;
        RECT r = { rc.left - 2, rc.top - 2, rc.right + 2, rc.bottom + 2 };
        HBRUSH hb = CreateSolidBrush(accent ? (hov ? RGB(28, 86, 122) : RGB(18, 52, 78)) : RGB(36, 46, 66));
        HPEN hp = CreatePen(PS_SOLID, 1, accent ? RGB(56, 189, 248) : RGB(66, 84, 114));
        HGDIOBJ ob = SelectObject(hdc, hb);
        HGDIOBJ op = SelectObject(hdc, hp);
        RoundRect(hdc, r.left, r.top, r.right, r.bottom, 7, 7);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hb);
        DeleteObject(hp);
    };

    // Transport Icon Buttons with smooth hover backdrop
    drawIconHover(m_rcPlayButton, true);
    drawIconHover(m_rcPrevButton);
    drawIconHover(m_rcNextButton);
    drawIconHover(m_rcMuteButton);
    drawIconHover(m_rcSnapButton);
    drawIconHover(m_rcFullscreenButton);
    if (m_showPopOut) drawIconHover(m_rcPopoutButton);

    DrawPlayPauseIcon(hdc, m_rcPlayButton);
    if (m_rcPrevButton.right > m_rcPrevButton.left) DrawPrevNextIcon(hdc, m_rcPrevButton, false);
    if (m_rcNextButton.right > m_rcNextButton.left) DrawPrevNextIcon(hdc, m_rcNextButton, true);
    DrawSpeakerIcon(hdc, m_rcMuteButton);
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);
    DrawCameraIcon(hdc, m_rcSnapButton);
    if (m_showPopOut) DrawPopoutIcon(hdc, m_rcPopoutButton);

    // Volume Slider Bar (rounded pill track + cyan fill + thumb)
    int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
    int vH = m_highVisibility ? 6 : 4;
    int vY = (m_rcVolumeSlider.top + m_rcVolumeSlider.bottom - vH) / 2;
    HPEN hNullPen = (HPEN)GetStockObject(NULL_PEN);
    {
        HBRUSH hVTrackBg = CreateSolidBrush(RGB(52, 62, 82));
        HGDIOBJ ob = SelectObject(hdc, hVTrackBg);
        HGDIOBJ op = SelectObject(hdc, hNullPen);
        RoundRect(hdc, m_rcVolumeSlider.left, vY, m_rcVolumeSlider.right, vY + vH, vH, vH);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hVTrackBg);
    }

    float effectiveVol = m_isMuted ? 0.0f : m_volume;
    int vFillW = (int)(vW * effectiveVol);
    if (vFillW > 2) {
        HBRUSH hVFill = CreateSolidBrush(RGB(56, 189, 248));
        HGDIOBJ ob = SelectObject(hdc, hVFill);
        HGDIOBJ op = SelectObject(hdc, hNullPen);
        RoundRect(hdc, m_rcVolumeSlider.left, vY, m_rcVolumeSlider.left + vFillW, vY + vH, vH, vH);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hVFill);
    }
    int vThumbX = m_rcVolumeSlider.left + vFillW;
    int vThumbY = vY + vH / 2;
    int vR = (m_isHoveringVolume || m_isDraggingVolume) ? (m_highVisibility ? 6 : 5) : (m_highVisibility ? 5 : 4);
    if (m_isHoveringVolume || m_isDraggingVolume) {
        HBRUSH hVHalo = CreateSolidBrush(RGB(56, 189, 248));
        HGDIOBJ ob = SelectObject(hdc, hVHalo);
        HGDIOBJ op = SelectObject(hdc, hNullPen);
        Ellipse(hdc, vThumbX - vR - 2, vThumbY - vR - 2, vThumbX + vR + 2, vThumbY + vR + 2);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hVHalo);
    }
    HBRUSH hVThumb = CreateSolidBrush(RGB(245, 250, 255));
    HGDIOBJ oldB = SelectObject(hdc, hVThumb);
    HGDIOBJ oldP = SelectObject(hdc, hNullPen);
    Ellipse(hdc, vThumbX - vR, vThumbY - vR, vThumbX + vR, vThumbY + vR);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hVThumb);

    // Interactive Modern Pill Badges: Speed, Audio, CC, Peek, Merge, Playlist, Skin
    HGDIOBJ hOldFont = SelectObject(hdc, m_hThumbFont);
    SetBkMode(hdc, TRANSPARENT);

    auto drawBadge = [&](const RECT& rc, const wchar_t* text, bool accent = false, bool active = false) {
        if (rc.right <= rc.left) return;
        bool hov = PtInRect(&rc, mpt) != FALSE;
        COLORREF fill = active
            ? RGB(14, 165, 233)
            : (accent ? (hov ? RGB(26, 92, 132) : RGB(18, 56, 82))
                      : (hov ? RGB(48, 58, 78) : RGB(30, 36, 49)));
        COLORREF bord = (active || accent)
            ? (hov ? RGB(125, 211, 252) : RGB(56, 189, 248))
            : (hov ? RGB(105, 130, 170) : RGB(58, 70, 94));
        COLORREF fg = active ? RGB(8, 14, 24) : (accent ? RGB(165, 236, 255) : RGB(236, 244, 255));
        HBRUSH hb = CreateSolidBrush(fill);
        HPEN hp = CreatePen(PS_SOLID, 1, bord);
        HGDIOBJ ob = SelectObject(hdc, hb);
        HGDIOBJ op = SelectObject(hdc, hp);
        RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 6, 6);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hb);
        DeleteObject(hp);
        SetTextColor(hdc, fg);
        DrawTextW(hdc, text, -1, const_cast<RECT*>(&rc), DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    };

    wchar_t speedBuf[16];
    swprintf_s(speedBuf, L"%.2fx", m_playbackSpeed);
    if (m_playbackSpeed == 1.0f) swprintf_s(speedBuf, L"1.0x");
    drawBadge(m_rcSpeedButton, speedBuf, false, m_playbackSpeed != 1.0f);
    drawBadge(m_rcAudioButton, L"AUD");
    drawBadge(m_rcSubButton, L"CC");
    drawBadge(m_rcPeekButton, L"PEEK", false, m_showVideoPeek);
    drawBadge(m_rcMergeButton, L"MERGE", true, false);
    drawBadge(m_rcPlaylistToggleBtn, L"LIST", false, m_showPlaylist);
    drawBadge(m_rcSkinButton, L"SKIN");

    // Time Text (pro tabular monospace so digits never jitter)
    std::wstring curStr = FormatTime(m_currentSec);
    std::wstring durStr = FormatTime(m_durationSec);
    std::wstring timeStr = curStr + L" / " + durStr;
    if (m_timelineZoom > 1.001f) {
        wchar_t zbuf[32];
        swprintf_s(zbuf, L" [%dx]", (int)m_timelineZoom);
        timeStr += zbuf;
    }

    SelectObject(hdc, m_hMonoFont ? m_hMonoFont : m_hFont);
    SetTextColor(hdc, RGB(236, 244, 255));
    DrawTextW(hdc, timeStr.c_str(), -1, &m_rcTimeText, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);

    // Seek Bar Track & Fill (+ Timeline Audio Waveform silhouette)
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = (m_isHoveringSeek || m_isScrubbing) ? (m_highVisibility ? 8 : 6) : (m_highVisibility ? 6 : 4);
    int barY = (m_rcSeekBar.top + m_rcSeekBar.bottom - barH) / 2;
    {
        HBRUSH hTrackBg = CreateSolidBrush(RGB(52, 62, 82));
        HGDIOBJ ob = SelectObject(hdc, hTrackBg);
        HGDIOBJ op = SelectObject(hdc, hNullPen);
        RoundRect(hdc, m_rcSeekBar.left, barY, m_rcSeekBar.right, barY + barH, barH, barH);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hTrackBg);
    }
    DrawTimelineWaveformOnSeekbar(hdc, m_rcSeekBar);

    // LosslessCut-style A-B Trim Selection Shaded Band
    if (m_loopRatioA >= 0.0 && m_loopRatioB > m_loopRatioA) {
        double wa = max(0.0, min(1.0, MediaRatioToWindowRatio(m_loopRatioA)));
        double wb = max(0.0, min(1.0, MediaRatioToWindowRatio(m_loopRatioB)));
        int ax = m_rcSeekBar.left + (int)(barW * wa);
        int bx = m_rcSeekBar.left + (int)(barW * wb);
        if (bx > ax) {
            RECT rcBand = { ax, barY - 2, bx, barY + barH + 2 };
            HBRUSH hBand = CreateSolidBrush(RGB(245, 183, 38));
            FillRect(hdc, &rcBand, hBand);
            DeleteObject(hBand);
        }
    }

    // Mini-map overview when timeline is zoomed (LosslessCut style)
    if (m_timelineZoom > 1.001f && m_durationSec > 0.0) {
        double startSec = 0.0, endSec = m_durationSec;
        GetTimelineWindow(startSec, endSec);
        RECT rcMini = { m_rcSeekBar.left, barY - 6, m_rcSeekBar.right, barY - 3 };
        HBRUSH hMiniBg = CreateSolidBrush(RGB(36, 44, 58));
        FillRect(hdc, &rcMini, hMiniBg);
        DeleteObject(hMiniBg);

        int mapL = m_rcSeekBar.left + (int)(barW * (startSec / m_durationSec));
        int mapR = m_rcSeekBar.left + (int)(barW * (endSec / m_durationSec));
        if (mapR <= mapL) mapR = mapL + 4;
        RECT rcMiniWin = { mapL, barY - 6, mapR, barY - 3 };
        HBRUSH hMiniWin = CreateSolidBrush(RGB(56, 189, 248));
        FillRect(hdc, &rcMiniWin, hMiniWin);
        DeleteObject(hMiniWin);
    }

    double ratio = (m_durationSec > 0.0) ? max(0.0, min(1.0, MediaRatioToWindowRatio(m_currentSec / m_durationSec))) : 0.0;
    int fillW = (int)(barW * ratio);
    if (fillW > 2) {
        HBRUSH hFillBrush = CreateSolidBrush(RGB(14, 165, 233));
        HGDIOBJ ob = SelectObject(hdc, hFillBrush);
        HGDIOBJ op = SelectObject(hdc, hNullPen);
        RoundRect(hdc, m_rcSeekBar.left, barY, m_rcSeekBar.left + fillW, barY + barH, barH, barH);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hFillBrush);
    }

    // Render Chapter Markers
    for (double cr : m_chapterRatios) {
        double wr = MediaRatioToWindowRatio(cr);
        if (wr >= 0.0 && wr <= 1.0) {
            int cx = m_rcSeekBar.left + (int)(wr * barW);
            RECT rcCh = { cx - 1, barY - 2, cx + 1, barY + barH + 2 };
            HBRUSH hChB = CreateSolidBrush(RGB(186, 230, 253));
            FillRect(hdc, &rcCh, hChB);
            DeleteObject(hChB);
        }
    }

    // Render Bookmarks
    for (double br : m_bookmarkRatios) {
        double wr = MediaRatioToWindowRatio(br);
        if (wr >= 0.0 && wr <= 1.0) {
            int bx = m_rcSeekBar.left + (int)(wr * barW);
            POINT diamond[4] = { { bx, barY - 3 }, { bx + 3, barY + barH/2 }, { bx, barY + barH + 3 }, { bx - 3, barY + barH/2 } };
            HBRUSH hBmB = CreateSolidBrush(RGB(255, 195, 45));
            HGDIOBJ oldBmB = SelectObject(hdc, hBmB);
            HPEN hBmP = CreatePen(PS_SOLID, 1, RGB(180, 120, 0));
            HGDIOBJ oldBmP = SelectObject(hdc, hBmP);
            Polygon(hdc, diamond, 4);
            SelectObject(hdc, oldBmB);
            SelectObject(hdc, oldBmP);
            DeleteObject(hBmB);
            DeleteObject(hBmP);
        }
    }

    // Playhead Thumb with cyan halo on hover/scrub
    int thumbX = m_rcSeekBar.left + fillW;
    int thumbY = barY + barH / 2;
    int tR = (m_isHoveringSeek || m_isScrubbing) ? 7 : 5;
    if (m_isHoveringSeek || m_isScrubbing) {
        HBRUSH hHalo = CreateSolidBrush(RGB(56, 189, 248));
        HGDIOBJ ob = SelectObject(hdc, hHalo);
        HGDIOBJ op = SelectObject(hdc, hNullPen);
        Ellipse(hdc, thumbX - tR - 2, thumbY - tR - 2, thumbX + tR + 2, thumbY + tR + 2);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hHalo);
    }
    HBRUSH hThumbBrush = CreateSolidBrush(RGB(255, 255, 255));
    oldB = SelectObject(hdc, hThumbBrush);
    oldP = SelectObject(hdc, hNullPen);
    Ellipse(hdc, thumbX - tR, thumbY - tR, thumbX + tR, thumbY + tR);

    // Render A-B Loop Brackets
    if (m_loopRatioA >= 0.0) {
        int aX = m_rcSeekBar.left + (int)(barW * max(0.0, min(1.0, MediaRatioToWindowRatio(m_loopRatioA))));
        HPEN hLoopPen = CreatePen(PS_SOLID, 2, RGB(255, 200, 0));
        SelectObject(hdc, hLoopPen);
        MoveToEx(hdc, aX + 3, barY - 4, NULL); LineTo(hdc, aX, barY - 4);
        LineTo(hdc, aX, barY + barH + 4); LineTo(hdc, aX + 3, barY + barH + 4);
        DeleteObject(hLoopPen);
    }
    if (m_loopRatioB >= 0.0) {
        int bX = m_rcSeekBar.left + (int)(barW * max(0.0, min(1.0, MediaRatioToWindowRatio(m_loopRatioB))));
        HPEN hLoopPen = CreatePen(PS_SOLID, 2, RGB(255, 92, 92));
        SelectObject(hdc, hLoopPen);
        MoveToEx(hdc, bX - 3, barY - 4, NULL); LineTo(hdc, bX, barY - 4);
        LineTo(hdc, bX, barY + barH + 4); LineTo(hdc, bX - 3, barY + barH + 4);
        DeleteObject(hLoopPen);
    }
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hThumbBrush);

    // HD Video Peek Hover & Scrub Preview Card (non-blocking async frames)
    if ((m_isHoveringSeek || m_isScrubbing) && m_durationSec > 0.0 && !m_showVideoPeek) {
        double peekRatio = m_isScrubbing ? m_scrubRatio : m_hoverRatio;
        int anchorX = m_isScrubbing ? thumbX : m_hoverMouseX;
        int cardW = thumbW + 12;
        int cardH = thumbH + 34;
        int cardX = max(8, min(anchorX - cardW / 2, winWidth - cardW - 8));
        int cardY = max(8, top - cardH - 12);

        // Outer shadow frame + midnight obsidian card with Electric Cyan accent border
        RECT rcCard = { cardX, cardY, cardX + cardW, cardY + cardH };
        HBRUSH hCardBg = CreateSolidBrush(RGB(14, 18, 28));
        HPEN hCardBorder = CreatePen(PS_SOLID, m_isScrubbing ? 2 : 1, RGB(56, 189, 248));
        HGDIOBJ ob = SelectObject(hdc, hCardBg);
        HGDIOBJ op = SelectObject(hdc, hCardBorder);
        RoundRect(hdc, rcCard.left, rcCard.top, rcCard.right, rcCard.bottom, 10, 10);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        // Downward caret pointer aligned directly to scrub/hover X
        int caretX = max(cardX + 14, min(anchorX, cardX + cardW - 14));
        POINT caret[3] = { { caretX - 6, cardY + cardH - 1 }, { caretX + 6, cardY + cardH - 1 }, { caretX, cardY + cardH + 6 } };
        HBRUSH hCarB = CreateSolidBrush(RGB(56, 189, 248));
        HGDIOBJ oCB = SelectObject(hdc, hCarB);
        HGDIOBJ oCP = SelectObject(hdc, hNullPen);
        Polygon(hdc, caret, 3);
        SelectObject(hdc, oCB);
        SelectObject(hdc, oCP);
        DeleteObject(hCarB);

        RECT rcThumbArea = { cardX + 6, cardY + 6, cardX + 6 + thumbW, cardY + 6 + thumbH };
        if (pThumbBgra && pThumbBgra->size() >= (size_t)thumbW * thumbH * 4) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            StretchDIBits(
                hdc, rcThumbArea.left, rcThumbArea.top, thumbW, thumbH,
                0, 0, thumbW, thumbH,
                pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        } else {
            HBRUSH hPh = CreateSolidBrush(RGB(20, 26, 38));
            FillRect(hdc, &rcThumbArea, hPh);
            DeleteObject(hPh);
            SelectObject(hdc, m_hThumbFont);
            SetTextColor(hdc, RGB(120, 145, 178));
            DrawTextW(hdc, L"Loading Video Peek...", -1, &rcThumbArea, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }

        // Mini progress bar inside Peek card right below thumbnail
        RECT rcMiniBg = { rcThumbArea.left, rcThumbArea.bottom + 3, rcThumbArea.right, rcThumbArea.bottom + 6 };
        HBRUSH hMBg = CreateSolidBrush(RGB(38, 48, 66));
        FillRect(hdc, &rcMiniBg, hMBg);
        DeleteObject(hMBg);
        int miniFill = (int)((rcMiniBg.right - rcMiniBg.left) * max(0.0, min(1.0, peekRatio)));
        if (miniFill > 0) {
            RECT rcMF = { rcMiniBg.left, rcMiniBg.top, rcMiniBg.left + miniFill, rcMiniBg.bottom };
            HBRUSH hMF = CreateSolidBrush(RGB(56, 189, 248));
            FillRect(hdc, &rcMF, hMF);
            DeleteObject(hMF);
        }

        double hoverSec = peekRatio * m_durationSec;
        wchar_t pctBuf[32];
        swprintf_s(pctBuf, L"  •  %d%%", (int)(peekRatio * 100.0 + 0.5));
        std::wstring hoverTimeStr = FormatTime(hoverSec) + pctBuf;
        std::wstring markerLabel = GetHoverMarkerLabel(peekRatio);
        if (!markerLabel.empty()) {
            hoverTimeStr = markerLabel + L"  (" + FormatTime(hoverSec) + L")";
        }
        RECT rcTimecode = { cardX + 6, rcMiniBg.bottom + 2, cardX + cardW - 6, cardY + cardH - 2 };
        SelectObject(hdc, m_hMonoFont ? m_hMonoFont : m_hThumbFont);
        SetTextColor(hdc, RGB(236, 246, 255));
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcTimecode, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    SelectObject(hdc, hOldFont);
}

void CUIOverlay::DrawTimelineWaveformOnSeekbar(HDC hdc, const RECT& rcBar) {
    if (!m_showTimelineWaveform || m_timelineWaveform.empty()) return;
    int barW = rcBar.right - rcBar.left;
    if (barW < 24) return;

    int midY = (rcBar.top + rcBar.bottom) / 2;
    int maxHalfH = m_highVisibility ? 10 : 7;
    size_t n = m_timelineWaveform.size();
    double playRatio = (m_durationSec > 0.0) ? (std::max)(0.0, (std::min)(1.0, MediaRatioToWindowRatio(m_currentSec / m_durationSec))) : 0.0;
    int playedX = rcBar.left + (int)(barW * playRatio);

    HBRUSH hPlayed = CreateSolidBrush(RGB(56, 189, 248));
    HBRUSH hUnplayed = CreateSolidBrush(RGB(78, 98, 130));

    const int stepPx = 3;
    for (int x = rcBar.left; x < rcBar.right; x += stepPx) {
        double wr = (double)(x - rcBar.left) / (double)barW;
        double mr = WindowRatioToMediaRatio(wr);
        size_t idx = (size_t)((std::max)(0.0, (std::min)(0.9999, mr)) * (double)n);
        float amp = (std::max)(0.0f, (std::min)(1.0f, m_timelineWaveform[idx]));
        int h = (std::max)(1, (int)(amp * maxHalfH));
        RECT col = { x, midY - h, (std::min)((int)rcBar.right, x + 2), midY + h };
        FillRect(hdc, &col, (x <= playedX) ? hPlayed : hUnplayed);
    }

    DeleteObject(hPlayed);
    DeleteObject(hUnplayed);
}

void CUIOverlay::DrawLoudnessMeter(HDC hdc, int winWidth, int winHeight) {
    if (!m_showLoudnessMeter || winWidth < 340 || winHeight < 140) return;

    int w = m_highVisibility ? 210 : 176;
    int h = m_highVisibility ? 78 : 66;
    int x = winWidth - w - 16 - (m_showPlaylist ? m_playlistWidth : 0);
    int y = 16;
    if (x < 16) return;

    RECT rcPanel = { x, y, x + w, y + h };
    HBRUSH hBg = CreateSolidBrush(RGB(10, 14, 22));
    HPEN hPen = CreatePen(PS_SOLID, 2, RGB(55, 165, 255));
    HGDIOBJ oldB = SelectObject(hdc, hBg);
    HGDIOBJ oldP = SelectObject(hdc, hPen);
    RoundRect(hdc, rcPanel.left, rcPanel.top, rcPanel.right, rcPanel.bottom, 10, 10);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hBg);
    DeleteObject(hPen);

    HGDIOBJ oldF = SelectObject(hdc, m_hThumbFont);
    SetBkMode(hdc, TRANSPARENT);
    wchar_t line1[64], line2[64];
    swprintf_s(line1, L"LUFS : %5.1f  (M)", m_momentaryLufs);
    swprintf_s(line2, L"PEAK : %5.1f dBTP", m_truePeakDb);

    RECT r1 = { x + 12, y + 8, x + w - 10, y + 28 };
    RECT r2 = { x + 12, y + 28, x + w - 10, y + 48 };
    SetTextColor(hdc, RGB(230, 246, 255));
    DrawTextW(hdc, line1, -1, &r1, DT_SINGLELINE | DT_LEFT | DT_VCENTER);
    SetTextColor(hdc, (m_truePeakDb > -1.0f) ? RGB(255, 95, 95) : ((m_truePeakDb > -6.0f) ? RGB(255, 210, 60) : RGB(90, 240, 150)));
    DrawTextW(hdc, line2, -1, &r2, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    // Horizontal LUFS meter bar (-60..0)
    RECT rcMeterBg = { x + 12, y + h - 20, x + w - 12, y + h - 9 };
    HBRUSH hMBg = CreateSolidBrush(RGB(34, 42, 56));
    FillRect(hdc, &rcMeterBg, hMBg);
    DeleteObject(hMBg);

    float norm = (std::max)(0.0f, (std::min)(1.0f, (m_momentaryLufs + 60.0f) / 60.0f));
    int fillW = (int)((rcMeterBg.right - rcMeterBg.left) * norm);
    if (fillW > 0) {
        RECT rcFill = { rcMeterBg.left, rcMeterBg.top, rcMeterBg.left + fillW, rcMeterBg.bottom };
        COLORREF c = (m_momentaryLufs > -9.0f) ? RGB(255, 80, 80) :
                     (m_momentaryLufs > -18.0f) ? RGB(255, 205, 45) : RGB(50, 230, 130);
        HBRUSH hMF = CreateSolidBrush(c);
        FillRect(hdc, &rcFill, hMF);
        DeleteObject(hMF);
    }
    SelectObject(hdc, oldF);
}

void CUIOverlay::DrawPausedOrIdleBanner(HDC hdc, int winWidth, int winHeight) {
    if (m_isAppbarMode || m_isTaskbarMode || m_isMiniPlayer || winWidth < 260 || winHeight < 140) return;

    // Async Non-Blocking Loading Spinner Card
    if (m_isLoading) {
        std::wstring msg = L"Loading: " + (m_loadingLabel.empty() ? L"Media..." : m_loadingLabel);
        HGDIOBJ oldF = SelectObject(hdc, m_hOsdFont);
        RECT rcCalc = { 0, 0, 0, 0 };
        DrawTextW(hdc, msg.c_str(), -1, &rcCalc, DT_CALCRECT);
        int pw = (std::min)(winWidth - 48, (std::max)(260, (int)(rcCalc.right - rcCalc.left) + 48));
        int ph = 64;
        int px = (winWidth - pw) / 2;
        int py = (winHeight - m_overlayHeight - ph) / 2;
        RECT rcCard = { px, py, px + pw, py + ph };

        HBRUSH hBg = CreateSolidBrush(RGB(14, 18, 28));
        HPEN hPen = CreatePen(PS_SOLID, 2, RGB(56, 189, 248));
        HGDIOBJ oldB = SelectObject(hdc, hBg);
        HGDIOBJ oldP = SelectObject(hdc, hPen);
        RoundRect(hdc, rcCard.left, rcCard.top, rcCard.right, rcCard.bottom, 14, 14);
        SelectObject(hdc, oldB);
        SelectObject(hdc, oldP);
        DeleteObject(hBg);
        DeleteObject(hPen);

        RECT rcTxt = { px + 14, py + 8, px + pw - 14, py + 40 };
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(248, 252, 255));
        DrawTextW(hdc, msg.c_str(), -1, &rcTxt, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS);

        // Animated progress shimmer bar
        int barL = px + 24, barR = px + pw - 24, barW = barR - barL;
        RECT rcTr = { barL, py + 46, barR, py + 52 };
        HBRUSH hTr = CreateSolidBrush(RGB(36, 46, 66));
        FillRect(hdc, &rcTr, hTr);
        DeleteObject(hTr);
        int segW = (std::max)(40, barW / 3);
        int pos = (int)((GetTickCount() / 6) % (barW + segW)) - segW;
        RECT rcSeg = { (std::max)(barL, barL + pos), py + 46, (std::min)(barR, barL + pos + segW), py + 52 };
        if (rcSeg.right > rcSeg.left) {
            HBRUSH hSeg = CreateSolidBrush(RGB(56, 189, 248));
            FillRect(hdc, &rcSeg, hSeg);
            DeleteObject(hSeg);
        }
        SelectObject(hdc, oldF);
        return;
    }

    // Idle welcome hub when no media is loaded (standalone player)
    if (!m_showPopOut && m_durationSec <= 0.0 && m_mediaTitle.empty() && !m_isPlaying) {
        int contentH = winHeight - (m_visible ? m_overlayHeight : 0);
        // Subtle midnight-obsidian vertical gradient backdrop
        TRIVERTEX bgV[2] = {};
        bgV[0].x = 0; bgV[0].y = 0;
        bgV[0].Red = 0x0B00; bgV[0].Green = 0x0F00; bgV[0].Blue = 0x1800;
        bgV[1].x = winWidth; bgV[1].y = contentH;
        bgV[1].Red = 0x1300; bgV[1].Green = 0x1A00; bgV[1].Blue = 0x2900;
        GRADIENT_RECT bgGr = { 0, 1 };
        GradientFill(hdc, bgV, 2, &bgGr, 1, GRADIENT_FILL_RECT_V);

        int cx = winWidth / 2;
        int cy = contentH / 2;

        // Crisp vector StarPlayer emblem badge (56x56 rounded electric cyan tile + play star)
        int badgeSz = 56;
        RECT rcEmblem = { cx - badgeSz / 2, cy - 134, cx + badgeSz / 2, cy - 134 + badgeSz };
        HBRUSH hEmBg = CreateSolidBrush(RGB(14, 165, 233));
        HPEN hEmPen = CreatePen(PS_SOLID, 2, RGB(125, 211, 252));
        HGDIOBJ oEB = SelectObject(hdc, hEmBg);
        HGDIOBJ oEP = SelectObject(hdc, hEmPen);
        RoundRect(hdc, rcEmblem.left, rcEmblem.top, rcEmblem.right, rcEmblem.bottom, 16, 16);
        SelectObject(hdc, oEB);
        SelectObject(hdc, oEP);
        DeleteObject(hEmBg);
        DeleteObject(hEmPen);

        POINT tri[3] = {
            { cx - 9,  rcEmblem.top + 15 },
            { cx - 9,  rcEmblem.bottom - 15 },
            { cx + 15, (rcEmblem.top + rcEmblem.bottom) / 2 }
        };
        HBRUSH hTriB = CreateSolidBrush(RGB(10, 15, 25));
        HPEN hTriP = (HPEN)GetStockObject(NULL_PEN);
        HGDIOBJ oTB = SelectObject(hdc, hTriB);
        HGDIOBJ oTP = SelectObject(hdc, hTriP);
        Polygon(hdc, tri, 3);
        SelectObject(hdc, oTB);
        SelectObject(hdc, oTP);
        DeleteObject(hTriB);

        HFONT hTitleF     = StarFont::MakeDisplay(m_highVisibility ? 32 : 26, FW_SEMIBOLD);
        HFONT hSubF       = StarFont::MakeUi(m_highVisibility ? 15 : 13, FW_NORMAL);
        HFONT hCardTitleF = StarFont::MakeUi(15, FW_SEMIBOLD);
        HFONT hCardSubF   = StarFont::MakeUi(12, FW_NORMAL);

        SetBkMode(hdc, TRANSPARENT);
        HGDIOBJ oldF = SelectObject(hdc, hTitleF);
        RECT rcT = { 24, cy - 68, winWidth - 24, cy - 28 };
        SetTextColor(hdc, RGB(245, 249, 255));
        DrawTextW(hdc, L"StarPlayer", -1, &rcT, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        SelectObject(hdc, hSubF);
        RECT rcS = { 24, cy - 26, winWidth - 24, cy - 2 };
        SetTextColor(hdc, RGB(148, 168, 198));
        DrawTextW(hdc, L"Universal Direct3D 11 Media Player  •  Lossless Video Merger & Video Peek",
                  -1, &rcS, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

        // 4 Interactive Quick-Action Cards
        int cardW = (std::min)(184, (std::max)(130, (winWidth - 96) / 4));
        int cardH = 68;
        int gap = 14;
        int totalW = cardW * 4 + gap * 3;
        int startX = (winWidth - totalW) / 2;
        int cardY = cy + 16;

        m_rcWelcomeOpen   = { startX,                     cardY, startX + cardW,                     cardY + cardH };
        m_rcWelcomeMerge  = { startX + (cardW + gap),     cardY, startX + (cardW + gap) + cardW,     cardY + cardH };
        m_rcWelcomeUrl    = { startX + (cardW + gap) * 2, cardY, startX + (cardW + gap) * 2 + cardW, cardY + cardH };
        m_rcWelcomeCodecs = { startX + (cardW + gap) * 3, cardY, startX + (cardW + gap) * 3 + cardW, cardY + cardH };

        POINT mpt = { m_mouseX, m_mouseY };
        auto drawActionCard = [&](const RECT& rc, const wchar_t* title, const wchar_t* hint, bool featured) {
            bool hov = PtInRect(&rc, mpt) != FALSE;
            COLORREF bg = featured
                ? (hov ? RGB(20, 68, 98) : RGB(16, 48, 72))
                : (hov ? RGB(34, 43, 62) : RGB(22, 28, 40));
            COLORREF bd = featured
                ? (hov ? RGB(125, 211, 252) : RGB(14, 165, 233))
                : (hov ? RGB(86, 168, 235) : RGB(46, 58, 80));

            HBRUSH hb = CreateSolidBrush(bg);
            HPEN hp = CreatePen(PS_SOLID, hov || featured ? 2 : 1, bd);
            HGDIOBJ ob = SelectObject(hdc, hb);
            HGDIOBJ op = SelectObject(hdc, hp);
            RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 10, 10);
            SelectObject(hdc, ob);
            SelectObject(hdc, op);
            DeleteObject(hb);
            DeleteObject(hp);

            RECT r1 = { rc.left + 10, rc.top + 12, rc.right - 10, rc.top + 36 };
            SelectObject(hdc, hCardTitleF);
            SetTextColor(hdc, featured ? RGB(150, 235, 255) : RGB(241, 245, 249));
            DrawTextW(hdc, title, -1, &r1, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

            RECT r2 = { rc.left + 10, rc.top + 38, rc.right - 10, rc.bottom - 10 };
            SelectObject(hdc, hCardSubF);
            SetTextColor(hdc, featured ? RGB(165, 210, 235) : RGB(138, 154, 180));
            DrawTextW(hdc, hint, -1, &r2, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        };

        drawActionCard(m_rcWelcomeOpen,   L"Open Media",    L"Ctrl+O  •  Video / Audio",  false);
        drawActionCard(m_rcWelcomeMerge,  L"Merge Videos",  L"Ctrl+Shift+M  •  Lossless", true);
        drawActionCard(m_rcWelcomeUrl,    L"Open Stream",   L"Ctrl+U  •  YouTube / HLS",  false);
        drawActionCard(m_rcWelcomeCodecs, L"Codec Manager", L"System MFT & WIC Pack",     false);

        SelectObject(hdc, hCardSubF);
        RECT rcFoot = { 24, cardY + cardH + 22, winWidth - 24, cardY + cardH + 46 };
        SetTextColor(hdc, RGB(122, 138, 166));
        DrawTextW(hdc, L"Drag & drop files to play or merge  •  F4 Video Peek Strip  •  Right-Click for full menu  •  F1 Guide",
                  -1, &rcFoot, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

        SelectObject(hdc, oldF);
        DeleteObject(hTitleF);
        DeleteObject(hSubF);
        DeleteObject(hCardTitleF);
        DeleteObject(hCardSubF);
        return;
    }

    // Crisp non-intrusive "PAUSED" pill above the transport bar when media is loaded & paused
    if (!m_isPlaying && m_durationSec > 0.0 && !m_isScrubbing && !m_showVideoPeek) {
        const wchar_t* msg = L"PAUSED  •  Space to Play  •  \x2190/\x2192 Seek  •  F4 Video Peek";
        HGDIOBJ oldF = SelectObject(hdc, m_hFont);
        RECT rcCalc = { 0, 0, 0, 0 };
        DrawTextW(hdc, msg, -1, &rcCalc, DT_CALCRECT);
        int pw = (rcCalc.right - rcCalc.left) + 38;
        int ph = (rcCalc.bottom - rcCalc.top) + 14;
        int px = (winWidth - pw) / 2;
        int py = winHeight - m_overlayHeight - ph - 14;
        if (py > 48) {
            RECT rcPill = { px, py, px + pw, py + ph };
            HBRUSH hBg = CreateSolidBrush(RGB(14, 19, 30));
            HPEN hPen = CreatePen(PS_SOLID, 1, RGB(56, 189, 248));
            HGDIOBJ oldB = SelectObject(hdc, hBg);
            HGDIOBJ oldP = SelectObject(hdc, hPen);
            RoundRect(hdc, rcPill.left, rcPill.top, rcPill.right, rcPill.bottom, 16, 16);
            SelectObject(hdc, oldB);
            SelectObject(hdc, oldP);
            DeleteObject(hBg);
            DeleteObject(hPen);

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(242, 248, 255));
            DrawTextW(hdc, msg, -1, &rcPill, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
        }
        SelectObject(hdc, oldF);
    }
}

void CUIOverlay::DrawVideoPeekStrip(HDC hdc, int winWidth, int winHeight) {
    m_peekTileRects.clear();
    ZeroMemory(&m_rcPeekStrip, sizeof(RECT));
    ZeroMemory(&m_rcPeekClose, sizeof(RECT));

    if (!m_showVideoPeek || m_durationSec <= 0.0 || m_isAppbarMode || m_isTaskbarMode || m_isMiniPlayer) return;
    if (winWidth < 360 || winHeight < 220) return;

    int rightLimit = m_showPlaylist ? (winWidth - m_playlistWidth - 10) : (winWidth - 10);
    int stripL = 10;
    int stripW = rightLimit - stripL;
    if (stripW < 280) return;

    const int stripH = 140;
    int stripB = winHeight - m_overlayHeight - 8;
    int stripT = stripB - stripH;
    if (stripT < 36) return;

    m_rcPeekStrip = { stripL, stripT, stripL + stripW, stripB };

    // Midnight obsidian glass container with Electric Cyan border
    HBRUSH hBg = CreateSolidBrush(RGB(13, 17, 26));
    HPEN hBorder = CreatePen(PS_SOLID, 1, RGB(46, 72, 108));
    HGDIOBJ oB = SelectObject(hdc, hBg);
    HGDIOBJ oP = SelectObject(hdc, hBorder);
    RoundRect(hdc, m_rcPeekStrip.left, m_rcPeekStrip.top, m_rcPeekStrip.right, m_rcPeekStrip.bottom, 10, 10);
    SelectObject(hdc, oB);
    SelectObject(hdc, oP);
    DeleteObject(hBg);
    DeleteObject(hBorder);

    // Header row inside Video Peek Strip
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ oF = SelectObject(hdc, m_hThumbFont);
    double winStart = 0.0, winEnd = m_durationSec;
    GetTimelineWindow(winStart, winEnd);

    // Close button (top-right of Peek strip)
    m_rcPeekClose     = { stripL + stripW - 30,  stripT + 4, stripL + stripW - 8,   stripT + 24 };
    m_rcPeekZoomIn    = { m_rcPeekClose.left - 28, stripT + 4, m_rcPeekClose.left - 6,  stripT + 24 };
    m_rcPeekZoomReset = { m_rcPeekZoomIn.left - 44, stripT + 4, m_rcPeekZoomIn.left - 4, stripT + 24 };
    m_rcPeekZoomOut   = { m_rcPeekZoomReset.left - 26, stripT + 4, m_rcPeekZoomReset.left - 4, stripT + 24 };

    RECT rcHdr = { stripL + 12, stripT + 5, m_rcPeekZoomOut.left - 10, stripT + 25 };
    std::wstring hdrText = L"VIDEO PEEK  •  Click frame to jump  •  " +
                           FormatTime(winStart) + L" – " + FormatTime(winEnd);
    SetTextColor(hdc, RGB(125, 211, 252));
    DrawTextW(hdc, hdrText.c_str(), -1, &rcHdr, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

    POINT mpt = { m_mouseX, m_mouseY };
    auto drawHdrPill = [&](const RECT& rcBtn, const wchar_t* lbl, bool activeHighlight, bool danger) {
        bool hov = PtInRect(&rcBtn, mpt) != FALSE;
        COLORREF bg = danger
            ? (hov ? RGB(190, 52, 52) : RGB(30, 38, 54))
            : (activeHighlight ? (hov ? RGB(26, 155, 218) : RGB(14, 118, 178))
                               : (hov ? RGB(42, 56, 82) : RGB(24, 32, 46)));
        COLORREF bd = danger
            ? (hov ? RGB(240, 100, 100) : RGB(58, 72, 98))
            : (activeHighlight ? RGB(56, 189, 248) : (hov ? RGB(100, 165, 225) : RGB(52, 66, 92)));
        HBRUSH hb = CreateSolidBrush(bg);
        HPEN hp = CreatePen(PS_SOLID, 1, bd);
        HGDIOBJ ob2 = SelectObject(hdc, hb);
        HGDIOBJ op2 = SelectObject(hdc, hp);
        RoundRect(hdc, rcBtn.left, rcBtn.top, rcBtn.right, rcBtn.bottom, 5, 5);
        SelectObject(hdc, ob2);
        SelectObject(hdc, op2);
        DeleteObject(hb);
        DeleteObject(hp);
        SetTextColor(hdc, RGB(240, 246, 255));
        DrawTextW(hdc, lbl, -1, (LPRECT)&rcBtn, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    };

    wchar_t zLbl[16];
    if (m_timelineZoom >= 1.99f) swprintf_s(zLbl, L"%.0fx", m_timelineZoom);
    else swprintf_s(zLbl, L"1x");
    drawHdrPill(m_rcPeekZoomOut, L"\x2212", false, false);
    SelectObject(hdc, m_hMonoFont ? m_hMonoFont : m_hThumbFont);
    drawHdrPill(m_rcPeekZoomReset, zLbl, m_timelineZoom > 1.01f, false);
    SelectObject(hdc, m_hThumbFont);
    drawHdrPill(m_rcPeekZoomIn, L"+", false, false);
    drawHdrPill(m_rcPeekClose, L"\x00D7", false, true);

    // Tile grid layout
    int nTiles = (int)m_peekTiles.size();
    if (nTiles <= 0) {
        SelectObject(hdc, m_hFont);
        RECT rcEmpty = { stripL + 12, stripT + 30, stripL + stripW - 12, stripB - 10 };
        SetTextColor(hdc, RGB(138, 158, 188));
        DrawTextW(hdc, L"Extracting Video Peek frames...", -1, &rcEmpty, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        SelectObject(hdc, oF);
        return;
    }

    int padX = 10;
    int gap = 8;
    int innerW = stripW - padX * 2;
    int tileW = (innerW - gap * (nTiles - 1)) / nTiles;
    int tileTop = stripT + 29;
    int tileBot = stripB - 8;
    int imgH = (tileBot - tileTop) - 22;
    if (tileW < 60 || imgH < 36) {
        SelectObject(hdc, oF);
        return;
    }

    double curRatio = (m_durationSec > 0.0) ? (m_currentSec / m_durationSec) : 0.0;
    int activeIdx = -1;
    double bestDist = 1.0;
    for (int i = 0; i < nTiles; ++i) {
        double d = std::abs(m_peekTiles[(size_t)i].ratio - curRatio);
        if (d < bestDist) { bestDist = d; activeIdx = i; }
    }

    for (int i = 0; i < nTiles; ++i) {
        int tx = stripL + padX + i * (tileW + gap);
        RECT rcTile = { tx, tileTop, tx + tileW, tileBot };
        m_peekTileRects.push_back(rcTile);

        bool hov = (i == m_peekHoverIdx);
        bool act = (i == activeIdx);
        const UIPeekTile& t = m_peekTiles[(size_t)i];

        COLORREF cardBg = hov ? RGB(24, 46, 70) : (act ? RGB(20, 34, 52) : RGB(19, 24, 36));
        COLORREF cardBd = hov ? RGB(125, 211, 252) : (act ? RGB(14, 165, 233) : RGB(44, 56, 78));
        HBRUSH hTBg = CreateSolidBrush(cardBg);
        HPEN hTPen = CreatePen(PS_SOLID, (hov || act) ? 2 : 1, cardBd);
        HGDIOBJ ob2 = SelectObject(hdc, hTBg);
        HGDIOBJ op2 = SelectObject(hdc, hTPen);
        RoundRect(hdc, rcTile.left, rcTile.top, rcTile.right, rcTile.bottom, 6, 6);
        SelectObject(hdc, ob2);
        SelectObject(hdc, op2);
        DeleteObject(hTBg);
        DeleteObject(hTPen);

        RECT rcImg = { rcTile.left + 3, rcTile.top + 3, rcTile.right - 3, rcTile.top + 3 + imgH };
        if (t.ready && t.width > 0 && t.height > 0 && t.bgra.size() >= (size_t)t.width * t.height * 4) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = t.width;
            bmi.bmiHeader.biHeight = -t.height;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(hdc, HALFTONE);
            StretchDIBits(
                hdc, rcImg.left, rcImg.top, rcImg.right - rcImg.left, rcImg.bottom - rcImg.top,
                0, 0, t.width, t.height,
                t.bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        } else {
            HBRUSH hLoad = CreateSolidBrush(RGB(14, 18, 28));
            FillRect(hdc, &rcImg, hLoad);
            DeleteObject(hLoad);
            SelectObject(hdc, m_hThumbFont);
            SetTextColor(hdc, RGB(96, 114, 142));
            DrawTextW(hdc, L"...", -1, &rcImg, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }

        // Timestamp caption under thumbnail in tabular monospace
        RECT rcCap = { rcTile.left + 4, rcImg.bottom + 2, rcTile.right - 4, rcTile.bottom - 2 };
        SelectObject(hdc, m_hMonoFont ? m_hMonoFont : m_hThumbFont);
        SetTextColor(hdc, hov ? RGB(255, 255, 255) : (act ? RGB(125, 211, 252) : RGB(192, 208, 232)));
        std::wstring tsStr = FormatTime(t.ratio * m_durationSec);
        DrawTextW(hdc, tsStr.c_str(), -1, &rcCap, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    }

    SelectObject(hdc, oF);
}

void CUIOverlay::DrawStatsHUD(HDC hdc, int winWidth, int winHeight) {
    if (!m_showStatsHUD || m_statsText.empty()) return;

    HFONT hHudFont = StarFont::MakeMono(
        m_highVisibility ? 15 : 12, m_highVisibility ? FW_SEMIBOLD : FW_NORMAL);
    HGDIOBJ oldF = SelectObject(hdc, hHudFont);

    RECT rcCalc = { 0, 0, 0, 0 };
    DrawTextW(hdc, m_statsText.c_str(), -1, &rcCalc, DT_CALCRECT);
    int pad = m_highVisibility ? 16 : 12;
    int hudW = (rcCalc.right - rcCalc.left) + pad * 2;
    int hudH = (rcCalc.bottom - rcCalc.top) + pad * 2;
    RECT rcHUD = { 16, 16, 16 + hudW, 16 + hudH };

    // High-contrast glass panel
    HBRUSH hHudBg = CreateSolidBrush(RGB(8, 12, 18));
    HPEN hHudBorder = CreatePen(PS_SOLID, m_highVisibility ? 2 : 1, RGB(65, 165, 255));
    SelectObject(hdc, hHudBg);
    SelectObject(hdc, hHudBorder);
    RoundRect(hdc, rcHUD.left, rcHUD.top, rcHUD.right, rcHUD.bottom, 10, 10);
    DeleteObject(hHudBg);
    DeleteObject(hHudBorder);

    RECT rcText = { rcHUD.left + pad, rcHUD.top + pad, rcHUD.right - pad, rcHUD.bottom - pad };
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(235, 248, 255));
    DrawTextW(hdc, m_statsText.c_str(), -1, &rcText, DT_LEFT | DT_TOP);

    SelectObject(hdc, oldF);
    DeleteObject(hHudFont);
}

void CUIOverlay::DrawSpectrumVisualizer(HDC hdc, int winWidth, int winHeight) {
    if (!m_showVisualizer || !m_isPlaying) return;

    // Draw 16 glowing gradient equalizer bars above or on the control bar
    int barCount = 16;
    int barW = 3;
    int gap = 2;
    int totalW = barCount * barW + (barCount - 1) * gap;
    int startX = m_rcVolumeSlider.right + 12;
    if (startX + totalW > m_rcSpeedButton.left - 8) {
        return; // Don't draw overlapping dots under the timecode or controls
    }
    int baseY = winHeight - 12;
    int maxBarH = 24;

    bool isRealPlayerSkin = (m_skinType == SKIN_REALPLAYER);

    for (int i = 0; i < barCount; i++) {
        float val = m_spectrumBands[i];
        int h = (int)(val * maxBarH);
        if (h < 2) h = 2;

        int bx = startX + i * (barW + gap);
        int by = baseY - h;
        RECT rcBar = { bx, by, bx + barW, baseY };

        COLORREF barClr;
        if (isRealPlayerSkin) {
            // RealPlayer Fire & Flame Palette (inspired by Visualizations/fire.rpv)
            barClr = (val > 0.8f) ? RGB(255, 255, 200) : // White-hot flame tip
                     (val > 0.5f) ? RGB(255, 150, 20)  : // Fiery amber orange
                     (val > 0.25f) ? RGB(235, 60, 15)  : // Bright flame crimson
                                     RGB(170, 20, 10);   // Deep ember red
        } else {
            // Color gradient from cyan to electric magenta on higher peaks
            barClr = (val > 0.7f) ? RGB(255, 60, 160) :
                     (val > 0.4f) ? RGB(0, 230, 255) : RGB(0, 150, 220);
        }

        HBRUSH hBarB = CreateSolidBrush(barClr);
        FillRect(hdc, &rcBar, hBarB);
        DeleteObject(hBarB);

        if (isRealPlayerSkin && val > 0.35f) {
            // Floating yellow-white flame spark at peak
            RECT rcSpark = { bx, by - 3, bx + barW, by - 1 };
            HBRUSH hSpark = CreateSolidBrush(RGB(255, 235, 120));
            FillRect(hdc, &rcSpark, hSpark);
            DeleteObject(hSpark);
        }
    }
}

void CUIOverlay::DrawPlaylistDrawer(HDC hdc, int winWidth, int winHeight) {
    if (!m_showPlaylist) return;

    int pw = (std::min)(m_playlistWidth, (std::max)(220, winWidth / 2));
    int ph = (std::max)(120, winHeight - (m_visible ? m_overlayHeight : 0));
    m_rcPlaylistPanel  = { winWidth - pw, 0, winWidth, ph };
    m_rcPlaylistHeader = { m_rcPlaylistPanel.left, 0, m_rcPlaylistPanel.right, 48 };
    m_rcPlaylistClose  = { m_rcPlaylistPanel.right - 34, 10, m_rcPlaylistPanel.right - 8, 38 };
    m_rcPlaylistMergeBtn = { m_rcPlaylistClose.left - 64, 11, m_rcPlaylistClose.left - 6, 37 };
    m_rcRepeatBtn      = { m_rcPlaylistPanel.left + 10, 11, m_rcPlaylistPanel.left + 50, 37 };
    m_rcShuffleBtn     = { m_rcRepeatBtn.right + 6, 11, m_rcRepeatBtn.right + 44, 37 };

    // Deep obsidian acrylic drawer background
    HBRUSH hBg = CreateSolidBrush(RGB(14, 17, 25));
    HPEN hBorder = CreatePen(PS_SOLID, 1, RGB(42, 54, 76));
    HGDIOBJ oldB = SelectObject(hdc, hBg);
    HGDIOBJ oldP = SelectObject(hdc, hBorder);
    Rectangle(hdc, m_rcPlaylistPanel.left, m_rcPlaylistPanel.top, m_rcPlaylistPanel.right, m_rcPlaylistPanel.bottom);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hBg);
    DeleteObject(hBorder);

    // Header gradient bar
    TRIVERTEX hv[2] = {};
    hv[0].x = m_rcPlaylistHeader.left + 1; hv[0].y = m_rcPlaylistHeader.top;
    hv[0].Red = 0x1400; hv[0].Green = 0x1A00; hv[0].Blue = 0x2800;
    hv[1].x = m_rcPlaylistHeader.right; hv[1].y = m_rcPlaylistHeader.bottom;
    hv[1].Red = 0x1B00; hv[1].Green = 0x2300; hv[1].Blue = 0x3600;
    GRADIENT_RECT hgr = { 0, 1 };
    GradientFill(hdc, hv, 2, &hgr, 1, GRADIENT_FILL_RECT_V);

    HPEN hHdrSep = CreatePen(PS_SOLID, 1, RGB(42, 54, 76));
    HGDIOBJ oSep = SelectObject(hdc, hHdrSep);
    MoveToEx(hdc, m_rcPlaylistHeader.left, m_rcPlaylistHeader.bottom - 1, nullptr);
    LineTo(hdc, m_rcPlaylistHeader.right, m_rcPlaylistHeader.bottom - 1);
    SelectObject(hdc, oSep);
    DeleteObject(hHdrSep);

    POINT mpt = { m_mouseX, m_mouseY };
    auto drawPill = [&](const RECT& rc, COLORREF fill, COLORREF border, const wchar_t* txt, COLORREF txtClr) {
        HBRUSH hb = CreateSolidBrush(fill);
        HPEN hp = CreatePen(PS_SOLID, 1, border);
        HGDIOBJ ob = SelectObject(hdc, hb);
        HGDIOBJ op = SelectObject(hdc, hp);
        RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 6, 6);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hb);
        DeleteObject(hp);
        SetTextColor(hdc, txtClr);
        DrawTextW(hdc, txt, -1, const_cast<RECT*>(&rc), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    };

    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(hdc, m_hThumbFont);

    // Repeat Button
    const wchar_t* repText = (m_repeatMode == REPEAT_ONE) ? L"R1" : (m_repeatMode == REPEAT_ALL ? L"ALL" : L"REP");
    bool hovRep = PtInRect(&m_rcRepeatBtn, mpt) != FALSE;
    drawPill(m_rcRepeatBtn,
             m_repeatMode != REPEAT_OFF ? RGB(14, 165, 233) : (hovRep ? RGB(42, 52, 72) : RGB(28, 35, 50)),
             m_repeatMode != REPEAT_OFF ? RGB(56, 189, 248) : RGB(56, 68, 92),
             repText,
             m_repeatMode != REPEAT_OFF ? RGB(8, 14, 24) : RGB(200, 214, 232));

    // Shuffle Button
    bool hovShuf = PtInRect(&m_rcShuffleBtn, mpt) != FALSE;
    drawPill(m_rcShuffleBtn,
             m_isShuffle ? RGB(14, 165, 233) : (hovShuf ? RGB(42, 52, 72) : RGB(28, 35, 50)),
             m_isShuffle ? RGB(56, 189, 248) : RGB(56, 68, 92),
             L"SHF",
             m_isShuffle ? RGB(8, 14, 24) : RGB(200, 214, 232));

    // Header Title: Playlist (N)
    SelectObject(hdc, m_hFont);
    SetTextColor(hdc, RGB(236, 244, 255));
    wchar_t hdrText[64];
    swprintf_s(hdrText, L"Queue (%zu)", m_playlistFiles.size());
    RECT rcHdrTitle = { m_rcShuffleBtn.right + 8, 0, m_rcPlaylistMergeBtn.left - 4, 48 };
    DrawTextW(hdc, hdrText, -1, &rcHdrTitle, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);

    // Merge All Button (sends playlist to Lossless Video Merger)
    SelectObject(hdc, m_hThumbFont);
    bool hovMrg = PtInRect(&m_rcPlaylistMergeBtn, mpt) != FALSE;
    drawPill(m_rcPlaylistMergeBtn,
             hovMrg ? RGB(56, 189, 248) : RGB(20, 62, 88),
             RGB(56, 189, 248),
             L"MERGE",
             hovMrg ? RGB(8, 14, 24) : RGB(180, 236, 255));

    // Close Button [X]
    bool hovCls = PtInRect(&m_rcPlaylistClose, mpt) != FALSE;
    drawPill(m_rcPlaylistClose,
             hovCls ? RGB(72, 34, 40) : RGB(28, 35, 50),
             hovCls ? RGB(220, 80, 80) : RGB(56, 68, 92),
             L"X",
             hovCls ? RGB(255, 210, 210) : RGB(190, 200, 218));

    // Track items
    SelectObject(hdc, m_hFont);
    int itemH = m_highVisibility ? 40 : 34;
    int listY = m_rcPlaylistHeader.bottom + 6 - m_playlistScrollY;

    for (size_t i = 0; i < m_playlistFiles.size(); i++) {
        int itemTop = listY + (int)i * itemH;
        int itemBottom = itemTop + itemH - 4;
        if (itemBottom < m_rcPlaylistHeader.bottom) continue;
        if (itemTop > m_rcPlaylistPanel.bottom - 4) break;

        RECT rcItem = { m_rcPlaylistPanel.left + 8, itemTop, m_rcPlaylistPanel.right - 8, itemBottom };
        bool isActive = ((int)i == m_activePlaylistIndex);
        bool isHov = PtInRect(&rcItem, mpt) != FALSE;

        HBRUSH hItemB = CreateSolidBrush(isActive ? RGB(22, 52, 78) : (isHov ? RGB(30, 38, 54) : RGB(20, 25, 36)));
        HPEN hItemP = CreatePen(PS_SOLID, 1, isActive ? RGB(56, 189, 248) : (isHov ? RGB(64, 80, 108) : RGB(32, 40, 56)));
        HGDIOBJ ob = SelectObject(hdc, hItemB);
        HGDIOBJ op = SelectObject(hdc, hItemP);
        RoundRect(hdc, rcItem.left, rcItem.top, rcItem.right, rcItem.bottom, 7, 7);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(hItemB);
        DeleteObject(hItemP);

        if (isActive) {
            RECT rcActiveBar = { rcItem.left + 2, rcItem.top + 5, rcItem.left + 5, rcItem.bottom - 5 };
            HBRUSH hActBarB = CreateSolidBrush(RGB(56, 189, 248));
            FillRect(hdc, &rcActiveBar, hActBarB);
            DeleteObject(hActBarB);
        }

        std::wstring fName = m_playlistFiles[i];
        size_t lastSlash = fName.find_last_of(L"\\/");
        if (lastSlash != std::wstring::npos) fName = fName.substr(lastSlash + 1);

        wchar_t lineStr[256];
        swprintf_s(lineStr, L"%zu.  %s", i + 1, fName.c_str());

        RECT rcText = { rcItem.left + 12, rcItem.top, rcItem.right - 10, rcItem.bottom };
        SetTextColor(hdc, isActive ? RGB(130, 235, 255) : RGB(236, 242, 252));
        DrawTextW(hdc, lineStr, -1, &rcText, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
    }
    SelectObject(hdc, oldFont);
}


// ---------------- AppBar Dock slim bar (@Max Tray Player style) ----------------
void CUIOverlay::DrawAppbarBar(HDC hdc, int winWidth, int winHeight) {
    // Background: sleek dark bar with top subtle border and bottom accent line
    RECT rcBar = { 0, 0, winWidth, winHeight };
    HBRUSH hBg = CreateSolidBrush(m_isTaskbarMode ? RGB(14, 16, 20) : RGB(18, 20, 26));
    FillRect(hdc, &rcBar, hBg);
    DeleteObject(hBg);

    // Subtle 1px top border
    RECT rcTopBorder = { 0, 0, winWidth, 1 };
    HBRUSH hTopBrd = CreateSolidBrush(RGB(48, 54, 66));
    FillRect(hdc, &rcTopBorder, hTopBrd);
    DeleteObject(hTopBrd);

    // 2px bottom accent bar
    RECT rcAccent = { 0, winHeight - 2, winWidth, winHeight };
    HBRUSH hAcc = CreateSolidBrush(RGB(0, 150, 255));
    FillRect(hdc, &rcAccent, hAcc);
    DeleteObject(hAcc);

    SetBkMode(hdc, TRANSPARENT);
    int cy = winHeight / 2;

    auto mkRect = [&](int x, int w, int h) {
        RECT r = { x, cy - h / 2, x + w, cy + h / 2 };
        return r;
    };

    // Transport buttons (left cluster)
    int bs = 26;
    int bx = 8;
    m_rcAppbarPrev = mkRect(bx, bs, bs); bx += bs + 3;
    m_rcAppbarPlay = mkRect(bx, bs, bs); bx += bs + 3;
    m_rcAppbarStop = mkRect(bx, bs, bs); bx += bs + 3;
    m_rcAppbarNext = mkRect(bx, bs, bs); bx += bs + 10;

    auto drawGlyph = [&](const RECT& rc, const wchar_t* glyph, bool accent) {
        SetTextColor(hdc, accent ? RGB(0, 180, 255) : RGB(215, 222, 235));
        DrawTextW(hdc, glyph, -1, (RECT*)&rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    };

    HFONT hSym = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI Symbol");
    HGDIOBJ hOldFont = SelectObject(hdc, hSym);

    drawGlyph(m_rcAppbarPrev, L"\x23EE", false);
    drawGlyph(m_rcAppbarPlay, m_isPlaying ? L"\x23F8" : L"\x25B6", true);
    drawGlyph(m_rcAppbarStop, L"\x23F9", false);
    drawGlyph(m_rcAppbarNext, L"\x23ED", false);

    // Right-aligned controls (Close, Restore, Mute)
    int rx = winWidth - 28;
    m_rcAppbarClose = mkRect(rx, 22, 22); rx -= 26;
    m_rcAppbarUndock = mkRect(rx, 22, 22); rx -= 28;
    m_rcAppbarMute = mkRect(rx, 22, 22);

    // Draw close and undock glyphs
    drawGlyph(m_rcAppbarClose, L"\x2715", false);
    drawGlyph(m_rcAppbarUndock, L"\x2934", false);

    // Draw Mute / Speaker icon
    DrawSpeakerIcon(hdc, m_rcAppbarMute);

    // Time & Seek Bar
    HFONT hSmallFont = StarFont::MakeMono(12, FW_NORMAL);
    SelectObject(hdc, hSmallFont);

    // Current Time
    std::wstring curStr = FormatTime(m_currentSec);
    RECT rcCurTime = mkRect(bx, 40, 18);
    SetTextColor(hdc, RGB(160, 210, 255));
    DrawTextW(hdc, curStr.c_str(), -1, &rcCurTime, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    bx += 42;

    // Seek Bar
    int seekW = 130;
    if (bx + seekW + 50 > rx - 100) {
        seekW = max(50, (rx - 100) - bx - 50);
    }
    m_rcAppbarSeek = mkRect(bx, seekW, 16);
    int barH = 4;
    RECT rcTrack = { m_rcAppbarSeek.left, cy - barH / 2, m_rcAppbarSeek.right, cy + barH / 2 };
    HBRUSH hTrack = CreateSolidBrush(RGB(50, 56, 68));
    FillRect(hdc, &rcTrack, hTrack);
    DeleteObject(hTrack);

    double ratio = (m_durationSec > 0.0) ?
        (m_isScrubbing ? m_scrubRatio : max(0.0, min(1.0, m_currentSec / m_durationSec))) : 0.0;
    int fillW = (int)(seekW * ratio);
    if (fillW > 0) {
        RECT rcFill = { m_rcAppbarSeek.left, cy - barH / 2, m_rcAppbarSeek.left + fillW, cy + barH / 2 };
        HBRUSH hFill = CreateSolidBrush(RGB(0, 160, 255));
        FillRect(hdc, &rcFill, hFill);
        DeleteObject(hFill);
    }

    // Seek thumb circle
    int thumbX = m_rcAppbarSeek.left + fillW;
    HBRUSH hThumbB = CreateSolidBrush(RGB(240, 245, 255));
    HGDIOBJ oldB = SelectObject(hdc, hThumbB);
    HPEN hNullPen = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ oldP = SelectObject(hdc, hNullPen);
    Ellipse(hdc, thumbX - 4, cy - 4, thumbX + 4, cy + 4);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hThumbB);
    bx += seekW + 4;

    // Duration Time
    std::wstring durStr = FormatTime(m_durationSec);
    RECT rcDurTime = mkRect(bx, 40, 18);
    SetTextColor(hdc, RGB(140, 155, 175));
    DrawTextW(hdc, durStr.c_str(), -1, &rcDurTime, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    bx += 44;

    // Title text between bx and rx - 10
    if (rx - 10 > bx + 20) {
        RECT rcTitle = { bx + 10, 0, rx - 10, winHeight };
        HFONT hTitleFont = StarFont::MakeUi(13, FW_SEMIBOLD);
        SelectObject(hdc, hTitleFont);
        SetTextColor(hdc, RGB(230, 235, 245));
        std::wstring title = m_mediaTitle.empty() ? L"StarPlayer" : m_mediaTitle;
        DrawTextW(hdc, title.c_str(), -1, &rcTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DeleteObject(hTitleFont);
    }

    SelectObject(hdc, hOldFont);
    DeleteObject(hSym);
    DeleteObject(hSmallFont);
}

void CUIOverlay::DrawMiniPlayerOverlay(HDC hdc, int winWidth, int winHeight) {
    if (!m_isMiniPlayer || !m_visible) return;

    // Sleek frosted header bar
    RECT rcTopBar = { 0, 0, winWidth, 38 };
    HBRUSH hBarB = CreateSolidBrush(RGB(10, 14, 22));
    FillRect(hdc, &rcTopBar, hBarB);
    DeleteObject(hBarB);

    SetBkMode(hdc, TRANSPARENT);
    SelectObject(hdc, m_hFont);
    SetTextColor(hdc, RGB(0, 220, 255));
    RECT rcTitle = { 10, 0, m_rcMiniRestoreBtn.left - 6, 38 };
    DrawTextW(hdc, L"StarPlayer Mini (PiP)", -1, &rcTitle, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    // Restore button [^]
    HBRUSH hRestB = CreateSolidBrush(RGB(30, 42, 60));
    FillRect(hdc, &m_rcMiniRestoreBtn, hRestB);
    DeleteObject(hRestB);
    SetTextColor(hdc, RGB(220, 230, 255));
    DrawTextW(hdc, L"⤢", -1, &m_rcMiniRestoreBtn, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // Close button [X]
    HBRUSH hCloseB = CreateSolidBrush(RGB(180, 40, 40));
    FillRect(hdc, &m_rcMiniCloseBtn, hCloseB);
    DeleteObject(hCloseB);
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(hdc, L"✕", -1, &m_rcMiniCloseBtn, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
}

void CUIOverlay::DrawRealPlayerLogo(HDC hdc, const RECT& rc) {
    // RealPlayer Signature Rounded Orange Badge (#F58220)
    HBRUSH hBadge = CreateSolidBrush(RGB(245, 130, 32));
    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(255, 160, 60));
    HGDIOBJ oldB = SelectObject(hdc, hBadge);
    HGDIOBJ oldP = SelectObject(hdc, hPen);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 6, 6);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hBadge);
    DeleteObject(hPen);

    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;

    // Iconic RealPlayer white lowercase 'r' with arched curve and top-right dot
    HBRUSH hWhite = CreateSolidBrush(RGB(255, 255, 255));
    HGDIOBJ oldB2 = SelectObject(hdc, hWhite);
    HGDIOBJ oldP2 = SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));

    // Left vertical stem of 'r'
    RECT rStem = { cx - 5, cy - 2, cx - 2, cy + 6 };
    FillRect(hdc, &rStem, hWhite);

    // Arch of 'r'
    POINT archPts[4] = {
        { cx - 2, cy - 1 },
        { cx + 3, cy - 4 },
        { cx + 5, cy - 1 },
        { cx + 2, cy + 1 }
    };
    Polygon(hdc, archPts, 4);

    // Accent dot top right of badge
    Ellipse(hdc, cx + 2, cy - 6, cx + 6, cy - 2);

    SelectObject(hdc, oldB2);
    SelectObject(hdc, oldP2);
    DeleteObject(hWhite);
}

void CUIOverlay::DrawRealPlayerPlayPauseButton(HDC hdc, const RECT& rc) {
    // Pill shaped metallic transport button with cyan/white play icon
    HBRUSH hPill = CreateSolidBrush(RGB(28, 36, 48));
    HPEN hPillBorder = CreatePen(PS_SOLID, 1, RGB(65, 85, 115));
    HGDIOBJ oldB = SelectObject(hdc, hPill);
    HGDIOBJ oldP = SelectObject(hdc, hPillBorder);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 10, 10);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hPill);
    DeleteObject(hPillBorder);

    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;

    HBRUSH hCyan = CreateSolidBrush(RGB(0, 215, 255));
    HGDIOBJ oldB2 = SelectObject(hdc, hCyan);
    HGDIOBJ oldP2 = SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));

    if (m_isPlaying) {
        RECT r1 = { cx - 5, cy - 6, cx - 2, cy + 6 };
        RECT r2 = { cx + 2, cy - 6, cx + 5, cy + 6 };
        FillRect(hdc, &r1, hCyan);
        FillRect(hdc, &r2, hCyan);
    } else {
        POINT pts[3] = {
            { cx - 4, cy - 6 },
            { cx - 4, cy + 6 },
            { cx + 6, cy }
        };
        Polygon(hdc, pts, 3);
    }

    SelectObject(hdc, oldB2);
    SelectObject(hdc, oldP2);
    DeleteObject(hCyan);
}

void CUIOverlay::PaintRealPlayer(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;

    // 1. Carbon & Slate Gradient Background
    TRIVERTEX vertex[2];
    vertex[0].x     = 0;
    vertex[0].y     = top;
    vertex[0].Red   = 0x1800; // Deep Slate #18202c
    vertex[0].Green = 0x2000;
    vertex[0].Blue  = 0x2c00;
    vertex[0].Alpha = 0x0000;

    vertex[1].x     = winWidth;
    vertex[1].y     = winHeight;
    vertex[1].Red   = 0x0c00; // Carbon #0c1016
    vertex[1].Green = 0x1000;
    vertex[1].Blue  = 0x1600;
    vertex[1].Alpha = 0x0000;

    GRADIENT_RECT gRect = { 0, 1 };
    GradientFill(hdc, vertex, 2, &gRect, 1, GRADIENT_FILL_RECT_V);

    // Glowing RealPlayer Cyan top strip (2px)
    HPEN hCyanEdge = CreatePen(PS_SOLID, 2, RGB(0, 168, 236));
    HGDIOBJ oldPen = SelectObject(hdc, hCyanEdge);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    SelectObject(hdc, oldPen);
    DeleteObject(hCyanEdge);

    // 2. RealPlayer Orange Logo Badge at far left
    RECT rcLogo = { 8, top + (m_overlayHeight - 22) / 2, 30, top + (m_overlayHeight - 22) / 2 + 22 };
    DrawRealPlayerLogo(hdc, rcLogo);

    // 3. Pill-shaped Play/Pause, Prev, Next buttons
    DrawRealPlayerPlayPauseButton(hdc, m_rcPlayButton);
    DrawPrevNextIcon(hdc, m_rcPrevButton, false);
    DrawPrevNextIcon(hdc, m_rcNextButton, true);
    DrawSpeakerIcon(hdc, m_rcMuteButton);
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);
    DrawCameraIcon(hdc, m_rcSnapButton);
    if (m_showPopOut) DrawPopoutIcon(hdc, m_rcPopoutButton);

    // 4. Volume Slider Bar (RealPlayer Cyan glowing bar with silver thumb)
    int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
    int vH = 5;
    int vY = (m_rcVolumeSlider.top + m_rcVolumeSlider.bottom - vH) / 2;
    RECT rcVTrack = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.right, vY + vH };
    HBRUSH hVTrackBg = CreateSolidBrush(RGB(20, 26, 36));
    FillRect(hdc, &rcVTrack, hVTrackBg);
    DeleteObject(hVTrackBg);

    float effectiveVol = m_isMuted ? 0.0f : m_volume;
    int vFillW = (int)(vW * effectiveVol);
    if (vFillW > 0) {
        RECT rcVFill = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.left + vFillW, vY + vH };
        HBRUSH hVFill = CreateSolidBrush(RGB(0, 190, 245));
        FillRect(hdc, &rcVFill, hVFill);
        DeleteObject(hVFill);
    }
    int vThumbX = m_rcVolumeSlider.left + vFillW;
    int vThumbY = vY + vH / 2;
    HBRUSH hVThumb = CreateSolidBrush(RGB(210, 225, 240));
    HGDIOBJ oldB = SelectObject(hdc, hVThumb);
    HPEN hNullPen = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ oldP = SelectObject(hdc, hNullPen);
    Ellipse(hdc, vThumbX - 4, vThumbY - 4, vThumbX + 4, vThumbY + 4);
    SelectObject(hdc, oldB);
    DeleteObject(hVThumb);

    // 5. RealPlayer Slate Badges: Speed, Audio, Subtitle, Skin
    HBRUSH hBadgeBg = CreateSolidBrush(RGB(32, 40, 54));
    HPEN hBadgePen = CreatePen(PS_SOLID, 1, RGB(55, 70, 95));
    SelectObject(hdc, hBadgeBg);
    SelectObject(hdc, hBadgePen);
    RoundRect(hdc, m_rcSpeedButton.left, m_rcSpeedButton.top, m_rcSpeedButton.right, m_rcSpeedButton.bottom, 4, 4);
    RoundRect(hdc, m_rcAudioButton.left, m_rcAudioButton.top, m_rcAudioButton.right, m_rcAudioButton.bottom, 4, 4);
    RoundRect(hdc, m_rcSubButton.left, m_rcSubButton.top, m_rcSubButton.right, m_rcSubButton.bottom, 4, 4);
    RoundRect(hdc, m_rcSkinButton.left, m_rcSkinButton.top, m_rcSkinButton.right, m_rcSkinButton.bottom, 4, 4);
    DeleteObject(hBadgeBg);
    DeleteObject(hBadgePen);

    HGDIOBJ hOldFont = SelectObject(hdc, m_hThumbFont);
    SetTextColor(hdc, RGB(210, 235, 255));
    SetBkMode(hdc, TRANSPARENT);

    wchar_t speedBuf[16];
    swprintf_s(speedBuf, L"%.2fx", m_playbackSpeed);
    if (m_playbackSpeed == 1.0f) swprintf_s(speedBuf, L"1.0x");
    DrawTextW(hdc, speedBuf, -1, &m_rcSpeedButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    DrawTextW(hdc, L"AUD", -1, &m_rcAudioButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    DrawTextW(hdc, L"CC", -1, &m_rcSubButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    DrawTextW(hdc, L"REAL", -1, &m_rcSkinButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // 6. RealPlayer LED Time Text (Electric Cyan #00E1FF)
    std::wstring curStr = FormatTime(m_currentSec);
    std::wstring durStr = FormatTime(m_durationSec);
    std::wstring timeStr = curStr + L" / " + durStr;

    SelectObject(hdc, m_hFont);
    SetTextColor(hdc, RGB(0, 225, 255));
    DrawTextW(hdc, timeStr.c_str(), -1, &m_rcTimeText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // 7. RealPlayer Signature Seek Bar (Deep slate track with glowing cyan bar & silver pill thumb)
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = 6;
    int barY = (m_rcSeekBar.top + m_rcSeekBar.bottom - barH) / 2;
    RECT rcTrack = { m_rcSeekBar.left, barY, m_rcSeekBar.right, barY + barH };
    HBRUSH hTrackBg = CreateSolidBrush(RGB(16, 22, 32));
    FillRect(hdc, &rcTrack, hTrackBg);
    DeleteObject(hTrackBg);

    double ratio = (m_durationSec > 0.0) ? (std::max)(0.0, (std::min)(1.0, m_currentSec / m_durationSec)) : 0.0;
    int fillW = (int)(barW * ratio);
    if (fillW > 0) {
        RECT rcFill = { m_rcSeekBar.left, barY, m_rcSeekBar.left + fillW, barY + barH };
        HBRUSH hFillBrush = CreateSolidBrush(RGB(0, 168, 236)); // RealPlayer Cyan
        FillRect(hdc, &rcFill, hFillBrush);
        DeleteObject(hFillBrush);
    }

    // Chapters & Bookmarks
    for (double cr : m_chapterRatios) {
        if (cr >= 0.0 && cr <= 1.0) {
            int cx = m_rcSeekBar.left + (int)(cr * barW);
            RECT rcCh = { cx - 1, barY - 1, cx + 1, barY + barH + 1 };
            HBRUSH hChB = CreateSolidBrush(RGB(245, 130, 32)); // RealPlayer Orange chapter mark
            FillRect(hdc, &rcCh, hChB);
            DeleteObject(hChB);
        }
    }

    for (double br : m_bookmarkRatios) {
        if (br >= 0.0 && br <= 1.0) {
            int bx = m_rcSeekBar.left + (int)(br * barW);
            POINT diamond[4] = { { bx, barY - 3 }, { bx + 3, barY + barH/2 }, { bx, barY + barH + 3 }, { bx - 3, barY + barH/2 } };
            HBRUSH hBmB = CreateSolidBrush(RGB(255, 195, 45));
            HGDIOBJ oldBmB = SelectObject(hdc, hBmB);
            HPEN hBmP = CreatePen(PS_SOLID, 1, RGB(180, 120, 0));
            HGDIOBJ oldBmP = SelectObject(hdc, hBmP);
            Polygon(hdc, diamond, 4);
            SelectObject(hdc, oldBmB);
            SelectObject(hdc, oldBmP);
            DeleteObject(hBmB);
            DeleteObject(hBmP);
        }
    }

    int thumbX = m_rcSeekBar.left + fillW;
    int thumbY = barY + barH / 2;
    HBRUSH hThumbBrush = CreateSolidBrush(RGB(220, 230, 242));
    SelectObject(hdc, hThumbBrush);
    SelectObject(hdc, hNullPen);
    RoundRect(hdc, thumbX - 4, thumbY - 7, thumbX + 4, thumbY + 7, 4, 4);
    DeleteObject(hThumbBrush);

    // A-B Loop Markers
    if (m_loopRatioA >= 0.0) {
        int aX = m_rcSeekBar.left + (int)(barW * m_loopRatioA);
        HPEN hLoopPen = CreatePen(PS_SOLID, 2, RGB(255, 200, 0));
        SelectObject(hdc, hLoopPen);
        MoveToEx(hdc, aX + 3, barY - 4, NULL); LineTo(hdc, aX, barY - 4);
        LineTo(hdc, aX, barY + barH + 4); LineTo(hdc, aX + 3, barY + barH + 4);
        DeleteObject(hLoopPen);
    }
    if (m_loopRatioB >= 0.0) {
        int bX = m_rcSeekBar.left + (int)(barW * m_loopRatioB);
        HPEN hLoopPen = CreatePen(PS_SOLID, 2, RGB(255, 80, 80));
        SelectObject(hdc, hLoopPen);
        MoveToEx(hdc, bX - 3, barY - 4, NULL); LineTo(hdc, bX, barY - 4);
        LineTo(hdc, bX, barY + barH + 4); LineTo(hdc, bX - 3, barY + barH + 4);
        DeleteObject(hLoopPen);
    }

    // Hover Thumbnail Scrubbing Card
    if (m_isHoveringSeek && m_durationSec > 0.0) {
        int cardW = thumbW + 8;
        int cardH = thumbH + 24;
        int cardX = (std::max)(4, (std::min)(m_hoverMouseX - cardW / 2, winWidth - cardW - 4));
        int cardY = (std::max)(4, (int)m_rcSeekBar.top - cardH - 6);

        RECT rcCard = { cardX, cardY, cardX + cardW, cardY + cardH };
        HBRUSH hCardBg = CreateSolidBrush(RGB(16, 20, 28));
        HPEN hCardBorder = CreatePen(PS_SOLID, 1, RGB(0, 168, 236)); // Cyan border
        SelectObject(hdc, hCardBg);
        SelectObject(hdc, hCardBorder);
        RoundRect(hdc, rcCard.left, rcCard.top, rcCard.right, rcCard.bottom, 6, 6);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        if (pThumbBgra && !pThumbBgra->empty()) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, cardX + 4, cardY + 4, thumbW, thumbH,
                          0, 0, thumbW, thumbH, pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        std::wstring hoverTimeStr = FormatTime(m_hoverRatio * m_durationSec);
        {
            std::wstring markerLabel = GetHoverMarkerLabel(m_hoverRatio);
            if (!markerLabel.empty())
                hoverTimeStr = markerLabel + L" (" + hoverTimeStr + L")";
        }
        RECT rcHoverText = { cardX, cardY + thumbH + 4, cardX + cardW, cardY + cardH };
        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(0, 215, 255));
        SetBkMode(hdc, TRANSPARENT);
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcHoverText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // Draw Spectrum Visualizer (Fire mode!)
    DrawSpectrumVisualizer(hdc, winWidth, winHeight);

    SelectObject(hdc, hOldFont);
}

void CUIOverlay::DrawStopIcon(HDC hdc, const RECT& rc) {
    HBRUSH hBrush = CreateSolidBrush(RGB(220, 220, 220));
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    RECT rSquare = { cx - 5, cy - 5, cx + 5, cy + 5 };
    FillRect(hdc, &rSquare, hBrush);
    DeleteObject(hBrush);
}

void CUIOverlay::DrawPotPlayerLogo(HDC hdc, const RECT& rc) {
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int size = 9;
    RECT rBox = { cx - size, cy - size, cx + size, cy + size };
    HBRUSH hAmber = CreateSolidBrush(RGB(255, 187, 0));
    HPEN hNull = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ hOldB = SelectObject(hdc, hAmber);
    HGDIOBJ hOldP = SelectObject(hdc, hNull);
    RoundRect(hdc, rBox.left, rBox.top, rBox.right, rBox.bottom, 4, 4);

    // Inner black triangle
    HBRUSH hBlack = CreateSolidBrush(RGB(20, 20, 22));
    SelectObject(hdc, hBlack);
    POINT pts[3] = {
        { cx - 3, cy - 5 },
        { cx - 3, cy + 5 },
        { cx + 5, cy }
    };
    Polygon(hdc, pts, 3);

    SelectObject(hdc, hOldB);
    SelectObject(hdc, hOldP);
    DeleteObject(hAmber);
    DeleteObject(hBlack);
}

void CUIOverlay::DrawPotPlayerPlayButton(HDC hdc, const RECT& rc) {
    HBRUSH hBg = CreateSolidBrush(RGB(32, 32, 36));
    HPEN hBorder = CreatePen(PS_SOLID, 1, RGB(55, 55, 62));
    HGDIOBJ hOldB = SelectObject(hdc, hBg);
    HGDIOBJ hOldP = SelectObject(hdc, hBorder);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 4, 4);

    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;

    HBRUSH hGlyph = CreateSolidBrush(RGB(255, 187, 0)); // Golden Amber
    SelectObject(hdc, hGlyph);
    SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));

    if (m_isPlaying) {
        RECT r1 = { cx - 4, cy - 5, cx - 1, cy + 5 };
        RECT r2 = { cx + 2, cy - 5, cx + 5, cy + 5 };
        FillRect(hdc, &r1, hGlyph);
        FillRect(hdc, &r2, hGlyph);
    } else {
        POINT pts[3] = {
            { cx - 3, cy - 5 },
            { cx - 3, cy + 5 },
            { cx + 5, cy }
        };
        Polygon(hdc, pts, 3);
    }

    SelectObject(hdc, hOldB);
    SelectObject(hdc, hOldP);
    DeleteObject(hBg);
    DeleteObject(hBorder);
    DeleteObject(hGlyph);
}

void CUIOverlay::PaintPotPlayer(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;
    int cy = top + m_overlayHeight / 2;

    // 1. PotPlayer Signature Deep Onyx Transport Bar Background
    RECT rcBar = { 0, top, winWidth, winHeight };
    HBRUSH hBgBrush = CreateSolidBrush(RGB(20, 20, 22));
    FillRect(hdc, &rcBar, hBgBrush);
    DeleteObject(hBgBrush);

    // Subtle 1px top border line
    HPEN hTopPen = CreatePen(PS_SOLID, 1, RGB(38, 38, 44));
    HGDIOBJ hOldPen = SelectObject(hdc, hTopPen);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    SelectObject(hdc, hOldPen);
    DeleteObject(hTopPen);

    // 2. PotPlayer Logo Icon
    RECT rcLogo = { 8, cy - 9, 26, cy + 9 };
    DrawPotPlayerLogo(hdc, rcLogo);

    // 3. Transport Controls
    DrawPotPlayerPlayButton(hdc, m_rcPlayButton);

    // Stop Button
    {
        HBRUSH hStopBg = CreateSolidBrush(RGB(32, 32, 36));
        HPEN hStopBrd = CreatePen(PS_SOLID, 1, RGB(55, 55, 62));
        SelectObject(hdc, hStopBg);
        SelectObject(hdc, hStopBrd);
        RoundRect(hdc, m_rcStopButton.left, m_rcStopButton.top, m_rcStopButton.right, m_rcStopButton.bottom, 4, 4);
        DrawStopIcon(hdc, m_rcStopButton);
        DeleteObject(hStopBg);
        DeleteObject(hStopBrd);
    }

    // Prev / Next Buttons
    DrawPrevNextIcon(hdc, m_rcPrevButton, false);
    DrawPrevNextIcon(hdc, m_rcNextButton, true);

    // 4. Time Display (Current / Duration)
    HGDIOBJ hOldFont = SelectObject(hdc, m_hFont);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(215, 215, 220));
    std::wstring timeStr = FormatTime(m_currentSec) + L" / " + FormatTime(m_durationSec);
    DrawTextW(hdc, timeStr.c_str(), -1, &m_rcTimeText, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    // 5. [H/W] / [S/W] Decoder Badge
    {
        bool isHw = (m_hwAccelName != L"S/W" && !m_hwAccelName.empty());
        HBRUSH hHwBg = CreateSolidBrush(RGB(28, 28, 32));
        HPEN hHwBorder = CreatePen(PS_SOLID, 1, isHw ? RGB(255, 187, 0) : RGB(65, 65, 75));
        SelectObject(hdc, hHwBg);
        SelectObject(hdc, hHwBorder);
        RoundRect(hdc, m_rcHwButton.left, m_rcHwButton.top, m_rcHwButton.right, m_rcHwButton.bottom, 3, 3);
        DeleteObject(hHwBg);
        DeleteObject(hHwBorder);

        SetTextColor(hdc, isHw ? RGB(255, 187, 0) : RGB(160, 160, 170));
        DrawTextW(hdc, m_hwAccelName.empty() ? L"H/W" : m_hwAccelName.c_str(), -1, &m_rcHwButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // 6. [HDR] Badge
    {
        HBRUSH hHdrBg = CreateSolidBrush(RGB(28, 28, 32));
        HPEN hHdrBorder = CreatePen(PS_SOLID, 1, m_isHdr ? RGB(0, 200, 255) : RGB(55, 55, 65));
        SelectObject(hdc, hHdrBg);
        SelectObject(hdc, hHdrBorder);
        RoundRect(hdc, m_rcHdrButton.left, m_rcHdrButton.top, m_rcHdrButton.right, m_rcHdrButton.bottom, 3, 3);
        DeleteObject(hHdrBg);
        DeleteObject(hHdrBorder);

        SetTextColor(hdc, m_isHdr ? RGB(0, 200, 255) : RGB(120, 120, 130));
        DrawTextW(hdc, L"HDR", -1, &m_rcHdrButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // 7. Full-bleed Golden Amber Seek Bar
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = m_rcSeekBar.bottom - m_rcSeekBar.top;
    int barY = m_rcSeekBar.top;

    if (barW > 0) {
        // Track background
        RECT rcTrack = m_rcSeekBar;
        HBRUSH hTrackBg = CreateSolidBrush(RGB(38, 38, 44));
        HPEN hTrackBorder = CreatePen(PS_SOLID, 1, RGB(52, 52, 60));
        SelectObject(hdc, hTrackBg);
        SelectObject(hdc, hTrackBorder);
        RoundRect(hdc, rcTrack.left, rcTrack.top, rcTrack.right, rcTrack.bottom, 3, 3);
        DeleteObject(hTrackBg);
        DeleteObject(hTrackBorder);

        // Progress fill in Golden Amber
        double ratio = 0.0;
        if (m_isScrubbing) ratio = m_scrubRatio;
        else if (m_durationSec > 0.0) ratio = m_currentSec / m_durationSec;
        ratio = (std::max)(0.0, (std::min)(1.0, ratio));

        int fillW = (int)(barW * ratio);
        if (fillW > 0) {
            RECT rcFill = { m_rcSeekBar.left, barY, m_rcSeekBar.left + fillW, barY + barH };
            HBRUSH hFill = CreateSolidBrush(RGB(255, 187, 0));
            SelectObject(hdc, hFill);
            SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
            RoundRect(hdc, rcFill.left, rcFill.top, rcFill.right, rcFill.bottom, 3, 3);
            DeleteObject(hFill);
        }

        // Circular Amber Thumb
        int thumbX = m_rcSeekBar.left + fillW;
        int thumbRadius = 5;
        HBRUSH hThumbBrush = CreateSolidBrush(RGB(255, 215, 60));
        HPEN hThumbPen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        SelectObject(hdc, hThumbBrush);
        SelectObject(hdc, hThumbPen);
        Ellipse(hdc, thumbX - thumbRadius, cy - thumbRadius, thumbX + thumbRadius, cy + thumbRadius);
        DeleteObject(hThumbBrush);
        DeleteObject(hThumbPen);

        // Chapter Marker Ticks (Amber gold)
        for (double cRatio : m_chapterRatios) {
            if (cRatio >= 0.0 && cRatio <= 1.0) {
                int cX = m_rcSeekBar.left + (int)(barW * cRatio);
                HPEN hChapPen = CreatePen(PS_SOLID, 1, RGB(255, 235, 130));
                SelectObject(hdc, hChapPen);
                MoveToEx(hdc, cX, barY - 2, NULL);
                LineTo(hdc, cX, barY + barH + 2);
                DeleteObject(hChapPen);
            }
        }

        // Bookmarks (Cyan blue ticks)
        for (double bRatio : m_bookmarkRatios) {
            if (bRatio >= 0.0 && bRatio <= 1.0) {
                int bX = m_rcSeekBar.left + (int)(barW * bRatio);
                HPEN hBmpPen = CreatePen(PS_SOLID, 2, RGB(0, 200, 255));
                SelectObject(hdc, hBmpPen);
                MoveToEx(hdc, bX, barY - 3, NULL);
                LineTo(hdc, bX, barY + barH + 3);
                DeleteObject(hBmpPen);
            }
        }

        // A-B Loop Markers
        if (m_loopRatioA >= 0.0) {
            int aX = m_rcSeekBar.left + (int)(barW * m_loopRatioA);
            HPEN hLoopPen = CreatePen(PS_SOLID, 2, RGB(80, 220, 120));
            SelectObject(hdc, hLoopPen);
            MoveToEx(hdc, aX + 3, barY - 4, NULL); LineTo(hdc, aX, barY - 4);
            LineTo(hdc, aX, barY + barH + 4); LineTo(hdc, aX + 3, barY + barH + 4);
            DeleteObject(hLoopPen);
        }
        if (m_loopRatioB >= 0.0) {
            int bX = m_rcSeekBar.left + (int)(barW * m_loopRatioB);
            HPEN hLoopPen = CreatePen(PS_SOLID, 2, RGB(255, 80, 80));
            SelectObject(hdc, hLoopPen);
            MoveToEx(hdc, bX - 3, barY - 4, NULL); LineTo(hdc, bX, barY - 4);
            LineTo(hdc, bX, barY + barH + 4); LineTo(hdc, bX - 3, barY + barH + 4);
            DeleteObject(hLoopPen);
        }
    }

    // 8. Right side controls
    DrawSpeakerIcon(hdc, m_rcMuteButton);

    // Volume Slider
    {
        RECT rcVolTrack = m_rcVolumeSlider;
        HBRUSH hVolBg = CreateSolidBrush(RGB(38, 38, 44));
        SelectObject(hdc, hVolBg);
        SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
        RoundRect(hdc, rcVolTrack.left, rcVolTrack.top, rcVolTrack.right, rcVolTrack.bottom, 2, 2);
        DeleteObject(hVolBg);

        int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
        int fillVW = (int)(vW * (m_isMuted ? 0.0f : m_volume));
        if (fillVW > 0) {
            RECT rcVolFill = { m_rcVolumeSlider.left, m_rcVolumeSlider.top, m_rcVolumeSlider.left + fillVW, m_rcVolumeSlider.bottom };
            HBRUSH hVolFill = CreateSolidBrush(RGB(255, 187, 0));
            SelectObject(hdc, hVolFill);
            RoundRect(hdc, rcVolFill.left, rcVolFill.top, rcVolFill.right, rcVolFill.bottom, 2, 2);
            DeleteObject(hVolFill);
        }
    }

    // Speed button
    wchar_t speedBuf[16];
    swprintf_s(speedBuf, L"%.2fx", m_playbackSpeed);
    SetTextColor(hdc, RGB(200, 200, 200));
    DrawTextW(hdc, speedBuf, -1, &m_rcSpeedButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // Audio & CC buttons
    DrawTextW(hdc, L"AUD", -1, &m_rcAudioButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    DrawTextW(hdc, L"CC", -1, &m_rcSubButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // Snap button
    DrawCameraIcon(hdc, m_rcSnapButton);

    // Skin button
    SetTextColor(hdc, RGB(255, 187, 0));
    DrawTextW(hdc, L"POT", -1, &m_rcSkinButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // Fullscreen and Popout
    if (m_showPopOut) DrawPopoutIcon(hdc, m_rcPopoutButton);
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);

    // 9. Hover Thumbnail Scrubbing Card
    if (m_isHoveringSeek && m_durationSec > 0.0) {
        int cardW = thumbW + 8;
        int cardH = thumbH + 24;
        int cardX = (std::max)(4, (std::min)(m_hoverMouseX - cardW / 2, winWidth - cardW - 4));
        int cardY = (std::max)(4, (int)m_rcSeekBar.top - cardH - 6);

        RECT rcCard = { cardX, cardY, cardX + cardW, cardY + cardH };
        HBRUSH hCardBg = CreateSolidBrush(RGB(20, 20, 24));
        HPEN hCardBorder = CreatePen(PS_SOLID, 1, RGB(255, 187, 0)); // Amber border
        SelectObject(hdc, hCardBg);
        SelectObject(hdc, hCardBorder);
        RoundRect(hdc, rcCard.left, rcCard.top, rcCard.right, rcCard.bottom, 4, 4);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        if (pThumbBgra && !pThumbBgra->empty()) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, cardX + 4, cardY + 4, thumbW, thumbH,
                          0, 0, thumbW, thumbH, pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        std::wstring hoverTimeStr = FormatTime(m_hoverRatio * m_durationSec);
        {
            std::wstring markerLabel = GetHoverMarkerLabel(m_hoverRatio);
            if (!markerLabel.empty())
                hoverTimeStr = markerLabel + L" (" + hoverTimeStr + L")";
        }
        RECT rcHoverText = { cardX, cardY + thumbH + 4, cardX + cardW, cardY + cardH };
        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(255, 187, 0));
        SetBkMode(hdc, TRANSPARENT);
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcHoverText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // 10. Spectrum Visualizer
    DrawSpectrumVisualizer(hdc, winWidth, winHeight);

    SelectObject(hdc, hOldFont);
}

void CUIOverlay::DrawKMPLogo(HDC hdc, const RECT& rc) {
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int size = 9;
    RECT rBox = { cx - size, cy - size, cx + size, cy + size };
    HBRUSH hBg = CreateSolidBrush(RGB(24, 20, 34));
    HPEN hVioletPen = CreatePen(PS_SOLID, 1, RGB(130, 74, 255));
    HGDIOBJ hOldB = SelectObject(hdc, hBg);
    HGDIOBJ hOldP = SelectObject(hdc, hVioletPen);
    RoundRect(hdc, rBox.left, rBox.top, rBox.right, rBox.bottom, 4, 4);

    HPEN hGlyphPen = CreatePen(PS_SOLID, 2, RGB(180, 130, 255));
    SelectObject(hdc, hGlyphPen);

    // K stem
    MoveToEx(hdc, cx - 4, cy - 5, NULL);
    LineTo(hdc, cx - 4, cy + 6);
    // K top arm
    MoveToEx(hdc, cx + 4, cy - 5, NULL);
    LineTo(hdc, cx - 3, cy);
    // K bottom leg
    MoveToEx(hdc, cx - 1, cy - 1, NULL);
    LineTo(hdc, cx + 4, cy + 6);

    SelectObject(hdc, hOldB);
    SelectObject(hdc, hOldP);
    DeleteObject(hBg);
    DeleteObject(hVioletPen);
    DeleteObject(hGlyphPen);
}

void CUIOverlay::DrawKMPOpenUrlButton(HDC hdc, const RECT& rc) {
    HBRUSH hBg = CreateSolidBrush(RGB(24, 20, 34));
    HPEN hBorder = CreatePen(PS_SOLID, 1, RGB(130, 74, 255));
    SelectObject(hdc, hBg);
    SelectObject(hdc, hBorder);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 3, 3);
    DeleteObject(hBg);
    DeleteObject(hBorder);

    SetTextColor(hdc, RGB(180, 130, 255));
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, L"URL", -1, const_cast<LPRECT>(&rc), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
}

void CUIOverlay::PaintKMPlayer(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;
    int cy = top + m_overlayHeight / 2;

    // 1. KMPlayer Signature Matte Obsidian Transport Bar Background (#0E0E10)
    RECT rcBar = { 0, top, winWidth, winHeight };
    HBRUSH hBgBrush = CreateSolidBrush(RGB(14, 14, 18));
    FillRect(hdc, &rcBar, hBgBrush);
    DeleteObject(hBgBrush);

    // 1px top line in dark metallic slate (#252528)
    HPEN hTopPen = CreatePen(PS_SOLID, 1, RGB(37, 37, 44));
    HGDIOBJ hOldPen = SelectObject(hdc, hTopPen);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    SelectObject(hdc, hOldPen);
    DeleteObject(hTopPen);

    // 2. KMPlayer Geometric Logo Badge
    RECT rcLogo = { 8, cy - 9, 26, cy + 9 };
    DrawKMPLogo(hdc, rcLogo);

    // 3. Transport Controls (Square flat with Royal Violet accents)
    // Play button
    {
        HBRUSH hBtnBg = CreateSolidBrush(RGB(24, 20, 34));
        HPEN hBtnBrd = CreatePen(PS_SOLID, 1, RGB(60, 50, 80));
        SelectObject(hdc, hBtnBg);
        SelectObject(hdc, hBtnBrd);
        RoundRect(hdc, m_rcPlayButton.left, m_rcPlayButton.top, m_rcPlayButton.right, m_rcPlayButton.bottom, 4, 4);
        DeleteObject(hBtnBg);
        DeleteObject(hBtnBrd);

        HBRUSH hGlyph = CreateSolidBrush(RGB(170, 120, 255));
        SelectObject(hdc, hGlyph);
        SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
        int bCx = (m_rcPlayButton.left + m_rcPlayButton.right) / 2;
        int bCy = (m_rcPlayButton.top + m_rcPlayButton.bottom) / 2;
        if (m_isPlaying) {
            RECT r1 = { bCx - 4, bCy - 5, bCx - 1, bCy + 5 };
            RECT r2 = { bCx + 2, bCy - 5, bCx + 5, bCy + 5 };
            FillRect(hdc, &r1, hGlyph);
            FillRect(hdc, &r2, hGlyph);
        } else {
            POINT pts[3] = { { bCx - 3, bCy - 5 }, { bCx - 3, bCy + 5 }, { bCx + 5, bCy } };
            Polygon(hdc, pts, 3);
        }
        DeleteObject(hGlyph);
    }

    // Stop button
    {
        HBRUSH hStopBg = CreateSolidBrush(RGB(24, 20, 34));
        HPEN hStopBrd = CreatePen(PS_SOLID, 1, RGB(60, 50, 80));
        SelectObject(hdc, hStopBg);
        SelectObject(hdc, hStopBrd);
        RoundRect(hdc, m_rcStopButton.left, m_rcStopButton.top, m_rcStopButton.right, m_rcStopButton.bottom, 4, 4);
        DrawStopIcon(hdc, m_rcStopButton);
        DeleteObject(hStopBg);
        DeleteObject(hStopBrd);
    }

    // Prev / Next
    DrawPrevNextIcon(hdc, m_rcPrevButton, false);
    DrawPrevNextIcon(hdc, m_rcNextButton, true);

    // 4. Time Display (Current / Duration) in Crisp Lavender Text
    HGDIOBJ hOldFont = SelectObject(hdc, m_hFont);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(225, 216, 246));
    std::wstring timeStr = FormatTime(m_currentSec) + L" / " + FormatTime(m_durationSec);
    DrawTextW(hdc, timeStr.c_str(), -1, &m_rcTimeText, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    // 5. [URL] Quick Stream Button
    DrawKMPOpenUrlButton(hdc, m_rcUrlButton);

    // 6. [3D] Mode Badge
    {
        HBRUSH h3dBg = CreateSolidBrush(RGB(24, 20, 34));
        HPEN h3dBrd = CreatePen(PS_SOLID, 1, RGB(60, 50, 80));
        SelectObject(hdc, h3dBg);
        SelectObject(hdc, h3dBrd);
        RoundRect(hdc, m_rc3DButton.left, m_rc3DButton.top, m_rc3DButton.right, m_rc3DButton.bottom, 3, 3);
        DeleteObject(h3dBg);
        DeleteObject(h3dBrd);

        SetTextColor(hdc, RGB(130, 74, 255));
        DrawTextW(hdc, L"3D", -1, &m_rc3DButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // 7. Full-bleed Electric Royal Violet Seek Bar
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = m_rcSeekBar.bottom - m_rcSeekBar.top;
    int barY = m_rcSeekBar.top;

    if (barW > 0) {
        RECT rcTrack = m_rcSeekBar;
        HBRUSH hTrackBg = CreateSolidBrush(RGB(32, 32, 38));
        HPEN hTrackBorder = CreatePen(PS_SOLID, 1, RGB(48, 48, 56));
        SelectObject(hdc, hTrackBg);
        SelectObject(hdc, hTrackBorder);
        RoundRect(hdc, rcTrack.left, rcTrack.top, rcTrack.right, rcTrack.bottom, 3, 3);
        DeleteObject(hTrackBg);
        DeleteObject(hTrackBorder);

        double ratio = 0.0;
        if (m_isScrubbing) ratio = m_scrubRatio;
        else if (m_durationSec > 0.0) ratio = m_currentSec / m_durationSec;
        ratio = (std::max)(0.0, (std::min)(1.0, ratio));

        int fillW = (int)(barW * ratio);
        if (fillW > 0) {
            RECT rcFill = { m_rcSeekBar.left, barY, m_rcSeekBar.left + fillW, barY + barH };
            HBRUSH hFill = CreateSolidBrush(RGB(130, 74, 255)); // Electric Royal Violet
            SelectObject(hdc, hFill);
            SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
            RoundRect(hdc, rcFill.left, rcFill.top, rcFill.right, rcFill.bottom, 3, 3);
            DeleteObject(hFill);
        }

        // Circular Violet Thumb
        int thumbX = m_rcSeekBar.left + fillW;
        int thumbRadius = 5;
        HBRUSH hThumbBrush = CreateSolidBrush(RGB(180, 130, 255));
        HPEN hThumbPen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        SelectObject(hdc, hThumbBrush);
        SelectObject(hdc, hThumbPen);
        Ellipse(hdc, thumbX - thumbRadius, cy - thumbRadius, thumbX + thumbRadius, cy + thumbRadius);
        DeleteObject(hThumbBrush);
        DeleteObject(hThumbPen);

        // Chapter Marker Ticks (Lavender)
        for (double cRatio : m_chapterRatios) {
            if (cRatio >= 0.0 && cRatio <= 1.0) {
                int cX = m_rcSeekBar.left + (int)(barW * cRatio);
                HPEN hChapPen = CreatePen(PS_SOLID, 1, RGB(210, 180, 255));
                SelectObject(hdc, hChapPen);
                MoveToEx(hdc, cX, barY - 2, NULL);
                LineTo(hdc, cX, barY + barH + 2);
                DeleteObject(hChapPen);
            }
        }

        // Bookmarks (Cyan)
        for (double bRatio : m_bookmarkRatios) {
            if (bRatio >= 0.0 && bRatio <= 1.0) {
                int bX = m_rcSeekBar.left + (int)(barW * bRatio);
                HPEN hBmpPen = CreatePen(PS_SOLID, 2, RGB(0, 215, 255));
                SelectObject(hdc, hBmpPen);
                MoveToEx(hdc, bX, barY - 3, NULL);
                LineTo(hdc, bX, barY + barH + 3);
                DeleteObject(hBmpPen);
            }
        }

        // A-B Loop Markers
        if (m_loopRatioA >= 0.0) {
            int aX = m_rcSeekBar.left + (int)(barW * m_loopRatioA);
            HPEN hLoopPen = CreatePen(PS_SOLID, 2, RGB(80, 220, 120));
            SelectObject(hdc, hLoopPen);
            MoveToEx(hdc, aX + 3, barY - 4, NULL); LineTo(hdc, aX, barY - 4);
            LineTo(hdc, aX, barY + barH + 4); LineTo(hdc, aX + 3, barY + barH + 4);
            DeleteObject(hLoopPen);
        }
        if (m_loopRatioB >= 0.0) {
            int bX = m_rcSeekBar.left + (int)(barW * m_loopRatioB);
            HPEN hLoopPen = CreatePen(PS_SOLID, 2, RGB(255, 80, 80));
            SelectObject(hdc, hLoopPen);
            MoveToEx(hdc, bX - 3, barY - 4, NULL); LineTo(hdc, bX, barY - 4);
            LineTo(hdc, bX, barY + barH + 4); LineTo(hdc, bX - 3, barY + barH + 4);
            DeleteObject(hLoopPen);
        }
    }

    // 8. Right side controls
    DrawSpeakerIcon(hdc, m_rcMuteButton);

    // Volume Slider
    {
        RECT rcVolTrack = m_rcVolumeSlider;
        HBRUSH hVolBg = CreateSolidBrush(RGB(32, 32, 38));
        SelectObject(hdc, hVolBg);
        SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
        RoundRect(hdc, rcVolTrack.left, rcVolTrack.top, rcVolTrack.right, rcVolTrack.bottom, 2, 2);
        DeleteObject(hVolBg);

        int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
        int fillVW = (int)(vW * (m_isMuted ? 0.0f : m_volume));
        if (fillVW > 0) {
            RECT rcVolFill = { m_rcVolumeSlider.left, m_rcVolumeSlider.top, m_rcVolumeSlider.left + fillVW, m_rcVolumeSlider.bottom };
            HBRUSH hVolFill = CreateSolidBrush(RGB(130, 74, 255));
            SelectObject(hdc, hVolFill);
            RoundRect(hdc, rcVolFill.left, rcVolFill.top, rcVolFill.right, rcVolFill.bottom, 2, 2);
            DeleteObject(hVolFill);
        }
    }

    // Speed button
    wchar_t speedBuf[16];
    swprintf_s(speedBuf, L"%.2fx", m_playbackSpeed);
    SetTextColor(hdc, RGB(200, 200, 200));
    DrawTextW(hdc, speedBuf, -1, &m_rcSpeedButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // Audio & CC buttons
    DrawTextW(hdc, L"AUD", -1, &m_rcAudioButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    DrawTextW(hdc, L"CC", -1, &m_rcSubButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // Snap button
    DrawCameraIcon(hdc, m_rcSnapButton);

    // Skin button
    SetTextColor(hdc, RGB(180, 130, 255));
    DrawTextW(hdc, L"KMP", -1, &m_rcSkinButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // Fullscreen and Popout
    if (m_showPopOut) DrawPopoutIcon(hdc, m_rcPopoutButton);
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);

    // 9. Hover Thumbnail Scrubbing Card
    if (m_isHoveringSeek && m_durationSec > 0.0) {
        int cardW = thumbW + 8;
        int cardH = thumbH + 24;
        int cardX = (std::max)(4, (std::min)(m_hoverMouseX - cardW / 2, winWidth - cardW - 4));
        int cardY = (std::max)(4, (int)m_rcSeekBar.top - cardH - 6);

        RECT rcCard = { cardX, cardY, cardX + cardW, cardY + cardH };
        HBRUSH hCardBg = CreateSolidBrush(RGB(14, 14, 20));
        HPEN hCardBorder = CreatePen(PS_SOLID, 1, RGB(130, 74, 255)); // Royal Violet border
        SelectObject(hdc, hCardBg);
        SelectObject(hdc, hCardBorder);
        RoundRect(hdc, rcCard.left, rcCard.top, rcCard.right, rcCard.bottom, 4, 4);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        if (pThumbBgra && !pThumbBgra->empty()) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, cardX + 4, cardY + 4, thumbW, thumbH,
                          0, 0, thumbW, thumbH, pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        std::wstring hoverTimeStr = FormatTime(m_hoverRatio * m_durationSec);
        {
            std::wstring markerLabel = GetHoverMarkerLabel(m_hoverRatio);
            if (!markerLabel.empty())
                hoverTimeStr = markerLabel + L" (" + hoverTimeStr + L")";
        }
        RECT rcHoverText = { cardX, cardY + thumbH + 4, cardX + cardW, cardY + cardH };
        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(180, 130, 255));
        SetBkMode(hdc, TRANSPARENT);
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcHoverText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // 10. Spectrum Visualizer
    DrawSpectrumVisualizer(hdc, winWidth, winHeight);

    SelectObject(hdc, hOldFont);
}

void CUIOverlay::DrawWinampLogo(HDC hdc, const RECT& rc) {
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;

    // Iconic Lightning Bolt polygon
    POINT pts[7] = {
        { cx - 1, cy - 8 },
        { cx + 5, cy - 8 },
        { cx - 1, cy - 1 },
        { cx + 4, cy - 1 },
        { cx - 5, cy + 8 },
        { cx - 1, cy + 1 },
        { cx - 5, cy + 1 }
    };

    HBRUSH hBolt = CreateSolidBrush(RGB(0, 255, 64)); // Fluorescent Matrix Green
    HPEN hNullPen = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ oldBrush = SelectObject(hdc, hBolt);
    HGDIOBJ oldPen = SelectObject(hdc, hNullPen);
    Polygon(hdc, pts, 7);
    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);
    DeleteObject(hBolt);
}

void CUIOverlay::DrawVlcCone(HDC hdc, const RECT& rc) {
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;

    // Base pedestal
    RECT rcBase = { cx - 7, cy + 6, cx + 7, cy + 9 };
    HBRUSH hBaseB = CreateSolidBrush(RGB(200, 90, 0));
    FillRect(hdc, &rcBase, hBaseB);
    DeleteObject(hBaseB);

    // Cone body (orange)
    POINT conePts[3] = {
        { cx, cy - 8 },
        { cx - 6, cy + 6 },
        { cx + 6, cy + 6 }
    };
    HBRUSH hConeB = CreateSolidBrush(RGB(255, 136, 0)); // Safety Orange
    HPEN hNullPen = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ oldB = SelectObject(hdc, hConeB);
    HGDIOBJ oldP = SelectObject(hdc, hNullPen);
    Polygon(hdc, conePts, 3);

    // White reflective band across cone
    POINT bandPts[4] = {
        { cx - 3, cy - 1 },
        { cx + 3, cy - 1 },
        { cx + 4, cy + 2 },
        { cx - 4, cy + 2 }
    };
    HBRUSH hBandB = CreateSolidBrush(RGB(245, 245, 245));
    SelectObject(hdc, hBandB);
    Polygon(hdc, bandPts, 4);

    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hConeB);
    DeleteObject(hBandB);
}

void CUIOverlay::PaintWinamp(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;

    // 1. Classic Dark Zinc & Textured Chassis
    RECT rcBar = { 0, top, winWidth, winHeight };
    HBRUSH hBg = CreateSolidBrush(RGB(36, 38, 44));
    FillRect(hdc, &rcBar, hBg);
    DeleteObject(hBg);

    // Metallic top bevel line
    HPEN hTopEdge = CreatePen(PS_SOLID, 1, RGB(75, 80, 92));
    HPEN hBotEdge = CreatePen(PS_SOLID, 1, RGB(18, 20, 24));
    SelectObject(hdc, hTopEdge);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    SelectObject(hdc, hBotEdge);
    MoveToEx(hdc, 0, top + 1, NULL);
    LineTo(hdc, winWidth, top + 1);
    DeleteObject(hTopEdge);
    DeleteObject(hBotEdge);

    // 2. Winamp Lightning Bolt Emblem
    RECT rcLogo = { 8, top + (m_overlayHeight - 20) / 2, 28, top + (m_overlayHeight + 20) / 2 };
    DrawWinampLogo(hdc, rcLogo);

    // 3. 3D Beveled Buttons Helper Lambda
    auto DrawWinampButton = [&](const RECT& rc, bool isDown) {
        HBRUSH hBtnBg = CreateSolidBrush(RGB(48, 52, 60));
        FillRect(hdc, &rc, hBtnBg);
        DeleteObject(hBtnBg);

        HPEN hHigh = CreatePen(PS_SOLID, 1, isDown ? RGB(20, 22, 26) : RGB(85, 92, 105));
        HPEN hDark = CreatePen(PS_SOLID, 1, isDown ? RGB(85, 92, 105) : RGB(20, 22, 26));

        SelectObject(hdc, hHigh);
        MoveToEx(hdc, rc.left, rc.bottom - 1, NULL);
        LineTo(hdc, rc.left, rc.top);
        LineTo(hdc, rc.right - 1, rc.top);

        SelectObject(hdc, hDark);
        LineTo(hdc, rc.right - 1, rc.bottom - 1);
        LineTo(hdc, rc.left, rc.bottom - 1);

        DeleteObject(hHigh);
        DeleteObject(hDark);
    };

    DrawWinampButton(m_rcPlayButton, m_isPlaying);
    DrawWinampButton(m_rcStopButton, false);
    DrawWinampButton(m_rcPrevButton, false);
    DrawWinampButton(m_rcNextButton, false);

    DrawPlayPauseIcon(hdc, m_rcPlayButton);
    DrawStopIcon(hdc, m_rcStopButton);
    DrawPrevNextIcon(hdc, m_rcPrevButton, false);
    DrawPrevNextIcon(hdc, m_rcNextButton, true);

    // 4. Matrix LED Fluorescent Green Time Display
    RECT rcTimeBox = { m_rcTimeText.left, top + (m_overlayHeight - 22) / 2, m_rcTimeText.right, top + (m_overlayHeight + 22) / 2 };
    HBRUSH hLedBg = CreateSolidBrush(RGB(10, 14, 12));
    HPEN hLedBorder = CreatePen(PS_SOLID, 1, RGB(24, 34, 28));
    SelectObject(hdc, hLedBg);
    SelectObject(hdc, hLedBorder);
    Rectangle(hdc, rcTimeBox.left, rcTimeBox.top, rcTimeBox.right, rcTimeBox.bottom);
    DeleteObject(hLedBg);
    DeleteObject(hLedBorder);

    std::wstring timeStr = FormatTime(m_currentSec) + L" / " + FormatTime(m_durationSec);
    HGDIOBJ hOldFont = SelectObject(hdc, m_hFont);
    SetTextColor(hdc, RGB(0, 255, 64)); // Fluorescent Matrix Green
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, timeStr.c_str(), -1, &rcTimeBox, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // 5. Classic Winamp Seek Bar
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = 8;
    int barY = (m_rcSeekBar.top + m_rcSeekBar.bottom - barH) / 2;
    RECT rcTrack = { m_rcSeekBar.left, barY, m_rcSeekBar.right, barY + barH };

    HBRUSH hTrackBg = CreateSolidBrush(RGB(16, 18, 22));
    HPEN hTrackPen = CreatePen(PS_SOLID, 1, RGB(28, 32, 38));
    SelectObject(hdc, hTrackBg);
    SelectObject(hdc, hTrackPen);
    Rectangle(hdc, rcTrack.left, rcTrack.top, rcTrack.right, rcTrack.bottom);
    DeleteObject(hTrackBg);
    DeleteObject(hTrackPen);

    double ratio = (m_durationSec > 0.0) ? max(0.0, min(1.0, m_currentSec / m_durationSec)) : 0.0;
    int fillW = (int)(barW * ratio);
    if (fillW > 0) {
        RECT rcFill = { m_rcSeekBar.left + 1, barY + 1, m_rcSeekBar.left + fillW, barY + barH - 1 };
        HBRUSH hFillB = CreateSolidBrush(RGB(0, 220, 64));
        FillRect(hdc, &rcFill, hFillB);
        DeleteObject(hFillB);
    }

    // Winamp metallic ribbed thumb
    int thumbX = m_rcSeekBar.left + fillW;
    int thumbY = barY + barH / 2;
    RECT rcThumb = { thumbX - 5, thumbY - 8, thumbX + 5, thumbY + 8 };
    DrawWinampButton(rcThumb, false);

    // 6. Winamp Volume Slider (Ribbed horizontal slider)
    int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
    int vH = 6;
    int vY = (m_rcVolumeSlider.top + m_rcVolumeSlider.bottom - vH) / 2;
    RECT rcVTrack = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.right, vY + vH };
    HBRUSH hVB = CreateSolidBrush(RGB(16, 18, 22));
    FillRect(hdc, &rcVTrack, hVB);
    DeleteObject(hVB);

    float effectiveVol = m_isMuted ? 0.0f : m_volume;
    int vFillW = (int)(vW * effectiveVol);
    if (vFillW > 0) {
        RECT rcVFill = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.left + vFillW, vY + vH };
        HBRUSH hVFill = CreateSolidBrush(RGB(0, 200, 64));
        FillRect(hdc, &rcVFill, hVFill);
        DeleteObject(hVFill);
    }

    // 7. Right Badges: Skin, Audio, CC, Snap, Mute, Fullscreen
    DrawSpeakerIcon(hdc, m_rcMuteButton);
    if (m_showPopOut) DrawPopoutIcon(hdc, m_rcPopoutButton);
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);
    DrawCameraIcon(hdc, m_rcSnapButton);

    auto DrawWinampBadge = [&](const RECT& rc, const wchar_t* txt, COLORREF color) {
        HBRUSH hB = CreateSolidBrush(RGB(24, 26, 32));
        HPEN hP = CreatePen(PS_SOLID, 1, RGB(55, 60, 72));
        SelectObject(hdc, hB);
        SelectObject(hdc, hP);
        RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 2, 2);
        DeleteObject(hB);
        DeleteObject(hP);
        SetTextColor(hdc, color);
        DrawTextW(hdc, txt, -1, (LPRECT)&rc, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    };

    DrawWinampBadge(m_rcSkinButton, L"AMP", RGB(0, 255, 64));
    DrawWinampBadge(m_rcAudioButton, L"AUD", RGB(200, 205, 215));
    DrawWinampBadge(m_rcSubButton, L"CC", RGB(200, 205, 215));

    wchar_t spdBuf[16];
    swprintf_s(spdBuf, L"%.2fx", m_playbackSpeed);
    DrawWinampBadge(m_rcSpeedButton, spdBuf, RGB(0, 255, 64));

    // 8. Hover Thumbnail Card
    if (m_isHoveringSeek && m_durationSec > 0.0) {
        int cardW = thumbW + 8;
        int cardH = thumbH + 24;
        int cardX = (std::max)(4, (std::min)(m_hoverMouseX - cardW / 2, winWidth - cardW - 4));
        int cardY = (std::max)(4, (int)m_rcSeekBar.top - cardH - 6);

        RECT rcCard = { cardX, cardY, cardX + cardW, cardY + cardH };
        HBRUSH hCardBg = CreateSolidBrush(RGB(20, 22, 26));
        HPEN hCardBorder = CreatePen(PS_SOLID, 1, RGB(0, 255, 64));
        SelectObject(hdc, hCardBg);
        SelectObject(hdc, hCardBorder);
        RoundRect(hdc, rcCard.left, rcCard.top, rcCard.right, rcCard.bottom, 4, 4);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        if (pThumbBgra && !pThumbBgra->empty()) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, cardX + 4, cardY + 4, thumbW, thumbH,
                          0, 0, thumbW, thumbH, pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        std::wstring hoverTimeStr = FormatTime(m_hoverRatio * m_durationSec);
        {
            std::wstring markerLabel = GetHoverMarkerLabel(m_hoverRatio);
            if (!markerLabel.empty())
                hoverTimeStr = markerLabel + L" (" + hoverTimeStr + L")";
        }
        RECT rcHoverText = { cardX, cardY + thumbH + 4, cardX + cardW, cardY + cardH };
        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(0, 255, 64));
        SetBkMode(hdc, TRANSPARENT);
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcHoverText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    DrawSpectrumVisualizer(hdc, winWidth, winHeight);
    SelectObject(hdc, hOldFont);
}

void CUIOverlay::PaintVLC(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;

    // 1. Sleek Minimalist Slate Background
    RECT rcBar = { 0, top, winWidth, winHeight };
    HBRUSH hBg = CreateSolidBrush(RGB(48, 52, 58));
    FillRect(hdc, &rcBar, hBg);
    DeleteObject(hBg);

    HPEN hTopEdge = CreatePen(PS_SOLID, 1, RGB(65, 70, 78));
    SelectObject(hdc, hTopEdge);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    DeleteObject(hTopEdge);

    // 2. VLC Cone Icon
    RECT rcCone = { 8, top + (m_overlayHeight - 20) / 2, 28, top + (m_overlayHeight + 20) / 2 };
    DrawVlcCone(hdc, rcCone);

    // 3. Playback Controls in Crisp White
    DrawPlayPauseIcon(hdc, m_rcPlayButton);
    DrawStopIcon(hdc, m_rcStopButton);
    DrawPrevNextIcon(hdc, m_rcPrevButton, false);
    DrawPrevNextIcon(hdc, m_rcNextButton, true);

    // 4. Time Text
    HGDIOBJ hOldFont = SelectObject(hdc, m_hFont);
    SetTextColor(hdc, RGB(235, 235, 235));
    SetBkMode(hdc, TRANSPARENT);
    std::wstring timeStr = FormatTime(m_currentSec) + L" / " + FormatTime(m_durationSec);
    DrawTextW(hdc, timeStr.c_str(), -1, &m_rcTimeText, DT_SINGLELINE | DT_VCENTER | DT_LEFT);

    // 5. Signature VLC Safety Orange Seek Bar
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = 5;
    int barY = (m_rcSeekBar.top + m_rcSeekBar.bottom - barH) / 2;
    RECT rcTrack = { m_rcSeekBar.left, barY, m_rcSeekBar.right, barY + barH };

    HBRUSH hTrackBg = CreateSolidBrush(RGB(28, 30, 34));
    FillRect(hdc, &rcTrack, hTrackBg);
    DeleteObject(hTrackBg);

    double ratio = (m_durationSec > 0.0) ? max(0.0, min(1.0, m_currentSec / m_durationSec)) : 0.0;
    int fillW = (int)(barW * ratio);
    if (fillW > 0) {
        RECT rcFill = { m_rcSeekBar.left, barY, m_rcSeekBar.left + fillW, barY + barH };
        HBRUSH hFillB = CreateSolidBrush(RGB(255, 136, 0)); // VLC Safety Orange
        FillRect(hdc, &rcFill, hFillB);
        DeleteObject(hFillB);
    }

    // Safety orange thumb
    int thumbX = m_rcSeekBar.left + fillW;
    int thumbY = barY + barH / 2;
    HBRUSH hThumbB = CreateSolidBrush(RGB(255, 160, 40));
    HPEN hThumbP = CreatePen(PS_SOLID, 1, RGB(255, 110, 0));
    SelectObject(hdc, hThumbB);
    SelectObject(hdc, hThumbP);
    Ellipse(hdc, thumbX - 5, thumbY - 5, thumbX + 5, thumbY + 5);
    DeleteObject(hThumbB);
    DeleteObject(hThumbP);

    // 6. Volume Slider (Safety Orange accent)
    int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
    int vH = 4;
    int vY = (m_rcVolumeSlider.top + m_rcVolumeSlider.bottom - vH) / 2;
    RECT rcVTrack = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.right, vY + vH };
    HBRUSH hVB = CreateSolidBrush(RGB(28, 30, 34));
    FillRect(hdc, &rcVTrack, hVB);
    DeleteObject(hVB);

    float effectiveVol = m_isMuted ? 0.0f : m_volume;
    int vFillW = (int)(vW * effectiveVol);
    if (vFillW > 0) {
        RECT rcVFill = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.left + vFillW, vY + vH };
        HBRUSH hVFill = CreateSolidBrush(RGB(255, 136, 0));
        FillRect(hdc, &rcVFill, hVFill);
        DeleteObject(hVFill);
    }

    // 7. Right Badges & Controls
    DrawSpeakerIcon(hdc, m_rcMuteButton);
    if (m_showPopOut) DrawPopoutIcon(hdc, m_rcPopoutButton);
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);
    DrawCameraIcon(hdc, m_rcSnapButton);

    auto DrawVlcBadge = [&](const RECT& rc, const wchar_t* txt, COLORREF color) {
        HBRUSH hB = CreateSolidBrush(RGB(36, 39, 44));
        HPEN hP = CreatePen(PS_SOLID, 1, RGB(60, 65, 74));
        SelectObject(hdc, hB);
        SelectObject(hdc, hP);
        RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 4, 4);
        DeleteObject(hB);
        DeleteObject(hP);
        SetTextColor(hdc, color);
        DrawTextW(hdc, txt, -1, (LPRECT)&rc, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    };

    DrawVlcBadge(m_rcSkinButton, L"VLC", RGB(255, 136, 0));
    DrawVlcBadge(m_rcAudioButton, L"AUD", RGB(220, 225, 230));
    DrawVlcBadge(m_rcSubButton, L"CC", RGB(220, 225, 230));

    wchar_t spdBuf[16];
    swprintf_s(spdBuf, L"%.2fx", m_playbackSpeed);
    DrawVlcBadge(m_rcSpeedButton, spdBuf, RGB(255, 136, 0));

    // 8. Hover Thumbnail Card
    if (m_isHoveringSeek && m_durationSec > 0.0) {
        int cardW = thumbW + 8;
        int cardH = thumbH + 24;
        int cardX = (std::max)(4, (std::min)(m_hoverMouseX - cardW / 2, winWidth - cardW - 4));
        int cardY = (std::max)(4, (int)m_rcSeekBar.top - cardH - 6);

        RECT rcCard = { cardX, cardY, cardX + cardW, cardY + cardH };
        HBRUSH hCardBg = CreateSolidBrush(RGB(28, 30, 34));
        HPEN hCardBorder = CreatePen(PS_SOLID, 1, RGB(255, 136, 0));
        SelectObject(hdc, hCardBg);
        SelectObject(hdc, hCardBorder);
        RoundRect(hdc, rcCard.left, rcCard.top, rcCard.right, rcCard.bottom, 4, 4);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        if (pThumbBgra && !pThumbBgra->empty()) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, cardX + 4, cardY + 4, thumbW, thumbH,
                          0, 0, thumbW, thumbH, pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        std::wstring hoverTimeStr = FormatTime(m_hoverRatio * m_durationSec);
        {
            std::wstring markerLabel = GetHoverMarkerLabel(m_hoverRatio);
            if (!markerLabel.empty())
                hoverTimeStr = markerLabel + L" (" + hoverTimeStr + L")";
        }
        RECT rcHoverText = { cardX, cardY + thumbH + 4, cardX + cardW, cardY + cardH };
        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(255, 136, 0));
        SetBkMode(hdc, TRANSPARENT);
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcHoverText, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    DrawSpectrumVisualizer(hdc, winWidth, winHeight);
    SelectObject(hdc, hOldFont);
}


void CUIOverlay::DrawQuickTimeLogo(HDC hdc, const RECT& rc) {
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int r = 12;

    // Metallic Outer Ring
    HBRUSH hRing = CreateSolidBrush(RGB(180, 185, 195));
    HPEN hBorder = CreatePen(PS_SOLID, 1, RGB(110, 115, 125));
    HGDIOBJ oldB = SelectObject(hdc, hRing);
    HGDIOBJ oldP = SelectObject(hdc, hBorder);
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);

    // Inner Cobalt Blue Disc
    HBRUSH hBlue = CreateSolidBrush(RGB(20, 120, 240));
    SelectObject(hdc, hBlue);
    Ellipse(hdc, cx - r + 3, cy - r + 3, cx + r - 3, cy + r - 3);
    DeleteObject(hBlue);

    // White Q Center Hole
    HBRUSH hWhiteHole = CreateSolidBrush(RGB(180, 185, 195));
    SelectObject(hdc, hWhiteHole);
    Ellipse(hdc, cx - 3, cy - 4, cx + 3, cy + 2);
    DeleteObject(hWhiteHole);

    // White Q Tail
    HPEN hTail = CreatePen(PS_SOLID, 3, RGB(255, 255, 255));
    SelectObject(hdc, hTail);
    MoveToEx(hdc, cx + 1, cy + 2, NULL);
    LineTo(hdc, cx + 7, cy + 8);
    DeleteObject(hTail);

    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hRing);
    DeleteObject(hBorder);
}

void CUIOverlay::DrawQuickTimePlayButton(HDC hdc, const RECT& rc) {
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int r = 13;

    // Chrome play button circle
    HBRUSH hBtn = CreateSolidBrush(RGB(230, 235, 242));
    HPEN hBrd = CreatePen(PS_SOLID, 1, RGB(120, 125, 135));
    HGDIOBJ oldB = SelectObject(hdc, hBtn);
    HGDIOBJ oldP = SelectObject(hdc, hBrd);
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    DeleteObject(hBtn);
    DeleteObject(hBrd);

    // Cobalt Blue Icon
    HBRUSH hBlue = CreateSolidBrush(RGB(20, 120, 240));
    HPEN hNone = CreatePen(PS_NULL, 0, RGB(0, 0, 0));
    SelectObject(hdc, hBlue);
    SelectObject(hdc, hNone);

    if (m_isPlaying) {
        // Pause bars
        Rectangle(hdc, cx - 5, cy - 6, cx - 1, cy + 6);
        Rectangle(hdc, cx + 2, cy - 6, cx + 6, cy + 6);
    } else {
        // Play triangle
        POINT pts[3] = { { cx - 4, cy - 6 }, { cx + 7, cy }, { cx - 4, cy + 6 } };
        Polygon(hdc, pts, 3);
    }

    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hBlue);
    DeleteObject(hNone);
}

void CUIOverlay::PaintQuickTime(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;

    // 1. Apple QuickTime 7 Brushed Aluminum Metallic Background
    for (int y = top; y < winHeight; y++) {
        float t = (float)(y - top) / (float)m_overlayHeight;
        int r = (int)(215 - t * 40);
        int g = (int)(220 - t * 40);
        int b = (int)(228 - t * 38);
        HPEN hLinePen = CreatePen(PS_SOLID, 1, RGB(r, g, b));
        HGDIOBJ oldP = SelectObject(hdc, hLinePen);
        MoveToEx(hdc, 0, y, NULL);
        LineTo(hdc, winWidth, y);
        SelectObject(hdc, oldP);
        DeleteObject(hLinePen);
    }

    // Top chrome highlight
    HPEN hTopPen = CreatePen(PS_SOLID, 1, RGB(250, 252, 255));
    HGDIOBJ oldP = SelectObject(hdc, hTopPen);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    // Bottom dark bevel
    HPEN hBotPen = CreatePen(PS_SOLID, 1, RGB(105, 110, 120));
    SelectObject(hdc, hBotPen);
    MoveToEx(hdc, 0, winHeight - 1, NULL);
    LineTo(hdc, winWidth, winHeight - 1);
    SelectObject(hdc, oldP);
    DeleteObject(hTopPen);
    DeleteObject(hBotPen);

    // 2. QuickTime Iconic 'Q' Emblem (Left side)
    RECT rcLogo = { 10, top + (m_overlayHeight - 28) / 2, 38, top + (m_overlayHeight + 28) / 2 };
    DrawQuickTimeLogo(hdc, rcLogo);

    // 3. QuickTime Dark LCD Timecode Box
    HBRUSH hLcdBg = CreateSolidBrush(RGB(18, 20, 24));
    HPEN hLcdBorder = CreatePen(PS_SOLID, 1, RGB(120, 125, 135));
    SelectObject(hdc, hLcdBg);
    SelectObject(hdc, hLcdBorder);
    RoundRect(hdc, m_rcTimeText.left, m_rcTimeText.top, m_rcTimeText.right, m_rcTimeText.bottom, 6, 6);
    DeleteObject(hLcdBg);
    DeleteObject(hLcdBorder);

    // Format QuickTime timecode: 00:01:23:14 (Hours:Mins:Secs:Frame)
    int totalSec = (int)m_currentSec;
    int hrs = totalSec / 3600;
    int mins = (totalSec % 3600) / 60;
    int secs = totalSec % 60;
    int frames = (int)((m_currentSec - totalSec) * 24.0);
    wchar_t tcBuf[32];
    swprintf_s(tcBuf, L"%02d:%02d:%02d:%02d", hrs, mins, secs, frames);

    HGDIOBJ hOldFont = SelectObject(hdc, m_hFont);
    SetTextColor(hdc, RGB(0, 220, 255)); // QuickTime Electric Cyan
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, tcBuf, -1, &m_rcTimeText, DT_SINGLELINE | DT_VCENTER | DT_CENTER);

    // 4. Center Pill Transport Cluster
    int cx = winWidth / 2;
    int cy = top + m_overlayHeight / 2;
    RECT rcPill = { cx - 58, cy - 16, cx + 58, cy + 16 };
    HBRUSH hPillBg = CreateSolidBrush(RGB(190, 196, 206));
    HPEN hPillBorder = CreatePen(PS_SOLID, 1, RGB(140, 145, 155));
    SelectObject(hdc, hPillBg);
    SelectObject(hdc, hPillBorder);
    RoundRect(hdc, rcPill.left, rcPill.top, rcPill.right, rcPill.bottom, 16, 16);
    DeleteObject(hPillBg);
    DeleteObject(hPillBorder);

    DrawQuickTimePlayButton(hdc, m_rcPlayButton);
    DrawPrevNextIcon(hdc, m_rcPrevButton, false);
    DrawPrevNextIcon(hdc, m_rcNextButton, true);

    // 5. Scrubber Bar (Cobalt Blue Fill & In/Out Handles)
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = 6;
    int barY = (m_rcSeekBar.top + m_rcSeekBar.bottom - barH) / 2;
    RECT rcTrack = { m_rcSeekBar.left, barY, m_rcSeekBar.right, barY + barH };

    HBRUSH hTrackBg = CreateSolidBrush(RGB(130, 136, 146));
    HPEN hTrackBrd = CreatePen(PS_SOLID, 1, RGB(100, 105, 115));
    SelectObject(hdc, hTrackBg);
    SelectObject(hdc, hTrackBrd);
    RoundRect(hdc, rcTrack.left, rcTrack.top, rcTrack.right, rcTrack.bottom, 4, 4);
    DeleteObject(hTrackBg);
    DeleteObject(hTrackBrd);

    // Draw In-Out selection if loop A or loop B set
    if (m_loopRatioA >= 0.0 && m_loopRatioB > m_loopRatioA) {
        int inX = m_rcSeekBar.left + (int)(barW * m_loopRatioA);
        int outX = m_rcSeekBar.left + (int)(barW * m_loopRatioB);
        RECT rcSel = { inX, barY - 1, outX, barY + barH + 1 };
        HBRUSH hSelB = CreateSolidBrush(RGB(40, 70, 120));
        FillRect(hdc, &rcSel, hSelB);
        DeleteObject(hSelB);
    }

    double ratio = (m_durationSec > 0.0) ? (std::max)(0.0, (std::min)(1.0, m_currentSec / m_durationSec)) : 0.0;
    int fillW = (int)(barW * ratio);
    if (fillW > 0) {
        RECT rcFill = { m_rcSeekBar.left, barY, m_rcSeekBar.left + fillW, barY + barH };
        HBRUSH hFillB = CreateSolidBrush(RGB(30, 130, 240)); // QuickTime Cobalt Blue
        FillRect(hdc, &rcFill, hFillB);
        DeleteObject(hFillB);
    }

    // Cylindrical Chrome Thumb Slider
    int thumbX = m_rcSeekBar.left + fillW;
    int thumbY = barY + barH / 2;
    RECT rcThumb = { thumbX - 5, thumbY - 7, thumbX + 5, thumbY + 7 };
    HBRUSH hThumbB = CreateSolidBrush(RGB(240, 243, 248));
    HPEN hThumbP = CreatePen(PS_SOLID, 1, RGB(100, 105, 115));
    SelectObject(hdc, hThumbB);
    SelectObject(hdc, hThumbP);
    RoundRect(hdc, rcThumb.left, rcThumb.top, rcThumb.right, rcThumb.bottom, 4, 4);
    // Vertical grip grooves
    MoveToEx(hdc, thumbX - 1, rcThumb.top + 3, NULL); LineTo(hdc, thumbX - 1, rcThumb.bottom - 3);
    MoveToEx(hdc, thumbX + 1, rcThumb.top + 3, NULL); LineTo(hdc, thumbX + 1, rcThumb.bottom - 3);
    DeleteObject(hThumbB);
    DeleteObject(hThumbP);

    // 6. Volume Slider
    int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
    int vH = 5;
    int vY = (m_rcVolumeSlider.top + m_rcVolumeSlider.bottom - vH) / 2;
    RECT rcVTrack = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.right, vY + vH };
    HBRUSH hVB = CreateSolidBrush(RGB(130, 136, 146));
    FillRect(hdc, &rcVTrack, hVB);
    DeleteObject(hVB);

    int vFill = (int)(vW * (std::max)(0.0f, (std::min)(1.0f, m_volume)));
    if (vFill > 0) {
        RECT rcVFill = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.left + vFill, vY + vH };
        HBRUSH hVFB = CreateSolidBrush(RGB(30, 130, 240));
        FillRect(hdc, &rcVFill, hVFB);
        DeleteObject(hVFB);
    }

    int vThumbX = m_rcVolumeSlider.left + vFill;
    RECT rcVThumb = { vThumbX - 4, vY - 5, vThumbX + 4, vY + vH + 5 };
    HBRUSH hVT = CreateSolidBrush(RGB(235, 238, 244));
    HPEN hVP = CreatePen(PS_SOLID, 1, RGB(100, 105, 115));
    SelectObject(hdc, hVT);
    SelectObject(hdc, hVP);
    RoundRect(hdc, rcVThumb.left, rcVThumb.top, rcVThumb.right, rcVThumb.bottom, 3, 3);
    DeleteObject(hVT);
    DeleteObject(hVP);

    // 7. Right Controls
    DrawStopIcon(hdc, m_rcStopButton);
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);
    DrawPopoutIcon(hdc, m_rcPopoutButton);

    SelectObject(hdc, hOldFont);
}

void CUIOverlay::DrawSonyAlbumLogo(HDC hdc, const RECT& rc) {
    // Sony Xperia Album Logo: Obsidian square badge with stylized multi-color shutter petals
    HBRUSH hBadge = CreateSolidBrush(RGB(22, 25, 30));
    HPEN hBorder = CreatePen(PS_SOLID, 1, RGB(45, 52, 64));
    HGDIOBJ oldB = SelectObject(hdc, hBadge);
    HGDIOBJ oldP = SelectObject(hdc, hBorder);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 6, 6);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hBadge);
    DeleteObject(hBorder);

    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int r = (std::min)(rc.right - rc.left, rc.bottom - rc.top) / 2 - 3;

    // Sony Xperia Album Four Color Shutter Quadrants (Amber, Coral, Magenta, Purple)
    COLORREF quadColors[4] = {
        RGB(255, 175, 20), // Top-Right: Warm Amber
        RGB(245, 75, 45),  // Bottom-Right: Sunset Coral
        RGB(215, 35, 130), // Bottom-Left: Vivid Magenta
        RGB(115, 45, 185)  // Top-Left: Xperia Purple
    };

    HPEN hNullPen = (HPEN)GetStockObject(NULL_PEN);
    HGDIOBJ oldP2 = SelectObject(hdc, hNullPen);

    // Quadrant 0: Top-Right (0 to 90 deg)
    HBRUSH hQ0 = CreateSolidBrush(quadColors[0]);
    HGDIOBJ oldB2 = SelectObject(hdc, hQ0);
    Pie(hdc, cx - r, cy - r, cx + r, cy + r, cx + r, cy, cx, cy - r);

    // Quadrant 1: Bottom-Right (90 to 180 deg)
    HBRUSH hQ1 = CreateSolidBrush(quadColors[1]);
    SelectObject(hdc, hQ1);
    Pie(hdc, cx - r, cy - r, cx + r, cy + r, cx, cy + r, cx + r, cy);

    // Quadrant 2: Bottom-Left (180 to 270 deg)
    HBRUSH hQ2 = CreateSolidBrush(quadColors[2]);
    SelectObject(hdc, hQ2);
    Pie(hdc, cx - r, cy - r, cx + r, cy + r, cx - r, cy, cx, cy + r);

    // Quadrant 3: Top-Left (270 to 360 deg)
    HBRUSH hQ3 = CreateSolidBrush(quadColors[3]);
    SelectObject(hdc, hQ3);
    Pie(hdc, cx - r, cy - r, cx + r, cy + r, cx, cy - r, cx - r, cy);

    // Center circular aperture cutout
    int innerR = r / 2;
    HBRUSH hCenter = CreateSolidBrush(RGB(22, 25, 30));
    SelectObject(hdc, hCenter);
    Ellipse(hdc, cx - innerR, cy - innerR, cx + innerR, cy + innerR);

    // Clean up
    SelectObject(hdc, oldB2);
    SelectObject(hdc, oldP2);
    DeleteObject(hQ0);
    DeleteObject(hQ1);
    DeleteObject(hQ2);
    DeleteObject(hQ3);
    DeleteObject(hCenter);
}

void CUIOverlay::DrawSonyPlayButton(HDC hdc, const RECT& rc) {
    // Sony Xperia Album Floating Action Play Button (album_carusell_play_button.png)
    // Vibrant Sony Electric Teal / Cyan disc with subtle drop shadow
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int r = (std::min)(rc.right - rc.left, rc.bottom - rc.top) / 2;

    // Drop shadow
    HBRUSH hShadow = CreateSolidBrush(RGB(8, 10, 14));
    HGDIOBJ oldB = SelectObject(hdc, hShadow);
    HGDIOBJ oldP = SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
    Ellipse(hdc, cx - r + 1, cy - r + 2, cx + r + 1, cy + r + 2);

    // Floating disc: Sony Electric Teal RGB(0, 175, 195)
    HBRUSH hDisc = CreateSolidBrush(RGB(0, 175, 195));
    HPEN hRing = CreatePen(PS_SOLID, 1, RGB(0, 220, 240));
    SelectObject(hdc, hDisc);
    SelectObject(hdc, hRing);
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    DeleteObject(hRing);

    // Crisp White Play/Pause symbol
    HBRUSH hWhite = CreateSolidBrush(RGB(255, 255, 255));
    SelectObject(hdc, hWhite);
    SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));

    if (m_isPlaying) {
        int barW = 3;
        int barH = 12;
        RECT r1 = { cx - 5, cy - barH/2, cx - 5 + barW, cy + barH/2 };
        RECT r2 = { cx + 2, cy - barH/2, cx + 2 + barW, cy + barH/2 };
        FillRect(hdc, &r1, hWhite);
        FillRect(hdc, &r2, hWhite);
    } else {
        POINT pts[3] = {
            { cx - 4, cy - 6 },
            { cx - 4, cy + 6 },
            { cx + 6, cy }
        };
        Polygon(hdc, pts, 3);
    }

    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hShadow);
    DeleteObject(hDisc);
    DeleteObject(hWhite);
}

void CUIOverlay::DrawBraviaBadge(HDC hdc, const RECT& rc) {
    // Sony Mobile BRAVIA Engine status badge pill
    bool isEngine1 = (m_braviaEngineMode.find(L"BRAVIA Engine (") != std::wstring::npos ||
                      m_braviaEngineMode.find(L"BRAVIA Engine 1") != std::wstring::npos ||
                      m_braviaEngineMode == L"Sony Mobile BRAVIA Engine (Live Colour + S-Curve)");
    bool isEngine2 = (m_braviaEngineMode.find(L"BRAVIA Engine 2") != std::wstring::npos);
    bool isXReality = (m_braviaEngineMode.find(L"X-Reality") != std::wstring::npos);

    COLORREF bgClr, borderClr, textClr;
    std::wstring label;

    if (isXReality) {
        bgClr = RGB(24, 12, 36);
        borderClr = RGB(170, 90, 255);
        textClr = RGB(225, 175, 255);
        label = L"X-REALITY";
    } else if (isEngine2) {
        bgClr = RGB(28, 22, 10);
        borderClr = RGB(255, 190, 40);
        textClr = RGB(255, 215, 70);
        label = L"BRAVIA 2";
    } else if (isEngine1) {
        bgClr = RGB(10, 26, 34);
        borderClr = RGB(0, 210, 230);
        textClr = RGB(0, 235, 255);
        label = L"BRAVIA 1";
    } else {
        bgClr = RGB(20, 22, 28);
        borderClr = RGB(55, 60, 72);
        textClr = RGB(125, 130, 142);
        label = L"BRAVIA OFF";
    }

    HBRUSH hBg = CreateSolidBrush(bgClr);
    HPEN hBrd = CreatePen(PS_SOLID, 1, borderClr);
    HGDIOBJ oldB = SelectObject(hdc, hBg);
    HGDIOBJ oldP = SelectObject(hdc, hBrd);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 4, 4);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(hBg);
    DeleteObject(hBrd);

    HGDIOBJ oldFont = SelectObject(hdc, m_hThumbFont);
    SetTextColor(hdc, textClr);
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, label.c_str(), -1, (LPRECT)&rc, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    SelectObject(hdc, oldFont);
}

void CUIOverlay::PaintSonyXperia(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;
    int cy = top + m_overlayHeight / 2;

    // 1. Sony Xperia Album Obsidian Slate Gradient Background
    RECT rcBar = { 0, top, winWidth, winHeight };
    TRIVERTEX vertex[2];
    vertex[0].x     = 0;
    vertex[0].y     = top;
    vertex[0].Red   = 0x0e00; // Deep Obsidian #0e1014
    vertex[0].Green = 0x1000;
    vertex[0].Blue  = 0x1400;
    vertex[0].Alpha = 0x0000;

    vertex[1].x     = winWidth;
    vertex[1].y     = winHeight;
    vertex[1].Red   = 0x1800; // Slate Charcoal #181c22
    vertex[1].Green = 0x1c00;
    vertex[1].Blue  = 0x2200;
    vertex[1].Alpha = 0x0000;

    GRADIENT_RECT gRect = { 0, 1 };
    GradientFill(hdc, vertex, 2, &gRect, 1, GRADIENT_FILL_RECT_V);

    // Top border: 1px subtle Sony Teal highlight
    HPEN hTopPen = CreatePen(PS_SOLID, 1, RGB(0, 140, 160));
    HGDIOBJ oldPen = SelectObject(hdc, hTopPen);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    SelectObject(hdc, oldPen);
    DeleteObject(hTopPen);

    // 2. Sony Album Logo (Left Side)
    RECT rcLogo = { 10, cy - 13, 36, cy + 13 };
    DrawSonyAlbumLogo(hdc, rcLogo);

    // 3. Transport Controls
    DrawSonyPlayButton(hdc, m_rcPlayButton);
    DrawPrevNextIcon(hdc, m_rcPrevButton, false);
    DrawPrevNextIcon(hdc, m_rcNextButton, true);

    // Stop Button
    {
        HBRUSH hStopBg = CreateSolidBrush(RGB(24, 28, 36));
        HPEN hStopBrd = CreatePen(PS_SOLID, 1, RGB(50, 58, 72));
        SelectObject(hdc, hStopBg);
        SelectObject(hdc, hStopBrd);
        RoundRect(hdc, m_rcStopButton.left, m_rcStopButton.top, m_rcStopButton.right, m_rcStopButton.bottom, 4, 4);
        DrawStopIcon(hdc, m_rcStopButton);
        DeleteObject(hStopBg);
        DeleteObject(hStopBrd);
    }

    // 4. Time Display (Current / Duration)
    HGDIOBJ hOldFont = SelectObject(hdc, m_hFont);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(220, 226, 236));
    std::wstring timeStr = FormatTime(m_currentSec) + L" / " + FormatTime(m_durationSec);
    DrawTextW(hdc, timeStr.c_str(), -1, &m_rcTimeText, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    // 5. Seek Bar with Sony Triluminos Cyan Progress
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = m_rcSeekBar.bottom - m_rcSeekBar.top;
    int barY = m_rcSeekBar.top;

    if (barW > 0) {
        // Track
        RECT rcTrack = m_rcSeekBar;
        HBRUSH hTrackBg = CreateSolidBrush(RGB(32, 36, 46));
        HPEN hTrackBrd = CreatePen(PS_SOLID, 1, RGB(48, 54, 68));
        SelectObject(hdc, hTrackBg);
        SelectObject(hdc, hTrackBrd);
        RoundRect(hdc, rcTrack.left, rcTrack.top, rcTrack.right, rcTrack.bottom, 3, 3);
        DeleteObject(hTrackBg);
        DeleteObject(hTrackBrd);

        // Progress Fill in Sony Cyan
        double ratio = 0.0;
        if (m_isScrubbing) ratio = m_scrubRatio;
        else if (m_durationSec > 0.0) ratio = m_currentSec / m_durationSec;
        ratio = (std::max)(0.0, (std::min)(1.0, ratio));

        int fillW = (int)(barW * ratio);
        if (fillW > 0) {
            RECT rcFill = { m_rcSeekBar.left, barY, m_rcSeekBar.left + fillW, barY + barH };
            HBRUSH hFill = CreateSolidBrush(RGB(0, 195, 220));
            SelectObject(hdc, hFill);
            SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
            RoundRect(hdc, rcFill.left, rcFill.top, rcFill.right, rcFill.bottom, 3, 3);
            DeleteObject(hFill);
        }

        // Chapters
        for (double cr : m_chapterRatios) {
            if (cr >= 0.0 && cr <= 1.0) {
                int cx2 = m_rcSeekBar.left + (int)(cr * barW);
                RECT rcCh = { cx2 - 1, barY - 1, cx2 + 1, barY + barH + 1 };
                HBRUSH hChB = CreateSolidBrush(RGB(180, 230, 245));
                FillRect(hdc, &rcCh, hChB);
                DeleteObject(hChB);
            }
        }

        // Bookmarks
        for (double br : m_bookmarkRatios) {
            if (br >= 0.0 && br <= 1.0) {
                int bx = m_rcSeekBar.left + (int)(br * barW);
                POINT diamond[4] = { { bx, barY - 3 }, { bx + 3, barY + barH/2 }, { bx, barY + barH + 3 }, { bx - 3, barY + barH/2 } };
                HBRUSH hBmB = CreateSolidBrush(RGB(255, 185, 30));
                HGDIOBJ oldBmB = SelectObject(hdc, hBmB);
                HPEN hBmP = CreatePen(PS_SOLID, 1, RGB(180, 120, 0));
                HGDIOBJ oldBmP = SelectObject(hdc, hBmP);
                Polygon(hdc, diamond, 4);
                SelectObject(hdc, oldBmB);
                SelectObject(hdc, oldBmP);
                DeleteObject(hBmB);
                DeleteObject(hBmP);
            }
        }

        // Circular Thumb Slider with glow ring
        int thumbX = m_rcSeekBar.left + fillW;
        int thumbY = barY + barH / 2;
        int tr = 6;
        HBRUSH hThumbBg = CreateSolidBrush(RGB(0, 225, 245));
        HPEN hThumbPen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
        SelectObject(hdc, hThumbBg);
        SelectObject(hdc, hThumbPen);
        Ellipse(hdc, thumbX - tr, thumbY - tr, thumbX + tr, thumbY + tr);
        DeleteObject(hThumbBg);
        DeleteObject(hThumbPen);
    }

    // 6. Volume Slider
    int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
    int vH = 4;
    int vY = (m_rcVolumeSlider.top + m_rcVolumeSlider.bottom - vH) / 2;
    RECT rcVTrack = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.right, vY + vH };
    HBRUSH hVTrackBg = CreateSolidBrush(RGB(32, 36, 46));
    FillRect(hdc, &rcVTrack, hVTrackBg);
    DeleteObject(hVTrackBg);

    float effectiveVol = m_isMuted ? 0.0f : m_volume;
    int vFillW = (int)(vW * effectiveVol);
    if (vFillW > 0) {
        RECT rcVFill = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.left + vFillW, vY + vH };
        HBRUSH hVFill = CreateSolidBrush(RGB(0, 195, 220));
        FillRect(hdc, &rcVFill, hVFill);
        DeleteObject(hVFill);
    }

    // 7. Right Control Badges
    DrawSpeakerIcon(hdc, m_rcMuteButton);

    // Speed badge
    {
        HBRUSH hBadgeBg = CreateSolidBrush(RGB(24, 28, 36));
        HPEN hBadgeBrd = CreatePen(PS_SOLID, 1, RGB(48, 54, 68));
        SelectObject(hdc, hBadgeBg);
        SelectObject(hdc, hBadgeBrd);
        RoundRect(hdc, m_rcSpeedButton.left, m_rcSpeedButton.top, m_rcSpeedButton.right, m_rcSpeedButton.bottom, 4, 4);
        DeleteObject(hBadgeBg);
        DeleteObject(hBadgeBrd);

        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(210, 225, 245));
        wchar_t sBuf[16];
        swprintf_s(sBuf, L"%.2fx", m_playbackSpeed);
        if (m_playbackSpeed == 1.0f) swprintf_s(sBuf, L"1.0x");
        DrawTextW(hdc, sBuf, -1, &m_rcSpeedButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // Audio & Subtitle Badges
    {
        HBRUSH hAudioBg = CreateSolidBrush(RGB(24, 28, 36));
        HPEN hAudioBrd = CreatePen(PS_SOLID, 1, RGB(48, 54, 68));
        SelectObject(hdc, hAudioBg);
        SelectObject(hdc, hAudioBrd);
        RoundRect(hdc, m_rcAudioButton.left, m_rcAudioButton.top, m_rcAudioButton.right, m_rcAudioButton.bottom, 4, 4);
        RoundRect(hdc, m_rcSubButton.left, m_rcSubButton.top, m_rcSubButton.right, m_rcSubButton.bottom, 4, 4);
        DeleteObject(hAudioBg);
        DeleteObject(hAudioBrd);

        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(180, 205, 235));
        DrawTextW(hdc, L"AUD", -1, &m_rcAudioButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        DrawTextW(hdc, L"CC", -1, &m_rcSubButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // Snapshot button
    DrawCameraIcon(hdc, m_rcSnapButton);

    // Playlist Drawer button
    {
        HBRUSH hPlBg = CreateSolidBrush(RGB(24, 28, 36));
        HPEN hPlBrd = CreatePen(PS_SOLID, 1, m_showPlaylist ? RGB(0, 210, 230) : RGB(48, 54, 68));
        SelectObject(hdc, hPlBg);
        SelectObject(hdc, hPlBrd);
        RoundRect(hdc, m_rcPlaylistToggleBtn.left, m_rcPlaylistToggleBtn.top, m_rcPlaylistToggleBtn.right, m_rcPlaylistToggleBtn.bottom, 4, 4);
        DeleteObject(hPlBg);
        DeleteObject(hPlBrd);

        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, m_showPlaylist ? RGB(0, 210, 230) : RGB(180, 205, 235));
        DrawTextW(hdc, L"LIST", -1, &m_rcPlaylistToggleBtn, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // Sony BRAVIA Engine Badge (interactive)
    DrawBraviaBadge(hdc, m_rcBraviaBadge);

    // Skin Badge
    {
        HBRUSH hSkinBg = CreateSolidBrush(RGB(24, 28, 36));
        HPEN hSkinBrd = CreatePen(PS_SOLID, 1, RGB(0, 160, 180));
        SelectObject(hdc, hSkinBg);
        SelectObject(hdc, hSkinBrd);
        RoundRect(hdc, m_rcSkinButton.left, m_rcSkinButton.top, m_rcSkinButton.right, m_rcSkinButton.bottom, 4, 4);
        DeleteObject(hSkinBg);
        DeleteObject(hSkinBrd);

        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(0, 210, 230));
        DrawTextW(hdc, L"XPERIA", -1, &m_rcSkinButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // Fullscreen & Popout
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);
    if (m_showPopOut) DrawPopoutIcon(hdc, m_rcPopoutButton);

    // 8. Hover Preview Thumbnail Card
    if (m_isHoveringSeek && m_durationSec > 0.0) {
        int cardW = thumbW + 8;
        int cardH = thumbH + 24;
        int cardX = m_hoverMouseX - cardW / 2;
        cardX = (std::max)(10, (std::min)(winWidth - cardW - 10, cardX));
        int cardY = top - cardH - 10;

        HBRUSH hCardBg = CreateSolidBrush(RGB(14, 16, 22));
        HPEN hCardBorder = CreatePen(PS_SOLID, 1, RGB(0, 180, 210));
        SelectObject(hdc, hCardBg);
        SelectObject(hdc, hCardBorder);
        RoundRect(hdc, cardX, cardY, cardX + cardW, cardY + cardH, 8, 8);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        if (pThumbBgra && !pThumbBgra->empty()) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            StretchDIBits(
                hdc, cardX + 4, cardY + 4, thumbW, thumbH,
                0, 0, thumbW, thumbH,
                pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        double hoverSec = m_hoverRatio * m_durationSec;
        std::wstring hoverTimeStr = FormatTime(hoverSec);
        RECT rcTimecode = { cardX, cardY + thumbH + 4, cardX + cardW, cardY + cardH };
        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(0, 220, 245));
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcTimecode, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    SelectObject(hdc, hOldFont);
}

void CUIOverlay::PaintPowerDVD(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;
    int cy = top + m_overlayHeight / 2;

    // 1. PowerDVD Cobalt Blue & Navy Aero Gradient
    RECT rcBar = { 0, top, winWidth, winHeight };
    TRIVERTEX vertex[2];
    vertex[0].x     = 0;
    vertex[0].y     = top;
    vertex[0].Red   = 0x0a00; // Deep Cobalt #0a1630
    vertex[0].Green = 0x1600;
    vertex[0].Blue  = 0x3000;
    vertex[0].Alpha = 0x0000;

    vertex[1].x     = winWidth;
    vertex[1].y     = winHeight;
    vertex[1].Red   = 0x1400; // Royal Midnight #142850
    vertex[1].Green = 0x2800;
    vertex[1].Blue  = 0x5000;
    vertex[1].Alpha = 0x0000;

    GRADIENT_RECT gRect = { 0, 1 };
    GradientFill(hdc, vertex, 2, &gRect, 1, GRADIENT_FILL_RECT_V);

    // Top border: Chrome / Electric Cyan rim line
    HPEN hTopPen = CreatePen(PS_SOLID, 1, RGB(0, 190, 245));
    HGDIOBJ oldPen = SelectObject(hdc, hTopPen);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    SelectObject(hdc, oldPen);
    DeleteObject(hTopPen);

    // 2. Transport Controls: Circular Disc Shuttle Wheel (Play/Pause)
    {
        // Outer chrome bezel
        HBRUSH hRimBg = CreateSolidBrush(RGB(140, 168, 205));
        HPEN hRimPen = CreatePen(PS_SOLID, 1, RGB(210, 230, 255));
        HGDIOBJ oldB = SelectObject(hdc, hRimBg);
        HGDIOBJ oldP = SelectObject(hdc, hRimPen);
        Ellipse(hdc, m_rcPlayButton.left - 2, m_rcPlayButton.top - 2, m_rcPlayButton.right + 2, m_rcPlayButton.bottom + 2);

        // Inner disc face
        HBRUSH hDiscBg = CreateSolidBrush(RGB(12, 24, 46));
        HPEN hDiscPen = CreatePen(PS_SOLID, 1, RGB(35, 65, 110));
        SelectObject(hdc, hDiscBg);
        SelectObject(hdc, hDiscPen);
        Ellipse(hdc, m_rcPlayButton.left, m_rcPlayButton.top, m_rcPlayButton.right, m_rcPlayButton.bottom);

        // Concentric disc groove
        HPEN hGroove = CreatePen(PS_SOLID, 1, RGB(25, 45, 80));
        SelectObject(hdc, (HBRUSH)GetStockObject(NULL_BRUSH));
        SelectObject(hdc, hGroove);
        Ellipse(hdc, m_rcPlayButton.left + 4, m_rcPlayButton.top + 4, m_rcPlayButton.right - 4, m_rcPlayButton.bottom - 4);

        SelectObject(hdc, oldB);
        SelectObject(hdc, oldP);
        DeleteObject(hRimBg);
        DeleteObject(hRimPen);
        DeleteObject(hDiscBg);
        DeleteObject(hDiscPen);
        DeleteObject(hGroove);

        DrawPlayPauseIcon(hdc, m_rcPlayButton);
    }

    // Secondary transport buttons (Stop, Prev, Next)
    {
        auto drawPowerDvdBtn = [&](const RECT& rc) {
            HBRUSH hBg = CreateSolidBrush(RGB(16, 32, 60));
            HPEN hPen = CreatePen(PS_SOLID, 1, RGB(55, 95, 150));
            HGDIOBJ oB = SelectObject(hdc, hBg);
            HGDIOBJ oP = SelectObject(hdc, hPen);
            RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 4, 4);
            SelectObject(hdc, oB);
            SelectObject(hdc, oP);
            DeleteObject(hBg);
            DeleteObject(hPen);
        };

        drawPowerDvdBtn(m_rcStopButton);
        DrawStopIcon(hdc, m_rcStopButton);

        drawPowerDvdBtn(m_rcPrevButton);
        DrawPrevNextIcon(hdc, m_rcPrevButton, false);

        drawPowerDvdBtn(m_rcNextButton);
        DrawPrevNextIcon(hdc, m_rcNextButton, true);
    }

    // 3. PowerDVD VFD / LCD Segment Display Window at m_rcTimeText
    {
        RECT rcLcd = m_rcTimeText;
        HBRUSH hLcdBg = CreateSolidBrush(RGB(6, 12, 26));
        HPEN hLcdPen = CreatePen(PS_SOLID, 1, RGB(30, 60, 105));
        HGDIOBJ oB = SelectObject(hdc, hLcdBg);
        HGDIOBJ oP = SelectObject(hdc, hLcdPen);
        RoundRect(hdc, rcLcd.left, rcLcd.top, rcLcd.right, rcLcd.bottom, 4, 4);
        SelectObject(hdc, oB);
        SelectObject(hdc, oP);
        DeleteObject(hLcdBg);
        DeleteObject(hLcdPen);

        // VFD Electric Cyan digital time text
        HGDIOBJ hOldFont = SelectObject(hdc, m_hThumbFont);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 240, 255));
        std::wstring timeStr = FormatTime(m_currentSec) + L" / " + FormatTime(m_durationSec);
        RECT rcText = rcLcd;
        rcText.left += 6;
        rcText.right -= 28;
        DrawTextW(hdc, timeStr.c_str(), -1, &rcText, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        // PowerDVD TrueTheater badge on right of LCD
        RECT rcBadge = { rcLcd.right - 26, rcLcd.top + 2, rcLcd.right - 2, rcLcd.bottom - 2 };
        SetTextColor(hdc, RGB(0, 185, 220));
        DrawTextW(hdc, L"CL", -1, &rcBadge, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        SelectObject(hdc, hOldFont);
    }

    // 4. Seek Bar with CyberLink Neon Blue Glow
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = m_rcSeekBar.bottom - m_rcSeekBar.top;
    int barY = m_rcSeekBar.top;

    if (barW > 0) {
        // Track
        RECT rcTrack = m_rcSeekBar;
        HBRUSH hTrackBg = CreateSolidBrush(RGB(14, 26, 50));
        HPEN hTrackBrd = CreatePen(PS_SOLID, 1, RGB(35, 65, 110));
        SelectObject(hdc, hTrackBg);
        SelectObject(hdc, hTrackBrd);
        RoundRect(hdc, rcTrack.left, rcTrack.top, rcTrack.right, rcTrack.bottom, 3, 3);
        DeleteObject(hTrackBg);
        DeleteObject(hTrackBrd);

        // Progress Fill in Neon Blue
        double ratio = 0.0;
        if (m_isScrubbing) ratio = m_scrubRatio;
        else if (m_durationSec > 0.0) ratio = m_currentSec / m_durationSec;
        ratio = (std::max)(0.0, (std::min)(1.0, ratio));

        int fillW = (int)(barW * ratio);
        if (fillW > 0) {
            RECT rcFill = { m_rcSeekBar.left, barY, m_rcSeekBar.left + fillW, barY + barH };
            HBRUSH hFill = CreateSolidBrush(RGB(0, 190, 255));
            SelectObject(hdc, hFill);
            SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
            RoundRect(hdc, rcFill.left, rcFill.top, rcFill.right, rcFill.bottom, 3, 3);
            DeleteObject(hFill);
        }

        // Chapters
        for (double cr : m_chapterRatios) {
            if (cr >= 0.0 && cr <= 1.0) {
                int cx2 = m_rcSeekBar.left + (int)(cr * barW);
                RECT rcCh = { cx2 - 1, barY - 1, cx2 + 1, barY + barH + 1 };
                HBRUSH hChB = CreateSolidBrush(RGB(180, 230, 255));
                FillRect(hdc, &rcCh, hChB);
                DeleteObject(hChB);
            }
        }

        // Bookmarks
        for (double br : m_bookmarkRatios) {
            if (br >= 0.0 && br <= 1.0) {
                int bx = m_rcSeekBar.left + (int)(br * barW);
                POINT diamond[4] = { { bx, barY - 3 }, { bx + 3, barY + barH/2 }, { bx, barY + barH + 3 }, { bx - 3, barY + barH/2 } };
                HBRUSH hBmB = CreateSolidBrush(RGB(255, 205, 50));
                HGDIOBJ oldBmB = SelectObject(hdc, hBmB);
                HPEN hBmP = CreatePen(PS_SOLID, 1, RGB(180, 130, 0));
                HGDIOBJ oldBmP = SelectObject(hdc, hBmP);
                Polygon(hdc, diamond, 4);
                SelectObject(hdc, oldBmB);
                SelectObject(hdc, oldBmP);
                DeleteObject(hBmB);
                DeleteObject(hBmP);
            }
        }

        // Metallic Circular Disc Thumb
        int thumbX = m_rcSeekBar.left + fillW;
        int thumbY = barY + barH / 2;
        int tr = 6;
        HBRUSH hThumbBg = CreateSolidBrush(RGB(0, 230, 255));
        HPEN hThumbPen = CreatePen(PS_SOLID, 2, RGB(220, 240, 255));
        SelectObject(hdc, hThumbBg);
        SelectObject(hdc, hThumbPen);
        Ellipse(hdc, thumbX - tr, thumbY - tr, thumbX + tr, thumbY + tr);
        DeleteObject(hThumbBg);
        DeleteObject(hThumbPen);
    }

    // 5. Volume Slider
    int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
    int vH = 4;
    int vY = (m_rcVolumeSlider.top + m_rcVolumeSlider.bottom - vH) / 2;
    RECT rcVTrack = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.right, vY + vH };
    HBRUSH hVTrackBg = CreateSolidBrush(RGB(16, 28, 52));
    FillRect(hdc, &rcVTrack, hVTrackBg);
    DeleteObject(hVTrackBg);

    float effectiveVol = m_isMuted ? 0.0f : m_volume;
    int vFillW = (int)(vW * effectiveVol);
    if (vFillW > 0) {
        RECT rcVFill = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.left + vFillW, vY + vH };
        HBRUSH hVFill = CreateSolidBrush(RGB(0, 210, 255));
        FillRect(hdc, &rcVFill, hVFill);
        DeleteObject(hVFill);
    }

    // 6. Right Control Badges
    DrawSpeakerIcon(hdc, m_rcMuteButton);

    // Playlist button
    {
        HBRUSH hPlBg = CreateSolidBrush(RGB(16, 32, 60));
        HPEN hPlBrd = CreatePen(PS_SOLID, 1, m_showPlaylist ? RGB(0, 220, 255) : RGB(50, 85, 140));
        SelectObject(hdc, hPlBg);
        SelectObject(hdc, hPlBrd);
        RoundRect(hdc, m_rcPlaylistToggleBtn.left, m_rcPlaylistToggleBtn.top, m_rcPlaylistToggleBtn.right, m_rcPlaylistToggleBtn.bottom, 4, 4);
        DeleteObject(hPlBg);
        DeleteObject(hPlBrd);

        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, m_showPlaylist ? RGB(0, 240, 255) : RGB(180, 215, 255));
        DrawTextW(hdc, L"LIST", -1, &m_rcPlaylistToggleBtn, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // Skin Badge
    {
        HBRUSH hSkinBg = CreateSolidBrush(RGB(16, 32, 60));
        HPEN hSkinBrd = CreatePen(PS_SOLID, 1, RGB(0, 180, 240));
        SelectObject(hdc, hSkinBg);
        SelectObject(hdc, hSkinBrd);
        RoundRect(hdc, m_rcSkinButton.left, m_rcSkinButton.top, m_rcSkinButton.right, m_rcSkinButton.bottom, 4, 4);
        DeleteObject(hSkinBg);
        DeleteObject(hSkinBrd);

        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(0, 235, 255));
        DrawTextW(hdc, L"POWERDVD", -1, &m_rcSkinButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // Fullscreen
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);

    // 7. Hover Preview Thumbnail Card
    if (m_isHoveringSeek && m_durationSec > 0.0) {
        int cardW = thumbW + 8;
        int cardH = thumbH + 24;
        int cardX = m_hoverMouseX - cardW / 2;
        cardX = (std::max)(10, (std::min)(winWidth - cardW - 10, cardX));
        int cardY = top - cardH - 10;

        HBRUSH hCardBg = CreateSolidBrush(RGB(8, 16, 32));
        HPEN hCardBorder = CreatePen(PS_SOLID, 1, RGB(0, 190, 255));
        SelectObject(hdc, hCardBg);
        SelectObject(hdc, hCardBorder);
        RoundRect(hdc, cardX, cardY, cardX + cardW, cardY + cardH, 8, 8);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        if (pThumbBgra && !pThumbBgra->empty()) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            StretchDIBits(
                hdc, cardX + 4, cardY + 4, thumbW, thumbH,
                0, 0, thumbW, thumbH,
                pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        double hoverSec = m_hoverRatio * m_durationSec;
        std::wstring hoverTimeStr = FormatTime(hoverSec);
        RECT rcTimecode = { cardX, cardY + thumbH + 4, cardX + cardW, cardY + cardH };
        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(0, 240, 255));
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcTimecode, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }
}

void CUIOverlay::PaintCinePlayer(HDC hdc, int winWidth, int winHeight, const std::vector<uint8_t>* pThumbBgra, int thumbW, int thumbH) {
    int top = winHeight - m_overlayHeight;
    int cy = top + m_overlayHeight / 2;

    // 1. Sonic CinePlayer Brushed Gunmetal / Titanium Gradient
    RECT rcBar = { 0, top, winWidth, winHeight };
    TRIVERTEX vertex[2];
    vertex[0].x     = 0;
    vertex[0].y     = top;
    vertex[0].Red   = 0x1600; // Gunmetal Titanium #16181e
    vertex[0].Green = 0x1800;
    vertex[0].Blue  = 0x1e00;
    vertex[0].Alpha = 0x0000;

    vertex[1].x     = winWidth;
    vertex[1].y     = winHeight;
    vertex[1].Red   = 0x2400; // Dark Slate Steel #242830
    vertex[1].Green = 0x2800;
    vertex[1].Blue  = 0x3000;
    vertex[1].Alpha = 0x0000;

    GRADIENT_RECT gRect = { 0, 1 };
    GradientFill(hdc, vertex, 2, &gRect, 1, GRADIENT_FILL_RECT_V);

    // Fine brushed-metal horizontal texture grain lines
    HPEN hGrainPen = CreatePen(PS_SOLID, 1, RGB(38, 42, 50));
    HGDIOBJ oldPen = SelectObject(hdc, hGrainPen);
    for (int y = top + 2; y < winHeight; y += 4) {
        MoveToEx(hdc, 0, y, NULL);
        LineTo(hdc, winWidth, y);
    }
    SelectObject(hdc, oldPen);
    DeleteObject(hGrainPen);

    // Top border: Theater Gold rim line
    HPEN hTopPen = CreatePen(PS_SOLID, 1, RGB(212, 175, 55));
    oldPen = SelectObject(hdc, hTopPen);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, winWidth, top);
    SelectObject(hdc, oldPen);
    DeleteObject(hTopPen);

    // 2. Cinema Transport Controls: Titanium buttons with Theater Gold accents
    {
        auto drawCineBtn = [&](const RECT& rc, bool isMain = false) {
            HBRUSH hBg = CreateSolidBrush(RGB(28, 32, 40));
            HPEN hPen = CreatePen(PS_SOLID, 1, isMain ? RGB(230, 185, 50) : RGB(80, 88, 105));
            HGDIOBJ oB = SelectObject(hdc, hBg);
            HGDIOBJ oP = SelectObject(hdc, hPen);
            RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 4, 4);
            SelectObject(hdc, oB);
            SelectObject(hdc, oP);
            DeleteObject(hBg);
            DeleteObject(hPen);
        };

        drawCineBtn(m_rcPlayButton, true);
        DrawPlayPauseIcon(hdc, m_rcPlayButton);

        drawCineBtn(m_rcPrevButton);
        DrawPrevNextIcon(hdc, m_rcPrevButton, false);

        drawCineBtn(m_rcStopButton);
        DrawStopIcon(hdc, m_rcStopButton);

        drawCineBtn(m_rcNextButton);
        DrawPrevNextIcon(hdc, m_rcNextButton, true);
    }

    // 3. Sapphire Blue LED Digital Time Display at m_rcTimeText
    {
        RECT rcLed = m_rcTimeText;
        HBRUSH hLedBg = CreateSolidBrush(RGB(12, 14, 18));
        HPEN hLedPen = CreatePen(PS_SOLID, 1, RGB(45, 52, 65));
        HGDIOBJ oB = SelectObject(hdc, hLedBg);
        HGDIOBJ oP = SelectObject(hdc, hLedPen);
        RoundRect(hdc, rcLed.left, rcLed.top, rcLed.right, rcLed.bottom, 4, 4);
        SelectObject(hdc, oB);
        SelectObject(hdc, oP);
        DeleteObject(hLedBg);
        DeleteObject(hLedPen);

        // Sapphire blue LED glow text
        HGDIOBJ hOldFont = SelectObject(hdc, m_hThumbFont);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(75, 170, 255));
        std::wstring timeStr = FormatTime(m_currentSec) + L" / " + FormatTime(m_durationSec);
        RECT rcText = rcLed;
        rcText.left += 6;
        rcText.right -= 30;
        DrawTextW(hdc, timeStr.c_str(), -1, &rcText, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        // Theater 35mm Scope badge
        RECT rcBadge = { rcLed.right - 28, rcLed.top + 2, rcLed.right - 2, rcLed.bottom - 2 };
        SetTextColor(hdc, RGB(225, 180, 50));
        DrawTextW(hdc, L"35mm", -1, &rcBadge, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        SelectObject(hdc, hOldFont);
    }

    // 4. Seek Bar with 35mm Celluloid Film-Strip Notches
    int barW = m_rcSeekBar.right - m_rcSeekBar.left;
    int barH = m_rcSeekBar.bottom - m_rcSeekBar.top;
    int barY = m_rcSeekBar.top;

    if (barW > 0) {
        // Track
        RECT rcTrack = m_rcSeekBar;
        HBRUSH hTrackBg = CreateSolidBrush(RGB(18, 20, 24));
        HPEN hTrackBrd = CreatePen(PS_SOLID, 1, RGB(48, 54, 66));
        SelectObject(hdc, hTrackBg);
        SelectObject(hdc, hTrackBrd);
        RoundRect(hdc, rcTrack.left, rcTrack.top, rcTrack.right, rcTrack.bottom, 3, 3);
        DeleteObject(hTrackBg);
        DeleteObject(hTrackBrd);

        // Film-strip sprocket notches along track
        HPEN hNotchPen = CreatePen(PS_SOLID, 1, RGB(65, 72, 85));
        HGDIOBJ oP = SelectObject(hdc, hNotchPen);
        for (int nx = m_rcSeekBar.left + 6; nx < m_rcSeekBar.right - 6; nx += 10) {
            MoveToEx(hdc, nx, barY, NULL);
            LineTo(hdc, nx, barY + 2);
            MoveToEx(hdc, nx, barY + barH - 2, NULL);
            LineTo(hdc, nx, barY + barH);
        }
        SelectObject(hdc, oP);
        DeleteObject(hNotchPen);

        // Progress Fill in Warm Theater Gold
        double ratio = 0.0;
        if (m_isScrubbing) ratio = m_scrubRatio;
        else if (m_durationSec > 0.0) ratio = m_currentSec / m_durationSec;
        ratio = (std::max)(0.0, (std::min)(1.0, ratio));

        int fillW = (int)(barW * ratio);
        if (fillW > 0) {
            RECT rcFill = { m_rcSeekBar.left, barY + 1, m_rcSeekBar.left + fillW, barY + barH - 1 };
            HBRUSH hFill = CreateSolidBrush(RGB(230, 180, 45));
            SelectObject(hdc, hFill);
            SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
            RoundRect(hdc, rcFill.left, rcFill.top, rcFill.right, rcFill.bottom, 2, 2);
            DeleteObject(hFill);
        }

        // Chapters
        for (double cr : m_chapterRatios) {
            if (cr >= 0.0 && cr <= 1.0) {
                int cx2 = m_rcSeekBar.left + (int)(cr * barW);
                RECT rcCh = { cx2 - 1, barY - 1, cx2 + 1, barY + barH + 1 };
                HBRUSH hChB = CreateSolidBrush(RGB(100, 190, 255));
                FillRect(hdc, &rcCh, hChB);
                DeleteObject(hChB);
            }
        }

        // Bookmarks
        for (double br : m_bookmarkRatios) {
            if (br >= 0.0 && br <= 1.0) {
                int bx = m_rcSeekBar.left + (int)(br * barW);
                POINT diamond[4] = { { bx, barY - 3 }, { bx + 3, barY + barH/2 }, { bx, barY + barH + 3 }, { bx - 3, barY + barH/2 } };
                HBRUSH hBmB = CreateSolidBrush(RGB(245, 195, 55));
                HGDIOBJ oldBmB = SelectObject(hdc, hBmB);
                HPEN hBmP = CreatePen(PS_SOLID, 1, RGB(180, 130, 0));
                HGDIOBJ oldBmP = SelectObject(hdc, hBmP);
                Polygon(hdc, diamond, 4);
                SelectObject(hdc, oldBmB);
                SelectObject(hdc, oldBmP);
                DeleteObject(hBmB);
                DeleteObject(hBmP);
            }
        }

        // Cinemascope Thumb
        int thumbX = m_rcSeekBar.left + fillW;
        int thumbY = barY + barH / 2;
        int tr = 6;
        HBRUSH hThumbBg = CreateSolidBrush(RGB(245, 195, 55));
        HPEN hThumbPen = CreatePen(PS_SOLID, 2, RGB(255, 235, 160));
        SelectObject(hdc, hThumbBg);
        SelectObject(hdc, hThumbPen);
        Ellipse(hdc, thumbX - tr, thumbY - tr, thumbX + tr, thumbY + tr);
        DeleteObject(hThumbBg);
        DeleteObject(hThumbPen);
    }

    // 5. Volume Slider with Gold Accents
    int vW = m_rcVolumeSlider.right - m_rcVolumeSlider.left;
    int vH = 4;
    int vY = (m_rcVolumeSlider.top + m_rcVolumeSlider.bottom - vH) / 2;
    RECT rcVTrack = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.right, vY + vH };
    HBRUSH hVTrackBg = CreateSolidBrush(RGB(22, 24, 30));
    FillRect(hdc, &rcVTrack, hVTrackBg);
    DeleteObject(hVTrackBg);

    float effectiveVol = m_isMuted ? 0.0f : m_volume;
    int vFillW = (int)(vW * effectiveVol);
    if (vFillW > 0) {
        RECT rcVFill = { m_rcVolumeSlider.left, vY, m_rcVolumeSlider.left + vFillW, vY + vH };
        HBRUSH hVFill = CreateSolidBrush(RGB(230, 180, 45));
        FillRect(hdc, &rcVFill, hVFill);
        DeleteObject(hVFill);
    }

    // 6. Right Control Badges
    DrawSpeakerIcon(hdc, m_rcMuteButton);

    // Playlist button
    {
        HBRUSH hPlBg = CreateSolidBrush(RGB(26, 30, 38));
        HPEN hPlBrd = CreatePen(PS_SOLID, 1, m_showPlaylist ? RGB(235, 185, 50) : RGB(60, 68, 80));
        SelectObject(hdc, hPlBg);
        SelectObject(hdc, hPlBrd);
        RoundRect(hdc, m_rcPlaylistToggleBtn.left, m_rcPlaylistToggleBtn.top, m_rcPlaylistToggleBtn.right, m_rcPlaylistToggleBtn.bottom, 4, 4);
        DeleteObject(hPlBg);
        DeleteObject(hPlBrd);

        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, m_showPlaylist ? RGB(245, 195, 55) : RGB(190, 195, 205));
        DrawTextW(hdc, L"LIST", -1, &m_rcPlaylistToggleBtn, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // Skin Badge
    {
        HBRUSH hSkinBg = CreateSolidBrush(RGB(26, 30, 38));
        HPEN hSkinBrd = CreatePen(PS_SOLID, 1, RGB(212, 175, 55));
        SelectObject(hdc, hSkinBg);
        SelectObject(hdc, hSkinBrd);
        RoundRect(hdc, m_rcSkinButton.left, m_rcSkinButton.top, m_rcSkinButton.right, m_rcSkinButton.bottom, 4, 4);
        DeleteObject(hSkinBg);
        DeleteObject(hSkinBrd);

        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(245, 195, 55));
        DrawTextW(hdc, L"CINEPLAYER", -1, &m_rcSkinButton, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }

    // Fullscreen
    DrawFullscreenIcon(hdc, m_rcFullscreenButton);

    // 7. Hover Preview Thumbnail Card
    if (m_isHoveringSeek && m_durationSec > 0.0) {
        int cardW = thumbW + 8;
        int cardH = thumbH + 24;
        int cardX = m_hoverMouseX - cardW / 2;
        cardX = (std::max)(10, (std::min)(winWidth - cardW - 10, cardX));
        int cardY = top - cardH - 10;

        HBRUSH hCardBg = CreateSolidBrush(RGB(14, 16, 20));
        HPEN hCardBorder = CreatePen(PS_SOLID, 1, RGB(212, 175, 55));
        SelectObject(hdc, hCardBg);
        SelectObject(hdc, hCardBorder);
        RoundRect(hdc, cardX, cardY, cardX + cardW, cardY + cardH, 8, 8);
        DeleteObject(hCardBg);
        DeleteObject(hCardBorder);

        if (pThumbBgra && !pThumbBgra->empty()) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = thumbW;
            bmi.bmiHeader.biHeight = -thumbH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            StretchDIBits(
                hdc, cardX + 4, cardY + 4, thumbW, thumbH,
                0, 0, thumbW, thumbH,
                pThumbBgra->data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }

        double hoverSec = m_hoverRatio * m_durationSec;
        std::wstring hoverTimeStr = FormatTime(hoverSec);
        RECT rcTimecode = { cardX, cardY + thumbH + 4, cardX + cardW, cardY + cardH };
        SelectObject(hdc, m_hThumbFont);
        SetTextColor(hdc, RGB(245, 195, 55));
        DrawTextW(hdc, hoverTimeStr.c_str(), -1, &rcTimecode, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }
}
