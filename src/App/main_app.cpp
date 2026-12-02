#include "StarPlayerApp.h"
#include "FFmpegDownloader.h"
#include "../SystemCodecs.h"

LONG g_cDllRef = 0;
HMODULE g_hModule = NULL;


int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    timeBeginPeriod(1);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    // Check for registration commands first
    int argCount = 0;
    LPWSTR* pArgs = CommandLineToArgvW(GetCommandLineW(), &argCount);
    if (pArgs) {
        for (int i = 1; i < argCount; i++) {
            if (_wcsicmp(pArgs[i], L"--register") == 0) {
                CStarPlayerApp::RegisterFileAssociations();
                LocalFree(pArgs);
                CoUninitialize();
                return 0;
            } else if (_wcsicmp(pArgs[i], L"--unregister") == 0) {
                CStarPlayerApp::UnregisterFileAssociations();
                LocalFree(pArgs);
                CoUninitialize();
                return 0;
            } else if (_wcsicmp(pArgs[i], L"--download-ffmpeg") == 0) {
                bool ok = FFmpegDownloader::DownloadAndInstallInline(NULL);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--install-codecs") == 0) {
                std::wstring summary;
                bool ok = SystemCodecs::ApplySelection(CODEC_ALL_NATIVE, summary);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsnicmp(pArgs[i], L"--apply-codecs=", 15) == 0) {
                DWORD flags = (DWORD)_wtoi(pArgs[i] + 15);
                std::wstring summary;
                bool ok = SystemCodecs::ApplySelection(flags, summary);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--register-ffmpeg-path") == 0) {
                std::wstring err;
                bool ok = SystemCodecs::RegisterSystemFFmpegPath(SystemCodecs::GetAppDirectory(), err);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--uninstall-codecs") == 0) {
                std::wstring summary;
                SystemCodecs::UninstallAll(summary);
                LocalFree(pArgs);
                CoUninitialize();
                return 0;
            } else if (_wcsicmp(pArgs[i], L"--test-wic") == 0) {
                std::wstring report;
                bool ok = SystemCodecs::TestWicCodecLive(report);
                OutputDebugStringW((report + L"\n").c_str());
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            }
        }
        LocalFree(pArgs);
    }

    // Ensure FFmpeg is available (prompt and download inline if missing)
    FFmpegDownloader::EnsureFFmpegAvailable(NULL);

    CStarPlayerApp app(hInstance);
    if (!app.Create(nCmdShow, 960, 540)) {
        CoUninitialize();
        return 1;
    }
    // Silent ensure registration in HKCU
    CStarPlayerApp::RegisterFileAssociations();

    std::vector<std::wstring> mediaPaths;
    bool enqueueRequested = false;
    double startTime = 0.0;
    float startVol = 1.0f;

    // Parse command line arguments: <filepath>... [/enqueue] [--time <sec>] [--volume <float>]
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            if (_wcsicmp(argv[i], L"--time") == 0 && i + 1 < argc) {
                startTime = _wtof(argv[++i]);
            } else if (_wcsicmp(argv[i], L"--volume") == 0 && i + 1 < argc) {
                startVol = (float)_wtof(argv[++i]);
            } else if (_wcsicmp(argv[i], L"/enqueue") == 0 || _wcsicmp(argv[i], L"--enqueue") == 0) {
                enqueueRequested = true;
            } else if (argv[i][0] != L'-') {
                mediaPaths.push_back(argv[i]);
            }
        }
        LocalFree(argv);
    }

    // /enqueue: hand the files to an already-running StarPlayer and exit
    if (enqueueRequested && !mediaPaths.empty()) {
        HWND hExisting = FindWindowW(L"StarPlayerAppClass", nullptr);
        if (hExisting) {
            // payload: [magic u32][count u32][path\0 path\0 ... path\0]
            size_t bytes = 8;
            for (auto& f : mediaPaths) bytes += (f.size() + 1) * sizeof(wchar_t);
            std::vector<BYTE> payload(bytes, 0);
            UINT magic = 0x53504A45; // 'SPJE'
            UINT count = (UINT)mediaPaths.size();
            memcpy(payload.data(), &magic, 4);
            memcpy(payload.data() + 4, &count, 4);
            BYTE* w = payload.data() + 8;
            for (auto& f : mediaPaths) {
                size_t cb = (f.size() + 1) * sizeof(wchar_t);
                memcpy(w, f.c_str(), cb);
                w += cb;
            }
            COPYDATASTRUCT cds = {};
            cds.dwData = 0x53504A45;
            cds.cbData = (DWORD)payload.size();
            cds.lpData = payload.data();
            SendMessageW(hExisting, WM_COPYDATA, (WPARAM)NULL, (LPARAM)&cds);
            CoUninitialize();
            return 0;
        }
        // No running instance: fall through and start one with the queue
    }

    if (!mediaPaths.empty()) {
        // A bare drive root (e.g. "D:\") means Windows AutoPlay handed us an
        // audio CD — open the CD track list instead of the file engine.
        std::wstring p0 = mediaPaths[0];
        if (p0.size() <= 3 && p0.find(L':') == 1) {
            app.ShowAudioCDDialog();
        } else {
            app.OpenFile(mediaPaths[0], startTime, startVol);
            if (mediaPaths.size() > 1) {
                app.EnqueueFiles(std::vector<std::wstring>(mediaPaths.begin() + 1, mediaPaths.end()));
            }
        }
    }

    app.RunMessageLoop();
    timeEndPeriod(1);
    CoUninitialize();
    return 0;
}
