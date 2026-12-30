#include "StarPlayerApp.h"
#include "FFmpegDownloader.h"
#include "CodecManagerDialog.h"
#include "BatchTranscoderDialog.h"
#include "VideoMergerDialog.h"
#include "../SystemCodecs.h"
#include "../MftPerCodec.h"
#include "../MftHardware.h"
#include "../WicSvgPdf.h"
#include "../Version.h"
#include <algorithm>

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
                { if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); } printf("%ls\n", summary.c_str()); fflush(stdout); }
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsnicmp(pArgs[i], L"--apply-codecs=", 15) == 0) {
                DWORD flags = (DWORD)_wtoi(pArgs[i] + 15);
                std::wstring summary;
                bool ok = SystemCodecs::ApplySelection(flags, summary);
                { if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); } printf("%ls\n", summary.c_str()); fflush(stdout); }
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--register-ffmpeg-path") == 0) {
                std::wstring err;
                bool ok = SystemCodecs::RegisterSystemFFmpegPath(SystemCodecs::GetAppDirectory(), err);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--register-alias") == 0) {
                wchar_t exePath[MAX_PATH] = {};
                GetModuleFileNameW(nullptr, exePath, MAX_PATH);
                std::wstring err;
                bool ok = SystemCodecs::RegisterStarPlayerAlias(exePath, err);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--register-wmplayer") == 0) {
                wchar_t exePath[MAX_PATH] = {};
                GetModuleFileNameW(nullptr, exePath, MAX_PATH);
                std::wstring err;
                bool ok = SystemCodecs::RegisterWmplayerAlias(exePath, err);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--unregister-wmplayer") == 0) {
                SystemCodecs::UnregisterWmplayerAlias();
                LocalFree(pArgs);
                CoUninitialize();
                return 0;
            } else if (_wcsicmp(pArgs[i], L"--register-openwith") == 0) {
                wchar_t exePath[MAX_PATH] = {};
                GetModuleFileNameW(nullptr, exePath, MAX_PATH);
                std::wstring err;
                bool ok = SystemCodecs::RegisterOpenWithMediaPlayer(exePath, err);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--register-namespace") == 0) {
                wchar_t exePath[MAX_PATH] = {};
                GetModuleFileNameW(nullptr, exePath, MAX_PATH);
                std::wstring err;
                bool ok = SystemCodecs::RegisterShellNamespace(SystemCodecs::GetShellExtDllPath(), exePath, err);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--unregister-namespace") == 0) {
                SystemCodecs::UnregisterShellNamespace();
                LocalFree(pArgs);
                CoUninitialize();
                return 0;
            } else if (_wcsicmp(pArgs[i], L"--codecs-ui") == 0) {
                CCodecManagerDialog::Show(nullptr);
                LocalFree(pArgs);
                CoUninitialize();
                return 0;
            } else if (_wcsicmp(pArgs[i], L"--batch") == 0) {
                CBatchTranscoderDialog::Show(nullptr);
                LocalFree(pArgs);
                CoUninitialize();
                return 0;
            } else if (_wcsicmp(pArgs[i], L"--merge") == 0) {
                std::vector<std::wstring> mergeInputs;
                for (int j = 1; j < argCount; ++j) {
                    if (j == i || pArgs[j][0] == L'-') continue;
                    mergeInputs.push_back(pArgs[j]);
                }
                std::wstring mergedToOpen;
                CVideoMergerDialog::Show(nullptr, mergeInputs, mergeInputs, &mergedToOpen);
                LocalFree(pArgs);
                if (mergedToOpen.empty()) {
                    CoUninitialize();
                    return 0;
                }
                FFmpegDownloader::EnsureFFmpegAvailable(NULL);
                CStarPlayerApp app(hInstance);
                if (!app.Create(nCmdShow, 1024, 600)) {
                    CoUninitialize();
                    return 1;
                }
                app.OpenFile(mergedToOpen, 0.0, 1.0f, false);
                app.RunMessageLoop();
                timeEndPeriod(1);
                CoUninitialize();
                return 0;
            } else if (_wcsnicmp(pArgs[i], L"--merge-out=", 12) == 0) {
                MergeOptions opts;
                opts.outputPath = pArgs[i] + 12;
                std::vector<MergeClipInfo> clips;
                for (int j = 1; j < argCount; ++j) {
                    if (j == i) continue;
                    if (_wcsicmp(pArgs[j], L"--no-chapters") == 0) { opts.createChapters = false; continue; }
                    if (_wcsicmp(pArgs[j], L"--primary-streams") == 0) { opts.includeAllStreams = false; continue; }
                    if (_wcsicmp(pArgs[j], L"--no-faststart") == 0) { opts.faststartMp4 = false; continue; }
                    if (_wcsnicmp(pArgs[j], L"--trim=", 7) == 0) continue;
                    if (pArgs[j][0] == L'-') continue;
                    clips.push_back(CVideoMergerDialog::ProbeClip(pArgs[j]));
                }
                // Optional per-clip trim flags: --trim=<1-based-index>:<inSec>:<outSec>
                for (int j = 1; j < argCount; ++j) {
                    if (_wcsnicmp(pArgs[j], L"--trim=", 7) == 0) {
                        int idx = 0; double tIn = -1.0, tOut = -1.0;
                        if (swscanf_s(pArgs[j] + 7, L"%d:%lf:%lf", &idx, &tIn, &tOut) >= 2) {
                            if (idx >= 1 && idx <= (int)clips.size()) {
                                clips[idx - 1].trimInSec = tIn;
                                clips[idx - 1].trimOutSec = tOut;
                            }
                        }
                    }
                }
                std::wstring compat;
                bool okCompat = CVideoMergerDialog::AuditCompatibility(clips, compat);
                MergeResult mr = CVideoMergerDialog::MergeClipsLossless(clips, opts);
                if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); }
                printf("Audit (%s): %ls\n", okCompat ? "OK" : "WARN", compat.c_str());
                if (mr.success) {
                    printf("MERGED OK: %ls (clips=%d, packets=%lld, duration=%.2fs, chapters=%d, bytes=%llu)\n",
                           mr.outputPath.c_str(), mr.clipsMerged, (long long)mr.packetsWritten,
                           mr.totalDurationSec, mr.chaptersWritten, (unsigned long long)mr.outputBytes);
                } else {
                    printf("MERGE FAILED: %ls\n", mr.error.c_str());
                }
                fflush(stdout);
                LocalFree(pArgs);
                CoUninitialize();
                return mr.success ? 0 : 1;
            } else if (_wcsnicmp(pArgs[i], L"--cut-out=", 10) == 0) {
                MergeOptions opts;
                opts.outputPath = pArgs[i] + 10;
                std::wstring inputPath;
                std::vector<CutSegment> segs;
                bool invertRemove = false;
                for (int j = 1; j < argCount; ++j) {
                    if (j == i) continue;
                    if (_wcsicmp(pArgs[j], L"--no-chapters") == 0) { opts.createChapters = false; continue; }
                    if (_wcsicmp(pArgs[j], L"--primary-streams") == 0) { opts.includeAllStreams = false; continue; }
                    if (_wcsicmp(pArgs[j], L"--no-faststart") == 0) { opts.faststartMp4 = false; continue; }
                    if (_wcsnicmp(pArgs[j], L"--keep=", 7) == 0) {
                        double s = 0.0, e = -1.0;
                        if (swscanf_s(pArgs[j] + 7, L"%lf:%lf", &s, &e) >= 1) {
                            CutSegment cs; cs.startSec = s; cs.endSec = e;
                            segs.push_back(cs);
                        }
                        continue;
                    }
                    if (_wcsnicmp(pArgs[j], L"--remove=", 9) == 0) {
                        double s = 0.0, e = -1.0;
                        if (swscanf_s(pArgs[j] + 9, L"%lf:%lf", &s, &e) >= 2) {
                            CutSegment cs; cs.startSec = s; cs.endSec = e;
                            segs.push_back(cs);
                            invertRemove = true;
                        }
                        continue;
                    }
                    if (pArgs[j][0] == L'-') continue;
                    if (inputPath.empty()) inputPath = pArgs[j];
                }
                MergeResult mr = CVideoMergerDialog::ExportCutSegmentsLossless(inputPath, segs, invertRemove, opts);
                if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); }
                if (mr.success) {
                    printf("CUT OK (%s): %ls (segments=%d, packets=%lld, duration=%.2fs, chapters=%d, bytes=%llu)\n",
                           invertRemove ? "invert-remove" : "keep",
                           mr.outputPath.c_str(), mr.clipsMerged, (long long)mr.packetsWritten,
                           mr.totalDurationSec, mr.chaptersWritten, (unsigned long long)mr.outputBytes);
                } else {
                    printf("CUT FAILED: %ls\n", mr.error.c_str());
                }
                fflush(stdout);
                LocalFree(pArgs);
                CoUninitialize();
                return mr.success ? 0 : 1;
            } else if (_wcsnicmp(pArgs[i], L"--split-dir=", 12) == 0) {
                std::wstring outDir = pArgs[i] + 12;
                MergeOptions opts;
                std::wstring inputPath;
                std::vector<CutSegment> segs;
                double splitEverySec = 0.0;
                for (int j = 1; j < argCount; ++j) {
                    if (j == i) continue;
                    if (_wcsicmp(pArgs[j], L"--primary-streams") == 0) { opts.includeAllStreams = false; continue; }
                    if (_wcsicmp(pArgs[j], L"--no-faststart") == 0) { opts.faststartMp4 = false; continue; }
                    if (_wcsnicmp(pArgs[j], L"--ext=", 6) == 0) { opts.outputPath = pArgs[j] + 6; continue; }
                    if (_wcsnicmp(pArgs[j], L"--split-every=", 14) == 0) {
                        splitEverySec = _wtof(pArgs[j] + 14);
                        continue;
                    }
                    if (_wcsnicmp(pArgs[j], L"--seg=", 6) == 0) {
                        double s = 0.0, e = -1.0;
                        if (swscanf_s(pArgs[j] + 6, L"%lf:%lf", &s, &e) >= 1) {
                            CutSegment cs; cs.startSec = s; cs.endSec = e;
                            segs.push_back(cs);
                        }
                        continue;
                    }
                    if (pArgs[j][0] == L'-') continue;
                    if (inputPath.empty()) inputPath = pArgs[j];
                }
                if (segs.empty() && splitEverySec >= 1.0 && !inputPath.empty()) {
                    MergeClipInfo info = CVideoMergerDialog::ProbeClip(inputPath);
                    if (info.valid && info.durationSec > 0.0) {
                        for (double t = 0.0; t < info.durationSec - 0.1; t += splitEverySec) {
                            CutSegment cs;
                            cs.startSec = t;
                            cs.endSec = (std::min)(info.durationSec, t + splitEverySec);
                            segs.push_back(cs);
                        }
                    }
                }
                SplitResult sr = CVideoMergerDialog::ExportSplitSegmentsLossless(inputPath, segs, outDir, opts);
                if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); }
                if (sr.success) {
                    printf("SPLIT OK: %d segments in %ls (packets=%lld, duration=%.2fs, bytes=%llu)\n",
                           sr.segmentsExported, outDir.c_str(), (long long)sr.totalPackets,
                           sr.totalDurationSec, (unsigned long long)sr.totalBytes);
                    for (const auto& op : sr.outputPaths) {
                        printf("  -> %ls\n", op.c_str());
                    }
                } else {
                    printf("SPLIT FAILED: %ls\n", sr.error.c_str());
                }
                fflush(stdout);
                LocalFree(pArgs);
                CoUninitialize();
                return sr.success ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--claim-mxf") == 0) {
                wchar_t exePath[MAX_PATH] = {};
                GetModuleFileNameW(nullptr, exePath, MAX_PATH);
                std::wstring report;
                bool ok = SystemCodecs::ClaimCameraAndMxfDefaults(exePath, report);
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--uninstall-codecs") == 0) {
                std::wstring summary;
                SystemCodecs::UninstallAll(summary);
                { if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); } printf("%ls\n", summary.c_str()); fflush(stdout); }
                LocalFree(pArgs);
                CoUninitialize();
                return 0;
            } else if (_wcsicmp(pArgs[i], L"--test-wic") == 0) {
                std::wstring report;
                bool ok = SystemCodecs::TestWicCodecLive(report);
                OutputDebugStringW((report + L"\n").c_str());
                { if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); } printf("%ls\n", report.c_str()); fflush(stdout); }
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--test-mf") == 0) {
                std::wstring report;
                bool ok = SystemCodecs::TestMfLive(report);
                OutputDebugStringW((report + L"\n").c_str());
                { if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); } printf("%ls\n", report.c_str()); fflush(stdout); }
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsnicmp(pArgs[i], L"--replace-mode=", 15) == 0) {
                const wchar_t* m = pArgs[i] + 15;
                SystemCodecs::ReplaceMode mode = SystemCodecs::ReplaceMode::StarPreferred;
                if (_wcsicmp(m, L"stock") == 0) mode = SystemCodecs::ReplaceMode::Stock;
                else if (_wcsicmp(m, L"star-only") == 0 || _wcsicmp(m, L"staronly") == 0) mode = SystemCodecs::ReplaceMode::StarOnly;
                std::wstring summary;
                bool ok = SystemCodecs::ApplyReplaceMode(mode, summary);
                OutputDebugStringW((summary + L"\n").c_str());
                { if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); } printf("%ls\n", summary.c_str()); fflush(stdout); }
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--restore-stock-codecs") == 0) {
                std::wstring summary;
                bool ok = SystemCodecs::RestoreStockCodecs(summary);
                OutputDebugStringW((summary + L"\n").c_str());
                { if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); } printf("%ls\n", summary.c_str()); fflush(stdout); }
                LocalFree(pArgs);
                CoUninitialize();
                return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--mft-list") == 0) {
                { if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); }
                  printf("%ls\n", StarPerCodecReport().c_str()); fflush(stdout); }
                LocalFree(pArgs); CoUninitialize(); return 0;
            } else if (_wcsnicmp(pArgs[i], L"--mft-disable=", 14) == 0 || _wcsnicmp(pArgs[i], L"--mft-enable=", 13) == 0) {
                bool disable = _wcsnicmp(pArgs[i], L"--mft-disable=", 14) == 0;
                std::wstring key = pArgs[i] + (disable ? 14 : 13);
                for (auto& c : key) c = towlower(c);
                if (!StarMftFamilyByKey(key.c_str())) {
                    if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); }
                    printf("Unknown MFT family '%ls' (see --mft-list)\n", key.c_str());
                    LocalFree(pArgs); CoUninitialize(); return 1;
                }
                auto disabled = StarLoadDisabledMftKeys();
                disabled.erase(std::remove(disabled.begin(), disabled.end(), key), disabled.end());
                if (disable) disabled.push_back(key);
                bool ok = StarSaveDisabledMftKeys(disabled);
                std::wstring err;
                if (ok) { // re-register so change takes effect now (needs admin)
                    std::wstring report;
                    StarRegisterPerCodecMfts(SystemCodecs::GetShellExtDllPath().c_str(), disabled, report);
                    if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); }
                    printf("%ls %ls\n%ls\n", disable ? L"Disabled" : L"Enabled", key.c_str(), report.c_str());
                }
                LocalFree(pArgs); CoUninitialize(); return ok ? 0 : 1;
            } else if (_wcsnicmp(pArgs[i], L"--pdf-password=", 15) == 0) {
                StarSvgPdfSetPassword(pArgs[i] + 15);
                continue; // keep scanning; password applies to this process
            } else if (_wcsnicmp(pArgs[i], L"--hw-mft=", 9) == 0) {
                const wchar_t* v = pArgs[i] + 9;
                bool on = (_wcsicmp(v, L"on") == 0 || _wcsicmp(v, L"1") == 0 || _wcsicmp(v, L"enable") == 0);
                bool ok = StarSaveHardwareMftEnabled(on);
                std::wstring report;
                if (ok) StarRegisterHardwareMfts(SystemCodecs::GetShellExtDllPath().c_str(), on, report);
                if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); }
                printf("Hardware MFTs %ls\n%ls\n", on ? L"enabled" : L"disabled", report.c_str());
                LocalFree(pArgs); CoUninitialize(); return ok ? 0 : 1;
            } else if (_wcsicmp(pArgs[i], L"--version") == 0 || _wcsicmp(pArgs[i], L"--help") == 0) {
                { if (AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f = nullptr; freopen_s(&f, "CONOUT$", "w", stdout); }
                    printf("%s\n--merge [files...] --merge-out=<out> [--no-chapters] [--primary-streams] [--trim=<idx>:<in>:<out>] --batch --codecs-ui --install-codecs --uninstall-codecs --test-wic --test-mf --replace-mode=stock|star-preferred|star-only --restore-stock-codecs --mft-list --mft-enable=<family> --mft-disable=<family> --hw-mft=on|off --pdf-password=<pw> --register-alias --register-wmplayer\n", STARPLAYER_FULL_NAME_A); }
                LocalFree(pArgs);
                CoUninitialize();
                return 0;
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
    bool openUrlRequested = false;
    bool radioRequested = false;
    bool forceAutoPlay = false;
    bool peekRequested = false;
    double startTime = 0.0;
    float startVol = 1.0f;

    // Parse command line arguments: <filepath>... [/enqueue] [--autoplay] [--peek] [--time <sec>] [--volume <float>] [--open-url] [--radio]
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
            } else if (_wcsicmp(argv[i], L"--autoplay") == 0 || _wcsicmp(argv[i], L"/play") == 0) {
                forceAutoPlay = true;
            } else if (_wcsicmp(argv[i], L"--peek") == 0) {
                peekRequested = true;
            } else if (_wcsicmp(argv[i], L"--open-url") == 0) {
                openUrlRequested = true;
            } else if (_wcsicmp(argv[i], L"--radio") == 0) {
                radioRequested = true;
            } else if (argv[i][0] == L'/') {
                // Ignore legacy Windows Media Player CLI switches (/open, /prefetch:*, /fullscreen, /task:*)
                continue;
            } else if (argv[i][0] != L'-') {
                // When launched via IFEO Debugger redirect for wmplayer.exe, Windows passes
                // "...\wmplayer.exe" as argv[1] — skip it so we don't try to play wmplayer.exe!
                std::wstring lowArg = argv[i];
                for (auto& ch : lowArg) ch = (wchar_t)towlower(ch);
                if (lowArg == L"wmplayer.exe" || lowArg == L"wmplayer" ||
                    (lowArg.size() >= 13 && lowArg.compare(lowArg.size() - 13, 13, L"\\wmplayer.exe") == 0)) {
                    continue;
                }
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
            app.OpenFile(mediaPaths[0], startTime, startVol, forceAutoPlay);
            if (peekRequested) {
                app.SetVideoPeekVisible(true);
            }
            if (mediaPaths.size() > 1) {
                app.EnqueueFiles(std::vector<std::wstring>(mediaPaths.begin() + 1, mediaPaths.end()));
            }
        }
    } else if (openUrlRequested) {
        app.LaunchOpenUrl();
    } else if (radioRequested) {
        app.LaunchRadioBrowser();
    }

    app.RunMessageLoop();
    timeEndPeriod(1);
    CoUninitialize();
    return 0;
}
