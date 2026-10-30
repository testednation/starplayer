// VideoRecorder.cpp  –  background ffmpeg capture of the current source
// One recording at a time. Stopped gracefully via 'q' on ffmpeg's stdin
// (finalizes the MP4/MKV container); terminated after a 5 s timeout.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <mutex>
#include "VideoRecorder.h"
#include "RealDownloaderDialog.h"

struct CVideoRecorder::RecordState {
    std::mutex lock;
    HANDLE hProcess = nullptr;
    HANDLE hThread = nullptr;
    HANDLE hStdinWrite = nullptr;   // write end of ffmpeg's stdin ('q' = graceful stop)
    std::wstring outputPath;
    std::wstring sourcePath;
    HWND hNotify = nullptr;
    volatile bool stopRequested = false;
    volatile bool isScreen = false;
};

CVideoRecorder::RecordState* CVideoRecorder::s_state = nullptr;

/*static*/ bool CVideoRecorder::IsRecording() {
    if (!s_state) return false;
    std::lock_guard<std::mutex> lock(s_state->lock);
    return s_state->hProcess != nullptr && !s_state->stopRequested;
}

/*static*/ const std::wstring& CVideoRecorder::GetRecordingPath() {
    static const std::wstring empty;
    if (!s_state) return empty;
    std::lock_guard<std::mutex> lock(s_state->lock);
    return s_state->outputPath;
}

/*static*/ bool CVideoRecorder::IsScreenCapture() {
    if (!s_state) return false;
    std::lock_guard<std::mutex> lock(s_state->lock);
    return s_state->hProcess != nullptr && s_state->isScreen;
}

namespace {

struct ThreadCtx {
    CVideoRecorder::RecordState* state;
};

// Waits for ffmpeg to exit, then reports completion to the owner window
DWORD WINAPI RecorderThread(LPVOID lp) {
    ThreadCtx* tc = (ThreadCtx*)lp;
    CVideoRecorder::RecordState* st = tc->state;
    delete tc;

    if (st->hProcess) {
        // Give ffmpeg up to 5 s to finalize the container after 'q';
        // fall back to termination if it hangs.
        DWORD wait = WaitForSingleObject(st->hProcess, 5000);
        if (wait == WAIT_TIMEOUT) TerminateProcess(st->hProcess, 0);
        WaitForSingleObject(st->hProcess, 3000);
        CloseHandle(st->hProcess);
        st->hProcess = nullptr;
        if (st->hStdinWrite) {
            CloseHandle(st->hStdinWrite);
            st->hStdinWrite = nullptr;
        }
        bool cancelled = st->stopRequested;
        std::wstring path = st->outputPath;
        HWND hNotify = st->hNotify;
        {
            std::lock_guard<std::mutex> lock(st->lock);
            HANDLE hThread = st->hThread;
            st->hThread = nullptr;
            if (hThread) CloseHandle(hThread);
        }
        if (hNotify && IsWindow(hNotify)) {
            // wParam: 1 = user stopped, 0 = source ended; lParam: heap wstring*
            PostMessageW(hNotify, WM_APP + 310, cancelled ? 1 : 0,
                         (LPARAM)(new std::wstring(path)));
        }
    }
    return 0;
}

} // namespace

/*static*/ bool CVideoRecorder::Start(HWND hNotifyWnd,
                                      const std::wstring& sourcePathOrUrl,
                                      double startOffsetSec,
                                      std::wstring& outRecordPath,
                                      std::wstring& outError)
{
    if (sourcePathOrUrl.empty()) {
        outError = L"No media is currently playing.";
        return false;
    }
    Stop(); // safety: one recording at a time

    bool isUrl = (wcsncmp(sourcePathOrUrl.c_str(), L"http://", 7) == 0 ||
                  wcsncmp(sourcePathOrUrl.c_str(), L"https://", 8) == 0 ||
                  wcsncmp(sourcePathOrUrl.c_str(), L"rtsp://", 7) == 0 ||
                  wcsncmp(sourcePathOrUrl.c_str(), L"rtmp://", 7) == 0 ||
                  wcsncmp(sourcePathOrUrl.c_str(), L"mms://", 6) == 0);

    std::wstring outPath;
    if (!isUrl) {
        std::wstring src = sourcePathOrUrl;
        size_t dot = src.rfind(L'.');
        std::wstring base = (dot != std::wstring::npos) ? src.substr(0, dot) : src;
        wchar_t pos[32];
        swprintf_s(pos, L"_rec_%ds", (int)startOffsetSec);
        outPath = base + pos + L".mp4";
    } else {
        wchar_t docPath[MAX_PATH] = {};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_MYVIDEO, nullptr, 0, docPath)))
            GetTempPathW(MAX_PATH, docPath);
        SYSTEMTIME stime;
        GetLocalTime(&stime);
        wchar_t stamp[64];
        swprintf_s(stamp, L"record_%04d%02d%02d_%02d%02d%02d.mp4",
                   stime.wYear, stime.wMonth, stime.wDay,
                   stime.wHour, stime.wMinute, stime.wSecond);
        std::wstring folder = std::wstring(docPath) + L"\\StarPlayer";
        CreateDirectoryW(folder.c_str(), nullptr);
        outPath = folder + L"\\" + stamp;
    }

    std::wstring ffmpeg = CRealDownloaderDialog::FindFFmpegExe();
    std::wstring args = L" -y";
    if (!isUrl && startOffsetSec > 0.5) {
        wchar_t ss[32];
        swprintf_s(ss, L" -ss %.2f", startOffsetSec);
        args += ss;
    }
    args += L" -i \"" + sourcePathOrUrl + L"\"";
    args += L" -c copy";
    args += L" -movflags +faststart";
    args += L" \"" + outPath + L"\"";

    // stdin pipe lets us ask ffmpeg to finish gracefully ('q')
    SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE hStdinRead = nullptr, hStdinWrite = nullptr;
    if (!CreatePipe(&hStdinRead, &hStdinWrite, &sa, 0)) {
        outError = L"Could not create stdin pipe for ffmpeg.";
        return false;
    }
    SetHandleInformation(hStdinWrite, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE,
                              &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput  = hStdinRead;
    si.hStdOutput = hNul;
    si.hStdError  = hNul;

    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> cmdBuf(ffmpeg.begin(), ffmpeg.end());
    cmdBuf.push_back(L' ');
    cmdBuf.insert(cmdBuf.end(), args.begin(), args.end());
    cmdBuf.push_back(L'\0');

    BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);

    CloseHandle(hStdinRead);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

    if (!ok) {
        CloseHandle(hStdinWrite);
        DWORD err = GetLastError();
        wchar_t msg[300];
        swprintf_s(msg, L"Failed to launch ffmpeg (error %lu).\nPath tried: %s",
                   err, ffmpeg.c_str());
        outError = msg;
        return false;
    }

    if (!s_state) s_state = new RecordState();
    std::lock_guard<std::mutex> lock(s_state->lock);
    s_state->hProcess = pi.hProcess;
    s_state->hStdinWrite = hStdinWrite;
    s_state->outputPath = outPath;
    s_state->sourcePath = sourcePathOrUrl;
    s_state->hNotify = hNotifyWnd;
    s_state->stopRequested = false;
    s_state->isScreen = false;

    ThreadCtx* tc = new ThreadCtx{ s_state };
    s_state->hThread = CreateThread(nullptr, 0, RecorderThread, tc, 0, nullptr);
    CloseHandle(pi.hThread);
    outRecordPath = outPath;
    return true;
}

/*static*/ void CVideoRecorder::Stop() {
    if (!s_state) return;
    std::lock_guard<std::mutex> lock(s_state->lock);
    if (s_state->hProcess && !s_state->stopRequested) {
        s_state->stopRequested = true;
        if (s_state->hStdinWrite) {
            DWORD written = 0;
            // 'q' makes ffmpeg flush and finalize the container
            WriteFile(s_state->hStdinWrite, "q\n", 2, &written, nullptr);
        } else {
            TerminateProcess(s_state->hProcess, 0);
        }
    }
}

/*static*/ std::wstring CVideoRecorder::PickScreenEncoder(const std::wstring& ffmpeg) {
    // Probe once per process: prefer libx264, fall back to the universal mpeg4
    static std::wstring cached;
    static bool probed = false;
    if (probed) return cached;
    probed = true;

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE hOutRead = nullptr, hOutWrite = nullptr;
    if (!CreatePipe(&hOutRead, &hOutWrite, &sa, 0)) return L"";
    SetHandleInformation(hOutRead, HANDLE_FLAG_INHERIT, 0);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hOutWrite;
    si.hStdError = hOutWrite;
    si.wShowWindow = SW_HIDE;

    std::wstring cmd = L"\"" + ffmpeg + L"\" -hide_banner -encoders";
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    // ffmpeg writes the encoder list to stdout
    if (CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(hOutWrite);
        std::string list;
        char buf[8192];
        DWORD read = 0;
        while (ReadFile(hOutRead, buf, sizeof(buf) - 1, &read, nullptr) && read > 0) {
            buf[read] = '\0';
            list += buf;
            if (list.size() > 2 * 1024 * 1024) break;
        }
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(hOutRead);
        if (list.find("libx264") != std::string::npos)
            cached = L"libx264";
        else if (list.find(" mpeg4 ") != std::string::npos)
            cached = L"mpeg4";
    } else {
        CloseHandle(hOutWrite);
        CloseHandle(hOutRead);
    }
    return cached;
}

/*static*/ bool CVideoRecorder::StartScreen(HWND hNotifyWnd,
                                            std::wstring& outRecordPath,
                                            std::wstring& outError)
{
    if (IsRecording()) {
        outError = IsScreenCapture()
            ? L"Screen recording is already running."
            : L"A media recording is already running. Stop it first.";
        return false;
    }

    std::wstring ffmpeg = CRealDownloaderDialog::FindFFmpegExe();
    std::wstring encoder = PickScreenEncoder(ffmpeg);
    if (encoder.empty()) {
        outError = L"No usable video encoder found in the bundled ffmpeg.";
        return false;
    }

    wchar_t docPath[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_MYVIDEO, nullptr, 0, docPath)))
        GetTempPathW(MAX_PATH, docPath);
    SYSTEMTIME stime;
    GetLocalTime(&stime);
    wchar_t stamp[64];
    swprintf_s(stamp, L"screen_%04d%02d%02d_%02d%02d%02d.mp4",
               stime.wYear, stime.wMonth, stime.wDay,
               stime.wHour, stime.wMinute, stime.wSecond);
    std::wstring folder = std::wstring(docPath) + L"\\StarPlayer";
    CreateDirectoryW(folder.c_str(), nullptr);
    std::wstring outPath = folder + L"\\" + stamp;

    std::wstring args = L" -y"
                        L" -f gdigrab -framerate 30 -i desktop"
                        L" -c:v " + encoder;
    if (encoder == L"libx264")
        args += L" -preset ultrafast -crf 23";
    else
        args += L" -q:v 5";
    args += L" -pix_fmt yuv420p -movflags +faststart";
    args += L" \"" + outPath + L"\"";

    // stdin pipe for graceful 'q' stop (same as media recording)
    SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE hStdinRead = nullptr, hStdinWrite = nullptr;
    if (!CreatePipe(&hStdinRead, &hStdinWrite, &sa, 0)) {
        outError = L"Could not create stdin pipe for ffmpeg.";
        return false;
    }
    SetHandleInformation(hStdinWrite, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE,
                              &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput  = hStdinRead;
    si.hStdOutput = hNul;
    si.hStdError  = hNul;

    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> cmdBuf(ffmpeg.begin(), ffmpeg.end());
    cmdBuf.push_back(L' ');
    cmdBuf.insert(cmdBuf.end(), args.begin(), args.end());
    cmdBuf.push_back(L'\0');

    BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);

    CloseHandle(hStdinRead);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

    if (!ok) {
        CloseHandle(hStdinWrite);
        DWORD err = GetLastError();
        wchar_t msg[300];
        swprintf_s(msg, L"Failed to launch ffmpeg for screen capture (error %lu).", err);
        outError = msg;
        return false;
    }

    if (!s_state) s_state = new RecordState();
    std::lock_guard<std::mutex> lock(s_state->lock);
    s_state->hProcess = pi.hProcess;
    s_state->hStdinWrite = hStdinWrite;
    s_state->outputPath = outPath;
    s_state->sourcePath = L"<desktop>";
    s_state->hNotify = hNotifyWnd;
    s_state->stopRequested = false;
    s_state->isScreen = true;

    ThreadCtx* tc = new ThreadCtx{ s_state };
    s_state->hThread = CreateThread(nullptr, 0, RecorderThread, tc, 0, nullptr);
    CloseHandle(pi.hThread);
    outRecordPath = outPath;
    return true;
}
