#include "BatchTranscoderDialog.h"
#include "../Common.h"
#include <commctrl.h>
#include <commdlg.h>
#include <filesystem>
#include <thread>
#include <atomic>
#include <sstream>

namespace {

static const wchar_t* SZ_BATCH_CLASS = L"StarPlayerBatchTranscoderClass";
static const UINT WM_BATCH_PROGRESS = WM_USER + 710;
static const UINT WM_BATCH_DONE     = WM_USER + 711;

enum {
    IDC_BATCH_LIST    = 5101,
    IDC_BATCH_ADD     = 5102,
    IDC_BATCH_REMOVE  = 5103,
    IDC_BATCH_CLEAR   = 5104,
    IDC_BATCH_PRESET  = 5105,
    IDC_BATCH_START   = 5106,
    IDC_BATCH_CANCEL  = 5107,
    IDC_BATCH_STATUS  = 5108,
    IDC_BATCH_PROG    = 5109
};

struct BatchCtx {
    HWND hwnd = nullptr;
    HWND hList = nullptr;
    HWND hPreset = nullptr;
    HWND hStart = nullptr;
    HWND hStatus = nullptr;
    HWND hProg = nullptr;
    HFONT hFont = nullptr;
    HFONT hBold = nullptr;
    HBRUSH hBg = nullptr;
    std::vector<std::wstring> files;
    std::atomic<bool> running{ false };
    std::atomic<bool> cancel{ false };
    std::thread worker;
};

static std::string WtoU8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 1 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

static std::wstring FindFfmpegExe() {
    wchar_t mod[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, mod, MAX_PATH);
    std::filesystem::path dir = std::filesystem::path(mod).parent_path();
    std::filesystem::path local = dir / L"ffmpeg.exe";
    if (std::filesystem::exists(local)) return local.wstring();
    wchar_t found[MAX_PATH] = {};
    if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, found, nullptr) > 0) return found;
    return L"";
}

static bool RunFfmpegCli(const std::wstring& ffmpegExe, const std::wstring& args, std::atomic<bool>& cancelFlag, std::wstring& err) {
    std::wstring cmd = L"\"" + ffmpegExe + L"\" " + args;
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    if (!CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        err = L"Failed to launch ffmpeg.exe";
        return false;
    }

    while (WaitForSingleObject(pi.hProcess, 100) == WAIT_TIMEOUT) {
        if (cancelFlag.load()) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            err = L"Cancelled by user";
            return false;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code != 0) {
        err = L"ffmpeg exited with code " + std::to_wstring(code);
        return false;
    }
    return true;
}

static double ProbeDurationSec(const std::wstring& path) {
    AVFormatContext* fmt = nullptr;
    std::string u8 = WtoU8(path);
    if (avformat_open_input(&fmt, u8.c_str(), nullptr, nullptr) < 0) return 0.0;
    double dur = 0.0;
    if (avformat_find_stream_info(fmt, nullptr) >= 0 && fmt->duration != AV_NOPTS_VALUE) {
        dur = (double)fmt->duration / AV_TIME_BASE;
    }
    avformat_close_input(&fmt);
    return dur;
}

} // namespace

bool CBatchTranscoderDialog::RemuxLosslessNative(const std::wstring& inPath, const std::wstring& outPath, std::wstring& outErr) {
    AVFormatContext* inFmt = nullptr;
    AVFormatContext* outFmt = nullptr;
    std::string inU8 = WtoU8(inPath);
    std::string outU8 = WtoU8(outPath);

    if (avformat_open_input(&inFmt, inU8.c_str(), nullptr, nullptr) < 0) {
        outErr = L"Cannot open input file";
        return false;
    }
    if (avformat_find_stream_info(inFmt, nullptr) < 0) {
        avformat_close_input(&inFmt);
        outErr = L"Cannot read stream info";
        return false;
    }
    if (avformat_alloc_output_context2(&outFmt, nullptr, nullptr, outU8.c_str()) < 0 || !outFmt) {
        avformat_close_input(&inFmt);
        outErr = L"Unsupported output format";
        return false;
    }

    std::vector<int> streamMap(inFmt->nb_streams, -1);
    int outIdx = 0;
    for (unsigned int i = 0; i < inFmt->nb_streams; ++i) {
        AVCodecParameters* par = inFmt->streams[i]->codecpar;
        if (par->codec_type != AVMEDIA_TYPE_VIDEO && par->codec_type != AVMEDIA_TYPE_AUDIO && par->codec_type != AVMEDIA_TYPE_SUBTITLE) {
            continue;
        }
        AVStream* outSt = avformat_new_stream(outFmt, nullptr);
        if (!outSt) continue;
        if (avcodec_parameters_copy(outSt->codecpar, par) < 0) continue;
        outSt->codecpar->codec_tag = 0;
        outSt->time_base = inFmt->streams[i]->time_base;
        streamMap[i] = outIdx++;
    }

    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&outFmt->pb, outU8.c_str(), AVIO_FLAG_WRITE) < 0) {
            avformat_free_context(outFmt);
            avformat_close_input(&inFmt);
            outErr = L"Cannot create output file";
            return false;
        }
    }

    if (avformat_write_header(outFmt, nullptr) < 0) {
        if (!(outFmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&outFmt->pb);
        avformat_free_context(outFmt);
        avformat_close_input(&inFmt);
        outErr = L"Muxer rejected stream codecs for this container";
        return false;
    }

    AVPacket* pkt = av_packet_alloc();
    while (av_read_frame(inFmt, pkt) >= 0) {
        int dstIdx = (pkt->stream_index >= 0 && pkt->stream_index < (int)streamMap.size()) ? streamMap[pkt->stream_index] : -1;
        if (dstIdx >= 0) {
            AVStream* inSt = inFmt->streams[pkt->stream_index];
            AVStream* outSt = outFmt->streams[dstIdx];
            pkt->stream_index = dstIdx;
            av_packet_rescale_ts(pkt, inSt->time_base, outSt->time_base);
            pkt->pos = -1;
            av_interleaved_write_frame(outFmt, pkt);
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);

    av_write_trailer(outFmt);
    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&outFmt->pb);
    avformat_free_context(outFmt);
    avformat_close_input(&inFmt);
    return true;
}

bool CBatchTranscoderDialog::ConcatLosslessNative(const std::vector<std::wstring>& inPaths, const std::wstring& outPath, std::wstring& outErr) {
    if (inPaths.empty()) { outErr = L"No files queued"; return false; }
    if (inPaths.size() == 1) return RemuxLosslessNative(inPaths[0], outPath, outErr);

    AVFormatContext* firstFmt = nullptr;
    AVFormatContext* outFmt = nullptr;
    std::string firstU8 = WtoU8(inPaths[0]);
    std::string outU8 = WtoU8(outPath);

    if (avformat_open_input(&firstFmt, firstU8.c_str(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(firstFmt, nullptr) < 0) {
        if (firstFmt) avformat_close_input(&firstFmt);
        outErr = L"Cannot inspect first input file";
        return false;
    }
    if (avformat_alloc_output_context2(&outFmt, nullptr, nullptr, outU8.c_str()) < 0 || !outFmt) {
        avformat_close_input(&firstFmt);
        outErr = L"Cannot allocate output muxer";
        return false;
    }

    int outIdx = 0;
    std::vector<AVMediaType> outTypes;
    for (unsigned int i = 0; i < firstFmt->nb_streams; ++i) {
        AVCodecParameters* par = firstFmt->streams[i]->codecpar;
        if (par->codec_type != AVMEDIA_TYPE_VIDEO && par->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        AVStream* outSt = avformat_new_stream(outFmt, nullptr);
        if (!outSt) continue;
        avcodec_parameters_copy(outSt->codecpar, par);
        outSt->codecpar->codec_tag = 0;
        outSt->time_base = firstFmt->streams[i]->time_base;
        outTypes.push_back(par->codec_type);
        outIdx++;
    }
    avformat_close_input(&firstFmt);

    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&outFmt->pb, outU8.c_str(), AVIO_FLAG_WRITE) < 0) {
            avformat_free_context(outFmt);
            outErr = L"Cannot open output file for join";
            return false;
        }
    }
    if (avformat_write_header(outFmt, nullptr) < 0) {
        if (!(outFmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&outFmt->pb);
        avformat_free_context(outFmt);
        outErr = L"Failed to write output header";
        return false;
    }

    std::vector<int64_t> ptsOffset(outIdx, 0);
    AVPacket* pkt = av_packet_alloc();

    for (const auto& f : inPaths) {
        AVFormatContext* cur = nullptr;
        std::string u8 = WtoU8(f);
        if (avformat_open_input(&cur, u8.c_str(), nullptr, nullptr) < 0) continue;
        if (avformat_find_stream_info(cur, nullptr) < 0) { avformat_close_input(&cur); continue; }

        std::vector<int> map(cur->nb_streams, -1);
        for (int oi = 0; oi < outIdx; ++oi) {
            for (unsigned int si = 0; si < cur->nb_streams; ++si) {
                if (map[si] < 0 && cur->streams[si]->codecpar->codec_type == outTypes[oi]) {
                    map[si] = oi;
                    break;
                }
            }
        }

        std::vector<int64_t> maxPts(outIdx, 0);
        while (av_read_frame(cur, pkt) >= 0) {
            int oi = (pkt->stream_index >= 0 && pkt->stream_index < (int)map.size()) ? map[pkt->stream_index] : -1;
            if (oi >= 0) {
                AVStream* inSt = cur->streams[pkt->stream_index];
                AVStream* outSt = outFmt->streams[oi];
                av_packet_rescale_ts(pkt, inSt->time_base, outSt->time_base);
                int64_t dur = pkt->duration > 0 ? pkt->duration : 1;
                if (pkt->pts != AV_NOPTS_VALUE) {
                    if (pkt->pts + dur > maxPts[oi]) maxPts[oi] = pkt->pts + dur;
                    pkt->pts += ptsOffset[oi];
                }
                if (pkt->dts != AV_NOPTS_VALUE) {
                    pkt->dts += ptsOffset[oi];
                }
                pkt->stream_index = oi;
                pkt->pos = -1;
                av_interleaved_write_frame(outFmt, pkt);
            }
            av_packet_unref(pkt);
        }
        for (int oi = 0; oi < outIdx; ++oi) {
            ptsOffset[oi] += (maxPts[oi] > 0 ? maxPts[oi] : 1);
        }
        avformat_close_input(&cur);
    }

    av_packet_free(&pkt);
    av_write_trailer(outFmt);
    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&outFmt->pb);
    avformat_free_context(outFmt);
    return true;
}

static void RefreshBatchList(BatchCtx* ctx) {
    SendMessageW(ctx->hList, LB_RESETCONTENT, 0, 0);
    for (const auto& f : ctx->files) {
        std::wstring label = std::filesystem::path(f).filename().wstring() + L"   (" + f + L")";
        SendMessageW(ctx->hList, LB_ADDSTRING, 0, (LPARAM)label.c_str());
    }
}

static LRESULT CALLBACK BatchWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    BatchCtx* ctx = reinterpret_cast<BatchCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        ctx = reinterpret_cast<BatchCtx*>(cs->lpCreateParams);
        ctx->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));

        ctx->hBg = CreateSolidBrush(RGB(22, 24, 30));
        ctx->hFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        ctx->hBold = CreateFontW(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        HWND hTitle = CreateWindowW(L"STATIC", L"Batch Transcoder, Instant Lossless Remuxer & Joiner",
            WS_CHILD | WS_VISIBLE, 18, 14, 620, 26, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hTitle, WM_SETFONT, (WPARAM)ctx->hBold, TRUE);

        ctx->hList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOINTEGRALHEIGHT,
            18, 48, 620, 190, hwnd, (HMENU)IDC_BATCH_LIST, nullptr, nullptr);
        SendMessageW(ctx->hList, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);

        HWND bAdd = CreateWindowW(L"BUTTON", L"Add Media Files...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            18, 248, 155, 32, hwnd, (HMENU)IDC_BATCH_ADD, nullptr, nullptr);
        HWND bRem = CreateWindowW(L"BUTTON", L"Remove Selected", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            183, 248, 145, 32, hwnd, (HMENU)IDC_BATCH_REMOVE, nullptr, nullptr);
        HWND bClr = CreateWindowW(L"BUTTON", L"Clear Queue", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            338, 248, 120, 32, hwnd, (HMENU)IDC_BATCH_CLEAR, nullptr, nullptr);
        SendMessageW(bAdd, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);
        SendMessageW(bRem, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);
        SendMessageW(bClr, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);

        HWND hLblP = CreateWindowW(L"STATIC", L"Output Operation / Preset:", WS_CHILD | WS_VISIBLE,
            18, 294, 220, 22, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hLblP, WM_SETFONT, (WPARAM)ctx->hBold, TRUE);

        ctx->hPreset = CreateWindowW(L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            18, 320, 620, 220, hwnd, (HMENU)IDC_BATCH_PRESET, nullptr, nullptr);
        SendMessageW(ctx->hPreset, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);
        SendMessageW(ctx->hPreset, CB_ADDSTRING, 0, (LPARAM)L"1. Instant Lossless Remux -> MP4 (Zero Re-encode, Built-in libav)");
        SendMessageW(ctx->hPreset, CB_ADDSTRING, 0, (LPARAM)L"2. Instant Lossless Remux -> MKV (Zero Re-encode, Built-in libav)");
        SendMessageW(ctx->hPreset, CB_ADDSTRING, 0, (LPARAM)L"3. Lossless Join / Concatenate All Queued Files -> Single MP4");
        SendMessageW(ctx->hPreset, CB_ADDSTRING, 0, (LPARAM)L"4. Extract Audio Track -> MP3 (192 kbps via FFmpeg)");
        SendMessageW(ctx->hPreset, CB_ADDSTRING, 0, (LPARAM)L"5. Smart Compress -> Under 10 MB (Discord Free Preset)");
        SendMessageW(ctx->hPreset, CB_ADDSTRING, 0, (LPARAM)L"6. Smart Compress -> Under 25 MB (Email / WhatsApp Preset)");
        SendMessageW(ctx->hPreset, CB_ADDSTRING, 0, (LPARAM)L"7. KitSlate Editing Proxy -> 720p Fast-Scrub (_Proxy.mov)");
        SendMessageW(ctx->hPreset, CB_SETCURSEL, 0, 0);

        ctx->hProg = CreateWindowW(PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE,
            18, 366, 620, 22, hwnd, (HMENU)IDC_BATCH_PROG, nullptr, nullptr);
        SendMessageW(ctx->hProg, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        ctx->hStatus = CreateWindowW(L"STATIC", L"Ready. Outputs are saved next to source files with descriptive suffixes.",
            WS_CHILD | WS_VISIBLE, 18, 396, 620, 24, hwnd, (HMENU)IDC_BATCH_STATUS, nullptr, nullptr);
        SendMessageW(ctx->hStatus, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);

        ctx->hStart = CreateWindowW(L"BUTTON", L"Start Batch Job", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            358, 430, 145, 34, hwnd, (HMENU)IDC_BATCH_START, nullptr, nullptr);
        HWND bClose = CreateWindowW(L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            513, 430, 125, 34, hwnd, (HMENU)IDC_BATCH_CANCEL, nullptr, nullptr);
        SendMessageW(ctx->hStart, WM_SETFONT, (WPARAM)ctx->hBold, TRUE);
        SendMessageW(bClose, WM_SETFONT, (WPARAM)ctx->hFont, TRUE);

        RefreshBatchList(ctx);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, RGB(240, 246, 255));
        SetBkColor(hdc, RGB(22, 24, 30));
        return (LRESULT)ctx->hBg;
    }
    case WM_ERASEBKGND: {
        HDC hdc = (HDC)wParam;
        RECT rc; GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, ctx->hBg);
        return 1;
    }
    case WM_BATCH_PROGRESS: {
        int pct = (int)wParam;
        SendMessageW(ctx->hProg, PBM_SETPOS, pct, 0);
        if (lParam) {
            std::wstring* s = reinterpret_cast<std::wstring*>(lParam);
            SetWindowTextW(ctx->hStatus, s->c_str());
            delete s;
        }
        return 0;
    }
    case WM_BATCH_DONE: {
        ctx->running = false;
        EnableWindow(ctx->hStart, TRUE);
        SendMessageW(ctx->hProg, PBM_SETPOS, wParam ? 100 : 0, 0);
        if (lParam) {
            std::wstring* s = reinterpret_cast<std::wstring*>(lParam);
            SetWindowTextW(ctx->hStatus, s->c_str());
            MessageBoxW(hwnd, s->c_str(), L"StarPlayer Batch Transcoder",
                        wParam ? (MB_OK | MB_ICONINFORMATION) : (MB_OK | MB_ICONWARNING));
            delete s;
        }
        return 0;
    }
    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        if (id == IDC_BATCH_ADD && !ctx->running) {
            std::vector<wchar_t> buf(32768, 0);
            OPENFILENAMEW ofn = { sizeof(ofn) };
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = buf.data();
            ofn.nMaxFile = (DWORD)buf.size();
            ofn.lpstrFilter = L"Media Files\0*.mp4;*.mkv;*.webm;*.avi;*.mov;*.ts;*.flv;*.wmv;*.mp3;*.flac;*.wav;*.m4a\0All Files\0*.*\0";
            ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) {
                const wchar_t* p = buf.data();
                std::wstring dir = p;
                p += dir.size() + 1;
                if (*p == L'\0') {
                    ctx->files.push_back(dir);
                } else {
                    while (*p) {
                        std::wstring name = p;
                        ctx->files.push_back(dir + L"\\" + name);
                        p += name.size() + 1;
                    }
                }
                RefreshBatchList(ctx);
            }
        } else if (id == IDC_BATCH_REMOVE && !ctx->running) {
            int sel = (int)SendMessageW(ctx->hList, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)ctx->files.size()) {
                ctx->files.erase(ctx->files.begin() + sel);
                RefreshBatchList(ctx);
            }
        } else if (id == IDC_BATCH_CLEAR && !ctx->running) {
            ctx->files.clear();
            RefreshBatchList(ctx);
        } else if (id == IDC_BATCH_START && !ctx->running) {
            if (ctx->files.empty()) {
                MessageBoxW(hwnd, L"Please add at least one media file to the queue.", L"StarPlayer", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            int preset = (int)SendMessageW(ctx->hPreset, CB_GETCURSEL, 0, 0);
            std::vector<std::wstring> jobFiles = ctx->files;
            ctx->running = true;
            ctx->cancel = false;
            EnableWindow(ctx->hStart, FALSE);
            if (ctx->worker.joinable()) ctx->worker.join();

            ctx->worker = std::thread([ctx, preset, jobFiles]() {
                int okCount = 0;
                std::wstring lastErr;
                std::wstring lastOut;

                if (preset == 2) {
                    // Lossless Join
                    std::filesystem::path firstP(jobFiles[0]);
                    std::wstring outP = (firstP.parent_path() / (firstP.stem().wstring() + L"_joined.mp4")).wstring();
                    PostMessageW(ctx->hwnd, WM_BATCH_PROGRESS, 20, (LPARAM)new std::wstring(L"Joining " + std::to_wstring(jobFiles.size()) + L" files losslessly..."));
                    if (CBatchTranscoderDialog::ConcatLosslessNative(jobFiles, outP, lastErr)) {
                        okCount = (int)jobFiles.size();
                        lastOut = outP;
                    }
                } else {
                    std::wstring ffmpegExe = FindFfmpegExe();
                    for (size_t i = 0; i < jobFiles.size() && !ctx->cancel.load(); ++i) {
                        std::filesystem::path inP(jobFiles[i]);
                        int pct = (int)((i * 100) / jobFiles.size());
                        PostMessageW(ctx->hwnd, WM_BATCH_PROGRESS, pct,
                            (LPARAM)new std::wstring(L"Processing (" + std::to_wstring(i + 1) + L"/" + std::to_wstring(jobFiles.size()) + L"): " + inP.filename().wstring()));

                        bool ok = false;
                        if (preset == 0 || preset == 1) {
                            std::wstring ext = (preset == 0) ? L".mp4" : L".mkv";
                            std::wstring outP = (inP.parent_path() / (inP.stem().wstring() + L"_remux" + ext)).wstring();
                            ok = CBatchTranscoderDialog::RemuxLosslessNative(jobFiles[i], outP, lastErr);
                            if (ok) lastOut = outP;
                        } else {
                            if (ffmpegExe.empty()) {
                                lastErr = L"ffmpeg.exe not found (use Tools -> Download FFmpeg Runtime, or use built-in Lossless Remux/Join)";
                                break;
                            }
                            if (preset == 3) {
                                std::wstring outP = (inP.parent_path() / (inP.stem().wstring() + L".mp3")).wstring();
                                std::wstring args = L"-y -i \"" + jobFiles[i] + L"\" -vn -c:a libmp3lame -b:a 192k \"" + outP + L"\"";
                                ok = RunFfmpegCli(ffmpegExe, args, ctx->cancel, lastErr);
                                if (ok) lastOut = outP;
                            } else if (preset == 6) {
                                std::wstring outP = (inP.parent_path() / (inP.stem().wstring() + L"_Proxy.mov")).wstring();
                                std::wstring args = L"-y -i \"" + jobFiles[i] + L"\" -vf \"scale=-2:'min(720,ih)'\" -c:v libx264 -preset veryfast -crf 22 -g 15 -pix_fmt yuv420p -c:a aac -b:a 128k -movflags +faststart \"" + outP + L"\"";
                                ok = RunFfmpegCli(ffmpegExe, args, ctx->cancel, lastErr);
                                if (ok) lastOut = outP;
                            } else {
                                double targetMB = (preset == 4) ? 9.4 : 24.0;
                                double dur = (std::max)(1.0, ProbeDurationSec(jobFiles[i]));
                                int totalKbps = (int)((targetMB * 8192.0) / dur);
                                int audioKbps = (totalKbps > 256) ? 128 : 64;
                                int videoKbps = (std::max)(120, totalKbps - audioKbps);
                                std::wstring tag = (preset == 4) ? L"_10MB.mp4" : L"_25MB.mp4";
                                std::wstring outP = (inP.parent_path() / (inP.stem().wstring() + tag)).wstring();
                                std::wstringstream ss;
                                ss << L"-y -i \"" << jobFiles[i] << L"\" -c:v libx264 -preset fast -b:v " << videoKbps
                                   << L"k -maxrate " << (int)(videoKbps * 1.2) << L"k -bufsize " << (videoKbps * 2)
                                   << L"k -c:a aac -b:a " << audioKbps << L"k -movflags +faststart \"" << outP << L"\"";
                                ok = RunFfmpegCli(ffmpegExe, ss.str(), ctx->cancel, lastErr);
                                if (ok) lastOut = outP;
                            }
                        }
                        if (ok) okCount++;
                    }
                }

                std::wstring summary;
                bool allOk = (okCount > 0 && lastErr.empty());
                if (allOk) {
                    summary = L"Completed successfully (" + std::to_wstring(okCount) + L" item(s)). Output: " + lastOut;
                } else {
                    summary = L"Finished " + std::to_wstring(okCount) + L"/" + std::to_wstring(jobFiles.size()) +
                              L" item(s). Note: " + lastErr;
                }
                PostMessageW(ctx->hwnd, WM_BATCH_DONE, allOk ? 1 : 0, (LPARAM)new std::wstring(summary));
            });
        } else if (id == IDC_BATCH_CANCEL) {
            if (ctx->running) ctx->cancel = true;
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        if (ctx && ctx->running) ctx->cancel = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (ctx) {
            ctx->cancel = true;
            if (ctx->worker.joinable()) ctx->worker.join();
            if (ctx->hFont) DeleteObject(ctx->hFont);
            if (ctx->hBold) DeleteObject(ctx->hBold);
            if (ctx->hBg) DeleteObject(ctx->hBg);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CBatchTranscoderDialog::Show(HWND hwndParent, const std::wstring& initialFile) {
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = BatchWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = SZ_BATCH_CLASS;
    RegisterClassExW(&wc);

    BatchCtx ctx;
    if (!initialFile.empty()) ctx.files.push_back(initialFile);

    int W = 672, H = 516;
    RECT rcP = {};
    if (hwndParent) GetWindowRect(hwndParent, &rcP);
    int x = hwndParent ? (rcP.left + (rcP.right - rcP.left - W) / 2) : CW_USEDEFAULT;
    int y = hwndParent ? (rcP.top + (rcP.bottom - rcP.top - H) / 2) : CW_USEDEFAULT;

    HWND hDlg = CreateWindowExW(WS_EX_DLGMODALFRAME, SZ_BATCH_CLASS,
        L"Batch Transcoder, Remuxer & Lossless Joiner — StarPlayer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, W, H, hwndParent, nullptr, GetModuleHandleW(nullptr), &ctx);
    if (!hDlg) return;

    if (hwndParent) EnableWindow(hwndParent, FALSE);
    MSG msg;
    while (IsWindow(hDlg) && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (hwndParent) {
        EnableWindow(hwndParent, TRUE);
        SetForegroundWindow(hwndParent);
    }
}
