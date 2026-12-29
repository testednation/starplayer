#include "PreviewHandler.h"
#include "Version.h"
#include <type_traits>

template<typename T, typename U>
static inline typename std::common_type<T, U>::type min(T a, U b) { return a < b ? a : b; }
template<typename T, typename U>
static inline typename std::common_type<T, U>::type max(T a, U b) { return a > b ? a : b; }

static const wchar_t* SZ_WINDOW_CLASS = L"StarPlayer_PreviewClass";
static const UINT_PTR TIMER_ID_UI = 1001;

CStarPlayerPreviewHandler::CStarPlayerPreviewHandler()
    : m_cRef(1), m_hwndParent(NULL), m_hwndPreview(NULL),
      m_fDoPreviewCalled(false), m_isFullscreen(false), m_hwndFullscreenHost(NULL),
      m_clrBackground(RGB(0, 0, 0)) {
    m_uiOverlay.SetShowPopOut(true);
    ZeroMemory(&m_rcParent, sizeof(m_rcParent));
    DllAddRef();
    RegisterWindowClass();
}

CStarPlayerPreviewHandler::~CStarPlayerPreviewHandler() {
    Unload();
    DllRelease();
}

IFACEMETHODIMP CStarPlayerPreviewHandler::QueryInterface(REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    *ppv = NULL;

    if (riid == __uuidof(IUnknown) || riid == __uuidof(IPreviewHandler)) {
        *ppv = static_cast<IPreviewHandler*>(this);
    }
    else if (riid == __uuidof(IOleWindow)) {
        *ppv = static_cast<IOleWindow*>(this);
    }
    else if (riid == __uuidof(IInitializeWithFile)) {
        *ppv = static_cast<IInitializeWithFile*>(this);
    }
    else if (riid == __uuidof(IInitializeWithItem)) {
        *ppv = static_cast<IInitializeWithItem*>(this);
    }
    else if (riid == __uuidof(IInitializeWithStream)) {
        *ppv = static_cast<IInitializeWithStream*>(this);
    }
    else if (riid == __uuidof(IPreviewHandlerVisuals)) {
        *ppv = static_cast<IPreviewHandlerVisuals*>(this);
    }
    else if (riid == __uuidof(IObjectWithSite)) {
        *ppv = static_cast<IObjectWithSite*>(this);
    }
    else {
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

IFACEMETHODIMP_(ULONG) CStarPlayerPreviewHandler::AddRef() {
    return InterlockedIncrement(&m_cRef);
}

IFACEMETHODIMP_(ULONG) CStarPlayerPreviewHandler::Release() {
    LONG cRef = InterlockedDecrement(&m_cRef);
    if (0 == cRef) {
        delete this;
    }
    return cRef;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::Initialize(LPCWSTR pszFilePath, DWORD grfMode) {
    if (!pszFilePath) return E_INVALIDARG;
    m_filePath = pszFilePath;
    LogDebug(L"Initialize with file: %s", pszFilePath);
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::Initialize(IShellItem *psi, DWORD grfMode) {
    if (!psi) return E_INVALIDARG;
    LPWSTR pszPath = nullptr;
    if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
        m_filePath = pszPath;
        LogDebug(L"Initialize with IShellItem: %s", pszPath);
        CoTaskMemFree(pszPath);
        return S_OK;
    }
    ComPtr<IStream> stream;
    if (SUCCEEDED(psi->BindToHandler(nullptr, BHID_Stream, IID_PPV_ARGS(&stream)))) {
        m_pStream = stream;
        LogDebug(L"Initialize with IShellItem bound to IStream");
        return S_OK;
    }
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::Initialize(IStream *pStream, DWORD grfMode) {
    if (!pStream) return E_INVALIDARG;
    m_pStream = pStream;
    LogDebug(L"Initialize with IStream");
    return S_OK;
}

void CStarPlayerPreviewHandler::RegisterWindowClass() {
    WNDCLASSEXW wcex = {};
    wcex.cbSize = sizeof(WNDCLASSEXW);
    HINSTANCE hInst = g_hModule ? g_hModule : GetModuleHandleW(nullptr);
    if (GetClassInfoExW(hInst, SZ_WINDOW_CLASS, &wcex)) {
        return;
    }

    wcex.style = CS_DBLCLKS;
    wcex.lpfnWndProc = CStarPlayerPreviewHandler::WndProc;
    wcex.hInstance = hInst;
    wcex.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wcex.hbrBackground = nullptr;
    wcex.lpszClassName = SZ_WINDOW_CLASS;
    RegisterClassExW(&wcex);
}

void CStarPlayerPreviewHandler::CreatePreviewWindow() {
    if (!m_hwndPreview && m_hwndParent) {
        int x = m_rcParent.left;
        int y = m_rcParent.top;
        int width = max(10, m_rcParent.right - m_rcParent.left);
        int height = max(10, m_rcParent.bottom - m_rcParent.top);
        LogDebug(L"CreatePreviewWindow: parent=0x%p, rcParent=(%d,%d,%d,%d), w=%d, h=%d",
            m_hwndParent, m_rcParent.left, m_rcParent.top, m_rcParent.right, m_rcParent.bottom, width, height);

        HINSTANCE hInst = g_hModule ? g_hModule : GetModuleHandleW(nullptr);
        m_hwndPreview = CreateWindowExW(
            WS_EX_NOPARENTNOTIFY,
            SZ_WINDOW_CLASS,
            L"StarPlayerPreview",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_TABSTOP,
            x, y,
            width, height,
            m_hwndParent,
            nullptr,
            hInst,
            this);

        LogDebug(L"CreateWindowExW result: m_hwndPreview=0x%p", m_hwndPreview);

        if (m_hwndPreview) {
            ShowWindow(m_hwndPreview, SW_SHOW);
            UpdateWindow(m_hwndPreview);
            SetTimer(m_hwndPreview, TIMER_ID_UI, 50, nullptr);
            ::SetFocus(m_hwndPreview);
        }
    }
}

IFACEMETHODIMP CStarPlayerPreviewHandler::SetWindow(HWND hwnd, const RECT *prc) {
    if (!hwnd || !prc) return E_INVALIDARG;
    m_hwndParent = hwnd;
    m_rcParent = *prc;
    LogDebug(L"SetWindow called: hwnd=0x%p, rect=(%d,%d,%d,%d), hasPreviewHwnd=%d",
        hwnd, prc->left, prc->top, prc->right, prc->bottom, (m_hwndPreview != NULL));

    if (m_hwndPreview) {
        SetParent(m_hwndPreview, m_hwndParent);
        int x = m_rcParent.left;
        int y = m_rcParent.top;
        int width = max(10, m_rcParent.right - m_rcParent.left);
        int height = max(10, m_rcParent.bottom - m_rcParent.top);

        SetWindowPos(m_hwndPreview, NULL,
            x, y, width, height,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        m_playerEngine.Resize(width, height);
        m_uiOverlay.UpdateLayout(width, height);
    }
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::SetRect(const RECT *prc) {
    if (!prc) return E_INVALIDARG;
    m_rcParent = *prc;
    LogDebug(L"SetRect called: rect=(%d,%d,%d,%d), hasPreviewHwnd=%d",
        prc->left, prc->top, prc->right, prc->bottom, (m_hwndPreview != NULL));

    if (m_hwndPreview) {
        int x = m_rcParent.left;
        int y = m_rcParent.top;
        int width = max(10, m_rcParent.right - m_rcParent.left);
        int height = max(10, m_rcParent.bottom - m_rcParent.top);

        SetWindowPos(m_hwndPreview, NULL,
            x, y, width, height,
            SWP_NOZORDER | SWP_NOACTIVATE);
        m_playerEngine.Resize(width, height);
        m_uiOverlay.UpdateLayout(width, height);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
    }
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::DoPreview() {
    LogDebug(L"DoPreview called. File: %s, Stream: 0x%p, Parent HWND: 0x%p", m_filePath.c_str(), m_pStream.Get(), m_hwndParent);
    if (!m_hwndParent) return E_FAIL;

    CreatePreviewWindow();
    m_fDoPreviewCalled = true;

    if (m_hwndPreview) {
        ShowWindow(m_hwndPreview, SW_SHOW);
    }

    // Check user preference for Explorer Preview Auto-Play (default: OFF to prevent Explorer/system hangs)
    bool previewAutoPlay = false;
    bool highVis = true;
    {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\StarPlayer\\General", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            DWORD v = 0, cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"PreviewAutoPlay", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                previewAutoPlay = (v != 0);
            cb = sizeof(DWORD);
            if (RegQueryValueExW(hKey, L"HighVisibilityUI", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS)
                highVis = (v != 0);
            RegCloseKey(hKey);
        }
    }
    m_uiOverlay.SetHighVisibility(highVis);

    bool opened = false;
    if (m_pStream) {
        opened = m_playerEngine.OpenMediaStream(m_pStream.Get(), m_hwndPreview, previewAutoPlay);
    } else if (!m_filePath.empty()) {
        opened = m_playerEngine.OpenMedia(m_filePath.c_str(), m_hwndPreview, previewAutoPlay);
    }

    if (opened) {
        if (previewAutoPlay) {
            m_playerEngine.Play();
        } else {
            m_uiOverlay.SetVisible(true);
            m_uiOverlay.ShowOSD(L"Preview Paused — Click Play or Press Space", 3000);
        }
        if (m_hwndPreview) InvalidateRect(m_hwndPreview, nullptr, FALSE);
    }
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::Unload() {
    LogDebug(L"Unload called");
    m_playerEngine.CancelPendingOpen();
    m_playerEngine.Close();

    if (m_isFullscreen) {
        ToggleFullscreen();
    }
    if (m_hwndPreview) {
        KillTimer(m_hwndPreview, TIMER_ID_UI);
        DestroyWindow(m_hwndPreview);
        m_hwndPreview = NULL;
    }
    if (m_hwndFullscreenHost) {
        DestroyWindow(m_hwndFullscreenHost);
        m_hwndFullscreenHost = NULL;
    }
    m_pStream.Reset();
    m_filePath.clear();
    m_fDoPreviewCalled = false;
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::SetFocus() {
    if (m_hwndPreview) {
        DWORD hostThreadId = GetWindowThreadProcessId(m_hwndParent, NULL);
        DWORD curThreadId = GetCurrentThreadId();
        if (hostThreadId && hostThreadId != curThreadId) {
            AttachThreadInput(hostThreadId, curThreadId, TRUE);
            ::SetFocus(m_hwndPreview);
            AttachThreadInput(hostThreadId, curThreadId, FALSE);
        } else {
            ::SetFocus(m_hwndPreview);
        }
        return S_OK;
    }
    return S_FALSE;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::QueryFocus(HWND *phwnd) {
    if (!phwnd) return E_POINTER;
    *phwnd = m_hwndPreview ? m_hwndPreview : ::GetFocus();
    return S_OK;
}

bool CStarPlayerPreviewHandler::HandleShortcut(WPARAM key, LPARAM lParam) {
    bool isCtrlDown = ((GetKeyState(VK_CONTROL) & 0x8000) != 0) || ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
    bool isShiftDown = ((GetKeyState(VK_SHIFT) & 0x8000) != 0) || ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);

    switch (key) {
    case VK_TAB:
        m_uiOverlay.ToggleStatsHUD();
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'Q': // Brightness -5
        m_playerEngine.AdjustBrightness(-5);
        { wchar_t b[32]; swprintf_s(b, L"Brightness: %d", m_playerEngine.GetBrightness()); m_uiOverlay.ShowOSD(b); }
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'W': // Brightness +5
        m_playerEngine.AdjustBrightness(+5);
        { wchar_t b[32]; swprintf_s(b, L"Brightness: %d", m_playerEngine.GetBrightness()); m_uiOverlay.ShowOSD(b); }
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'E': // Contrast -5% / Shift+E: Cycle Equalizer
        if (isShiftDown) {
            m_playerEngine.CycleEqualizer();
            wchar_t eqb[64];
            swprintf_s(eqb, L"Equalizer: %s", m_playerEngine.GetEqualizerPresetName());
            m_uiOverlay.ShowOSD(eqb);
            InvalidateRect(m_hwndPreview, nullptr, FALSE);
            return true;
        }
        m_playerEngine.AdjustContrast(-0.05f);
        { wchar_t b[32]; swprintf_s(b, L"Contrast: %d%%", (int)(m_playerEngine.GetContrast() * 100)); m_uiOverlay.ShowOSD(b); }
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'R':
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + R: Rotate 90 deg
            m_playerEngine.Rotate90();
            wchar_t rb[32]; swprintf_s(rb, L"Rotate: %d deg", m_playerEngine.GetRotationDegrees());
            m_uiOverlay.ShowOSD(rb);
        } else {
            m_playerEngine.AdjustContrast(+0.05f);
            wchar_t b[32]; swprintf_s(b, L"Contrast: %d%%", (int)(m_playerEngine.GetContrast() * 100));
            m_uiOverlay.ShowOSD(b);
        }
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'F':
        if (isCtrlDown) {
            m_playerEngine.ToggleFlipHorizontal();
            m_uiOverlay.ShowOSD(m_playerEngine.IsFlippedHorizontal() ? L"Flip Horizontal: ON" : L"Flip Horizontal: OFF");
            InvalidateRect(m_hwndPreview, nullptr, FALSE);
            return true;
        }
        break;

    case 'B':
        {
            bool added = m_playerEngine.ToggleBookmark();
            m_uiOverlay.ShowOSD(added ? L"Bookmark Added" : L"Bookmark Removed");
            InvalidateRect(m_hwndPreview, nullptr, FALSE);
            return true;
        }

    case 'G':
        if (isCtrlDown) {
            if (isShiftDown) {
                m_uiOverlay.ShowOSD(L"Encoding Animated GIF Clip...");
                InvalidateRect(m_hwndPreview, nullptr, FALSE);
                std::wstring p;
                if (m_playerEngine.ExportAnimatedGif(-1.0, -1.0, &p)) {
                    m_uiOverlay.ShowOSD(L"Animated GIF Exported!");
                }
            } else {
                m_uiOverlay.ShowOSD(L"Generating Storyboard Sheet...");
                InvalidateRect(m_hwndPreview, nullptr, FALSE);
                std::wstring p;
                if (m_playerEngine.GenerateStoryboard(4, 4, &p)) {
                    m_uiOverlay.ShowOSD(L"Storyboard Exported & Copied to Clipboard!");
                }
            }
            InvalidateRect(m_hwndPreview, nullptr, FALSE);
            return true;
        }
        break;

    case 'T': // Saturation -5%
        m_playerEngine.AdjustSaturation(-0.05f);
        { wchar_t b[32]; swprintf_s(b, L"Saturation: %d%%", (int)(m_playerEngine.GetSaturation() * 100)); m_uiOverlay.ShowOSD(b); }
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'Y': // Saturation +5%
        m_playerEngine.AdjustSaturation(+0.05f);
        { wchar_t b[32]; swprintf_s(b, L"Saturation: %d%%", (int)(m_playerEngine.GetSaturation() * 100)); m_uiOverlay.ShowOSD(b); }
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'U': // Reset Colors
        m_playerEngine.ResetColorAdjustments();
        m_uiOverlay.ShowOSD(L"Colors Reset (100%)");
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'N':
        if (isShiftDown) {
            m_playerEngine.ToggleNormalizer();
            m_uiOverlay.ShowOSD(m_playerEngine.IsNormalizerEnabled() ? L"Audio Normalizer: ON" : L"Audio Normalizer: OFF");
            InvalidateRect(m_hwndPreview, nullptr, FALSE);
            return true;
        }
        break;

    case VK_OEM_4: // '[' key: Set Loop Point A (Shift+[: Speed -0.25x)
        if (isShiftDown) {
            m_playerEngine.SetSpeed(m_playerEngine.GetSpeed() - 0.25f);
            wchar_t sbuf[32]; swprintf_s(sbuf, L"Speed: %.2fx", m_playerEngine.GetSpeed());
            m_uiOverlay.ShowOSD(sbuf);
        } else {
            m_playerEngine.SetLoopPointA();
            m_uiOverlay.ShowOSD(L"Loop Point A Set [");
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_OEM_6: // ']' key: Set Loop Point B (Shift+]: Speed +0.25x)
        if (isShiftDown) {
            m_playerEngine.SetSpeed(m_playerEngine.GetSpeed() + 0.25f);
            wchar_t sbuf[32]; swprintf_s(sbuf, L"Speed: %.2fx", m_playerEngine.GetSpeed());
            m_uiOverlay.ShowOSD(sbuf);
        } else {
            m_playerEngine.SetLoopPointB();
            m_uiOverlay.ShowOSD(L"Loop Point B Set ] (Loop Active)");
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_OEM_5: // '\' key: Clear Loop
        m_playerEngine.ClearLoop();
        m_uiOverlay.ShowOSD(L"A-B Loop Cleared");
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;
    case VK_SPACE:
    case 'P':
        m_playerEngine.TogglePlay();
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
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
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) { // Alt + Enter
            ToggleFullscreen();
            return true;
        }
        break;

    case VK_BACK: // Backspace: reset speed to 1.0x
        m_playerEngine.SetSpeed(1.0f);
        m_uiOverlay.ShowOSD(L"Speed 1.0x");
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_OEM_COMMA: // ',' or '<' with Shift
        if (isShiftDown) {
            m_playerEngine.AdjustSubtitleSync(-500);
            wchar_t sb[32]; swprintf_s(sb, L"Sub Sync: %+.2fs", m_playerEngine.GetSubtitleSyncOffsetMs() / 1000.0);
            m_uiOverlay.ShowOSD(sb);
        } else {
            m_playerEngine.StepFrame(-1);
            m_uiOverlay.ShowOSD(L"Step -1 Frame");
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_OEM_PERIOD: // '.' or '>' with Shift
        if (isShiftDown) {
            m_playerEngine.AdjustSubtitleSync(+500);
            wchar_t sb[32]; swprintf_s(sb, L"Sub Sync: %+.2fs", m_playerEngine.GetSubtitleSyncOffsetMs() / 1000.0);
            m_uiOverlay.ShowOSD(sb);
        } else {
            m_playerEngine.StepFrame(+1);
            m_uiOverlay.ShowOSD(L"Step +1 Frame");
        }
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_PRIOR: // PageUp: Alt+PageUp = Subtitle Font +, Else Prev Marker
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            m_uiOverlay.AdjustSubtitleFontSize(+2);
            wchar_t fb[32]; swprintf_s(fb, L"Subtitle Size: %dpt", m_uiOverlay.GetSubtitleFontSize());
            m_uiOverlay.ShowOSD(fb);
        } else {
            m_playerEngine.SeekPrevMarker();
            m_uiOverlay.ShowOSD(L"Jump: Previous Marker");
        }
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_NEXT: // PageDown: Alt+PageDown = Subtitle Font -, Else Next Marker
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            m_uiOverlay.AdjustSubtitleFontSize(-2);
            wchar_t fb[32]; swprintf_s(fb, L"Subtitle Size: %dpt", m_uiOverlay.GetSubtitleFontSize());
            m_uiOverlay.ShowOSD(fb);
        } else {
            m_playerEngine.SeekNextMarker();
            m_uiOverlay.ShowOSD(L"Jump: Next Marker");
        }
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'S':
        if (isCtrlDown) {
            std::wstring savedPath;
            if (m_playerEngine.CaptureSnapshot(savedPath)) {
                m_uiOverlay.ShowOSD(L"Snapshot Saved & Copied to Clipboard");
            }
            m_uiOverlay.SetVisible(true);
            InvalidateRect(m_hwndPreview, nullptr, FALSE);
            return true;
        }
        break;

    case 'A': // Cycle Audio stream track
        {
            int trackNum = m_playerEngine.CycleAudioTrack();
            wchar_t abuf[32]; swprintf_s(abuf, L"Audio Track %d/%d", trackNum, m_playerEngine.GetAudioTrackCount());
            m_uiOverlay.ShowOSD(abuf);
            m_uiOverlay.SetVisible(true);
            InvalidateRect(m_hwndPreview, nullptr, FALSE);
            return true;
        }

    case 'C': // Toggle Subtitles
    case 'V':
        m_playerEngine.ToggleSubtitles();
        m_uiOverlay.ShowOSD(m_playerEngine.AreSubtitlesEnabled() ? L"Subtitles ON" : L"Subtitles OFF");
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);

    case 'X': // Stop playback
        m_playerEngine.Stop();
        m_uiOverlay.ShowOSD(L"Stopped");
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_LEFT: {
        double delta = (isShiftDown && isCtrlDown) ? -60.0 : (isCtrlDown ? -30.0 : (isShiftDown ? -1.0 : -5.0));
        m_playerEngine.SeekRelative(delta);
        if (m_playerEngine.GetDuration() > 0.0) m_uiOverlay.SetSeekPositionImmediate(m_playerEngine.GetPosition());
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;
    }

    case VK_RIGHT: {
        double delta = (isShiftDown && isCtrlDown) ? +60.0 : (isCtrlDown ? +30.0 : (isShiftDown ? +1.0 : +5.0));
        m_playerEngine.SeekRelative(delta);
        if (m_playerEngine.GetDuration() > 0.0) m_uiOverlay.SetSeekPositionImmediate(m_playerEngine.GetPosition());
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;
    }

    case VK_UP:
    case VK_F10:
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            m_uiOverlay.AdjustSubtitlePosition(+10);
            wchar_t pb[32]; swprintf_s(pb, L"Subtitle Pos: %+dpx", m_uiOverlay.GetSubtitlePosition());
            m_uiOverlay.ShowOSD(pb);
            InvalidateRect(m_hwndPreview, nullptr, FALSE);
            return true;
        }
        m_playerEngine.VolumeChange(+0.1f);
        m_uiOverlay.SetPlaybackState(m_playerEngine.IsPlaying(), m_playerEngine.IsMuted(), m_playerEngine.GetVolume(),
                                     m_playerEngine.GetPosition(), m_playerEngine.GetDuration(), m_playerEngine.GetSpeed());
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_DOWN:
    case VK_F9:
        if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
            m_uiOverlay.AdjustSubtitlePosition(-10);
            wchar_t pb[32]; swprintf_s(pb, L"Subtitle Pos: %+dpx", m_uiOverlay.GetSubtitlePosition());
            m_uiOverlay.ShowOSD(pb);
            InvalidateRect(m_hwndPreview, nullptr, FALSE);
            return true;
        }
        m_playerEngine.VolumeChange(-0.1f);
        m_uiOverlay.SetPlaybackState(m_playerEngine.IsPlaying(), m_playerEngine.IsMuted(), m_playerEngine.GetVolume(),
                                     m_playerEngine.GetPosition(), m_playerEngine.GetDuration(), m_playerEngine.GetSpeed());
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case 'M':
    case VK_F8:
        m_playerEngine.ToggleMute();
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_HOME:
        m_playerEngine.Seek(0.0);
        if (m_playerEngine.GetDuration() > 0.0) m_uiOverlay.SetSeekPositionImmediate(0.0);
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;

    case VK_END:
        m_playerEngine.Seek(1.0);
        if (m_playerEngine.GetDuration() > 0.0) m_uiOverlay.SetSeekPositionImmediate(m_playerEngine.GetDuration());
        m_uiOverlay.SetVisible(true);
        InvalidateRect(m_hwndPreview, nullptr, FALSE);
        return true;
    }

    return false;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::TranslateAccelerator(MSG *pmsg) {
    if (pmsg && (pmsg->message == WM_KEYDOWN || pmsg->message == WM_SYSKEYDOWN)) {
        if (HandleShortcut(pmsg->wParam, pmsg->lParam)) {
            return S_OK; // Intercepted and handled!
        }
    }
    if (m_site) {
        ComPtr<IPreviewHandlerFrame> frame;
        if (SUCCEEDED(m_site.As(&frame))) {
            return frame->TranslateAccelerator(pmsg);
        }
    }
    return S_FALSE;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::GetWindow(HWND *phwnd) {
    if (!phwnd) return E_POINTER;
    *phwnd = m_hwndPreview;
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::ContextSensitiveHelp(BOOL fEnterMode) {
    return E_NOTIMPL;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::SetBackgroundColor(COLORREF color) {
    m_clrBackground = color;
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::SetFont(const LOGFONTW *plf) {
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::SetTextColor(COLORREF color) {
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::SetSite(IUnknown *pUnkSite) {
    m_site = pUnkSite;
    return S_OK;
}

IFACEMETHODIMP CStarPlayerPreviewHandler::GetSite(REFIID riid, void **ppv) {
    if (!m_site) return E_FAIL;
    return m_site->QueryInterface(riid, ppv);
}

LRESULT CALLBACK CStarPlayerPreviewHandler::WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    CStarPlayerPreviewHandler* pThis = nullptr;

    if (uMsg == WM_NCCREATE) {
        CREATESTRUCT* cs = reinterpret_cast<CREATESTRUCT*>(lParam);
        pThis = reinterpret_cast<CStarPlayerPreviewHandler*>(cs->lpCreateParams);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pThis));
    } else {
        pThis = reinterpret_cast<CStarPlayerPreviewHandler*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    }

    if (pThis) {
        return pThis->HandleMessage(hwnd, uMsg, wParam, lParam);
    }
    return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

LRESULT CStarPlayerPreviewHandler::HandleMessage(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_SIZE: {
        int w = LOWORD(lParam);
        int h = HIWORD(lParam);
        m_playerEngine.Resize(w, h);
        m_uiOverlay.UpdateLayout(w, h);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_TIMER: {
        if (wParam == TIMER_ID_UI) {
            m_uiOverlay.SetPlaybackState(
                m_playerEngine.IsPlaying(),
                m_playerEngine.IsMuted(),
                m_playerEngine.GetVolume(),
                m_playerEngine.GetPosition(),
                m_playerEngine.GetDuration(),
                m_playerEngine.GetSpeed());
            m_uiOverlay.SetSubtitleText(m_playerEngine.GetCurrentSubtitle());
            MediaStats st = m_playerEngine.GetStats();
            wchar_t hudBuf[512] = {};
            swprintf_s(hudBuf,
                L"[%s]\n"
                L"------------------------------------\n"
                L"Video Codec : %s\n"
                L"Resolution  : %dx%d (%d deg, %s)\n"
                L"Decoder     : %s\n"
                L"Frame Rate  : %.2f fps\n"
                L"Audio Codec : %s (%d Ch, %d Hz)\n"
                L"Normalizer  : %s\n"
                L"Sub Sync    : %+.2f sec (Size %dpt, Pos %+dpx)\n"
                L"Bitrate     : %lld kbps\n"
                L"Markers     : %zu Chapters, %zu Bookmarks\n"
                L"A-B Loop    : %s",
                STARPLAYER_FULL_NAME_W,
                st.videoCodec.c_str(), st.width, st.height,
                m_playerEngine.GetRotationDegrees(), m_playerEngine.IsFlippedHorizontal() ? L"Mirrored" : L"Normal",
                st.decoder.c_str(), st.fps,
                st.audioCodec.c_str(), st.channels, st.sampleRate,
                m_playerEngine.IsNormalizerEnabled() ? L"ON (Night Mode)" : L"OFF",
                m_playerEngine.GetSubtitleSyncOffsetMs() / 1000.0,
                m_uiOverlay.GetSubtitleFontSize(), m_uiOverlay.GetSubtitlePosition(),
                st.bitrate / 1000,
                m_playerEngine.GetChapterRatios().size(), m_playerEngine.GetBookmarkRatios().size(),
                m_playerEngine.HasLoopB() ? L"ACTIVE" : (m_playerEngine.HasLoopA() ? L"Point A Set" : L"OFF"));
            m_uiOverlay.SetStatsText(hudBuf);
            m_uiOverlay.SetMarkers(m_playerEngine.GetChapterRatios(), m_playerEngine.GetChapterTitles(), m_playerEngine.GetBookmarkRatios());
            m_uiOverlay.SetLoopRatios(m_playerEngine.GetLoopRatioA(), m_playerEngine.GetLoopRatioB());

            // Real-Time Audio Spectrum
            float spec[16];
            m_playerEngine.GetSpectrum(spec, 16);
            m_uiOverlay.SetSpectrum(spec, 16);


            if (m_uiOverlay.CheckIdleTimeout(GetTickCount())) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                RECT rcOverlay = { 0, rc.bottom - 50, rc.right, rc.bottom };
                InvalidateRect(hwnd, &rcOverlay, FALSE);
            }

            // Redraw overlay if visible
            if (m_uiOverlay.IsVisible()) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                RECT rcOverlay = { 0, rc.bottom - 50, rc.right, rc.bottom };
                InvalidateRect(hwnd, &rcOverlay, FALSE);
            }
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lParam);
        int y = GET_Y_LPARAM(lParam);
        RECT rc;
        GetClientRect(hwnd, &rc);

        TRACKMOUSEEVENT tme = { sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);

        CUIOverlay::Action act = m_uiOverlay.OnMouseMove(x, y, rc.right, rc.bottom);
        if (act == CUIOverlay::ACTION_SEEK) {
            m_playerEngine.Seek(m_uiOverlay.GetScrubRatio());
        } else if (act == CUIOverlay::ACTION_VOLUME_SLIDER) {
            m_playerEngine.SetVolume(m_uiOverlay.GetVolume());
            int pct = (int)(m_playerEngine.GetVolume() * 100);
            wchar_t obuf[32]; swprintf_s(obuf, L"Volume %d%%", pct);
            m_uiOverlay.ShowOSD(obuf);
        }
        RECT rcOverlay = { 0, rc.bottom - 50, rc.right, rc.bottom };
        InvalidateRect(hwnd, &rcOverlay, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE: {
        m_uiOverlay.OnMouseLeave();
        RECT rc;
        GetClientRect(hwnd, &rc);
        RECT rcOverlay = { 0, rc.bottom - 50, rc.right, rc.bottom };
        InvalidateRect(hwnd, &rcOverlay, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        short zDelta = GET_WHEEL_DELTA_WPARAM(wParam);
        float deltaVol = (zDelta > 0) ? +0.05f : -0.05f;
        m_playerEngine.VolumeChange(deltaVol);
        int pct = (int)(m_playerEngine.GetVolume() * 100);
        wchar_t wbuf[32]; swprintf_s(wbuf, L"Volume %d%%", pct);
        m_uiOverlay.ShowOSD(wbuf);
        m_uiOverlay.SetVisible(true);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        SetFocus();
        return MA_ACTIVATE;

    case WM_LBUTTONDBLCLK: {
        m_playerEngine.TogglePlay();
        m_uiOverlay.SetVisible(true);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        SetFocus();
        int x = GET_X_LPARAM(lParam);
        int y = GET_Y_LPARAM(lParam);
        SetCapture(hwnd);

        CUIOverlay::Action act = m_uiOverlay.OnMouseDown(x, y);
        if (act == CUIOverlay::ACTION_TOGGLE_PLAY) {
            m_playerEngine.TogglePlay();
        } else if (act == CUIOverlay::ACTION_TOGGLE_MUTE) {
            m_playerEngine.ToggleMute();
            m_uiOverlay.ShowOSD(m_playerEngine.IsMuted() ? L"Muted" : L"Unmuted");
        } else if (act == CUIOverlay::ACTION_VOLUME_SLIDER) {
            m_playerEngine.SetVolume(m_uiOverlay.GetVolume());
            int pct = (int)(m_playerEngine.GetVolume() * 100);
            wchar_t obuf[32]; swprintf_s(obuf, L"Volume %d%%", pct);
            m_uiOverlay.ShowOSD(obuf);
        } else if (act == CUIOverlay::ACTION_CYCLE_SPEED) {
            m_playerEngine.CycleSpeed();
            wchar_t sbuf[32]; swprintf_s(sbuf, L"Speed %.2fx", m_playerEngine.GetSpeed());
            m_uiOverlay.ShowOSD(sbuf);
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
        } else if (act == CUIOverlay::ACTION_CYCLE_SKIN) {
            m_uiOverlay.CycleSkin();
        } else if (act == CUIOverlay::ACTION_POPOUT) {
            // Spawn StarPlayer.exe with current file, position, and volume
            if (!m_filePath.empty()) {
                wchar_t cmd[1024] = {};
                swprintf_s(cmd, L"\"C:\\StarPlayer\\build\\Release\\StarPlayer.exe\" \"%s\" --time %.2f --volume %.2f",
                    m_filePath.c_str(), m_playerEngine.GetPosition(), m_playerEngine.GetVolume());
                STARTUPINFOW si = { sizeof(STARTUPINFOW) };
                PROCESS_INFORMATION pi = {};
                if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                    m_playerEngine.Pause(); // Pause preview pane
                }
            }
        } else if (act == CUIOverlay::ACTION_TOGGLE_FULLSCREEN) {
            ToggleFullscreen();
        } else if (act == CUIOverlay::ACTION_SEEK) {
            m_playerEngine.Seek(m_uiOverlay.GetScrubRatio());
        } else if (act == CUIOverlay::ACTION_NONE) {
            if (!m_playerEngine.IsPlaying()) {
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
        ReleaseCapture();

        CUIOverlay::Action act = m_uiOverlay.OnMouseUp(x, y);
        if (act == CUIOverlay::ACTION_SEEK) {
            m_playerEngine.Seek(m_uiOverlay.GetScrubRatio());
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN: {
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

        // Memory backbuffer for flicker-free double buffered rendering
        HDC memDC = CreateCompatibleDC(hdc);
        HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

        // Paint video frame to memory backbuffer
        m_playerEngine.GetVideoRenderer()->Paint(memDC, w, h);

        // Paint transport controls overlay over bottom of memory backbuffer
        if (m_uiOverlay.IsVisible()) {
            std::vector<uint8_t> thumbBgra;
            if (m_uiOverlay.IsHoveringSeek() || m_uiOverlay.IsScrubbing()) {
                double peekR = m_uiOverlay.IsScrubbing() ? m_uiOverlay.GetScrubRatio() : m_uiOverlay.GetHoverRatio();
                m_playerEngine.GetPeekThumbnailAsync(peekR, 224, 126, hwnd, thumbBgra);
            }
            m_uiOverlay.Paint(memDC, w, h, thumbBgra.empty() ? nullptr : &thumbBgra, 224, 126);
        }

        // Blit full rendered frame atomically to screen
        BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);

        SelectObject(memDC, oldBmp);
        DeleteObject(memBmp);
        DeleteDC(memDC);

        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    }

    return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK CStarPlayerPreviewHandler::FullscreenHostWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    CStarPlayerPreviewHandler* pThis = reinterpret_cast<CStarPlayerPreviewHandler*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    switch (uMsg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (pThis && pThis->HandleShortcut(wParam, lParam)) {
            return 0;
        }
        break;
    case WM_MOUSEWHEEL:
        if (pThis) {
            short zDelta = GET_WHEEL_DELTA_WPARAM(wParam);
            float deltaVol = (zDelta > 0) ? +0.05f : -0.05f;
            pThis->m_playerEngine.VolumeChange(deltaVol);
            int pct = (int)(pThis->m_playerEngine.GetVolume() * 100);
            wchar_t wbuf[32]; swprintf_s(wbuf, L"Volume %d%%", pct);
            pThis->m_uiOverlay.ShowOSD(wbuf);
            pThis->m_uiOverlay.SetVisible(true);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (pThis) {
            pThis->ToggleFullscreen();
            return 0;
        }
        break;
    }
    return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

void CStarPlayerPreviewHandler::ToggleFullscreen() {
    if (!m_hwndPreview) return;

    if (!m_isFullscreen) {
        // Enter Fullscreen
        HINSTANCE hInst = GetModuleHandleW(L"StarPlayerShellExt.dll");
        WNDCLASSEXW wc = { sizeof(WNDCLASSEXW) };
        wc.lpfnWndProc = CStarPlayerPreviewHandler::FullscreenHostWndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = L"StarPlayerFullscreenHost";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        RegisterClassExW(&wc);

        HMONITOR hMon = MonitorFromWindow(m_hwndPreview, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { sizeof(MONITORINFO) };
        GetMonitorInfo(hMon, &mi);

        int monW = mi.rcMonitor.right - mi.rcMonitor.left;
        int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;

        m_hwndFullscreenHost = CreateWindowExW(
            WS_EX_TOPMOST,
            L"StarPlayerFullscreenHost",
            L"StarPlayer Fullscreen",
            WS_POPUP | WS_VISIBLE,
            mi.rcMonitor.left, mi.rcMonitor.top, monW, monH,
            nullptr, nullptr, hInst, nullptr);

        if (m_hwndFullscreenHost) {
            SetWindowLongPtr(m_hwndFullscreenHost, GWLP_USERDATA, (LONG_PTR)this);
            SetParent(m_hwndPreview, m_hwndFullscreenHost);
            SetWindowPos(m_hwndPreview, HWND_TOP, 0, 0, monW, monH, SWP_SHOWWINDOW);
            m_playerEngine.Resize(monW, monH);
            m_isFullscreen = true;
            ::SetFocus(m_hwndPreview);
            LogDebug(L"Entered fullscreen mode: %dx%d", monW, monH);
        }
    } else {
        // Exit Fullscreen
        if (m_hwndFullscreenHost) {
            SetParent(m_hwndPreview, m_hwndParent);
            int origW = m_rcParent.right - m_rcParent.left;
            int origH = m_rcParent.bottom - m_rcParent.top;
            SetWindowPos(m_hwndPreview, NULL, m_rcParent.left, m_rcParent.top, origW, origH, SWP_NOZORDER | SWP_SHOWWINDOW);
            m_playerEngine.Resize(origW, origH);
            DestroyWindow(m_hwndFullscreenHost);
            m_hwndFullscreenHost = NULL;
            m_isFullscreen = false;
            ::SetFocus(m_hwndPreview);
            LogDebug(L"Exited fullscreen mode back to parent");
        }
    }
}
