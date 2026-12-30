#include "StarPlayerApp.h"
#include "MediaInfoDialog.h"
#include "QuickControlDialog.h"
#include "FFmpegDownloader.h"
#include "PotPlayerMenu.h"
#include "TutorialDialog.h"
#include "StoryboardDialog.h"
#include "RealDownloaderDialog.h"
#include "JumpTimeDialog.h"
#include "ChapterListDialog.h"
#include "VideoRecorder.h"
#include "RadioBrowserDialog.h"
#include "SubtitleSearchDialog.h"
#include "SleepTimerDialog.h"
#include "GifOptionsDialog.h"
#include "BookmarkDialog.h"
#include "EqEditorDialog.h"
#include "AudioCdDialog.h"
#include "CodecManagerDialog.h"
#include "BatchTranscoderDialog.h"
#include "DarkThemeUI.h"
#include "VideoMergerDialog.h"
#include "SceneSearchDialog.h"
#include "../SystemCodecs.h"
#include "../VisualizerPresets.h"
#include "../Version.h"
#include "../resource.h"
#include <commdlg.h>
#include <shellapi.h>
#include <wininet.h>
#include <filesystem>
#include <algorithm>
#include <type_traits>

template<typename T, typename U>
static inline typename std::common_type<T, U>::type min(T a, U b) { return a < b ? a : b; }
template<typename T, typename U>
static inline typename std::common_type<T, U>::type max(T a, U b) { return a > b ? a : b; }

static const wchar_t* SZ_APP_WINDOW_CLASS = L"StarPlayerAppClass";
static const UINT_PTR APP_TIMER_UI = 2001;
static const UINT WM_APPBAR = WM_USER + 560;
static const UINT WM_APP_MEDIA_OPENED = WM_USER + 610;

CStarPlayerApp::CStarPlayerApp(HINSTANCE hInst)
    : m_hwnd(NULL), m_hInst(hInst),
      m_playlistIndex(-1), m_isAlwaysOnTop(false), m_isFullscreen(false), m_isMiniPlayer(false),
      m_inTray(false), m_lastChapterIndex(-2),
      m_gesturesEnabled(false), m_gestureTracking(false),
      m_showFullscreenVis(false), m_pVis(nullptr),
      m_sleepMode(0), m_sleepAction(0), m_sleepDeadlineTick(0), m_sleepWarned(false),
      m_refreshRateMode(0), m_displayModeChanged(false),
      m_autoDeinterlace(true), m_userDeinterlaceSet(false),
      m_autoPlayOnOpen(false), m_previewAutoPlay(false), m_highVisibilityUI(true),
      m_pendingStartTime(0.0), m_pendingStartVol(1.0f), m_pendingAutoPlay(false),
      m_slideshowIntervalSec(0), m_lastSlideTick(0),
      m_preventSleep(true), m_awakeActive(false),
      m_compareMode(false), m_compareEngine(nullptr),
      m_appbarDocked(false), m_taskbarDocked(false), m_appbarEdge(ABE_BOTTOM),
      m_jplayHibernateActive(false), m_hwndHibernateCurtain(nullptr),
      m_preHibernatePriority(NORMAL_PRIORITY_CLASS),
      m_preHibernateMainVisible(true), m_preHibernateTaskbarBarVisible(false),
      m_globalHotkeysEnabled(false), m_autoSkipIntroCredits(false),
      m_smartDeviceAutoSwitch(false), m_lastDevCheckTick(0),
      m_uiTimerMs(40),
      m_tvCinemaMode(false),
      m_sayItAgainActive(false),
      m_sayItAgainEndTick(0),
      m_sayItAgainPrevDialogue(false),
      m_sayItAgainPrevSubs(true),
      m_isDraggingCanvas(false),
      m_isBossHidden(false), m_bossPrePaused(false), m_bossPreVolume(1.0f) {
    ZeroMemory(&m_dragLastMouse, sizeof(m_dragLastMouse));
    ZeroMemory(&m_savedDevMode, sizeof(m_savedDevMode));
    ZeroMemory(&m_rcRestore, sizeof(m_rcRestore));
    ZeroMemory(&m_rcNormalPlacement, sizeof(m_rcNormalPlacement));
    ZeroMemory(&m_nid, sizeof(m_nid));
    m_uiOverlay.SetShowPopOut(false); // Standalone player is already popped out
}

CStarPlayerApp::~CStarPlayerApp() {
    if (m_inTray) {
        Shell_NotifyIconW(NIM_DELETE, &m_nid);
        m_inTray = false;
    }
    m_playerEngine.Close();
}

bool CStarPlayerApp::Create(int nCmdShow, int initialW, int initialH) {
    WNDCLASSEXW wc = { sizeof(WNDCLASSEXW) };
    wc.lpfnWndProc = CStarPlayerApp::WndProc;
    wc.hInstance = m_hInst;
    wc.lpszClassName = SZ_APP_WINDOW_CLASS;
    HICON hIcon = LoadIcon(m_hInst, MAKEINTRESOURCE(IDI_APP_ICON));
    wc.hIcon = hIcon;
    wc.hIconSm = hIcon;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    RegisterClassExW(&wc);

    int winX = CW_USEDEFAULT;
    int winY = CW_USEDEFAULT;
    LoadWindowSettings(initialW, initialH, winX, winY);

    // Restore mouse-gesture preference
    {
        HKEY hKey = NULL;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            DWORD v = 0, cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"MouseGestures", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                m_gesturesEnabled = (v != 0);
            cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"RefreshRateMode", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                m_refreshRateMode = (int)v;
            cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"AutoDeinterlace", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                m_autoDeinterlace = (v != 0);
            cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"SubBold", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                m_uiOverlay.SetSubtitleBold(v != 0);
            cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"SubOutline", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS && v <= 4)
                m_uiOverlay.SetSubtitleOutline((int)v);
            cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"AutoPlayOnOpen", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                m_autoPlayOnOpen = (v != 0);
            cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"PreviewAutoPlay", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                m_previewAutoPlay = (v != 0);
            cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"HighVisibilityUI", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                m_highVisibilityUI = (v != 0);
            RegCloseKey(hKey);
        }
        m_uiOverlay.SetHighVisibility(m_highVisibilityUI);
        CPotPlayerMenu::SetHighVisibility(m_highVisibilityUI);
    }

    m_hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        SZ_APP_WINDOW_CLASS,
        STARPLAYER_FULL_NAME_W,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        winX, winY, initialW, initialH,
        nullptr, nullptr, m_hInst, this);

    if (!m_hwnd) return false;
    DarkUI::ApplyDarkTitleBar(m_hwnd);
    CPotPlayerMenu::EnableDarkThemeForMenus(m_hwnd);

    HICON hAppIcon = LoadIcon(m_hInst, MAKEINTRESOURCE(IDI_APP_ICON));
    if (hAppIcon) {
        SendMessage(m_hwnd, WM_SETICON, ICON_BIG, (LPARAM)hAppIcon);
        SendMessage(m_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hAppIcon);
    }

    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);
    m_taskbar.Init(m_hwnd);

    // Load persisted JPLAY Audiophile Engine settings
    {
        JplayConfig jCfg = CJplaySettingsDialog::LoadFromRegistry();
        m_playerEngine.SetJplayConfig(jCfg, false);
    }

    // Load persisted SVP (SmoothVideo Project) settings & wire SVPcast frame provider
    {
        SvpConfig sCfg = CSvpControlDialog::LoadFromRegistry();
        m_playerEngine.GetVideoRenderer()->SetSvpConfig(sCfg);
        m_remoteServer.SetFrameProvider([this](std::vector<uint8_t>& outJpeg) -> bool {
            return m_playerEngine.GetVideoRenderer()->CaptureSvpCastJpeg(outJpeg, 854);
        });
    }

    // Load persisted CyberLink PowerDVD TrueTheater Video & Audio settings
    {
        TrueTheaterFullConfig ttCfg = CTrueTheaterDialog::LoadFromRegistry();
        ApplyTrueTheaterFullConfig(ttCfg, false);
    }

    // Initialize true In-Taskbar Player Bar (@MAX Tray Player style)
    InitTaskbarPlayerBar();
    if (m_taskbarPlayerBar.IsStartInTaskbar()) {
        m_taskbarPlayerBar.SetVisible(true);
    }

    m_uiTimerMs = 40;
    SetTimer(m_hwnd, APP_TIMER_UI, (UINT)m_uiTimerMs, nullptr);
    return true;
}


struct UrlDialogContext {
    std::wstring enteredUrl;
    HWND hEdit = nullptr;
    HFONT hFont = nullptr;
    HFONT hBold = nullptr;
    HBRUSH hBg = nullptr;
    HBRUSH hEditBg = nullptr;
};

static LRESULT CALLBACK UrlPromptWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    UrlDialogContext* ctx = (UrlDialogContext*)GetWindowLongPtr(hwnd, GWLP_USERDATA);
    switch (uMsg) {
    case WM_CREATE: {
        CREATESTRUCT* cs = (CREATESTRUCT*)lParam;
        ctx = (UrlDialogContext*)cs->lpCreateParams;
        SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)ctx);
        DarkUI::ApplyDarkTitleBar(hwnd);

        ctx->hBg = CreateSolidBrush(DarkUI::kBgWindow);
        ctx->hEditBg = CreateSolidBrush(DarkUI::kBgInput);
        ctx->hFont = DarkUI::MakeFont(14, FW_NORMAL);
        ctx->hBold = DarkUI::MakeFont(15, FW_SEMIBOLD);

        RECT rcP;
        GetWindowRect(cs->hwndParent ? cs->hwndParent : GetDesktopWindow(), &rcP);
        int pw = rcP.right - rcP.left, ph = rcP.bottom - rcP.top;
        int dw = 540, dh = 192;
        SetWindowPos(hwnd, NULL, rcP.left + (pw - dw) / 2, rcP.top + (ph - dh) / 2, dw, dh, SWP_NOZORDER);

        HWND hLbl = CreateWindowExW(0, L"STATIC", L"Enter URL to Stream (YouTube, Twitch, HLS, HTTP/HTTPS, RTSP):",
                        WS_CHILD | WS_VISIBLE, 20, 20, 490, 22, hwnd, NULL, cs->hInstance, NULL);
        SendMessageW(hLbl, WM_SETFONT, (WPARAM)ctx->hBold, TRUE);

        ctx->hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", ctx->enteredUrl.c_str(),
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                     20, 50, 484, 28, hwnd, (HMENU)101, cs->hInstance, NULL);
        SendMessageW(ctx->hEdit, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);

        DarkUI::CreateButton(hwnd, IDOK, L"Play / Stream", 268, 98, 126, 34, DarkUI::ButtonVariant::Primary, ctx->hBold);
        DarkUI::CreateButton(hwnd, IDCANCEL, L"Cancel", 404, 98, 100, 34, DarkUI::ButtonVariant::Secondary, ctx->hFont);

        SetFocus(ctx->hEdit);
        SendMessage(ctx->hEdit, EM_SETSEL, 0, -1);
        return 0;
    }
    case WM_ERASEBKGND: {
        RECT rc; GetClientRect(hwnd, &rc);
        FillRect((HDC)wParam, &rc, ctx->hBg);
        return 1;
    }
    case WM_CTLCOLORSTATIC: {
        SetTextColor((HDC)wParam, DarkUI::kTextPrimary);
        SetBkColor((HDC)wParam, DarkUI::kBgWindow);
        return (LRESULT)ctx->hBg;
    }
    case WM_CTLCOLOREDIT: {
        SetTextColor((HDC)wParam, DarkUI::kTextPrimary);
        SetBkColor((HDC)wParam, DarkUI::kBgInput);
        return (LRESULT)ctx->hEditBg;
    }
    case WM_DRAWITEM: {
        if (DarkUI::HandleDrawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam))) return TRUE;
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDOK) {
            wchar_t buf[2048] = { 0 };
            GetWindowTextW(ctx->hEdit, buf, 2047);
            ctx->enteredUrl = buf;
            DestroyWindow(hwnd);
            return 0;
        } else if (id == IDCANCEL) {
            ctx->enteredUrl.clear();
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        ctx->enteredUrl.clear();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: {
        if (ctx) {
            if (ctx->hFont) DeleteObject(ctx->hFont);
            if (ctx->hBold) DeleteObject(ctx->hBold);
            if (ctx->hBg) DeleteObject(ctx->hBg);
            if (ctx->hEditBg) DeleteObject(ctx->hEditBg);
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static std::wstring GetClipboardUrlText() {
    std::wstring result;
    if (OpenClipboard(NULL)) {
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData) {
            wchar_t* pText = (wchar_t*)GlobalLock(hData);
            if (pText) {
                result = pText;
                GlobalUnlock(hData);
            }
        }
        CloseClipboard();
    }
    return result;
}

void CStarPlayerApp::OpenUrlDialog() {
    std::wstring clip = GetClipboardUrlText();
    while (!clip.empty() && (clip.front() == L' ' || clip.front() == L'\t' || clip.front() == L'\r' || clip.front() == L'\n')) clip.erase(clip.begin());
    while (!clip.empty() && (clip.back() == L' ' || clip.back() == L'\t' || clip.back() == L'\r' || clip.back() == L'\n')) clip.pop_back();

    std::wstring initUrl;
    if (clip.find(L"http://") == 0 || clip.find(L"https://") == 0 || clip.find(L"rtsp://") == 0 || clip.find(L"rtmp://") == 0) {
        initUrl = clip;
    }

    UrlDialogContext ctx;
    ctx.enteredUrl = initUrl;

    HINSTANCE hInst = GetModuleHandleW(NULL);
    WNDCLASSEXW wcex = { sizeof(WNDCLASSEXW) };
    const wchar_t* SZ_URL_CLASS = L"StarPlayerUrlPromptClass";
    if (!GetClassInfoExW(hInst, SZ_URL_CLASS, &wcex)) {
        wcex.cbSize = sizeof(WNDCLASSEXW);
        wcex.style = CS_HREDRAW | CS_VREDRAW;
        wcex.lpfnWndProc = UrlPromptWndProc;
        wcex.hInstance = hInst;
        wcex.hCursor = LoadCursor(NULL, IDC_ARROW);
        wcex.hbrBackground = NULL;
        wcex.lpszClassName = SZ_URL_CLASS;
        RegisterClassExW(&wcex);
    }

    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
        SZ_URL_CLASS,
        L"Open Web Stream / YouTube URL (Ctrl+U)",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 540, 192,
        m_hwnd, NULL, hInst, &ctx);

    if (hDlg) {
        EnableWindow(m_hwnd, FALSE);
        MSG msg;
        while (IsWindow(hDlg) && GetMessageW(&msg, NULL, 0, 0)) {
            if (!IsDialogMessageW(hDlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        EnableWindow(m_hwnd, TRUE);
        SetForegroundWindow(m_hwnd);
    }

    while (!ctx.enteredUrl.empty() && (ctx.enteredUrl.front() == L' ' || ctx.enteredUrl.front() == L'\t')) ctx.enteredUrl.erase(ctx.enteredUrl.begin());
    while (!ctx.enteredUrl.empty() && (ctx.enteredUrl.back() == L' ' || ctx.enteredUrl.back() == L'\t' || ctx.enteredUrl.back() == L'\r' || ctx.enteredUrl.back() == L'\n')) ctx.enteredUrl.pop_back();

    if (!ctx.enteredUrl.empty()) {
        m_uiOverlay.ShowOSD(L"Resolving Stream URL...");
        std::wstring directUrl = ResolveStreamUrl(ctx.enteredUrl);
        if (!directUrl.empty()) {
            OpenFile(directUrl);
        }
    }
}

void CStarPlayerApp::ToggleQuickControlBox() {
    CQuickControlDialog::Toggle(m_hwnd, &m_playerEngine, &m_uiOverlay);
}

std::wstring CStarPlayerApp::ResolveStreamUrl(const std::wstring& inputUrl) {
    if (inputUrl.empty()) return L"";

    std::wstring lower = inputUrl;
    for (auto& c : lower) c = towlower(c);
    if (lower.find(L".m3u8") != std::wstring::npos ||
        lower.find(L".mpd") != std::wstring::npos ||
        lower.find(L".mp4") != std::wstring::npos ||
        lower.find(L".ts") != std::wstring::npos ||
        lower.find(L".mkv") != std::wstring::npos ||
        lower.find(L"rtsp://") == 0 ||
        lower.find(L"rtmp://") == 0) {
        return inputUrl;
    }

    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(NULL, exePath, MAX_PATH);
    std::filesystem::path appDir = std::filesystem::path(exePath).parent_path();
    std::filesystem::path ytdlp = appDir / L"yt-dlp.exe";
    if (!std::filesystem::exists(ytdlp)) {
        std::filesystem::path kmpYtdlp = L"C:\\StarPlayer\\KMP64_2026.7.24.12\\yt-dlp.exe";
        if (std::filesystem::exists(kmpYtdlp)) {
            ytdlp = kmpYtdlp;
        }
    }

    if (std::filesystem::exists(ytdlp)) {
        std::wstring cmd = L"\"" + ytdlp.wstring() + L"\" -g -f \"best[ext=mp4]/best\" --no-warnings --no-playlist \"" + inputUrl + L"\"";

        SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };
        HANDLE hRead = NULL, hWrite = NULL;
        if (CreatePipe(&hRead, &hWrite, &sa, 0)) {
            SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

            STARTUPINFOW si = { sizeof(STARTUPINFOW) };
            si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
            si.wShowWindow = SW_HIDE;
            si.hStdOutput = hWrite;
            si.hStdError = hWrite;

            PROCESS_INFORMATION pi = { 0 };
            std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
            cmdBuf.push_back(0);

            if (CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
                CloseHandle(hWrite);
                hWrite = NULL;

                WaitForSingleObject(pi.hProcess, 10000);

                char buffer[4096] = { 0 };
                DWORD bytesRead = 0;
                std::string outStr;
                while (ReadFile(hRead, buffer, sizeof(buffer) - 1, &bytesRead, NULL) && bytesRead > 0) {
                    buffer[bytesRead] = 0;
                    outStr += buffer;
                }

                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
                CloseHandle(hRead);

                size_t nl = outStr.find('\n');
                if (nl != std::string::npos) outStr = outStr.substr(0, nl);
                while (!outStr.empty() && (outStr.back() == '\r' || outStr.back() == ' ')) outStr.pop_back();

                if (!outStr.empty() && (outStr.find("http://") == 0 || outStr.find("https://") == 0)) {
                    return Utf8ToWide(outStr);
                }
            } else {
                if (hWrite) CloseHandle(hWrite);
                CloseHandle(hRead);
            }
        }
    }

    return inputUrl;
}

void CStarPlayerApp::OpenFile(const std::wstring& path, double startTime, float startVol, bool forceAutoPlay) {
    if (path.empty()) return;
    // Copy by value immediately: callers like PlayIndex(i) pass m_playlist[i] by const-ref,
    // and BuildPlaylistFromFolder() clears m_playlist below!
    std::wstring safePath = path;
    StopVideoComparison(); // a fresh file ends any A|B session
    SavePlaybackPosition();
    SaveBookmarks();
    m_currentFile = safePath;
    AddRecentFile(safePath);
    BuildPlaylistFromFolder(safePath);

    std::wstring fname = std::filesystem::path(safePath).filename().wstring();
    std::wstring title = L"StarPlayer - " + fname;
    SetWindowTextW(m_hwnd, title.c_str());
    m_uiOverlay.SetMediaTitle(fname);
    if (m_inTray) {
        ShowTrayNotification(L"StarPlayer - Loading", fname);
    }

    m_pendingStartTime = startTime;
    m_pendingStartVol = startVol;
    m_pendingAutoPlay = forceAutoPlay || m_autoPlayOnOpen;
    m_lastSlideTick = GetTickCount();

    m_uiOverlay.SetLoadingState(true, fname);
    m_uiOverlay.SetTimelineWaveform({});
    m_uiOverlay.SetVisible(true);
    InvalidateRect(m_hwnd, nullptr, FALSE);

    // Non-blocking async open on cancellable worker thread (zero UI freeze!)
    m_playerEngine.OpenMediaAsync(safePath.c_str(), m_hwnd, m_pendingAutoPlay, WM_APP_MEDIA_OPENED);
}

void CStarPlayerApp::OnAsyncMediaOpened(bool success) {
    m_uiOverlay.SetLoadingState(false);
    if (!success) {
        m_uiOverlay.ShowOSD(L"Failed to open media", 3000);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    LoadBookmarks();
    LoadLyricsForCurrentFile();
    m_uiOverlay.SetHWAccelName(m_playerEngine.GetHWAccelName());
    m_uiOverlay.SetHdrActive(m_playerEngine.GetVideoRenderer()->IsHdrContentDetected());
    if (m_pendingStartVol >= 0.0f) {
        m_playerEngine.SetVolume(m_pendingStartVol);
    }

    if (m_playerEngine.IsStillImage()) {
        MediaStats st = m_playerEngine.GetStats();
        wchar_t ib[128];
        swprintf_s(ib, L"Image Viewer (%dx%d) — Wheel/+/- Zoom, Alt+R Rotate, N/B Next/Prev", st.width, st.height);
        m_uiOverlay.ShowOSD(ib, 3200);
        m_lastSlideTick = GetTickCount();
    } else if (m_pendingAutoPlay) {
        m_playerEngine.Play();
        TriggerAutoDeinterlaceCheck();
    } else {
        m_uiOverlay.SetVisible(true);
        m_uiOverlay.ShowOSD(L"Loaded (Paused) — Click Play or Press Space", 3000);
    }

    double stSec = m_pendingStartTime;
    if (stSec <= 0.0 && !m_playerEngine.IsStillImage()) {
        stSec = CheckAndResumePlayback(m_currentFile);
    }
    if (stSec > 0.0 && m_playerEngine.GetDuration() > 1.0) {
        m_playerEngine.Seek(stSec / m_playerEngine.GetDuration());
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::LaunchBatchTranscoder() {
    CBatchTranscoderDialog::Show(m_hwnd, m_currentFile);
}

void CStarPlayerApp::LaunchVideoMerger(bool preloadPlaylist) {
    std::vector<std::wstring> initial;
    if (preloadPlaylist && !m_playlist.empty()) {
        initial = m_playlist;
    } else if (!m_currentFile.empty()) {
        initial.push_back(m_currentFile);
    }
    std::wstring mergedOut;
    CVideoMergerDialog::Show(m_hwnd, initial, m_playlist, &mergedOut);
    if (!mergedOut.empty()) {
        OpenFile(mergedOut, 0.0, 1.0f, false);
        m_uiOverlay.ShowOSD(L"Opened Merged Video: " + std::filesystem::path(mergedOut).filename().wstring(), 3000);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::ExportABSegmentLossless() {
    if (m_currentFile.empty() || m_playerEngine.GetDuration() <= 0.0) {
        m_uiOverlay.ShowOSD(L"Open a video first to export an A-B segment", 2200);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    double dur = m_playerEngine.GetDuration();
    double rA = m_playerEngine.GetLoopRatioA();
    double rB = m_playerEngine.GetLoopRatioB();
    if (rA < 0.0 || rB <= rA) {
        m_uiOverlay.ShowOSD(L"Set A-B range first with '[' and ']' keys", 2600);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    double sSec = rA * dur;
    double eSec = rB * dur;
    std::filesystem::path src(m_currentFile);
    std::wstring ext = src.extension().wstring();
    if (ext.empty()) ext = L".mp4";
    wchar_t tag[64];
    swprintf_s(tag, L"_cut_%02dm%02ds-%02dm%02ds",
               (int)sSec / 60, (int)sSec % 60, (int)eSec / 60, (int)eSec % 60);
    std::filesystem::path outP = src.parent_path() / (src.stem().wstring() + tag + ext);

    CutSegment seg;
    seg.startSec = sSec;
    seg.endSec = eSec;
    MergeOptions opts;
    opts.outputPath = outP.wstring();
    opts.createChapters = false;
    opts.includeAllStreams = true;
    opts.preserveMetadata = true;
    opts.faststartMp4 = true;

    m_uiOverlay.ShowOSD(L"Exporting lossless A-B clip...", 1500);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    MergeResult mr = CVideoMergerDialog::ExportCutSegmentsLossless(m_currentFile, { seg }, false, opts);
    if (mr.success) {
        wchar_t msg[256];
        swprintf_s(msg, L"Lossless Cut Saved: %s (%.1fs)",
                   outP.filename().wstring().c_str(), mr.totalDurationSec);
        m_uiOverlay.ShowOSD(msg, 3500);
    } else {
        m_uiOverlay.ShowOSD(L"Lossless Cut Failed: " + mr.error, 3500);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::RemoveABSectionLossless() {
    if (m_currentFile.empty() || m_playerEngine.GetDuration() <= 0.0) {
        m_uiOverlay.ShowOSD(L"Open a video first to cut out an A-B section", 2200);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    double dur = m_playerEngine.GetDuration();
    double rA = m_playerEngine.GetLoopRatioA();
    double rB = m_playerEngine.GetLoopRatioB();
    if (rA < 0.0 || rB <= rA) {
        m_uiOverlay.ShowOSD(L"Set A-B range to remove first with '[' and ']' keys", 2600);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    double sSec = rA * dur;
    double eSec = rB * dur;
    std::filesystem::path src(m_currentFile);
    std::wstring ext = src.extension().wstring();
    if (ext.empty()) ext = L".mp4";
    wchar_t tag[64];
    swprintf_s(tag, L"_removed_%02dm%02ds-%02dm%02ds",
               (int)sSec / 60, (int)sSec % 60, (int)eSec / 60, (int)eSec % 60);
    std::filesystem::path outP = src.parent_path() / (src.stem().wstring() + tag + ext);

    CutSegment seg;
    seg.startSec = sSec;
    seg.endSec = eSec;
    MergeOptions opts;
    opts.outputPath = outP.wstring();
    opts.createChapters = true;
    opts.includeAllStreams = true;
    opts.preserveMetadata = true;
    opts.faststartMp4 = true;

    m_uiOverlay.ShowOSD(L"Removing A-B section losslessly...", 1500);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    MergeResult mr = CVideoMergerDialog::ExportCutSegmentsLossless(m_currentFile, { seg }, true, opts);
    if (mr.success) {
        wchar_t msg[256];
        swprintf_s(msg, L"A-B Removed Losslessly: %s (%.1fs)",
                   outP.filename().wstring().c_str(), mr.totalDurationSec);
        m_uiOverlay.ShowOSD(msg, 3500);
    } else {
        m_uiOverlay.ShowOSD(L"Lossless Remove Failed: " + mr.error, 3500);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::OpenSecondarySubtitleDialog() {
    wchar_t szFile[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Subtitle Files (*.srt;*.vtt;*.ass;*.ssa)\0*.srt;*.vtt;*.ass;*.ssa\0All Files\0*.*\0";
    ofn.lpstrTitle = L"Load Secondary Subtitle Track (Dual-Subtitles)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        if (m_playerEngine.LoadSecondarySubtitleFile(szFile)) {
            m_uiOverlay.ShowOSD(L"Dual-Subtitles Active: " + std::filesystem::path(szFile).filename().wstring(), 3000);
        } else {
            m_uiOverlay.ShowOSD(L"Failed to parse secondary subtitle file", 2500);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool CStarPlayerApp::IsCurrentFileFavorite() const {
    if (m_currentFile.empty()) return false;
    HKEY hKey = NULL;
    bool found = false;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Favorites", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        for (int i = 0; i < 40; ++i) {
            wchar_t vn[20], val[MAX_PATH] = {};
            swprintf_s(vn, L"Fav%d", i);
            DWORD cb = sizeof(val);
            if (RegQueryValueExW(hKey, vn, nullptr, nullptr, (LPBYTE)val, &cb) == ERROR_SUCCESS) {
                if (_wcsicmp(val, m_currentFile.c_str()) == 0) { found = true; break; }
            }
        }
        RegCloseKey(hKey);
    }
    return found;
}

void CStarPlayerApp::ToggleFavoriteCurrentFile() {
    if (m_currentFile.empty()) {
        m_uiOverlay.ShowOSD(L"No media file open to favorite");
        return;
    }
    std::vector<std::wstring> favs;
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Favorites", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        for (int i = 0; i < 40; ++i) {
            wchar_t vn[20], val[MAX_PATH] = {};
            swprintf_s(vn, L"Fav%d", i);
            DWORD cb = sizeof(val);
            if (RegQueryValueExW(hKey, vn, nullptr, nullptr, (LPBYTE)val, &cb) == ERROR_SUCCESS && wcslen(val) > 0) {
                favs.push_back(val);
            }
        }
        RegCloseKey(hKey);
    }
    bool removed = false;
    for (auto it = favs.begin(); it != favs.end(); ) {
        if (_wcsicmp(it->c_str(), m_currentFile.c_str()) == 0) {
            it = favs.erase(it);
            removed = true;
        } else ++it;
    }
    if (!removed) {
        favs.insert(favs.begin(), m_currentFile);
        if (favs.size() > 40) favs.resize(40);
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Favorites");
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Favorites", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        for (size_t i = 0; i < favs.size(); ++i) {
            wchar_t vn[20];
            swprintf_s(vn, L"Fav%zu", i);
            RegSetValueExW(hKey, vn, 0, REG_SZ, (const BYTE*)favs[i].c_str(), (DWORD)((favs[i].size() + 1) * sizeof(wchar_t)));
        }
        RegCloseKey(hKey);
    }
    m_uiOverlay.ShowOSD(removed ? L"Removed from StarPlayer Library Favorites" : L"Added to StarPlayer Library Favorites");
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ToggleRemoteControlServer() {
    if (m_remoteServer.IsRunning()) {
        m_remoteServer.Stop();
        m_uiOverlay.ShowOSD(L"Wi-Fi Remote & Watch-Party Server: STOPPED", 3000);
    } else {
        if (m_remoteServer.Start(m_hwnd, 8765)) {
            std::wstring url = m_remoteServer.GetLocalLanUrl();
            std::wstring castUrl = m_remoteServer.GetSvpCastUrl();
            m_uiOverlay.ShowOSD(L"Wi-Fi Remote & SVPcast Running: " + url, 5000);
            MessageBoxW(m_hwnd,
                (L"StarPlayer Wi-Fi Remote, SVPcast & Watch-Party Host is running!\n\n"
                 L"Mobile Remote Control:\n" + url +
                 L"\n\nSVPcast Live HFR Video Stream (iOS / Android / Smart TV browser):\n" + castUrl +
                 L"\n\nOr enter this address in another PC's StarPlayer under\n"
                 L"Tools -> Join Watch-Party LAN Host to sync playback.").c_str(),
                L"StarPlayer Wi-Fi Remote & SVPcast", MB_OK | MB_ICONINFORMATION);
        } else {
            m_uiOverlay.ShowOSD(L"Failed to bind port 8765 for Wi-Fi Remote", 3000);
        }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::JoinWatchPartyPrompt() {
    if (m_remoteServer.IsWatchPartyClientRunning()) {
        m_remoteServer.StopWatchPartyClient();
        m_uiOverlay.ShowOSD(L"Disconnected from Watch-Party LAN Host", 3000);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    // Simple native prompt reusing UrlPromptWndProc
    UrlDialogContext ctx;
    ctx.hEdit = NULL;
    const wchar_t* SZ_WP_CLASS = L"StarPlayerWatchPartyPrompt";
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = UrlPromptWndProc;
    wc.hInstance = m_hInst;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = SZ_WP_CLASS;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassExW(&wc);

    HWND hDlg = CreateWindowExW(WS_EX_DLGMODALFRAME, SZ_WP_CLASS,
        L"Join Watch-Party LAN Host (e.g. 192.168.1.50:8765)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        0, 0, 480, 150, m_hwnd, NULL, m_hInst, &ctx);
    if (!hDlg) return;
    EnableWindow(m_hwnd, FALSE);
    MSG msg;
    while (IsWindow(hDlg) && GetMessageW(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            SendMessage(hDlg, WM_COMMAND, 1, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessage(hDlg, WM_COMMAND, 2, 0);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    EnableWindow(m_hwnd, TRUE);
    SetForegroundWindow(m_hwnd);
    if (!ctx.enteredUrl.empty()) {
        m_remoteServer.StartWatchPartyClient(m_hwnd, ctx.enteredUrl, 8765);
        m_uiOverlay.ShowOSD(L"Watch-Party Syncing with " + ctx.enteredUrl, 4000);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::UpdateKeepAwakeState() {
    bool needAwake = m_preventSleep && (m_playerEngine.IsPlaying() || CVideoRecorder::IsRecording() || CVideoRecorder::IsScreenCapture());
    if (needAwake != m_awakeActive) {
        m_awakeActive = needAwake;
        if (needAwake) {
            SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
        } else {
            SetThreadExecutionState(ES_CONTINUOUS);
        }
    }
}

void CStarPlayerApp::OpenCameraCardFolder() {
    BROWSEINFOW bi = {};
    bi.hwndOwner = m_hwnd;
    bi.lpszTitle = L"Select Camera Card / Rushes Folder (MXF, ProRes, XDROOT, CONTENTS, DCIM, BRAW, R3D)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return;
    wchar_t folder[MAX_PATH] = {};
    bool ok = SHGetPathFromIDListW(pidl, folder) != FALSE;
    CoTaskMemFree(pidl);
    if (!ok || !folder[0]) return;

    static const std::vector<std::wstring> proExts = {
        L".mxf", L".mov", L".m4v", L".mp4", L".mkv", L".prores", L".braw", L".r3d",
        L".ari", L".crm", L".gxf", L".lxf", L".dv", L".mts", L".m2ts", L".ts",
        L".avi", L".webm", L".wav", L".aiff", L".aif", L".caf", L".bwf", L".dng"
    };
    std::vector<std::wstring> found;
    try {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 folder, std::filesystem::directory_options::skip_permission_denied)) {
            if (!entry.is_regular_file()) continue;
            std::wstring ext = entry.path().extension().wstring();
            std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
            if (std::find(proExts.begin(), proExts.end(), ext) != proExts.end()) {
                found.push_back(entry.path().wstring());
            }
        }
    } catch (...) {}
    std::sort(found.begin(), found.end());
    if (found.empty()) {
        m_uiOverlay.ShowOSD(L"Camera Card: No media clips found in folder", 3000);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_playlist = found;
    m_playlistIndex = 0;
    m_uiOverlay.SetPlaylist(m_playlist, 0);
    OpenFile(m_playlist[0]);
    m_uiOverlay.ShowOSD(L"Camera Card Loaded: " + std::to_wstring(found.size()) + L" clips", 3500);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::GenerateEditingProxyAsync() {
    if (m_currentFile.empty()) {
        m_uiOverlay.ShowOSD(L"Open a video or MXF clip first to generate an editing proxy");
        return;
    }
    std::wstring src = m_currentFile;
    m_uiOverlay.ShowOSD(L"Generating 720p Editing Proxy (_Proxy.mov) in background...", 4000);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    HWND hTarget = m_hwnd;
    std::thread([src, hTarget]() {
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
        std::wstring outProxy, err;
        bool ok = CPlayerEngine::GenerateEditingProxy(src, outProxy, err);
        SetThreadExecutionState(ES_CONTINUOUS);
        if (IsWindow(hTarget)) {
            std::wstring msg = ok
                ? (L"Editing Proxy created:\n" + outProxy + L"\n\nUse Playback -> Switch Master / Editing Proxy anytime.")
                : (L"Proxy generation failed:\n" + err);
            MessageBoxW(hTarget, msg.c_str(), L"StarPlayer Editing Proxy", ok ? (MB_OK | MB_ICONINFORMATION) : (MB_OK | MB_ICONWARNING));
        }
    }).detach();
}

void CStarPlayerApp::ToggleMasterProxySwitch() {
    if (m_currentFile.empty()) return;
    double curPos = m_playerEngine.GetPosition();
    float curVol = m_playerEngine.GetVolume();
    if (!m_masterFileBeforeProxy.empty() && std::filesystem::exists(m_masterFileBeforeProxy)) {
        std::wstring master = m_masterFileBeforeProxy;
        m_masterFileBeforeProxy.clear();
        OpenFile(master, curPos, curVol);
        m_uiOverlay.ShowOSD(L"Switched to MASTER Original Media", 3000);
        return;
    }
    std::wstring proxy = CPlayerEngine::FindEditingProxy(m_currentFile);
    if (proxy.empty()) {
        m_uiOverlay.ShowOSD(L"No _Proxy.mov found — use Tools -> Generate Editing Proxy first", 3500);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_masterFileBeforeProxy = m_currentFile;
    OpenFile(proxy, curPos, curVol);
    m_uiOverlay.ShowOSD(L"Switched to Editing PROXY: " + std::filesystem::path(proxy).filename().wstring(), 3000);
}

void CStarPlayerApp::ExportEdlDialog() {
    if (m_currentFile.empty()) { m_uiOverlay.ShowOSD(L"Open a clip first to export EDL"); return; }
    std::filesystem::path p(m_currentFile);
    std::wstring defName = (p.parent_path() / (p.stem().wstring() + L".edl")).wstring();
    wchar_t szOut[MAX_PATH] = {};
    wcsncpy_s(szOut, defName.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFile = szOut;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"CMX 3600 Edit Decision List (*.edl)\0*.edl\0All Files\0*.*\0";
    ofn.lpstrDefExt = L"edl";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameW(&ofn)) {
        std::wstring err;
        if (m_playerEngine.ExportEdl(szOut, err)) {
            m_uiOverlay.ShowOSD(L"CMX 3600 EDL Exported: " + std::filesystem::path(szOut).filename().wstring(), 3500);
        } else {
            m_uiOverlay.ShowOSD(L"EDL Export Failed: " + err, 3500);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::ExportTranscriptDialog(int fmtKind) {
    if (m_currentFile.empty()) { m_uiOverlay.ShowOSD(L"Open a clip first to export transcript/notes"); return; }
    const wchar_t* ext = (fmtKind == 1) ? L".srt" : ((fmtKind == 2) ? L".json" : L".txt");
    const wchar_t* defExt = (fmtKind == 1) ? L"srt" : ((fmtKind == 2) ? L"json" : L"txt");
    std::filesystem::path p(m_currentFile);
    std::wstring defName = (p.parent_path() / (p.stem().wstring() + L"_transcript" + ext)).wstring();
    wchar_t szOut[MAX_PATH] = {};
    wcsncpy_s(szOut, defName.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFile = szOut;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = (fmtKind == 1) ? L"SubRip Transcript (*.srt)\0*.srt\0All Files\0*.*\0" :
                      (fmtKind == 2) ? L"KitSlate JSON Transcript & Notes (*.json)\0*.json\0All Files\0*.*\0" :
                                       L"Plain Text Transcript & Notes (*.txt)\0*.txt\0All Files\0*.*\0";
    ofn.lpstrDefExt = defExt;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameW(&ofn)) {
        std::wstring err;
        if (m_playerEngine.ExportTranscriptAndNotes(szOut, fmtKind, err)) {
            m_uiOverlay.ShowOSD(L"Exported: " + std::filesystem::path(szOut).filename().wstring(), 3500);
        } else {
            m_uiOverlay.ShowOSD(L"Export Failed: " + err, 3500);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::ShowSceneSearchSpotlight() {
    double jumpSec = 0.0;
    if (CSceneSearchDialog::Show(m_hwnd, &m_playerEngine, m_currentFile, jumpSec)) {
        double dur = m_playerEngine.GetDuration();
        if (dur > 0.1) {
            m_playerEngine.Seek(jumpSec / dur);
            m_uiOverlay.ShowOSD(L"Jumped to " + m_playerEngine.FormatSmpteTimecode(jumpSec), 2500);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

void CStarPlayerApp::ClaimCameraMxfAssociations() {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring report;
    SystemCodecs::ClaimCameraAndMxfDefaults(exePath, report);
    MessageBoxW(m_hwnd, report.c_str(), L"StarPlayer MXF & Camera File Associations", MB_OK | MB_ICONINFORMATION);
}

void CStarPlayerApp::BuildPlaylistFromFolder(const std::wstring& filePath) {
    m_playlist.clear();
    m_playlistIndex = -1;

    try {
        std::filesystem::path p(filePath);
        if (!std::filesystem::exists(p)) return;

        std::filesystem::path parent = p.parent_path();
        std::vector<std::wstring> validExts = {
            L".mp4", L".mkv", L".webm", L".avi", L".mov", L".flv", L".wmv", L".ts",
            L".rm", L".rmvb", L".ra", L".ram", L".rv", L".rpm",
            L".mp3", L".wav", L".flac", L".dsf", L".dff", L".m4a", L".aac", L".ogg", L".oga", L".opus",
            L".wma", L".ape", L".wv", L".wvc", L".mpc", L".mpp", L".tta", L".ofr", L".shn",
            L".mka", L".ac3", L".dts", L".m3u", L".m3u8", L".pls", L".xspf",
            L".mxf", L".qt", L".prores", L".braw", L".r3d", L".ari", L".crm", L".gxf", L".lxf",
            L".dv", L".dif", L".aif", L".aiff", L".aifc", L".caf", L".bwf", L".rf64", L".alac",
            L".webp", L".avif", L".heic", L".heif", L".jxl", L".gif", L".apng",
            L".png", L".jpg", L".jpeg", L".bmp", L".tif", L".tiff", L".psd", L".exr", L".qoi", L".dds",
            L".dng", L".cr2", L".cr3", L".nef", L".arw", L".raf", L".orf", L".rw2"
        };

        for (const auto& entry : std::filesystem::directory_iterator(parent)) {
            if (entry.is_regular_file()) {
                std::wstring ext = entry.path().extension().wstring();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
                if (std::find(validExts.begin(), validExts.end(), ext) != validExts.end()) {
                    m_playlist.push_back(entry.path().wstring());
                }
            }
        }
        std::sort(m_playlist.begin(), m_playlist.end());
        for (size_t i = 0; i < m_playlist.size(); i++) {
            if (m_playlist[i] == filePath) {
                m_playlistIndex = (int)i;
                break;
            }
        }
        m_uiOverlay.SetPlaylist(m_playlist, m_playlistIndex);
    } catch (...) {}
}

void CStarPlayerApp::PlayIndex(int index) {
    if (index >= 0 && index < (int)m_playlist.size()) {
        m_playlistIndex = index;
        m_uiOverlay.SetPlaylist(m_playlist, m_playlistIndex);
        OpenFile(m_playlist[index]);
        std::wstring name = std::filesystem::path(m_playlist[index]).filename().wstring();
        m_uiOverlay.ShowOSD(L"Playing: " + name);
    }
}

void CStarPlayerApp::NextTrack() {
    if (m_playlist.empty()) return;
    if (m_uiOverlay.GetRepeatMode() == CUIOverlay::REPEAT_ONE) {
        PlayIndex(m_playlistIndex);
        return;
    }
    int next = m_playlistIndex + 1;
    if (m_uiOverlay.IsShuffle() && m_playlist.size() > 1) {
        next = rand() % (int)m_playlist.size();
    } else if (next >= (int)m_playlist.size()) {
        if (m_uiOverlay.GetRepeatMode() == CUIOverlay::REPEAT_OFF) return;
        next = 0;
    }
    PlayIndex(next);
}

void CStarPlayerApp::PrevTrack() {
    if (m_playlist.empty()) return;
    int prev = (m_playlistIndex - 1 + (int)m_playlist.size()) % (int)m_playlist.size();
    PlayIndex(prev);
}

void CStarPlayerApp::ToggleAlwaysOnTop() {
    m_isAlwaysOnTop = !m_isAlwaysOnTop;
    SetWindowPos(m_hwnd, m_isAlwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    m_uiOverlay.ShowOSD(m_isAlwaysOnTop ? L"Always On Top: ON" : L"Always On Top: OFF");
}

void CStarPlayerApp::ToggleFullscreen() {
    if (!m_isFullscreen) {
        GetWindowRect(m_hwnd, &m_rcRestore);
        HMONITOR hMon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { sizeof(MONITORINFO) };
        GetMonitorInfo(hMon, &mi);

        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(m_hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        m_isFullscreen = true;
        ApplyFullscreenRefresh(); // MPC-HC-style refresh-rate matching
    } else {
        RestoreDisplayMode();
        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, m_rcRestore.left, m_rcRestore.top,
                     m_rcRestore.right - m_rcRestore.left, m_rcRestore.bottom - m_rcRestore.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        m_isFullscreen = false;
    }
}

struct MonitorCollector {
    std::vector<HMONITOR> list;
};

static BOOL CALLBACK EnumMonProc(HMONITOR hMon, HDC hdc, LPRECT rc, LPARAM dwData) {
    auto* coll = reinterpret_cast<MonitorCollector*>(dwData);
    coll->list.push_back(hMon);
    return TRUE;
}

std::vector<HMONITOR> CStarPlayerApp::GetMonitors() {
    MonitorCollector coll;
    EnumDisplayMonitors(nullptr, nullptr, EnumMonProc, reinterpret_cast<LPARAM>(&coll));
    return coll.list;
}

void CStarPlayerApp::CycleMultiMonitorFullscreen() {
    auto monitors = GetMonitors();
    if (monitors.empty()) {
        ToggleFullscreen();
        return;
    }

    if (monitors.size() == 1) {
        if (!m_isFullscreen) {
            ToggleFullscreen();
        } else {
            m_uiOverlay.ShowOSD(L"Single Display (Display 1)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    HMONITOR curMon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    int curIdx = 0;
    for (size_t i = 0; i < monitors.size(); i++) {
        if (monitors[i] == curMon) {
            curIdx = (int)i;
            break;
        }
    }

    int nextIdx = (curIdx + 1) % (int)monitors.size();
    MONITORINFO mi = { sizeof(MONITORINFO) };
    if (GetMonitorInfo(monitors[nextIdx], &mi)) {
        if (!m_isFullscreen) {
            GetWindowRect(m_hwnd, &m_rcRestore);
            m_isFullscreen = true;
        }

        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(m_hwnd, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);

        wchar_t osdMsg[64];
        swprintf_s(osdMsg, L"Fullscreen: Display %d of %zu", nextIdx + 1, monitors.size());
        m_uiOverlay.ShowOSD(osdMsg);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::OpenSubtitleFileDialog() {
    wchar_t szFile[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Subtitle Files (*.srt;*.vtt;*.ass;*.sub)\0*.srt;*.vtt;*.ass;*.ssa;*.sub\0All Files (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        if (m_playerEngine.LoadSubtitleFile(szFile)) {
            std::wstring fName = std::filesystem::path(szFile).filename().wstring();
            m_uiOverlay.ShowOSD(L"Subtitles Loaded: " + fName);
        } else {
            m_uiOverlay.ShowOSD(L"Failed to load subtitles");
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool CStarPlayerApp::HandleShortcut(WPARAM key, LPARAM lParam) {
    bool isCtrlDown = ((GetKeyState(VK_CONTROL) & 0x8000) != 0) || ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
    bool isShiftDown = ((GetKeyState(VK_SHIFT) & 0x8000) != 0) || ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);

    switch (key) {
    case VK_TAB:
        m_uiOverlay.ToggleStatsHUD();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'Q':
        m_playerEngine.AdjustBrightness(-5);
        { wchar_t b[32]; swprintf_s(b, L"Brightness: %d", m_playerEngine.GetBrightness()); m_uiOverlay.ShowOSD(b); }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'W':
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + W: Broadcast Video Scopes
            PostMessageW(m_hwnd, WM_COMMAND, 7352, 0);
            return true;
        }
        m_playerEngine.AdjustBrightness(+5);
        { wchar_t b[32]; swprintf_s(b, L"Brightness: %d", m_playerEngine.GetBrightness()); m_uiOverlay.ShowOSD(b); }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'R':
        if (isCtrlDown && isShiftDown) { // Ctrl+Shift+R: Record current source
            ToggleRecording();
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + R
            m_playerEngine.Rotate90();
            wchar_t rb[32]; swprintf_s(rb, L"Rotate: %d deg", m_playerEngine.GetRotationDegrees());
            m_uiOverlay.ShowOSD(rb);
        } else {
            m_playerEngine.AdjustContrast(+0.05f);
            wchar_t b[32]; swprintf_s(b, L"Contrast: %d%%", (int)(m_playerEngine.GetContrast() * 100));
            m_uiOverlay.ShowOSD(b);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'F':
        if (isCtrlDown) {
            m_playerEngine.ToggleFlipHorizontal();
            m_uiOverlay.ShowOSD(m_playerEngine.IsFlippedHorizontal() ? L"Flip Horizontal: ON" : L"Flip Horizontal: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isShiftDown) {
            CycleMultiMonitorFullscreen();
            return true;
        }
        ToggleFullscreen();
        return true;

    case 'T':
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) { // Ctrl+Alt+T: In-Taskbar Player Bar (TrayPlayer)
            ToggleTaskbarPlayerBar(false);
            return true;
        }
        if (isCtrlDown && isShiftDown) { // Ctrl+Shift+T: Sleep Timer
            ShowSleepTimerDialog();
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + T: Jump to Time
            JumpToTime();
            return true;
        }
        if (isCtrlDown) {
            TrimCurrentVideo();
            return true;
        }
        if (isShiftDown) { // Shift + T: CyberLink TrueTheater Lighting (CLEV)
            PixelShaderEffect cur = m_playerEngine.GetVideoRenderer()->GetPixelShader();
            PixelShaderEffect next = (cur == SHADER_TRUETHEATER_LIGHTING) ? SHADER_NONE : SHADER_TRUETHEATER_LIGHTING;
            m_playerEngine.GetVideoRenderer()->SetPixelShader(next);
            std::wstring osd = L"Pixel Shader: ";
            osd += m_playerEngine.GetVideoRenderer()->GetPixelShaderName();
            m_uiOverlay.ShowOSD(osd);
            m_uiOverlay.SetBraviaEngineMode(m_playerEngine.GetVideoRenderer()->GetPixelShaderName());
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        ToggleAlwaysOnTop();
        return true;

    case 'H':
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) { // Ctrl+Alt+H: JPLAY Hibernate Mode
            if (m_jplayHibernateActive) ExitJplayHibernateMode();
            else EnterJplayHibernateMode();
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + H: High-Visibility Large UI
            PostMessageW(m_hwnd, WM_COMMAND, 7232, 0);
            return true;
        }
        if (isCtrlDown && isShiftDown) {
            ShowChapterList();
            return true;
        }
        if (isCtrlDown) {
            MinimizeToTray();
            return true;
        }
        {
            const wchar_t* hwName = m_playerEngine.CycleHWAccel();
            std::wstring osd = L"Decoder: ";
            osd += hwName;
            m_uiOverlay.SetHWAccelName(m_playerEngine.GetHWAccelName());
            m_uiOverlay.ShowOSD(osd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }

    case 'D':
        if (isCtrlDown && isShiftDown) {
            ShowDownloadDialog();
            return true;
        }
        if (isCtrlDown) {
            m_userDeinterlaceSet = true; // manual choice disables auto-detection
            const wchar_t* deintName = m_playerEngine.GetVideoRenderer()->CycleDeinterlaceMode();
            std::wstring osd = L"Deinterlace: ";
            osd += deintName;
            m_uiOverlay.ShowOSD(osd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isShiftDown) {
            m_playerEngine.ToggleDialogueClarifier();
            m_uiOverlay.ShowOSD(m_playerEngine.IsDialogueClarifierEnabled() ? L"Dialogue Clarifier (CyberLink): ON" : L"Dialogue Clarifier: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + D: Dolby 3D Spatial Sound
            const wchar_t* modeName = m_playerEngine.CycleDolby3DMode();
            std::wstring osd = L"Dolby 3D Sound: ";
            osd += modeName;
            m_uiOverlay.ShowOSD(osd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        break;

    // KMPlayer & LosslessCut Pan & Scan Navigation
    case VK_OEM_PLUS: // '=' or '+' on main keyboard
    case VK_ADD:      // Numpad +
        if (isCtrlDown) {
            m_uiOverlay.ZoomInTimeline();
        } else {
            m_playerEngine.GetVideoRenderer()->AdjustZoom(+0.10f);
            wchar_t zb[32]; swprintf_s(zb, L"Zoom: %d%%", (int)(m_playerEngine.GetVideoRenderer()->GetZoomFactor() * 100));
            m_uiOverlay.ShowOSD(zb);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_OEM_MINUS: // '-' on main keyboard
    case VK_SUBTRACT:  // Numpad -
        if (isCtrlDown) {
            m_uiOverlay.ZoomOutTimeline();
        } else {
            m_playerEngine.GetVideoRenderer()->AdjustZoom(-0.10f);
            wchar_t zb[32]; swprintf_s(zb, L"Zoom: %d%%", (int)(m_playerEngine.GetVideoRenderer()->GetZoomFactor() * 100));
            m_uiOverlay.ShowOSD(zb);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case '0':
    case VK_NUMPAD0:
        if (isCtrlDown) { // Ctrl+0: Reset Video & Timeline Zoom
            m_playerEngine.GetVideoRenderer()->ResetPanAndScan();
            m_uiOverlay.ResetTimelineZoom();
            m_uiOverlay.ShowOSD(L"Zoom: 100% (Reset)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (key == '0' && !isShiftDown && (GetKeyState(VK_MENU) & 0x8000) == 0 && m_playerEngine.GetDuration() > 0.0) {
            m_playerEngine.Seek(0.0);
            m_uiOverlay.SetSeekPositionImmediate(0.0);
            m_uiOverlay.ShowOSD(L"Seek 0%  (00:00)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        break;

    case VK_NUMPAD5: // Numpad 5: Reset Zoom & Pan
        m_playerEngine.GetVideoRenderer()->ResetPanAndScan();
        m_uiOverlay.ShowOSD(L"Zoom: 100% (Reset)");
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_NUMPAD4: // Numpad 4: Pan Left
        m_playerEngine.GetVideoRenderer()->AdjustPan(-25, 0);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_NUMPAD6: // Numpad 6: Pan Right
        m_playerEngine.GetVideoRenderer()->AdjustPan(+25, 0);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_NUMPAD8: // Numpad 8: Pan Up
        m_playerEngine.GetVideoRenderer()->AdjustPan(0, -25);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_NUMPAD2: // Numpad 2: Pan Down
        m_playerEngine.GetVideoRenderer()->AdjustPan(0, +25);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'Y':
        if (isCtrlDown && isShiftDown) { // Ctrl+Shift+Y: Load lyrics file
            OpenLyricsFileDialog();
            return true;
        }
        if (isShiftDown) {
            m_playerEngine.ToggleCrystality();
            m_uiOverlay.ShowOSD(m_playerEngine.IsCrystalityEnabled() ? L"Audio Crystality: ON" : L"Audio Crystality: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        m_playerEngine.AdjustSaturation(+0.05f);
        { wchar_t b[32]; swprintf_s(b, L"Saturation: %d%%", (int)(m_playerEngine.GetSaturation() * 100)); m_uiOverlay.ShowOSD(b); }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'U':
        if (isCtrlDown && isShiftDown) { // Ctrl+Shift+U: Radio Browser
            ShowRadioBrowser();
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + U: Audio Artifact Smoother / De-Clicker
            m_playerEngine.ToggleAudioSmoother();
            m_uiOverlay.ShowOSD(m_playerEngine.IsAudioSmootherEnabled()
                ? L"Audio Artifact Smoother (De-Click): ON"
                : L"Audio Artifact Smoother (De-Click): OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isCtrlDown) {
            OpenUrlDialog();
            return true;
        }
        m_playerEngine.ResetColorAdjustments();
        m_uiOverlay.ShowOSD(L"Colors Reset (100%)");
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_OEM_4: // '[' key: Set Loop Point A (Ctrl+[: Set & Zoom In, Shift+[: Speed -0.25x)
        if (isCtrlDown) {
            m_playerEngine.SetLoopPointA();
            double secA = m_playerEngine.GetLoopRatioA() * m_playerEngine.GetDuration();
            if (secA >= 0.0) m_playerEngine.Seek(secA);
            m_uiOverlay.SetTimelineZoom(8.0f);
            m_uiOverlay.ShowOSD(L"Loop Point A Set [ (Zoomed 8x for Frame Precision)");
        } else if (isShiftDown) {
            m_playerEngine.SetSpeed(m_playerEngine.GetSpeed() - 0.25f);
            wchar_t sbuf[32]; swprintf_s(sbuf, L"Speed: %.2fx", m_playerEngine.GetSpeed());
            m_uiOverlay.ShowOSD(sbuf);
        } else {
            m_playerEngine.SetLoopPointA();
            m_uiOverlay.ShowOSD(L"Loop Point A Set [ (Z: Toggle Zoom, Ctrl+Z: Range)");
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_OEM_6: // ']' key: Set Loop Point B (Ctrl+]: Set & Zoom In, Shift+]: Speed +0.25x)
        if (isCtrlDown) {
            m_playerEngine.SetLoopPointB();
            double secB = m_playerEngine.GetLoopRatioB() * m_playerEngine.GetDuration();
            if (secB >= 0.0) m_playerEngine.Seek(secB);
            m_uiOverlay.SetTimelineZoom(8.0f);
            m_uiOverlay.ShowOSD(L"Loop Point B Set ] (Zoomed 8x for Frame Precision)");
        } else if (isShiftDown) {
            m_playerEngine.SetSpeed(m_playerEngine.GetSpeed() + 0.25f);
            wchar_t sbuf[32]; swprintf_s(sbuf, L"Speed: %.2fx", m_playerEngine.GetSpeed());
            m_uiOverlay.ShowOSD(sbuf);
        } else {
            m_playerEngine.SetLoopPointB();
            m_uiOverlay.ShowOSD(L"Loop Point B Set ] (Ctrl+Z: Zoom Range, Ctrl+T: Trim)");
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_OEM_5: // '\' key: Clear Loop (Ctrl+\: Clear Loop & Reset Timeline Zoom)
        m_playerEngine.ClearLoop();
        if (isCtrlDown) {
            m_uiOverlay.ResetTimelineZoom();
            m_uiOverlay.ShowOSD(L"A-B Loop Cleared & Timeline Zoom Reset (1x)");
        } else {
            m_uiOverlay.ShowOSD(L"A-B Loop Cleared");
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    case VK_SPACE:
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt+Space: Ask StarPlayer Spotlight & Scene Search
            ShowSceneSearchSpotlight();
            return true;
        }
    case 'P':
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) { // Ctrl+Alt+P: CyberLink PowerDVD TrueTheater Suite
            ShowTrueTheaterDialog();
            return true;
        }
        if (isCtrlDown) {
            const wchar_t* shaderName = m_playerEngine.GetVideoRenderer()->CyclePixelShader();
            std::wstring osd = L"Pixel Shader: ";
            osd += shaderName;
            m_uiOverlay.ShowOSD(osd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (key == L'P' && isShiftDown) { // Shift+P: pitch preservation
            m_playerEngine.TogglePitchPreserve();
            m_uiOverlay.ShowOSD(m_playerEngine.IsPitchPreserveEnabled()
                                ? L"Pitch Preservation: ON (WSOLA)"
                                : L"Pitch Preservation: OFF (Tape Mode)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        m_playerEngine.TogglePlay();
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'O':
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + O: Cycle SVPlight Outer Lighting
            SvpConfig cfg = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            cfg.outerLightMode = (SvpOuterLightMode)(((int)cfg.outerLightMode + 1) % (int)SVP_LIGHT_COUNT);
            if (cfg.outerLightMode != SVP_LIGHT_OFF && cfg.blackBarsMode == SVP_BB_OFF) {
                cfg.blackBarsMode = SVP_BB_DETECT_ONLY;
            }
            ApplySvpConfig(cfg, true);
            return true;
        }
        if (isCtrlDown) {
            wchar_t szFile[MAX_PATH] = {};
            OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
            ofn.hwndOwner = m_hwnd;
            ofn.lpstrFile = szFile;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"All Supported Media, MXF, DSD & Images\0*.mp4;*.mkv;*.webm;*.avi;*.mov;*.qt;*.mxf;*.prores;*.braw;*.r3d;*.ari;*.crm;*.gxf;*.lxf;*.dv;*.flv;*.wmv;*.ts;*.m2ts;*.mts;*.vob;*.ogv;*.3gp;*.3g2;*.f4v;*.m4v;*.mpg;*.mpeg;*.rm;*.rmvb;*.ra;*.ram;*.rv;*.rpm;*.mp3;*.wav;*.aif;*.aiff;*.caf;*.bwf;*.flac;*.dsf;*.dff;*.m4a;*.aac;*.ogg;*.oga;*.opus;*.wma;*.ape;*.wv;*.mpc;*.mpp;*.tta;*.ofr;*.shn;*.wvc;*.mka;*.ac3;*.dts;*.dtshd;*.eac3;*.m3u;*.m3u8;*.pls;*.xspf;*.webp;*.avif;*.heic;*.heif;*.jxl;*.gif;*.apng;*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.psd;*.exr;*.qoi;*.dds;*.dng;*.cr2;*.cr3;*.nef;*.arw\0Cinema, Camera & MXF Files\0*.mxf;*.mov;*.qt;*.m4v;*.prores;*.braw;*.r3d;*.ari;*.crm;*.gxf;*.lxf;*.dv;*.mts;*.m2ts;*.dng;*.aiff;*.aif;*.caf;*.bwf\0Video Files\0*.mp4;*.mkv;*.webm;*.avi;*.mov;*.flv;*.wmv;*.ts;*.m2ts;*.mts;*.vob;*.ogv;*.3gp;*.3g2;*.f4v;*.rm;*.rmvb;*.rv\0Audio, Lossless & DSD Files\0*.mp3;*.wav;*.aif;*.aiff;*.caf;*.bwf;*.flac;*.dsf;*.dff;*.m4a;*.aac;*.ogg;*.oga;*.opus;*.wma;*.ape;*.wv;*.mpc;*.mpp;*.tta;*.ofr;*.shn;*.wvc;*.mka;*.ac3;*.dts;*.dtshd;*.eac3;*.ra;*.ram\0Images & Camera RAW\0*.webp;*.avif;*.heic;*.heif;*.jxl;*.gif;*.apng;*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.psd;*.exr;*.qoi;*.dds;*.dng;*.cr2;*.cr3;*.nef;*.arw\0All Files (*.*)\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) {
                OpenFile(szFile);
            }
            return true;
        }
        // Unmodified 'O': NLE / KitSlate Mark Out Point (Select B)
        m_playerEngine.SetLoopPointB();
        m_uiOverlay.ShowOSD(L"Mark Out [O]: " + m_playerEngine.FormatSmpteTimecode(m_playerEngine.GetPosition()));
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'K':
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + K: Karaoke / Vocal Remover
            PostMessageW(m_hwnd, WM_COMMAND, 7347, 0);
            return true;
        }
        if (isCtrlDown) {
            ToggleQuickControlBox(); // QuickTime Pro A/V Controls (Ctrl+K)
            return true;
        }
        m_uiOverlay.CycleSkin();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'N':
        if (isCtrlDown) {
            PixelShaderEffect cur = m_playerEngine.GetVideoRenderer()->GetPixelShader();
            PixelShaderEffect next = (cur == SHADER_3DNR) ? SHADER_NONE : SHADER_3DNR;
            m_playerEngine.GetVideoRenderer()->SetPixelShader(next);
            std::wstring osd = L"Video 3DNR: ";
            osd += m_playerEngine.GetVideoRenderer()->GetPixelShaderName();
            m_uiOverlay.ShowOSD(osd);
            m_uiOverlay.SetBraviaEngineMode(m_playerEngine.GetVideoRenderer()->GetPixelShaderName());
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isShiftDown) {
            m_playerEngine.ToggleNormalizer();
            m_uiOverlay.ShowOSD(m_playerEngine.IsNormalizerEnabled() ? L"Audio Normalizer: ON" : L"Audio Normalizer: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        NextTrack();
        return true;

    case 'B':
        if (isCtrlDown && isShiftDown) { // Ctrl+Shift+B: Bookmark Manager
            ShowBookmarkManager();
            return true;
        }
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) { // Ctrl+Alt+B: named bookmark
            AddNamedBookmark();
            return true;
        }
        if (isCtrlDown) {
            ToggleBossKey();
            return true;
        }
        if (isShiftDown) {
            PixelShaderEffect cur = m_playerEngine.GetVideoRenderer()->GetPixelShader();
            PixelShaderEffect next;
            if (cur == SHADER_BRAVIA_ENGINE) next = SHADER_BRAVIA_ENGINE_2;
            else if (cur == SHADER_BRAVIA_ENGINE_2) next = SHADER_X_REALITY;
            else if (cur == SHADER_X_REALITY) next = SHADER_NONE;
            else next = SHADER_BRAVIA_ENGINE;
            m_playerEngine.GetVideoRenderer()->SetPixelShader(next);
            std::wstring osd = L"Sony BRAVIA Engine: ";
            osd += m_playerEngine.GetVideoRenderer()->GetPixelShaderName();
            m_uiOverlay.ShowOSD(osd);
            m_uiOverlay.SetBraviaEngineMode(m_playerEngine.GetVideoRenderer()->GetPixelShaderName());
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        PrevTrack();
        return true;

    case VK_ESCAPE:
        if (m_isFullscreen) {
            ToggleFullscreen();
            return true;
        }
        break;

    case VK_F11:
        ToggleFullscreen();
        return true;

    case VK_RETURN:
        ToggleFullscreen();
        return true;

    case VK_OEM_COMMA:
        if (isShiftDown) {
            m_playerEngine.AdjustSubtitleSync(-500);
            wchar_t sb[32]; swprintf_s(sb, L"Sub Sync: %+.2fs", m_playerEngine.GetSubtitleSyncOffsetMs() / 1000.0);
            m_uiOverlay.ShowOSD(sb);
        } else {
            m_playerEngine.StepFrame(-1);
            m_uiOverlay.ShowOSD(L"Step -1 Frame");
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_OEM_PERIOD:
        if (isShiftDown) {
            m_playerEngine.AdjustSubtitleSync(+500);
            wchar_t sb[32]; swprintf_s(sb, L"Sub Sync: %+.2fs", m_playerEngine.GetSubtitleSyncOffsetMs() / 1000.0);
            m_uiOverlay.ShowOSD(sb);
        } else {
            m_playerEngine.StepFrame(+1);
            m_uiOverlay.ShowOSD(L"Step +1 Frame");
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_PRIOR: // PageUp
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            m_uiOverlay.AdjustSubtitleFontSize(+2);
            wchar_t fb[32]; swprintf_s(fb, L"Subtitle Size: %dpt", m_uiOverlay.GetSubtitleFontSize());
            m_uiOverlay.ShowOSD(fb);
        } else {
            m_playerEngine.SeekPrevMarker();
            std::wstring jn = m_playerEngine.GetLastJumpBookmarkName();
            m_uiOverlay.ShowOSD(jn.empty() ? std::wstring(L"Jump: Previous Marker")
                                           : L"Bookmark: " + jn);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_NEXT: // PageDown
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            m_uiOverlay.AdjustSubtitleFontSize(-2);
            wchar_t fb[32]; swprintf_s(fb, L"Subtitle Size: %dpt", m_uiOverlay.GetSubtitleFontSize());
            m_uiOverlay.ShowOSD(fb);
        } else {
            m_playerEngine.SeekNextMarker();
            std::wstring jn = m_playerEngine.GetLastJumpBookmarkName();
            m_uiOverlay.ShowOSD(jn.empty() ? std::wstring(L"Jump: Next Marker")
                                           : L"Bookmark: " + jn);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'S':
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) { // Ctrl+Alt+S: SVP SmoothVideo Control Panel
            ShowSvpControlDialog();
            return true;
        }
        if (isCtrlDown) {
            if (isShiftDown) { // Ctrl+Shift+S: online subtitle search
                SearchSubtitlesOnline();
                return true;
            }
            std::wstring saved;
            if (m_playerEngine.CaptureSnapshot(saved)) {
                m_uiOverlay.ShowOSD(L"Snapshot Saved & Copied to Clipboard");
            }
            m_uiOverlay.SetVisible(true);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isShiftDown) { // Shift + S: CyberLink Headphone 3D Virtual Surround (CLHP)
            m_playerEngine.ToggleVirtualSurround();
            m_uiOverlay.ShowOSD(m_playerEngine.IsVirtualSurroundEnabled() ? L"Headphone 3D Virtual Surround (CLHP): ON" : L"Headphone Surround: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + S: Stabilize Shaky Footage (EIS)
            const wchar_t* stabName = m_playerEngine.CycleStabilizationMode();
            std::wstring osd = L"Video Stabilization: ";
            osd += stabName;
            m_uiOverlay.ShowOSD(osd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        break;

    case 'A':
        if (isCtrlDown && isShiftDown) {
            RipAudioTrack();
            return true;
        }
        if (isShiftDown) {
            m_playerEngine.ToggleVoiceEmphasis();
            m_uiOverlay.ShowOSD(m_playerEngine.IsVoiceEmphasisEnabled() ? L"Voice Emphasis: ON" : L"Voice Emphasis: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + A
            const wchar_t* arName = m_playerEngine.GetVideoRenderer()->CycleAspectRatioMode();
            std::wstring osd = L"Aspect Ratio: ";
            osd += arName;
            m_uiOverlay.ShowOSD(osd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        {
            int track = m_playerEngine.CycleAudioTrack();
            wchar_t b[32]; swprintf_s(b, L"Audio Track %d/%d", track, m_playerEngine.GetAudioTrackCount());
            m_uiOverlay.ShowOSD(b);
            m_uiOverlay.SetVisible(true);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }

    case 'Z':
        if (isCtrlDown || ((GetKeyState(VK_MENU) & 0x8000) != 0)) { // Ctrl+Z or Alt+Z: Zoom Timeline to Trim Selection
            if (m_playerEngine.HasLoopA() || m_playerEngine.HasLoopB()) {
                double startSec = m_playerEngine.HasLoopA() ? (m_playerEngine.GetLoopRatioA() * m_playerEngine.GetDuration()) : 0.0;
                double endSec = m_playerEngine.HasLoopB() ? (m_playerEngine.GetLoopRatioB() * m_playerEngine.GetDuration()) : m_playerEngine.GetDuration();
                if (m_playerEngine.HasLoopA()) m_playerEngine.Seek(m_playerEngine.GetLoopRatioA());
                m_uiOverlay.ZoomToRange(startSec, endSec);
            } else {
                m_uiOverlay.ToggleTimelineZoom();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isShiftDown) {
            m_playerEngine.AdjustAudioSync(+50);
            wchar_t b[32]; swprintf_s(b, L"Audio Sync: %+lldms", m_playerEngine.GetAudioSyncOffsetMs());
            m_uiOverlay.ShowOSD(b);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        m_uiOverlay.ToggleTimelineZoom();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'X':
        if (isCtrlDown && isShiftDown) {
            ExportABSegmentLossless();
            return true;
        }
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) {
            RemoveABSectionLossless();
            return true;
        }
        if (isShiftDown) {
            m_playerEngine.AdjustAudioSync(-50);
            wchar_t b[32]; swprintf_s(b, L"Audio Sync: %+lldms", m_playerEngine.GetAudioSyncOffsetMs());
            m_uiOverlay.ShowOSD(b);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        break;

    case 'C':
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) { // Ctrl+Alt+C: PowerDVD TV / 10-Foot Cinema Mode
            TogglePowerDvdTvMode();
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt+C: VLC Cycle Video Crop Preset
            const wchar_t* cname = m_playerEngine.GetVideoRenderer()->CycleVlcCropMode();
            m_uiOverlay.ShowOSD(std::wstring(L"VLC Crop: ") + cname);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isCtrlDown) {
            if (isShiftDown) {
                CopyFileToClipboard();
                return true;
            }
            if (m_playerEngine.CopyFrameToClipboard()) {
                m_uiOverlay.ShowOSD(L"Frame Copied to Clipboard (Ctrl+C)");
            } else {
                CopyFileToClipboard();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isShiftDown) {
            m_playerEngine.ResetAudioSync();
            m_uiOverlay.ShowOSD(L"Audio Sync Reset (0ms)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        {
            const wchar_t* filterName = m_playerEngine.GetVideoRenderer()->CycleColorFilter();
            std::wstring osd = L"Color Filter: ";
            osd += filterName;
            m_uiOverlay.ShowOSD(osd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }

    case 'V':
        if (isCtrlDown && isShiftDown) { // Ctrl+Shift+V: Fullscreen visualizer
            ToggleFullscreenVisualizer();
            return true;
        }
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) { // Ctrl+Alt+V: next preset
            CycleVisualizerPreset();
            return true;
        }
        if (isCtrlDown) {
            m_uiOverlay.ToggleVisualizer();
            m_uiOverlay.ShowOSD(m_uiOverlay.IsVisualizerEnabled() ? L"Audio Spectrum Visualizer: ON" : L"Audio Spectrum Visualizer: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isShiftDown) {
            std::wstring subStreamName = m_playerEngine.CycleSubtitleStream();
            std::wstring osd = L"Subtitle Track: " + subStreamName;
            m_uiOverlay.ShowOSD(osd);
            m_uiOverlay.SetVisible(true);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + V
            COLORREF c = m_uiOverlay.CycleSubtitleColor();
            std::wstring cName = (c == RGB(255, 255, 255)) ? L"White" :
                                 (c == RGB(255, 220, 0)) ? L"Cinema Yellow" :
                                 (c == RGB(0, 220, 255)) ? L"Cyan Blue" : L"Custom";
            m_uiOverlay.ShowOSD(L"Subtitle Color: " + cName);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        m_playerEngine.ToggleSubtitles();
        m_uiOverlay.ShowOSD(m_playerEngine.AreSubtitlesEnabled() ? L"Subtitles ON" : L"Subtitles OFF");
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'E':
        if (isCtrlDown && isShiftDown) { // Ctrl+Shift+E: VLC Video/Audio Effects, 360 VR & Sync
            ShowVlcEffectsDialog();
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0 && isCtrlDown) { // Ctrl+Alt+E: JPEG snapshot
            std::wstring saved;
            if (m_playerEngine.CaptureSnapshotEx(saved, true)) {
                m_uiOverlay.ShowOSD(L"JPEG Snapshot: " + std::filesystem::path(saved).filename().wstring());
            } else {
                m_uiOverlay.ShowOSD(L"Snapshot Failed");
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + E: Burst frame capture
            CaptureBurstFrames();
            return true;
        }
        if (isCtrlDown) {
            if (isShiftDown) {
                RevealInExplorer();
                return true;
            }
            std::wstring savedPath;
            if (m_playerEngine.CaptureSnapshot(savedPath)) {
                std::wstring fn = std::filesystem::path(savedPath).filename().wstring();
                m_uiOverlay.ShowOSD(L"Snapshot Saved: " + fn);
            } else {
                m_uiOverlay.ShowOSD(L"Snapshot Failed");
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if (isShiftDown) {
            m_playerEngine.CycleEqualizer();
            wchar_t eqb[64];
            swprintf_s(eqb, L"Equalizer: %s", m_playerEngine.GetEqualizerPresetName());
            m_uiOverlay.ShowOSD(eqb);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        m_playerEngine.AdjustContrast(-0.05f);
        { wchar_t b[32]; swprintf_s(b, L"Contrast: %d%%", (int)(m_playerEngine.GetContrast() * 100)); m_uiOverlay.ShowOSD(b); }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'J':
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) { // Ctrl+Alt+J: JPLAY Audiophile Panel
            ShowJplaySettingsDialog();
            return true;
        }
        if (isCtrlDown) {
            ShowMediaInfo(); // QuickTime Pro Movie Properties (Ctrl+J)
            return true;
        }
        m_playerEngine.StepFrame(-1);
        m_uiOverlay.ShowOSD(L"QuickTime Shuttle: -1 Frame");
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'L':
        if (isCtrlDown && isShiftDown && (GetKeyState(VK_MENU) & 0x8000) == 0) {
            // Keep Ctrl+Shift+L for Palindrome Loop; use Ctrl+Alt+L for VLC Messages & MFT/WIC Log
        }
        if (isCtrlDown && (GetKeyState(VK_MENU) & 0x8000) != 0) { // Ctrl+Alt+L: VLC Messages & Codec Log
            ShowVlcMessagesLog();
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + L: Smart Media Library
            ShowSmartLibraryDialog();
            return true;
        }
        if (isCtrlDown) {
            if (isShiftDown) {
                m_playerEngine.TogglePalindromeLoop();
                m_uiOverlay.ShowOSD(m_playerEngine.IsPalindromeLoop() ? L"QuickTime Loop: Palindrome (Bounce)" : L"QuickTime Loop: Standard");
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return true;
            }
            TogglePlaylistDrawer(); // Ctrl + L: Playlist/Queue Drawer
            return true;
        }
        m_playerEngine.StepFrame(+1);
        m_uiOverlay.ShowOSD(L"QuickTime Shuttle: +1 Frame");
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_F6:
    case VK_F8:
        TogglePlaylistDrawer();
        return true;

    case 'M':
        if (isCtrlDown && isShiftDown) { // Ctrl+Shift+M: LosslessCut-style Video Merger
            LaunchVideoMerger(false);
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + M: SVP Demo Mode Split-Screen
            SvpConfig cfg = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            cfg.demoSplit = !cfg.demoSplit;
            if (cfg.demoSplit) cfg.enabled = true;
            ApplySvpConfig(cfg, true);
            return true;
        }
        if (isCtrlDown) {
            PixelShaderEffect cur = m_playerEngine.GetVideoRenderer()->GetPixelShader();
            PixelShaderEffect next = (cur == SHADER_TEMPORAL_DENOISE) ? SHADER_NONE : SHADER_TEMPORAL_DENOISE;
            m_playerEngine.GetVideoRenderer()->SetPixelShader(next);
            std::wstring osd = L"Video Denoise: ";
            osd += m_playerEngine.GetVideoRenderer()->GetPixelShaderName();
            m_uiOverlay.ShowOSD(osd);
            m_uiOverlay.SetBraviaEngineMode(m_playerEngine.GetVideoRenderer()->GetPixelShaderName());
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        m_playerEngine.ToggleMute();
        m_uiOverlay.ShowOSD(m_playerEngine.IsMuted() ? L"Muted" : L"Unmuted");
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case 'G':
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + G
            ToggleQuickControlBox();
            return true;
        }
        if (isCtrlDown) {
            if (isShiftDown) {
                ExportAnimatedGif();
            } else {
                GenerateStoryboard();
            }
            return true;
        }
        if (isShiftDown) { // Shift + G: Sonic CinePlayer 35mm Celluloid Film Grain
            PixelShaderEffect cur = m_playerEngine.GetVideoRenderer()->GetPixelShader();
            PixelShaderEffect next = (cur == SHADER_35MM_FILM_GRAIN) ? SHADER_NONE : SHADER_35MM_FILM_GRAIN;
            m_playerEngine.GetVideoRenderer()->SetPixelShader(next);
            std::wstring osd = L"Pixel Shader: ";
            osd += m_playerEngine.GetVideoRenderer()->GetPixelShaderName();
            m_uiOverlay.ShowOSD(osd);
            m_uiOverlay.SetBraviaEngineMode(m_playerEngine.GetVideoRenderer()->GetPixelShaderName());
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        break;

    case 'I':
        if (isCtrlDown) {
            ShowMediaInfo();
            return true;
        }
        // Unmodified 'I': NLE / KitSlate Mark In Point (Select A)
        m_playerEngine.SetLoopPointA();
        m_uiOverlay.ShowOSD(L"Mark In [I]: " + m_playerEngine.FormatSmpteTimecode(m_playerEngine.GetPosition()));
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_F1:
        if (isCtrlDown) {
            ShowMediaInfo();
        } else {
            CTutorialDialog::Show(m_hwnd);
        }
        return true;

    case VK_F5:
        ToggleQuickControlBox();
        return true;

    case VK_F2:
        RenameCurrentFile();
        return true;

    case VK_F3:
        ShowEqEditor(); // 10-Band Equalizer Editor (documented shortcut, now real)
        return true;

    case VK_F4:
        m_uiOverlay.ToggleVideoPeek();
        m_uiOverlay.ShowOSD(m_uiOverlay.IsVideoPeekVisible() ? L"Video Peek Filmstrip: ON" : L"Video Peek Filmstrip: OFF");
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_DELETE:
        DeleteCurrentFile();
        return true;

    case VK_BACK:
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt+Backspace: PowerDVD Say-It-Again (-6s + Dialogue Boost)
            TriggerPowerDvdSayItAgain();
            return true;
        }
        m_playerEngine.SetSpeed(1.0f);
        m_uiOverlay.ShowOSD(L"Speed 1.0x");
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_HOME:
        if (m_playerEngine.GetDuration() > 0.0) {
            m_playerEngine.Seek(0.0);
            m_uiOverlay.SetSeekPositionImmediate(0.0);
            m_uiOverlay.ShowOSD(L"Seek: 00:00 (Start)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return true;

    case VK_END:
        if (m_playerEngine.GetDuration() > 0.0) {
            double dur = m_playerEngine.GetDuration();
            double target = (std::max)(0.0, dur - 1.0);
            m_playerEngine.Seek(target / dur);
            m_uiOverlay.SetSeekPositionImmediate(target);
            m_uiOverlay.ShowOSD(L"Seek: Near End");
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return true;

    case '1': case '2': case '3': case '4':
    case '5': case '6': case '7': case '8': case '9':
        if (!isCtrlDown && !isShiftDown && (GetKeyState(VK_MENU) & 0x8000) == 0 && m_playerEngine.GetDuration() > 0.0) {
            int digit = (int)(key - '0');
            double r = digit * 0.10;
            double dur = m_playerEngine.GetDuration();
            m_playerEngine.Seek(r);
            m_uiOverlay.SetSeekPositionImmediate(r * dur);
            int sec = (int)(r * dur);
            wchar_t sb[48];
            swprintf_s(sb, L"Seek %d%%  (%02d:%02d)", digit * 10, sec / 60, sec % 60);
            m_uiOverlay.ShowOSD(sb);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        break;

    case VK_LEFT: {
        double delta = (isCtrlDown && isShiftDown) ? -60.0 : (isCtrlDown ? -30.0 : (isShiftDown ? -1.0 : -5.0));
        if (m_playerEngine.GetDuration() > 0.0) {
            m_playerEngine.SeekRelative(delta);
            double pos = m_playerEngine.GetPosition();
            m_uiOverlay.SetSeekPositionImmediate(pos);
            int pSec = (int)pos, dSec = (int)m_playerEngine.GetDuration();
            wchar_t sb[64];
            swprintf_s(sb, L"Seek %.0fs  (%02d:%02d / %02d:%02d)", delta, pSec / 60, pSec % 60, dSec / 60, dSec % 60);
            m_uiOverlay.ShowOSD(sb, 1200);
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }

    case VK_RIGHT: {
        double delta = (isCtrlDown && isShiftDown) ? +60.0 : (isCtrlDown ? +30.0 : (isShiftDown ? +1.0 : +5.0));
        if (m_playerEngine.GetDuration() > 0.0) {
            m_playerEngine.SeekRelative(delta);
            double pos = m_playerEngine.GetPosition();
            m_uiOverlay.SetSeekPositionImmediate(pos);
            int pSec = (int)pos, dSec = (int)m_playerEngine.GetDuration();
            wchar_t sb[64];
            swprintf_s(sb, L"Seek +%.0fs  (%02d:%02d / %02d:%02d)", delta, pSec / 60, pSec % 60, dSec / 60, dSec % 60);
            m_uiOverlay.ShowOSD(sb, 1200);
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }

    case VK_UP:
        if (isCtrlDown) { // LosslessCut Timeline Zoom In
            m_uiOverlay.ZoomInTimeline();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            m_uiOverlay.AdjustSubtitlePosition(+10);
            wchar_t pb[32]; swprintf_s(pb, L"Subtitle Pos: %+dpx", m_uiOverlay.GetSubtitlePosition());
            m_uiOverlay.ShowOSD(pb);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        m_playerEngine.VolumeChange(+0.05f);
        m_uiOverlay.SetPlaybackState(
            m_playerEngine.IsPlaying(), m_playerEngine.IsMuted(), m_playerEngine.GetVolume(),
            m_playerEngine.GetPosition(), m_playerEngine.GetDuration(), m_playerEngine.GetSpeed());
        {
            wchar_t vb[32]; swprintf_s(vb, L"Volume: %d%%", (int)(m_playerEngine.GetVolume() * 100.0f + 0.5f));
            m_uiOverlay.ShowOSD(vb, 1200);
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;

    case VK_DOWN:
        if (isCtrlDown) { // LosslessCut Timeline Zoom Out
            m_uiOverlay.ZoomOutTimeline();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            m_uiOverlay.AdjustSubtitlePosition(-10);
            wchar_t pb[32]; swprintf_s(pb, L"Subtitle Pos: %+dpx", m_uiOverlay.GetSubtitlePosition());
            m_uiOverlay.ShowOSD(pb);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        m_playerEngine.VolumeChange(-0.05f);
        m_uiOverlay.SetPlaybackState(
            m_playerEngine.IsPlaying(), m_playerEngine.IsMuted(), m_playerEngine.GetVolume(),
            m_playerEngine.GetPosition(), m_playerEngine.GetDuration(), m_playerEngine.GetSpeed());
        {
            wchar_t vb[32]; swprintf_s(vb, L"Volume: %d%%", (int)(m_playerEngine.GetVolume() * 100.0f + 0.5f));
            m_uiOverlay.ShowOSD(vb, 1200);
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }
    return false;
}

LRESULT CALLBACK CStarPlayerApp::WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    CStarPlayerApp* pThis = nullptr;
    if (uMsg == WM_NCCREATE) {
        CREATESTRUCT* cs = reinterpret_cast<CREATESTRUCT*>(lParam);
        pThis = reinterpret_cast<CStarPlayerApp*>(cs->lpCreateParams);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pThis));
    } else {
        pThis = reinterpret_cast<CStarPlayerApp*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    }

    if (pThis) {
        return pThis->HandleMessage(hwnd, uMsg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

LRESULT CStarPlayerApp::HandleMessage(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (m_taskbar.GetTaskbarCreatedMsg() != 0 && uMsg == m_taskbar.GetTaskbarCreatedMsg()) {
        m_taskbar.OnTaskbarCreated();
        return 0;
    }
    switch (uMsg) {
    case WM_APP_MEDIA_OPENED: {
        OnAsyncMediaOpened(wParam != 0);
        return 0;
    }
    case CSvpControlDialog::WM_SVPCODE_DONE: {
        std::wstring* pPath = reinterpret_cast<std::wstring*>(lParam);
        std::wstring outPath = pPath ? *pPath : L"";
        delete pPath;
        if (wParam != 0 && !outPath.empty()) {
            m_uiOverlay.ShowOSD(L"SVPcode HFR Conversion Complete: " +
                std::filesystem::path(outPath).filename().wstring(), 4500);
            if (MessageBoxW(m_hwnd,
                    (L"SVPcode optical-flow HFR conversion finished!\n\nSaved to:\n" + outPath +
                     L"\n\nOpen the new high-frame-rate video now?").c_str(),
                    L"SVPcode HFR Transcoder", MB_YESNO | MB_ICONINFORMATION) == IDYES) {
                OpenFile(outPath);
            }
        } else {
            m_uiOverlay.ShowOSD(L"SVPcode HFR Conversion Failed (check FFmpeg)", 4000);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }
    case CRemoteControlServer::WM_REMOTE_CMD: {
        switch ((CRemoteControlServer::RemoteAction)wParam) {
        case CRemoteControlServer::ACT_TOGGLE_PLAY: m_playerEngine.TogglePlay(); break;
        case CRemoteControlServer::ACT_PLAY: m_playerEngine.Play(); break;
        case CRemoteControlServer::ACT_PAUSE: m_playerEngine.Pause(); break;
        case CRemoteControlServer::ACT_STOP: m_playerEngine.Stop(); break;
        case CRemoteControlServer::ACT_PREV: PrevTrack(); break;
        case CRemoteControlServer::ACT_NEXT: NextTrack(); break;
        case CRemoteControlServer::ACT_MUTE: m_playerEngine.ToggleMute(); break;
        case CRemoteControlServer::ACT_VOL_UP: m_playerEngine.VolumeChange(+0.05f); break;
        case CRemoteControlServer::ACT_VOL_DOWN: m_playerEngine.VolumeChange(-0.05f); break;
        case CRemoteControlServer::ACT_SEEK_REL_BACK: m_playerEngine.SeekRelative(-10.0); break;
        case CRemoteControlServer::ACT_SEEK_REL_FWD: m_playerEngine.SeekRelative(+10.0); break;
        case CRemoteControlServer::ACT_FULLSCREEN: ToggleFullscreen(); break;
        case CRemoteControlServer::ACT_SEEK_ABS_MS: {
            double dur = m_playerEngine.GetDuration();
            if (dur > 0.1) m_playerEngine.Seek(((double)lParam / 1000.0) / dur);
            break;
        }
        case CRemoteControlServer::ACT_SET_VOL_PCT:
            m_playerEngine.SetVolume((float)lParam / 100.0f);
            break;
        case CRemoteControlServer::ACT_JPLAY_PURIST:
            PostMessageW(m_hwnd, WM_COMMAND, 7318, 0);
            break;
        case CRemoteControlServer::ACT_JPLAY_HIBERNATE:
            PostMessageW(m_hwnd, WM_COMMAND, 7319, 0);
            break;
        case CRemoteControlServer::ACT_SVP_TOGGLE:
            PostMessageW(m_hwnd, WM_COMMAND, 7401, 0);
            break;
        case CRemoteControlServer::ACT_SVP_DEMO:
            PostMessageW(m_hwnd, WM_COMMAND, 7426, 0);
            break;
        case CRemoteControlServer::ACT_SVP_LIGHT: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            sc.outerLightMode = (SvpOuterLightMode)(((int)sc.outerLightMode + 1) % (int)SVP_LIGHT_COUNT);
            ApplySvpConfig(sc, true);
            break;
        }
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_APPCOMMAND: {
        UINT appCmd = GET_APPCOMMAND_LPARAM(lParam);
        switch (appCmd) {
        case APPCOMMAND_MEDIA_PLAY_PAUSE: m_playerEngine.TogglePlay(); InvalidateRect(m_hwnd, nullptr, FALSE); return TRUE;
        case APPCOMMAND_MEDIA_PLAY:       m_playerEngine.Play();       InvalidateRect(m_hwnd, nullptr, FALSE); return TRUE;
        case APPCOMMAND_MEDIA_PAUSE:      m_playerEngine.Pause();      InvalidateRect(m_hwnd, nullptr, FALSE); return TRUE;
        case APPCOMMAND_MEDIA_STOP:       m_playerEngine.Stop();       InvalidateRect(m_hwnd, nullptr, FALSE); return TRUE;
        case APPCOMMAND_MEDIA_NEXTTRACK:  NextTrack();                 return TRUE;
        case APPCOMMAND_MEDIA_PREVIOUSTRACK: PrevTrack();              return TRUE;
        case APPCOMMAND_VOLUME_MUTE:      m_playerEngine.ToggleMute(); InvalidateRect(m_hwnd, nullptr, FALSE); return TRUE;
        case APPCOMMAND_VOLUME_UP:        m_playerEngine.VolumeChange(+0.05f); InvalidateRect(m_hwnd, nullptr, FALSE); return TRUE;
        case APPCOMMAND_VOLUME_DOWN:      m_playerEngine.VolumeChange(-0.05f); InvalidateRect(m_hwnd, nullptr, FALSE); return TRUE;
        }
        break;
    }
    case WM_HELP: {
        CTutorialDialog::Show(m_hwnd);
        return TRUE;
    }
    case WM_MEASUREITEM: {
        MEASUREITEMSTRUCT* pMIS = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (pMIS && pMIS->CtlType == ODT_MENU) {
            if (CPotPlayerMenu::OnMeasureItem(pMIS)) return TRUE;
        }
        break;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT* pDIS = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (pDIS && pDIS->CtlType == ODT_MENU) {
            if (CPotPlayerMenu::OnDrawItem(pDIS)) return TRUE;
        }
        break;
    }
    case WM_TRAYICON:
        if (lParam == WM_LBUTTONUP) {
            RestoreFromTray();
            return 0;
        } else if (lParam == WM_RBUTTONUP) {
            POINT pt;
            GetCursorPos(&pt);
            HMENU hMenu = CreatePopupMenu();
            AppendMenuW(hMenu, MF_STRING, 8001, m_playerEngine.IsPlaying() ? L"Pause" : L"Play");
            AppendMenuW(hMenu, MF_STRING, 8002, L"Next Track");
            AppendMenuW(hMenu, MF_STRING, 8003, L"Previous Track");
            AppendMenuW(hMenu, m_playerEngine.IsMuted() ? (MF_STRING | MF_CHECKED) : MF_STRING, 8004, L"Mute");
            AppendMenuW(hMenu, m_taskbarPlayerBar.IsVisible() ? (MF_STRING | MF_CHECKED) : MF_STRING, 8015, L"Show Player in Taskbar (TrayPlayer)");
            AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(hMenu, MF_STRING, 8007, L"Audio Ripper (Rip to MP3)...");
            AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(hMenu, MF_STRING, 8010, L"Restore StarPlayer");
            AppendMenuW(hMenu, MF_STRING, 8011, L"Exit");

            SetForegroundWindow(m_hwnd);
            TrackPopupMenuEx(hMenu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, m_hwnd, NULL);
            DestroyMenu(hMenu);
            return 0;
        }
        break;
    case WM_APP + 310: { // VideoRecorder finished (wParam: 1 = user stopped)
        std::wstring* pPath = reinterpret_cast<std::wstring*>(lParam);
        std::wstring path = pPath ? *pPath : L"";
        delete pPath;
        bool byUser = (wParam == 1);
        std::wstring fname = path.empty() ? L"" : std::filesystem::path(path).filename().wstring();
        if (byUser)
            m_uiOverlay.ShowOSD(L"Recording Saved: " + fname, 3000);
        else
            m_uiOverlay.ShowOSD(L"Recording Finished (source ended): " + fname, 3000);
        ShowTrayNotification(L"StarPlayer Recorder",
                             (byUser ? L"Recording saved: " : L"Recording finished: ") + fname);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_APP + 340: { // Auto-deinterlace detector result (1 = interlaced)
        std::wstring* pPath = reinterpret_cast<std::wstring*>(lParam);
        std::wstring path = pPath ? *pPath : L"";
        delete pPath;
        if (wParam == 1 && !m_userDeinterlaceSet && path == m_currentFile) {
            m_playerEngine.GetVideoRenderer()->SetDeinterlaceMode(DEINTERLACE_LINEAR);
            m_uiOverlay.ShowOSD(L"Interlaced video detected \x2192 Adaptive Deinterlacing ON", 3500);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_COPYDATA: { // "Enqueue in StarPlayer" from a second instance
        COPYDATASTRUCT* cds = reinterpret_cast<COPYDATASTRUCT*>(lParam);
        if (cds && cds->dwData == 0x53504A45 && cds->lpData && cds->cbData >= 8) {
            UINT count = 0;
            memcpy(&count, (const BYTE*)cds->lpData + 4, 4);
            if (count > 0 && count < 4096) {
                const wchar_t* p = (const wchar_t*)((const BYTE*)cds->lpData + 8);
                const wchar_t* end = (const wchar_t*)((const BYTE*)cds->lpData + cds->cbData);
                std::vector<std::wstring> files;
                for (UINT i = 0; i < count && p < end; i++) {
                    std::wstring f(p);
                    if (f.empty()) break;
                    p += f.size() + 1;
                    files.push_back(f);
                }
                if (!files.empty()) {
                    if (m_inTray) RestoreFromTray();
                    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
                    SetForegroundWindow(m_hwnd);
                    EnqueueFiles(files);
                }
            }
        }
        return TRUE;
    }
    case WM_APPBAR: // AppBar notifications
        if ((m_appbarDocked || m_taskbarDocked) && wParam == ABN_POSCHANGED)
            LayoutAppbar();
        return 0;
    case WM_APP + 360: { // Update check result (1 = newer available, 0 = current, 2 = failed)
        bool manual = (lParam == 1);
        if (wParam == 1) {
            int r = MessageBoxW(m_hwnd,
                L"A new version of StarPlayer is available!\n\nOpen the project releases page?",
                L"Update Available", MB_YESNO | MB_ICONINFORMATION);
            if (r == IDYES)
                ShellExecuteW(m_hwnd, L"open",
                              L"https://github.com/ibay770/StarPlayer/releases", nullptr, nullptr, SW_SHOWNORMAL);
        } else if (manual && wParam == 0) {
            MessageBoxW(m_hwnd, L"You are running the latest version.",
                        L"Up to Date", MB_OK | MB_ICONINFORMATION);
        } else if (manual && wParam == 2) {
            MessageBoxW(m_hwnd, L"Could not reach the update server (offline, or URL not reachable).",
                        L"Update Check", MB_OK | MB_ICONWARNING);
        }
        return 0;
    }
    case WM_COMMAND: {
        WORD cmdId = LOWORD(wParam);
        switch (cmdId) {
        case 5001: GenerateStoryboard(); return 0;
        case 5002: ExportAnimatedGif(); return 0;
        case 5003: ShowMediaInfo(); return 0;
        case 5004: CopyFileToClipboard(); return 0;
        case 5005: RevealInExplorer(); return 0;
        case 5006: RenameCurrentFile(); return 0;
        case 5007: DeleteCurrentFile(); return 0;

        // Context Menu Commands
        case 6006: OpenUrlDialog(); return 0;
        case 6001: { // Open File
            wchar_t szFile[MAX_PATH] = {};
            OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
            ofn.hwndOwner = m_hwnd; ofn.lpstrFile = szFile; ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"All Supported Media, MXF, DSD & Images\0*.mp4;*.mkv;*.webm;*.avi;*.mov;*.qt;*.mxf;*.prores;*.braw;*.r3d;*.ari;*.crm;*.gxf;*.lxf;*.dv;*.flv;*.wmv;*.ts;*.m2ts;*.mts;*.vob;*.ogv;*.3gp;*.3g2;*.f4v;*.m4v;*.mpg;*.mpeg;*.rm;*.rmvb;*.ra;*.ram;*.rv;*.rpm;*.mp3;*.wav;*.aif;*.aiff;*.caf;*.bwf;*.flac;*.dsf;*.dff;*.m4a;*.aac;*.ogg;*.oga;*.opus;*.wma;*.ape;*.wv;*.mpc;*.mpp;*.tta;*.ofr;*.shn;*.wvc;*.mka;*.ac3;*.dts;*.dtshd;*.eac3;*.m3u;*.m3u8;*.pls;*.xspf;*.webp;*.avif;*.heic;*.heif;*.jxl;*.gif;*.apng;*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.psd;*.exr;*.qoi;*.dds;*.dng;*.cr2;*.cr3;*.nef;*.arw\0Cinema, Camera & MXF Files\0*.mxf;*.mov;*.qt;*.m4v;*.prores;*.braw;*.r3d;*.ari;*.crm;*.gxf;*.lxf;*.dv;*.mts;*.m2ts;*.dng;*.aiff;*.aif;*.caf;*.bwf\0Video Files\0*.mp4;*.mkv;*.webm;*.avi;*.mov;*.flv;*.wmv;*.ts;*.m2ts;*.mts;*.vob;*.ogv;*.3gp;*.3g2;*.f4v;*.rm;*.rmvb;*.rv\0Audio, Lossless & DSD Files\0*.mp3;*.wav;*.aif;*.aiff;*.caf;*.bwf;*.flac;*.dsf;*.dff;*.m4a;*.aac;*.ogg;*.oga;*.opus;*.wma;*.ape;*.wv;*.mpc;*.mpp;*.tta;*.ofr;*.shn;*.wvc;*.mka;*.ac3;*.dts;*.dtshd;*.eac3;*.ra;*.ram\0Images & Camera RAW\0*.webp;*.avif;*.heic;*.heif;*.jxl;*.gif;*.apng;*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.psd;*.exr;*.qoi;*.dds;*.dng;*.cr2;*.cr3;*.nef;*.arw\0All Files (*.*)\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) OpenFile(szFile);
            return 0;
        }
        case 6002: RevealInExplorer(); return 0;
        case 6003: RenameCurrentFile(); return 0;
        case 6004: CopyFileToClipboard(); return 0;
        case 6005: DeleteCurrentFile(); return 0;

        case 6201: m_playerEngine.TogglePlay(); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6202: m_playerEngine.Stop(); m_uiOverlay.ShowOSD(L"Stopped"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        case 6210: m_playerEngine.SetSpeed(0.5f); m_uiOverlay.ShowOSD(L"Speed 0.5x"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6211: m_playerEngine.SetSpeed(0.75f); m_uiOverlay.ShowOSD(L"Speed 0.75x"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6212: m_playerEngine.SetSpeed(1.0f); m_uiOverlay.ShowOSD(L"Speed 1.0x"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6213: m_playerEngine.SetSpeed(1.25f); m_uiOverlay.ShowOSD(L"Speed 1.25x"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6214: m_playerEngine.SetSpeed(1.5f); m_uiOverlay.ShowOSD(L"Speed 1.5x"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6215: m_playerEngine.SetSpeed(2.0f); m_uiOverlay.ShowOSD(L"Speed 2.0x"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        case 6220: m_playerEngine.StepFrame(+1); m_uiOverlay.ShowOSD(L"Step +1 Frame"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6221: m_playerEngine.StepFrame(-1); m_uiOverlay.ShowOSD(L"Step -1 Frame"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6222: {
            m_playerEngine.SeekNextMarker();
            std::wstring jn = m_playerEngine.GetLastJumpBookmarkName();
            m_uiOverlay.ShowOSD(jn.empty() ? std::wstring(L"Jump: Next Marker")
                                           : L"Bookmark: " + jn);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6223: {
            m_playerEngine.SeekPrevMarker();
            std::wstring jn = m_playerEngine.GetLastJumpBookmarkName();
            m_uiOverlay.ShowOSD(jn.empty() ? std::wstring(L"Jump: Previous Marker")
                                           : L"Bookmark: " + jn);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6224: m_playerEngine.SetLoopPointA(); m_uiOverlay.ShowOSD(L"Loop Point A Set ["); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6225: m_playerEngine.SetLoopPointB(); m_uiOverlay.ShowOSD(L"Loop Point B Set ] (Loop Active)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6226: m_playerEngine.ClearLoop(); m_uiOverlay.ShowOSD(L"A-B Loop Cleared"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        case 6230: m_playerEngine.SetHWAccel(HW_ACCEL_NONE); m_uiOverlay.ShowOSD(L"Decoder: Software (CPU)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6231: m_playerEngine.SetHWAccel(HW_ACCEL_D3D11VA); m_uiOverlay.ShowOSD(L"Decoder: Hardware (D3D11VA)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6232: m_playerEngine.SetHWAccel(HW_ACCEL_DXVA2); m_uiOverlay.ShowOSD(L"Decoder: Hardware (DXVA2)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        case 6240: m_playerEngine.Rotate90(); { wchar_t b[32]; swprintf_s(b, L"Rotate: %d deg", m_playerEngine.GetRotationDegrees()); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6241: m_playerEngine.ToggleFlipHorizontal(); m_uiOverlay.ShowOSD(m_playerEngine.IsFlippedHorizontal() ? L"Flip Horizontal: ON" : L"Flip Horizontal: OFF"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6242: m_playerEngine.ResetColorAdjustments(); m_uiOverlay.ShowOSD(L"Colors Reset (100%)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        case 6245: m_playerEngine.GetVideoRenderer()->SetColorFilter(FILTER_NORMAL); m_uiOverlay.ShowOSD(L"Color Filter: Normal"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6246: m_playerEngine.GetVideoRenderer()->SetColorFilter(FILTER_TEAL_ORANGE); m_uiOverlay.ShowOSD(L"Color Filter: Teal & Orange"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6247: m_playerEngine.GetVideoRenderer()->SetColorFilter(FILTER_VINTAGE_WARM); m_uiOverlay.ShowOSD(L"Color Filter: Vintage Warm"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6248: m_playerEngine.GetVideoRenderer()->SetColorFilter(FILTER_TECHNICOLOR); m_uiOverlay.ShowOSD(L"Color Filter: Technicolor"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6249: m_playerEngine.GetVideoRenderer()->SetColorFilter(FILTER_FILM_NOIR); m_uiOverlay.ShowOSD(L"Color Filter: Film Noir"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        case 6270: m_playerEngine.ToggleNormalizer(); m_uiOverlay.ShowOSD(m_playerEngine.IsNormalizerEnabled() ? L"Audio Normalizer: ON" : L"Audio Normalizer: OFF"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6280: case 6281: case 6282: case 6283: case 6284: case 6285: case 6286: {
            int preset = cmdId - 6280;
            m_playerEngine.SetEqualizerPreset(preset);
            wchar_t eqb[64]; swprintf_s(eqb, L"Equalizer: %s", m_playerEngine.GetEqualizerPresetName());
            m_uiOverlay.ShowOSD(eqb);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6290: m_playerEngine.ToggleMute(); m_uiOverlay.ShowOSD(m_playerEngine.IsMuted() ? L"Muted" : L"Unmuted"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        case 6300: OpenSubtitleFileDialog(); return 0;
        case 6301: m_playerEngine.ToggleSubtitles(); m_uiOverlay.ShowOSD(m_playerEngine.AreSubtitlesEnabled() ? L"Subtitles ON" : L"Subtitles OFF"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6302: m_playerEngine.AdjustSubtitleSync(+500); { wchar_t b[32]; swprintf_s(b, L"Sub Sync: %+.2fs", m_playerEngine.GetSubtitleSyncOffsetMs()/1000.0); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6303: m_playerEngine.AdjustSubtitleSync(-500); { wchar_t b[32]; swprintf_s(b, L"Sub Sync: %+.2fs", m_playerEngine.GetSubtitleSyncOffsetMs()/1000.0); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6304: m_playerEngine.ResetSubtitleSync(); m_uiOverlay.ShowOSD(L"Sub Sync Reset (0.00s)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6320: m_uiOverlay.AdjustSubtitleFontSize(+2); { wchar_t b[32]; swprintf_s(b, L"Subtitle Size: %dpt", m_uiOverlay.GetSubtitleFontSize()); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6321: m_uiOverlay.AdjustSubtitleFontSize(-2); { wchar_t b[32]; swprintf_s(b, L"Subtitle Size: %dpt", m_uiOverlay.GetSubtitleFontSize()); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6322: m_uiOverlay.AdjustSubtitlePosition(+10); { wchar_t b[32]; swprintf_s(b, L"Subtitle Pos: %+dpx", m_uiOverlay.GetSubtitlePosition()); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6323: m_uiOverlay.AdjustSubtitlePosition(-10); { wchar_t b[32]; swprintf_s(b, L"Subtitle Pos: %+dpx", m_uiOverlay.GetSubtitlePosition()); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        case 6401: GenerateStoryboard(); return 0;
        case 6402: ExportAnimatedGif(); return 0;
        case 6403: {
            std::wstring s;
            if (m_playerEngine.CaptureSnapshot(s)) {
                std::wstring fn = std::filesystem::path(s).filename().wstring();
                m_uiOverlay.ShowOSD(L"Snapshot Saved: " + fn);
            } else {
                m_uiOverlay.ShowOSD(L"Snapshot Failed");
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6408: {
            if (m_playerEngine.CopyFrameToClipboard()) {
                m_uiOverlay.ShowOSD(L"Frame Copied to Clipboard (Ctrl+C)");
            } else {
                CopyFileToClipboard();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6404: ShowMediaInfo(); return 0;
        case 6405: FFmpegDownloader::DownloadAndInstallInline(m_hwnd); return 0;
        case 6603: CCodecManagerDialog::Show(m_hwnd); return 0;
        case 6406: TrimCurrentVideo(); return 0;
        case 7001: ShowDownloadDialog(); return 0;

        // Playback Suite: Jump-to-Time, Chapters, Recorder, Pitch Preservation
        case 7100: JumpToTime(); return 0;
        case 7101: ShowChapterList(); return 0;
        case 7130: ToggleRecording(); return 0;
        case 7140: ShowRadioBrowser(); return 0;
        case 7150: ToggleFullscreenVisualizer(); return 0;
        case 7151: CycleVisualizerPreset(); return 0;
        case 7160: SearchSubtitlesOnline(); return 0;
        case 7170: ToggleMouseGestures(); return 0;
        case 7180: ShowSleepTimerDialog(); return 0;
        case 7181: { // JPEG snapshot
            std::wstring saved;
            if (m_playerEngine.CaptureSnapshotEx(saved, true)) {
                m_uiOverlay.ShowOSD(L"JPEG Snapshot: " + std::filesystem::path(saved).filename().wstring());
            } else {
                m_uiOverlay.ShowOSD(L"Snapshot Failed");
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7182: CaptureBurstFrames(); return 0;
        case 7184: ShowBookmarkManager(); return 0;
        case 7185: OpenLyricsFileDialog(); return 0;
        case 7186: AddNamedBookmark(); return 0;
        case 7188: ToggleScreenRecording(); return 0;
        case 7196: StartVideoComparison(); return 0;
        case 7197: ToggleSubtitleBold(); return 0;
        case 7198: m_uiOverlay.SetSubtitleOutline(0); SaveSubtitleStyle(); m_uiOverlay.ShowOSD(L"Subtitle Outline: Off"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7199: m_uiOverlay.SetSubtitleOutline(1); SaveSubtitleStyle(); m_uiOverlay.ShowOSD(L"Subtitle Outline: Thin"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7200: m_uiOverlay.SetSubtitleOutline(2); SaveSubtitleStyle(); m_uiOverlay.ShowOSD(L"Subtitle Outline: Normal"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7201: m_uiOverlay.SetSubtitleOutline(3); SaveSubtitleStyle(); m_uiOverlay.ShowOSD(L"Subtitle Outline: Thick"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7202: ShowEqEditor(); return 0;
        case 7223: ToggleAppbarDock(); return 0;
        case 7226: ToggleTaskbarPlayerBar(false); return 0;
        case 7285: ToggleTaskbarPlayerBar(true); return 0;
        case 7286:
            m_taskbarPlayerBar.SetCompactMode(!m_taskbarPlayerBar.IsCompactMode());
            m_uiOverlay.ShowOSD(m_taskbarPlayerBar.IsCompactMode()
                ? L"Taskbar Bar: Compact Mode (Icons Only)"
                : L"Taskbar Bar: Normal Mode (Full Controls)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7287:
            m_taskbarPlayerBar.SetShowPlayInfo(!m_taskbarPlayerBar.IsShowPlayInfo());
            m_uiOverlay.ShowOSD(m_taskbarPlayerBar.IsShowPlayInfo()
                ? L"Taskbar Floating Play Info: ON"
                : L"Taskbar Floating Play Info: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7288:
            m_taskbarPlayerBar.SetStartInTaskbar(!m_taskbarPlayerBar.IsStartInTaskbar());
            m_uiOverlay.ShowOSD(m_taskbarPlayerBar.IsStartInTaskbar()
                ? L"Start in Taskbar on Launch: ON"
                : L"Start in Taskbar on Launch: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7289:
            m_taskbarPlayerBar.ResetHorizontalOffset();
            m_uiOverlay.ShowOSD(L"Taskbar Bar Position Reset (Beside Clock)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7290: ToggleTaskbarDock(); return 0; // Legacy bottom edge AppBar option
        // JPLAY Audiophile Engine Commands (7300..7319)
        case 7300: ShowJplaySettingsDialog(); return 0;
        case 7301: case 7302: case 7303: case 7304: case 7305: {
            JplayConfig cfg = m_playerEngine.GetJplayConfig();
            cfg.engine = (JplayEngineMode)(cmdId - 7301);
            ApplyJplayConfig(cfg, true);
            return 0;
        }
        case 7306: {
            JplayConfig cfg = m_playerEngine.GetJplayConfig();
            cfg.exclusiveMode = !cfg.exclusiveMode;
            if (cfg.exclusiveMode && cfg.engine == JPLAY_ENGINE_STANDARD) cfg.engine = JPLAY_ENGINE_CLASSIC;
            ApplyJplayConfig(cfg, true);
            return 0;
        }
        case 7307: {
            JplayConfig cfg = m_playerEngine.GetJplayConfig();
            cfg.bitPerfect = !cfg.bitPerfect;
            ApplyJplayConfig(cfg, true);
            return 0;
        }
        case 7308: {
            JplayConfig cfg = m_playerEngine.GetJplayConfig();
            cfg.memoryPlayback = !cfg.memoryPlayback;
            ApplyJplayConfig(cfg, true);
            return 0;
        }
        case 7309: {
            JplayConfig cfg = m_playerEngine.GetJplayConfig();
            cfg.polarityInvert = !cfg.polarityInvert;
            ApplyJplayConfig(cfg, true);
            return 0;
        }
        case 7310: case 7311: case 7312: case 7313: case 7314: case 7315: case 7316: case 7317: {
            static const int kDacHz[] = { 10, 40, 100, 200, 350, 500, 700, 1000 };
            JplayConfig cfg = m_playerEngine.GetJplayConfig();
            cfg.dacLinkHz = kDacHz[cmdId - 7310];
            if (cfg.dacLinkHz > 10 && cfg.engine == JPLAY_ENGINE_STANDARD) cfg.engine = JPLAY_ENGINE_CLASSIC;
            ApplyJplayConfig(cfg, true);
            return 0;
        }
        case 7318: {
            JplayConfig pro;
            pro.engine = JPLAY_ENGINE_ULTRASTREAM;
            pro.exclusiveMode = true;
            pro.dacLinkHz = 700;
            pro.bitPerfect = true;
            pro.memoryPlayback = true;
            pro.memoryCapMb = 1024;
            pro.polarityInvert = false;
            pro.pinCpuAffinity = true;
            pro.lockMemoryPages = true;
            pro.ultraTimerRes = true;
            ApplyJplayConfig(pro, true);
            return 0;
        }
        case 7319:
            if (m_jplayHibernateActive) ExitJplayHibernateMode();
            else EnterJplayHibernateMode();
            return 0;
        // v2.4.0 Smart Library, Intro Skipper, Smart DAC Auto-Switch, Upsampling, ReplayGain, AutoEQ, Karaoke, Convolver, 3D LUT, Video Scopes, Global Hotkeys
        case 7330: ShowSmartLibraryDialog(); return 0;
        case 7331:
            m_autoSkipIntroCredits = !m_autoSkipIntroCredits;
            m_uiOverlay.ShowOSD(m_autoSkipIntroCredits ? L"Auto-Skip Intro & Credits Chapters: ON" : L"Auto-Skip Intro & Credits: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7332:
            m_smartDeviceAutoSwitch = !m_smartDeviceAutoSwitch;
            m_lastActiveAudioDev.clear();
            if (m_smartDeviceAutoSwitch) CheckSmartAudioDeviceProfile();
            m_uiOverlay.ShowOSD(m_smartDeviceAutoSwitch ? L"Smart Audio-Device Auto-Switch: ON" : L"Smart Audio-Device Auto-Switch: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7333: case 7334: case 7335: {
            static const int kUp[] = { 1, 2, 4 };
            JplayConfig cfg = m_playerEngine.GetJplayConfig();
            cfg.upsampleFactor = kUp[cmdId - 7333];
            ApplyJplayConfig(cfg, true);
            return 0;
        }
        case 7336: case 7337: case 7338: {
            ReplayGainMode rm = (ReplayGainMode)(cmdId - 7336);
            m_playerEngine.SetReplayGainMode(rm);
            m_uiOverlay.ShowOSD(rm == RG_ALBUM ? L"ReplayGain: Album Mode" : (rm == RG_TRACK ? L"ReplayGain: Track Mode" : L"ReplayGain: OFF"));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7340: case 7341: case 7342: case 7343: case 7344: case 7345: case 7346: {
            AutoEqPreset p = (AutoEqPreset)(cmdId - 7340);
            m_playerEngine.SetAutoEqPreset(p);
            m_uiOverlay.ShowOSD(std::wstring(L"Headphone AutoEQ: ") + CAudioRenderer::GetAutoEqPresetName(p));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7347:
            m_playerEngine.ToggleVocalRemover();
            m_uiOverlay.ShowOSD(m_playerEngine.IsVocalRemoverEnabled() ? L"Karaoke / Vocal Remover: ON" : L"Karaoke / Vocal Remover: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7348: LoadConvolverIrDialog(); return 0;
        case 7349:
            m_playerEngine.ClearConvolverIr();
            m_uiOverlay.ShowOSD(L"FIR Convolver IR Cleared");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7350: LoadCubeLutDialog(); return 0;
        case 7351:
            m_playerEngine.GetVideoRenderer()->ClearCubeLut();
            m_uiOverlay.ShowOSD(L"3D LUT (.cube) Cleared");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7352:
            m_playerEngine.GetVideoRenderer()->ToggleVideoScopes();
            m_uiOverlay.ShowOSD(m_playerEngine.GetVideoRenderer()->IsVideoScopesVisible()
                ? L"Broadcast Video Scopes (Waveform & RGB Parade): ON" : L"Broadcast Video Scopes: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7353:
            m_taskbarPlayerBar.SetShowMiniSpectrum(!m_taskbarPlayerBar.IsShowMiniSpectrum());
            m_uiOverlay.ShowOSD(m_taskbarPlayerBar.IsShowMiniSpectrum()
                ? L"Taskbar Mini-Spectrum LED Meter: ON" : L"Taskbar Mini-Spectrum LED Meter: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7354:
            SetGlobalHotkeys(!m_globalHotkeysEnabled);
            m_uiOverlay.ShowOSD(m_globalHotkeysEnabled
                ? L"System-Wide Global Hotkeys: ON (Ctrl+Alt+Space/Arrows)" : L"System-Wide Global Hotkeys: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7360:
            m_playerEngine.SetOutputDeviceId(L"");
            m_uiOverlay.ShowOSD(L"Audio Output: System Default Device");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7224: ShowAudioCDDialog(); return 0;
        case 7225: CheckForUpdates(true); return 0;
        case 7230: {
            m_autoPlayOnOpen = !m_autoPlayOnOpen;
            HKEY hKey = NULL;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
                DWORD v = m_autoPlayOnOpen ? 1 : 0;
                RegSetValueExW(hKey, L"AutoPlayOnOpen", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
                RegCloseKey(hKey);
            }
            m_uiOverlay.ShowOSD(m_autoPlayOnOpen ? L"Auto-Play on Open: ON" : L"Auto-Play on Open: OFF (Safer)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7231: {
            m_previewAutoPlay = !m_previewAutoPlay;
            HKEY hKey = NULL;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
                DWORD v = m_previewAutoPlay ? 1 : 0;
                RegSetValueExW(hKey, L"PreviewAutoPlay", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
                RegCloseKey(hKey);
            }
            m_uiOverlay.ShowOSD(m_previewAutoPlay ? L"Explorer Preview Auto-Play: ON" : L"Explorer Preview Auto-Play: OFF (Safer)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7232: {
            m_highVisibilityUI = !m_highVisibilityUI;
            HKEY hKey = NULL;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
                DWORD v = m_highVisibilityUI ? 1 : 0;
                RegSetValueExW(hKey, L"HighVisibilityUI", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
                RegCloseKey(hKey);
            }
            m_uiOverlay.SetHighVisibility(m_highVisibilityUI);
            CPotPlayerMenu::SetHighVisibility(m_highVisibilityUI);
            m_uiOverlay.ShowOSD(m_highVisibilityUI ? L"High-Visibility Large UI: ON" : L"High-Visibility Large UI: OFF (Compact)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        // Taskbar Thumbnail Toolbar Buttons (ITaskbarList3)
        case CTaskbarIntegration::THUMB_BTN_PREV: PrevTrack(); return 0;
        case CTaskbarIntegration::THUMB_BTN_PLAY: m_playerEngine.TogglePlay(); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case CTaskbarIntegration::THUMB_BTN_NEXT: NextTrack(); return 0;
        // v2.2.0 Smart Library Favorites, Slideshow, Dual-Subs, HDR, Motion Interp, Batch, Remote, Waveform/LUFS
        case 7240: ToggleFavoriteCurrentFile(); return 0;
        case 7241: m_slideshowIntervalSec = 0;  m_uiOverlay.ShowOSD(L"Image Slideshow: OFF"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7242: m_slideshowIntervalSec = 3;  m_lastSlideTick = GetTickCount(); m_uiOverlay.ShowOSD(L"Image Slideshow: Every 3s"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7243: m_slideshowIntervalSec = 5;  m_lastSlideTick = GetTickCount(); m_uiOverlay.ShowOSD(L"Image Slideshow: Every 5s"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7244: m_slideshowIntervalSec = 10; m_lastSlideTick = GetTickCount(); m_uiOverlay.ShowOSD(L"Image Slideshow: Every 10s"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7245: OpenSecondarySubtitleDialog(); return 0;
        case 7246: m_playerEngine.ToggleDualSubtitles(); m_uiOverlay.ShowOSD(m_playerEngine.AreDualSubtitlesEnabled() ? L"Dual-Subtitles: ON" : L"Dual-Subtitles: OFF"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7247: m_playerEngine.ClearSecondarySubtitles(); m_uiOverlay.ShowOSD(L"Secondary Subtitle Cleared"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7248: m_playerEngine.AdjustSubtitleSync(+100); { wchar_t b[48]; swprintf_s(b, L"Subtitle Sync: %+.2fs", m_playerEngine.GetSubtitleSyncOffsetMs() / 1000.0); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7249: m_playerEngine.AdjustSubtitleSync(-100); { wchar_t b[48]; swprintf_s(b, L"Subtitle Sync: %+.2fs", m_playerEngine.GetSubtitleSyncOffsetMs() / 1000.0); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7250: case 7251: case 7252: case 7253: case 7254: {
            HdrToneMapMode tm = (HdrToneMapMode)(cmdId - 7250);
            m_playerEngine.GetVideoRenderer()->SetHdrToneMapMode(tm);
            m_uiOverlay.ShowOSD(std::wstring(L"HDR Tone-Mapping: ") + CVideoRenderer::GetHdrToneMapModeName(tm));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7255: m_playerEngine.GetVideoRenderer()->AdjustHdrPeakNits(+100.0f); { wchar_t b[48]; swprintf_s(b, L"HDR Peak Nits: %.0f nits", m_playerEngine.GetVideoRenderer()->GetHdrPeakNits()); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7256: m_playerEngine.GetVideoRenderer()->AdjustHdrPeakNits(-100.0f); { wchar_t b[48]; swprintf_s(b, L"HDR Peak Nits: %.0f nits", m_playerEngine.GetVideoRenderer()->GetHdrPeakNits()); m_uiOverlay.ShowOSD(b); } InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7257: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            sc.enabled = !sc.enabled;
            ApplySvpConfig(sc, true);
            return 0;
        }
        // v2.5.0 SVP (SmoothVideo Project) Full Suite Commands
        case 7400: ShowSvpControlDialog(); return 0;
        case 7401: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            sc.enabled = !sc.enabled;
            ApplySvpConfig(sc, true);
            return 0;
        }
        case 7402: case 7403: case 7404: case 7405: case 7406: case 7407: case 7408: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            SvpTargetFpsMode fm = (SvpTargetFpsMode)(cmdId - 7402);
            sc.targetFpsMode = fm;
            sc.enabled = (fm != SVP_FPS_OFF);
            ApplySvpConfig(sc, true);
            return 0;
        }
        case 7410: case 7411: case 7412: case 7413: case 7414: case 7415: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            sc.enabled = true;
            sc.profile = (SvpProfileMode)(cmdId - 7410);
            ApplySvpConfig(sc, true);
            return 0;
        }
        case 7416: case 7417: case 7418: case 7419: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            sc.artifactMask = (SvpArtifactMask)(cmdId - 7416);
            ApplySvpConfig(sc, true);
            return 0;
        }
        case 7420: case 7421: case 7422: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            sc.blackBarsMode = (SvpBlackBarsMode)(cmdId - 7420);
            ApplySvpConfig(sc, true);
            return 0;
        }
        case 7423: case 7424: case 7425: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            sc.outerLightMode = (SvpOuterLightMode)(cmdId - 7423);
            if (sc.outerLightMode != SVP_LIGHT_OFF && sc.blackBarsMode == SVP_BB_OFF)
                sc.blackBarsMode = SVP_BB_DETECT_ONLY;
            ApplySvpConfig(sc, true);
            return 0;
        }
        case 7426: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            sc.demoSplit = !sc.demoSplit;
            if (sc.demoSplit) sc.enabled = true;
            ApplySvpConfig(sc, true);
            return 0;
        }
        case 7427: {
            SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
            sc.showVectors = !sc.showVectors;
            if (sc.showVectors) sc.enabled = true;
            ApplySvpConfig(sc, true);
            return 0;
        }
        case 7428: LaunchSvpCode(60); return 0;
        case 7429: LaunchSvpCode(120); return 0;
        case 7430: OpenSvpCastLanStream(); return 0;
        // v2.6.0 CyberLink PowerDVD TrueTheater Suite & VLC Feature Parity Commands
        case 7450: ShowTrueTheaterDialog(); return 0;
        case 7451: {
            TrueTheaterFullConfig c = CTrueTheaterDialog::LoadFromRegistry();
            c.video = m_playerEngine.GetVideoRenderer()->GetTrueTheaterConfig();
            c.video.enabled = !c.video.enabled;
            if (c.video.enabled && !c.video.hdrEnabled && !c.video.colorEnabled && !c.video.lightingEnabled && !c.video.hdEnabled) {
                c.video.colorEnabled = true; c.video.lightingEnabled = true; c.video.hdEnabled = true;
            }
            c.audioEnv = m_playerEngine.GetTrueTheaterAudioEnv();
            c.bassBoost = m_playerEngine.IsTrueTheaterBassEnabled();
            c.vocalClarifier = m_playerEngine.IsDialogueClarifierEnabled();
            c.virtualSurround = m_playerEngine.IsVirtualSurroundEnabled();
            ApplyTrueTheaterFullConfig(c, true);
            return 0;
        }
        case 7452: case 7453: case 7454: case 7455: case 7456: case 7457: {
            TrueTheaterFullConfig c;
            c.video = m_playerEngine.GetVideoRenderer()->GetTrueTheaterConfig();
            c.video.enabled = true;
            if (cmdId == 7452) c.video.hdrEnabled = !c.video.hdrEnabled;
            else if (cmdId == 7453) c.video.colorEnabled = !c.video.colorEnabled;
            else if (cmdId == 7454) c.video.lightingEnabled = !c.video.lightingEnabled;
            else if (cmdId == 7455) c.video.hdEnabled = !c.video.hdEnabled;
            else if (cmdId == 7456) c.video.denoiseEnabled = !c.video.denoiseEnabled;
            else if (cmdId == 7457) c.video.splitCompare = !c.video.splitCompare;
            c.audioEnv = m_playerEngine.GetTrueTheaterAudioEnv();
            c.bassBoost = m_playerEngine.IsTrueTheaterBassEnabled();
            c.vocalClarifier = m_playerEngine.IsDialogueClarifierEnabled();
            c.virtualSurround = m_playerEngine.IsVirtualSurroundEnabled();
            ApplyTrueTheaterFullConfig(c, true);
            return 0;
        }
        case 7458:
            m_playerEngine.ToggleTrueTheaterBass();
            m_uiOverlay.ShowOSD(m_playerEngine.IsTrueTheaterBassEnabled() ? L"TrueTheater Bass Boost: ON (+5.5 dB)" : L"TrueTheater Bass Boost: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7460: case 7461: case 7462: case 7463: case 7464: {
            TrueTheaterAudioEnv env = (TrueTheaterAudioEnv)(cmdId - 7460);
            m_playerEngine.SetTrueTheaterAudioEnv(env);
            m_uiOverlay.ShowOSD(std::wstring(L"TrueTheater Audio Environment: ") + CAudioRenderer::GetTrueTheaterAudioEnvName(env));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7465: TriggerPowerDvdSayItAgain(); return 0;
        case 7466: TogglePowerDvdTvMode(); return 0;
        case 7467: OpenDvdBlurayDiscOrIso(); return 0;
        case 7468: OpenVlcCaptureDevice(); return 0;
        case 7470: ShowVlcEffectsDialog(); return 0;
        case 7471: case 7472: case 7473: case 7474: case 7475: case 7476: case 7477: {
            VlcVideoConfig vc = m_playerEngine.GetVideoRenderer()->GetVlcVideoConfig();
            vc.cropMode = (VlcCropMode)(cmdId - 7471);
            m_playerEngine.GetVideoRenderer()->SetVlcVideoConfig(vc);
            m_uiOverlay.ShowOSD(std::wstring(L"VLC Crop: ") + CVideoRenderer::GetVlcCropModeName(vc.cropMode));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7478: {
            VlcVideoConfig vc = m_playerEngine.GetVideoRenderer()->GetVlcVideoConfig();
            vc.vr360Enabled = !vc.vr360Enabled;
            m_playerEngine.GetVideoRenderer()->SetVlcVideoConfig(vc);
            m_uiOverlay.ShowOSD(vc.vr360Enabled ? L"VLC 360\x00B0 VR Viewer: ON (Drag Mouse to Look, Ctrl+Wheel FOV)" : L"VLC 360\x00B0 VR Viewer: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7479:
            m_playerEngine.GetVideoRenderer()->ResetVr360View();
            m_uiOverlay.ShowOSD(L"360\x00B0 VR Camera Reset (Yaw 0\x00B0, Pitch 0\x00B0, FOV 90\x00B0)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7480: {
            VlcVideoConfig vc = m_playerEngine.GetVideoRenderer()->GetVlcVideoConfig();
            vc.marqueeEnabled = !vc.marqueeEnabled;
            m_playerEngine.GetVideoRenderer()->SetVlcVideoConfig(vc);
            m_uiOverlay.ShowOSD(vc.marqueeEnabled ? L"VLC Marquee Overlay: ON" : L"VLC Marquee Overlay: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7481: case 7482: case 7483: case 7484: case 7485: {
            AudioStereoMode sm = (AudioStereoMode)(cmdId - 7481);
            m_playerEngine.SetStereoMode(sm);
            m_uiOverlay.ShowOSD(std::wstring(L"VLC Stereo Mode: ") + CAudioRenderer::GetStereoModeName(sm));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7486:
            m_playerEngine.ToggleAudioCompressor();
            m_uiOverlay.ShowOSD(m_playerEngine.IsAudioCompressorEnabled() ? L"VLC Dynamic Range Compressor: ON" : L"VLC Dynamic Range Compressor: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7487: ShowVlcMessagesLog(); return 0;
        case 7488:
            m_playerEngine.SetVolume(1.5f);
            m_uiOverlay.ShowOSD(L"VLC Volume Over-Amp: 150%");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7489:
            m_playerEngine.SetVolume(2.0f);
            m_uiOverlay.ShowOSD(L"VLC Volume Over-Amp: 200% (Max Soft-Clipped)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7260: LaunchBatchTranscoder(); return 0;
        case 7261: ToggleRemoteControlServer(); return 0;
        case 7262: JoinWatchPartyPrompt(); return 0;
        case 7263: LaunchVideoMerger(false); return 0;
        case 7264: LaunchVideoMerger(true); return 0;
        case 7267: ExportABSegmentLossless(); return 0;
        case 7268: RemoveABSectionLossless(); return 0;
        case 7265: m_uiOverlay.ToggleTimelineWaveform(); m_uiOverlay.ShowOSD(m_uiOverlay.IsTimelineWaveformVisible() ? L"Timeline Audio Waveform: ON" : L"Timeline Audio Waveform: OFF"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7266: m_uiOverlay.ToggleLoudnessMeter(); m_uiOverlay.ShowOSD(m_uiOverlay.IsLoudnessMeterVisible() ? L"Broadcast Loudness Meter (LUFS): ON" : L"Broadcast Loudness Meter: OFF"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        // v2.3.0 KitSlate Pro Camera, Proxy, EDL, Transcript, Scene Search, SMPTE TC & Keep-Awake
        case 7270: OpenCameraCardFolder(); return 0;
        case 7271: GenerateEditingProxyAsync(); return 0;
        case 7272: ToggleMasterProxySwitch(); return 0;
        case 7273: ExportEdlDialog(); return 0;
        case 7274: ExportTranscriptDialog(0); return 0;
        case 7275: ExportTranscriptDialog(1); return 0;
        case 7276: ExportTranscriptDialog(2); return 0;
        case 7277: ShowSceneSearchSpotlight(); return 0;
        case 7278: m_uiOverlay.ToggleSmpteTimecode(); m_uiOverlay.ShowOSD(m_uiOverlay.IsSmpteTimecodeEnabled() ? L"SMPTE Timecode (HH:MM:SS:FF): ON" : L"SMPTE Timecode: OFF (Standard)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7279: m_preventSleep = !m_preventSleep; UpdateKeepAwakeState(); m_uiOverlay.ShowOSD(m_preventSleep ? L"Prevent System Sleep (Keep Awake): ON" : L"Prevent System Sleep: OFF"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 7280: ClaimCameraMxfAssociations(); return 0;
        case 7189:
            m_autoDeinterlace = !m_autoDeinterlace;
            {
                HKEY hKey = NULL;
                if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
                    DWORD v = m_autoDeinterlace ? 1 : 0;
                    RegSetValueExW(hKey, L"AutoDeinterlace", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
                    RegCloseKey(hKey);
                }
            }
            m_uiOverlay.ShowOSD(m_autoDeinterlace
                                ? L"Auto-Deinterlace Detection: ON"
                                : L"Auto-Deinterlace Detection: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case 7187: { // Export bookmarks to <video>_bookmarks.txt
            std::wstring outPath;
            if (CBookmarkDialog::ExportToTxt(&m_playerEngine, outPath)) {
                m_uiOverlay.ShowOSD(L"Bookmarks Exported: " +
                                    std::filesystem::path(outPath).filename().wstring(), 3000);
            } else {
                m_uiOverlay.ShowOSD(L"Export: no bookmarks to export");
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 7171:
            m_playerEngine.TogglePitchPreserve();
            m_uiOverlay.ShowOSD(m_playerEngine.IsPitchPreserveEnabled()
                                ? L"Pitch Preservation: ON (WSOLA)"
                                : L"Pitch Preservation: OFF (Tape Mode)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;

        case 6501: ToggleAlwaysOnTop(); return 0;
        case 6502: ToggleFullscreen(); return 0;
        case 6503: ToggleMiniPlayer(); return 0;
        case 6504: TogglePlaylistDrawer(); return 0;
        case 6505: m_uiOverlay.ToggleVisualizer(); m_uiOverlay.ShowOSD(m_uiOverlay.IsVisualizerEnabled() ? L"Spectrum Visualizer: ON" : L"Spectrum Visualizer: OFF"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6506: m_uiOverlay.ToggleStatsHUD(); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6545:
            m_uiOverlay.ToggleVideoPeek();
            m_uiOverlay.ShowOSD(m_uiOverlay.IsVideoPeekVisible() ? L"Video Peek Filmstrip: ON" : L"Video Peek Filmstrip: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;

        case 6510: m_uiOverlay.SetSkin(SKIN_MODERN_DARK); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6511: m_uiOverlay.SetSkin(SKIN_WMP_CLASSIC); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6512: m_uiOverlay.SetSkin(SKIN_MINIMAL_COMPACT); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6800: case 6801: case 6802: case 6803: case 6804: case 6805: case 6806: case 6807: case 6808: case 6809: case 6810: case 6811: case 6812: case 6813: case 6814: case 6815: case 6816: case 6817: case 6818: {
            PixelShaderEffect effect = (PixelShaderEffect)(cmdId - 6800);
            m_playerEngine.GetVideoRenderer()->SetPixelShader(effect);
            std::wstring osd = L"Pixel Shader: ";
            osd += m_playerEngine.GetVideoRenderer()->GetPixelShaderName();
            m_uiOverlay.ShowOSD(osd);
            m_uiOverlay.SetBraviaEngineMode(m_playerEngine.GetVideoRenderer()->GetPixelShaderName());
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6271: {
            m_playerEngine.ToggleNoiseReduction();
            m_uiOverlay.ShowOSD(m_playerEngine.IsNoiseReductionEnabled() ? L"Audio Noise Reduction: ON" : L"Audio Noise Reduction: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6272: {
            m_playerEngine.ToggleVoiceEmphasis();
            m_uiOverlay.ShowOSD(m_playerEngine.IsVoiceEmphasisEnabled() ? L"Voice Emphasis: ON" : L"Voice Emphasis: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6273: {
            m_playerEngine.ToggleCrystality();
            m_uiOverlay.ShowOSD(m_playerEngine.IsCrystalityEnabled() ? L"Crystality: ON" : L"Crystality: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6274: {
            m_playerEngine.ToggleDialogueClarifier();
            m_uiOverlay.ShowOSD(m_playerEngine.IsDialogueClarifierEnabled() ? L"Dialogue Clarifier (CyberLink): ON" : L"Dialogue Clarifier: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6275: {
            m_playerEngine.ToggleVirtualSurround();
            m_uiOverlay.ShowOSD(m_playerEngine.IsVirtualSurroundEnabled() ? L"Headphone 3D Virtual Surround (CLHP): ON" : L"Headphone Surround: OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6276: case 6277: case 6278: case 6279: {
            Dolby3DMode mode = (Dolby3DMode)(cmdId - 6276);
            m_playerEngine.SetDolby3DMode(mode);
            std::wstring osd = L"Dolby 3D Sound: ";
            osd += CAudioRenderer::GetDolby3DModeName(mode);
            m_uiOverlay.ShowOSD(osd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6294: {
            m_playerEngine.ToggleAudioSmoother();
            m_uiOverlay.ShowOSD(m_playerEngine.IsAudioSmootherEnabled()
                ? L"Audio Artifact Smoother (De-Click): ON"
                : L"Audio Artifact Smoother (De-Click): OFF");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6291: {
            m_playerEngine.AdjustAudioSync(+50);
            wchar_t b[32]; swprintf_s(b, L"Audio Sync: %+lldms", m_playerEngine.GetAudioSyncOffsetMs());
            m_uiOverlay.ShowOSD(b);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6292: {
            m_playerEngine.AdjustAudioSync(-50);
            wchar_t b[32]; swprintf_s(b, L"Audio Sync: %+lldms", m_playerEngine.GetAudioSyncOffsetMs());
            m_uiOverlay.ShowOSD(b);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6293: {
            m_playerEngine.ResetAudioSync();
            m_uiOverlay.ShowOSD(L"Audio Sync Reset (0ms)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6513: m_uiOverlay.SetSkin(SKIN_REALPLAYER); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6507: ToggleQuickControlBox(); return 0;
        case 6514: m_uiOverlay.SetSkin(SKIN_POTPLAYER); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6515: m_uiOverlay.SetSkin(SKIN_KMPLAYER); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6516: m_uiOverlay.SetSkin(SKIN_WINAMP); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6517: m_uiOverlay.SetSkin(SKIN_VLC); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6518: m_uiOverlay.SetSkin(SKIN_QUICKTIME); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6519: m_uiOverlay.SetSkin(SKIN_SONY_XPERIA); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6530: m_uiOverlay.SetSkin(SKIN_POWERDVD); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6531: m_uiOverlay.SetSkin(SKIN_CINEPLAYER); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6509: ToggleBossKey(); return 0;
        case 6227: m_playerEngine.TogglePalindromeLoop(); m_uiOverlay.ShowOSD(m_playerEngine.IsPalindromeLoop() ? L"QuickTime Loop: Palindrome (Bounce)" : L"QuickTime Loop: Standard"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6508: MinimizeToTray(); return 0;

        // Aspect Ratio presets (6700..6707)
        case 6700: m_playerEngine.GetVideoRenderer()->SetAspectRatioMode(ASPECT_ORIGINAL); m_uiOverlay.ShowOSD(L"Aspect Ratio: Original (Auto)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6701: m_playerEngine.GetVideoRenderer()->SetAspectRatioMode(ASPECT_16_9); m_uiOverlay.ShowOSD(L"Aspect Ratio: 16:9 (Widescreen)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6702: m_playerEngine.GetVideoRenderer()->SetAspectRatioMode(ASPECT_4_3); m_uiOverlay.ShowOSD(L"Aspect Ratio: 4:3 (Standard TV)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6703: m_playerEngine.GetVideoRenderer()->SetAspectRatioMode(ASPECT_21_9); m_uiOverlay.ShowOSD(L"Aspect Ratio: 21:9 (UltraWide)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6704: m_playerEngine.GetVideoRenderer()->SetAspectRatioMode(ASPECT_FILL); m_uiOverlay.ShowOSD(L"Aspect Ratio: Fill / Stretch"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6705: m_playerEngine.GetVideoRenderer()->SetAspectRatioMode(ASPECT_CINEMASCOPE_235); m_uiOverlay.ShowOSD(L"Aspect Ratio: CinemaScope (2.35:1)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6706: m_playerEngine.GetVideoRenderer()->SetAspectRatioMode(ASPECT_CINEMASCOPE_240); m_uiOverlay.ShowOSD(L"Aspect Ratio: CinemaScope (2.40:1 Anamorphic)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6707: m_playerEngine.GetVideoRenderer()->SetAspectRatioMode(ASPECT_TRUETHEATER_STRETCH); m_uiOverlay.ShowOSD(L"Aspect Ratio: TrueTheater Non-Linear Stretch (16:9)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        // KMPlayer Deinterlacing (6720..6723)
        case 6720: m_userDeinterlaceSet = true; m_playerEngine.GetVideoRenderer()->SetDeinterlaceMode(DEINTERLACE_OFF); m_uiOverlay.ShowOSD(L"Deinterlace: Off"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6721: m_userDeinterlaceSet = true; m_playerEngine.GetVideoRenderer()->SetDeinterlaceMode(DEINTERLACE_BLEND); m_uiOverlay.ShowOSD(L"Deinterlace: KMPlayer Field Blend"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6722: m_userDeinterlaceSet = true; m_playerEngine.GetVideoRenderer()->SetDeinterlaceMode(DEINTERLACE_BOB); m_uiOverlay.ShowOSD(L"Deinterlace: KMPlayer Bob (Line Doubler)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6723: m_userDeinterlaceSet = true; m_playerEngine.GetVideoRenderer()->SetDeinterlaceMode(DEINTERLACE_LINEAR); m_uiOverlay.ShowOSD(L"Deinterlace: KMPlayer Linear Adaptive"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        // Real-Time Shaky Footage Video Stabilization (6725..6727)
        case 6725: m_playerEngine.SetStabilizationMode(STAB_OFF); m_uiOverlay.ShowOSD(L"Video Stabilization: Off"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6726: m_playerEngine.SetStabilizationMode(STAB_SMOOTH); m_uiOverlay.ShowOSD(L"Video Stabilization: Smooth Handheld (10% Overscan)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6727: m_playerEngine.SetStabilizationMode(STAB_STRONG); m_uiOverlay.ShowOSD(L"Video Stabilization: Cinema Tripod / Strong (18% Overscan)"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        // KMPlayer Pan & Scan Zoom (6730..6736)
        case 6730: {
            m_playerEngine.GetVideoRenderer()->AdjustZoom(+0.10f);
            wchar_t zb[32]; swprintf_s(zb, L"Zoom: %d%%", (int)(m_playerEngine.GetVideoRenderer()->GetZoomFactor() * 100));
            m_uiOverlay.ShowOSD(zb);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6731: {
            m_playerEngine.GetVideoRenderer()->AdjustZoom(-0.10f);
            wchar_t zb[32]; swprintf_s(zb, L"Zoom: %d%%", (int)(m_playerEngine.GetVideoRenderer()->GetZoomFactor() * 100));
            m_uiOverlay.ShowOSD(zb);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6732: {
            m_playerEngine.GetVideoRenderer()->ResetPanAndScan();
            m_uiOverlay.ShowOSD(L"Zoom: 100% (Reset)");
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6733: m_playerEngine.GetVideoRenderer()->AdjustPan(-20, 0); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6734: m_playerEngine.GetVideoRenderer()->AdjustPan(+20, 0); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6735: m_playerEngine.GetVideoRenderer()->AdjustPan(0, -20); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6736: m_playerEngine.GetVideoRenderer()->AdjustPan(0, +20); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        // LosslessCut Timeline Zoom (6740..6744)
        case 6740: m_uiOverlay.ToggleTimelineZoom(); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6741: m_uiOverlay.ZoomInTimeline(); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6742: m_uiOverlay.ZoomOutTimeline(); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6743: m_uiOverlay.ResetTimelineZoom(); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6744: {
            if (m_playerEngine.HasLoopA() || m_playerEngine.HasLoopB()) {
                double startSec = m_playerEngine.HasLoopA() ? (m_playerEngine.GetLoopRatioA() * m_playerEngine.GetDuration()) : 0.0;
                double endSec = m_playerEngine.HasLoopB() ? (m_playerEngine.GetLoopRatioB() * m_playerEngine.GetDuration()) : m_playerEngine.GetDuration();
                if (m_playerEngine.HasLoopA()) m_playerEngine.Seek(startSec);
                m_uiOverlay.ZoomToRange(startSec, endSec);
            } else {
                m_uiOverlay.ToggleTimelineZoom();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }

        // Subtitle tracks & colors
        case 6305: {
            std::wstring s = m_playerEngine.CycleSubtitleStream();
            m_uiOverlay.ShowOSD(L"Subtitle: " + s);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case 6310: m_uiOverlay.SetSubtitleColor(RGB(255, 255, 255)); m_uiOverlay.ShowOSD(L"Subtitle Color: White"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6311: m_uiOverlay.SetSubtitleColor(RGB(255, 220, 0)); m_uiOverlay.ShowOSD(L"Subtitle Color: Cinema Yellow"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;
        case 6312: m_uiOverlay.SetSubtitleColor(RGB(0, 220, 255)); m_uiOverlay.ShowOSD(L"Subtitle Color: Cyan Blue"); InvalidateRect(m_hwnd, nullptr, FALSE); return 0;

        // Audio Ripper & Tray
        case 6407: RipAudioTrack(); return 0;
        case 6410: CTutorialDialog::Show(m_hwnd); return 0;
        case 6411: MessageBoxW(m_hwnd, STARPLAYER_FULL_NAME_W L"\nUniversal High-Performance Media Player & Windows Shell Extension\n\nFeatures:\n• Native Direct3D 11 & FFmpeg Hardware Accelerated Engine\n• RealTrimmer Lossless Video Trimming\n• 8 Iconic Skin Pantheon (PotPlayer, Winamp, VLC, RealPlayer, etc.)\n• Dark Onyx & Amber Owner-Drawn Menus\n• Audio Ripper, Normalizer & 10-Band EQ\n• Multi-Monitor Fullscreen & System Tray Player\n\nCopyright (C) 2026 StarPlayer Project.", L"About StarPlayer", MB_OK | MB_ICONINFORMATION); return 0;
        case 8001: m_playerEngine.TogglePlay(); return 0;
        case 8002: NextTrack(); return 0;
        case 8003: PrevTrack(); return 0;
        case 8004: m_playerEngine.ToggleMute(); return 0;
        case 8007: RipAudioTrack(); return 0;
        case 8010: RestoreFromTray(); return 0;
        case 8011: PostMessageW(m_hwnd, WM_CLOSE, 0, 0); return 0;
        case 8015:
            ToggleTaskbarPlayerBar(false);
            return 0;

        case 6601: RegisterFileAssociations(); MessageBoxW(m_hwnd, L"File associations registered successfully in Windows!", L"StarPlayer", MB_OK | MB_ICONINFORMATION); return 0;
        case 6602: UnregisterFileAssociations(); MessageBoxW(m_hwnd, L"File associations removed.", L"StarPlayer", MB_OK | MB_ICONINFORMATION); return 0;
        case 6999: PostMessageW(m_hwnd, WM_CLOSE, 0, 0); return 0;
        }

        // Check audio output device selection range (7361..7376)
        if (cmdId >= 7361 && cmdId <= 7376) {
            size_t di = (size_t)(cmdId - 7361);
            if (di < m_cachedAudioDevs.size()) {
                m_playerEngine.SetOutputDeviceId(m_cachedAudioDevs[di].id);
                m_uiOverlay.ShowOSD(L"Audio Output: " + m_cachedAudioDevs[di].name, 3000);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }

        // Check recent files range (6100..6120)
        if (cmdId >= 6100 && cmdId < 6125) {
            std::vector<std::wstring> recents = GetRecentFiles();
            size_t rIdx = cmdId - 6100;
            if (rIdx < recents.size()) {
                OpenFile(recents[rIdx]);
            }
            return 0;
        }

        // Check audio stream range (6250..6265)
        if (cmdId >= 6250 && cmdId < 6265) {
            int track = cmdId - 6250;
            // Switch to audio track
            while (m_playerEngine.GetCurrentAudioTrack() != track) {
                m_playerEngine.CycleAudioTrack();
            }
            wchar_t ab[32]; swprintf_s(ab, L"Audio Track %d", track + 1);
            m_uiOverlay.ShowOSD(ab);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }

        // Chapter seek range (7110..7139)
        // Custom EQ presets from the registry (7203..7222)
        if (cmdId >= 7203 && cmdId < 7223) {
            auto names = CEqEditorDialog::EnumeratePresets();
            int idx = cmdId - 7203;
            if (idx < (int)names.size()) {
                float gains[10];
                if (CEqEditorDialog::LoadPresetGains(names[idx], gains)) {
                    m_playerEngine.SetEqGains(gains);
                    m_uiOverlay.ShowOSD(L"Equalizer: " + names[idx]);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        // Fullscreen refresh-rate selection (7190..7195): 0=off 1=auto else Hz
        if (cmdId >= 7190 && cmdId < 7196) {
            static const int rateTable[6] = { 0, 1, 24, 30, 50, 60 };
            int idx = cmdId - 7190;
            m_refreshRateMode = rateTable[idx];
            HKEY hKey = NULL;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
                DWORD v = (DWORD)m_refreshRateMode;
                RegSetValueExW(hKey, L"RefreshRateMode", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
                RegCloseKey(hKey);
            }
            // If currently fullscreen, re-evaluate immediately
            if (m_isFullscreen) {
                RestoreDisplayMode();
                ApplyFullscreenRefresh();
            }
            m_uiOverlay.ShowOSD(m_refreshRateMode == 0 ? L"Refresh Rate Switching: OFF"
                              : m_refreshRateMode == 1 ? L"Refresh Rate: Auto (match video)"
                              : L"Refresh Rate: " + std::to_wstring(m_refreshRateMode) + L" Hz", 2500);
            return 0;
        }

        if (cmdId >= 7110 && cmdId < 7140) {
            int chIdx = cmdId - 7110;
            if (m_playerEngine.SeekToChapter(chIdx)) {
                auto chapters = m_playerEngine.GetChapters();
                if (chIdx < (int)chapters.size()) {
                    std::wstring title = chapters[chIdx].title.empty()
                        ? L"" : L": " + chapters[chIdx].title;
                    m_uiOverlay.ShowOSD(L"Chapter " + std::to_wstring(chIdx + 1) + title);
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }

        // Check monitor display range (6520..6535)
        if (cmdId >= 6520 && cmdId < 6535) {
            int mIdx = cmdId - 6520;
            auto monitors = GetMonitors();
            if (mIdx < (int)monitors.size()) {
                MONITORINFO mi = { sizeof(MONITORINFO) };
                if (GetMonitorInfo(monitors[mIdx], &mi)) {
                    if (!m_isFullscreen) {
                        GetWindowRect(m_hwnd, &m_rcRestore);
                        m_isFullscreen = true;
                    }
                    SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
                    SetWindowPos(m_hwnd, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                                 mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                                 SWP_FRAMECHANGED | SWP_SHOWWINDOW);
                    wchar_t b[64];
                    swprintf_s(b, L"Fullscreen: Display %d", mIdx + 1);
                    m_uiOverlay.ShowOSD(b);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        break;
    }
    case WM_SIZE: {
        int w = LOWORD(lParam);
        int h = HIWORD(lParam);
        m_playerEngine.Resize(w, h);
        m_uiOverlay.UpdateLayout(w, h);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_TIMER: {
        if (wParam == APP_TIMER_UI) {
            if (m_jplayHibernateActive) {
                // PowerDVD Say-It-Again temporary dialogue/subtitle auto-restore timer
            if (m_sayItAgainActive && GetTickCount() >= m_sayItAgainEndTick) {
                m_sayItAgainActive = false;
                m_playerEngine.SetDialogueClarifier(m_sayItAgainPrevDialogue);
                if (!m_sayItAgainPrevSubs && m_playerEngine.AreSubtitlesEnabled()) {
                    m_playerEngine.ToggleSubtitles();
                }
            }
            UpdateKeepAwakeState();
                return 0;
            }
            m_uiOverlay.SetPlaybackState(
                m_playerEngine.IsPlaying(),
                m_playerEngine.IsMuted(),
                m_playerEngine.GetVolume(),
                m_playerEngine.GetPosition(),
                m_playerEngine.GetDuration(),
                m_playerEngine.GetSpeed());
            {
                std::wstring priSub;
                bool hasClr = false;
                COLORREF subClr = RGB(255, 255, 255);
                m_playerEngine.GetCurrentSubtitleStyled(priSub, hasClr, subClr);
                std::wstring secSub = m_playerEngine.GetCurrentSecondarySubtitle();
                m_uiOverlay.SetSubtitleStyled(priSub, hasClr, subClr, secSub);
            }
            {
                float lufs = -70.0f, peakDb = -70.0f;
                m_playerEngine.GetLoudnessStats(lufs, peakDb);
                m_uiOverlay.SetLoudnessStats(lufs, peakDb);
                std::vector<float> wf;
                m_playerEngine.GetTimelineWaveform(wf);
                if (!wf.empty()) m_uiOverlay.SetTimelineWaveform(wf);
            }
            m_uiOverlay.SetHdrActive(m_playerEngine.GetVideoRenderer()->IsHdrContentDetected());
            m_uiOverlay.SetSmpteInfo(m_playerEngine.GetVideoFps(), m_playerEngine.GetStartTimecodeSec());
            {
                CVideoRenderer* vr = m_playerEngine.GetVideoRenderer();
                vr->SetSvpPlaybackInfo(m_playerEngine.GetVideoFps(), m_playerEngine.IsPlaying());
                int wantMs = vr->GetSvpRefreshIntervalMs();
                if (wantMs != m_uiTimerMs) {
                    m_uiTimerMs = wantMs;
                    SetTimer(m_hwnd, APP_TIMER_UI, (UINT)m_uiTimerMs, nullptr);
                }
            }
            // PowerDVD Say-It-Again temporary dialogue/subtitle auto-restore timer
            if (m_sayItAgainActive && GetTickCount() >= m_sayItAgainEndTick) {
                m_sayItAgainActive = false;
                m_playerEngine.SetDialogueClarifier(m_sayItAgainPrevDialogue);
                if (!m_sayItAgainPrevSubs && m_playerEngine.AreSubtitlesEnabled()) {
                    m_playerEngine.ToggleSubtitles();
                }
            }
            UpdateKeepAwakeState();
            m_taskbar.UpdatePlaybackState(m_playerEngine.IsPlaying(), m_playerEngine.IsOpening(),
                                          m_playerEngine.GetPosition(), m_playerEngine.GetDuration());
            if (m_taskbarPlayerBar.IsVisible()) {
                SyncTaskbarPlayerBarState();
            }
            if (m_remoteServer.IsRunning() || m_remoteServer.IsWatchPartyClientRunning()) {
                RemotePlayerSnapshot snap;
                snap.isPlaying = m_playerEngine.IsPlaying();
                snap.isMuted = m_playerEngine.IsMuted();
                snap.volume = m_playerEngine.GetVolume();
                snap.positionSec = m_playerEngine.GetPosition();
                snap.durationSec = m_playerEngine.GetDuration();
                snap.title = m_uiOverlay.GetMediaTitle();
                snap.jplayStatus = BuildJplayShortBadge();
                snap.svpStatus = BuildSvpShortBadge();
                m_remoteServer.UpdateSnapshot(snap);
            }
            // Gapless track auto-advance + next-track RAM pre-fetch
            {
                bool shouldLoopSingle = (m_playlist.size() <= 1 || m_uiOverlay.GetRepeatMode() == CUIOverlay::REPEAT_ONE);
                m_playerEngine.SetLoopAtEof(shouldLoopSingle);
                if (!shouldLoopSingle && m_playerEngine.ConsumeEofSignaled()) {
                    NextTrack();
                } else if (m_playlist.size() > 1 && m_playerEngine.GetJplayConfig().memoryPlayback) {
                    double dur = m_playerEngine.GetDuration();
                    double pos = m_playerEngine.GetPosition();
                    if (dur > 15.0 && pos > 1.0 && (dur - pos) < 12.0 && m_playlistIndex >= 0) {
                        int nextIdx = (m_playlistIndex + 1) % (int)m_playlist.size();
                        m_playerEngine.PrefetchNextFileToRam(m_playlist[nextIdx]);
                    }
                }
            }
            // Smart Audio-Device Auto-Switch (Headphone <-> USB DAC profile)
            if (m_smartDeviceAutoSwitch) {
                DWORD nowTick = GetTickCount();
                if (nowTick - m_lastDevCheckTick >= 2500) {
                    m_lastDevCheckTick = nowTick;
                    CheckSmartAudioDeviceProfile();
                }
            }
            if (m_slideshowIntervalSec > 0 && m_playerEngine.IsStillImage() && m_playlist.size() > 1) {
                DWORD nowT = GetTickCount();
                if (nowT - m_lastSlideTick >= (DWORD)(m_slideshowIntervalSec * 1000)) {
                    m_lastSlideTick = nowT;
                    NextTrack();
                }
            }
            MediaStats st = m_playerEngine.GetStats();
            SvpTelemetry svpTel = m_playerEngine.GetVideoRenderer()->GetSvpTelemetry();
            wchar_t svpLine[192] = {};
            if (svpTel.active) {
                swprintf_s(svpLine, L"ON %.1f -> %.0f fps (%s, %dHz)%s%s",
                    svpTel.sourceFps, svpTel.targetFps,
                    CVideoRenderer::GetSvpProfileName(svpTel.effectiveProfile),
                    svpTel.screenRefreshHz,
                    svpTel.outerLightActive ? L" | SVPlight" : L"",
                    (svpTel.cropTop > 0 || svpTel.cropBottom > 0) ? L" | BB" : L"");
            } else {
                swprintf_s(svpLine, L"Standby (%dHz screen)%s",
                    svpTel.screenRefreshHz,
                    svpTel.outerLightActive ? L" | SVPlight ON" : L"");
            }
            JplayTelemetry jTel = m_playerEngine.GetJplayTelemetry();
            wchar_t jplayLine[192] = {};
            swprintf_s(jplayLine, L"%s | %s | %dHz/%dbit | DAC %dHz (%.1fms)%s%s",
                CAudioRenderer::GetJplayEngineName(jTel.engine),
                jTel.exclusiveActive ? L"WASAPI Excl" : (jTel.eventDrivenActive ? L"WASAPI Event" : L"WASAPI Shared"),
                jTel.outputSampleRate, jTel.outputBitDepth,
                jTel.dacLinkHz, jTel.actualBufferMs,
                jTel.bitPerfectActive ? L" | Bit-Perfect" : L"",
                jTel.memoryPlaybackActive ? L" | RAM" : L"");
            wchar_t hudBuf[1024] = {};
            swprintf_s(hudBuf,
#if defined(_WIN64)
                L"[" STARPLAYER_FULL_NAME_W L" x64]\n"
#else
                L"[" STARPLAYER_FULL_NAME_W L" x86]\n"
#endif
                L"------------------------------------\n"
                L"Video Codec : %s\n"
                L"Resolution  : %dx%d (%d deg, %s)\n"
                L"Decoder     : %s\n"
                L"Frame Rate  : %.2f fps\n"
                L"SVP Video   : %s\n"
                L"Audio Codec : %s (%d Ch, %d Hz)\n"
                L"JPLAY Audio : %s\n"
                L"Audio DSP   : %s\n"
                L"Sub Sync    : %+.2f sec (Size %dpt, Pos %+dpx)\n"
                L"Bitrate     : %lld kbps\n"
                L"Markers     : %zu Chapters, %zu Bookmarks\n"
                L"A-B Loop    : %s",
                st.videoCodec.c_str(), st.width, st.height,
                m_playerEngine.GetRotationDegrees(), m_playerEngine.IsFlippedHorizontal() ? L"Mirrored" : L"Normal",
                st.decoder.c_str(), st.fps,
                svpLine,
                st.audioCodec.c_str(), st.channels, st.sampleRate,
                jplayLine,
                jTel.bitPerfectActive ? L"BYPASSED (JPLAY Bit-Perfect Direct)" :
                (m_playerEngine.IsNormalizerEnabled() && m_playerEngine.IsNoiseReductionEnabled()) ? L"Normalizer + Noise Reducer" :
                m_playerEngine.IsNormalizerEnabled() ? L"Normalizer (Night Mode)" :
                m_playerEngine.IsNoiseReductionEnabled() ? L"Noise Reducer (Hiss/Hum)" :
                m_playerEngine.IsVoiceEmphasisEnabled() ? L"Voice Emphasis" :
                m_playerEngine.IsCrystalityEnabled() ? L"Crystality" : L"Standard (Direct)",
                m_playerEngine.GetSubtitleSyncOffsetMs() / 1000.0,
                m_uiOverlay.GetSubtitleFontSize(), m_uiOverlay.GetSubtitlePosition(),
                st.bitrate / 1000,
                m_playerEngine.GetChapterRatios().size(), m_playerEngine.GetBookmarkRatios().size(),
                m_playerEngine.HasLoopB() ? L"ACTIVE" : (m_playerEngine.HasLoopA() ? L"Point A Set" : L"OFF"));
            m_uiOverlay.SetHWAccelName(m_playerEngine.GetHWAccelName());
            m_uiOverlay.SetStatsText(hudBuf);
            m_uiOverlay.SetMarkers(m_playerEngine.GetChapterRatios(), m_playerEngine.GetChapterTitles(), m_playerEngine.GetBookmarkRatios());
            {
                auto bmList = m_playerEngine.GetBookmarkList();
                std::vector<std::wstring> bNames, bNotes;
                bNames.reserve(bmList.size());
                bNotes.reserve(bmList.size());
                for (const auto& b : bmList) {
                    bNames.push_back(b.name);
                    bNotes.push_back(b.note);
                }
                m_uiOverlay.SetBookmarkLabels(bNames, bNotes);
            }
            m_uiOverlay.SetLoopRatios(m_playerEngine.GetLoopRatioA(), m_playerEngine.GetLoopRatioB());
            m_uiOverlay.SetBraviaEngineMode(m_playerEngine.GetVideoRenderer()->GetPixelShaderName());

            // Chapter transition OSD ("Chapter 3: Title" when crossing a boundary)
            {
                int chIdx = m_playerEngine.GetChapterIndexAt(m_playerEngine.GetPosition());
                if (chIdx != m_lastChapterIndex) {
                    m_lastChapterIndex = chIdx;
                    if (chIdx >= 0) {
                        auto chapters = m_playerEngine.GetChapters();
                        if (chIdx < (int)chapters.size()) {
                            const std::wstring& t = chapters[chIdx].title;
                            // Auto-Skip Intro / Opening / Credits chapters when enabled
                            bool skippedChapter = false;
                            if (m_autoSkipIntroCredits && !t.empty()) {
                                std::wstring tl = t;
                                std::transform(tl.begin(), tl.end(), tl.begin(), ::towlower);
                                bool isIntro = (tl.find(L"intro") != std::wstring::npos ||
                                                tl.find(L"opening") != std::wstring::npos ||
                                                tl == L"op" || tl.find(L"recap") != std::wstring::npos);
                                bool isCredits = (tl.find(L"credit") != std::wstring::npos ||
                                                  tl.find(L"ending") != std::wstring::npos ||
                                                  tl == L"ed" || tl.find(L"outro") != std::wstring::npos);
                                if (isIntro && chIdx + 1 < (int)chapters.size()) {
                                    m_playerEngine.SeekToChapter(chIdx + 1);
                                    m_uiOverlay.ShowOSD(L"Auto-Skipped: " + t, 2800);
                                    skippedChapter = true;
                                } else if (isCredits && m_playlist.size() > 1) {
                                    m_uiOverlay.ShowOSD(L"Auto-Skipped Credits \x2192 Next Track", 2800);
                                    NextTrack();
                                    skippedChapter = true;
                                }
                            }
                            if (!skippedChapter) {
                                wchar_t cb[320];
                                if (t.empty()) swprintf_s(cb, L"Chapter %d", chIdx + 1);
                                else swprintf_s(cb, L"Chapter %d: %s", chIdx + 1, t.c_str());
                                m_uiOverlay.ShowOSD(cb, 2500);
                            }
                        }
                    }
                }
            }

            // Real-Time Audio Spectrum
            float spec[16];
            m_playerEngine.GetSpectrum(spec, 16);
            m_uiOverlay.SetSpectrum(spec, 16);

            // A|B comparison transport sync
            SyncComparisonEngine();

            // .lrc synced lyrics display
            {
                std::wstring lyrCur, lyrNext;
                if (m_playerEngine.HasLyrics()) {
                    m_playerEngine.GetCurrentLyric(lyrCur, lyrNext);
                    m_uiOverlay.SetLyricsText(lyrCur, lyrNext);
                } else {
                    m_uiOverlay.SetLyricsText(L"", L"");
                }
            }

            // Sleep Timer countdown / end-of-file trigger
            if (m_sleepMode == 1) {
                DWORD nowTick = GetTickCount();
                if (nowTick >= m_sleepDeadlineTick) {
                    m_sleepMode = 0;
                    ExecuteSleepAction();
                } else if (!m_sleepWarned && m_sleepDeadlineTick - nowTick < 60000) {
                    m_sleepWarned = true;
                    m_uiOverlay.ShowOSD(L"Sleep Timer: 60 seconds remaining!", 5000);
                }
            } else if (m_sleepMode == 2) {
                double dur = m_playerEngine.GetDuration();
                double pos = m_playerEngine.GetPosition();
                if (dur > 0.0 && pos >= dur - 0.4) {
                    m_sleepMode = 0;
                    ExecuteSleepAction();
                }
            }

            // Periodic playback position memory (every 5s)
            static DWORD s_lastSavePosTime = 0;
            DWORD curTime = GetTickCount();
            if (curTime - s_lastSavePosTime >= 5000) {
                s_lastSavePosTime = curTime;
                SavePlaybackPosition();
            }

            // Opt-in automatic update check (once per 24h, disabled by default)
            {
                static bool s_updChecked = false;
                if (!s_updChecked && curTime > 8000) {
                    s_updChecked = true;
                    HKEY hKey = NULL;
                    DWORD want = 0, last = 0, cb = sizeof(DWORD);
                    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
                        RegQueryValueExW(hKey, L"CheckUpdates", NULL, NULL, (LPBYTE)&want, &cb);
                        cb = sizeof(DWORD);
                        RegQueryValueExW(hKey, L"LastUpdateCheck", NULL, NULL, (LPBYTE)&last, &cb);
                        RegCloseKey(hKey);
                    }
                    if (want && (last == 0 || curTime - last > 24u * 3600u * 1000u)) {
                        HKEY hW = NULL;
                        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, NULL, 0, KEY_WRITE, NULL, &hW, NULL) == ERROR_SUCCESS) {
                            DWORD now = curTime;
                            RegSetValueExW(hW, L"LastUpdateCheck", 0, REG_DWORD, (const BYTE*)&now, sizeof(DWORD));
                            RegCloseKey(hW);
                        }
                        CheckForUpdates(false);
                    }
                }
            }


            if (m_uiOverlay.CheckIdleTimeout(GetTickCount())) {
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (m_uiOverlay.IsVisible() || m_showFullscreenVis) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_SETCURSOR: {
        if (LOWORD(lParam) == HTCLIENT) {
            if (m_isDraggingCanvas) {
                SetCursor(LoadCursor(NULL, IDC_SIZEALL));
                return TRUE;
            }
            if (m_playerEngine.GetVideoRenderer()->GetZoomFactor() > 1.001f && !m_uiOverlay.IsHoveringSeek()) {
                SetCursor(LoadCursor(NULL, IDC_HAND));
                return TRUE;
            }
        }
        break;
    }
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lParam);
        int y = GET_Y_LPARAM(lParam);
        RECT rc;
        GetClientRect(hwnd, &rc);
        TRACKMOUSEEVENT tme = { sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);

        // LosslessCut & KMPlayer Canvas Drag Panning + VLC 360 VR Mouse Look
        if (m_isDraggingCanvas) {
            int dx = x - m_dragLastMouse.x;
            int dy = y - m_dragLastMouse.y;
            m_dragLastMouse.x = x;
            m_dragLastMouse.y = y;
            if (m_playerEngine.GetVideoRenderer()->IsVr360Enabled()) {
                m_playerEngine.GetVideoRenderer()->AdjustVr360View((float)dx * 0.35f, (float)dy * 0.35f, 0.0f);
            } else {
                m_playerEngine.GetVideoRenderer()->AdjustPan(dx, dy);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        // Mouse gesture sampling (right button held)
        if (m_gestureTracking) {
            int dx = x - m_gestureLastSample.x;
            int dy = y - m_gestureLastSample.y;
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            if (adx * adx + ady * ady > 24 * 24) {
                wchar_t dir = (adx > ady) ? ((dx > 0) ? L'R' : L'L')
                                          : ((dy > 0) ? L'D' : L'U');
                if (m_gestureSequence.empty() || m_gestureSequence.back() != dir) {
                    if (m_gestureSequence.size() < 2) m_gestureSequence += dir;
                }
                m_gestureLastSample.x = x;
                m_gestureLastSample.y = y;
                std::wstring arrows;
                for (wchar_t c : m_gestureSequence) {
                    arrows += (c == L'R') ? L"\x2192" : (c == L'L') ? L"\x2190"
                            : (c == L'U') ? L"\x2191" : L"\x2193";
                }
                m_uiOverlay.ShowOSD(L"Gesture: " + arrows, 1200);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }

        CUIOverlay::Action act = m_uiOverlay.OnMouseMove(x, y, rc.right, rc.bottom);
        if (act == CUIOverlay::ACTION_SEEK) {
            m_playerEngine.Seek(m_uiOverlay.GetScrubRatio());
        } else if (act == CUIOverlay::ACTION_VOLUME_SLIDER) {
            m_playerEngine.SetVolume(m_uiOverlay.GetVolume());
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE: {
        m_uiOverlay.OnMouseLeave();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        short zDelta = GET_WHEEL_DELTA_WPARAM(wParam);
        WORD fwKeys = LOWORD(wParam);
        bool isCtrlDown = (fwKeys & MK_CONTROL) != 0;
        bool isShiftDown = (fwKeys & MK_SHIFT) != 0;

        if (m_uiOverlay.IsPlaylistVisible()) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hwnd, &pt);
            if (pt.x >= rc.right - 280) {
                m_uiOverlay.ScrollPlaylist(zDelta / 120);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }

        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &pt);

        // 1. LosslessCut Timeline Zoom: Wheel over Video Peek strip or Seekbar, Ctrl+Wheel over seekbar, or Shift+Wheel anywhere
        if (m_uiOverlay.IsPointInPeekStrip(pt.x, pt.y) || m_uiOverlay.IsHoveringSeek() ||
            (isCtrlDown && isShiftDown) || isShiftDown) {
            if (zDelta > 0) m_uiOverlay.ZoomInTimeline();
            else m_uiOverlay.ZoomOutTimeline();
            wchar_t zb[48];
            float tz = m_uiOverlay.GetTimelineZoom();
            if (tz <= 1.01f) swprintf_s(zb, L"Timeline Zoom: 1x (Full)");
            else swprintf_s(zb, L"Timeline Zoom: %.0fx", tz);
            m_uiOverlay.ShowOSD(zb, 1200);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        // 2. LosslessCut Video Canvas Zoom (or VLC 360 VR FOV Zoom): Ctrl + Wheel over video canvas
        if (isCtrlDown) {
            if (m_playerEngine.GetVideoRenderer()->IsVr360Enabled()) {
                m_playerEngine.GetVideoRenderer()->AdjustVr360View(0.0f, 0.0f, (zDelta > 0) ? -5.0f : +5.0f);
                VlcVideoConfig vc = m_playerEngine.GetVideoRenderer()->GetVlcVideoConfig();
                wchar_t zb[48]; swprintf_s(zb, L"360\x00B0 VR FOV: %.0f\x00B0", vc.vrFovDeg);
                m_uiOverlay.ShowOSD(zb);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = max(1, rc.right - rc.left);
            int h = max(1, rc.bottom - rc.top);
            float delta = (zDelta > 0) ? +0.15f : -0.15f;
            m_playerEngine.GetVideoRenderer()->AdjustZoomAt(delta, pt.x, pt.y, w, h);
            wchar_t zb[48];
            int zPct = (int)(m_playerEngine.GetVideoRenderer()->GetZoomFactor() * 100);
            if (zPct == 100) swprintf_s(zb, L"Zoom: 100%% (Fit)");
            else swprintf_s(zb, L"Zoom: %d%%", zPct);
            m_uiOverlay.ShowOSD(zb);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        // 3. Normal Volume Scroll
        float deltaVol = (zDelta > 0) ? +0.05f : -0.05f;
        m_playerEngine.VolumeChange(deltaVol);
        int pct = (int)(m_playerEngine.GetVolume() * 100);
        wchar_t wbuf[32]; swprintf_s(wbuf, L"Volume %d%%", pct);
        m_uiOverlay.ShowOSD(wbuf);
        m_uiOverlay.SetVisible(true);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        int y = GET_Y_LPARAM(lParam);
        RECT rcC; GetClientRect(hwnd, &rcC);
        if (m_uiOverlay.IsPointInTransportBar(y, rcC.bottom)) {
            return 0; // Never toggle fullscreen when double-clicking seekbar, volume, or Video Peek strip
        }
        ToggleFullscreen();
        return 0;
    }
    case WM_LBUTTONDOWN: {
        ::SetFocus(hwnd);
        int x = GET_X_LPARAM(lParam);
        int y = GET_Y_LPARAM(lParam);
        RECT rcClient; GetClientRect(hwnd, &rcClient);

        if (m_isMiniPlayer && !m_appbarDocked && !m_taskbarDocked && y < 38) {
            CUIOverlay::Action miniAct = m_uiOverlay.OnMouseDown(x, y);
            if (miniAct == CUIOverlay::ACTION_MINI_PLAYER_TOGGLE) {
                ToggleMiniPlayer();
                return 0;
            }
            if (x >= m_uiOverlay.GetMiniCloseRect().left) { // Close button
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            if (GetCapture() == hwnd) ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }

        CUIOverlay::Action act = m_uiOverlay.OnMouseDown(x, y);
        if (m_uiOverlay.IsScrubbing() || m_uiOverlay.IsDraggingVolume()) {
            SetCapture(hwnd);
        }

        if (act == CUIOverlay::ACTION_PEEK_TOGGLE) {
            m_uiOverlay.ShowOSD(m_uiOverlay.IsVideoPeekVisible() ? L"Video Peek Filmstrip: ON" : L"Video Peek Filmstrip: OFF", 1600);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        } else if (act == CUIOverlay::ACTION_PEEK_ZOOM_IN ||
                   act == CUIOverlay::ACTION_PEEK_ZOOM_OUT ||
                   act == CUIOverlay::ACTION_PEEK_ZOOM_RESET) {
            wchar_t zb[48];
            float tz = m_uiOverlay.GetTimelineZoom();
            if (tz <= 1.01f) swprintf_s(zb, L"Timeline Zoom: 1x (Full)");
            else swprintf_s(zb, L"Timeline Zoom: %.0fx", tz);
            m_uiOverlay.ShowOSD(zb, 1300);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        } else if (act == CUIOverlay::ACTION_PEEK_SEEK) {
            double r = m_uiOverlay.GetPeekClickedRatio();
            m_playerEngine.Seek(r);
            double targetSec = r * m_playerEngine.GetDuration();
            m_uiOverlay.SetSeekPositionImmediate(targetSec);
            int s = (int)targetSec;
            wchar_t pb[48];
            swprintf_s(pb, L"Video Peek Jump: %02d:%02d", s / 60, s % 60);
            m_uiOverlay.ShowOSD(pb, 1400);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        } else if (act == CUIOverlay::ACTION_PLAYLIST_ITEM_CLICKED) {
            PlayIndex(m_uiOverlay.GetClickedPlaylistItem());
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        } else if (act == CUIOverlay::ACTION_PLAYLIST_TOGGLE) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        } else if (act == CUIOverlay::ACTION_TOGGLE_REPEAT) {
            const wchar_t* rTxt = (m_uiOverlay.GetRepeatMode() == CUIOverlay::REPEAT_ONE) ? L"Repeat: Track" :
                                  (m_uiOverlay.GetRepeatMode() == CUIOverlay::REPEAT_ALL) ? L"Repeat: All" : L"Repeat: Off";
            m_uiOverlay.ShowOSD(rTxt);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        } else if (act == CUIOverlay::ACTION_TOGGLE_SHUFFLE) {
            m_uiOverlay.ShowOSD(m_uiOverlay.IsShuffle() ? L"Shuffle: ON" : L"Shuffle: OFF");
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        } else if (act == CUIOverlay::ACTION_MINI_PLAYER_TOGGLE) {
            if (m_appbarDocked || m_taskbarDocked) ToggleAppbarDock(m_taskbarDocked);
            else ToggleMiniPlayer();
            return 0;
        }
        if (act == CUIOverlay::ACTION_STOP) {
            m_playerEngine.Stop();
            m_uiOverlay.ShowOSD(L"Stopped");
        } else if (act == CUIOverlay::ACTION_TOGGLE_HW_ACCEL) {
            const wchar_t* hwName = m_playerEngine.CycleHWAccel();
            m_uiOverlay.SetHWAccelName(hwName);
            std::wstring osd = L"Decoder: ";
            osd += hwName;
            m_uiOverlay.ShowOSD(osd);
        } else if (act == CUIOverlay::ACTION_TOGGLE_PLAY) {
            m_playerEngine.TogglePlay();
        } else if (act == CUIOverlay::ACTION_TOGGLE_MUTE) {
            m_playerEngine.ToggleMute();
            m_uiOverlay.ShowOSD(m_playerEngine.IsMuted() ? L"Muted" : L"Unmuted");
        } else if (act == CUIOverlay::ACTION_VOLUME_SLIDER) {
            m_playerEngine.SetVolume(m_uiOverlay.GetVolume());
            wchar_t vb[32]; swprintf_s(vb, L"Volume: %d%%", (int)(m_uiOverlay.GetVolume() * 100.0f + 0.5f));
            m_uiOverlay.ShowOSD(vb, 900);
        } else if (act == CUIOverlay::ACTION_CYCLE_SPEED) {
            m_playerEngine.CycleSpeed();
            wchar_t sbuf[32]; swprintf_s(sbuf, L"Speed %.2fx", m_playerEngine.GetSpeed());
            m_uiOverlay.ShowOSD(sbuf);
        } else if (act == CUIOverlay::ACTION_OPEN_URL) {
            if (GetCapture() == hwnd) ReleaseCapture();
            OpenUrlDialog();
        } else if (act == CUIOverlay::ACTION_CYCLE_SKIN) {
            m_uiOverlay.CycleSkin();
        } else if (act == CUIOverlay::ACTION_CYCLE_BRAVIA_ENGINE) {
            PixelShaderEffect cur = m_playerEngine.GetVideoRenderer()->GetPixelShader();
            PixelShaderEffect next;
            if (cur == SHADER_BRAVIA_ENGINE) next = SHADER_BRAVIA_ENGINE_2;
            else if (cur == SHADER_BRAVIA_ENGINE_2) next = SHADER_X_REALITY;
            else if (cur == SHADER_X_REALITY) next = SHADER_NONE;
            else next = SHADER_BRAVIA_ENGINE;
            m_playerEngine.GetVideoRenderer()->SetPixelShader(next);
            std::wstring osd = L"Sony BRAVIA Engine: ";
            osd += m_playerEngine.GetVideoRenderer()->GetPixelShaderName();
            m_uiOverlay.ShowOSD(osd);
            m_uiOverlay.SetBraviaEngineMode(m_playerEngine.GetVideoRenderer()->GetPixelShaderName());
        } else if (act == CUIOverlay::ACTION_CYCLE_AUDIO) {
            int trackNum = m_playerEngine.CycleAudioTrack();
            wchar_t abuf[32]; swprintf_s(abuf, L"Audio Track %d/%d", trackNum, m_playerEngine.GetAudioTrackCount());
            m_uiOverlay.ShowOSD(abuf);
        } else if (act == CUIOverlay::ACTION_TOGGLE_SUBTITLES) {
            m_playerEngine.ToggleSubtitles();
            m_uiOverlay.ShowOSD(m_playerEngine.AreSubtitlesEnabled() ? L"Subtitles ON" : L"Subtitles OFF");
        } else if (act == CUIOverlay::ACTION_SNAPSHOT) {
            std::wstring savedPath;
            if (m_playerEngine.CaptureSnapshot(savedPath)) {
                m_uiOverlay.ShowOSD(L"Snapshot Saved & Copied to Clipboard");
            }
        } else if (act == CUIOverlay::ACTION_PREV_TRACK) {
            PrevTrack();
        } else if (act == CUIOverlay::ACTION_NEXT_TRACK) {
            NextTrack();
        } else if (act == CUIOverlay::ACTION_TOGGLE_FULLSCREEN) {
            ToggleFullscreen();
        } else if (act == CUIOverlay::ACTION_OPEN_FILE) {
            if (GetCapture() == hwnd) ReleaseCapture();
            OpenMediaFileDialog();
        } else if (act == CUIOverlay::ACTION_OPEN_MERGER) {
            if (GetCapture() == hwnd) ReleaseCapture();
            LaunchVideoMerger(false);
        } else if (act == CUIOverlay::ACTION_MERGE_PLAYLIST) {
            if (GetCapture() == hwnd) ReleaseCapture();
            LaunchVideoMerger(true);
        } else if (act == CUIOverlay::ACTION_OPEN_CODECS) {
            if (GetCapture() == hwnd) ReleaseCapture();
            CCodecManagerDialog::Show(m_hwnd);
        } else if (act == CUIOverlay::ACTION_SEEK) {
            m_playerEngine.Seek(m_uiOverlay.GetScrubRatio());
        } else if (act == CUIOverlay::ACTION_NONE) {
            if (m_uiOverlay.IsPointInTransportBar(y, rcClient.bottom)) {
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0; // Do not toggle play when clicking transport bar padding
            }
            if (m_playerEngine.GetVideoRenderer()->IsVr360Enabled() ||
                m_playerEngine.GetVideoRenderer()->GetZoomFactor() > 1.001f || (GetKeyState(VK_MENU) & 0x8000) != 0) {
                m_isDraggingCanvas = true;
                m_dragLastMouse.x = x;
                m_dragLastMouse.y = y;
                SetCapture(hwnd);
                return 0;
            }
            if (m_playerEngine.GetDuration() > 0.0 && !m_playerEngine.IsPlaying()) {
                m_playerEngine.Play();
            }
            m_uiOverlay.SetVisible(true);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        int x = GET_X_LPARAM(lParam);
        int y = GET_Y_LPARAM(lParam);
        if (m_isDraggingCanvas) {
            m_isDraggingCanvas = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            return 0;
        }
        if (GetCapture() == hwnd) ReleaseCapture();
        CUIOverlay::Action act = m_uiOverlay.OnMouseUp(x, y);
        if (act == CUIOverlay::ACTION_SEEK) {
            m_playerEngine.Seek(m_uiOverlay.GetScrubRatio());
        } else if (act == CUIOverlay::ACTION_VOLUME_SLIDER) {
            m_playerEngine.SetVolume(m_uiOverlay.GetVolume());
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MBUTTONDOWN: {
        int x = GET_X_LPARAM(lParam);
        int y = GET_Y_LPARAM(lParam);
        m_isDraggingCanvas = true;
        m_dragLastMouse.x = x;
        m_dragLastMouse.y = y;
        SetCapture(hwnd);
        return 0;
    }
    case WM_MBUTTONUP: {
        if (m_isDraggingCanvas) {
            m_isDraggingCanvas = false;
            ReleaseCapture();
        }
        return 0;
    }
    case WM_RBUTTONDOWN: {
        if (m_gesturesEnabled) {
            m_gestureTracking = true;
            m_gestureSequence.clear();
            m_gestureLastSample.x = GET_X_LPARAM(lParam);
            m_gestureLastSample.y = GET_Y_LPARAM(lParam);
            SetCapture(hwnd);
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        if (m_gestureTracking) {
            m_gestureTracking = false;
            ReleaseCapture();
            if (!m_gestureSequence.empty()) {
                std::wstring seq = m_gestureSequence;
                m_gestureSequence.clear();
                HandleGestureAction(seq);
                return 0; // gesture consumed: no context menu
            }
        }
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ClientToScreen(hwnd, &pt);
        ShowContextMenu(pt.x, pt.y);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP hDrop = (HDROP)wParam;
        UINT dropCount = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> droppedMedia;
        for (UINT i = 0; i < dropCount; ++i) {
            wchar_t droppedPath[MAX_PATH] = {};
            if (DragQueryFileW(hDrop, i, droppedPath, MAX_PATH)) {
                std::wstring ext = std::filesystem::path(droppedPath).extension().wstring();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
                if (ext == L".srt" || ext == L".vtt" || ext == L".ass" || ext == L".ssa" || ext == L".sub") {
                    if (m_playerEngine.LoadSubtitleFile(droppedPath)) {
                        std::wstring fName = std::filesystem::path(droppedPath).filename().wstring();
                        m_uiOverlay.ShowOSD(L"Subtitles Loaded: " + fName);
                    } else {
                        m_uiOverlay.ShowOSD(L"Failed to load subtitles");
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else {
                    droppedMedia.push_back(droppedPath);
                }
            }
        }
        DragFinish(hDrop);
        if (!droppedMedia.empty()) {
            OpenFile(droppedMedia[0]);
            if (droppedMedia.size() > 1) {
                std::vector<std::wstring> extra(droppedMedia.begin() + 1, droppedMedia.end());
                EnqueueFiles(extra);
                m_uiOverlay.ShowOSD(L"Queued " + std::to_wstring(droppedMedia.size()) +
                                    L" files — Press Ctrl+Shift+M to Merge Losslessly", 3500);
            }
        }
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        if (HandleShortcut(wParam, lParam)) {
            return 0;
        }
        break;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = max(1, rc.right - rc.left);
        int h = max(1, rc.bottom - rc.top);

        HDC memDC = CreateCompatibleDC(hdc);
        HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

        if (m_compareMode && m_compareEngine) {
            // A|B split screen: left half = main video, right half = comparison
            int halfW = w / 2;
            m_playerEngine.GetVideoRenderer()->Paint(memDC, halfW, h, 0, halfW);
            m_compareEngine->GetVideoRenderer()->Paint(memDC, w - halfW, h, halfW, w - halfW);

            // Divider
            HPEN hDiv = CreatePen(PS_SOLID, 2, RGB(0, 200, 255));
            HGDIOBJ hOldPen = SelectObject(memDC, hDiv);
            MoveToEx(memDC, halfW, 0, nullptr);
            LineTo(memDC, halfW, h);
            SelectObject(memDC, hOldPen);
            DeleteObject(hDiv);

            // A/B labels
            HFONT hLbl = DarkUI::MakeFont(16, FW_BOLD);
            HGDIOBJ hOldFont = SelectObject(memDC, hLbl);
            SetBkMode(memDC, TRANSPARENT);
            std::wstring nameA = std::filesystem::path(m_currentFile).filename().wstring();
            std::wstring nameB = std::filesystem::path(m_compareFile).filename().wstring();
            if (nameA.size() > 40) nameA = nameA.substr(0, 40) + L"…";
            if (nameB.size() > 40) nameB = nameB.substr(0, 40) + L"…";
            RECT rcA = { 10, 10, halfW - 10, 34 };
            RECT rcB = { halfW + 10, 10, w - 10, 34 };
            SetTextColor(memDC, RGB(0, 0, 0));
            RECT rcAs = { rcA.left + 1, rcA.top + 1, rcA.right + 1, rcA.bottom + 1 };
            RECT rcBs = { rcB.left + 1, rcB.top + 1, rcB.right + 1, rcB.bottom + 1 };
            DrawTextW(memDC, (L"A  " + nameA).c_str(), -1, &rcAs, DT_SINGLELINE | DT_LEFT);
            DrawTextW(memDC, (L"B (muted)  " + nameB).c_str(), -1, &rcBs, DT_SINGLELINE | DT_LEFT);
            SetTextColor(memDC, RGB(0, 220, 255));
            DrawTextW(memDC, (L"A  " + nameA).c_str(), -1, &rcA, DT_SINGLELINE | DT_LEFT);
            DrawTextW(memDC, (L"B (muted)  " + nameB).c_str(), -1, &rcB, DT_SINGLELINE | DT_LEFT);
            SelectObject(memDC, hOldFont);
            DeleteObject(hLbl);
        } else {
            m_playerEngine.GetVideoRenderer()->Paint(memDC, w, h);
        }

        // MilkDrop-style fullscreen visualizer replaces the video picture
        if (!m_compareMode && m_showFullscreenVis && m_pVis) {
            float visSpec[16] = {};
            static float visWave[2048] = {};
            m_playerEngine.GetSpectrum(visSpec, 16);
            m_playerEngine.GetWaveform(visWave, 2048);
            m_pVis->Render(memDC, w, h, visSpec, visWave, 2048, m_playerEngine.IsPlaying());
        }

        std::vector<uint8_t> thumbBgra;
        const int peekW = 224, peekH = 126;
        if ((m_uiOverlay.IsHoveringSeek() || m_uiOverlay.IsScrubbing()) && !m_uiOverlay.IsVideoPeekVisible()) {
            double peekRatio = m_uiOverlay.IsScrubbing() ? m_uiOverlay.GetScrubRatio() : m_uiOverlay.GetHoverRatio();
            m_playerEngine.GetPeekThumbnailAsync(peekRatio, peekW, peekH, hwnd, thumbBgra);
        }
        if (m_uiOverlay.IsVideoPeekVisible() && m_playerEngine.GetDuration() > 0.0) {
            double winStart = 0.0, winEnd = m_playerEngine.GetDuration();
            m_uiOverlay.GetTimelineWindow(winStart, winEnd);
            double dur = m_playerEngine.GetDuration();
            int nTiles = m_uiOverlay.GetRecommendedPeekCount(w);
            std::vector<PeekTile> rawTiles;
            m_playerEngine.GetPeekFilmstripAsync(nTiles, winStart / dur, winEnd / dur, 160, 90, hwnd, rawTiles);
            std::vector<UIPeekTile> uiTiles;
            uiTiles.reserve(rawTiles.size());
            for (auto& rt : rawTiles) {
                UIPeekTile ut;
                ut.ratio = rt.ratio;
                ut.width = rt.width;
                ut.height = rt.height;
                ut.bgra = std::move(rt.bgra);
                ut.ready = rt.ready;
                uiTiles.push_back(std::move(ut));
            }
            m_uiOverlay.SetVideoPeekTiles(std::move(uiTiles));
        }
        m_uiOverlay.Paint(memDC, w, h, thumbBgra.empty() ? nullptr : &thumbBgra, peekW, peekH);

        BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, oldBmp);
        DeleteObject(memBmp);
        DeleteDC(memDC);

        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_HOTKEY:
        if (wParam == 9001) {
            ToggleBossKey();
            return 0;
        } else if (wParam == 9010) {
            m_playerEngine.TogglePlay();
            if (m_taskbarPlayerBar.IsVisible()) { SyncTaskbarPlayerBarState(); m_taskbarPlayerBar.FlashPlayInfo(1800); }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        } else if (wParam == 9011) {
            NextTrack();
            return 0;
        } else if (wParam == 9012) {
            PrevTrack();
            return 0;
        } else if (wParam == 9013) {
            m_playerEngine.VolumeChange(+0.05f);
            if (m_taskbarPlayerBar.IsVisible()) { SyncTaskbarPlayerBarState(); m_taskbarPlayerBar.FlashPlayInfo(1800); }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        } else if (wParam == 9014) {
            m_playerEngine.VolumeChange(-0.05f);
            if (m_taskbarPlayerBar.IsVisible()) { SyncTaskbarPlayerBarState(); m_taskbarPlayerBar.FlashPlayInfo(1800); }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_DESTROY:
        SetGlobalHotkeys(false);
        if (m_jplayHibernateActive) {
            ExitJplayHibernateMode();
        }
        m_taskbarPlayerBar.Destroy();
        if (m_isBossHidden) {
            UnregisterHotKey(m_hwnd, 9001);
            m_isBossHidden = false;
        }
        SaveWindowSettings();
        SaveBookmarks();
        SavePlaybackPosition();
        RestoreDisplayMode();
        StopVideoComparison();
        if (m_appbarDocked || m_taskbarDocked) {
            APPBARDATA abd = { sizeof(abd), m_hwnd };
            SHAppBarMessage(ABM_REMOVE, &abd);
        }
        CVideoRecorder::Stop();
        m_remoteServer.Stop();
        m_remoteServer.StopWatchPartyClient();
        m_taskbar.Cleanup();
        SetThreadExecutionState(ES_CONTINUOUS);
        m_playerEngine.CancelPendingOpen();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void CStarPlayerApp::RunMessageLoop() {
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}


void CStarPlayerApp::CopyFileToClipboard() {
    if (m_currentFile.empty()) return;

    if (OpenClipboard(m_hwnd)) {
        EmptyClipboard();

        // 1. Text Path
        size_t pathBytes = (m_currentFile.length() + 1) * sizeof(wchar_t);
        HGLOBAL hgText = GlobalAlloc(GMEM_MOVEABLE, pathBytes);
        if (hgText) {
            memcpy(GlobalLock(hgText), m_currentFile.c_str(), pathBytes);
            GlobalUnlock(hgText);
            SetClipboardData(CF_UNICODETEXT, hgText);
        }

        // 2. CF_HDROP structure for Windows Explorer paste
        size_t dropBytes = sizeof(DROPFILES) + (m_currentFile.length() + 2) * sizeof(wchar_t);
        HGLOBAL hgDrop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, dropBytes);
        if (hgDrop) {
            DROPFILES* df = (DROPFILES*)GlobalLock(hgDrop);
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            wchar_t* pFiles = (wchar_t*)((BYTE*)df + sizeof(DROPFILES));
            wcscpy_s(pFiles, m_currentFile.length() + 1, m_currentFile.c_str());
            pFiles[m_currentFile.length() + 1] = L'\0'; // double null terminate
            GlobalUnlock(hgDrop);
            SetClipboardData(CF_HDROP, hgDrop);
        }

        CloseClipboard();
        m_uiOverlay.ShowOSD(L"File & Path Copied to Clipboard");
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::RevealInExplorer() {
    if (m_currentFile.empty()) return;

    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(m_currentFile.c_str());
    if (pidl) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ILFree(pidl);
    } else {
        ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + m_currentFile + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    }
    m_uiOverlay.ShowOSD(L"Revealed in Windows Explorer");
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::RenameCurrentFile() {
    if (m_currentFile.empty()) return;

    std::filesystem::path curP(m_currentFile);
    std::wstring oldName = curP.filename().wstring();

    wchar_t newName[MAX_PATH] = {};
    wcsncpy_s(newName, oldName.c_str(), MAX_PATH);

    HWND hPrompt = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"#32770", L"StarPlayer - Rename File",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 420, 150,
        m_hwnd, nullptr, m_hInst, nullptr);

    if (hPrompt) {
        DarkUI::ApplyDarkTitleBar(hPrompt);
        HFONT hDlgFont = DarkUI::MakeFont(14, FW_NORMAL);
        RECT rcParent;
        GetWindowRect(m_hwnd, &rcParent);
        SetWindowPos(hPrompt, NULL, rcParent.left + 50, rcParent.top + 50, 420, 150, SWP_NOZORDER);

        HWND hStatic = CreateWindowExW(0, L"STATIC", L"Enter new file name:", WS_CHILD | WS_VISIBLE, 20, 15, 360, 20, hPrompt, nullptr, m_hInst, nullptr);
        HWND hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", oldName.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 20, 40, 360, 24, hPrompt, (HMENU)101, m_hInst, nullptr);
        HWND hOk = CreateWindowExW(0, L"BUTTON", L"Rename", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 200, 75, 85, 28, hPrompt, (HMENU)IDOK, m_hInst, nullptr);
        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 295, 75, 85, 28, hPrompt, (HMENU)IDCANCEL, m_hInst, nullptr);
        if (hDlgFont) {
            SendMessageW(hStatic, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
            SendMessageW(hEdit, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
            SendMessageW(hOk, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
            SendMessageW(hCancel, WM_SETFONT, (WPARAM)hDlgFont, TRUE);
        }
        SetFocus(hEdit);
        SendMessage(hEdit, EM_SETSEL, 0, -1);

        EnableWindow(m_hwnd, FALSE);
        MSG msg;
        bool confirmed = false;
        while (IsWindow(hPrompt) && GetMessageW(&msg, nullptr, 0, 0)) {
            if (msg.message == WM_KEYDOWN) {
                if (msg.wParam == VK_RETURN) {
                    GetWindowTextW(hEdit, newName, MAX_PATH);
                    confirmed = true;
                    DestroyWindow(hPrompt);
                    break;
                } else if (msg.wParam == VK_ESCAPE) {
                    DestroyWindow(hPrompt);
                    break;
                }
            }
            if (msg.message == WM_COMMAND) {
                if (LOWORD(msg.wParam) == IDOK) {
                    GetWindowTextW(hEdit, newName, MAX_PATH);
                    confirmed = true;
                    DestroyWindow(hPrompt);
                    break;
                } else if (LOWORD(msg.wParam) == IDCANCEL) {
                    DestroyWindow(hPrompt);
                    break;
                }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (hDlgFont) DeleteObject(hDlgFont);
        EnableWindow(m_hwnd, TRUE);
        SetFocus(m_hwnd);

        if (confirmed && wcslen(newName) > 0 && _wcsicmp(newName, oldName.c_str()) != 0) {
            std::filesystem::path newP = curP.parent_path() / newName;
            double curSec = m_playerEngine.GetPosition();
            float curVol = m_playerEngine.GetVolume();

            m_playerEngine.Close();
            if (MoveFileW(m_currentFile.c_str(), newP.wstring().c_str())) {
                if (m_playlistIndex >= 0 && m_playlistIndex < (int)m_playlist.size()) {
                    m_playlist[m_playlistIndex] = newP.wstring();
                }
                OpenFile(newP.wstring(), curSec, curVol);
                m_uiOverlay.ShowOSD(L"File Renamed Successfully");
            } else {
                OpenFile(m_currentFile, curSec, curVol);
                MessageBoxW(m_hwnd, L"Failed to rename file. It may be locked by another application.", L"StarPlayer", MB_OK | MB_ICONERROR);
            }
        }
    }
}

void CStarPlayerApp::DeleteCurrentFile() {
    if (m_currentFile.empty()) return;

    std::filesystem::path p(m_currentFile);
    std::wstring prompt = L"Move \"" + p.filename().wstring() + L"\" to the Recycle Bin?";
    if (MessageBoxW(m_hwnd, prompt.c_str(), L"StarPlayer - Delete Video", MB_YESNO | MB_ICONQUESTION) == IDYES) {
        wchar_t fromPath[MAX_PATH + 2] = {};
        wcsncpy_s(fromPath, m_currentFile.c_str(), MAX_PATH);
        fromPath[m_currentFile.length() + 1] = L'\0'; // double null

        m_playerEngine.Close();

        SHFILEOPSTRUCTW op = {};
        op.hwnd = m_hwnd;
        op.wFunc = FO_DELETE;
        op.pFrom = fromPath;
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT;

        if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
            m_uiOverlay.ShowOSD(L"Moved to Recycle Bin");
            if (m_playlistIndex >= 0 && m_playlistIndex < (int)m_playlist.size()) {
                m_playlist.erase(m_playlist.begin() + m_playlistIndex);
                if (!m_playlist.empty()) {
                    if (m_playlistIndex >= (int)m_playlist.size()) m_playlistIndex = (int)m_playlist.size() - 1;
                    PlayIndex(m_playlistIndex);
                } else {
                    m_currentFile.clear();
                    SetWindowTextW(m_hwnd, L"StarPlayer");
                    InvalidateRect(m_hwnd, nullptr, TRUE);
                }
            }
        } else {
            OpenFile(m_currentFile);
        }
    }
}

void CStarPlayerApp::GenerateStoryboard() {
    if (m_currentFile.empty() || m_playerEngine.GetDuration() <= 0.0) {
        m_uiOverlay.ShowOSD(L"No video loaded to generate storyboard");
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_uiOverlay.ShowOSD(L"Opening Interactive Storyboard Viewer...");
    InvalidateRect(m_hwnd, nullptr, FALSE);
    UpdateWindow(m_hwnd);

    CStoryboardDialog::Show(m_hwnd, &m_playerEngine, m_currentFile);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ExportAnimatedGif() {
    // Load last-used options from the registry, then confirm via dialog
    GifOptions opts = { 12, 480, 1.0, false };
    {
        HKEY hKey = NULL;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            DWORD v = 0, cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"GifFps", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS && v >= 5 && v <= 30) opts.fps = (int)v;
            cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"GifWidth", NULL, NULL, (LPBYTE)&v, &cb) == ERROR_SUCCESS && v >= 128 && v <= 1920) opts.width = (int)v;
            RegCloseKey(hKey);
        }
    }

    if (!CGifOptionsDialog::Show(m_hwnd, opts)) return;

    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD v;
        v = (DWORD)opts.fps;   RegSetValueExW(hKey, L"GifFps", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
        v = (DWORD)opts.width; RegSetValueExW(hKey, L"GifWidth", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
        RegCloseKey(hKey);
    }

    std::wstring outPath;
    m_uiOverlay.ShowOSD(L"Encoding Animated GIF Clip...");
    InvalidateRect(m_hwnd, nullptr, FALSE);
    UpdateWindow(m_hwnd);

    if (m_playerEngine.ExportAnimatedGifEx(-1.0, -1.0, opts.fps, opts.width, opts.speed, &outPath)) {
        m_uiOverlay.ShowOSD(L"Animated GIF Exported to Video Folder!");
    } else {
        m_uiOverlay.ShowOSD(L"GIF export failed");
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::TrimCurrentVideo() {
    std::wstring outPath;
    m_uiOverlay.ShowOSD(L"Trimming Clip (RealTrimmer)...");
    InvalidateRect(m_hwnd, nullptr, FALSE);
    UpdateWindow(m_hwnd);

    if (m_playerEngine.TrimAndExportClip(-1.0, -1.0, &outPath)) {
        m_uiOverlay.ShowOSD(L"Clip Trimmed & Saved to Video Folder!");
    } else {
        m_uiOverlay.ShowOSD(L"Video Trimmer: Export failed");
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ShowMediaInfo() {
    CMediaInfoDialog::Show(m_hwnd, &m_playerEngine, m_currentFile);
}

void CStarPlayerApp::ShowDownloadDialog() {
    // Pre-fill from clipboard when it holds a supported stream URL
    std::wstring clip = GetClipboardUrlText();
    while (!clip.empty() && (clip.front() == L' ' || clip.front() == L'\t' || clip.front() == L'\r' || clip.front() == L'\n')) clip.erase(clip.begin());
    while (!clip.empty() && (clip.back()  == L' ' || clip.back()  == L'\t' || clip.back()  == L'\r' || clip.back()  == L'\n')) clip.pop_back();

    std::wstring initUrl;
    if (clip.find(L"http://") == 0 || clip.find(L"https://") == 0 ||
        clip.find(L"rtsp://") == 0 || clip.find(L"rtmp://") == 0 ||
        clip.find(L"mms://")  == 0 || clip.find(L"ftp://")  == 0) {
        initUrl = clip;
    }
    CRealDownloaderDialog::Show(m_hwnd, initUrl);
}

void CStarPlayerApp::JumpToTime() {
    if (CJumpTimeDialog::Show(m_hwnd, &m_playerEngine))
        InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ToggleMouseGestures() {
    m_gesturesEnabled = !m_gesturesEnabled;
    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD v = m_gesturesEnabled ? 1 : 0;
        RegSetValueExW(hKey, L"MouseGestures", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
        RegCloseKey(hKey);
    }
    m_uiOverlay.ShowOSD(m_gesturesEnabled
        ? L"Mouse Gestures: ON (hold right button & drag)"
        : L"Mouse Gestures: OFF");
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::HandleGestureAction(const std::wstring& g) {
    auto seekRel = [&](double d) {
        m_playerEngine.SeekRelative(d);
        wchar_t b[64];
        swprintf_s(b, L"%s %d s", d > 0 ? L"Forward" : L"Backward", (int)(d > 0 ? d : -d));
        m_uiOverlay.ShowOSD(b);
    };
    auto volRel = [&](float d) {
        m_playerEngine.VolumeChange(d);
        wchar_t b[32]; swprintf_s(b, L"Volume %d%%", (int)(m_playerEngine.GetVolume() * 100));
        m_uiOverlay.ShowOSD(b);
    };

    if (g == L"R")      seekRel(+10.0);
    else if (g == L"L") seekRel(-10.0);
    else if (g == L"U") volRel(+0.05f);
    else if (g == L"D") volRel(-0.05f);
    else if (g == L"UD") { m_playerEngine.Stop(); m_uiOverlay.ShowOSD(L"Stopped"); }
    else if (g == L"DU") { m_playerEngine.TogglePlay(); m_uiOverlay.SetVisible(true); }
    else if (g == L"UR") { NextTrack(); m_uiOverlay.ShowOSD(L"Next Track"); }
    else if (g == L"UL") { PrevTrack(); m_uiOverlay.ShowOSD(L"Previous Track"); }
    else if (g == L"DR") {
        m_playerEngine.SetSpeed(m_playerEngine.GetSpeed() + 0.25f);
        wchar_t b[32]; swprintf_s(b, L"Speed: %.2fx", m_playerEngine.GetSpeed());
        m_uiOverlay.ShowOSD(b);
    }
    else if (g == L"DL") {
        m_playerEngine.SetSpeed(m_playerEngine.GetSpeed() - 0.25f);
        wchar_t b[32]; swprintf_s(b, L"Speed: %.2fx", m_playerEngine.GetSpeed());
        m_uiOverlay.ShowOSD(b);
    }
    else if (g == L"RL") { ToggleAlwaysOnTop(); }
    else if (g == L"LR") { ToggleFullscreen(); }
    m_uiOverlay.SetVisible(true);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ShowRadioBrowser() {
    CRadioBrowserDialog::Show(m_hwnd,
        [this](const std::wstring& url) {
            m_uiOverlay.ShowOSD(L"Tuning in: " + url.substr(0, 60));
            OpenFile(url);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        },
        [this](const std::wstring& url) {
            std::wstring outPath, err;
            if (CVideoRecorder::Start(m_hwnd, url, 0.0, outPath, err)) {
                m_uiOverlay.ShowOSD(L"\x25CF Recording Station \x2192 " +
                                    std::filesystem::path(outPath).filename().wstring(), 3000);
            } else {
                m_uiOverlay.ShowOSD(L"Record Failed: " + err, 3000);
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
        });
}

void CStarPlayerApp::ToggleFullscreenVisualizer() {
    m_showFullscreenVis = !m_showFullscreenVis;
    if (m_showFullscreenVis && !m_pVis) {
        m_pVis = new CFullscreenVisualizer();
    }
    m_uiOverlay.ShowOSD(m_showFullscreenVis
        ? L"Fullscreen Visualizer: " + std::wstring(m_pVis ? m_pVis->GetPresetName() : L"?")
        : L"Fullscreen Visualizer: OFF", 2000);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::CycleVisualizerPreset() {
    if (!m_showFullscreenVis) {
        m_showFullscreenVis = true;
        if (!m_pVis) m_pVis = new CFullscreenVisualizer();
    } else if (m_pVis) {
        m_pVis->NextPreset();
    }
    m_uiOverlay.ShowOSD(L"Visualizer Preset: " +
                        std::wstring(m_pVis ? m_pVis->GetPresetName() : L"?"), 2000);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::SearchSubtitlesOnline() {
    CSubtitleSearchDialog::Show(m_hwnd, &m_playerEngine, m_currentFile);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---------------- v1.10 Suite ----------------

static bool EnableShutdownPrivilege() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
        return false;
    TOKEN_PRIVILEGES tp = {};
    LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege", &tp.Privileges[0].Luid);
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = AdjustTokenPrivileges(hToken, FALSE, &tp, 0, nullptr, nullptr);
    CloseHandle(hToken);
    return ok && GetLastError() == ERROR_SUCCESS;
}

void CStarPlayerApp::ShowSleepTimerDialog() {
    SleepTimerConfig cfg = { m_sleepMode, 30, m_sleepAction };
    if (m_sleepMode == 1) {
        // Preselect the remaining-rounded slot
        DWORD remainMin = (m_sleepDeadlineTick > GetTickCount()) ? (m_sleepDeadlineTick - GetTickCount()) / 60000 : 0;
        cfg.minutes = (int)(remainMin < 15 ? 15 : remainMin);
    }
    CSleepTimerDialog::Show(m_hwnd, cfg);
    m_sleepWarned = false;

    if (cfg.mode == 0) {
        if (m_sleepMode != 0) m_uiOverlay.ShowOSD(L"Sleep Timer: OFF");
        m_sleepMode = 0;
    } else if (cfg.mode == 1) {
        m_sleepMode = 1;
        m_sleepAction = cfg.action;
        m_sleepDeadlineTick = GetTickCount() + (DWORD)cfg.minutes * 60000;
        wchar_t b[64];
        swprintf_s(b, L"Sleep Timer: %d min \x2192 %s", cfg.minutes,
                   cfg.action == 0 ? L"Stop" : cfg.action == 1 ? L"Exit" : L"Shutdown");
        m_uiOverlay.ShowOSD(b, 3000);
    } else if (cfg.mode == 2) {
        m_sleepMode = 2;
        m_sleepAction = cfg.action;
        m_uiOverlay.ShowOSD(L"Sleep Timer: After current file \x2192 " +
                            std::wstring(cfg.action == 0 ? L"Stop" : cfg.action == 1 ? L"Exit" : L"Shutdown"), 3000);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ExecuteSleepAction() {
    switch (m_sleepAction) {
    case 0:
        m_playerEngine.Pause();
        m_uiOverlay.ShowOSD(L"Sleep Timer: Playback Stopped", 4000);
        break;
    case 1:
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        break;
    case 2:
        if (EnableShutdownPrivilege()) {
            wchar_t msg[] = L"StarPlayer sleep timer: shutting down.";
            InitiateSystemShutdownW(nullptr, msg, 10, TRUE, FALSE);
        }
        break;
    }
}

static std::wstring SanitizeRegName(const std::wstring& path) {
    std::wstring s = path;
    for (auto& c : s) {
        if (c == L'\\' || c == L'/' || c == L':' || c == L'*' || c == L'?' ||
            c == L'"' || c == L'<' || c == L'>' || c == L'|')
            c = L'_';
    }
    return s;
}

void CStarPlayerApp::SaveBookmarks() {
    if (m_currentFile.empty() || m_currentFile.find(L"://") != std::wstring::npos) return;
    auto marks = m_playerEngine.GetBookmarkList();

    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Bookmarks", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;
    std::wstring key = SanitizeRegName(m_currentFile);
    if (marks.empty()) {
        RegDeleteValueW(hKey, key.c_str());
    } else {
        // v2 blob: [u32 version=2][u32 count]{f64 pos; u32 nameChars; u32 noteChars; wchar data}
        std::vector<uint8_t> blob;
        blob.reserve(8 + marks.size() * 24);
        auto put32 = [&](uint32_t v) {
            blob.insert(blob.end(), (uint8_t*)&v, (uint8_t*)&v + 4);
        };
        put32(2);
        put32((uint32_t)marks.size());
        for (const auto& b : marks) {
            uint8_t posBytes[8];
            memcpy(posBytes, &b.posSec, 8);
            blob.insert(blob.end(), posBytes, posBytes + 8);
            put32((uint32_t)b.name.size());
            put32((uint32_t)b.note.size());
            blob.insert(blob.end(),
                        (const uint8_t*)b.name.data(),
                        (const uint8_t*)b.name.data() + b.name.size() * 2);
            blob.insert(blob.end(),
                        (const uint8_t*)b.note.data(),
                        (const uint8_t*)b.note.data() + b.note.size() * 2);
        }
        RegSetValueExW(hKey, key.c_str(), 0, REG_BINARY, blob.data(), (DWORD)blob.size());
    }
    RegCloseKey(hKey);
}

void CStarPlayerApp::LoadBookmarks() {
    if (m_currentFile.empty() || m_currentFile.find(L"://") != std::wstring::npos) return;
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Bookmarks", 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return;
    std::wstring key = SanitizeRegName(m_currentFile);
    DWORD cb = 0;
    std::vector<Bookmark> marks;
    if (RegQueryValueExW(hKey, key.c_str(), nullptr, nullptr, nullptr, &cb) == ERROR_SUCCESS && cb > 0 && cb < 1 << 20) {
        std::vector<uint8_t> blob(cb);
        if (RegQueryValueExW(hKey, key.c_str(), nullptr, nullptr, (LPBYTE)blob.data(), &cb) == ERROR_SUCCESS) {
            auto get32 = [&](size_t off, uint32_t& v) {
                if (off + 4 > blob.size()) return false;
                memcpy(&v, blob.data() + off, 4);
                return true;
            };
            uint32_t version = 0;
            if (blob.size() >= 8 && get32(0, version) && version == 2) {
                // v2: named bookmarks with notes
                uint32_t count = 0;
                if (get32(4, count) && count <= 500) {
                    size_t off = 8;
                    bool ok = true;
                    for (uint32_t i = 0; i < count && ok; i++) {
                        if (off + 16 > blob.size()) { ok = false; break; }
                        Bookmark b = {};
                        memcpy(&b.posSec, blob.data() + off, 8);
                        uint32_t nameChars = 0, noteChars = 0;
                        memcpy(&nameChars, blob.data() + off + 8, 4);
                        memcpy(&noteChars, blob.data() + off + 12, 4);
                        off += 16;
                        size_t nameBytes = (size_t)nameChars * 2;
                        size_t noteBytes = (size_t)noteChars * 2;
                        if (off + nameBytes + noteBytes > blob.size()) { ok = false; break; }
                        b.name.assign((const wchar_t*)(blob.data() + off), nameChars);
                        off += nameBytes;
                        b.note.assign((const wchar_t*)(blob.data() + off), noteChars);
                        off += noteBytes;
                        marks.push_back(std::move(b));
                    }
                    if (!ok) marks.clear();
                }
            } else if (cb % sizeof(double) == 0 && cb / sizeof(double) <= 200) {
                // v1 (StarPlayer 1.10): plain doubles
                size_t count = cb / sizeof(double);
                for (size_t i = 0; i < count; i++) {
                    double pos = 0;
                    memcpy(&pos, blob.data() + i * 8, 8);
                    marks.push_back({ pos, L"", L"" });
                }
            }
        }
    }
    RegCloseKey(hKey);
    if (!marks.empty()) {
        m_playerEngine.RestoreBookmarkList(marks);
        wchar_t b[64];
        swprintf_s(b, L"Restored %zu bookmark(s)", marks.size());
        m_uiOverlay.ShowOSD(b, 2000);
    }
}

void CStarPlayerApp::ShowBookmarkManager() {
    bool changed = false;
    CBookmarkDialog::Show(m_hwnd, &m_playerEngine, changed);
    if (changed) SaveBookmarks();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::AddNamedBookmark() {
    if (m_currentFile.empty()) {
        m_uiOverlay.ShowOSD(L"Bookmark: No Media Open");
        return;
    }
    double pos = m_playerEngine.GetPosition();
    std::wstring name, noteText;
    wchar_t defName[32];
    swprintf_s(defName, L"Bookmark %zu", m_playerEngine.GetBookmarks().size() + 1);
    name = defName;

    if (CBookmarkDialog::ShowEdit(m_hwnd, name, noteText, L"Add Bookmark")) {
        m_playerEngine.AddBookmark(pos, name, noteText);
        SaveBookmarks();
        m_uiOverlay.ShowOSD(L"Bookmark Added: " + name, 2500);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::CaptureBurstFrames() {
    if (m_currentFile.empty()) {
        m_uiOverlay.ShowOSD(L"Burst Capture: No Media Open");
        return;
    }
    m_uiOverlay.ShowOSD(L"Burst Capture: extracting frames (PNG)...");
    InvalidateRect(m_hwnd, nullptr, FALSE);
    UpdateWindow(m_hwnd);

    std::wstring outDir;
    int count = 0;
    if (m_playerEngine.BurstCaptureFrames(-1.0, -1.0, 2.0, outDir, count)) {
        m_uiOverlay.ShowOSD(L"Burst Capture: " + std::to_wstring(count) +
                            L" frames \x2192 " + std::filesystem::path(outDir).filename().wstring(), 4000);
    } else {
        m_uiOverlay.ShowOSD(L"Burst Capture failed (is ffmpeg installed?)", 3000);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::LoadLyricsForCurrentFile() {
    if (m_currentFile.empty() || m_currentFile.find(L"://") != std::wstring::npos) return;
    std::wstring base = m_currentFile;
    size_t dot = base.rfind(L'.');
    if (dot != std::wstring::npos) base = base.substr(0, dot);
    std::wstring lrc = base + L".lrc";
    if (std::filesystem::exists(lrc))
        m_playerEngine.LoadLyricsFile(lrc);
}

void CStarPlayerApp::OpenLyricsFileDialog() {
    wchar_t szFile[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Lyrics Files (*.lrc)\0*.lrc\0All Files (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        if (m_playerEngine.LoadLyricsFile(szFile)) {
            m_uiOverlay.ShowOSD(L"Lyrics Loaded: " +
                                std::filesystem::path(szFile).filename().wstring());
        } else {
            m_uiOverlay.ShowOSD(L"Failed to parse lyrics file");
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::ApplyFullscreenRefresh() {
    if (m_refreshRateMode == 0 || m_displayModeChanged) return;

    DWORD targetHz = 0;
    if (m_refreshRateMode == 1) {
        MediaStats st = m_playerEngine.GetStats();
        double fps = st.fps;
        if (fps <= 1.0) return;
        static const double commonRates[] = { 23.976, 24.0, 25.0, 29.97, 30.0, 50.0, 59.94, 60.0 };
        double best = 60.0, bestDiff = 1e9;
        for (double r : commonRates) {
            double d = fabs(r - fps);
            if (d < bestDiff) { bestDiff = d; best = r; }
        }
        targetHz = (DWORD)(best + 0.5);
    } else {
        targetHz = (DWORD)m_refreshRateMode;
    }
    if (targetHz < 23 || targetHz > 240) return;

    DEVMODEW dm = {};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) return;
    if (dm.dmDisplayFrequency == targetHz) return;

    m_savedDevMode = dm;
    DEVMODEW want = dm;
    want.dmFields = DM_DISPLAYFREQUENCY;
    want.dmDisplayFrequency = targetHz;
    if (ChangeDisplaySettingsExW(nullptr, &want, nullptr, CDS_FULLSCREEN, nullptr) == DISP_CHANGE_SUCCESSFUL) {
        m_displayModeChanged = true;
        wchar_t b[64];
        swprintf_s(b, L"Display Refresh: %lu Hz", targetHz);
        m_uiOverlay.ShowOSD(b, 2500);
    }
}

void CStarPlayerApp::RestoreDisplayMode() {
    if (!m_displayModeChanged) return;
    ChangeDisplaySettingsExW(nullptr, &m_savedDevMode, nullptr, CDS_FULLSCREEN, nullptr);
    m_displayModeChanged = false;
}

void CStarPlayerApp::ToggleScreenRecording() {
    if (CVideoRecorder::IsRecording()) {
        if (CVideoRecorder::IsScreenCapture()) {
            CVideoRecorder::Stop();
            m_uiOverlay.ShowOSD(L"Screen Recording: Stopping && Finalizing...", 2500);
        } else {
            m_uiOverlay.ShowOSD(L"Busy: a media recording is already running (Ctrl+Shift+R to stop)", 3000);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    std::wstring outPath, err;
    if (CVideoRecorder::StartScreen(m_hwnd, outPath, err)) {
        m_uiOverlay.ShowOSD(L"\x25CF Recording DESKTOP (30 fps) \x2192 " +
                            std::filesystem::path(outPath).filename().wstring() +
                            L"  \x2014  stop via Tools menu or Ctrl+Shift+R", 4000);
    } else {
        m_uiOverlay.ShowOSD(L"Screen Record Failed: " + err, 3000);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---------------- Auto-Deinterlace Detection (ffmpeg idet) ----------------
namespace {

struct IdeDetParams {
    HWND hwnd;
    std::wstring path;
};

// Runs "ffmpeg -an -i <file> -t 3 -vf idet -f null NUL" and reports whether
// the sampled frames are predominantly interlaced. WM_APP+340: wParam 1 = interlaced.
DWORD WINAPI IdeDetThread(LPVOID lp) {
    IdeDetParams* p = (IdeDetParams*)lp;

    std::wstring ffmpeg = CRealDownloaderDialog::FindFFmpegExe();
    std::wstring cmd = L"\"" + ffmpeg + L"\" -an -i \"" + p->path +
                       L"\" -t 3 -vf idet -f null NUL";

    SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE hErrRead = nullptr, hErrWrite = nullptr;
    if (CreatePipe(&hErrRead, &hErrWrite, &sa, 0)) {
        SetHandleInformation(hErrRead, HANDLE_FLAG_INHERIT, 0);
        HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE,
                                  &sa, OPEN_EXISTING, 0, nullptr);

        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput  = nullptr;
        si.hStdOutput = hNul;
        si.hStdError  = hErrWrite;

        PROCESS_INFORMATION pi = {};
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');

        if (CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(hErrWrite);
            if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

            // Read stderr looking for the idet summary
            std::string all;
            char buf[4096];
            DWORD read = 0;
            while (ReadFile(hErrRead, buf, sizeof(buf) - 1, &read, nullptr) && read > 0) {
                buf[read] = '\0';
                all += buf;
                if (all.size() > 1024 * 1024) break;
            }
            WaitForSingleObject(pi.hProcess, 20000);
            TerminateProcess(pi.hProcess, 0);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            CloseHandle(hErrRead);

            int tff = 0, bff = 0, prog = 0, undet = 0;
            size_t pos = all.find("Multi frame detection:");
            if (pos != std::string::npos) {
                sscanf_s(all.c_str() + pos,
                         "Multi frame detection: TFF: %d BFF: %d Progressive: %d Undetermined: %d",
                         &tff, &bff, &prog, &undet);
            }
            int interlaced = tff + bff;
            // Interlaced when field-coded frames clearly dominate the sample
            bool isInterlaced = (interlaced >= 20) && (interlaced > prog * 2);
            PostMessageW(p->hwnd, WM_APP + 340, isInterlaced ? 1 : 0,
                         (LPARAM)(new std::wstring(p->path)));
        } else {
            if (hErrWrite) CloseHandle(hErrWrite);
            CloseHandle(hErrRead);
            if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
            PostMessageW(p->hwnd, WM_APP + 340, 0, (LPARAM)(new std::wstring(p->path)));
        }
    }
    delete p;
    return 0;
}

} // namespace

void CStarPlayerApp::TriggerAutoDeinterlaceCheck() {
    if (!m_autoDeinterlace || m_userDeinterlaceSet) return;
    if (m_currentFile.empty() || m_currentFile.find(L"://") != std::wstring::npos) return;
    if (m_playerEngine.GetDuration() <= 0.0) return;

    IdeDetParams* p = new IdeDetParams{ m_hwnd, m_currentFile };
    CreateThread(nullptr, 0, IdeDetThread, p, 0, nullptr);
}

// ---------------- Dual-Video Comparison (A|B split screen) ----------------

void CStarPlayerApp::StartVideoComparison() {
    if (m_compareMode) {
        StopVideoComparison();
        return;
    }
    if (m_currentFile.empty()) {
        m_uiOverlay.ShowOSD(L"Compare: Open the first video (side A) first");
        return;
    }

    wchar_t szFile[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Video Files\0*.mp4;*.mkv;*.webm;*.avi;*.mov;*.flv;*.wmv;*.ts;*.m2ts;*.mov\0All Files (*.*)\0*.*\0";
    ofn.lpstrTitle = L"Select video B to compare against A";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;

    StopVideoComparison(); // safety

    m_compareEngine = new CPlayerEngine();
    if (!m_compareEngine->OpenMedia(szFile, m_hwnd)) {
        delete m_compareEngine;
        m_compareEngine = nullptr;
        m_uiOverlay.ShowOSD(L"Compare: could not open video B");
        return;
    }
    m_compareEngine->SetMuted(true); // side A owns the audio
    m_compareEngine->Play();

    // Start B where A currently is
    double aPos = m_playerEngine.GetPosition();
    double bDur = m_compareEngine->GetDuration();
    if (bDur > 0.0 && aPos > 0.5 && aPos < bDur - 0.5)
        m_compareEngine->Seek(aPos / bDur);

    m_compareFile = szFile;
    m_compareMode = true;
    m_uiOverlay.ShowOSD(L"A|B Compare ON \x2014 B is muted, transport follows A", 3500);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::StopVideoComparison() {
    if (m_compareEngine) {
        m_compareEngine->Stop();
        delete m_compareEngine;
        m_compareEngine = nullptr;
    }
    if (m_compareMode) {
        m_compareMode = false;
        m_uiOverlay.ShowOSD(L"A|B Compare OFF");
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

// ---------------- AppBar Dock & Taskbar Mode (@Max Tray Player style) ----------------

void CStarPlayerApp::LayoutAppbar() {
    HMONITOR hMon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(hMon, &mi);

    int barH = 40;
    UINT edge = m_appbarEdge;

    APPBARDATA abd = { sizeof(abd), m_hwnd };
    abd.uEdge = edge;

    if (edge == ABE_BOTTOM) {
        abd.rc = { mi.rcMonitor.left, mi.rcMonitor.bottom - barH, mi.rcMonitor.right, mi.rcMonitor.bottom };
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.top = abd.rc.bottom - barH;
    } else {
        abd.rc = { mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.top + barH };
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.bottom = abd.rc.top + barH;
    }
    SHAppBarMessage(ABM_SETPOS, &abd);
    SetWindowPos(m_hwnd, HWND_TOPMOST, abd.rc.left, abd.rc.top,
                 abd.rc.right - abd.rc.left, abd.rc.bottom - abd.rc.top,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

void CStarPlayerApp::ToggleTaskbarDock() {
    ToggleAppbarDock(true);
}

void CStarPlayerApp::ToggleAppbarDock(bool toTaskbar) {
    bool isDocked = m_appbarDocked || m_taskbarDocked;
    if (!isDocked) {
        if (!m_isMiniPlayer)
            GetWindowRect(m_hwnd, &m_rcNormalPlacement);
        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);

        APPBARDATA abd = { sizeof(abd), m_hwnd };
        abd.uCallbackMessage = WM_APPBAR;
        if (!SHAppBarMessage(ABM_NEW, &abd)) {
            m_uiOverlay.ShowOSD(L"AppBar registration failed");
            return;
        }

        if (toTaskbar) {
            m_taskbarDocked = true;
            m_appbarDocked = false;
            m_appbarEdge = ABE_BOTTOM;
            m_uiOverlay.SetTaskbarMode(true);
        } else {
            m_appbarDocked = true;
            m_taskbarDocked = false;
            m_appbarEdge = ABE_TOP;
            m_uiOverlay.SetTaskbarMode(false);
        }

        m_isMiniPlayer = true;
        m_uiOverlay.SetMiniPlayerMode(true);
        m_uiOverlay.SetAppbarMode(true);
        LayoutAppbar();
        if (toTaskbar) {
            m_uiOverlay.ShowOSD(L"Included in Taskbar (TrayPlayer Mode)", 3000);
        } else {
            m_uiOverlay.ShowOSD(L"Docked to top edge (AppBar)", 3000);
        }
    } else {
        if (toTaskbar && m_appbarDocked && !m_taskbarDocked) {
            m_appbarDocked = false;
            m_taskbarDocked = true;
            m_appbarEdge = ABE_BOTTOM;
            m_uiOverlay.SetTaskbarMode(true);
            LayoutAppbar();
            m_uiOverlay.ShowOSD(L"Switched to Taskbar (TrayPlayer Mode)", 3000);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (!toTaskbar && m_taskbarDocked && !m_appbarDocked) {
            m_taskbarDocked = false;
            m_appbarDocked = true;
            m_appbarEdge = ABE_TOP;
            m_uiOverlay.SetTaskbarMode(false);
            LayoutAppbar();
            m_uiOverlay.ShowOSD(L"Switched to Top Edge (AppBar)", 3000);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }

        APPBARDATA abd = { sizeof(abd), m_hwnd };
        SHAppBarMessage(ABM_REMOVE, &abd);
        m_appbarDocked = false;
        m_taskbarDocked = false;
        m_uiOverlay.SetAppbarMode(false);
        m_uiOverlay.SetTaskbarMode(false);

        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowPos(m_hwnd, m_isAlwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                     m_rcNormalPlacement.left, m_rcNormalPlacement.top,
                     m_rcNormalPlacement.right - m_rcNormalPlacement.left,
                     m_rcNormalPlacement.bottom - m_rcNormalPlacement.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        m_isMiniPlayer = false;
        m_uiOverlay.SetMiniPlayerMode(false);
    m_uiOverlay.ShowOSD(L"Restored from Taskbar/AppBar");
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---------------- True In-Taskbar Player Bar (@MAX Tray Player) & JPLAY Suite ----------------

void CStarPlayerApp::OpenMediaFileDialog() {
    PostMessageW(m_hwnd, WM_COMMAND, 6001, 0);
}

std::wstring CStarPlayerApp::BuildJplayShortBadge() const {
    JplayTelemetry t = m_playerEngine.GetJplayTelemetry();
    if (t.engine == JPLAY_ENGINE_STANDARD && !t.exclusiveActive && !t.bitPerfectActive &&
        !t.memoryPlaybackActive && !t.polarityInverted) {
        return L"";
    }
    wchar_t buf[200];
    swprintf_s(buf, L"JPLAY %s \x2022 %s \x2022 %dHz/%dbit%s%s%s",
        CAudioRenderer::GetJplayEngineName(t.engine),
        t.exclusiveActive ? L"Exclusive" : (t.eventDrivenActive ? L"Event" : L"Shared"),
        t.outputSampleRate, t.outputBitDepth,
        t.bitPerfectActive ? L" \x2022 Bit-Perfect" : L"",
        t.memoryPlaybackActive ? L" \x2022 RAM" : L"",
        t.polarityInverted ? L" \x2022 180\x00B0" : L"");
    return buf;
}

void CStarPlayerApp::InitTaskbarPlayerBar() {
    TaskbarBarCallbacks cb = {};
    cb.user = this;
    cb.onTogglePlay = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->m_playerEngine.TogglePlay();
        app->SyncTaskbarPlayerBarState();
        InvalidateRect(app->m_hwnd, nullptr, FALSE);
    };
    cb.onStop = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->m_playerEngine.Stop();
        app->SyncTaskbarPlayerBarState();
        InvalidateRect(app->m_hwnd, nullptr, FALSE);
    };
    cb.onPrev = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->PrevTrack();
        app->SyncTaskbarPlayerBarState();
    };
    cb.onNext = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->NextTrack();
        app->SyncTaskbarPlayerBarState();
    };
    cb.onToggleMute = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->m_playerEngine.ToggleMute();
        app->SyncTaskbarPlayerBarState();
        InvalidateRect(app->m_hwnd, nullptr, FALSE);
    };
    cb.onVolumeDelta = [](void* u, float delta) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->m_playerEngine.VolumeChange(delta);
        app->SyncTaskbarPlayerBarState();
        InvalidateRect(app->m_hwnd, nullptr, FALSE);
    };
    cb.onSeekRatio = [](void* u, double ratio) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->m_playerEngine.Seek(ratio);
        app->SyncTaskbarPlayerBarState();
        InvalidateRect(app->m_hwnd, nullptr, FALSE);
    };
    cb.onToggleMainWindow = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        if (app->m_inTray) {
            app->RestoreFromTray();
        } else if (IsWindowVisible(app->m_hwnd) && !IsIconic(app->m_hwnd)) {
            ShowWindow(app->m_hwnd, SW_HIDE);
        } else {
            ShowWindow(app->m_hwnd, SW_SHOW);
            if (IsIconic(app->m_hwnd)) ShowWindow(app->m_hwnd, SW_RESTORE);
            SetForegroundWindow(app->m_hwnd);
        }
    };
    cb.onOpenFile = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->OpenMediaFileDialog();
    };
    cb.onOpenLibrary = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->ShowSmartLibraryDialog();
    };
    cb.onSetRating = [](void* u, int stars) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        if (!app->m_currentFile.empty()) {
            CSmartLibraryDialog::SetFileRating(app->m_currentFile, stars);
            app->SyncTaskbarPlayerBarState();
        }
    };
    cb.onToggleFavorite = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->ToggleFavoriteCurrentFile();
        app->SyncTaskbarPlayerBarState();
    };
    cb.onPlayIndex = [](void* u, int idx) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->PlayIndex(idx);
        app->SyncTaskbarPlayerBarState();
    };
    cb.onDropFile = [](void* u, const std::wstring& path) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->OpenFile(path, 0.0, app->m_playerEngine.GetVolume(), true);
        app->SyncTaskbarPlayerBarState();
    };
    cb.onOpenJplay = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->ShowJplaySettingsDialog();
    };
    cb.onHideBar = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        app->m_taskbarPlayerBar.SetVisible(false);
        if (!IsWindowVisible(app->m_hwnd)) {
            ShowWindow(app->m_hwnd, SW_SHOW);
            SetForegroundWindow(app->m_hwnd);
        }
    };
    cb.onExitApp = [](void* u) {
        auto* app = static_cast<CStarPlayerApp*>(u);
        PostMessageW(app->m_hwnd, WM_CLOSE, 0, 0);
    };
    cb.getPlaylist = [](void* u) -> std::vector<std::wstring> {
        auto* app = static_cast<CStarPlayerApp*>(u);
        return app->m_playlist;
    };
    cb.isMainWindowVisible = [](void* u) -> bool {
        auto* app = static_cast<CStarPlayerApp*>(u);
        return IsWindowVisible(app->m_hwnd) && !IsIconic(app->m_hwnd);
    };
    m_taskbarPlayerBar.Create(m_hInst, m_hwnd, cb);
}

void CStarPlayerApp::ToggleTaskbarPlayerBar(bool hideMainWindow) {
    bool nowVis = m_taskbarPlayerBar.IsVisible();
    if (!nowVis || hideMainWindow) {
        m_taskbarPlayerBar.SetVisible(true);
        SyncTaskbarPlayerBarState();
        if (hideMainWindow) {
            ShowWindow(m_hwnd, SW_HIDE);
            m_taskbarPlayerBar.FlashPlayInfo(3000);
        } else {
            m_uiOverlay.ShowOSD(L"Taskbar Player Bar ON (Drag left grip to reposition)", 3000);
        }
    } else {
        m_taskbarPlayerBar.SetVisible(false);
        if (!IsWindowVisible(m_hwnd)) {
            ShowWindow(m_hwnd, SW_SHOW);
            SetForegroundWindow(m_hwnd);
        }
        m_uiOverlay.ShowOSD(L"Taskbar Player Bar OFF");
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::SyncTaskbarPlayerBarState() {
    TaskbarBarState st;
    st.isPlaying = m_playerEngine.IsPlaying();
    st.isMuted = m_playerEngine.IsMuted();
    st.volume = m_playerEngine.GetVolume();
    st.currentSec = m_playerEngine.GetPosition();
    st.durationSec = m_playerEngine.GetDuration();
    st.title = m_uiOverlay.GetMediaTitle();
    if (st.title.empty() && !m_currentFile.empty()) {
        st.title = std::filesystem::path(m_currentFile).filename().wstring();
    }
    st.audioBadge = BuildJplayShortBadge();
    st.playlistIndex = m_playlistIndex;
    st.playlistCount = (int)m_playlist.size();
    float spec16[16] = {};
    m_playerEngine.GetSpectrum(spec16, 16);
    for (int i = 0; i < 8; ++i) st.spectrum8[i] = 0.5f * (spec16[i * 2] + spec16[i * 2 + 1]);
    st.rating = CSmartLibraryDialog::GetFileRating(m_currentFile);
    st.isFavorite = IsCurrentFileFavorite();
    std::vector<uint8_t> coverBgra;
    int cw = 0, ch = 0;
    if (m_playerEngine.GetCoverArtBgra(coverBgra, cw, ch)) {
        st.coverBgra = &coverBgra;
        st.coverW = cw;
        st.coverH = ch;
    }
    m_taskbarPlayerBar.UpdateState(st);
}

void CStarPlayerApp::SetGlobalHotkeys(bool enable) {
    if (m_globalHotkeysEnabled == enable) return;
    if (enable) {
        RegisterHotKey(m_hwnd, 9010, MOD_CONTROL | MOD_ALT, VK_SPACE);
        RegisterHotKey(m_hwnd, 9011, MOD_CONTROL | MOD_ALT, VK_RIGHT);
        RegisterHotKey(m_hwnd, 9012, MOD_CONTROL | MOD_ALT, VK_LEFT);
        RegisterHotKey(m_hwnd, 9013, MOD_CONTROL | MOD_ALT, VK_UP);
        RegisterHotKey(m_hwnd, 9014, MOD_CONTROL | MOD_ALT, VK_DOWN);
        m_globalHotkeysEnabled = true;
    } else {
        for (int id = 9010; id <= 9014; ++id) UnregisterHotKey(m_hwnd, id);
        m_globalHotkeysEnabled = false;
    }
}

void CStarPlayerApp::ShowSmartLibraryDialog() {
    SmartLibraryAction act = CSmartLibraryDialog::Show(m_hwnd);
    if (act.playSelected && !act.selectedPaths.empty()) {
        OpenFile(act.selectedPaths[0], 0.0, m_playerEngine.GetVolume(), true);
        if (act.selectedPaths.size() > 1) {
            std::vector<std::wstring> rest(act.selectedPaths.begin() + 1, act.selectedPaths.end());
            EnqueueFiles(rest);
        }
    } else if (act.enqueueSelected && !act.selectedPaths.empty()) {
        EnqueueFiles(act.selectedPaths);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::LoadCubeLutDialog() {
    wchar_t szFile[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Adobe 3D LUT (*.cube)\0*.cube\0All Files (*.*)\0*.*\0";
    ofn.lpstrTitle = L"Load 3D LUT (.cube) Color Grade";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        if (m_playerEngine.GetVideoRenderer()->LoadCubeLut(szFile)) {
            m_uiOverlay.ShowOSD(L"3D LUT Loaded: " + m_playerEngine.GetVideoRenderer()->GetCubeLutName(), 3000);
        } else {
            m_uiOverlay.ShowOSD(L"Failed to parse .cube 3D LUT file", 3000);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::LoadConvolverIrDialog() {
    wchar_t szFile[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"WAV Impulse Response (*.wav)\0*.wav\0All Files (*.*)\0*.*\0";
    ofn.lpstrTitle = L"Load FIR Convolver Impulse Response (.wav)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        if (m_playerEngine.LoadConvolverIr(szFile)) {
            m_uiOverlay.ShowOSD(L"Convolver IR Loaded: " + m_playerEngine.GetConvolverName(), 3000);
        } else {
            m_uiOverlay.ShowOSD(L"Failed to load WAV Impulse Response", 3000);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::CheckSmartAudioDeviceProfile() {
    auto devs = CPlayerEngine::EnumerateOutputDevices();
    std::wstring curName;
    for (const auto& d : devs) {
        if (d.isDefault) { curName = d.name; break; }
    }
    if (curName.empty() || curName == m_lastActiveAudioDev) return;
    m_lastActiveAudioDev = curName;

    std::wstring low = curName;
    std::transform(low.begin(), low.end(), low.begin(), ::towlower);
    bool isDac = (low.find(L"dac") != std::wstring::npos || low.find(L"s/pdif") != std::wstring::npos ||
                  low.find(L"spdif") != std::wstring::npos || low.find(L"topping") != std::wstring::npos ||
                  low.find(L"schiit") != std::wstring::npos || low.find(L"fiio") != std::wstring::npos ||
                  low.find(L"ifi") != std::wstring::npos || low.find(L"chord") != std::wstring::npos);
    bool isHeadphone = (low.find(L"headphone") != std::wstring::npos || low.find(L"headset") != std::wstring::npos ||
                        low.find(L"earbud") != std::wstring::npos || low.find(L"airpods") != std::wstring::npos ||
                        low.find(L"xm5") != std::wstring::npos || low.find(L"xm4") != std::wstring::npos);

    if (isDac) {
        JplayConfig cfg = m_playerEngine.GetJplayConfig();
        cfg.engine = JPLAY_ENGINE_ULTRASTREAM;
        cfg.exclusiveMode = true;
        cfg.bitPerfect = true;
        cfg.dacLinkHz = 700;
        ApplyJplayConfig(cfg, false);
        m_uiOverlay.ShowOSD(L"USB DAC Detected (" + curName + L") \x2192 JPLAY Purist Profile", 3500);
    } else if (isHeadphone) {
        JplayConfig cfg = m_playerEngine.GetJplayConfig();
        cfg.bitPerfect = false;
        ApplyJplayConfig(cfg, false);
        m_playerEngine.SetDolby3DMode(DOLBY_3D_HEADPHONE);
        if (m_playerEngine.GetAutoEqPreset() == AUTOEQ_OFF) {
            m_playerEngine.SetAutoEqPreset(low.find(L"xm5") != std::wstring::npos ? AUTOEQ_XM5 : AUTOEQ_HARMAN_OVEREAR);
        }
        m_uiOverlay.ShowOSD(L"Headphones Detected (" + curName + L") \x2192 AutoEQ + Dolby Headphone", 3500);
    }
}

void CStarPlayerApp::ShowJplaySettingsDialog() {
    JplayConfig cur = m_playerEngine.GetJplayConfig();
    JplayTelemetry tel = m_playerEngine.GetJplayTelemetry();
    JplayDialogResult res = CJplaySettingsDialog::Show(m_hwnd, cur, tel);
    if (res.applied) {
        ApplyJplayConfig(res.config, true);
        if (res.enterHibernate) {
            EnterJplayHibernateMode();
        }
    }
}

std::wstring CStarPlayerApp::BuildSvpShortBadge() {
    SvpTelemetry t = m_playerEngine.GetVideoRenderer()->GetSvpTelemetry();
    wchar_t buf[160] = {};
    if (t.active) {
        swprintf_s(buf, L"SVP %.0ffps (%s)%s",
            t.targetFps,
            CVideoRenderer::GetSvpProfileName(t.effectiveProfile),
            t.outerLightActive ? L" | SVPlight" : L"");
    } else if (t.outerLightActive) {
        swprintf_s(buf, L"SVP Off | SVPlight Active");
    } else {
        swprintf_s(buf, L"SVP Standby (%dHz)", t.screenRefreshHz);
    }
    return buf;
}

void CStarPlayerApp::ShowSvpControlDialog() {
    CVideoRenderer* vr = m_playerEngine.GetVideoRenderer();
    SvpConfig cur = vr->GetSvpConfig();
    SvpTelemetry tel = vr->GetSvpTelemetry();
    bool hasMedia = !m_playerEngine.GetCurrentFilePath().empty();
    SvpDialogResult res = CSvpControlDialog::Show(m_hwnd, cur, tel, hasMedia);
    if (res.applied) {
        ApplySvpConfig(res.config, true);
        if (res.launchSvpCode) {
            LaunchSvpCode(res.svpCodeTargetFps);
        }
    }
}

void CStarPlayerApp::ApplySvpConfig(const SvpConfig& cfg, bool showOsd) {
    CSvpControlDialog::SaveToRegistry(cfg);
    CVideoRenderer* vr = m_playerEngine.GetVideoRenderer();
    vr->SetSvpConfig(cfg);
    int wantMs = vr->GetSvpRefreshIntervalMs();
    if (wantMs != m_uiTimerMs && m_hwnd) {
        m_uiTimerMs = wantMs;
        SetTimer(m_hwnd, APP_TIMER_UI, (UINT)m_uiTimerMs, nullptr);
    }
    if (showOsd) {
        SvpTelemetry t = vr->GetSvpTelemetry();
        wchar_t osd[256] = {};
        if (cfg.enabled) {
            swprintf_s(osd, L"SVP SmoothVideo: %.0f fps (%s)%s%s%s",
                t.targetFps,
                CVideoRenderer::GetSvpProfileName(t.effectiveProfile),
                cfg.demoSplit ? L" | DEMO SPLIT" : L"",
                cfg.outerLightMode != SVP_LIGHT_OFF ? L" | SVPlight" : L"",
                cfg.blackBarsMode == SVP_BB_AUTOCROP ? L" | Auto-Crop" : L"");
        } else {
            swprintf_s(osd, L"SVP SmoothVideo: OFF%s%s",
                cfg.outerLightMode != SVP_LIGHT_OFF ? L" | SVPlight ON" : L"",
                cfg.blackBarsMode == SVP_BB_AUTOCROP ? L" | Black Bars Auto-Crop" : L"");
        }
        m_uiOverlay.ShowOSD(osd, 3400);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::LaunchSvpCode(int targetFps) {
    std::wstring src = m_playerEngine.GetCurrentFilePath();
    std::wstring dst, err;
    if (CSvpControlDialog::LaunchSvpCodeTranscode(m_hwnd, src, targetFps, dst, err)) {
        wchar_t osd[256];
        swprintf_s(osd, L"SVPcode Transcoding to %d fps in background -> %s",
            targetFps, std::filesystem::path(dst).filename().c_str());
        m_uiOverlay.ShowOSD(osd, 4500);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    } else if (!err.empty()) {
        MessageBoxW(m_hwnd, err.c_str(), L"SVPcode HFR Transcoder", MB_OK | MB_ICONWARNING);
    }
}

void CStarPlayerApp::OpenSvpCastLanStream() {
    if (!m_remoteServer.IsRunning()) {
        if (!m_remoteServer.Start(m_hwnd, 8765)) {
            m_uiOverlay.ShowOSD(L"SVPcast failed to bind LAN port 8765", 3000);
            return;
        }
    }
    std::wstring castUrl = m_remoteServer.GetSvpCastUrl();
    m_uiOverlay.ShowOSD(L"SVPcast Live HFR Stream: " + castUrl, 5000);
    MessageBoxW(m_hwnd,
        (L"SVPcast Live HFR LAN Stream is active!\n\n"
         L"Open this URL on iOS, Android, iPad, or Smart TV browser on the same Wi-Fi:\n" + castUrl +
         L"\n\nStreams live SVP-interpolated video frames plus instant SVP / SVPlight / Demo controls.").c_str(),
        L"SVPcast — Live HFR LAN Stream", MB_OK | MB_ICONINFORMATION);
}

void CStarPlayerApp::ShowTrueTheaterDialog() {
    TrueTheaterFullConfig cur;
    cur.video = m_playerEngine.GetVideoRenderer()->GetTrueTheaterConfig();
    cur.audioEnv = m_playerEngine.GetTrueTheaterAudioEnv();
    cur.bassBoost = m_playerEngine.IsTrueTheaterBassEnabled();
    cur.vocalClarifier = m_playerEngine.IsDialogueClarifierEnabled();
    cur.virtualSurround = m_playerEngine.IsVirtualSurroundEnabled();

    TrueTheaterDialogResult res = CTrueTheaterDialog::Show(m_hwnd, cur);
    if (res.applied) {
        ApplyTrueTheaterFullConfig(res.config, true);
    }
}

void CStarPlayerApp::ApplyTrueTheaterFullConfig(const TrueTheaterFullConfig& cfg, bool showOsd) {
    CTrueTheaterDialog::SaveToRegistry(cfg);
    m_playerEngine.GetVideoRenderer()->SetTrueTheaterConfig(cfg.video);
    m_playerEngine.SetTrueTheaterAudioEnv(cfg.audioEnv);
    m_playerEngine.SetTrueTheaterBass(cfg.bassBoost);
    m_playerEngine.SetDialogueClarifier(cfg.vocalClarifier);
    m_playerEngine.SetVirtualSurround(cfg.virtualSurround);

    if (showOsd) {
        std::wstring osd = cfg.video.enabled ? L"PowerDVD TrueTheater: ON" : L"PowerDVD TrueTheater: OFF";
        if (cfg.video.enabled) {
            if (cfg.video.hdrEnabled) osd += L" [HDR]";
            if (cfg.video.colorEnabled) osd += L" [Color]";
            if (cfg.video.lightingEnabled) osd += L" [CLEV]";
            if (cfg.video.hdEnabled) osd += L" [HD]";
            if (cfg.video.splitCompare) osd += L" [SPLIT]";
        }
        if (cfg.audioEnv != TT_ENV_OFF) {
            osd += L" | Audio: ";
            osd += CAudioRenderer::GetTrueTheaterAudioEnvName(cfg.audioEnv);
        }
        m_uiOverlay.ShowOSD(osd, 3400);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ShowVlcEffectsDialog() {
    VlcFullEffectsConfig cur;
    cur.video = m_playerEngine.GetVideoRenderer()->GetVlcVideoConfig();
    cur.stereoMode = m_playerEngine.GetStereoMode();
    cur.audioCompressor = m_playerEngine.IsAudioCompressorEnabled();
    cur.audioSyncMs = (int)m_playerEngine.GetAudioSyncOffsetMs();
    cur.subtitleSyncMs = (int)m_playerEngine.GetSubtitleSyncOffsetMs();

    VlcDialogResult res = CVlcEffectsDialog::Show(m_hwnd, cur);
    if (res.applied) {
        m_playerEngine.GetVideoRenderer()->SetVlcVideoConfig(res.config.video);
        m_playerEngine.SetStereoMode(res.config.stereoMode);
        if (m_playerEngine.IsAudioCompressorEnabled() != res.config.audioCompressor) {
            m_playerEngine.ToggleAudioCompressor();
        }
        m_playerEngine.SetAudioSyncOffsetMs(res.config.audioSyncMs);
        m_playerEngine.AdjustSubtitleSync(res.config.subtitleSyncMs - (int)m_playerEngine.GetSubtitleSyncOffsetMs());
        m_uiOverlay.ShowOSD(L"VLC Effects, Geometry & Track Sync Applied", 2800);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::ShowVlcMessagesLog() {
    MediaStats st = m_playerEngine.GetStats();
    SvpTelemetry svp = m_playerEngine.GetVideoRenderer()->GetSvpTelemetry();
    TrueTheaterConfig tt = m_playerEngine.GetVideoRenderer()->GetTrueTheaterConfig();
    VlcVideoConfig vc = m_playerEngine.GetVideoRenderer()->GetVlcVideoConfig();
    JplayTelemetry jp = m_playerEngine.GetJplayTelemetry();

    std::wstring log;
    log += L"=== StarPlayer Universal Media & Codec Messages Log ===\r\n";
    log += L"Build          : " STARPLAYER_FULL_NAME_W L"\r\n";
    log += L"Active Media   : " + (m_currentFile.empty() ? L"(none)" : m_currentFile) + L"\r\n";
    log += L"Video Stream   : " + st.videoCodec + L" (" + std::to_wstring(st.width) + L"x" + std::to_wstring(st.height) + L" @ " + std::to_wstring((int)(st.fps + 0.5)) + L" fps)\r\n";
    log += L"Decoder Engine : " + st.decoder + L"\r\n";
    log += L"Audio Stream   : " + st.audioCodec + L" (" + std::to_wstring(st.channels) + L" ch, " + std::to_wstring(st.sampleRate) + L" Hz)\r\n";
    log += L"Volume         : " + std::to_wstring((int)(m_playerEngine.GetVolume() * 100.0f + 0.5f)) + L"% (VLC 200% Over-Amp Ready)\r\n";
    log += L"Stereo Mode    : " + std::wstring(CAudioRenderer::GetStereoModeName(m_playerEngine.GetStereoMode())) + L"\r\n";
    log += L"Audio Sync     : " + std::to_wstring(m_playerEngine.GetAudioSyncOffsetMs()) + L" ms | Sub Sync: " + std::to_wstring(m_playerEngine.GetSubtitleSyncOffsetMs()) + L" ms\r\n";
    log += L"SVP Engine     : " + std::wstring(svp.active ? L"ACTIVE" : L"Standby") + L" (" + std::to_wstring((int)svp.targetFps) + L" fps target, " + std::to_wstring(svp.screenRefreshHz) + L" Hz monitor)\r\n";
    log += L"TrueTheater    : " + std::wstring(tt.enabled ? L"ACTIVE" : L"Off") + L" | Audio Env: " + CAudioRenderer::GetTrueTheaterAudioEnvName(m_playerEngine.GetTrueTheaterAudioEnv()) + L"\r\n";
    log += L"VLC 360 VR     : " + std::wstring(vc.vr360Enabled ? L"ACTIVE" : L"Off") + L" | Crop: " + CVideoRenderer::GetVlcCropModeName(vc.cropMode) + L"\r\n";
    log += L"JPLAY Engine   : " + std::wstring(CAudioRenderer::GetJplayEngineName(jp.engine)) + L" | DAC Link " + std::to_wstring(jp.dacLinkHz) + L" Hz\r\n\r\n";
    log += L"=== Registered Windows System Codec Coverage (MFT + WIC) ===\r\n";
    log += L"Media Foundation MFT Video (50+ FourCCs):\r\n";
    log += L"  H.264/AVC, H.265/HEVC (HEVC/HVC1/HEV1), AV1, VVC/H.266, VP9, VP8, VP6, Theora,\r\n";
    log += L"  MPEG-1/2/4, Xvid, DivX, WMV1/2/3, VC-1, H.263, FLV1, Apple ProRes (422/HQ/LT/Proxy/4444/XQ),\r\n";
    log += L"  Avid DNxHD/DNxHR, GoPro CineForm, MJPEG, DV/DVCPRO, HuffYUV, FFV1, UtVideo, Dirac, JP2, RV30/40, Cinepak, Indeo, Bink\r\n\r\n";
    log += L"Media Foundation MFT Audio (29 Subtypes):\r\n";
    log += L"  Opus, FLAC, ALAC, Vorbis, Dolby AC-3, E-AC-3, TrueHD/MLP, DTS/DTS-HD, WavPack, Monkey's Audio APE,\r\n";
    log += L"  TTA, Musepack, AAC, MP3, MP2, WMA v1/v2/Pro/Lossless, AMR-NB/WB, Speex, MS/IMA ADPCM, A-Law, u-Law, GSM, Cook\r\n\r\n";
    log += L"Windows Imaging Component (WIC) Image & RAW (48 Extensions):\r\n";
    log += L"  WebP, AVIF, HEIC/HEIF/HIF, JPEG XL, APNG, OpenEXR, DPX, Cineon, QOI, PSD/PSB, DDS, KTX,\r\n";
    log += L"  Radiance HDR, JPEG 2000 (JP2/J2K/J2C), Netpbm/PFM, TGA, PCX, SGI, Sun Raster, FITS, IFF/ILBM, XPM,\r\n";
    log += L"  Camera RAW (DNG, CR2, CR3, NEF, ARW, ORF, RW2, RAF, PEF, SRW, X3F)\r\n";

    CVlcEffectsDialog::ShowMessagesLog(m_hwnd, log);
}

void CStarPlayerApp::TriggerPowerDvdSayItAgain() {
    if (m_playerEngine.GetDuration() <= 1.0) {
        m_uiOverlay.ShowOSD(L"PowerDVD Say-It-Again: Open a video first");
        return;
    }
    if (!m_sayItAgainActive) {
        m_sayItAgainPrevDialogue = m_playerEngine.IsDialogueClarifierEnabled();
        m_sayItAgainPrevSubs = m_playerEngine.AreSubtitlesEnabled();
    }
    m_sayItAgainActive = true;
    m_sayItAgainEndTick = GetTickCount() + 8000;
    m_playerEngine.SetDialogueClarifier(true);
    if (!m_playerEngine.AreSubtitlesEnabled()) {
        m_playerEngine.ToggleSubtitles();
    }
    m_playerEngine.SeekRelative(-6.0);
    m_uiOverlay.ShowOSD(L"PowerDVD Say-It-Again: -6s  |  Dialogue Clarifier + Subtitles Boost (8s)", 3400);
    m_uiOverlay.SetVisible(true);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::TogglePowerDvdTvMode() {
    m_tvCinemaMode = !m_tvCinemaMode;
    if (m_tvCinemaMode) {
        m_highVisibilityUI = true;
        m_uiOverlay.SetHighVisibility(true);
        CPotPlayerMenu::SetHighVisibility(true);
        m_uiOverlay.SetSkin(SKIN_POWERDVD);
        if (!m_isFullscreen) ToggleFullscreen();
        m_uiOverlay.ShowOSD(L"PowerDVD TV / 10-Foot Cinema Mode: ON (Esc / Ctrl+Alt+C to Exit)", 4000);
    } else {
        if (m_isFullscreen) ToggleFullscreen();
        m_uiOverlay.ShowOSD(L"PowerDVD TV / 10-Foot Cinema Mode: OFF", 2500);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::OpenDvdBlurayDiscOrIso() {
    // Allow picking either a DVD/Blu-ray .iso / IFO / M2TS / VOB file OR auto-scanning any mounted optical disc drive
    wchar_t szFile[MAX_PATH] = {};
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = L"DVD / Blu-ray Disc Images & Titles (*.iso;*.ifo;*.vob;*.m2ts;*.bdmv)\0*.iso;*.ifo;*.vob;*.m2ts;*.bdmv\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"PowerDVD / VLC: Open DVD / Blu-ray Disc, VIDEO_TS, BDMV, or ISO";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

    std::wstring target;
    if (GetOpenFileNameW(&ofn)) {
        target = szFile;
    } else {
        // Check mounted optical drives (CD/DVD/BD) for VIDEO_TS or BDMV automatically
        DWORD drives = GetLogicalDrives();
        for (wchar_t d = L'D'; d <= L'Z'; ++d) {
            if (!(drives & (1u << (d - L'A')))) continue;
            std::wstring root = std::wstring(1, d) + L":\\";
            if (GetDriveTypeW(root.c_str()) == DRIVE_CDROM) {
                if (std::filesystem::exists(root + L"BDMV\\STREAM") || std::filesystem::exists(root + L"VIDEO_TS")) {
                    target = root;
                    break;
                }
            }
        }
    }
    if (target.empty()) return;

    // If user selected VIDEO_TS.IFO, index.bdmv, or a drive root, locate the largest main movie stream (.m2ts or .vob)
    std::filesystem::path p(target);
    std::wstring ext = p.extension().wstring();
    for (auto& ch : ext) ch = (wchar_t)towlower(ch);
    std::filesystem::path scanDir;
    if (std::filesystem::is_directory(p)) {
        if (std::filesystem::exists(p / L"BDMV" / L"STREAM")) scanDir = p / L"BDMV" / L"STREAM";
        else if (std::filesystem::exists(p / L"VIDEO_TS")) scanDir = p / L"VIDEO_TS";
        else scanDir = p;
    } else if (ext == L".ifo" || ext == L".bdmv") {
        scanDir = p.parent_path();
        if (std::filesystem::exists(scanDir / L"STREAM")) scanDir = scanDir / L"STREAM";
    }

    if (!scanDir.empty() && std::filesystem::exists(scanDir)) {
        std::vector<std::filesystem::path> titles;
        uintmax_t bestSz = 0;
        std::filesystem::path bestFile;
        for (const auto& entry : std::filesystem::directory_iterator(scanDir)) {
            if (!entry.is_regular_file()) continue;
            std::wstring e = entry.path().extension().wstring();
            for (auto& ch : e) ch = (wchar_t)towlower(ch);
            if (e == L".m2ts" || e == L".vob") {
                uintmax_t sz = entry.file_size();
                if (sz > 5 * 1024 * 1024) titles.push_back(entry.path());
                if (sz > bestSz) { bestSz = sz; bestFile = entry.path(); }
            }
        }
        if (!bestFile.empty()) {
            target = bestFile.wstring();
            m_uiOverlay.ShowOSD(L"Disc Main Title Loaded: " + bestFile.filename().wstring(), 3500);
        }
    }
    OpenFile(target);
}

void CStarPlayerApp::OpenVlcCaptureDevice() {
    // Open DirectShow capture device / webcam or screen stream via VLC-style URL prompt
    UrlDialogContext ctx = {};
    ctx.enteredUrl = L"video=Integrated Camera";
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(m_hInst, L"StarPlayerUrlPrompt", &wc)) {
        wc.lpfnWndProc = UrlPromptWndProc;
        wc.hInstance = m_hInst;
        wc.lpszClassName = L"StarPlayerUrlPrompt";
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);
    }
    HWND hDlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"StarPlayerUrlPrompt",
        L"VLC Open Capture Device / Network Stream (dshow / rtsp / rtp / http)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 520, 180,
        m_hwnd, nullptr, m_hInst, &ctx);
    if (!hDlg) return;
    EnableWindow(m_hwnd, FALSE);
    ShowWindow(hDlg, SW_SHOW);
    MSG msg = {};
    while (IsWindow(hDlg)) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) break;
        if (!IsDialogMessageW(hDlg, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(m_hwnd, TRUE);
    SetForegroundWindow(m_hwnd);
    if (!ctx.enteredUrl.empty()) {
        OpenFile(ctx.enteredUrl);
    }
}

void CStarPlayerApp::ApplyJplayConfig(const JplayConfig& cfg, bool showOsd) {
    JplayConfig prev = m_playerEngine.GetJplayConfig();
    CJplaySettingsDialog::SaveToRegistry(cfg);
    m_playerEngine.SetJplayConfig(cfg, true);

    if (showOsd) {
        JplayTelemetry t = m_playerEngine.GetJplayTelemetry();
        wchar_t osd[256];
        if (cfg.exclusiveMode && !t.exclusiveActive && m_playerEngine.IsPlaying()) {
            swprintf_s(osd, L"JPLAY %s | Exclusive unavailable (Shared fallback) | DAC %dHz",
                CAudioRenderer::GetJplayEngineName(cfg.engine), cfg.dacLinkHz);
        } else {
            swprintf_s(osd, L"JPLAY %s | %s | DAC %dHz%s%s%s",
                CAudioRenderer::GetJplayEngineName(cfg.engine),
                t.exclusiveActive ? L"WASAPI Exclusive" : (cfg.exclusiveMode ? L"Exclusive (on play)" : L"WASAPI"),
                cfg.dacLinkHz,
                cfg.bitPerfect ? L" | Bit-Perfect" : L"",
                cfg.memoryPlayback ? (prev.memoryPlayback ? L" | RAM" : L" | RAM (next open)") : L"",
                cfg.polarityInvert ? L" | 180\x00B0" : L"");
        }
        m_uiOverlay.ShowOSD(osd, 3600);
    }
    if (m_taskbarPlayerBar.IsVisible()) {
        SyncTaskbarPlayerBarState();
        m_taskbarPlayerBar.FlashPlayInfo(3000);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

LRESULT CALLBACK CStarPlayerApp::HibernateCurtainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    CStarPlayerApp* app = reinterpret_cast<CStarPlayerApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    if (!app) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));

        SetBkMode(hdc, TRANSPARENT);
        HFONT hTitle = DarkUI::MakeDisplayFont(22, FW_LIGHT);
        HFONT hSub = DarkUI::MakeFont(13, FW_NORMAL);
        HGDIOBJ oldF = SelectObject(hdc, hTitle);

        int cy = (rc.bottom - rc.top) / 2;
        RECT r1 = { 0, cy - 42, rc.right, cy - 8 };
        SetTextColor(hdc, RGB(70, 145, 195));
        DrawTextW(hdc, L"JPLAY HIBERNATE MODE  \x2014  ZERO-NOISE AUDIO TRANSPORT", -1, &r1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(hdc, hSub);
        std::wstring info = app->BuildJplayShortBadge();
        if (info.empty()) info = L"Pure Audiophile Listening Active";
        RECT r2 = { 0, cy - 2, rc.right, cy + 22 };
        SetTextColor(hdc, RGB(95, 110, 125));
        DrawTextW(hdc, info.c_str(), -1, &r2, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        RECT r3 = { 0, cy + 28, rc.right, cy + 52 };
        SetTextColor(hdc, RGB(65, 72, 82));
        DrawTextW(hdc, L"Display will sleep in 2 seconds. Press ESC, SPACE, or click anywhere to wake.", -1, &r3, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(hdc, oldF);
        DeleteObject(hTitle);
        DeleteObject(hSub);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == 77) {
            KillTimer(hwnd, 77);
            // Power down display safely while keeping audio transport running at peak priority
            PostMessageW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE || wParam == VK_SPACE || wParam == VK_RETURN) {
            app->ExitJplayHibernateMode();
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        app->ExitJplayHibernateMode();
        return 0;
    case WM_SETCURSOR:
        SetCursor(nullptr);
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CStarPlayerApp::EnterJplayHibernateMode() {
    if (m_jplayHibernateActive) return;
    m_jplayHibernateActive = true;

    // Elevate process priority so Windows scheduler prioritizes audio transport over background noise
    m_preHibernatePriority = GetPriorityClass(GetCurrentProcess());
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);

    // Keep system awake (audio continues) while allowing display power-off
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);

    // Pause UI visualizers & taskbar bar to eliminate GDI/GPU draw interrupts
    m_preHibernateTaskbarBarVisible = m_taskbarPlayerBar.IsVisible();
    if (m_preHibernateTaskbarBarVisible) m_taskbarPlayerBar.SetVisible(false);
    m_preHibernateMainVisible = (IsWindowVisible(m_hwnd) != FALSE);

    // Ensure audio playback is running
    if (!m_playerEngine.IsPlaying() && !m_currentFile.empty()) {
        m_playerEngine.Play();
    }

    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(m_hInst, L"StarPlayerJplayHibernate", &wc)) {
        wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = HibernateCurtainProc;
        wc.hInstance = m_hInst;
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = L"StarPlayerJplayHibernate";
        RegisterClassExW(&wc);
    }

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    m_hwndHibernateCurtain = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"StarPlayerJplayHibernate",
        L"StarPlayer JPLAY Hibernate",
        WS_POPUP | WS_VISIBLE,
        vx, vy, vw, vh,
        nullptr, nullptr, m_hInst, this);

    if (m_hwndHibernateCurtain) {
        SetForegroundWindow(m_hwndHibernateCurtain);
        SetFocus(m_hwndHibernateCurtain);
        SetTimer(m_hwndHibernateCurtain, 77, 2200, nullptr);
    }
}

void CStarPlayerApp::ExitJplayHibernateMode() {
    if (!m_jplayHibernateActive) return;
    m_jplayHibernateActive = false;

    // Wake monitor immediately
    PostMessageW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, -1);

    if (m_hwndHibernateCurtain && IsWindow(m_hwndHibernateCurtain)) {
        KillTimer(m_hwndHibernateCurtain, 77);
        DestroyWindow(m_hwndHibernateCurtain);
    }
    m_hwndHibernateCurtain = nullptr;

    // Restore original process priority and UI state
    if (m_preHibernatePriority != 0) {
        SetPriorityClass(GetCurrentProcess(), m_preHibernatePriority);
    }
    UpdateKeepAwakeState();

    if (m_preHibernateTaskbarBarVisible) {
        m_taskbarPlayerBar.SetVisible(true);
    }
    if (m_preHibernateMainVisible && IsWindow(m_hwnd)) {
        ShowWindow(m_hwnd, SW_SHOW);
        SetForegroundWindow(m_hwnd);
    }
    if (IsWindow(m_hwnd)) {
        m_uiOverlay.ShowOSD(L"Exited JPLAY Hibernate Mode", 2500);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::ShowAudioCDDialog() {
    CAudioCdDialog::Show(m_hwnd, this, L"");
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::CheckForUpdates(bool manual) {
    // Worker fetches a plain-text "x.y.z" from the registry-configured URL
    std::wstring url = L"https://raw.githubusercontent.com/ibay770/StarPlayer/master/latest_version.txt";
    {
        HKEY hKey = NULL;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            wchar_t buf[512] = {};
            DWORD cb = sizeof(buf);
            if (RegQueryValueExW(hKey, L"UpdateUrl", NULL, NULL, (LPBYTE)buf, &cb) == ERROR_SUCCESS && buf[0])
                url = buf;
            RegCloseKey(hKey);
        }
    }

    struct UpdCtx {
        HWND hwnd;
        std::wstring url;
        bool manual;

        static DWORD WINAPI Run(LPVOID lp) {
            UpdCtx* c = (UpdCtx*)lp;
            bool netOk = false;
            std::string body;
            {
                HINTERNET hInet = InternetOpenW(L"StarPlayer Update Check", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
                if (hInet) {
                    DWORD t = 8000;
                    InternetSetOptionW(hInet, INTERNET_OPTION_CONNECT_TIMEOUT, &t, sizeof(t));
                    HINTERNET hUrl = InternetOpenUrlW(hInet, c->url.c_str(), nullptr, 0,
                                                      INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD, 0);
                    if (hUrl) {
                        char buf[1024]; DWORD read = 0;
                        while (InternetReadFile(hUrl, buf, sizeof(buf) - 1, &read) && read > 0) {
                            buf[read] = 0; body += buf;
                            if (body.size() > 4096) break;
                        }
                        InternetCloseHandle(hUrl);
                        netOk = true;
                    }
                    InternetCloseHandle(hInet);
                }
            }
            int maj = 0, mnr = 0, pat = 0;
            bool parsed = netOk && (sscanf_s(body.c_str(), "%d.%d.%d", &maj, &mnr, &pat) >= 1);
            bool newer = parsed && (maj > STARPLAYER_VER_MAJOR ||
                         (maj == STARPLAYER_VER_MAJOR && mnr > STARPLAYER_VER_MINOR) ||
                         (maj == STARPLAYER_VER_MAJOR && mnr == STARPLAYER_VER_MINOR && pat > STARPLAYER_VER_PATCH));
            PostMessageW(c->hwnd, WM_APP + 360, newer ? 1 : (parsed ? 0 : 2),
                         (LPARAM)(c->manual ? 1 : 0));
            delete c;
            return 0;
        }
    };
    UpdCtx* c = new UpdCtx{ m_hwnd, url, manual };
    CreateThread(nullptr, 0, UpdCtx::Run, c, 0, nullptr);
}

void CStarPlayerApp::ShowEqEditor() {
    CEqEditorDialog::Show(m_hwnd, &m_playerEngine);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::EnqueueFiles(const std::vector<std::wstring>& files) {
    if (files.empty()) return;

    // Nothing playing yet? Start the first enqueued file, then queue the rest
    bool idle = m_currentFile.empty();
    if (idle) OpenFile(files[0]); // OpenFile rebuilds the folder playlist

    int added = 0;
    for (size_t k = 0; k < files.size(); k++) {
        if (idle && k == 0) continue; // already opened
        if (std::find(m_playlist.begin(), m_playlist.end(), files[k]) == m_playlist.end()) {
            m_playlist.push_back(files[k]);
            added++;
        }
    }
    if (idle) {
        auto it = std::find(m_playlist.begin(), m_playlist.end(), files[0]);
        m_playlistIndex = (it != m_playlist.end()) ? (int)(it - m_playlist.begin()) : 0;
    }
    m_uiOverlay.SetPlaylist(m_playlist, m_playlistIndex);
    wchar_t b[80];
    swprintf_s(b, L"Enqueued %d track%s  (%zu in queue)", added,
               added == 1 ? L"" : L"s", m_playlist.size());
    m_uiOverlay.ShowOSD(b, 2000);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ToggleSubtitleBold() {
    m_uiOverlay.SetSubtitleBold(!m_uiOverlay.IsSubtitleBold());
    SaveSubtitleStyle();
    m_uiOverlay.ShowOSD(m_uiOverlay.IsSubtitleBold() ? L"Subtitles: Bold" : L"Subtitles: Regular");
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::CycleSubtitleOutline() {
    m_uiOverlay.SetSubtitleOutline((m_uiOverlay.GetSubtitleOutline() + 1) % 4);
    SaveSubtitleStyle();
    wchar_t b[48];
    swprintf_s(b, L"Subtitle Outline: %d px", m_uiOverlay.GetSubtitleOutline());
    m_uiOverlay.ShowOSD(b);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ApplySubtitleStyleToOverlay() {
    // Style already lives in the overlay; registry values are applied at
    // startup. Kept as a hook for future per-file styling.
}

void CStarPlayerApp::SaveSubtitleStyle() {
    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD v;
        v = m_uiOverlay.IsSubtitleBold() ? 1 : 0;
        RegSetValueExW(hKey, L"SubBold", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
        v = (DWORD)m_uiOverlay.GetSubtitleOutline();
        RegSetValueExW(hKey, L"SubOutline", 0, REG_DWORD, (const BYTE*)&v, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

// Timer-driven transport sync: B mirrors A's play/pause and corrects drift
void CStarPlayerApp::SyncComparisonEngine() {
    if (!m_compareMode || !m_compareEngine) return;

    bool aPlaying = m_playerEngine.IsPlaying();
    if (aPlaying && !m_compareEngine->IsPlaying()) m_compareEngine->Play();
    else if (!aPlaying && m_compareEngine->IsPlaying()) m_compareEngine->Pause();

    double bDur = m_compareEngine->GetDuration();
    if (bDur > 0.0) {
        double aPos = m_playerEngine.GetPosition();
        double bPos = m_compareEngine->GetPosition();
        if (std::abs(aPos - bPos) > 0.4 && aPos < bDur - 0.2)
            m_compareEngine->Seek(aPos / bDur);
    }
}

void CStarPlayerApp::ShowChapterList() {
    CChapterListDialog::Show(m_hwnd, &m_playerEngine);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ToggleRecording() {
    if (CVideoRecorder::IsRecording()) {
        CVideoRecorder::Stop();
        m_uiOverlay.ShowOSD(L"Recording: Stopping && Finalizing...", 2500);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (m_currentFile.empty()) {
        m_uiOverlay.ShowOSD(L"Record: No Media Open");
        return;
    }
    double startPos = m_playerEngine.GetPosition();
    std::wstring outPath, err;
    if (CVideoRecorder::Start(m_hwnd, m_currentFile, startPos, outPath, err)) {
        m_uiOverlay.ShowOSD(L"\u25CF Recording Started \u2192 " +
                            std::filesystem::path(outPath).filename().wstring(), 3000);
    } else {
        m_uiOverlay.ShowOSD(L"Record Failed: " + err, 3000);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::SaveWindowSettings() {
    if (m_isFullscreen || IsIconic(m_hwnd)) return;

    WINDOWPLACEMENT wp = { sizeof(WINDOWPLACEMENT) };
    if (GetWindowPlacement(m_hwnd, &wp)) {
        HKEY hKey = NULL;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Window", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
            RECT rc = wp.rcNormalPosition;
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;
            RegSetValueExW(hKey, L"X", 0, REG_DWORD, (const BYTE*)&rc.left, sizeof(DWORD));
            RegSetValueExW(hKey, L"Y", 0, REG_DWORD, (const BYTE*)&rc.top, sizeof(DWORD));
            RegSetValueExW(hKey, L"Width", 0, REG_DWORD, (const BYTE*)&w, sizeof(DWORD));
            RegSetValueExW(hKey, L"Height", 0, REG_DWORD, (const BYTE*)&h, sizeof(DWORD));
            DWORD volDw = (DWORD)(m_playerEngine.GetVolume() * 100);
            RegSetValueExW(hKey, L"Volume", 0, REG_DWORD, (const BYTE*)&volDw, sizeof(DWORD));
            RegCloseKey(hKey);
        }
    }
}

void CStarPlayerApp::LoadWindowSettings(int& outW, int& outH, int& outX, int& outY) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\Window", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD x = 0, y = 0, w = 0, h = 0, volDw = 100, cb = sizeof(DWORD);
        if (RegQueryValueExW(hKey, L"X", NULL, NULL, (LPBYTE)&x, &cb) == ERROR_SUCCESS) outX = (int)x;
        cb = sizeof(DWORD);
        if (RegQueryValueExW(hKey, L"Y", NULL, NULL, (LPBYTE)&y, &cb) == ERROR_SUCCESS) outY = (int)y;
        cb = sizeof(DWORD);
        if (RegQueryValueExW(hKey, L"Width", NULL, NULL, (LPBYTE)&w, &cb) == ERROR_SUCCESS && w >= 320) outW = (int)w;
        cb = sizeof(DWORD);
        if (RegQueryValueExW(hKey, L"Height", NULL, NULL, (LPBYTE)&h, &cb) == ERROR_SUCCESS && h >= 240) outH = (int)h;
        cb = sizeof(DWORD);
        if (RegQueryValueExW(hKey, L"Volume", NULL, NULL, (LPBYTE)&volDw, &cb) == ERROR_SUCCESS) {
            m_playerEngine.SetVolume((float)volDw / 100.0f);
        }
        RegCloseKey(hKey);

        RECT rc = { outX, outY, outX + outW, outY + outH };
        if (!MonitorFromRect(&rc, MONITOR_DEFAULTTONULL)) {
            outX = CW_USEDEFAULT;
            outY = CW_USEDEFAULT;
        }
    }
}

void CStarPlayerApp::TogglePlaylistDrawer() {
    m_uiOverlay.TogglePlaylist();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::ToggleMiniPlayer() {
    if (!m_isMiniPlayer) {
        // Switch to Picture-in-Picture Mini-Player
        GetWindowRect(m_hwnd, &m_rcNormalPlacement);
        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);

        HMONITOR hMon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(hMon, &mi);

        int miniW = 384;
        int miniH = 216;
        int margin = 24;
        int miniX = mi.rcWork.right - miniW - margin;
        int miniY = mi.rcWork.bottom - miniH - margin;

        SetWindowPos(m_hwnd, HWND_TOPMOST, miniX, miniY, miniW, miniH, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        m_isMiniPlayer = true;
        m_uiOverlay.SetMiniPlayerMode(true);
        m_uiOverlay.ShowOSD(L"Mini-Player (PiP) Mode");
    } else {
        // Restore to full window
        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowPos(m_hwnd, m_isAlwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                     m_rcNormalPlacement.left, m_rcNormalPlacement.top,
                     m_rcNormalPlacement.right - m_rcNormalPlacement.left,
                     m_rcNormalPlacement.bottom - m_rcNormalPlacement.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        m_isMiniPlayer = false;
        m_uiOverlay.SetMiniPlayerMode(false);
        m_uiOverlay.ShowOSD(L"Standard Window Restored");
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void CStarPlayerApp::SavePlaybackPosition() {
    if (m_currentFile.empty() || m_playerEngine.GetDuration() <= 30.0) return;
    double curSec = m_playerEngine.GetPosition();
    double durSec = m_playerEngine.GetDuration();
    if (curSec < 10.0 || curSec > (durSec - 10.0)) return;

    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\ResumeHistory", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        std::wstring sanitized = m_currentFile;
        std::replace(sanitized.begin(), sanitized.end(), L'\\', L'_');
        std::replace(sanitized.begin(), sanitized.end(), L'/', L'_');
        std::replace(sanitized.begin(), sanitized.end(), L':', L'_');

        DWORD posSec = (DWORD)curSec;
        RegSetValueExW(hKey, sanitized.c_str(), 0, REG_DWORD, (const BYTE*)&posSec, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

double CStarPlayerApp::CheckAndResumePlayback(const std::wstring& path) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\ResumeHistory", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        std::wstring sanitized = path;
        std::replace(sanitized.begin(), sanitized.end(), L'\\', L'_');
        std::replace(sanitized.begin(), sanitized.end(), L'/', L'_');
        std::replace(sanitized.begin(), sanitized.end(), L':', L'_');

        DWORD posSec = 0, cb = sizeof(DWORD);
        if (RegQueryValueExW(hKey, sanitized.c_str(), NULL, NULL, (LPBYTE)&posSec, &cb) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (posSec >= 10) {
                wchar_t b[64];
                swprintf_s(b, L"Resumed from %02d:%02d", (int)posSec / 60, (int)posSec % 60);
                m_uiOverlay.ShowOSD(b);
                return (double)posSec;
            }
        }
        RegCloseKey(hKey);
    }
    return 0.0;
}

void CStarPlayerApp::ToggleBossKey() {
    if (!m_isBossHidden) {
        m_bossPrePaused = !m_playerEngine.IsPlaying();
        m_bossPreVolume = m_playerEngine.GetVolume();
        m_playerEngine.Pause();
        m_playerEngine.SetMuted(true);
        ShowWindow(m_hwnd, SW_HIDE);
        m_isBossHidden = true;
        RegisterHotKey(m_hwnd, 9001, MOD_CONTROL, 'B');
    } else {
        UnregisterHotKey(m_hwnd, 9001);
        m_isBossHidden = false;
        ShowWindow(m_hwnd, SW_SHOW);
        SetForegroundWindow(m_hwnd);
        m_playerEngine.SetMuted(false);
        m_playerEngine.SetVolume(m_bossPreVolume);
        if (!m_bossPrePaused) {
            m_playerEngine.Play();
        }
        m_uiOverlay.ShowOSD(L"Boss Key: Playback Restored");
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void CStarPlayerApp::SaveSmartResume() {
    SavePlaybackPosition();
}

void CStarPlayerApp::CheckAndApplySmartResume() {
    if (!m_currentFile.empty()) {
        double pos = CheckAndResumePlayback(m_currentFile);
        if (pos > 0.0) {
            m_playerEngine.Seek(pos / (std::max)(1.0, m_playerEngine.GetDuration()));
        }
    }
}

void CStarPlayerApp::AddRecentFile(const std::wstring& path) {
    std::vector<std::wstring> recents = GetRecentFiles();
    recents.erase(std::remove(recents.begin(), recents.end(), path), recents.end());
    recents.insert(recents.begin(), path);
    if (recents.size() > 15) recents.resize(15);

    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\RecentFiles", 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        for (size_t i = 0; i < recents.size(); i++) {
            wchar_t keyName[16];
            swprintf_s(keyName, L"File%zu", i);
            RegSetValueExW(hKey, keyName, 0, REG_SZ, (const BYTE*)recents[i].c_str(), (DWORD)(recents[i].length() + 1) * sizeof(wchar_t));
        }
        RegCloseKey(hKey);
    }
}

std::vector<std::wstring> CStarPlayerApp::GetRecentFiles() {
    std::vector<std::wstring> recents;
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\RecentFiles", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        for (int i = 0; i < 15; i++) {
            wchar_t keyName[16];
            swprintf_s(keyName, L"File%d", i);
            wchar_t val[MAX_PATH] = {};
            DWORD cb = sizeof(val);
            if (RegQueryValueExW(hKey, keyName, NULL, NULL, (LPBYTE)val, &cb) == ERROR_SUCCESS && wcslen(val) > 0) {
                if (std::filesystem::exists(val)) {
                    recents.push_back(val);
                }
            }
        }
        RegCloseKey(hKey);
    }
    return recents;
}

void CStarPlayerApp::ShowContextMenu(int screenX, int screenY) {
    CPotPlayerMenu menu;
    HMENU hRoot = menu.GetRoot();

    // 1. File Submenu
    HMENU hOpenMenu = menu.CreateSubMenu();
    menu.AddItem(hOpenMenu, 6001, L"Open File...", L"Ctrl+O");
    menu.AddItem(hOpenMenu, 7330, L"Smart Media Library (Search, Ratings && Favorites)...", L"Alt+L");
    menu.AddItem(hOpenMenu, 6006, L"Open URL / Stream...", L"Ctrl+U");
    menu.AddItem(hOpenMenu, 7140, L"Radio Browser (SHOUTcast / Icecast)...", L"Ctrl+Shift+U");
    menu.AddItem(hOpenMenu, 7224, L"Audio CD (List && Play Tracks)...");
    menu.AddItem(hOpenMenu, 7467, L"Open DVD / Blu-ray Disc, VIDEO_TS, BDMV or ISO...");
    menu.AddItem(hOpenMenu, 7468, L"Open Capture Device / Webcam / RTSP (VLC)...");

    // Recent files submenu
    std::vector<std::wstring> recents = GetRecentFiles();
    if (!recents.empty()) {
        HMENU hRecentMenu = menu.CreateSubMenu();
        for (size_t i = 0; i < recents.size(); i++) {
            std::wstring fName = std::filesystem::path(recents[i]).filename().wstring();
            wchar_t itemText[MAX_PATH];
            swprintf_s(itemText, L"&%zu. %s", i + 1, fName.c_str());
            menu.AddItem(hRecentMenu, 6100 + (UINT)i, itemText);
        }
        menu.AddSubMenu(hOpenMenu, hRecentMenu, L"Recent Files");
    }
    menu.AddSeparator(hOpenMenu);
    menu.AddItem(hOpenMenu, 6002, L"Reveal in Explorer", L"Ctrl+E");
    menu.AddItem(hOpenMenu, 6003, L"Rename File...", L"F2");
    menu.AddItem(hOpenMenu, 6004, L"Copy File to Clipboard", L"Ctrl+C");
    menu.AddItem(hOpenMenu, 7270, L"Open Camera Card / Rushes Folder (MXF / ProRes / RAW)...");
    menu.AddItem(hOpenMenu, 7240, IsCurrentFileFavorite() ? L"Remove from Library Favorites" : L"Add to Library Favorites", L"", IsCurrentFileFavorite());
    menu.AddItem(hOpenMenu, 6005, L"Move to Recycle Bin", L"Del");
    menu.AddSubMenu(hRoot, hOpenMenu, L"&File");

    // 2. Playback Submenu
    HMENU hPlayMenu = menu.CreateSubMenu();
    menu.AddItem(hPlayMenu, 6201, m_playerEngine.IsPlaying() ? L"Pause" : L"Play", L"Space");
    menu.AddItem(hPlayMenu, 6202, L"Stop", L"X");
    menu.AddSeparator(hPlayMenu);

    HMENU hSpeedMenu = menu.CreateSubMenu();
    float curSpd = m_playerEngine.GetSpeed();
    menu.AddItem(hSpeedMenu, 6210, L"0.50x", L"Shift+[", (curSpd == 0.5f));
    menu.AddItem(hSpeedMenu, 6211, L"0.75x", L"", (curSpd == 0.75f));
    menu.AddItem(hSpeedMenu, 6212, L"1.00x (Normal)", L"Backspace", (curSpd == 1.0f));
    menu.AddItem(hSpeedMenu, 6213, L"1.25x", L"", (curSpd == 1.25f));
    menu.AddItem(hSpeedMenu, 6214, L"1.50x", L"Shift+]", (curSpd == 1.5f));
    menu.AddItem(hSpeedMenu, 6215, L"2.00x", L"", (curSpd == 2.0f));
    menu.AddSeparator(hSpeedMenu);
    menu.AddItem(hSpeedMenu, 7171, L"Preserve Pitch (WSOLA Time-Stretch)", L"Shift+P",
                 m_playerEngine.IsPitchPreserveEnabled());
    menu.AddSubMenu(hPlayMenu, hSpeedMenu, L"Playback Speed");

    menu.AddItem(hPlayMenu, 7100, L"Jump to Time...", L"Alt+T");
    // Embedded chapter navigation (MKV / MP4)
    auto chapters = m_playerEngine.GetChapters();
    if (!chapters.empty()) {
        HMENU hChMenu = menu.CreateSubMenu();
        menu.AddItem(hChMenu, 7101, L"Chapter List...", L"Ctrl+Shift+H");
        menu.AddSeparator(hChMenu);
        for (size_t c = 0; c < chapters.size() && c < 30; c++) {
            std::wstring title = chapters[c].title.empty() ? L"(Untitled)" : chapters[c].title;
            if (title.size() > 46) title = title.substr(0, 46) + L"…";
            wchar_t row[160];
            int cs = (int)chapters[c].startSec;
            swprintf_s(row, L"%02zu. [%02d:%02d:%02d] %s", c + 1,
                       cs / 3600, (cs / 60) % 60, cs % 60, title.c_str());
            menu.AddItem(hChMenu, 7110 + (UINT)c, row);
        }
        menu.AddSubMenu(hPlayMenu, hChMenu, L"Chapters");
    }
    menu.AddItem(hPlayMenu, 6220, L"Step Next Frame", L".");
    menu.AddItem(hPlayMenu, 6221, L"Step Prev Frame", L",");
    menu.AddSeparator(hPlayMenu);
    menu.AddItem(hPlayMenu, 6222, L"Jump Next Chapter / Marker", L"PageDown");
    menu.AddItem(hPlayMenu, 6223, L"Jump Prev Chapter / Marker", L"PageUp");
    menu.AddSeparator(hPlayMenu);
    menu.AddItem(hPlayMenu, 6224, L"Set A-B Loop Point A", L"[", m_playerEngine.HasLoopA());
    menu.AddItem(hPlayMenu, 6225, L"Set A-B Loop Point B", L"]", m_playerEngine.HasLoopB());
    menu.AddItem(hPlayMenu, 6226, L"Clear A-B Loop", L"\\");
    menu.AddItem(hPlayMenu, 6744, L"Zoom Timeline to Trim Range (A-B)", L"Ctrl+Z");
    menu.AddItem(hPlayMenu, 6227, L"QuickTime Palindrome Loop (Bounce)", L"Ctrl+Shift+L", m_playerEngine.IsPalindromeLoop());
    menu.AddItem(hPlayMenu, 7184, L"Bookmark Manager...", L"Ctrl+Shift+B");
    menu.AddItem(hPlayMenu, 7186, L"Add Named Bookmark / Note Here...", L"Ctrl+Alt+B");
    menu.AddSeparator(hPlayMenu);
    menu.AddItem(hPlayMenu, 7230, L"Auto-Play Media on Open", L"", m_autoPlayOnOpen);
    menu.AddItem(hPlayMenu, 7231, L"Auto-Play in Explorer Preview Pane", L"", m_previewAutoPlay);
    menu.AddItem(hPlayMenu, 7279, L"Prevent System Sleep While Playing (Keep Awake)", L"", m_preventSleep);
    menu.AddItem(hPlayMenu, 7331, L"Auto-Skip Intro && Credits Chapters", L"", m_autoSkipIntroCredits);
    menu.AddItem(hPlayMenu, 7272, m_masterFileBeforeProxy.empty()
                 ? L"Switch to Editing Proxy (_Proxy.mov)"
                 : L"Switch Back to Master Original Media");
    HMENU hSlideMenu = menu.CreateSubMenu();
    menu.AddItem(hSlideMenu, 7241, L"Off", L"", (m_slideshowIntervalSec == 0));
    menu.AddItem(hSlideMenu, 7242, L"Every 3 Seconds", L"", (m_slideshowIntervalSec == 3));
    menu.AddItem(hSlideMenu, 7243, L"Every 5 Seconds", L"", (m_slideshowIntervalSec == 5));
    menu.AddItem(hSlideMenu, 7244, L"Every 10 Seconds", L"", (m_slideshowIntervalSec == 10));
    menu.AddSubMenu(hPlayMenu, hSlideMenu, L"Image Slideshow Timer");
    menu.AddSeparator(hPlayMenu);
    menu.AddItem(hPlayMenu, 8003, L"Previous Track", L"B");
    menu.AddItem(hPlayMenu, 8002, L"Next Track", L"N");
    menu.AddSubMenu(hRoot, hPlayMenu, L"&Playback");

    // 3. Audio & Equalizer Submenu
    HMENU hAudioMenu = menu.CreateSubMenu();
    int trackCount = m_playerEngine.GetAudioTrackCount();
    if (trackCount > 1) {
        HMENU hTrackMenu = menu.CreateSubMenu();
        for (int t = 0; t < trackCount; t++) {
            wchar_t tb[32]; swprintf_s(tb, L"Track %d", t + 1);
            menu.AddItem(hTrackMenu, 6250 + t, tb, L"", (t == m_playerEngine.GetCurrentAudioTrack()));
        }
        menu.AddSubMenu(hAudioMenu, hTrackMenu, L"Audio Stream", L"A");
    } else {
        menu.AddItem(hAudioMenu, 6250, L"Audio Track (Default)", L"A", true);
    }
    menu.AddItem(hAudioMenu, 6270, L"Audio Normalizer (Night Mode)", L"Shift+N", m_playerEngine.IsNormalizerEnabled());
    menu.AddItem(hAudioMenu, 6271, L"Audio Noise Reduction (Hiss / Hum Filter)", L"Shift+D", m_playerEngine.IsNoiseReductionEnabled());
    menu.AddItem(hAudioMenu, 6272, L"Voice Emphasis (Dialogue Clarity)", L"Shift+A", m_playerEngine.IsVoiceEmphasisEnabled());
    menu.AddItem(hAudioMenu, 6273, L"Crystality (Harmonic Exciter)", L"Shift+Y", m_playerEngine.IsCrystalityEnabled());
    menu.AddItem(hAudioMenu, 6274, L"CyberLink Dialogue Clarifier (Speech Lift)", L"Shift+D", m_playerEngine.IsDialogueClarifierEnabled());
    menu.AddItem(hAudioMenu, 6275, L"CyberLink Headphone 3D Virtual Surround (CLHP)", L"Shift+S", m_playerEngine.IsVirtualSurroundEnabled());
    {
        HMENU hTtAud = menu.CreateSubMenu();
        TrueTheaterAudioEnv curEnv = m_playerEngine.GetTrueTheaterAudioEnv();
        for (int i = 0; i < TT_ENV_COUNT; ++i)
            menu.AddItem(hTtAud, 7460 + i, CAudioRenderer::GetTrueTheaterAudioEnvName((TrueTheaterAudioEnv)i), L"", (curEnv == (TrueTheaterAudioEnv)i));
        menu.AddSeparator(hTtAud);
        menu.AddItem(hTtAud, 7458, L"TrueTheater Bass Boost (+5.5 dB Warmth)", L"", m_playerEngine.IsTrueTheaterBassEnabled());
        menu.AddItem(hTtAud, 7465, L"PowerDVD Say-It-Again (-6s Dialogue Boost)", L"Alt+Bksp");
        menu.AddSubMenu(hAudioMenu, hTtAud, L"CyberLink TrueTheater Audio (Acoustics && Bass)");

        HMENU hVlcSt = menu.CreateSubMenu();
        AudioStereoMode curSm = m_playerEngine.GetStereoMode();
        for (int i = 0; i < STEREO_MODE_COUNT; ++i)
            menu.AddItem(hVlcSt, 7481 + i, CAudioRenderer::GetStereoModeName((AudioStereoMode)i), L"", (curSm == (AudioStereoMode)i));
        menu.AddSeparator(hVlcSt);
        menu.AddItem(hVlcSt, 7486, L"VLC 2-Stage Dynamic Range Compressor", L"", m_playerEngine.IsAudioCompressorEnabled());
        menu.AddItem(hVlcSt, 7488, L"VLC Volume Boost 150%");
        menu.AddItem(hVlcSt, 7489, L"VLC Volume Boost 200% (Max Soft-Clipped)");
        menu.AddSubMenu(hAudioMenu, hVlcSt, L"VLC Stereo Mode, Compressor && 200% Boost");
    }

    HMENU hDolbyMenu = menu.CreateSubMenu();
    Dolby3DMode curDolby = m_playerEngine.GetDolby3DMode();
    menu.AddItem(hDolbyMenu, 6276, L"Off", L"", (curDolby == DOLBY_3D_OFF));
    menu.AddItem(hDolbyMenu, 6277, L"Dolby 3D Cinema (Virtual 7.1 Theater)", L"", (curDolby == DOLBY_3D_CINEMA));
    menu.AddItem(hDolbyMenu, 6278, L"Dolby 3D Headphone (Binaural Atmos)", L"", (curDolby == DOLBY_3D_HEADPHONE));
    menu.AddItem(hDolbyMenu, 6279, L"Dolby 3D Concert Hall (Wide Spatial)", L"", (curDolby == DOLBY_3D_CONCERT));
    menu.AddSubMenu(hAudioMenu, hDolbyMenu, L"Dolby 3D Spatial Sound", L"Alt+D");

    menu.AddItem(hAudioMenu, 6294, L"Audio Artifact Smoother (De-Click && Anti-Jitter)", L"Alt+U", m_playerEngine.IsAudioSmootherEnabled());

    // JPLAY Audiophile Engine Submenu
    {
        JplayConfig jCfg = m_playerEngine.GetJplayConfig();
        HMENU hJplayMenu = menu.CreateSubMenu();
        menu.AddItem(hJplayMenu, 7300, L"JPLAY Audiophile Control Panel...", L"Ctrl+Alt+J");
        menu.AddItem(hJplayMenu, 7318, L"Purist Audiophile Preset (ULTRAstream + Exclusive + RAM)");
        menu.AddSeparator(hJplayMenu);

        HMENU hJpEng = menu.CreateSubMenu();
        menu.AddItem(hJpEng, 7301, L"Standard (Default Smooth Engine)", L"", jCfg.engine == JPLAY_ENGINE_STANDARD);
        menu.AddItem(hJpEng, 7302, L"Classic (Event-Driven + MMCSS Pro Audio)", L"", jCfg.engine == JPLAY_ENGINE_CLASSIC);
        menu.AddItem(hJpEng, 7303, L"River (Low-Latency + Core Affinity + Time-Critical)", L"", jCfg.engine == JPLAY_ENGINE_RIVER);
        menu.AddItem(hJpEng, 7304, L"Xtream (20s VirtualLock RAM Pre-Buffer + 0.5ms Clock)", L"", jCfg.engine == JPLAY_ENGINE_XTREAM);
        menu.AddItem(hJpEng, 7305, L"ULTRAstream (Lowest-Jitter DAC Link Direct Feed)", L"", jCfg.engine == JPLAY_ENGINE_ULTRASTREAM);
        menu.AddSubMenu(hJplayMenu, hJpEng, L"Playback Engine");

        HMENU hJpDac = menu.CreateSubMenu();
        menu.AddItem(hJpDac, 7310, L"10 Hz  (100 ms - Standard)", L"", jCfg.dacLinkHz == 10);
        menu.AddItem(hJpDac, 7311, L"40 Hz  (25 ms)", L"", jCfg.dacLinkHz == 40);
        menu.AddItem(hJpDac, 7312, L"100 Hz (10 ms)", L"", jCfg.dacLinkHz == 100);
        menu.AddItem(hJpDac, 7313, L"200 Hz (5.0 ms)", L"", jCfg.dacLinkHz == 200);
        menu.AddItem(hJpDac, 7314, L"350 Hz (2.86 ms)", L"", jCfg.dacLinkHz == 350);
        menu.AddItem(hJpDac, 7315, L"500 Hz (2.0 ms)", L"", jCfg.dacLinkHz == 500);
        menu.AddItem(hJpDac, 7316, L"700 Hz (1.43 ms - Audiophile Sweet Spot)", L"", jCfg.dacLinkHz == 700);
        menu.AddItem(hJpDac, 7317, L"1000 Hz (1.0 ms - Ultra)", L"", jCfg.dacLinkHz == 1000);
        menu.AddSubMenu(hJplayMenu, hJpDac, L"DAC Link Frequency");

        HMENU hJpUp = menu.CreateSubMenu();
        menu.AddItem(hJpUp, 7333, L"Off (Native Sample Rate)", L"", jCfg.upsampleFactor <= 1);
        menu.AddItem(hJpUp, 7334, L"2x Integer-Multiple High-Precision Upsampling", L"", jCfg.upsampleFactor == 2);
        menu.AddItem(hJpUp, 7335, L"4x Integer-Multiple Ultra Upsampling (<=384kHz)", L"", jCfg.upsampleFactor == 4);
        menu.AddSubMenu(hJplayMenu, hJpUp, L"Hi-Res Upsampling");

        menu.AddSeparator(hJplayMenu);
        menu.AddItem(hJplayMenu, 7306, L"WASAPI Exclusive Mode (Native Sample Rate)", L"", jCfg.exclusiveMode);
        menu.AddItem(hJplayMenu, 7307, L"Bit-Perfect Pure Direct Path (Bypass All DSP)", L"", jCfg.bitPerfect);
        menu.AddItem(hJplayMenu, 7308, L"Memory Playback (Full-Track RAM Cache, 0 Disk I/O)", L"", jCfg.memoryPlayback);
        menu.AddItem(hJplayMenu, 7309, L"Invert Absolute Polarity (180\x00B0)", L"", jCfg.polarityInvert);
        menu.AddSeparator(hJplayMenu);
        menu.AddItem(hJplayMenu, 7319, m_jplayHibernateActive
                     ? L"\x25CF Exit JPLAY Hibernate Mode"
                     : L"Enter JPLAY Hibernate Mode (Zero-Noise Listening)", L"Ctrl+Alt+H", m_jplayHibernateActive);
        menu.AddSubMenu(hAudioMenu, hJplayMenu, L"JPLAY Audiophile Engine");

        // Audio Output Device Selector (USB DAC / Headphone Switcher)
        m_cachedAudioDevs = CPlayerEngine::EnumerateOutputDevices();
        if (!m_cachedAudioDevs.empty()) {
            HMENU hDevMenu = menu.CreateSubMenu();
            std::wstring curDevId = m_playerEngine.GetOutputDeviceId();
            menu.AddItem(hDevMenu, 7360, L"System Default Audio Device", L"", curDevId.empty());
            menu.AddSeparator(hDevMenu);
            for (size_t di = 0; di < m_cachedAudioDevs.size() && di < 16; ++di) {
                std::wstring lbl = m_cachedAudioDevs[di].name;
                if (m_cachedAudioDevs[di].isDefault) lbl += L" [Default]";
                menu.AddItem(hDevMenu, 7361 + (UINT)di, lbl, L"", (!curDevId.empty() && curDevId == m_cachedAudioDevs[di].id));
            }
            menu.AddSubMenu(hAudioMenu, hDevMenu, L"Output Device (DAC / Speakers)");
        }
        menu.AddItem(hAudioMenu, 7332, L"Smart Audio-Device Auto-Switch (Headphone \x2194 USB DAC)", L"", m_smartDeviceAutoSwitch);

        // ReplayGain & Headphone AutoEQ & Karaoke & FIR Convolver
        HMENU hRgMenu = menu.CreateSubMenu();
        ReplayGainMode curRg = m_playerEngine.GetReplayGainMode();
        menu.AddItem(hRgMenu, 7336, L"Off", L"", curRg == RG_OFF);
        menu.AddItem(hRgMenu, 7337, L"Track Gain (Consistent Singles/Shuffle)", L"", curRg == RG_TRACK);
        menu.AddItem(hRgMenu, 7338, L"Album Gain (Preserve Album Dynamics)", L"", curRg == RG_ALBUM);
        menu.AddSubMenu(hAudioMenu, hRgMenu, L"ReplayGain (EBU R128 Tag Loudness)");

        HMENU hAeqMenu = menu.CreateSubMenu();
        AutoEqPreset curAeq = m_playerEngine.GetAutoEqPreset();
        for (int p = 0; p < AUTOEQ_COUNT; ++p) {
            menu.AddItem(hAeqMenu, 7340 + (UINT)p, CAudioRenderer::GetAutoEqPresetName((AutoEqPreset)p), L"", (int)curAeq == p);
        }
        menu.AddSubMenu(hAudioMenu, hAeqMenu, L"Headphone AutoEQ Profiles");

        menu.AddItem(hAudioMenu, 7347, L"Karaoke / Vocal Remover (Center Cancel)", L"Alt+K", m_playerEngine.IsVocalRemoverEnabled());
        menu.AddItem(hAudioMenu, 7348, L"Load FIR Convolver Impulse (.wav)...");
        if (m_playerEngine.IsConvolverEnabled()) {
            menu.AddItem(hAudioMenu, 7349, L"Clear Convolver IR (" + m_playerEngine.GetConvolverName() + L")");
        }
    }
    menu.AddSeparator(hAudioMenu);

    HMENU hEqMenu = menu.CreateSubMenu();
    int curEq = m_playerEngine.GetEqualizerPreset();
    menu.AddItem(hEqMenu, 6280, L"Flat", L"", (curEq == 0));
    menu.AddItem(hEqMenu, 6281, L"Rock", L"", (curEq == 1));
    menu.AddItem(hEqMenu, 6282, L"Pop", L"", (curEq == 2));
    menu.AddItem(hEqMenu, 6283, L"Bass Boost", L"", (curEq == 3));
    menu.AddItem(hEqMenu, 6284, L"Vocal", L"", (curEq == 4));
    menu.AddItem(hEqMenu, 6285, L"Cinema", L"", (curEq == 5));
    menu.AddItem(hEqMenu, 6286, L"Techno", L"", (curEq == 6));
    menu.AddSubMenu(hAudioMenu, hEqMenu, L"10-Band Equalizer", L"Shift+E");
    menu.AddItem(hAudioMenu, 7202, L"Equalizer Editor (Custom Presets)...", L"F3");
    {
        auto names = CEqEditorDialog::EnumeratePresets();
        if (!names.empty()) {
            HMENU hCustomEq = menu.CreateSubMenu();
            for (size_t n = 0; n < names.size() && n < 20; n++)
                menu.AddItem(hCustomEq, 7203 + (UINT)n, names[n]);
            menu.AddSubMenu(hAudioMenu, hCustomEq, L"Custom EQ Presets");
        }
    }

    menu.AddItem(hAudioMenu, 6290, L"Mute Audio", L"M", m_playerEngine.IsMuted());
    menu.AddSeparator(hAudioMenu);

    HMENU hSyncMenu = menu.CreateSubMenu();
    menu.AddItem(hSyncMenu, 6291, L"Audio Advance (+50ms)", L"Shift+Z");
    menu.AddItem(hSyncMenu, 6292, L"Audio Delay (-50ms)", L"Shift+X");
    menu.AddItem(hSyncMenu, 6293, L"Reset Audio Sync (0ms)", L"Shift+C");
    menu.AddSubMenu(hAudioMenu, hSyncMenu, L"Audio / Video Sync");
    menu.AddSubMenu(hRoot, hAudioMenu, L"&Audio");

    // 4. Subtitles Submenu
    HMENU hSubMenu = menu.CreateSubMenu();
    menu.AddItem(hSubMenu, 6300, L"Load External Subtitle File...", L"Ctrl+L");
    menu.AddItem(hSubMenu, 7245, L"Load Secondary Subtitle (Dual-Subtitles)...");
    menu.AddItem(hSubMenu, 7246, L"Show Dual-Subtitles (Top + Bottom)", L"", m_playerEngine.AreDualSubtitlesEnabled());
    menu.AddItem(hSubMenu, 7247, L"Clear Secondary Subtitle", L"", false, !m_playerEngine.HasSecondarySubtitles());
    menu.AddItem(hSubMenu, 7160, L"Auto-Search Subtitles Online...", L"Ctrl+Shift+S");
    menu.AddItem(hSubMenu, 7185, L"Load Synced Lyrics File (.lrc)...", L"Ctrl+Shift+Y");
    menu.AddItem(hSubMenu, 6301, L"Show / Hide Subtitles", L"V", m_playerEngine.AreSubtitlesEnabled());
    menu.AddItem(hSubMenu, 6305, L"Cycle Subtitle Track / Stream", L"Shift+V");
    menu.AddSeparator(hSubMenu);

    HMENU hColorMenu = menu.CreateSubMenu();
    COLORREF curSubC = m_uiOverlay.GetSubtitleColor();
    menu.AddItem(hColorMenu, 6310, L"Crisp White (Default)", L"", (curSubC == RGB(255, 255, 255)));
    menu.AddItem(hColorMenu, 6311, L"Cinema Yellow", L"", (curSubC == RGB(255, 220, 0)));
    menu.AddItem(hColorMenu, 6312, L"Cyan Blue", L"", (curSubC == RGB(0, 220, 255)));
    menu.AddSubMenu(hSubMenu, hColorMenu, L"Subtitle Color", L"Alt+V");

    HMENU hSizeMenu = menu.CreateSubMenu();
    menu.AddItem(hSizeMenu, 6320, L"Increase Font Size (+2pt)", L"Alt+PageUp");
    menu.AddItem(hSizeMenu, 6321, L"Decrease Font Size (-2pt)", L"Alt+PageDown");
    menu.AddSubMenu(hSubMenu, hSizeMenu, L"Subtitle Size");

    HMENU hPosMenu = menu.CreateSubMenu();
    menu.AddItem(hPosMenu, 6322, L"Move Subtitle Up (+10px)", L"Alt+Up");
    menu.AddItem(hPosMenu, 6323, L"Move Subtitle Down (-10px)", L"Alt+Down");
    menu.AddSubMenu(hSubMenu, hPosMenu, L"Subtitle Position");

    menu.AddSeparator(hSubMenu);
    HMENU hSubSyncMenu = menu.CreateSubMenu();
    menu.AddItem(hSubSyncMenu, 6302, L"Subtitle Sync +0.5s", L"Shift+>");
    menu.AddItem(hSubSyncMenu, 6303, L"Subtitle Sync -0.5s", L"Shift+<");
    menu.AddItem(hSubSyncMenu, 7248, L"Fine Subtitle Sync +0.1s (+100ms)");
    menu.AddItem(hSubSyncMenu, 7249, L"Fine Subtitle Sync -0.1s (-100ms)");
    menu.AddItem(hSubSyncMenu, 6304, L"Reset Subtitle Sync (0.00s)");
    menu.AddSubMenu(hSubMenu, hSubSyncMenu, L"Subtitle Sync");
    menu.AddSeparator(hSubMenu);
    HMENU hStyleMenu = menu.CreateSubMenu();
    menu.AddItem(hStyleMenu, 7197, L"Bold Font", L"", m_uiOverlay.IsSubtitleBold());
    menu.AddSeparator(hStyleMenu);
    menu.AddItem(hStyleMenu, 7198, L"Outline: Off", L"", (m_uiOverlay.GetSubtitleOutline() == 0));
    menu.AddItem(hStyleMenu, 7199, L"Outline: Thin (1px)", L"", (m_uiOverlay.GetSubtitleOutline() == 1));
    menu.AddItem(hStyleMenu, 7200, L"Outline: Normal (2px)", L"", (m_uiOverlay.GetSubtitleOutline() == 2));
    menu.AddItem(hStyleMenu, 7201, L"Outline: Thick (3px)", L"", (m_uiOverlay.GetSubtitleOutline() == 3));
    menu.AddSubMenu(hSubMenu, hStyleMenu, L"Subtitle Style");
    menu.AddSubMenu(hRoot, hSubMenu, L"&Subtitles");

    // 5. Video Submenu
    HMENU hVideoMenu = menu.CreateSubMenu();
    HMENU hArMenu = menu.CreateSubMenu();
    AspectRatioMode curAr = m_playerEngine.GetVideoRenderer()->GetAspectRatioMode();
    menu.AddItem(hArMenu, 6700, L"Original (Auto)", L"", (curAr == ASPECT_ORIGINAL));
    menu.AddItem(hArMenu, 6701, L"16:9 (Widescreen)", L"", (curAr == ASPECT_16_9));
    menu.AddItem(hArMenu, 6702, L"4:3 (Standard TV)", L"", (curAr == ASPECT_4_3));
    menu.AddItem(hArMenu, 6703, L"21:9 (UltraWide Cinema)", L"", (curAr == ASPECT_21_9));
    menu.AddItem(hArMenu, 6704, L"Fill / Stretch to Window", L"", (curAr == ASPECT_FILL));
    menu.AddItem(hArMenu, 6705, L"CinemaScope 2.35:1 (Ultra-Widescreen)", L"", (curAr == ASPECT_CINEMASCOPE_235));
    menu.AddItem(hArMenu, 6706, L"CinemaScope 2.40:1 (Anamorphic Matte)", L"", (curAr == ASPECT_CINEMASCOPE_240));
    menu.AddItem(hArMenu, 6707, L"CyberLink TrueTheater Panoramic Stretch (4:3->16:9)", L"", (curAr == ASPECT_TRUETHEATER_STRETCH));
    menu.AddSubMenu(hVideoMenu, hArMenu, L"Aspect Ratio", L"Shift+A");
    menu.AddSeparator(hVideoMenu);

    HMENU hHwMenu = menu.CreateSubMenu();
    HWAccelType curHw = m_playerEngine.GetHWAccel();
    menu.AddItem(hHwMenu, 6230, L"Software (CPU)", L"", (curHw == HW_ACCEL_NONE));
    menu.AddItem(hHwMenu, 6231, L"Hardware: D3D11VA", L"", (curHw == HW_ACCEL_D3D11VA));
    menu.AddItem(hHwMenu, 6232, L"Hardware: DXVA2", L"", (curHw == HW_ACCEL_DXVA2));
    menu.AddSubMenu(hVideoMenu, hHwMenu, L"Hardware Acceleration", L"H");

    HMENU hFilterMenu = menu.CreateSubMenu();
    ColorFilterPreset curFilter = m_playerEngine.GetVideoRenderer()->GetColorFilter();
    menu.AddItem(hFilterMenu, 6245, L"Normal (Default)", L"", (curFilter == FILTER_NORMAL));
    menu.AddItem(hFilterMenu, 6246, L"Teal & Orange (Cinematic)", L"", (curFilter == FILTER_TEAL_ORANGE));
    menu.AddItem(hFilterMenu, 6247, L"Vintage Warm", L"", (curFilter == FILTER_VINTAGE_WARM));
    menu.AddItem(hFilterMenu, 6248, L"Technicolor 3-Strip", L"", (curFilter == FILTER_TECHNICOLOR));
    menu.AddItem(hFilterMenu, 6249, L"Film Noir (B&W)", L"", (curFilter == FILTER_FILM_NOIR));
    menu.AddSubMenu(hVideoMenu, hFilterMenu, L"Color Filters", L"C");

    HMENU hShaderMenu = menu.CreateSubMenu();
    PixelShaderEffect curShader = m_playerEngine.GetVideoRenderer()->GetPixelShader();
    menu.AddItem(hShaderMenu, 6800, L"None (Off)", L"", (curShader == SHADER_NONE));
    menu.AddItem(hShaderMenu, 6801, L"PotPlayer Sharpen (3x3 Convolution)", L"", (curShader == SHADER_SHARPEN));
    menu.AddItem(hShaderMenu, 6802, L"PotPlayer Denoise (Spatial Smoothing)", L"", (curShader == SHADER_DENOISE));
    menu.AddItem(hShaderMenu, 6803, L"PotPlayer Temporal Noise Reducer", L"Ctrl+M", (curShader == SHADER_TEMPORAL_DENOISE));
    menu.AddItem(hShaderMenu, 6804, L"PotPlayer 3D Noise Reduction (3DNR)", L"Ctrl+N", (curShader == SHADER_3DNR));
    menu.AddItem(hShaderMenu, 6805, L"PotPlayer WarpSharp Edge Clarity", L"", (curShader == SHADER_WARP_SHARP));
    menu.AddItem(hShaderMenu, 6806, L"PotPlayer Adaptive Deblocking Filter", L"", (curShader == SHADER_DEBLOCK));
    menu.AddSeparator(hShaderMenu);
    menu.AddItem(hShaderMenu, 6807, L"PotPlayer Night Vision (Phosphor & Scanlines)", L"", (curShader == SHADER_NIGHT_VISION));
    menu.AddItem(hShaderMenu, 6808, L"PotPlayer Invert Colors", L"", (curShader == SHADER_INVERT));
    menu.AddItem(hShaderMenu, 6809, L"PotPlayer Emboss (Relief Filter)", L"", (curShader == SHADER_EMBOSS));
    menu.AddItem(hShaderMenu, 6810, L"KMPlayer Remap 16-235 (Full Range)", L"", (curShader == SHADER_REMAP_16_235));
    menu.AddItem(hShaderMenu, 6811, L"KMPlayer Contour (Cartoon Outline)", L"", (curShader == SHADER_CONTOUR));
    menu.AddSeparator(hShaderMenu);
    menu.AddItem(hShaderMenu, 6812, L"Sony Mobile BRAVIA Engine (Live Colour + S-Curve)", L"Shift+B", (curShader == SHADER_BRAVIA_ENGINE));
    menu.AddItem(hShaderMenu, 6813, L"Sony Mobile BRAVIA Engine 2 (Adaptive Tonecurve & Deep Black)", L"", (curShader == SHADER_BRAVIA_ENGINE_2));
    menu.AddItem(hShaderMenu, 6814, L"Sony X-Reality for Mobile (Super-Resolution Detail Synthesis)", L"", (curShader == SHADER_X_REALITY));
    menu.AddSeparator(hShaderMenu);
    menu.AddItem(hShaderMenu, 6815, L"CyberLink TrueTheater Lighting (CLEV Dynamic Luma)", L"Shift+T", (curShader == SHADER_TRUETHEATER_LIGHTING));
    menu.AddItem(hShaderMenu, 6816, L"Sonic CinePlayer 35mm Celluloid Film Grain", L"Shift+G", (curShader == SHADER_35MM_FILM_GRAIN));
    menu.AddSeparator(hShaderMenu);
    menu.AddItem(hShaderMenu, 6817, L"AMD FidelityFX CAS (Contrast-Adaptive Upscaler)", L"", (curShader == SHADER_AMD_CAS));
    menu.AddItem(hShaderMenu, 6818, L"Anime4K Edge Restore && Line Clarity Upscaler", L"", (curShader == SHADER_ANIME4K_RESTORE));
    menu.AddSubMenu(hVideoMenu, hShaderMenu, L"Pixel Shaders / Upscalers", L"Ctrl+P");

    HMENU hHdrMenu = menu.CreateSubMenu();
    HdrToneMapMode curTm = m_playerEngine.GetVideoRenderer()->GetHdrToneMapMode();
    menu.AddItem(hHdrMenu, 7250, L"Off (Pass-through)", L"", (curTm == HDR_TM_OFF));
    menu.AddItem(hHdrMenu, 7251, L"Auto HDR10/HLG -> ACES Filmic (Default)", L"", (curTm == HDR_TM_AUTO_ACES));
    menu.AddItem(hHdrMenu, 7252, L"HDR -> Hable / Uncharted-2 Filmic", L"", (curTm == HDR_TM_HABLE));
    menu.AddItem(hHdrMenu, 7253, L"HDR -> Reinhard Extended", L"", (curTm == HDR_TM_REINHARD));
    menu.AddItem(hHdrMenu, 7254, L"Force ACES Filmic (All Video)", L"", (curTm == HDR_TM_FORCE_ACES));
    menu.AddSeparator(hHdrMenu);
    menu.AddItem(hHdrMenu, 7255, L"Increase Peak Nits (+100 nits)");
    menu.AddItem(hHdrMenu, 7256, L"Decrease Peak Nits (-100 nits)");
    menu.AddSubMenu(hVideoMenu, hHdrMenu, L"HDR10 / HLG / Dolby Vision Tone-Mapping");
    {
        SvpConfig sc = m_playerEngine.GetVideoRenderer()->GetSvpConfig();
        HMENU hSvpMenu = menu.CreateSubMenu();
        menu.AddItem(hSvpMenu, 7400, L"SVP Control Panel && Live Telemetry...", L"Ctrl+Alt+S");
        menu.AddItem(hSvpMenu, 7401, L"Enable SVP Optical Flow Motion Interpolation (MEMC)", L"", sc.enabled);
        menu.AddSeparator(hSvpMenu);

        HMENU hSvpFps = menu.CreateSubMenu();
        for (int i = 0; i < SVP_FPS_COUNT; ++i)
            menu.AddItem(hSvpFps, 7402 + i, CVideoRenderer::GetSvpTargetFpsName((SvpTargetFpsMode)i), L"", (sc.targetFpsMode == (SvpTargetFpsMode)i));
        menu.AddSubMenu(hSvpMenu, hSvpFps, L"Target Frame Rate (60 / 120 / 144 fps)");

        HMENU hSvpProf = menu.CreateSubMenu();
        for (int i = 0; i < SVP_PROFILE_COUNT; ++i)
            menu.AddItem(hSvpProf, 7410 + i, CVideoRenderer::GetSvpProfileName((SvpProfileMode)i), L"", (sc.profile == (SvpProfileMode)i));
        menu.AddSubMenu(hSvpMenu, hSvpProf, L"SVP Video Profile");

        HMENU hSvpMask = menu.CreateSubMenu();
        for (int i = 0; i < SVP_MASK_COUNT; ++i)
            menu.AddItem(hSvpMask, 7416 + i, CVideoRenderer::GetSvpMaskName((SvpArtifactMask)i), L"", (sc.artifactMask == (SvpArtifactMask)i));
        menu.AddSubMenu(hSvpMenu, hSvpMask, L"Artifact Masking");

        menu.AddSeparator(hSvpMenu);
        HMENU hSvpBB = menu.CreateSubMenu();
        for (int i = 0; i < SVP_BB_COUNT; ++i)
            menu.AddItem(hSvpBB, 7420 + i, CVideoRenderer::GetSvpBlackBarsName((SvpBlackBarsMode)i), L"", (sc.blackBarsMode == (SvpBlackBarsMode)i));
        menu.AddSubMenu(hSvpMenu, hSvpBB, L"Black Bars Detection && Auto-Crop");

        HMENU hSvpLight = menu.CreateSubMenu();
        for (int i = 0; i < SVP_LIGHT_COUNT; ++i)
            menu.AddItem(hSvpLight, 7423 + i, CVideoRenderer::GetSvpOuterLightName((SvpOuterLightMode)i), L"", (sc.outerLightMode == (SvpOuterLightMode)i));
        menu.AddSubMenu(hSvpMenu, hSvpLight, L"SVPlight Outer / Ambient Lighting", L"Alt+O");

        menu.AddSeparator(hSvpMenu);
        menu.AddItem(hSvpMenu, 7426, L"SVP Demo Mode Split-Screen (Original | SVP)", L"Alt+M", sc.demoSplit);
        menu.AddItem(hSvpMenu, 7427, L"Show Optical Flow Motion Vectors Overlay", L"", sc.showVectors);
        menu.AddSeparator(hSvpMenu);
        menu.AddItem(hSvpMenu, 7428, L"SVPcode: Convert Video to 60 fps MP4...");
        menu.AddItem(hSvpMenu, 7429, L"SVPcode: Convert Video to 120 fps MP4...");
        menu.AddItem(hSvpMenu, 7430, L"SVPcast: Stream Live HFR Video to Phone / TV...");
        menu.AddSubMenu(hVideoMenu, hSvpMenu, L"SVP SmoothVideo Project (60/120/144 fps)", L"Ctrl+Alt+S");
    }
    {
        TrueTheaterConfig ttc = m_playerEngine.GetVideoRenderer()->GetTrueTheaterConfig();
        HMENU hTtMenu = menu.CreateSubMenu();
        menu.AddItem(hTtMenu, 7450, L"TrueTheater Control Center (Video && Audio)...", L"Ctrl+Alt+P");
        menu.AddItem(hTtMenu, 7451, L"Enable TrueTheater Master Engine", L"", ttc.enabled);
        menu.AddSeparator(hTtMenu);
        menu.AddItem(hTtMenu, 7452, L"TrueTheater HDR (SDR-to-HDR + BT.2020 Boost)", L"", ttc.hdrEnabled);
        menu.AddItem(hTtMenu, 7453, L"TrueTheater Color (Skin-Tone-Safe Vibrancy)", L"", ttc.colorEnabled);
        menu.AddItem(hTtMenu, 7454, L"TrueTheater Lighting / CLEV (Adaptive Shadow Lift)", L"", ttc.lightingEnabled);
        menu.AddItem(hTtMenu, 7455, L"TrueTheater HD (Super-Resolution Detail)", L"", ttc.hdEnabled);
        menu.AddItem(hTtMenu, 7456, L"TrueTheater Video Noise Reduction", L"", ttc.denoiseEnabled);
        menu.AddSeparator(hTtMenu);
        menu.AddItem(hTtMenu, 7457, L"TrueTheater Split-Screen Compare (Original | TrueTheater)", L"", ttc.splitCompare);
        menu.AddSubMenu(hVideoMenu, hTtMenu, L"CyberLink PowerDVD TrueTheater Suite", L"Ctrl+Alt+P");

        VlcVideoConfig vlc = m_playerEngine.GetVideoRenderer()->GetVlcVideoConfig();
        HMENU hVlcV = menu.CreateSubMenu();
        menu.AddItem(hVlcV, 7470, L"VLC Video/Audio Effects, Hue/Gamma, 360\x00B0 VR && Sync...", L"Ctrl+Shift+E");
        menu.AddSeparator(hVlcV);
        HMENU hCrop = menu.CreateSubMenu();
        for (int i = 0; i < (int)VLC_CROP_CUSTOM; ++i)
            menu.AddItem(hCrop, 7471 + i, CVideoRenderer::GetVlcCropModeName((VlcCropMode)i), L"", (vlc.cropMode == (VlcCropMode)i));
        menu.AddSubMenu(hVlcV, hCrop, L"VLC Video Crop Preset", L"Alt+C");
        menu.AddItem(hVlcV, 7478, L"VLC Interactive 360\x00B0 VR Viewer (Drag to Look)", L"", vlc.vr360Enabled);
        menu.AddItem(hVlcV, 7479, L"Reset 360\x00B0 VR Camera Angle");
        menu.AddItem(hVlcV, 7480, L"VLC Marquee Text && Clock Overlay", L"", vlc.marqueeEnabled);
        menu.AddSubMenu(hVideoMenu, hVlcV, L"VLC Effects, Crop, 360\x00B0 VR && Marquee", L"Ctrl+Shift+E");
    }
    menu.AddItem(hVideoMenu, 7350, L"Load 3D LUT Color Grade (.cube)...");
    if (m_playerEngine.GetVideoRenderer()->IsCubeLutEnabled()) {
        menu.AddItem(hVideoMenu, 7351, L"Clear 3D LUT (" + m_playerEngine.GetVideoRenderer()->GetCubeLutName() + L")");
    }
    menu.AddItem(hVideoMenu, 7352, L"Broadcast Video Scopes (Luma Waveform && RGB Parade)", L"Alt+W", m_playerEngine.GetVideoRenderer()->IsVideoScopesVisible());
    menu.AddSeparator(hVideoMenu);

    // KMPlayer Deinterlacing Submenu
    HMENU hDeintMenu = menu.CreateSubMenu();
    DeinterlaceMode curDeint = m_playerEngine.GetVideoRenderer()->GetDeinterlaceMode();
    menu.AddItem(hDeintMenu, 6720, L"Off (Progressive)", L"", (curDeint == DEINTERLACE_OFF));
    menu.AddItem(hDeintMenu, 6721, L"KMPlayer Field Blend", L"", (curDeint == DEINTERLACE_BLEND));
    menu.AddItem(hDeintMenu, 6722, L"KMPlayer Bob (Line Doubler)", L"", (curDeint == DEINTERLACE_BOB));
    menu.AddItem(hDeintMenu, 6723, L"KMPlayer Linear Adaptive", L"", (curDeint == DEINTERLACE_LINEAR));
    menu.AddSubMenu(hVideoMenu, hDeintMenu, L"Deinterlacing", L"Ctrl+D");

    // Real-Time Shaky Footage Stabilization Submenu
    HMENU hStabMenu = menu.CreateSubMenu();
    StabilizationMode curStab = m_playerEngine.GetStabilizationMode();
    menu.AddItem(hStabMenu, 6725, L"Off", L"", (curStab == STAB_OFF));
    menu.AddItem(hStabMenu, 6726, L"Smooth Handheld (10% Overscan)", L"", (curStab == STAB_SMOOTH));
    menu.AddItem(hStabMenu, 6727, L"Cinema Tripod / Strong (18% Overscan)", L"", (curStab == STAB_STRONG));
    menu.AddSubMenu(hVideoMenu, hStabMenu, L"Stabilize Shaky Footage (EIS)", L"Alt+S");

    // LosslessCut & KMPlayer Zoom Submenu
    HMENU hZoomMenu = menu.CreateSubMenu();
    menu.AddItem(hZoomMenu, 6730, L"Zoom In Video (+10%)", L"+ / Ctrl+Wheel");
    menu.AddItem(hZoomMenu, 6731, L"Zoom Out Video (-10%)", L"- / Ctrl+Wheel");
    menu.AddItem(hZoomMenu, 6732, L"Reset Video Zoom (100%)", L"Ctrl+0 / Num 5");
    menu.AddSeparator(hZoomMenu);
    menu.AddItem(hZoomMenu, 6740, L"Toggle Timeline Zoom (8x)", L"Z", m_uiOverlay.IsTimelineZoomed());
    menu.AddItem(hZoomMenu, 6741, L"Timeline Zoom In (2x)", L"Ctrl+Up / Ctrl++");
    menu.AddItem(hZoomMenu, 6742, L"Timeline Zoom Out (0.5x)", L"Ctrl+Down / Ctrl+-");
    menu.AddItem(hZoomMenu, 6744, L"Zoom Timeline to Trim Range (A-B)", L"Ctrl+Z");
    menu.AddItem(hZoomMenu, 6743, L"Reset Timeline Zoom (1x)", L"Ctrl+0");
    menu.AddSeparator(hZoomMenu);
    menu.AddItem(hZoomMenu, 6733, L"Pan Left", L"Num 4 / Ctrl+Left");
    menu.AddItem(hZoomMenu, 6734, L"Pan Right", L"Num 6 / Ctrl+Right");
    menu.AddItem(hZoomMenu, 6735, L"Pan Up", L"Num 8 / Ctrl+Up");
    menu.AddItem(hZoomMenu, 6736, L"Pan Down", L"Num 2 / Ctrl+Down");
    menu.AddSubMenu(hVideoMenu, hZoomMenu, L"Zoom (Timeline && Video)");

    menu.AddSeparator(hVideoMenu);
    menu.AddItem(hVideoMenu, 6240, L"Rotate 90 deg", L"Alt+R");
    menu.AddItem(hVideoMenu, 6241, L"Mirror Horizontally", L"Ctrl+F", m_playerEngine.IsFlippedHorizontal());
    menu.AddItem(hVideoMenu, 6242, L"Reset Color Adjustments", L"U");
    menu.AddItem(hVideoMenu, 7189, L"Auto-Detect Interlaced Video (on open)", L"", m_autoDeinterlace);
    menu.AddSubMenu(hRoot, hVideoMenu, L"&Video");

    // 6. Tools & Exporters Submenu
    HMENU hToolsMenu = menu.CreateSubMenu();
    menu.AddItem(hToolsMenu, 6401, L"Storyboard Contact Sheet (4x4)...", L"Ctrl+G");
    menu.AddItem(hToolsMenu, 6402, L"Export Animated GIF Clip...", L"Ctrl+Shift+G");
    menu.AddItem(hToolsMenu, 7182, L"Burst Capture Frames (A-B \x2192 PNGs)", L"Alt+E");
    menu.AddItem(hToolsMenu, 6406, L"Trim Video Clip (RealTrimmer)...", L"Ctrl+T");
    menu.AddItem(hToolsMenu, 7263, L"Merge / Split Video Files (LosslessCut)...", L"Ctrl+Shift+M");
    menu.AddItem(hToolsMenu, 7267, L"Lossless Cut: Export A-B Segment", L"Ctrl+Shift+X");
    menu.AddItem(hToolsMenu, 7268, L"Lossless Cut: Remove A-B Section (Invert Cut)", L"Ctrl+Alt+X");
    menu.AddItem(hToolsMenu, 7277, L"Ask StarPlayer: Scene Indexer, Tags && Transcript Search...", L"Alt+Space");
    menu.AddItem(hToolsMenu, 7271, L"Generate 720p Editing Proxy (_Proxy.mov)...");
    HMENU hExportProMenu = menu.CreateSubMenu();
    menu.AddItem(hExportProMenu, 7273, L"Export Selects && Notes as CMX 3600 EDL (.edl)...");
    menu.AddSeparator(hExportProMenu);
    menu.AddItem(hExportProMenu, 7274, L"Export Transcript && Review Notes (.txt)...");
    menu.AddItem(hExportProMenu, 7275, L"Export Transcript && Review Notes (.srt)...");
    menu.AddItem(hExportProMenu, 7276, L"Export Transcript && Review Notes (.json)...");
    menu.AddSubMenu(hToolsMenu, hExportProMenu, L"Export EDL / Transcript / Review Notes");
    menu.AddItem(hToolsMenu, 7280, L"Claim MXF && Camera Files as Default Player...");
    menu.AddItem(hToolsMenu, 7260, L"Batch Transcoder, Remuxer && Lossless Joiner...");
    menu.AddItem(hToolsMenu, 7428, L"SVPcode: Convert Video to 60 fps (Optical Flow)...");
    menu.AddItem(hToolsMenu, 7430, L"SVPcast: Live HFR LAN Stream (Phone / Tablet / TV)...");
    menu.AddItem(hToolsMenu, 7487, L"VLC Messages && Registered MFT / WIC Codec Log...", L"Ctrl+Alt+L");
    menu.AddItem(hToolsMenu, 7261, m_remoteServer.IsRunning()
                 ? L"\x25CF Stop Wi-Fi Remote && Watch-Party Host"
                 : L"Start Wi-Fi Remote Control && Watch-Party Host...");
    menu.AddItem(hToolsMenu, 7262, m_remoteServer.IsWatchPartyClientRunning()
                 ? L"\x25CF Disconnect Watch-Party LAN Sync"
                 : L"Join Watch-Party LAN Host...");
    menu.AddItem(hToolsMenu, 6744, L"Zoom Timeline to Trim Selection", L"Ctrl+Z");
    menu.AddItem(hToolsMenu, 6403, L"Capture Snapshot to File", L"Ctrl+E");
    menu.AddItem(hToolsMenu, 7181, L"Capture Snapshot as JPEG", L"Ctrl+Alt+E");
    menu.AddItem(hToolsMenu, 6408, L"Copy Current Frame to Clipboard", L"Ctrl+C");
    menu.AddItem(hToolsMenu, 6407, L"Audio Ripper (Rip to MP3)...", L"Ctrl+Shift+A");
    menu.AddSeparator(hToolsMenu);
    menu.AddItem(hToolsMenu, 7180, L"Sleep Timer / After-Playback Actions...", L"Ctrl+Shift+T");
    menu.AddItem(hToolsMenu, 7187, L"Export Bookmarks to Text File...");
    menu.AddSeparator(hToolsMenu);
    menu.AddItem(hToolsMenu, 7225, L"Check for Updates...");
    menu.AddItem(hToolsMenu, 6404, L"Movie Properties / Inspector...", L"Ctrl+J / Ctrl+F1");
    menu.AddItem(hToolsMenu, 6507, L"QuickTime A/V Controls...", L"Ctrl+K / F5");
    menu.AddSeparator(hToolsMenu);
    menu.AddItem(hToolsMenu, 6405, L"Download / Update FFmpeg Runtime...");
    menu.AddItem(hToolsMenu, 6603, L"System Codecs, Shell Namespace, Alias && Open With...");
    menu.AddSeparator(hToolsMenu);
    menu.AddItem(hToolsMenu, 7001, L"Download Web Video / Audio...  (RealDownloader)", L"Ctrl+Shift+D");
    menu.AddSeparator(hToolsMenu);
    menu.AddItem(hToolsMenu, 7130, CVideoRecorder::IsRecording()
                 ? L"\x25CF Stop Recording (Finalize File)"
                 : L"Record Current Video / Stream...", L"Ctrl+Shift+R");
    menu.AddItem(hToolsMenu, 7188, CVideoRecorder::IsScreenCapture()
                 ? L"\x25CF Stop Screen Recording"
                 : L"Record Screen / Desktop (30 fps)...");
    menu.AddItem(hToolsMenu, 7196, m_compareMode
                 ? L"\x25CF Stop Video Comparison (A|B)"
                 : L"Compare With Another Video (A|B Split)...");
    menu.AddSubMenu(hRoot, hToolsMenu, L"&Tools");

    // 7. View Submenu
    HMENU hViewMenu = menu.CreateSubMenu();
    menu.AddItem(hViewMenu, 6502, L"Toggle Fullscreen", L"Enter", m_isFullscreen);
    menu.AddItem(hViewMenu, 7466, L"PowerDVD TV / 10-Foot Cinema Mode", L"Ctrl+Alt+C", m_tvCinemaMode);
    menu.AddItem(hViewMenu, 7465, L"PowerDVD Say-It-Again (-6s Dialogue Boost)", L"Alt+Bksp");
    auto monitors = GetMonitors();
    if (!monitors.empty()) {
        HMENU hMonMenu = menu.CreateSubMenu();
        menu.AddItem(hMonMenu, 6502, L"Cycle Next Display Fullscreen", L"Shift+F");
        menu.AddSeparator(hMonMenu);
        HMONITOR curMon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
        for (size_t m = 0; m < monitors.size() && m < 8; m++) {
            wchar_t mb[64];
            swprintf_s(mb, L"Display %zu %s", m + 1, (monitors[m] == curMon) ? L"(Current)" : L"");
            menu.AddItem(hMonMenu, 6520 + (UINT)m, mb, L"", (monitors[m] == curMon && m_isFullscreen));
        }
        menu.AddSubMenu(hViewMenu, hMonMenu, L"Displays / Monitors");
    }
    menu.AddItem(hViewMenu, 6501, L"Always On Top", L"T", m_isAlwaysOnTop);
    menu.AddItem(hViewMenu, 6503, L"Mini-Player (PiP) Mode", L"Ctrl+M", m_isMiniPlayer);
    {
        HMENU hTbMenu = menu.CreateSubMenu();
        menu.AddItem(hTbMenu, 7226, L"Show Player in Taskbar (TrayPlayer Bar)", L"Ctrl+Alt+T", m_taskbarPlayerBar.IsVisible());
        menu.AddItem(hTbMenu, 7285, L"Taskbar Bar && Hide Main Window (Pure TrayPlayer)");
        menu.AddSeparator(hTbMenu);
        menu.AddItem(hTbMenu, 7286, L"Compact Taskbar Bar (Icons Only)", L"", m_taskbarPlayerBar.IsCompactMode());
        menu.AddItem(hTbMenu, 7353, L"Mini-Spectrum LED Meter in Taskbar", L"", m_taskbarPlayerBar.IsShowMiniSpectrum());
        menu.AddItem(hTbMenu, 7287, L"Floating \"Play Info\" Popup (Cover Art && Ratings)", L"", m_taskbarPlayerBar.IsShowPlayInfo());
        menu.AddItem(hTbMenu, 7288, L"Start in Taskbar on Launch", L"", m_taskbarPlayerBar.IsStartInTaskbar());
        menu.AddItem(hTbMenu, 7354, L"System-Wide Global Media Hotkeys (Ctrl+Alt+Space/Arrows)", L"", m_globalHotkeysEnabled);
        menu.AddItem(hTbMenu, 7289, L"Reset Taskbar Bar Position (Beside Clock)");
        menu.AddSeparator(hTbMenu);
        menu.AddItem(hTbMenu, 7223, L"Dock to Top Screen Edge (AppBar)", L"", m_appbarDocked);
        menu.AddItem(hTbMenu, 7290, L"Dock Above Taskbar (Full-Width AppBar)", L"", m_taskbarDocked);
        menu.AddSubMenu(hViewMenu, hTbMenu, L"Taskbar Player (TrayPlayer)", L"Ctrl+Alt+T");
    }
    menu.AddItem(hViewMenu, 6504, L"Playlist Panel", L"F6 / Ctrl+L", m_uiOverlay.IsPlaylistVisible());
    menu.AddItem(hViewMenu, 6545, L"Video Peek Filmstrip", L"F4", m_uiOverlay.IsVideoPeekVisible());
    menu.AddItem(hViewMenu, 6507, L"Control Center (Box)", L"F5 / Alt+G", CQuickControlDialog::IsOpen());
    menu.AddItem(hViewMenu, 6506, L"Stats HUD", L"Tab", m_uiOverlay.IsStatsHUDVisible());
    menu.AddItem(hViewMenu, 7278, L"Show SMPTE Timecode (HH:MM:SS:FF)", L"", m_uiOverlay.IsSmpteTimecodeEnabled());
    menu.AddItem(hViewMenu, 7265, L"Timeline Audio Waveform", L"", m_uiOverlay.IsTimelineWaveformVisible());
    menu.AddItem(hViewMenu, 7266, L"Broadcast Loudness Meter (LUFS / True-Peak)", L"", m_uiOverlay.IsLoudnessMeterVisible());
    menu.AddItem(hViewMenu, 7232, L"High-Visibility Large UI && Text", L"Alt+H", m_highVisibilityUI);
    menu.AddItem(hViewMenu, 6740, L"Timeline Zoom (LosslessCut)", L"Z", m_uiOverlay.IsTimelineZoomed());
    menu.AddItem(hViewMenu, 6505, L"Audio Spectrum Visualizer", L"Ctrl+V", m_uiOverlay.IsVisualizerEnabled());
    menu.AddItem(hViewMenu, 7150, L"Fullscreen Visualizer (MilkDrop)", L"Ctrl+Shift+V", m_showFullscreenVis);
    menu.AddItem(hViewMenu, 7151, L"Next Visualizer Preset", L"Ctrl+Alt+V");
    menu.AddItem(hViewMenu, 7170, L"Mouse Gestures (Right-Drag)", L"",
                 m_gesturesEnabled);

    HMENU hRefreshMenu = menu.CreateSubMenu();
    menu.AddItem(hRefreshMenu, 7190, L"Off (Native)", L"", (m_refreshRateMode == 0));
    menu.AddItem(hRefreshMenu, 7191, L"Auto (Match Video FPS)", L"", (m_refreshRateMode == 1));
    menu.AddSeparator(hRefreshMenu);
    menu.AddItem(hRefreshMenu, 7192, L"24 Hz (Cinema)", L"", (m_refreshRateMode == 24));
    menu.AddItem(hRefreshMenu, 7193, L"30 Hz", L"", (m_refreshRateMode == 30));
    menu.AddItem(hRefreshMenu, 7194, L"50 Hz (PAL)", L"", (m_refreshRateMode == 50));
    menu.AddItem(hRefreshMenu, 7195, L"60 Hz", L"", (m_refreshRateMode == 60));
    menu.AddSubMenu(hViewMenu, hRefreshMenu, L"Fullscreen Refresh Rate");

    HMENU hSkinMenu = menu.CreateSubMenu();
    menu.AddItem(hSkinMenu, 6510, L"Modern Dark Glass", L"", (m_uiOverlay.GetSkin() == SKIN_MODERN_DARK));
    menu.AddItem(hSkinMenu, 6511, L"Retro WMP Classic", L"", (m_uiOverlay.GetSkin() == SKIN_WMP_CLASSIC));
    menu.AddItem(hSkinMenu, 6512, L"Cyberpunk Neon", L"", (m_uiOverlay.GetSkin() == SKIN_MINIMAL_COMPACT));
    menu.AddItem(hSkinMenu, 6513, L"RealPlayer Carbon & Cyan", L"", (m_uiOverlay.GetSkin() == SKIN_REALPLAYER));
    menu.AddItem(hSkinMenu, 6514, L"PotPlayer Onyx & Amber", L"", (m_uiOverlay.GetSkin() == SKIN_POTPLAYER));
    menu.AddItem(hSkinMenu, 6515, L"KMPlayer Royal Violet & Obsidian", L"", (m_uiOverlay.GetSkin() == SKIN_KMPLAYER));
    menu.AddItem(hSkinMenu, 6516, L"Winamp Classic (Matrix Green)", L"", (m_uiOverlay.GetSkin() == SKIN_WINAMP));
    menu.AddItem(hSkinMenu, 6517, L"VLC Minimalist (Safety Orange)", L"", (m_uiOverlay.GetSkin() == SKIN_VLC));
    menu.AddItem(hSkinMenu, 6518, L"QuickTime 7 Pro (Brushed Metal & Cobalt)", L"", (m_uiOverlay.GetSkin() == SKIN_QUICKTIME));
    menu.AddItem(hSkinMenu, 6519, L"Sony Xperia Album (Obsidian & BRAVIA)", L"", (m_uiOverlay.GetSkin() == SKIN_SONY_XPERIA));
    menu.AddItem(hSkinMenu, 6530, L"CyberLink PowerDVD (Cobalt Blue & Chrome Disc)", L"", (m_uiOverlay.GetSkin() == SKIN_POWERDVD));
    menu.AddItem(hSkinMenu, 6531, L"Sonic CinePlayer (Gunmetal & Sapphire LED)", L"", (m_uiOverlay.GetSkin() == SKIN_CINEPLAYER));
    menu.AddSubMenu(hViewMenu, hSkinMenu, L"Skin", L"K");
    menu.AddSeparator(hViewMenu);
    menu.AddItem(hViewMenu, 6509, L"WinDVD Boss Key (Panic Hide & Mute)", L"Ctrl+B");
    menu.AddItem(hViewMenu, 6508, L"Minimize to Notification Area (Tray)", L"Ctrl+H");
    menu.AddSubMenu(hRoot, hViewMenu, L"&View");

    // 8. Help Submenu
    HMENU hHelpMenu = menu.CreateSubMenu();
    menu.AddItem(hHelpMenu, 6410, L"Tutorial & Video Trimming Guide...", L"F1");
    menu.AddItem(hHelpMenu, 6404, L"MediaInfo Technical Inspector...", L"Ctrl+F1");
    menu.AddSeparator(hHelpMenu);
    menu.AddItem(hHelpMenu, 6411, L"About StarPlayer...");
    menu.AddSubMenu(hRoot, hHelpMenu, L"&Help");

    // 9. Root Direct Access Items (PotPlayer Style)
    menu.AddSeparator(hRoot);
    menu.AddItem(hRoot, 6410, L"Tutorial & Guide...", L"F1");
    menu.AddItem(hRoot, 6502, L"Fullscreen", L"Enter", m_isFullscreen);
    menu.AddItem(hRoot, 6507, L"Control Center (Box)...", L"F5", CQuickControlDialog::IsOpen());
    menu.AddItem(hRoot, 7263, L"Merge Video Files (LosslessCut)...", L"Ctrl+Shift+M");
    menu.AddItem(hRoot, 6404, L"MediaInfo Inspector...", L"Ctrl+F1");
    menu.AddSeparator(hRoot);
    menu.AddItem(hRoot, 6601, L"Register Explorer 'Play with StarPlayer' && Open With");
    menu.AddItem(hRoot, 6603, L"System Codecs, Shell Namespace && 'starplayer' Alias...");
    menu.AddItem(hRoot, 6999, L"Exit", L"Alt+F4");

    menu.Track(m_hwnd, screenX, screenY);
}

void CStarPlayerApp::RegisterFileAssociations() {
    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(NULL, exePath, MAX_PATH);

    wchar_t cmdStr[MAX_PATH + 32];
    swprintf_s(cmdStr, L"\"%s\" \"%%1\"", exePath);
    wchar_t iconStr[MAX_PATH + 16];
    swprintf_s(iconStr, L"\"%s\",0", exePath);

    // 1. Register ProgID
    HKEY hProgKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\StarPlayer.MediaFile", 0, NULL, 0, KEY_WRITE, NULL, &hProgKey, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(hProgKey, NULL, 0, REG_SZ, (const BYTE*)L"StarPlayer Media File", (DWORD)sizeof(L"StarPlayer Media File"));
        HKEY hIconKey = NULL;
        if (RegCreateKeyExW(hProgKey, L"DefaultIcon", 0, NULL, 0, KEY_WRITE, NULL, &hIconKey, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(hIconKey, NULL, 0, REG_SZ, (const BYTE*)iconStr, (DWORD)(wcslen(iconStr) + 1) * sizeof(wchar_t));
            RegCloseKey(hIconKey);
        }
        HKEY hCmdKey = NULL;
        if (RegCreateKeyExW(hProgKey, L"shell\\open\\command", 0, NULL, 0, KEY_WRITE, NULL, &hCmdKey, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(hCmdKey, NULL, 0, REG_SZ, (const BYTE*)cmdStr, (DWORD)(wcslen(cmdStr) + 1) * sizeof(wchar_t));
            RegCloseKey(hCmdKey);
        }
        RegCloseKey(hProgKey);
    }

    // 2. Register SystemFileAssociations for video and audio (Windows Explorer Right-Click)
    const wchar_t* sysAssocs[] = { L"video", L"audio" };
    for (const wchar_t* sa : sysAssocs) {
        wchar_t saKeyPath[256];
        swprintf_s(saKeyPath, L"Software\\Classes\\SystemFileAssociations\\%s\\shell\\StarPlayer.Play", sa);
        HKEY hSaKey = NULL;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, saKeyPath, 0, NULL, 0, KEY_WRITE, NULL, &hSaKey, NULL) == ERROR_SUCCESS) {
            const wchar_t* menuText = L"Play with StarPlayer";
            RegSetValueExW(hSaKey, NULL, 0, REG_SZ, (const BYTE*)menuText, (DWORD)(wcslen(menuText) + 1) * sizeof(wchar_t));
            RegSetValueExW(hSaKey, L"Icon", 0, REG_SZ, (const BYTE*)iconStr, (DWORD)(wcslen(iconStr) + 1) * sizeof(wchar_t));
            HKEY hSaCmd = NULL;
            if (RegCreateKeyExW(hSaKey, L"command", 0, NULL, 0, KEY_WRITE, NULL, &hSaCmd, NULL) == ERROR_SUCCESS) {
                RegSetValueExW(hSaCmd, NULL, 0, REG_SZ, (const BYTE*)cmdStr, (DWORD)(wcslen(cmdStr) + 1) * sizeof(wchar_t));
                RegCloseKey(hSaCmd);
            }
            RegCloseKey(hSaKey);
        }
    }

    // 3. Register Directory shell context menu ("Play in StarPlayer")
    HKEY hDirKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\StarPlayer.Play", 0, NULL, 0, KEY_WRITE, NULL, &hDirKey, NULL) == ERROR_SUCCESS) {
        const wchar_t* dirText = L"Play with StarPlayer";
        RegSetValueExW(hDirKey, NULL, 0, REG_SZ, (const BYTE*)dirText, (DWORD)(wcslen(dirText) + 1) * sizeof(wchar_t));
        RegSetValueExW(hDirKey, L"Icon", 0, REG_SZ, (const BYTE*)iconStr, (DWORD)(wcslen(iconStr) + 1) * sizeof(wchar_t));
        HKEY hDirCmd = NULL;
        if (RegCreateKeyExW(hDirKey, L"command", 0, NULL, 0, KEY_WRITE, NULL, &hDirCmd, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(hDirCmd, NULL, 0, REG_SZ, (const BYTE*)cmdStr, (DWORD)(wcslen(cmdStr) + 1) * sizeof(wchar_t));
            RegCloseKey(hDirCmd);
        }
        RegCloseKey(hDirKey);
    }

    // 4. Register OpenWithProgids for major video and audio extensions
    const wchar_t* exts[] = {
        L".mp4", L".mkv", L".webm", L".avi", L".mov", L".flv", L".wmv", L".ts",
        L".m2ts", L".mts", L".vob", L".ogv", L".3gp", L".3g2", L".f4v",
        L".rm", L".rmvb", L".ra", L".ram", L".rv", L".rpm",
        L".mp3", L".wav", L".flac", L".dsf", L".dff", L".m4a", L".aac", L".ogg", L".oga", L".opus",
        L".wma", L".ape", L".wv", L".wvc", L".mpc", L".mpp", L".tta", L".ofr", L".shn",
        L".mka", L".ac3", L".dts", L".dtshd", L".eac3",
        L".m3u", L".m3u8", L".pls", L".xspf"
    };
    for (const wchar_t* ext : exts) {
        wchar_t extKey[128];
        swprintf_s(extKey, L"Software\\Classes\\%s\\OpenWithProgids", ext);
        HKEY hExtKey = NULL;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, extKey, 0, NULL, 0, KEY_WRITE, NULL, &hExtKey, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(hExtKey, L"StarPlayer.MediaFile", 0, REG_NONE, NULL, 0);
            RegCloseKey(hExtKey);
        }
    }

    // 5. Windows AutoPlay handlers (@Max Tray Player style): audio CD arrival
    //    and music-files arrival launch StarPlayer via InvokeProgID.
    {
        const wchar_t* events[] = { L"PlayCDAudioOnArrival", L"PlayMusicFilesOnArrival" };
        for (const wchar_t* ev : events) {
            std::wstring handlerName = std::wstring(L"StarPlayer.") + ev;
            std::wstring hKeyPath = std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoplayHandlers\\Handlers\\") + handlerName;
            HKEY hH = NULL;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, hKeyPath.c_str(), 0, NULL, 0, KEY_WRITE, NULL, &hH, NULL) == ERROR_SUCCESS) {
                auto setStr = [&](const wchar_t* name, const std::wstring& val) {
                    RegSetValueExW(hH, name, 0, REG_SZ, (const BYTE*)val.c_str(), (DWORD)(val.size() + 1) * sizeof(wchar_t));
                };
                setStr(L"Action", L"Play with StarPlayer");
                setStr(L"Provider", L"StarPlayer");
                setStr(L"InvokeProgID", L"StarPlayer.MediaFile");
                setStr(L"InvokeVerb", L"open");
                setStr(L"DefaultIcon", iconStr);
                RegCloseKey(hH);
            }
            std::wstring eKeyPath = std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoplayHandlers\\EventHandlers\\") + ev;
            HKEY hE = NULL;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, eKeyPath.c_str(), 0, NULL, 0, KEY_WRITE, NULL, &hE, NULL) == ERROR_SUCCESS) {
                RegSetValueExW(hE, handlerName.c_str(), 0, REG_SZ, (const BYTE*)L"", sizeof(wchar_t));
                RegCloseKey(hE);
            }
        }
    }

    // Notify Windows Shell that associations changed
    {
        std::wstring err;
        SystemCodecs::RegisterOpenWithMediaPlayer(exePath, err);
        SystemCodecs::RegisterStarPlayerAlias(exePath, err);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
}

void CStarPlayerApp::UnregisterFileAssociations() {
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\StarPlayer.MediaFile");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\SystemFileAssociations\\video\\shell\\StarPlayer.Play");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\SystemFileAssociations\\audio\\shell\\StarPlayer.Play");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\StarPlayer.Play");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoplayHandlers\\Handlers\\StarPlayer.PlayCDAudioOnArrival");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoplayHandlers\\Handlers\\StarPlayer.PlayMusicFilesOnArrival");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
}

void CStarPlayerApp::MinimizeToTray() {
    if (m_inTray) return;

    ZeroMemory(&m_nid, sizeof(m_nid));
    m_nid.cbSize = sizeof(NOTIFYICONDATAW);
    m_nid.hWnd = m_hwnd;
    m_nid.uID = 1;
    m_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_INFO;
    m_nid.uCallbackMessage = WM_TRAYICON;
    m_nid.hIcon = (HICON)SendMessage(m_hwnd, WM_GETICON, ICON_SMALL, 0);
    if (!m_nid.hIcon) m_nid.hIcon = LoadIcon(m_hInst, MAKEINTRESOURCE(IDI_APP_ICON));

    wcsncpy_s(m_nid.szTip, L"StarPlayer - Playing", _TRUNCATE);
    wcsncpy_s(m_nid.szInfoTitle, L"StarPlayer", _TRUNCATE);
    if (!m_currentFile.empty()) {
        std::wstring fName = std::filesystem::path(m_currentFile).filename().wstring();
        wcsncpy_s(m_nid.szInfo, (L"Now Playing: " + fName).c_str(), _TRUNCATE);
    } else {
        wcsncpy_s(m_nid.szInfo, L"Minimized to Notification Area", _TRUNCATE);
    }
    m_nid.dwInfoFlags = NIIF_INFO;

    Shell_NotifyIconW(NIM_ADD, &m_nid);
    m_inTray = true;
    ShowWindow(m_hwnd, SW_HIDE);
}

void CStarPlayerApp::RestoreFromTray() {
    if (!m_inTray) return;

    Shell_NotifyIconW(NIM_DELETE, &m_nid);
    m_inTray = false;
    ShowWindow(m_hwnd, SW_SHOW);
    SetForegroundWindow(m_hwnd);
}

void CStarPlayerApp::ShowTrayNotification(const std::wstring& title, const std::wstring& msg) {
    if (!m_inTray) return;

    m_nid.uFlags |= NIF_INFO;
    wcsncpy_s(m_nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(m_nid.szInfo, msg.c_str(), _TRUNCATE);
    m_nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &m_nid);
}

void CStarPlayerApp::RipAudioTrack() {
    if (m_currentFile.empty()) {
        MessageBoxW(m_hwnd, L"No media file is currently open to rip audio from.", L"StarPlayer Audio Ripper", MB_OK | MB_ICONWARNING);
        return;
    }

    wchar_t szFile[MAX_PATH] = {};
    std::filesystem::path curP(m_currentFile);
    std::wstring defName = curP.stem().wstring() + L".mp3";
    wcsncpy_s(szFile, defName.c_str(), _TRUNCATE);

    OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"MP3 Audio (*.mp3)\0*.mp3\0WAV Audio (*.wav)\0*.wav\0All Files (*.*)\0*.*\0";
    ofn.lpstrDefExt = L"mp3";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    if (GetSaveFileNameW(&ofn)) {
        m_uiOverlay.ShowOSD(L"Ripping Audio Track...");
        InvalidateRect(m_hwnd, nullptr, FALSE);
        UpdateWindow(m_hwnd);

        std::wstring err;
        if (m_playerEngine.ExtractAudioTrack(szFile, err)) {
            m_uiOverlay.ShowOSD(L"Audio Extracted Successfully!");
            MessageBoxW(m_hwnd, (L"Audio track successfully extracted to:\n" + std::wstring(szFile)).c_str(), L"StarPlayer Audio Ripper", MB_OK | MB_ICONINFORMATION);
        } else {
            MessageBoxW(m_hwnd, (L"Audio extraction failed: " + err).c_str(), L"StarPlayer Audio Ripper", MB_OK | MB_ICONERROR);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}
