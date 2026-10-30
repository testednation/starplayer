#pragma once
// RealDownloaderDialog.h  –  StarPlayer "RealDownloader" feature
// Port of RealPlayer's web video / audio download functionality.
// Uses bundled ffmpeg.exe as the download/mux backend (no yt-dlp dependency).
// Supports: direct HTTP MP4/MKV/WebM, HLS (.m3u8), DASH, RTSP, RTMP streams.
// Compatible with both MSVC x64 (Win10/11) and MinGW32 (Windows XP SP3).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

class CRealDownloaderDialog {
public:
    // Show the modal download dialog.
    // hParent      – owner window handle
    // initialUrl   – URL pre-filled in the text box (e.g. from clipboard)
    static void Show(HWND hParent, const std::wstring& initialUrl = L"");

    // Locate the bundled ffmpeg.exe (shared with the VideoRecorder feature)
    static std::wstring FindFFmpegExe();

private:
    // ---- dialog state ----
    HWND        m_hwnd;         // dialog window handle
    HWND        m_hParent;
    std::wstring m_initialUrl;

    // controls
    HWND m_hUrlEdit;            // URL input
    HWND m_hFormatCombo;        // output format dropdown
    HWND m_hOutEdit;            // output file path
    HWND m_hBrowseBtn;          // browse button
    HWND m_hDownloadBtn;        // Download button
    HWND m_hCancelBtn;          // Cancel / Close button
    HWND m_hProgress;           // progress bar
    HWND m_hStatusLabel;        // status text

    // download state
    volatile bool   m_cancelRequested;
    HANDLE          m_hDownloadThread;
    HANDLE          m_hFFmpegProcess; // handle to the running ffmpeg.exe
    std::wstring    m_outputPath;

    // ---- construction ----
    CRealDownloaderDialog(HWND hParent, const std::wstring& url);
    ~CRealDownloaderDialog();

    // ---- Win32 dialog plumbing ----
    void CreateDialogWindow();
    void CreateControls();
    void PopulateFormatCombo();
    void SetStatus(const std::wstring& text);
    void SetProgress(int pct);           // 0-100, or -1 for marquee

    // ---- download logic ----
    void OnDownloadClicked();
    void BrowseOutputFile();
    void CancelDownload();

    // Worker thread: runs ffmpeg, reads stderr for progress, updates UI
    struct DownloadParams {
        CRealDownloaderDialog* self;
        std::wstring url;
        std::wstring outputPath;
        std::wstring format; // "mp4","mkv","webm","mp3","aac","flac","wav"
    };
    static DWORD WINAPI DownloadThread(LPVOID lpParam);
    void RunDownload(const DownloadParams& p);

    // Helpers
    std::wstring GetSelectedFormat() const;
    std::wstring BuildFFmpegArgs(const std::wstring& url,
                                 const std::wstring& outPath,
                                 const std::wstring& fmt) const;
    static bool ParseProgressFromStderr(const std::string& line, int& outPct,
                                        double totalDurationSec);

    // ---- Win32 message dispatch ----
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT uMsg, WPARAM wParam, LPARAM lParam);

    // Custom message sent from worker thread
    enum { WM_DOWNLOAD_PROGRESS = WM_USER + 200,
           WM_DOWNLOAD_COMPLETE  = WM_USER + 201,
           WM_DOWNLOAD_ERROR     = WM_USER + 202 };
};
