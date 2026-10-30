// RealDownloaderDialog.cpp  –  StarPlayer "RealDownloader" feature
// Port of RealPlayer's web video/audio download panel.
// Backend: bundled ffmpeg.exe launched via CreateProcess with stderr piped
// for real-time progress parsing.  XP SP3 compatible (no Vista+ APIs used).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <sstream>
#include <algorithm>
#include "RealDownloaderDialog.h"

#pragma comment(lib, "comctl32.lib")

// ---------------------------------------------------------------------------
// Control IDs
// ---------------------------------------------------------------------------
#define IDC_URL_LABEL    1001
#define IDC_URL_EDIT     1002
#define IDC_FMT_LABEL    1003
#define IDC_FMT_COMBO    1004
#define IDC_OUT_LABEL    1005
#define IDC_OUT_EDIT     1006
#define IDC_BROWSE_BTN   1007
#define IDC_DOWNLOAD_BTN 1008
#define IDC_CANCEL_BTN   1009
#define IDC_PROGRESS_BAR 1010
#define IDC_STATUS_LABEL 1011
#define IDC_LOGO_STATIC  1012

// ---------------------------------------------------------------------------
// Color palette (dark theme matching the rest of StarPlayer)
// ---------------------------------------------------------------------------
static const COLORREF CLR_BG        = RGB(18,  18,  22);
static const COLORREF CLR_SURFACE   = RGB(28,  28,  35);
static const COLORREF CLR_BORDER    = RGB(50,  50,  65);
static const COLORREF CLR_ACCENT    = RGB(0,  140, 255);
static const COLORREF CLR_ACCENT2   = RGB(0,  200, 140);   // download progress
static const COLORREF CLR_TEXT      = RGB(230, 230, 240);
static const COLORREF CLR_SUBTEXT   = RGB(140, 140, 160);
static const COLORREF CLR_BTN_BG    = RGB(40,  40,  55);
static const COLORREF CLR_BTN_HOV   = RGB(55,  55,  75);
static const COLORREF CLR_BTN_DL    = RGB(0,   100, 200);  // download button
static const COLORREF CLR_BTN_DL_H  = RGB(0,   130, 240);
static const COLORREF CLR_BTN_STOP  = RGB(160,  40,  40);
static const COLORREF CLR_BTN_STOP_H= RGB(200,  55,  55);

static HBRUSH g_hBgBrush     = nullptr;
static HBRUSH g_hSurfBrush   = nullptr;
static HBRUSH g_hBtnBrush    = nullptr;
static HBRUSH g_hBtnDlBrush  = nullptr;
static HBRUSH g_hBtnStopBrush= nullptr;

static void EnsureBrushes() {
    if (!g_hBgBrush)      g_hBgBrush      = CreateSolidBrush(CLR_BG);
    if (!g_hSurfBrush)    g_hSurfBrush    = CreateSolidBrush(CLR_SURFACE);
    if (!g_hBtnBrush)     g_hBtnBrush     = CreateSolidBrush(CLR_BTN_BG);
    if (!g_hBtnDlBrush)   g_hBtnDlBrush   = CreateSolidBrush(CLR_BTN_DL);
    if (!g_hBtnStopBrush) g_hBtnStopBrush = CreateSolidBrush(CLR_BTN_STOP);
}

// ---------------------------------------------------------------------------
// Utility helpers
// ---------------------------------------------------------------------------
static std::wstring Widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

static std::string Narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

// Get text from an edit/combo control
static std::wstring GetCtrlText(HWND hCtrl) {
    int len = GetWindowTextLengthW(hCtrl);
    if (len <= 0) return L"";
    std::wstring buf(len + 1, L'\0');
    GetWindowTextW(hCtrl, &buf[0], len + 1);
    buf.resize(len);
    return buf;
}

// Parse "time=HH:MM:SS.ss" from ffmpeg stderr and compute percentage
bool CRealDownloaderDialog::ParseProgressFromStderr(const std::string& line,
                                                    int& outPct,
                                                    double totalDurationSec)
{
    auto pos = line.find("time=");
    if (pos == std::string::npos) return false;
    // format: time=HH:MM:SS.ss
    std::string timeStr = line.substr(pos + 5, 11);
    if (timeStr.size() < 8) return false;
    try {
        int h  = std::stoi(timeStr.substr(0, 2));
        int m  = std::stoi(timeStr.substr(3, 2));
        double s = std::stod(timeStr.substr(6));
        double elapsed = h * 3600.0 + m * 60.0 + s;
        if (totalDurationSec > 0.0) {
            outPct = (int)(elapsed / totalDurationSec * 100.0);
            outPct = std::max(0, std::min(100, outPct));
        } else {
            outPct = -1; // marquee
        }
        return true;
    } catch (...) {
        return false;
    }
}

// Parse "Duration: HH:MM:SS.ss" from ffmpeg stderr
static double ParseDurationFromStderr(const std::string& line) {
    auto pos = line.find("Duration: ");
    if (pos == std::string::npos) return 0.0;
    std::string timeStr = line.substr(pos + 10, 11);
    if (timeStr.size() < 8) return 0.0;
    try {
        int h  = std::stoi(timeStr.substr(0, 2));
        int m  = std::stoi(timeStr.substr(3, 2));
        double s = std::stod(timeStr.substr(6));
        return h * 3600.0 + m * 60.0 + s;
    } catch (...) { return 0.0; }
}

// ---------------------------------------------------------------------------
// Static public entry point
// ---------------------------------------------------------------------------
/*static*/ void CRealDownloaderDialog::Show(HWND hParent,
                                            const std::wstring& initialUrl)
{
    EnsureBrushes();
    CRealDownloaderDialog dlg(hParent, initialUrl);
    dlg.CreateDialogWindow();
    // CreateDialogWindow runs its own message loop (modal)
}

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------
CRealDownloaderDialog::CRealDownloaderDialog(HWND hParent,
                                             const std::wstring& url)
    : m_hwnd(nullptr)
    , m_hParent(hParent)
    , m_initialUrl(url)
    , m_hUrlEdit(nullptr), m_hFormatCombo(nullptr), m_hOutEdit(nullptr)
    , m_hBrowseBtn(nullptr), m_hDownloadBtn(nullptr), m_hCancelBtn(nullptr)
    , m_hProgress(nullptr), m_hStatusLabel(nullptr)
    , m_cancelRequested(false)
    , m_hDownloadThread(nullptr)
    , m_hFFmpegProcess(nullptr)
{}

CRealDownloaderDialog::~CRealDownloaderDialog() {
    if (m_hDownloadThread) {
        CloseHandle(m_hDownloadThread);
        m_hDownloadThread = nullptr;
    }
    if (m_hFFmpegProcess) {
        CloseHandle(m_hFFmpegProcess);
        m_hFFmpegProcess = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Find bundled ffmpeg.exe
// ---------------------------------------------------------------------------
/*static*/ std::wstring CRealDownloaderDialog::FindFFmpegExe() {
    // 1) Relative to the executable
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dir(exePath);
    auto sep = dir.rfind(L'\\');
    if (sep != std::wstring::npos) dir = dir.substr(0, sep);

    std::vector<std::wstring> candidates = {
        dir + L"\\ffmpeg\\bin\\ffmpeg.exe",
        dir + L"\\ffmpeg.exe",
        dir + L"\\deps\\ffmpeg\\bin\\ffmpeg.exe",
        L"C:\\StarPlayer\\deps\\ffmpeg\\bin\\ffmpeg.exe",
        L"C:\\ffmpeg\\bin\\ffmpeg.exe",
    };
    for (auto& c : candidates) {
        if (GetFileAttributesW(c.c_str()) != INVALID_FILE_ATTRIBUTES)
            return c;
    }
    return L"ffmpeg"; // hope it's on PATH
}

// ---------------------------------------------------------------------------
// Build ffmpeg command-line arguments
// ---------------------------------------------------------------------------
std::wstring CRealDownloaderDialog::BuildFFmpegArgs(const std::wstring& url,
                                                    const std::wstring& outPath,
                                                    const std::wstring& fmt) const
{
    // Audio-only formats
    bool audioOnly = (fmt == L"mp3" || fmt == L"aac" || fmt == L"flac" || fmt == L"wav");

    std::wstring args;
    args += L" -y";                         // overwrite without asking
    args += L" -reconnect 1";               // reconnect on drop
    args += L" -reconnect_streamed 1";
    args += L" -reconnect_delay_max 5";
    args += L" -i \"" + url + L"\"";

    if (audioOnly) {
        args += L" -vn";                    // no video
        if (fmt == L"mp3")  args += L" -acodec libmp3lame -q:a 2";
        else if (fmt == L"aac")  args += L" -acodec aac -b:a 192k";
        else if (fmt == L"flac") args += L" -acodec flac";
        else if (fmt == L"wav")  args += L" -acodec pcm_s16le";
    } else {
        // Video container — stream copy when possible, fall back to fast encode
        args += L" -c copy";
        if (fmt == L"mp4")  args += L" -movflags +faststart";
    }

    args += L" \"" + outPath + L"\"";
    return args;
}

// ---------------------------------------------------------------------------
// Dialog window creation & message loop
// ---------------------------------------------------------------------------
void CRealDownloaderDialog::CreateDialogWindow() {
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSEXW wc = {};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = CRealDownloaderDialog::WndProc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = g_hBgBrush;
        wc.lpszClassName = L"StarPlayerRealDownloader";
        RegisterClassExW(&wc);
        classRegistered = true;
    }

    const int DW = 560, DH = 420;
    int sx = GetSystemMetrics(SM_CXSCREEN);
    int sy = GetSystemMetrics(SM_CYSCREEN);
    int x  = (sx - DW) / 2;
    int y  = (sy - DH) / 2;

    m_hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_APPWINDOW,
        L"StarPlayerRealDownloader",
        L"Download Web Video / Audio  –  StarPlayer RealDownloader",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        x, y, DW, DH,
        m_hParent, nullptr, GetModuleHandleW(nullptr), this);

    if (!m_hwnd) return;

    ShowWindow(m_hwnd, SW_SHOW);
    UpdateWindow(m_hwnd);

    // If parent exists, disable it (modal behavior)
    if (m_hParent) EnableWindow(m_hParent, FALSE);

    // Modal message loop
    MSG msg = {};
    while (IsWindow(m_hwnd)) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) break;
        if (!IsDialogMessageW(m_hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (m_hParent) {
        EnableWindow(m_hParent, TRUE);
        SetForegroundWindow(m_hParent);
    }
}

// ---------------------------------------------------------------------------
// Control creation
// ---------------------------------------------------------------------------
void CRealDownloaderDialog::CreateControls() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);

    // Dark-themed font
    HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    auto MkLabel = [&](const wchar_t* txt, int x, int y, int w, int h) -> HWND {
        HWND hw = CreateWindowExW(0, L"STATIC", txt,
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            x, y, w, h, m_hwnd, nullptr, hInst, nullptr);
        SendMessageW(hw, WM_SETFONT, (WPARAM)hFont, TRUE);
        return hw;
    };
    auto MkEdit = [&](int id, int x, int y, int w, int h, DWORD extra = 0) -> HWND {
        HWND hw = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extra,
            x, y, w, h, m_hwnd, (HMENU)(UINT_PTR)id, hInst, nullptr);
        SendMessageW(hw, WM_SETFONT, (WPARAM)hFont, TRUE);
        return hw;
    };
    auto MkBtn = [&](const wchar_t* txt, int id, int x, int y, int w, int h) -> HWND {
        HWND hw = CreateWindowExW(0, L"BUTTON", txt,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | BS_FLAT,
            x, y, w, h, m_hwnd, (HMENU)(UINT_PTR)id, hInst, nullptr);
        SendMessageW(hw, WM_SETFONT, (WPARAM)hFont, TRUE);
        return hw;
    };

    const int M  = 18;  // margin
    const int LH = 22;  // label height
    const int EH = 26;  // edit height
    const int BH = 30;  // button height

    // --- Header banner ---
    MkLabel(L"⬇  RealDownloader  —  Download streaming video & audio via FFmpeg",
            M, 12, 520, LH);
    MkLabel(L"Supports: HTTP MP4/MKV, HLS (.m3u8), DASH, RTSP, RTMP and more.",
            M, 34, 520, LH);

    // Separator line is drawn in WM_PAINT

    // --- URL row ---
    MkLabel(L"Stream URL:", M, 72, 100, LH);
    m_hUrlEdit = MkEdit(IDC_URL_EDIT, M, 90, 518, EH);
    if (!m_initialUrl.empty())
        SetWindowTextW(m_hUrlEdit, m_initialUrl.c_str());

    // --- Format row ---
    MkLabel(L"Output format:", M, 130, 100, LH);
    m_hFormatCombo = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
        M, 148, 200, 200, m_hwnd,
        (HMENU)(UINT_PTR)IDC_FMT_COMBO, hInst, nullptr);
    SendMessageW(m_hFormatCombo, WM_SETFONT, (WPARAM)hFont, TRUE);
    PopulateFormatCombo();

    // Paste from clipboard hint
    MkLabel(L"(Ctrl+Shift+D auto-fills clipboard URL)", 230, 132, 310, LH);

    // --- Output path row ---
    MkLabel(L"Save to file:", M, 190, 100, LH);
    m_hOutEdit = MkEdit(IDC_OUT_EDIT, M, 208, 430, EH);
    m_hBrowseBtn = MkBtn(L"Browse…", IDC_BROWSE_BTN, 458, 207, 80, EH);

    // --- Buttons ---
    m_hDownloadBtn = MkBtn(L"⬇  Download", IDC_DOWNLOAD_BTN, M,      260, 140, BH);
    m_hCancelBtn   = MkBtn(L"✕  Close",    IDC_CANCEL_BTN,   170,    260, 100, BH);
    MkLabel(L"Tip: leave 'Save to' blank to be prompted automatically.",
            M, 296, 520, LH);

    // --- Progress area ---
    m_hProgress = CreateWindowExW(WS_EX_CLIENTEDGE, PROGRESS_CLASSW, nullptr,
        WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
        M, 330, 518, 20, m_hwnd,
        (HMENU)(UINT_PTR)IDC_PROGRESS_BAR, hInst, nullptr);
    SendMessageW(m_hProgress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    SendMessageW(m_hProgress, PBM_SETPOS, 0, 0);

    m_hStatusLabel = MkLabel(L"Ready.  Enter a URL and click Download.", M, 358, 518, LH * 2);

    // focus URL box
    SetFocus(m_hUrlEdit);
}

void CRealDownloaderDialog::PopulateFormatCombo() {
    struct { const wchar_t* label; const wchar_t* val; } fmts[] = {
        { L"MP4  – H.264/AAC video (recommended)",     L"mp4"  },
        { L"MKV  – Matroska container (lossless copy)", L"mkv"  },
        { L"WebM – VP8/Vorbis (web compatible)",        L"webm" },
        { L"MP3  – Audio only (MPEG Layer 3)",          L"mp3"  },
        { L"AAC  – Audio only (Advanced Audio Coding)", L"aac"  },
        { L"FLAC – Audio only (lossless)",              L"flac" },
        { L"WAV  – Audio only (uncompressed PCM)",      L"wav"  },
    };
    for (auto& f : fmts) {
        int idx = (int)SendMessageW(m_hFormatCombo, CB_ADDSTRING, 0, (LPARAM)f.label);
        // store format extension as item data via a small heap string
        wchar_t* pv = new wchar_t[8];
        lstrcpyW(pv, f.val);
        SendMessageW(m_hFormatCombo, CB_SETITEMDATA, idx, (LPARAM)pv);
    }
    SendMessageW(m_hFormatCombo, CB_SETCURSEL, 0, 0); // default: MP4
}

std::wstring CRealDownloaderDialog::GetSelectedFormat() const {
    int sel = (int)SendMessageW(m_hFormatCombo, CB_GETCURSEL, 0, 0);
    if (sel < 0) return L"mp4";
    wchar_t* pv = (wchar_t*)SendMessageW(m_hFormatCombo, CB_GETITEMDATA, sel, 0);
    if (!pv || pv == (wchar_t*)CB_ERR) return L"mp4";
    return std::wstring(pv);
}

// ---------------------------------------------------------------------------
// UI helpers
// ---------------------------------------------------------------------------
void CRealDownloaderDialog::SetStatus(const std::wstring& text) {
    if (m_hStatusLabel)
        SetWindowTextW(m_hStatusLabel, text.c_str());
}

void CRealDownloaderDialog::SetProgress(int pct) {
    if (!m_hProgress) return;
    if (pct < 0) {
        // Marquee mode
        LONG_PTR style = GetWindowLongPtrW(m_hProgress, GWL_STYLE);
        if (!(style & PBS_MARQUEE)) {
            SetWindowLongPtrW(m_hProgress, GWL_STYLE, style | PBS_MARQUEE);
            SendMessageW(m_hProgress, PBM_SETMARQUEE, TRUE, 50);
        }
    } else {
        LONG_PTR style = GetWindowLongPtrW(m_hProgress, GWL_STYLE);
        if (style & PBS_MARQUEE) {
            SetWindowLongPtrW(m_hProgress, GWL_STYLE, style & ~PBS_MARQUEE);
            SendMessageW(m_hProgress, PBM_SETMARQUEE, FALSE, 0);
        }
        SendMessageW(m_hProgress, PBM_SETPOS, pct, 0);
    }
}

// ---------------------------------------------------------------------------
// Browse for output file
// ---------------------------------------------------------------------------
void CRealDownloaderDialog::BrowseOutputFile() {
    std::wstring fmt = GetSelectedFormat();
    std::wstring filter =
        L"MP4 Video (*.mp4)\0*.mp4\0"
        L"Matroska (*.mkv)\0*.mkv\0"
        L"WebM (*.webm)\0*.webm\0"
        L"MP3 Audio (*.mp3)\0*.mp3\0"
        L"AAC Audio (*.aac)\0*.aac\0"
        L"FLAC Audio (*.flac)\0*.flac\0"
        L"WAV Audio (*.wav)\0*.wav\0"
        L"All Files (*.*)\0*.*\0\0";

    // Default extension based on combo selection
    const wchar_t* defExt = fmt.c_str();

    wchar_t outBuf[MAX_PATH] = L"downloaded_video";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = m_hwnd;
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile   = outBuf;
    ofn.nMaxFile    = MAX_PATH;
    ofn.lpstrDefExt = defExt;
    ofn.Flags       = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle  = L"Save downloaded media as…";

    // Pick default filter index based on format
    const wchar_t* fmts[] = { L"mp4", L"mkv", L"webm", L"mp3", L"aac", L"flac", L"wav" };
    for (int i = 0; i < 7; i++)
        if (fmt == fmts[i]) { ofn.nFilterIndex = i + 1; break; }

    if (GetSaveFileNameW(&ofn))
        SetWindowTextW(m_hOutEdit, outBuf);
}

// ---------------------------------------------------------------------------
// Download button handler — validates then spawns worker thread
// ---------------------------------------------------------------------------
void CRealDownloaderDialog::OnDownloadClicked() {
    // If already downloading, act as "Stop"
    if (m_hDownloadThread) {
        CancelDownload();
        return;
    }

    std::wstring url = GetCtrlText(m_hUrlEdit);
    if (url.empty()) {
        MessageBoxW(m_hwnd,
            L"Please enter a stream URL.\n\n"
            L"Examples:\n"
            L"  https://example.com/video.mp4\n"
            L"  https://example.com/hls/stream.m3u8\n"
            L"  rtsp://camera.local/live\n"
            L"  rtmp://stream.server/live/key",
            L"No URL", MB_ICONWARNING);
        return;
    }

    // Strip surrounding quotes if user pasted them
    if (!url.empty() && url.front() == L'"') url = url.substr(1);
    if (!url.empty() && url.back()  == L'"') url.pop_back();

    std::wstring outPath = GetCtrlText(m_hOutEdit);
    std::wstring fmt     = GetSelectedFormat();

    // If no output path given, prompt now
    if (outPath.empty()) {
        BrowseOutputFile();
        outPath = GetCtrlText(m_hOutEdit);
        if (outPath.empty()) return; // user cancelled browse
    }

    // Ensure correct extension
    auto dot = outPath.rfind(L'.');
    if (dot == std::wstring::npos || outPath.substr(dot + 1) != fmt)
        outPath += L"." + fmt;

    // Update button to "Stop"
    SetWindowTextW(m_hDownloadBtn, L"■  Stop Download");
    EnableWindow(m_hBrowseBtn, FALSE);
    SetProgress(-1); // marquee while probing
    SetStatus(L"Connecting to stream and probing metadata…");

    m_cancelRequested = false;
    m_outputPath = outPath;

    // Allocate params on heap (thread frees it)
    DownloadParams* p = new DownloadParams;
    p->self       = this;
    p->url        = url;
    p->outputPath = outPath;
    p->format     = fmt;

    m_hDownloadThread = CreateThread(nullptr, 0, DownloadThread, p, 0, nullptr);
    if (!m_hDownloadThread) {
        delete p;
        SetWindowTextW(m_hDownloadBtn, L"⬇  Download");
        EnableWindow(m_hBrowseBtn, TRUE);
        SetStatus(L"Error: could not start download thread.");
        SetProgress(0);
    }
}

void CRealDownloaderDialog::CancelDownload() {
    m_cancelRequested = true;
    if (m_hFFmpegProcess) {
        TerminateProcess(m_hFFmpegProcess, 1);
    }
}

// ---------------------------------------------------------------------------
// Worker thread — runs ffmpeg and reads stderr for progress
// ---------------------------------------------------------------------------
/*static*/ DWORD WINAPI CRealDownloaderDialog::DownloadThread(LPVOID lpParam) {
    DownloadParams* p = reinterpret_cast<DownloadParams*>(lpParam);
    CRealDownloaderDialog* self = p->self;
    self->RunDownload(*p);
    delete p;
    return 0;
}

void CRealDownloaderDialog::RunDownload(const DownloadParams& p) {
    std::wstring ffmpeg = FindFFmpegExe();
    std::wstring args   = ffmpeg + BuildFFmpegArgs(p.url, p.outputPath, p.format);

    // ---- Set up anonymous pipe for stderr ----
    HANDLE hReadPipe  = nullptr;
    HANDLE hWritePipe = nullptr;
    SECURITY_ATTRIBUTES sa = {};
    sa.nLength              = sizeof(sa);
    sa.bInheritHandle       = TRUE;
    if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0)) {
        PostMessageW(m_hwnd, WM_DOWNLOAD_ERROR, 0, (LPARAM)
            new std::wstring(L"CreatePipe failed."));
        return;
    }
    // Don't inherit the read end in the child
    SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

    // ---- Launch ffmpeg ----
    STARTUPINFOW si = {};
    si.cb          = sizeof(si);
    si.dwFlags     = STARTF_USESTDHANDLES;
    si.hStdInput   = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput  = hWritePipe;
    si.hStdError   = hWritePipe;  // ffmpeg progress goes to stderr

    PROCESS_INFORMATION pi = {};
    std::wstring cmdLine = args; // CreateProcess may modify the buffer
    // Buffer must be writable
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    BOOL ok = CreateProcessW(
        nullptr,        // module in cmdLine
        cmdBuf.data(),
        nullptr, nullptr,
        TRUE,           // inherit handles
        CREATE_NO_WINDOW,
        nullptr, nullptr,
        &si, &pi);

    CloseHandle(hWritePipe); // we don't need the write end
    hWritePipe = nullptr;

    if (!ok) {
        CloseHandle(hReadPipe);
        DWORD err = GetLastError();
        wchar_t msg[256];
        swprintf_s(msg, 256,
            L"Failed to launch ffmpeg.\nError code: %lu\nPath tried: %s",
            err, ffmpeg.c_str());
        PostMessageW(m_hwnd, WM_DOWNLOAD_ERROR, 0,
            (LPARAM)(new std::wstring(msg)));
        return;
    }

    // Store process handle for cancel
    m_hFFmpegProcess = pi.hProcess;

    // ---- Read stderr line by line ----
    double totalDuration = 0.0;
    std::string lineBuf;
    char chBuf[4096];
    DWORD bytesRead = 0;

    while (ReadFile(hReadPipe, chBuf, sizeof(chBuf) - 1, &bytesRead, nullptr)
           && bytesRead > 0)
    {
        if (m_cancelRequested) break;

        chBuf[bytesRead] = '\0';
        lineBuf += chBuf;

        // Process complete lines
        size_t pos = 0;
        while (true) {
            size_t nl = lineBuf.find('\n', pos);
            size_t cr = lineBuf.find('\r', pos);
            size_t end = std::min(nl, cr);
            if (end == std::string::npos) {
                lineBuf = lineBuf.substr(pos);
                break;
            }
            std::string line = lineBuf.substr(pos, end - pos);
            pos = end + 1;

            // Parse Duration on first occurrence
            if (totalDuration <= 0.0)
                totalDuration = ParseDurationFromStderr(line);

            // Parse progress
            int pct = 0;
            if (ParseProgressFromStderr(line, pct, totalDuration)) {
                // Build status string from the raw line
                std::wstring statusLine = Widen(line);
                // Trim long lines
                if (statusLine.size() > 80) statusLine = statusLine.substr(0, 80);

                // Send progress to UI thread
                // wParam = pct (0-100 or -1), lParam = heap std::wstring*
                std::wstring* pStatus = new std::wstring(statusLine);
                PostMessageW(m_hwnd, WM_DOWNLOAD_PROGRESS,
                    (WPARAM)(pct < 0 ? (WPARAM)(-1) : (WPARAM)pct),
                    (LPARAM)pStatus);
            }
        }
    }

    CloseHandle(hReadPipe);

    // Wait for ffmpeg to exit
    DWORD exitCode = 1;
    if (pi.hProcess) {
        WaitForSingleObject(pi.hProcess, 10000);
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        m_hFFmpegProcess = nullptr;
    }

    if (m_cancelRequested) {
        PostMessageW(m_hwnd, WM_DOWNLOAD_ERROR, 1,
            (LPARAM)(new std::wstring(L"Download cancelled by user.")));
    } else if (exitCode == 0) {
        PostMessageW(m_hwnd, WM_DOWNLOAD_COMPLETE, 0, 0);
    } else {
        wchar_t msg[256];
        swprintf_s(msg, 256,
            L"ffmpeg exited with code %lu.\n"
            L"The URL may be unsupported, or the stream may require authentication.\n"
            L"Direct HTTP/HLS/RTSP/RTMP streams are supported. YouTube requires yt-dlp.",
            exitCode);
        PostMessageW(m_hwnd, WM_DOWNLOAD_ERROR, 0,
            (LPARAM)(new std::wstring(msg)));
    }

    // Thread handle clean-up in main thread (WM_DOWNLOAD_COMPLETE / ERROR handlers)
}

// ---------------------------------------------------------------------------
// Win32 WndProc
// ---------------------------------------------------------------------------
/*static*/ LRESULT CALLBACK CRealDownloaderDialog::WndProc(HWND hwnd, UINT uMsg,
                                                           WPARAM wParam, LPARAM lParam)
{
    CRealDownloaderDialog* self = nullptr;
    if (uMsg == WM_NCCREATE) {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<CRealDownloaderDialog*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<CRealDownloaderDialog*>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(uMsg, wParam, lParam);
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

LRESULT CRealDownloaderDialog::HandleMessage(UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {

    case WM_CREATE:
        CreateControls();
        return 0;

    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        SetBkColor(hdc,   CLR_BG);
        SetTextColor(hdc, CLR_TEXT);
        return (LRESULT)g_hBgBrush;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = (HDC)wParam;
        SetBkColor(hdc,   CLR_SURFACE);
        SetTextColor(hdc, CLR_TEXT);
        return (LRESULT)g_hSurfBrush;
    }
    case WM_CTLCOLORBTN:
        return (LRESULT)g_hBtnBrush;

    case WM_CTLCOLORLISTBOX: {
        HDC hdc = (HDC)wParam;
        SetBkColor(hdc,   CLR_SURFACE);
        SetTextColor(hdc, CLR_TEXT);
        return (LRESULT)g_hSurfBrush;
    }

    case WM_ERASEBKGND: {
        RECT rc; GetClientRect(m_hwnd, &rc);
        FillRect((HDC)wParam, &rc, g_hBgBrush);
        return 1;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(m_hwnd, &ps);
        // Header separator line
        HPEN hPen = CreatePen(PS_SOLID, 1, CLR_BORDER);
        HPEN hOld = (HPEN)SelectObject(hdc, hPen);
        MoveToEx(hdc, 18, 58, nullptr);
        LineTo(hdc, 540, 58);
        SelectObject(hdc, hOld);
        DeleteObject(hPen);
        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        switch (id) {
        case IDC_DOWNLOAD_BTN:
            OnDownloadClicked();
            return 0;
        case IDC_CANCEL_BTN:
            if (m_hDownloadThread) {
                int r = MessageBoxW(m_hwnd,
                    L"A download is in progress.  Cancel it and close?",
                    L"Confirm Close", MB_YESNO | MB_ICONQUESTION);
                if (r != IDYES) return 0;
                CancelDownload();
                // Wait briefly then destroy
                Sleep(300);
            }
            DestroyWindow(m_hwnd);
            return 0;
        case IDC_BROWSE_BTN:
            BrowseOutputFile();
            return 0;
        case IDCANCEL: // Esc via IsDialogMessageW
            if (m_hDownloadThread) {
                int r = MessageBoxW(m_hwnd,
                    L"A download is in progress.  Cancel it and close?",
                    L"Confirm Close", MB_YESNO | MB_ICONQUESTION);
                if (r != IDYES) return 0;
                CancelDownload();
                Sleep(300);
            }
            DestroyWindow(m_hwnd);
            return 0;
        }
        break;
    }

    // ---- Messages from download worker thread ----
    case WM_DOWNLOAD_PROGRESS: {
        int pct = (int)(UINT)wParam;
        std::wstring* pStatus = reinterpret_cast<std::wstring*>(lParam);
        SetProgress(pct);
        if (pStatus) {
            SetStatus(*pStatus);
            delete pStatus;
        }
        return 0;
    }
    case WM_DOWNLOAD_COMPLETE: {
        // Reset UI
        SetProgress(100);
        SetStatus(L"✔  Download complete!");
        SetWindowTextW(m_hDownloadBtn, L"⬇  Download");
        EnableWindow(m_hBrowseBtn, TRUE);
        if (m_hDownloadThread) {
            CloseHandle(m_hDownloadThread);
            m_hDownloadThread = nullptr;
        }
        // Offer to open the file
        std::wstring msg = L"Download finished!\n\nSaved to:\n" + m_outputPath +
                           L"\n\nOpen file now?";
        if (MessageBoxW(m_hwnd, msg.c_str(),
                        L"Download Complete", MB_YESNO | MB_ICONINFORMATION) == IDYES) {
            ShellExecuteW(nullptr, L"open", m_outputPath.c_str(),
                          nullptr, nullptr, SW_SHOWNORMAL);
        }
        return 0;
    }
    case WM_DOWNLOAD_ERROR: {
        bool cancelled = (wParam == 1);
        std::wstring* pMsg = reinterpret_cast<std::wstring*>(lParam);
        std::wstring errText = pMsg ? *pMsg : L"Unknown error.";
        delete pMsg;

        SetProgress(0);
        SetStatus(errText);
        SetWindowTextW(m_hDownloadBtn, L"⬇  Download");
        EnableWindow(m_hBrowseBtn, TRUE);
        if (m_hDownloadThread) {
            CloseHandle(m_hDownloadThread);
            m_hDownloadThread = nullptr;
        }
        if (!cancelled) {
            MessageBoxW(m_hwnd, errText.c_str(),
                        L"Download Error", MB_ICONERROR);
        }
        return 0;
    }

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            SendMessageW(m_hwnd, WM_COMMAND, IDC_CANCEL_BTN, 0);
            return 0;
        }
        break;

    case WM_CLOSE:
        SendMessageW(m_hwnd, WM_COMMAND, IDC_CANCEL_BTN, 0);
        return 0;

    case WM_DESTROY:
        m_hwnd = nullptr;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(m_hwnd, uMsg, wParam, lParam);
}
