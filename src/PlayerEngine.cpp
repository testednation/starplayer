#include "PlayerEngine.h"
#include <fstream>
#include <sstream>
#include <shlobj.h>
#include <time.h>
#include <filesystem>
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")

static const CLSID CLSID_StdGlobalInterfaceTable_Def = { 0x00000323, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

static int GetGdiplusEncoderClsid(const WCHAR* format, CLSID* pClsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return -1;
    Gdiplus::ImageCodecInfo* pImageCodecInfo = (Gdiplus::ImageCodecInfo*)(malloc(size));
    if (!pImageCodecInfo) return -1;
    Gdiplus::GetImageEncoders(num, size, pImageCodecInfo);
    for (UINT j = 0; j < num; ++j) {
        if (wcscmp(pImageCodecInfo[j].MimeType, format) == 0) {
            *pClsid = pImageCodecInfo[j].Clsid;
            free(pImageCodecInfo);
            return j;
        }
    }
    free(pImageCodecInfo);
    return -1;
}

int CPlayerEngine::ReadStreamCallback(void* opaque, uint8_t* buf, int buf_size) {
    IStream* pStream = (IStream*)opaque;
    if (!pStream) return AVERROR_EOF;
    ULONG bytesRead = 0;
    HRESULT hr = pStream->Read(buf, (ULONG)buf_size, &bytesRead);
    if (FAILED(hr) || bytesRead == 0) {
        return AVERROR_EOF;
    }
    return (int)bytesRead;
}

int64_t CPlayerEngine::SeekStreamCallback(void* opaque, int64_t offset, int whence) {
    IStream* pStream = (IStream*)opaque;
    if (!pStream) return -1;

    if (whence & AVSEEK_SIZE) {
        STATSTG stat = {};
        if (SUCCEEDED(pStream->Stat(&stat, STATFLAG_NONAME))) {
            return (int64_t)stat.cbSize.QuadPart;
        }
        return -1;
    }

    int type = whence & ~(AVSEEK_SIZE | AVSEEK_FORCE);
    DWORD origin = STREAM_SEEK_SET;
    if (type == SEEK_CUR) origin = STREAM_SEEK_CUR;
    else if (type == SEEK_END) origin = STREAM_SEEK_END;

    LARGE_INTEGER liOffset;
    liOffset.QuadPart = offset;
    ULARGE_INTEGER uliNewPos = {};

    HRESULT hr = pStream->Seek(liOffset, origin, &uliNewPos);
    if (FAILED(hr)) {
        return -1;
    }
    return (int64_t)uliNewPos.QuadPart;
}

int CPlayerEngine::ReadMemoryCallback(void* opaque, uint8_t* buf, int buf_size) {
    MemoryFileBuffer* mem = reinterpret_cast<MemoryFileBuffer*>(opaque);
    if (!mem || !mem->data || mem->pos >= (int64_t)mem->size) return AVERROR_EOF;
    int64_t avail = (int64_t)mem->size - mem->pos;
    int toRead = (int)(std::min)((int64_t)buf_size, avail);
    if (toRead <= 0) return AVERROR_EOF;
    memcpy(buf, mem->data + mem->pos, (size_t)toRead);
    mem->pos += toRead;
    return toRead;
}

int64_t CPlayerEngine::SeekMemoryCallback(void* opaque, int64_t offset, int whence) {
    MemoryFileBuffer* mem = reinterpret_cast<MemoryFileBuffer*>(opaque);
    if (!mem || !mem->data) return -1;
    if (whence & AVSEEK_SIZE) {
        return (int64_t)mem->size;
    }
    int type = whence & ~(AVSEEK_SIZE | AVSEEK_FORCE);
    int64_t newPos = mem->pos;
    if (type == SEEK_SET) newPos = offset;
    else if (type == SEEK_CUR) newPos = mem->pos + offset;
    else if (type == SEEK_END) newPos = (int64_t)mem->size + offset;
    else return -1;
    if (newPos < 0) newPos = 0;
    if (newPos > (int64_t)mem->size) newPos = (int64_t)mem->size;
    mem->pos = newPos;
    return newPos;
}

void CPlayerEngine::ReleaseMemoryFileBuffer() {
    if (m_memFile.data) {
        if (m_memFile.locked) {
            VirtualUnlock(m_memFile.data, m_memFile.size);
        }
        VirtualFree(m_memFile.data, 0, MEM_RELEASE);
        m_memFile.data = nullptr;
    }
    m_memFile.size = 0;
    m_memFile.pos = 0;
    m_memFile.locked = false;
    m_memoryPlaybackLoaded = false;
}

void CPlayerEngine::SetJplayConfig(const JplayConfig& cfg, bool reinitAudioIfActive) {
    JplayConfig prev = m_audioRenderer.GetJplayConfig();
    m_audioRenderer.SetJplayConfig(cfg);
    if (reinitAudioIfActive && m_isRunning.load() && m_audioCodecCtx) {
        bool needReinit = (prev.engine != cfg.engine) ||
                          (prev.exclusiveMode != cfg.exclusiveMode) ||
                          (prev.dacLinkHz != cfg.dacLinkHz) ||
                          (prev.upsampleFactor != cfg.upsampleFactor) ||
                          (prev.pinCpuAffinity != cfg.pinCpuAffinity) ||
                          (prev.lockMemoryPages != cfg.lockMemoryPages) ||
                          (prev.ultraTimerRes != cfg.ultraTimerRes);
        if (needReinit) {
            m_audioRenderer.Reinitialize(m_audioCodecCtx->sample_rate,
                                         m_audioCodecCtx->ch_layout.nb_channels);
        }
    }
}

void CPlayerEngine::SetOutputDeviceId(const std::wstring& devId) {
    m_audioRenderer.SetOutputDeviceId(devId);
    if (m_isRunning.load() && m_audioCodecCtx) {
        m_audioRenderer.Reinitialize(m_audioCodecCtx->sample_rate,
                                     m_audioCodecCtx->ch_layout.nb_channels);
    }
}

void CPlayerEngine::ClearRamPrefetch() {
    if (m_prefetchThread.joinable()) m_prefetchThread.join();
    std::lock_guard<std::mutex> lk(m_prefetchMutex);
    if (m_prefetchBuf.data) {
        if (m_prefetchBuf.locked) VirtualUnlock(m_prefetchBuf.data, m_prefetchBuf.size);
        VirtualFree(m_prefetchBuf.data, 0, MEM_RELEASE);
        m_prefetchBuf.data = nullptr;
    }
    m_prefetchBuf.size = 0;
    m_prefetchBuf.pos = 0;
    m_prefetchBuf.locked = false;
    m_prefetchPath.clear();
}

void CPlayerEngine::PrefetchNextFileToRam(const std::wstring& nextPath) {
    JplayConfig cfg = m_audioRenderer.GetJplayConfig();
    if (!cfg.memoryPlayback || nextPath.empty() || nextPath.find(L"://") != std::wstring::npos) return;
    {
        std::lock_guard<std::mutex> lk(m_prefetchMutex);
        if (m_prefetchPath == nextPath && m_prefetchBuf.data) return;
    }
    ClearRamPrefetch();
    int capMb = (std::max)(64, (std::min)(2048, cfg.memoryCapMb));
    bool lockPages = cfg.lockMemoryPages;
    m_prefetchThread = std::thread([this, nextPath, capMb, lockPages]() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        HANDLE hFile = CreateFileW(nextPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER fsz = {};
        int64_t capBytes = (int64_t)capMb * 1024LL * 1024LL;
        if (GetFileSizeEx(hFile, &fsz) && fsz.QuadPart > 0 && fsz.QuadPart <= capBytes) {
            size_t sz = (size_t)fsz.QuadPart;
            uint8_t* ram = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
            if (ram) {
                size_t gotTotal = 0;
                bool ok = true;
                while (gotTotal < sz) {
                    DWORD chunk = (DWORD)(std::min)((size_t)(2 * 1024 * 1024), sz - gotTotal);
                    DWORD got = 0;
                    if (!ReadFile(hFile, ram + gotTotal, chunk, &got, nullptr) || got == 0) { ok = false; break; }
                    gotTotal += got;
                }
                if (ok && gotTotal == sz) {
                    std::lock_guard<std::mutex> lk(m_prefetchMutex);
                    m_prefetchPath = nextPath;
                    m_prefetchBuf.data = ram;
                    m_prefetchBuf.size = sz;
                    m_prefetchBuf.pos = 0;
                    m_prefetchBuf.locked = lockPages ? (VirtualLock(ram, sz) != 0) : false;
                } else {
                    VirtualFree(ram, 0, MEM_RELEASE);
                }
            }
        }
        CloseHandle(hFile);
    });
}

bool CPlayerEngine::GetCoverArtBgra(std::vector<uint8_t>& outBgra, int& outW, int& outH) const {
    std::lock_guard<std::mutex> lk(m_coverMutex);
    if (m_coverBgra.empty() || m_coverW <= 0 || m_coverH <= 0) return false;
    outBgra = m_coverBgra;
    outW = m_coverW;
    outH = m_coverH;
    return true;
}

JplayTelemetry CPlayerEngine::GetJplayTelemetry() const {
    JplayTelemetry t = m_audioRenderer.GetJplayTelemetry();
    t.memoryPlaybackActive = m_memoryPlaybackLoaded;
    t.ramTrackBytes = m_memFile.size;
    if (m_memFile.locked) t.ramPinned = true;
    return t;
}

CPlayerEngine::CPlayerEngine()
    : m_hwnd(NULL), m_dwGitCookie(0), m_fmtCtx(nullptr), m_avioCtx(nullptr), m_avioBuffer(nullptr),
      m_memoryPlaybackLoaded(false),
      m_coverW(0), m_coverH(0),
      m_eofSignaled(false), m_loopAtEof(true),
      m_videoCodecCtx(nullptr), m_audioCodecCtx(nullptr),
      m_videoStreamIdx(-1), m_audioStreamIdx(-1),
      m_swsCtx(nullptr), m_swrCtx(nullptr),
      m_thumbFmt(nullptr), m_thumbCodec(nullptr), m_thumbStream(-1),
      m_peekRunning(false), m_peekNotifyHwnd(nullptr), m_peekStampCounter(0),
      m_currentAudioTrackIndex(0), m_targetAudioTrackIndex(-1),
      m_subtitlesEnabled(true), m_dualSubtitlesEnabled(true), m_activeSubtitleStreamIndex(-1),
      m_isRunning(false), m_isPaused(false),
      m_seekRequested(false), m_seekTargetPts(0),
      m_stepFrameRequest(0), m_loopPointA(-1), m_loopPointB(-1), m_isPalindromeLoop(false),
      m_subtitleSyncOffsetMs(0), m_audioSyncOffsetMs(0),
      m_currentPositionSec(0.0), m_durationSec(0.0),
      m_isMuted(false), m_playbackSpeed(1.0f), m_isStillImage(false),
      m_isOpening(false), m_abortOpen(false), m_openGen(0),
      m_abortWaveform(false),
      m_startTimecodeSec(0.0), m_videoFps(24.0),
      m_hwAccelType(HW_ACCEL_D3D11VA),
      m_hwDeviceCtx(nullptr), m_hwPixFmt(AV_PIX_FMT_NONE) {
    m_videoTimeBase = { 1, 1000 };
    m_audioTimeBase = { 1, 1000 };
}

CPlayerEngine::~CPlayerEngine() {
    CancelPendingOpen();
    ClearRamPrefetch();
    Close();
}

int CPlayerEngine::InterruptCallback(void* opaque) {
    CPlayerEngine* self = static_cast<CPlayerEngine*>(opaque);
    return (self && self->m_abortOpen.load()) ? 1 : 0;
}

void CPlayerEngine::CancelPendingOpen() {
    m_openGen++;
    m_abortOpen = true;
    if (m_openThread.joinable()) {
        m_openThread.join();
    }
    m_abortOpen = false;
    m_isOpening = false;
}

void CPlayerEngine::OpenMediaAsync(const wchar_t* filePath, HWND hwnd, bool autoPlay, UINT completeMsg) {
    std::wstring pathCopy = filePath ? filePath : L"";
    CancelPendingOpen();
    uint64_t myGen = ++m_openGen;
    m_abortOpen = false;
    m_isOpening = true;

    m_openThread = std::thread([this, pathCopy, hwnd, autoPlay, completeMsg, myGen]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(m_openMutex);
            if (!m_abortOpen.load() && m_openGen.load() == myGen) {
                ok = OpenMedia(pathCopy.c_str(), hwnd, autoPlay);
            }
        }
        bool stillCurrent = (!m_abortOpen.load() && m_openGen.load() == myGen);
        if (stillCurrent) {
            m_isOpening = false;
            if (hwnd && IsWindow(hwnd)) {
                PostMessageW(hwnd, completeMsg, ok ? 1 : 0, (LPARAM)(uint32_t)myGen);
            }
        }
        CoUninitialize();
    });
}

void CPlayerEngine::StopWaveformExtraction() {
    m_abortWaveform = true;
    if (m_waveformThread.joinable()) {
        m_waveformThread.join();
    }
    m_abortWaveform = false;
}

void CPlayerEngine::GetTimelineWaveform(std::vector<float>& outPeaks) const {
    std::lock_guard<std::mutex> lk(m_waveformMutex);
    outPeaks = m_timelineWaveform;
}

void CPlayerEngine::StartWaveformExtraction(const std::wstring& path) {
    StopWaveformExtraction();
    {
        std::lock_guard<std::mutex> lk(m_waveformMutex);
        m_timelineWaveform.clear();
    }
    if (path.empty() || path.find(L"://") != std::wstring::npos || m_audioStreamIdx < 0 || m_durationSec <= 0.5) {
        return;
    }

    m_abortWaveform = false;
    double dur = m_durationSec.load();
    m_waveformThread = std::thread([this, path, dur]() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        char utf8Path[MAX_PATH * 4] = {};
        WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, utf8Path, sizeof(utf8Path), nullptr, nullptr);

        AVFormatContext* fmt = nullptr;
        if (avformat_open_input(&fmt, utf8Path, nullptr, nullptr) < 0) return;
        if (avformat_find_stream_info(fmt, nullptr) < 0) {
            avformat_close_input(&fmt);
            return;
        }

        int aIdx = -1;
        for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
            if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                aIdx = (int)i;
                break;
            }
        }
        if (aIdx < 0) {
            avformat_close_input(&fmt);
            return;
        }

        const AVCodec* dec = avcodec_find_decoder(fmt->streams[aIdx]->codecpar->codec_id);
        AVCodecContext* ctx = dec ? avcodec_alloc_context3(dec) : nullptr;
        if (!ctx || avcodec_parameters_to_context(ctx, fmt->streams[aIdx]->codecpar) < 0 || avcodec_open2(ctx, dec, nullptr) < 0) {
            if (ctx) avcodec_free_context(&ctx);
            avformat_close_input(&fmt);
            return;
        }

        const int BUCKETS = 256;
        std::vector<float> peaks(BUCKETS, 0.0f);
        AVPacket* pkt = av_packet_alloc();
        AVFrame* frm = av_frame_alloc();
        AVRational tb = fmt->streams[aIdx]->time_base;

        // Sample up to 256 evenly spaced seek points for fast extraction even on 2-hour movies
        for (int b = 0; b < BUCKETS && !m_abortWaveform.load(); ++b) {
            double tSec = (dur * (b + 0.5)) / (double)BUCKETS;
            int64_t ts = (int64_t)(tSec * AV_TIME_BASE);
            if (av_seek_frame(fmt, -1, ts, AVSEEK_FLAG_BACKWARD) < 0) continue;
            avcodec_flush_buffers(ctx);

            float bucketPeak = 0.0f;
            int decodedFrames = 0;
            int readLimit = 40;
            while (readLimit-- > 0 && decodedFrames < 3 && !m_abortWaveform.load()) {
                if (av_read_frame(fmt, pkt) < 0) break;
                if (pkt->stream_index == aIdx) {
                    if (avcodec_send_packet(ctx, pkt) == 0) {
                        while (avcodec_receive_frame(ctx, frm) == 0) {
                            decodedFrames++;
                            int n = frm->nb_samples;
                            if (n > 0 && frm->data[0]) {
                                if (frm->format == AV_SAMPLE_FMT_FLTP) {
                                    const float* p = reinterpret_cast<const float*>(frm->data[0]);
                                    for (int s = 0; s < n; s += 4) {
                                        float v = fabsf(p[s]);
                                        if (v > bucketPeak) bucketPeak = v;
                                    }
                                } else if (frm->format == AV_SAMPLE_FMT_FLT) {
                                    const float* p = reinterpret_cast<const float*>(frm->data[0]);
                                    int ch = (std::max)(1, frm->ch_layout.nb_channels);
                                    for (int s = 0; s < n; s += 4) {
                                        float v = fabsf(p[s * ch]);
                                        if (v > bucketPeak) bucketPeak = v;
                                    }
                                } else if (frm->format == AV_SAMPLE_FMT_S16P) {
                                    const int16_t* p = reinterpret_cast<const int16_t*>(frm->data[0]);
                                    for (int s = 0; s < n; s += 4) {
                                        float v = fabsf((float)p[s] / 32768.0f);
                                        if (v > bucketPeak) bucketPeak = v;
                                    }
                                } else if (frm->format == AV_SAMPLE_FMT_S16) {
                                    const int16_t* p = reinterpret_cast<const int16_t*>(frm->data[0]);
                                    int ch = (std::max)(1, frm->ch_layout.nb_channels);
                                    for (int s = 0; s < n; s += 4) {
                                        float v = fabsf((float)p[s * ch] / 32768.0f);
                                        if (v > bucketPeak) bucketPeak = v;
                                    }
                                }
                            }
                            av_frame_unref(frm);
                        }
                    }
                }
                av_packet_unref(pkt);
            }
            peaks[b] = (std::min)(1.0f, bucketPeak);
            if ((b & 15) == 15) {
                std::lock_guard<std::mutex> lk(m_waveformMutex);
                m_timelineWaveform = peaks;
            }
        }

        if (!m_abortWaveform.load()) {
            // Normalize gently so quiet tracks still show clear silhouette
            float maxP = 0.05f;
            for (float v : peaks) if (v > maxP) maxP = v;
            for (float& v : peaks) v = (std::min)(1.0f, v / maxP);
            std::lock_guard<std::mutex> lk(m_waveformMutex);
            m_timelineWaveform = std::move(peaks);
        }

        av_frame_free(&frm);
        av_packet_free(&pkt);
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
    });
}

bool CPlayerEngine::OpenMedia(const wchar_t* filePath, HWND hwnd, bool autoPlay) {
    Close();
    m_filePath = filePath ? filePath : L"";
    m_hwnd = hwnd;
    m_pStream.Reset();
    LoadExternalSubtitles(m_filePath);
    if (!m_subtitles.empty()) {
        m_activeSubtitleStreamIndex = 0;
        m_subtitlesEnabled = true;
    }
    return InitStreamsAndStart(autoPlay);
}

bool CPlayerEngine::OpenMediaStream(IStream* pStream, HWND hwnd, bool autoPlay) {
    Close();
    m_filePath.clear();
    m_hwnd = hwnd;
    m_pStream = pStream;

    if (m_pStream) {
        ComPtr<IGlobalInterfaceTable> git;
        if (SUCCEEDED(CoCreateInstance(CLSID_StdGlobalInterfaceTable_Def, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&git)))) {
            git->RegisterInterfaceInGlobal(m_pStream.Get(), __uuidof(IStream), &m_dwGitCookie);
        }
    }
    return InitStreamsAndStart(autoPlay);
}

static void ParseAssTagsAndClean(const std::string& rawUtf8, std::string& outCleanUtf8,
                                 bool& outHasColor, COLORREF& outColor, int& outAlign) {
    outHasColor = false;
    outColor = RGB(255, 255, 255);
    outAlign = 2;
    outCleanUtf8.clear();
    outCleanUtf8.reserve(rawUtf8.size());

    for (size_t i = 0; i < rawUtf8.size(); ++i) {
        if (rawUtf8[i] == '{') {
            size_t close = rawUtf8.find('}', i + 1);
            if (close != std::string::npos) {
                std::string tags = rawUtf8.substr(i + 1, close - i - 1);
                // Extract ASS primary color {\c&HBBGGRR&} or {\1c&HBBGGRR&}
                size_t cPos = tags.find("\\1c&H");
                int skipLen = 5;
                if (cPos == std::string::npos) {
                    cPos = tags.find("\\c&H");
                    skipLen = 4;
                }
                if (cPos != std::string::npos && cPos + skipLen + 6 <= tags.size()) {
                    unsigned int bgr = 0;
                    if (sscanf_s(tags.c_str() + cPos + skipLen, "%6x", &bgr) == 1) {
                        BYTE b = (BYTE)((bgr >> 16) & 0xFF);
                        BYTE g = (BYTE)((bgr >> 8) & 0xFF);
                        BYTE r = (BYTE)(bgr & 0xFF);
                        outColor = RGB(r, g, b);
                        outHasColor = true;
                    }
                }
                // Extract alignment {\an1..\an9}
                size_t aPos = tags.find("\\an");
                if (aPos != std::string::npos && aPos + 3 < tags.size() &&
                    tags[aPos + 3] >= '1' && tags[aPos + 3] <= '9') {
                    outAlign = tags[aPos + 3] - '0';
                }
                i = close;
                continue;
            }
        } else if (rawUtf8[i] == '\\' && i + 1 < rawUtf8.size() && (rawUtf8[i + 1] == 'N' || rawUtf8[i + 1] == 'n')) {
            outCleanUtf8.push_back('\n');
            i++;
            continue;
        }
        outCleanUtf8.push_back(rawUtf8[i]);
    }
}

bool CPlayerEngine::ParseSubtitleFileInternal(const std::wstring& subPath, std::vector<SubtitleItem>& parsedSubs) {
    if (subPath.empty()) return false;
    std::ifstream file(subPath.c_str());
    if (!file.is_open()) return false;

    std::wstring ext = std::filesystem::path(subPath).extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    bool isAss = (ext == L".ass" || ext == L".ssa");

    std::string line;
    if (isAss) {
        while (std::getline(file, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("Dialogue:", 0) != 0) continue;
            // Format: Dialogue: Layer,Start,End,Style,Name,MarginL,MarginR,MarginV,Effect,Text
            std::vector<std::string> fields;
            size_t start = 9;
            for (int f = 0; f < 9; ++f) {
                size_t comma = line.find(',', start);
                if (comma == std::string::npos) break;
                fields.push_back(line.substr(start, comma - start));
                start = comma + 1;
            }
            if (fields.size() < 9 || start >= line.size()) continue;
            std::string rawText = line.substr(start);

            int sh = 0, sm = 0, ss = 0, scs = 0, eh = 0, em = 0, es = 0, ecs = 0;
            if (sscanf_s(fields[1].c_str(), "%d:%d:%d.%d", &sh, &sm, &ss, &scs) >= 3 &&
                sscanf_s(fields[2].c_str(), "%d:%d:%d.%d", &eh, &em, &es, &ecs) >= 3) {
                int64_t startMs = ((int64_t)sh * 3600 + (int64_t)sm * 60 + ss) * 1000 + scs * 10;
                int64_t endMs   = ((int64_t)eh * 3600 + (int64_t)em * 60 + es) * 1000 + ecs * 10;
                std::string cleanUtf8;
                bool hasColor = false;
                COLORREF clr = RGB(255, 255, 255);
                int align = 2;
                ParseAssTagsAndClean(rawText, cleanUtf8, hasColor, clr, align);

                int wlen = MultiByteToWideChar(CP_UTF8, 0, cleanUtf8.c_str(), -1, nullptr, 0);
                if (wlen > 1) {
                    std::wstring wText(wlen - 1, 0);
                    MultiByteToWideChar(CP_UTF8, 0, cleanUtf8.c_str(), -1, &wText[0], wlen);
                    SubtitleItem item;
                    item.startMs = startMs;
                    item.endMs = endMs;
                    item.text = std::move(wText);
                    item.hasColor = hasColor;
                    item.color = clr;
                    item.alignment = align;
                    parsedSubs.push_back(std::move(item));
                }
            }
        }
    } else {
        while (std::getline(file, line)) {
            if (line.empty() || line.find("-->") == std::string::npos) continue;
            int sh = 0, sm = 0, ss = 0, sms = 0, eh = 0, em = 0, es = 0, ems = 0;
            char sep1 = 0, sep2 = 0;
            int matched = sscanf_s(line.c_str(), "%d:%d:%d%c%d --> %d:%d:%d%c%d",
                                   &sh, &sm, &ss, &sep1, 1, &sms,
                                   &eh, &em, &es, &sep2, 1, &ems);
            if (matched >= 8) {
                int64_t startMs = ((int64_t)sh * 3600 + (int64_t)sm * 60 + ss) * 1000 + sms;
                int64_t endMs = ((int64_t)eh * 3600 + (int64_t)em * 60 + es) * 1000 + ems;

                std::string subTextUtf8;
                while (std::getline(file, line)) {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (line.empty()) break;
                    if (!subTextUtf8.empty()) subTextUtf8 += "\n";
                    subTextUtf8 += line;
                }

                std::string cleanUtf8;
                bool hasColor = false;
                COLORREF clr = RGB(255, 255, 255);
                int align = 2;
                ParseAssTagsAndClean(subTextUtf8, cleanUtf8, hasColor, clr, align);

                int wlen = MultiByteToWideChar(CP_UTF8, 0, cleanUtf8.c_str(), -1, nullptr, 0);
                if (wlen > 1) {
                    std::wstring wText(wlen - 1, 0);
                    MultiByteToWideChar(CP_UTF8, 0, cleanUtf8.c_str(), -1, &wText[0], wlen);
                    SubtitleItem item;
                    item.startMs = startMs;
                    item.endMs = endMs;
                    item.text = std::move(wText);
                    item.hasColor = hasColor;
                    item.color = clr;
                    item.alignment = align;
                    parsedSubs.push_back(std::move(item));
                }
            }
        }
    }
    return !parsedSubs.empty();
}

bool CPlayerEngine::LoadSubtitleFile(const std::wstring& subPath) {
    std::vector<SubtitleItem> parsedSubs;
    if (ParseSubtitleFileInternal(subPath, parsedSubs)) {
        std::lock_guard<std::mutex> lock(m_subMutex);
        m_subtitles = std::move(parsedSubs);
        m_subtitlesEnabled = true;
        LogDebug(L"Loaded %zu external subtitles from %s", m_subtitles.size(), subPath.c_str());
        return true;
    }
    return false;
}

bool CPlayerEngine::LoadSecondarySubtitleFile(const std::wstring& subPath) {
    std::vector<SubtitleItem> parsedSubs;
    if (ParseSubtitleFileInternal(subPath, parsedSubs)) {
        std::lock_guard<std::mutex> lock(m_subMutex);
        m_subtitlesSecondary = std::move(parsedSubs);
        m_dualSubtitlesEnabled = true;
        LogDebug(L"Loaded %zu secondary subtitles from %s", m_subtitlesSecondary.size(), subPath.c_str());
        return true;
    }
    return false;
}

void CPlayerEngine::ClearSecondarySubtitles() {
    std::lock_guard<std::mutex> lock(m_subMutex);
    m_subtitlesSecondary.clear();
}

void CPlayerEngine::LoadExternalSubtitles(const std::wstring& mediaPath) {
    if (mediaPath.empty()) return;
    size_t dotPos = mediaPath.find_last_of(L'.');
    std::wstring base = (dotPos != std::wstring::npos) ? mediaPath.substr(0, dotPos) : mediaPath;

    std::vector<std::wstring> candidates = {
        base + L".srt",
        base + L".en.srt",
        base + L".eng.srt",
        base + L".vtt",
        base + L".ass",
        base + L".sub"
    };

    for (const auto& cand : candidates) {
        if (std::filesystem::exists(cand)) {
            if (LoadSubtitleFile(cand)) return;
        }
    }
}

// ---------------- .lrc Synced Lyrics ----------------
bool CPlayerEngine::LoadLyricsFile(const std::wstring& lrcPath) {
    if (lrcPath.empty()) return false;
    std::ifstream file(lrcPath.c_str(), std::ios::binary);
    if (!file.is_open()) return false;

    std::vector<LrcLine> parsed;
    int64_t offsetMs = 0;
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        // Global offset tag [offset:+/-ms]
        size_t tagPos = line.find("[offset:");
        if (tagPos != std::string::npos) {
            offsetMs = _atoi64(line.c_str() + tagPos + 8);
            continue;
        }

        // Collect all leading [mm:ss.xx] stamps (a line may carry several)
        std::vector<int64_t> stamps;
        size_t pos = 0;
        while (pos < line.size() && line[pos] == '[') {
            size_t close = line.find(']', pos);
            if (close == std::string::npos) break;
            int mm = 0, ss = 0, xx = 0;
            char dot = 0;
            if (sscanf_s(line.c_str() + pos + 1, "%d:%d%c%d", &mm, &ss, &dot, 1, &xx) >= 2) {
                int64_t ms = ((int64_t)mm * 60 + ss) * 1000;
                // .xx may be centiseconds (2 digits) or milliseconds (3)
                if (close - pos > 7) ms *= 10; // 3-digit fraction
                ms += xx;
                stamps.push_back(ms);
            }
            pos = close + 1;
        }
        if (stamps.empty()) continue;

        std::string textUtf8 = line.substr(pos);
        int wlen = MultiByteToWideChar(CP_UTF8, 0, textUtf8.c_str(), -1, nullptr, 0);
        std::wstring wText;
        if (wlen > 1) {
            wText.resize(wlen - 1);
            MultiByteToWideChar(CP_UTF8, 0, textUtf8.c_str(), -1, &wText[0], wlen);
        }
        for (int64_t t : stamps)
            parsed.push_back({ t + offsetMs, wText });
    }

    if (parsed.empty()) return false;
    std::sort(parsed.begin(), parsed.end(),
              [](const LrcLine& a, const LrcLine& b) { return a.timeMs < b.timeMs; });
    std::lock_guard<std::mutex> lock(m_lyricsMutex);
    m_lyrics = std::move(parsed);
    LogDebug(L"Loaded %zu lyric lines from %s", m_lyrics.size(), lrcPath.c_str());
    return true;
}

void CPlayerEngine::GetCurrentLyric(std::wstring& cur, std::wstring& next) {
    cur.clear();
    next.clear();
    std::lock_guard<std::mutex> lock(m_lyricsMutex);
    if (m_lyrics.empty()) return;
    int64_t posMs = (int64_t)(m_currentPositionSec.load() * 1000.0);
    size_t idx = m_lyrics.size();
    for (size_t i = 0; i < m_lyrics.size(); i++) {
        if (m_lyrics[i].timeMs <= posMs) idx = i;
        else break;
    }
    if (idx < m_lyrics.size()) {
        // Only show a line while it is current (up to 3 s of slack past the next)
        cur = m_lyrics[idx].text;
        if (idx + 1 < m_lyrics.size())
            next = m_lyrics[idx + 1].text;
    }
}

std::wstring CPlayerEngine::GetCurrentSubtitle() {
    std::wstring txt;
    bool hc = false;
    COLORREF clr = RGB(255, 255, 255);
    GetCurrentSubtitleStyled(txt, hc, clr);
    return txt;
}

bool CPlayerEngine::GetCurrentSubtitleStyled(std::wstring& outText, bool& outHasColor, COLORREF& outColor) {
    outText.clear();
    outHasColor = false;
    outColor = RGB(255, 255, 255);
    if (!m_subtitlesEnabled.load()) return false;
    std::lock_guard<std::mutex> lock(m_subMutex);
    int64_t curMs = (int64_t)(m_currentPositionSec.load() * 1000.0) + m_subtitleSyncOffsetMs.load();
    for (const auto& item : m_subtitles) {
        if (curMs >= item.startMs && curMs <= item.endMs) {
            outText = item.text;
            outHasColor = item.hasColor;
            outColor = item.color;
            return true;
        }
    }
    return false;
}

std::wstring CPlayerEngine::GetCurrentSecondarySubtitle() {
    if (!m_subtitlesEnabled.load() || !m_dualSubtitlesEnabled.load()) return L"";
    std::lock_guard<std::mutex> lock(m_subMutex);
    int64_t curMs = (int64_t)(m_currentPositionSec.load() * 1000.0) + m_subtitleSyncOffsetMs.load();
    for (const auto& item : m_subtitlesSecondary) {
        if (curMs >= item.startMs && curMs <= item.endMs) {
            return item.text;
        }
    }
    return L"";
}

void CPlayerEngine::ToggleSubtitles() {
    m_subtitlesEnabled = !m_subtitlesEnabled.load();
}

bool CPlayerEngine::InitStreamsAndStart(bool autoPlay) {
    m_fmtCtx = avformat_alloc_context();
    if (!m_fmtCtx) return false;
    m_fmtCtx->interrupt_callback.callback = &CPlayerEngine::InterruptCallback;
    m_fmtCtx->interrupt_callback.opaque = this;

    if (m_pStream) {
        size_t bufferSize = 64 * 1024;
        m_avioBuffer = (uint8_t*)av_malloc(bufferSize);
        LARGE_INTEGER zero = {};
        m_pStream->Seek(zero, STREAM_SEEK_SET, nullptr);
        m_avioCtx = avio_alloc_context(
            m_avioBuffer, (int)bufferSize, 0,
            m_pStream.Get(),
            &CPlayerEngine::ReadStreamCallback,
            nullptr,
            &CPlayerEngine::SeekStreamCallback);
        m_fmtCtx->pb = m_avioCtx;
        m_fmtCtx->flags |= AVFMT_FLAG_CUSTOM_IO;

        if (avformat_open_input(&m_fmtCtx, nullptr, nullptr, nullptr) < 0) {
            CleanupFFmpeg();
            return false;
        }
    } else {
        JplayConfig jCfg = m_audioRenderer.GetJplayConfig();
        bool loadedToRam = false;
        if (jCfg.memoryPlayback && !m_filePath.empty() && m_filePath.find(L"://") == std::wstring::npos) {
            // Check if already pre-fetched into RAM for zero-gap playback!
            {
                std::lock_guard<std::mutex> lk(m_prefetchMutex);
                if (m_prefetchBuf.data && m_prefetchPath == m_filePath) {
                    m_memFile = m_prefetchBuf;
                    m_memFile.pos = 0;
                    m_prefetchBuf = {};
                    m_prefetchPath.clear();
                    m_memoryPlaybackLoaded = true;
                    loadedToRam = true;
                }
            }
            HANDLE hFile = loadedToRam ? INVALID_HANDLE_VALUE :
                           CreateFileW(m_filePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (hFile != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER fsz = {};
                int64_t capBytes = (int64_t)(std::max)(64, (std::min)(2048, jCfg.memoryCapMb)) * 1024LL * 1024LL;
                if (GetFileSizeEx(hFile, &fsz) && fsz.QuadPart > 0 && fsz.QuadPart <= capBytes) {
                    size_t sz = (size_t)fsz.QuadPart;
                    uint8_t* ramBuf = reinterpret_cast<uint8_t*>(
                        VirtualAlloc(nullptr, sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
                    if (ramBuf) {
                        size_t totalRead = 0;
                        bool readOk = true;
                        while (totalRead < sz) {
                            DWORD chunk = (DWORD)(std::min)((size_t)(4 * 1024 * 1024), sz - totalRead);
                            DWORD got = 0;
                            if (!ReadFile(hFile, ramBuf + totalRead, chunk, &got, nullptr) || got == 0) {
                                readOk = false;
                                break;
                            }
                            totalRead += got;
                        }
                        if (readOk && totalRead == sz) {
                            m_memFile.data = ramBuf;
                            m_memFile.size = sz;
                            m_memFile.pos = 0;
                            m_memFile.locked = jCfg.lockMemoryPages ? (VirtualLock(ramBuf, sz) != 0) : false;
                            m_memoryPlaybackLoaded = true;
                            loadedToRam = true;
                        } else {
                            VirtualFree(ramBuf, 0, MEM_RELEASE);
                        }
                    }
                }
                CloseHandle(hFile);
            }
        }

        if (loadedToRam) {
            size_t bufferSize = 64 * 1024;
            m_avioBuffer = (uint8_t*)av_malloc(bufferSize);
            m_avioCtx = avio_alloc_context(
                m_avioBuffer, (int)bufferSize, 0,
                &m_memFile,
                &CPlayerEngine::ReadMemoryCallback,
                nullptr,
                &CPlayerEngine::SeekMemoryCallback);
            m_fmtCtx->pb = m_avioCtx;
            m_fmtCtx->flags |= AVFMT_FLAG_CUSTOM_IO;
            if (avformat_open_input(&m_fmtCtx, nullptr, nullptr, nullptr) < 0) {
                CleanupFFmpeg();
                return false;
            }
        } else {
            char utf8Path[MAX_PATH * 4] = {};
            WideCharToMultiByte(CP_UTF8, 0, m_filePath.c_str(), -1, utf8Path, sizeof(utf8Path), nullptr, nullptr);
            if (avformat_open_input(&m_fmtCtx, utf8Path, nullptr, nullptr) < 0) {
                CleanupFFmpeg();
                return false;
            }
        }
    }

    if (avformat_find_stream_info(m_fmtCtx, nullptr) < 0) {
        CleanupFFmpeg();
        return false;
    }

    if (m_fmtCtx->duration != AV_NOPTS_VALUE) {
        m_durationSec = (double)m_fmtCtx->duration / AV_TIME_BASE;
    }

    m_audioStreams.clear();
    m_subtitleStreams.clear();
    m_videoStreamIdx = -1;
    m_audioStreamIdx = -1;

    for (unsigned int i = 0; i < m_fmtCtx->nb_streams; i++) {
        AVStream* stream = m_fmtCtx->streams[i];
        if (stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && m_videoStreamIdx < 0) {
            const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
            if (codec) {
                m_videoCodecCtx = avcodec_alloc_context3(codec);
                avcodec_parameters_to_context(m_videoCodecCtx, stream->codecpar);

                // Hardware Acceleration init
                m_hwDeviceCtx = nullptr;
                m_hwPixFmt = AV_PIX_FMT_NONE;
                m_hwFallbackToSw = false;

                if (m_hwAccelType == HW_ACCEL_D3D11VA) {
                    int hwRet = av_hwdevice_ctx_create(&m_hwDeviceCtx, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0);
                    if (hwRet >= 0) {
                        m_hwPixFmt = AV_PIX_FMT_D3D11;
                        LogDebug(L"Hardware acceleration: D3D11VA ready");
                    } else {
                        hwRet = av_hwdevice_ctx_create(&m_hwDeviceCtx, AV_HWDEVICE_TYPE_DXVA2, nullptr, nullptr, 0);
                        if (hwRet >= 0) {
                            m_hwPixFmt = AV_PIX_FMT_DXVA2_VLD;
                            LogDebug(L"Hardware acceleration: DXVA2 fallback ready");
                        }
                    }
                } else if (m_hwAccelType == HW_ACCEL_DXVA2) {
                    int hwRet = av_hwdevice_ctx_create(&m_hwDeviceCtx, AV_HWDEVICE_TYPE_DXVA2, nullptr, nullptr, 0);
                    if (hwRet >= 0) {
                        m_hwPixFmt = AV_PIX_FMT_DXVA2_VLD;
                        LogDebug(L"Hardware acceleration: DXVA2 ready");
                    }
                } else {
                    LogDebug(L"Hardware acceleration: Disabled (Software decoding)");
                }

                if (m_hwDeviceCtx) {
                    m_videoCodecCtx->opaque = this;
                    m_videoCodecCtx->get_format = CPlayerEngine::GetHwFormat;
                    m_videoCodecCtx->hw_device_ctx = av_buffer_ref(m_hwDeviceCtx);
                }

                if (avcodec_open2(m_videoCodecCtx, codec, nullptr) == 0) {
                    m_videoStreamIdx = i;
                    m_videoTimeBase = stream->time_base;
                }
            }
        }
        else if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            m_audioStreams.push_back(i);
        }
        else if (stream->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            m_subtitleStreams.push_back(i);
        }
    }

    // Open first audio stream by default
    if (!m_audioStreams.empty()) {
        m_currentAudioTrackIndex = 0;
        int aIdx = m_audioStreams[0];
        AVStream* aStream = m_fmtCtx->streams[aIdx];
        const AVCodec* aCodec = avcodec_find_decoder(aStream->codecpar->codec_id);
        if (aCodec) {
            m_audioCodecCtx = avcodec_alloc_context3(aCodec);
            avcodec_parameters_to_context(m_audioCodecCtx, aStream->codecpar);
            if (avcodec_open2(m_audioCodecCtx, aCodec, nullptr) == 0) {
                m_audioStreamIdx = aIdx;
                m_audioTimeBase = aStream->time_base;
            }
        }
    }

    // Extract container chapters
    {
        std::lock_guard<std::mutex> lock(m_markerMutex);
        m_chapters.clear();
        m_bookmarks.clear();
        {
            std::lock_guard<std::mutex> lyrLock(m_lyricsMutex);
            m_lyrics.clear();
        }
        if (m_fmtCtx && m_fmtCtx->nb_chapters > 0) {
            for (unsigned int i = 0; i < m_fmtCtx->nb_chapters; ++i) {
                AVChapter* ch = m_fmtCtx->chapters[i];
                ChapterInfo info;
                info.startSec = ch->start * av_q2d(ch->time_base);
                info.endSec = ch->end * av_q2d(ch->time_base);
                AVDictionaryEntry* tag = av_dict_get(ch->metadata, "title", nullptr, 0);
                if (tag && tag->value) {
                    int wlen = MultiByteToWideChar(CP_UTF8, 0, tag->value, -1, nullptr, 0);
                    std::vector<wchar_t> wbuf(wlen);
                    MultiByteToWideChar(CP_UTF8, 0, tag->value, -1, wbuf.data(), wlen);
                    info.title = wbuf.data();
                } else {
                    wchar_t tb[32]; swprintf_s(tb, L"Chapter %u", i + 1);
                    info.title = tb;
                }
                m_chapters.push_back(info);
            }
        }
    }

    m_videoRenderer.Initialize(m_hwnd);
    if (m_videoCodecCtx) {
        m_videoRenderer.SetVideoDimensions(m_videoCodecCtx->width, m_videoCodecCtx->height);
    }

    if (m_audioCodecCtx) {
        m_audioRenderer.Initialize(m_audioCodecCtx->sample_rate, m_audioCodecCtx->ch_layout.nb_channels);
        m_audioRenderer.SetMuted(m_isMuted);
    }

    // Parse ReplayGain / EBU R128 tags for automatic consistent loudness
    {
        float trackDb = 0.0f, albumDb = 0.0f;
        auto parseRgTag = [&](const char* key, float& outDb) {
            auto scanDict = [&](AVDictionary* d) -> bool {
                if (!d) return false;
                AVDictionaryEntry* e = av_dict_get(d, key, nullptr, 0);
                if (e && e->value && e->value[0]) {
                    float v = (float)atof(e->value);
                    if (strncmp(key, "R128_", 5) == 0) v = v / 256.0f; // Q7.8 fixed-point dB
                    outDb = v;
                    return true;
                }
                return false;
            };
            if (m_fmtCtx && scanDict(m_fmtCtx->metadata)) return;
            if (m_fmtCtx && m_audioStreamIdx >= 0 && scanDict(m_fmtCtx->streams[m_audioStreamIdx]->metadata)) return;
        };
        parseRgTag("REPLAYGAIN_TRACK_GAIN", trackDb);
        parseRgTag("REPLAYGAIN_ALBUM_GAIN", albumDb);
        if (trackDb == 0.0f) parseRgTag("R128_TRACK_GAIN", trackDb);
        if (albumDb == 0.0f) parseRgTag("R128_ALBUM_GAIN", albumDb);
        m_audioRenderer.SetTrackReplayGainDb(trackDb, albumDb);
    }

    // Extract embedded album cover art (AV_DISPOSITION_ATTACHED_PIC -> 64x64 BGRA)
    {
        std::lock_guard<std::mutex> lk(m_coverMutex);
        m_coverBgra.clear();
        m_coverW = 0;
        m_coverH = 0;
        if (m_fmtCtx) {
            for (unsigned int i = 0; i < m_fmtCtx->nb_streams; ++i) {
                AVStream* st = m_fmtCtx->streams[i];
                if ((st->disposition & AV_DISPOSITION_ATTACHED_PIC) && st->attached_pic.data && st->attached_pic.size > 0) {
                    const AVCodec* picDec = avcodec_find_decoder(st->codecpar->codec_id);
                    AVCodecContext* pCtx = picDec ? avcodec_alloc_context3(picDec) : nullptr;
                    if (pCtx && avcodec_parameters_to_context(pCtx, st->codecpar) >= 0 && avcodec_open2(pCtx, picDec, nullptr) == 0) {
                        if (avcodec_send_packet(pCtx, &st->attached_pic) == 0) {
                            AVFrame* pFrm = av_frame_alloc();
                            if (pFrm && avcodec_receive_frame(pCtx, pFrm) == 0 && pFrm->width > 0 && pFrm->height > 0) {
                                const int cw = 64, ch = 64;
                                SwsContext* cSws = sws_getContext(pFrm->width, pFrm->height, (AVPixelFormat)pFrm->format,
                                                                  cw, ch, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
                                if (cSws) {
                                    m_coverBgra.resize((size_t)cw * ch * 4);
                                    uint8_t* dst[4] = { m_coverBgra.data(), nullptr, nullptr, nullptr };
                                    int dstStride[4] = { cw * 4, 0, 0, 0 };
                                    sws_scale(cSws, pFrm->data, pFrm->linesize, 0, pFrm->height, dst, dstStride);
                                    m_coverW = cw;
                                    m_coverH = ch;
                                    sws_freeContext(cSws);
                                }
                            }
                            if (pFrm) av_frame_free(&pFrm);
                        }
                    }
                    if (pCtx) avcodec_free_context(&pCtx);
                    break;
                }
            }
        }
    }
    m_eofSignaled = false;

    // Extract SMPTE timecode & reel metadata (MXF / MOV / ProRes / MP4)
    m_startTimecodeStr.clear();
    m_reelName.clear();
    m_startTimecodeSec = 0.0;
    m_videoFps = 24.0;
    if (m_videoStreamIdx >= 0 && m_fmtCtx) {
        AVStream* vs = m_fmtCtx->streams[m_videoStreamIdx];
        AVRational r = (vs->avg_frame_rate.num > 0 && vs->avg_frame_rate.den > 0) ? vs->avg_frame_rate : vs->r_frame_rate;
        if (r.num > 0 && r.den > 0) {
            double f = av_q2d(r);
            if (f >= 1.0 && f <= 240.0) m_videoFps = f;
        }
    }
    if (m_fmtCtx) {
        auto findTag = [&](const char* key) -> std::string {
            AVDictionaryEntry* e = av_dict_get(m_fmtCtx->metadata, key, nullptr, 0);
            if (e && e->value && e->value[0]) return e->value;
            for (unsigned int i = 0; i < m_fmtCtx->nb_streams; ++i) {
                e = av_dict_get(m_fmtCtx->streams[i]->metadata, key, nullptr, 0);
                if (e && e->value && e->value[0]) return e->value;
            }
            return {};
        };
        std::string tc = findTag("timecode");
        if (!tc.empty()) {
            m_startTimecodeStr = Utf8ToWide(tc.c_str());
            int hh = 0, mm = 0, ss = 0, ff = 0;
            char sep = ':';
            if (sscanf_s(tc.c_str(), "%d:%d:%d%c%d", &hh, &mm, &ss, &sep, 1, &ff) >= 4) {
                m_startTimecodeSec = hh * 3600.0 + mm * 60.0 + ss + (m_videoFps > 0.0 ? (ff / m_videoFps) : 0.0);
            }
        }
        std::string reel = findTag("reel_name");
        if (reel.empty()) reel = findTag("material_package_name");
        if (!reel.empty()) m_reelName = Utf8ToWide(reel.c_str());
    }

    // Detect still image mode (single-frame WebP/AVIF/HEIC/JXL/PNG/JPG/BMP/PSD/EXR/QOI/DDS/Camera RAW)
    m_isStillImage = false;
    if (m_videoStreamIdx >= 0 && m_audioStreamIdx < 0) {
        AVStream* vs = m_fmtCtx->streams[m_videoStreamIdx];
        std::wstring ext = std::filesystem::path(m_filePath).extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        bool knownStillExt = (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" ||
                              ext == L".tif" || ext == L".tiff" || ext == L".heic" || ext == L".heif" ||
                              ext == L".avif" || ext == L".jxl" || ext == L".psd" || ext == L".exr" ||
                              ext == L".qoi" || ext == L".dds" || ext == L".tga" || ext == L".hdr" ||
                              ext == L".dng" || ext == L".cr2" || ext == L".cr3" || ext == L".nef" ||
                              ext == L".arw" || ext == L".raf" || ext == L".orf" || ext == L".rw2");
        if (knownStillExt || (m_durationSec.load() <= 0.05 && vs && vs->nb_frames <= 1)) {
            m_isStillImage = true;
            autoPlay = false; // Still images render their single frame and stay crisp/idle
        }
    }

    m_isRunning = true;
    m_isPaused = !autoPlay;
    // When opening paused (autoPlay == false), decode a single poster frame and stay idle
    // so Explorer / Windows never hangs from eager audio+video decoding on file selection.
    m_stepFrameRequest = (!autoPlay && m_videoStreamIdx >= 0) ? 1 : 0;
    m_decodeThread = std::thread(&CPlayerEngine::DecodeLoop, this);
    if (!m_isStillImage && m_audioStreamIdx >= 0 && !m_filePath.empty() && !m_memoryPlaybackLoaded) {
        StartWaveformExtraction(m_filePath);
    }
    return true;
}

int CPlayerEngine::CycleAudioTrack() {
    if (m_audioStreams.size() <= 1) return 1;
    int nextTrack = (m_currentAudioTrackIndex + 1) % (int)m_audioStreams.size();
    m_targetAudioTrackIndex = nextTrack;
    m_cvWake.notify_all();
    return nextTrack + 1; // 1-based track number for OSD
}

std::wstring CPlayerEngine::CycleSubtitleStream() {
    std::vector<int> modes; // -1: Off, 0: External, 1..N: Embedded streams
    modes.push_back(-1);
    if (!m_subtitles.empty()) {
        modes.push_back(0);
    }
    for (size_t i = 0; i < m_subtitleStreams.size(); i++) {
        modes.push_back((int)i + 1);
    }

    if (modes.size() <= 1) {
        return L"No Subtitle Tracks Found";
    }

    int curPos = 0;
    for (size_t i = 0; i < modes.size(); i++) {
        if (modes[i] == m_activeSubtitleStreamIndex) {
            curPos = (int)i;
            break;
        }
    }

    int nextPos = (curPos + 1) % (int)modes.size();
    int nextMode = modes[nextPos];
    m_activeSubtitleStreamIndex = nextMode;

    if (nextMode == -1) {
        m_subtitlesEnabled = false;
        return L"Subtitles Off";
    }

    m_subtitlesEnabled = true;
    if (nextMode == 0) {
        return L"External Subtitles (SRT/VTT)";
    }

    int streamIdx = m_subtitleStreams[nextMode - 1];
    std::wstring trackDesc = L"Embedded Track " + std::to_wstring(nextMode);
    if (m_fmtCtx && streamIdx < (int)m_fmtCtx->nb_streams) {
        AVStream* st = m_fmtCtx->streams[streamIdx];
        AVDictionaryEntry* langTag = av_dict_get(st->metadata, "language", nullptr, 0);
        AVDictionaryEntry* titleTag = av_dict_get(st->metadata, "title", nullptr, 0);
        if (titleTag && titleTag->value) {
            trackDesc += L" (";
            trackDesc += Utf8ToWide(titleTag->value);
            trackDesc += L")";
        } else if (langTag && langTag->value) {
            trackDesc += L" [";
            trackDesc += Utf8ToWide(langTag->value);
            trackDesc += L"]";
        }
    }
    return trackDesc;
}

void CPlayerEngine::Play() {
    m_isPaused = false;
    m_audioRenderer.Play();
    m_cvWake.notify_all();
}

void CPlayerEngine::Pause() {
    m_isPaused = true;
    m_audioRenderer.Pause();
}

void CPlayerEngine::TogglePlay() {
    if (m_isPaused) Play();
    else Pause();
}

void CPlayerEngine::Seek(double ratio) {
    if (!m_fmtCtx || m_durationSec <= 0.0) return;
    double dur = m_durationSec.load();
    ratio = (std::max)(0.0, (std::min)(1.0, ratio));
    double targetSec = ratio * dur;
    int64_t targetTime = (int64_t)(targetSec * AV_TIME_BASE);

    m_eofSignaled = false;
    m_seekTargetPts = targetTime;
    m_currentPositionSec = targetSec;
    m_seekRequested = true;
    m_cvWake.notify_all();
}

void CPlayerEngine::SeekRelative(double deltaSec) {
    double dur = m_durationSec.load();
    if (!m_fmtCtx || dur <= 0.0) return;
    double cur = m_currentPositionSec.load();
    double next = (std::max)(0.0, (std::min)(dur, cur + deltaSec));
    Seek(next / dur);
}

void CPlayerEngine::VolumeChange(float delta) {
    float cur = m_audioRenderer.GetVolume();
    SetVolume(cur + delta);
}

void CPlayerEngine::SetVolume(float vol) {
    // VLC Parity: allow over-amplification up to 200% (2.0f) with transparent soft-clipping
    vol = (std::max)(0.0f, (std::min)(2.0f, vol));
    m_audioRenderer.SetVolume(vol);
    if (vol > 0.0f && m_isMuted) {
        SetMuted(false);
    }
}

void CPlayerEngine::SetMuted(bool muted) {
    m_isMuted = muted;
    m_audioRenderer.SetMuted(muted);
}

void CPlayerEngine::ToggleMute() {
    SetMuted(!m_isMuted);
}

void CPlayerEngine::Resize(int w, int h) {
    m_videoRenderer.Resize(w, h);
}

void CPlayerEngine::Stop() {
    Pause();
    Seek(0.0);
}

void CPlayerEngine::StepFrame(int direction) {
    if (!m_isPaused) Pause();
    m_stepFrameRequest = direction;
    m_cvWake.notify_all();
}

bool CPlayerEngine::CopyFrameToClipboard() {
    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    if (!m_videoRenderer.GetCurrentFrameCopy(bgra, w, h) || bgra.empty() || w <= 0 || h <= 0) {
        return false;
    }

    if (OpenClipboard(m_hwnd)) {
        EmptyClipboard();
        size_t dibSize = sizeof(BITMAPV5HEADER) + bgra.size();
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, dibSize);
        if (hMem) {
            uint8_t* pMem = (uint8_t*)GlobalLock(hMem);
            if (pMem) {
                BITMAPV5HEADER bi = {};
                bi.bV5Size = sizeof(BITMAPV5HEADER);
                bi.bV5Width = w;
                bi.bV5Height = -h; // Top-down
                bi.bV5Planes = 1;
                bi.bV5BitCount = 32;
                bi.bV5Compression = BI_RGB;
                memcpy(pMem, &bi, sizeof(BITMAPV5HEADER));
                memcpy(pMem + sizeof(BITMAPV5HEADER), bgra.data(), bgra.size());
                GlobalUnlock(hMem);
                SetClipboardData(CF_DIBV5, hMem);
            }
        }
        CloseClipboard();
        return true;
    }
    return false;
}

bool CPlayerEngine::CaptureSnapshot(std::wstring& outSavedPath) {
    return CaptureSnapshotEx(outSavedPath, false);
}

bool CPlayerEngine::CaptureSnapshotEx(std::wstring& outSavedPath, bool asJpeg) {
    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    if (!m_videoRenderer.GetCurrentFrameCopy(bgra, w, h) || bgra.empty() || w <= 0 || h <= 0) {
        return false;
    }

    // 1. Copy to Windows Clipboard as CF_DIBV5
    if (OpenClipboard(m_hwnd)) {
        EmptyClipboard();
        size_t dibSize = sizeof(BITMAPV5HEADER) + bgra.size();
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, dibSize);
        if (hMem) {
            uint8_t* pMem = (uint8_t*)GlobalLock(hMem);
            if (pMem) {
                BITMAPV5HEADER bi = {};
                bi.bV5Size = sizeof(BITMAPV5HEADER);
                bi.bV5Width = w;
                bi.bV5Height = -h; // Top-down
                bi.bV5Planes = 1;
                bi.bV5BitCount = 32;
                bi.bV5Compression = BI_RGB;
                memcpy(pMem, &bi, sizeof(BITMAPV5HEADER));
                memcpy(pMem + sizeof(BITMAPV5HEADER), bgra.data(), bgra.size());
                GlobalUnlock(hMem);
                SetClipboardData(CF_DIBV5, hMem);
            }
        }
        CloseClipboard();
    }

    // 2. Save to Pictures\StarPlayer via GDI+ (PNG / JPEG)
    wchar_t picturesDir[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYPICTURES, nullptr, 0, picturesDir))) {
        std::wstring outDir = std::wstring(picturesDir) + L"\\StarPlayer";
        CreateDirectoryW(outDir.c_str(), nullptr);

        time_t t = time(nullptr);
        struct tm tmVal = {};
        localtime_s(&tmVal, &t);
        wchar_t filename[128] = {};
        swprintf_s(filename, L"\\Snapshot_%04d%02d%02d_%02d%02d%02d.%s",
            tmVal.tm_year + 1900, tmVal.tm_mon + 1, tmVal.tm_mday,
            tmVal.tm_hour, tmVal.tm_min, tmVal.tm_sec,
            asJpeg ? L"jpg" : L"png");
        outSavedPath = outDir + filename;

        // Wrap the BGRA frame in a top-down 32bpp DIB section
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* pBits = nullptr;
        HDC hdcScreen = GetDC(nullptr);
        HBITMAP hBmp = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
        ReleaseDC(nullptr, hdcScreen);
        if (!hBmp) return false;
        memcpy(pBits, bgra.data(), bgra.size());

        ULONG_PTR gdiplusToken = 0;
        Gdiplus::GdiplusStartupInput gdiplusStartupInput;
        Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, NULL);

        bool saved = false;
        {
            Gdiplus::Bitmap gdiBmp(hBmp, NULL);
            CLSID clsid;
            if (GetGdiplusEncoderClsid(asJpeg ? L"image/jpeg" : L"image/png", &clsid) >= 0) {
                Gdiplus::Status st;
                if (asJpeg) {
                    // JPEG quality 92
                    Gdiplus::EncoderParameters ep;
                    ep.Count = 1;
                    ep.Parameter[0].Guid = Gdiplus::EncoderQuality;
                    ep.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
                    ep.Parameter[0].NumberOfValues = 1;
                    ULONG quality = 92;
                    ep.Parameter[0].Value = &quality;
                    st = gdiBmp.Save(outSavedPath.c_str(), &clsid, &ep);
                } else {
                    st = gdiBmp.Save(outSavedPath.c_str(), &clsid, NULL);
                }
                saved = (st == Gdiplus::Ok);
            }
        }

        Gdiplus::GdiplusShutdown(gdiplusToken);
        DeleteObject(hBmp);
        if (saved) {
            LogDebug(L"Snapshot saved to %s", outSavedPath.c_str());
            return true;
        }

        // Fallback: lossless BMP write if GDI+ is unavailable
        std::ofstream bFile(std::filesystem::path(outSavedPath), std::ios::binary);
        if (bFile.is_open()) {
            BITMAPFILEHEADER bfh = {};
            bfh.bfType = 0x4D42; // "BM"
            bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
            bfh.bfSize = (DWORD)(bfh.bfOffBits + bgra.size());

            BITMAPINFOHEADER bih = {};
            bih.biSize = sizeof(BITMAPINFOHEADER);
            bih.biWidth = w;
            bih.biHeight = -h;
            bih.biPlanes = 1;
            bih.biBitCount = 32;
            bih.biCompression = BI_RGB;

            bFile.write(reinterpret_cast<const char*>(&bfh), sizeof(bfh));
            bFile.write(reinterpret_cast<const char*>(&bih), sizeof(bih));
            bFile.write(reinterpret_cast<const char*>(bgra.data()), bgra.size());
            bFile.close();
            return true;
        }
    }
    return true;
}

void CPlayerEngine::Close() {
    StopWaveformExtraction();
    StopPeekWorker();
    m_isRunning = false;
    m_isPaused = false;
    m_cvWake.notify_all();

    if (m_decodeThread.joinable()) {
        m_decodeThread.join();
    }

    m_audioRenderer.Cleanup();
    m_videoRenderer.Cleanup();
    CleanupFFmpeg();
}

void CPlayerEngine::CleanupFFmpeg() {
    if (m_swsCtx) {
        sws_freeContext(m_swsCtx);
        m_swsCtx = nullptr;
    }
    // Free the thumbnail extractor so it no longer holds the file handle
    {
        std::lock_guard<std::mutex> thumbLock(m_thumbMutex);
        ReleaseThumbExtractor();
    }
    if (m_swrCtx) {
        swr_free(&m_swrCtx);
        m_swrCtx = nullptr;
    }
    if (m_videoCodecCtx) {
        avcodec_free_context(&m_videoCodecCtx);
    }
    if (m_hwDeviceCtx) {
        av_buffer_unref(&m_hwDeviceCtx);
        m_hwDeviceCtx = nullptr;
    }
    m_hwPixFmt = AV_PIX_FMT_NONE;

    if (m_audioCodecCtx) {
        avcodec_free_context(&m_audioCodecCtx);
    }
    if (m_fmtCtx) {
        avformat_close_input(&m_fmtCtx);
    }
    if (m_avioCtx) {
        avio_context_free(&m_avioCtx);
        m_avioBuffer = nullptr;
    }
    ReleaseMemoryFileBuffer();
    m_videoStreamIdx = -1;
    m_audioStreamIdx = -1;
    m_audioStreams.clear();
    m_subtitleStreams.clear();
    m_currentPositionSec = 0.0;
    m_durationSec = 0.0;
    if (m_dwGitCookie != 0) {
        ComPtr<IGlobalInterfaceTable> git;
        if (SUCCEEDED(CoCreateInstance(CLSID_StdGlobalInterfaceTable_Def, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&git)))) {
            git->RevokeInterfaceFromGlobal(m_dwGitCookie);
        }
        m_dwGitCookie = 0;
    }
    m_pStream.Reset();
}

void CPlayerEngine::DecodeLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    ComPtr<IStream> threadStream;
    if (m_dwGitCookie != 0) {
        ComPtr<IGlobalInterfaceTable> git;
        if (SUCCEEDED(CoCreateInstance(CLSID_StdGlobalInterfaceTable_Def, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&git)))) {
            git->GetInterfaceFromGlobal(m_dwGitCookie, IID_PPV_ARGS(&threadStream));
            if (threadStream && m_avioCtx) {
                m_avioCtx->opaque = threadStream.Get();
            }
        }
    }

    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();

    int64_t clockStart = av_gettime_relative();
    int64_t firstPtsUs = 0;
    bool hasFirstFrame = false;

    if (!m_isPaused) {
        m_audioRenderer.Play();
    }

    while (m_isRunning) {
        // Handle Audio Track Switch
        int targetAudio = m_targetAudioTrackIndex.exchange(-1);
        if (targetAudio >= 0 && targetAudio < (int)m_audioStreams.size() && targetAudio != m_currentAudioTrackIndex) {
            m_currentAudioTrackIndex = targetAudio;
            int newStreamIdx = m_audioStreams[targetAudio];
            AVStream* stream = m_fmtCtx->streams[newStreamIdx];
            const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
            if (codec) {
                if (m_audioCodecCtx) avcodec_free_context(&m_audioCodecCtx);
                m_audioCodecCtx = avcodec_alloc_context3(codec);
                avcodec_parameters_to_context(m_audioCodecCtx, stream->codecpar);
                if (avcodec_open2(m_audioCodecCtx, codec, nullptr) == 0) {
                    m_audioStreamIdx = newStreamIdx;
                    m_audioTimeBase = stream->time_base;
                    m_audioRenderer.Flush();
                    LogDebug(L"Switched active audio track to #%d (stream %d)", targetAudio + 1, newStreamIdx);
                }
            }
        }

        const int64_t startTimeUs = (m_fmtCtx && m_fmtCtx->start_time != AV_NOPTS_VALUE) ? m_fmtCtx->start_time : 0;
        auto toRelUs = [&](const AVFrame* f, AVRational tb) -> int64_t {
            int64_t raw = 0;
            if (f->pts != AV_NOPTS_VALUE) raw = av_rescale_q(f->pts, tb, { 1, 1000000 });
            else if (f->pkt_dts != AV_NOPTS_VALUE) raw = av_rescale_q(f->pkt_dts, tb, { 1, 1000000 });
            int64_t rel = raw - startTimeUs;
            return (rel < 0) ? 0 : rel;
        };
        auto renderDecodedFrame = [&](AVFrame* f) {
            AVFrame* renderFrame = f;
            AVFrame* swFrame = nullptr;
            if (f->format == AV_PIX_FMT_D3D11 || f->format == AV_PIX_FMT_DXVA2_VLD) {
                swFrame = av_frame_alloc();
                if (av_hwframe_transfer_data(swFrame, f, 0) == 0) renderFrame = swFrame;
                else { av_frame_free(&swFrame); swFrame = nullptr; }
            }
            m_videoRenderer.RenderFrame(renderFrame, m_swsCtx);
            if (swFrame) av_frame_free(&swFrame);
        };
        auto fallbackToSoftwareVideoDecoder = [&]() -> bool {
            if (!m_fmtCtx || m_videoStreamIdx < 0 || !m_hwDeviceCtx) return false;
            AVStream* vs = m_fmtCtx->streams[m_videoStreamIdx];
            const AVCodec* dec = avcodec_find_decoder(vs->codecpar->codec_id);
            if (!dec) return false;
            AVCodecContext* swCtx = avcodec_alloc_context3(dec);
            if (!swCtx) return false;
            avcodec_parameters_to_context(swCtx, vs->codecpar);
            swCtx->thread_count = 0;
            if (avcodec_open2(swCtx, dec, nullptr) < 0) {
                avcodec_free_context(&swCtx);
                return false;
            }
            if (m_videoCodecCtx) avcodec_free_context(&m_videoCodecCtx);
            m_videoCodecCtx = swCtx;
            av_buffer_unref(&m_hwDeviceCtx);
            m_hwDeviceCtx = nullptr;
            m_hwPixFmt = AV_PIX_FMT_NONE;
            m_hwFallbackToSw = true;
            LogDebug(L"Hardware decoder failed on frame — fell back cleanly to Software decoding");
            return true;
        };

        // Handle Seek request (frame-accurate advance so slider/arrows never snap back to keyframe 0:00)
        if (m_seekRequested) {
            int64_t seekTime = m_seekTargetPts.load();
            m_seekRequested = false;

            if (m_fmtCtx->pb) {
                m_fmtCtx->pb->eof_reached = 0;
                m_fmtCtx->pb->error = 0;
            }
            int64_t absSeekUs = startTimeUs + seekTime;
            if (av_seek_frame(m_fmtCtx, -1, absSeekUs, AVSEEK_FLAG_BACKWARD) < 0) {
                avformat_seek_file(m_fmtCtx, -1, INT64_MIN, absSeekUs, INT64_MAX, 0);
            }
            if (m_videoCodecCtx) avcodec_flush_buffers(m_videoCodecCtx);
            if (m_audioCodecCtx) avcodec_flush_buffers(m_audioCodecCtx);
            m_audioRenderer.Flush();
            m_videoRenderer.ResetStabilizer();

            // Decode forward from the landed keyframe to the exact requested timestamp
            // so paused scrubbing and +/-5s arrow keys never snap back to an earlier keyframe.
            if (m_videoStreamIdx >= 0 && m_videoCodecCtx) {
                AVFrame* bestFrame = nullptr;
                int64_t bestRelUs = -1;
                int guard = 0;
                int decodedVideo = 0;
                bool hwFailedOnce = false;
                while (!m_seekRequested && m_isRunning && guard++ < 600 && decodedVideo < 240) {
                    if (av_read_frame(m_fmtCtx, packet) < 0) break;
                    if (packet->stream_index == m_videoStreamIdx) {
                        int sret = avcodec_send_packet(m_videoCodecCtx, packet);
                        if (sret < 0 && m_hwDeviceCtx && !hwFailedOnce) {
                            hwFailedOnce = true;
                            av_packet_unref(packet);
                            if (fallbackToSoftwareVideoDecoder()) {
                                av_seek_frame(m_fmtCtx, -1, absSeekUs, AVSEEK_FLAG_BACKWARD);
                                continue;
                            }
                            break;
                        }
                        if (sret == 0) {
                            bool reachedTarget = false;
                            while (avcodec_receive_frame(m_videoCodecCtx, frame) == 0) {
                                int64_t relUs = toRelUs(frame, m_videoTimeBase);
                                if (!bestFrame) bestFrame = av_frame_alloc();
                                if (bestFrame) {
                                    av_frame_unref(bestFrame);
                                    av_frame_ref(bestFrame, frame);
                                    bestRelUs = relUs;
                                }
                                decodedVideo++;
                                if (relUs >= seekTime - 25000) {
                                    reachedTarget = true;
                                    break;
                                }
                            }
                            if (reachedTarget) {
                                av_packet_unref(packet);
                                break;
                            }
                        }
                    }
                    av_packet_unref(packet);
                }
                if (bestFrame) {
                    renderDecodedFrame(bestFrame);
                    if (!m_seekRequested) {
                        // Keep exact requested position if keyframe landed far before target;
                        // otherwise adopt the landed frame's accurate timestamp.
                        if (bestRelUs >= seekTime - 150000) {
                            m_currentPositionSec = (double)bestRelUs / 1000000.0;
                            seekTime = bestRelUs;
                        } else {
                            m_currentPositionSec = (double)seekTime / 1000000.0;
                        }
                    }
                    av_frame_free(&bestFrame);
                    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
                } else if (!m_seekRequested) {
                    m_currentPositionSec = (double)seekTime / 1000000.0;
                }
            } else {
                m_currentPositionSec = (double)seekTime / 1000000.0;
                if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
            }

            clockStart = av_gettime_relative();
            firstPtsUs = seekTime;
            hasFirstFrame = true;
            m_stepFrameRequest = 0;
        }

        // Handle Frame Stepping while Paused
        int step = m_stepFrameRequest.exchange(0);
        if (step != 0) {
            if (step < 0 && m_videoStreamIdx >= 0 && m_videoCodecCtx) {
                double curPos = m_currentPositionSec.load();
                double frameDur = (m_videoFps >= 1.0 && m_videoFps <= 240.0) ? (1.0 / m_videoFps) : (1.0 / 30.0);
                double targetSec = (std::max)(0.0, curPos - frameDur);
                int64_t targetUs = (int64_t)(targetSec * 1000000.0);
                int64_t absSeekUs = startTimeUs + (int64_t)((std::max)(0.0, targetSec - 0.1) * 1000000.0);
                if (m_fmtCtx->pb) { m_fmtCtx->pb->eof_reached = 0; m_fmtCtx->pb->error = 0; }
                av_seek_frame(m_fmtCtx, -1, absSeekUs, AVSEEK_FLAG_BACKWARD);
                avcodec_flush_buffers(m_videoCodecCtx);
                AVFrame* prevBest = nullptr;
                int64_t prevBestUs = 0;
                int guard = 0;
                while (guard++ < 180 && av_read_frame(m_fmtCtx, packet) >= 0) {
                    if (packet->stream_index == m_videoStreamIdx && avcodec_send_packet(m_videoCodecCtx, packet) == 0) {
                        bool stopLoop = false;
                        while (avcodec_receive_frame(m_videoCodecCtx, frame) == 0) {
                            int64_t relUs = toRelUs(frame, m_videoTimeBase);
                            if (relUs > targetUs + 5000 && prevBest) {
                                stopLoop = true;
                                break;
                            }
                            if (!prevBest) prevBest = av_frame_alloc();
                            if (prevBest) {
                                av_frame_unref(prevBest);
                                av_frame_ref(prevBest, frame);
                                prevBestUs = relUs;
                            }
                            if (relUs >= targetUs - 5000) {
                                stopLoop = true;
                                break;
                            }
                        }
                        if (stopLoop) { av_packet_unref(packet); break; }
                    }
                    av_packet_unref(packet);
                }
                if (prevBest) {
                    m_currentPositionSec = (double)prevBestUs / 1000000.0;
                    renderDecodedFrame(prevBest);
                    av_frame_free(&prevBest);
                    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            } else {
                // Read until next video frame (with hwaccel software fallback on first-frame failure)
                bool hwFailedOnce = false;
                while (av_read_frame(m_fmtCtx, packet) >= 0) {
                    if (packet->stream_index == m_videoStreamIdx && m_videoCodecCtx) {
                        int sret = avcodec_send_packet(m_videoCodecCtx, packet);
                        if (sret < 0 && m_hwDeviceCtx && !hwFailedOnce) {
                            hwFailedOnce = true;
                            av_packet_unref(packet);
                            if (fallbackToSoftwareVideoDecoder()) {
                                av_seek_frame(m_fmtCtx, -1, startTimeUs, AVSEEK_FLAG_BACKWARD);
                                continue;
                            }
                            break;
                        }
                        if (sret == 0 && avcodec_receive_frame(m_videoCodecCtx, frame) == 0) {
                            int64_t relUs = toRelUs(frame, m_videoTimeBase);
                            if (!m_seekRequested) {
                                m_currentPositionSec = (double)relUs / 1000000.0;
                            }
                            renderDecodedFrame(frame);
                            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
                            av_packet_unref(packet);
                            break;
                        }
                    }
                    av_packet_unref(packet);
                }
            }
            continue;
        }

        // Handle Pause state
        if (m_isPaused) {
            std::unique_lock<std::mutex> lock(m_engineLock);
            m_cvWake.wait_for(lock, std::chrono::milliseconds(50), [this]() {
                return !m_isPaused || !m_isRunning || m_seekRequested || (m_stepFrameRequest.load() != 0) || (m_targetAudioTrackIndex.load() >= 0);
            });
            clockStart = av_gettime_relative();
            firstPtsUs = (int64_t)(m_currentPositionSec * 1000000.0);
            hasFirstFrame = true;
            continue;
        }

        int ret = av_read_frame(m_fmtCtx, packet);
        if (ret < 0) {
            if (!m_loopAtEof.load()) {
                m_eofSignaled = true;
                // Wait briefly for app to advance gaplessly to next track
                std::unique_lock<std::mutex> lock(m_engineLock);
                m_cvWake.wait_for(lock, std::chrono::milliseconds(100), [this]() {
                    return !m_isRunning || m_seekRequested || m_loopAtEof.load();
                });
                continue;
            }
            if (m_fmtCtx->pb) {
                m_fmtCtx->pb->eof_reached = 0;
                m_fmtCtx->pb->error = 0;
            }
            av_seek_frame(m_fmtCtx, -1, startTimeUs, AVSEEK_FLAG_BACKWARD);
            if (m_videoCodecCtx) avcodec_flush_buffers(m_videoCodecCtx);
            if (m_audioCodecCtx) avcodec_flush_buffers(m_audioCodecCtx);
            m_audioRenderer.Flush();
            m_videoRenderer.ResetStabilizer();
            clockStart = av_gettime_relative();
            firstPtsUs = 0;
            hasFirstFrame = false;
            continue;
        }

        if (packet->stream_index == m_videoStreamIdx && m_videoCodecCtx) {
            int sret = avcodec_send_packet(m_videoCodecCtx, packet);
            if (sret < 0 && m_hwDeviceCtx) {
                if (fallbackToSoftwareVideoDecoder()) {
                    sret = avcodec_send_packet(m_videoCodecCtx, packet);
                }
            }
            if (sret == 0) {
                while (avcodec_receive_frame(m_videoCodecCtx, frame) == 0) {
                    int64_t ptsUs = toRelUs(frame, m_videoTimeBase);
                    if (!m_seekRequested) {
                        m_currentPositionSec = (double)ptsUs / 1000000.0;
                    }

                    // Handle A-B Loop boundary
                    int64_t loopB = m_loopPointB.load();
                    int64_t loopA = m_loopPointA.load();
                    if (loopA >= 0 && loopB > loopA) {
                        int64_t curPtsTimeBase = (int64_t)(m_currentPositionSec.load() * AV_TIME_BASE);
                        if (curPtsTimeBase >= loopB) {
                            av_seek_frame(m_fmtCtx, -1, startTimeUs + loopA, AVSEEK_FLAG_BACKWARD);
                            if (m_videoCodecCtx) avcodec_flush_buffers(m_videoCodecCtx);
                            if (m_audioCodecCtx) avcodec_flush_buffers(m_audioCodecCtx);
                            m_audioRenderer.Flush();
                            m_videoRenderer.ResetStabilizer();
                            clockStart = av_gettime_relative();
                            firstPtsUs = (int64_t)((double)loopA / AV_TIME_BASE * 1000000.0);
                            hasFirstFrame = true;
                            continue;
                        }
                    }

                    float speed = m_playbackSpeed.load();
                    if (speed <= 0.05f) speed = 1.0f;
                    double videoPtsSec = (double)ptsUs / 1000000.0;
                    double masterClock = m_audioRenderer.GetAudioClock();

                    if (masterClock >= 0.0) {
                        // Precise synchronization to Audio Master Clock
                        double diffSec = videoPtsSec - masterClock - (m_audioSyncOffsetMs.load() / 1000.0);
                        if (diffSec < -1.5 || diffSec > 1.5) {
                            // Large timestamp discontinuity (bad mux/stream jump): re-anchor smoothly instead of stalling
                            m_audioRenderer.ResetClock(videoPtsSec);
                        } else if (diffSec < -0.055) {
                            // Video frame is late by >55ms: drop to avoid visual lag while keeping audio fed
                            continue;
                        } else if (diffSec > 0.002) {
                            // Video frame is ahead of audio: sleep until display time,
                            // but NEVER starve the audio ring buffer if queued audio is low!
                            size_t queuedAudioMs = m_audioRenderer.GetQueuedAudioDurationMs();
                            int64_t sleepUs = (int64_t)(diffSec * 1000000.0 / speed);
                            int64_t maxSleepUs = (m_audioStreamIdx >= 0 && queuedAudioMs < 90) ? 4000 : 35000;
                            if (sleepUs > 1000) {
                                sleepUs = (std::min)(sleepUs, maxSleepUs);
                                av_usleep((unsigned int)sleepUs);
                            }
                        }
                    } else {
                        // Fallback to high-resolution system clock when no audio stream exists
                        if (!hasFirstFrame) {
                            clockStart = av_gettime_relative();
                            firstPtsUs = ptsUs;
                            hasFirstFrame = true;
                        }

                        int64_t elapsedRealUs = av_gettime_relative() - clockStart;
                        int64_t scaledElapsedUs = (int64_t)(elapsedRealUs * speed);
                        int64_t targetUs = ptsUs - firstPtsUs - (m_audioSyncOffsetMs.load() * 1000);
                        int64_t delayUs = (int64_t)((targetUs - scaledElapsedUs) / speed);

                        if (delayUs > 1000000 || delayUs < -1000000) {
                            clockStart = av_gettime_relative();
                            firstPtsUs = ptsUs;
                            delayUs = 0;
                        }

                        if (delayUs < -40000) {
                            // Drop late frames
                            continue;
                        }

                        if (delayUs > 1000) {
                            int64_t sleepUs = (std::min)(delayUs, (int64_t)40000);
                            av_usleep((unsigned int)sleepUs);
                        }
                    }

                    AVFrame* renderFrame = frame;
                    AVFrame* swFrame = nullptr;
                    if (frame->format == AV_PIX_FMT_D3D11 || frame->format == AV_PIX_FMT_DXVA2_VLD) {
                        swFrame = av_frame_alloc();
                        if (av_hwframe_transfer_data(swFrame, frame, 0) == 0) {
                            renderFrame = swFrame;
                        } else {
                            av_frame_free(&swFrame);
                            swFrame = nullptr;
                        }
                    }

                    m_videoRenderer.RenderFrame(renderFrame, m_swsCtx);
                    if (swFrame) {
                        av_frame_free(&swFrame);
                    }
                }
            }
        }
        else if (packet->stream_index == m_audioStreamIdx && m_audioCodecCtx) {
            if (avcodec_send_packet(m_audioCodecCtx, packet) == 0) {
                while (avcodec_receive_frame(m_audioCodecCtx, frame) == 0) {
                    if (m_audioRenderer.GetAudioClock() < 0.0 && frame->pts != AV_NOPTS_VALUE) {
                        double audioPtsSec = (double)av_rescale_q(frame->pts, m_audioTimeBase, { 1, 1000000 }) / 1000000.0;
                        m_audioRenderer.ResetClock(audioPtsSec);
                    }
                    m_audioRenderer.WriteAudioFrame(frame, m_swrCtx);
                    if (m_videoStreamIdx < 0) {
                        double ac = m_audioRenderer.GetAudioClock();
                        if (ac >= 0.0) {
                            m_currentPositionSec = ac;
                        } else if (frame->pts != AV_NOPTS_VALUE) {
                            m_currentPositionSec = (double)av_rescale_q(frame->pts, m_audioTimeBase, { 1, 1000000 }) / 1000000.0;
                        }
                    }
                }
            }
        }

        av_packet_unref(packet);
    }

    av_frame_free(&frame);
    av_packet_free(&packet);
    threadStream.Reset();
    CoUninitialize();
}

enum AVPixelFormat CPlayerEngine::GetHwFormat(AVCodecContext* ctx, const enum AVPixelFormat* pix_fmts) {
    const enum AVPixelFormat* p;
    CPlayerEngine* self = reinterpret_cast<CPlayerEngine*>(ctx->opaque);
    for (p = pix_fmts; *p != -1; p++) {
        if (*p == self->m_hwPixFmt) {
            return *p;
        }
    }
    return AV_PIX_FMT_NONE;
}

const wchar_t* CPlayerEngine::GetHWAccelName() const {
    if (m_hwFallbackToSw.load()) return L"Software (CPU Fallback)";
    if (m_hwDeviceCtx) {
        if (m_hwPixFmt == AV_PIX_FMT_D3D11) return L"Hardware (D3D11VA)";
        if (m_hwPixFmt == AV_PIX_FMT_DXVA2_VLD) return L"Hardware (DXVA2)";
    }
    if (m_videoCodecCtx && !m_hwDeviceCtx && m_hwAccelType != HW_ACCEL_NONE) {
        return L"Software (CPU Fallback)";
    }
    switch (m_hwAccelType) {
    case HW_ACCEL_D3D11VA: return L"Hardware (D3D11VA)";
    case HW_ACCEL_DXVA2: return L"Hardware (DXVA2)";
    default: return L"Software (CPU)";
    }
}

void CPlayerEngine::SetHWAccel(HWAccelType type) {
    if (m_hwAccelType == type) return;
    m_hwAccelType = type;

    if (!m_filePath.empty() && m_hwnd) {
        double curPos = m_currentPositionSec.load();
        bool paused = m_isPaused.load();
        float vol = m_audioRenderer.GetVolume();
        float speed = m_playbackSpeed.load();
        std::wstring path = m_filePath;
        HWND hwnd = m_hwnd;

        Close();
        OpenMedia(path.c_str(), hwnd);
        SetVolume(vol);
        SetSpeed(speed);
        if (m_durationSec > 0.0) {
            Seek(curPos / m_durationSec.load());
        }
        if (paused) Pause();
        else Play();
    }
}

const wchar_t* CPlayerEngine::CycleHWAccel() {
    HWAccelType nextType;
    if (m_hwAccelType == HW_ACCEL_D3D11VA) nextType = HW_ACCEL_DXVA2;
    else if (m_hwAccelType == HW_ACCEL_DXVA2) nextType = HW_ACCEL_NONE;
    else nextType = HW_ACCEL_D3D11VA;

    SetHWAccel(nextType);
    return GetHWAccelName();
}

void CPlayerEngine::SetSpeed(float speed) {
    if (speed < 0.25f) speed = 0.25f;
    if (speed > 4.0f) speed = 4.0f;
    m_playbackSpeed = speed;
    m_audioRenderer.SetSpeed(speed);
}

void CPlayerEngine::CycleSpeed() {
    float cur = m_playbackSpeed.load();
    float next = 1.0f;
    if (cur < 0.75f) next = 1.0f;
    else if (cur < 1.1f) next = 1.25f;
    else if (cur < 1.4f) next = 1.5f;
    else if (cur < 1.75f) next = 2.0f;
    else if (cur < 2.5f) next = 0.5f;
    else next = 1.0f;
    SetSpeed(next);
}

bool CPlayerEngine::ExtractThumbnailAtRatio(double ratio, int outW, int outH, std::vector<uint8_t>& outBgra) {
    outBgra.clear();
    if (outW <= 0 || outH <= 0) return false;
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;

    // Fallback for streams and IStream-based (shell extension) sources:
    // scale the current live frame as before.
    if (m_filePath.empty() || m_filePath.find(L"://") != std::wstring::npos ||
        m_durationSec <= 0.0) {
        return m_videoRenderer.GetThumbnail(outW, outH, outBgra);
    }

    auto fallback = [&]() { return m_videoRenderer.GetThumbnail(outW, outH, outBgra); };

    std::lock_guard<std::mutex> lock(m_thumbMutex);
    if (!EnsureThumbExtractor())
        return fallback();

    // Seek the extractor (never touches the live decode loop's contexts)
    int64_t startTimeUs = (m_thumbFmt->start_time != AV_NOPTS_VALUE) ? m_thumbFmt->start_time : 0;
    int64_t targetRelUs = (int64_t)(ratio * m_durationSec.load() * AV_TIME_BASE);
    int64_t ts = startTimeUs + targetRelUs;
    if (m_thumbFmt->pb) {
        m_thumbFmt->pb->eof_reached = 0;
        m_thumbFmt->pb->error = 0;
    }
    if (av_seek_frame(m_thumbFmt, -1, ts, AVSEEK_FLAG_BACKWARD) < 0)
        return fallback();
    avcodec_flush_buffers(m_thumbCodec);

    AVFrame* frame = av_frame_alloc();
    AVFrame* bestFrame = av_frame_alloc();
    if (!frame || !bestFrame) {
        if (frame) av_frame_free(&frame);
        if (bestFrame) av_frame_free(&bestFrame);
        return false;
    }

    AVRational tb = m_thumbFmt->streams[m_thumbStream]->time_base;
    bool got = false;
    int decodedCount = 0;
    int guard = 0;
    AVPacket* pkt = av_packet_alloc();
    while (pkt && guard++ < 1200 && decodedCount < 240) {
        if (av_read_frame(m_thumbFmt, pkt) < 0) break;
        if (pkt->stream_index == m_thumbStream &&
            avcodec_send_packet(m_thumbCodec, pkt) == 0) {
            bool reached = false;
            while (avcodec_receive_frame(m_thumbCodec, frame) == 0) {
                av_frame_unref(bestFrame);
                av_frame_ref(bestFrame, frame);
                got = true;
                decodedCount++;
                int64_t rawUs = (frame->pts != AV_NOPTS_VALUE)
                    ? av_rescale_q(frame->pts, tb, { 1, 1000000 })
                    : ((frame->pkt_dts != AV_NOPTS_VALUE) ? av_rescale_q(frame->pkt_dts, tb, { 1, 1000000 }) : ts);
                if (rawUs >= ts - 50000) {
                    reached = true;
                    break;
                }
            }
            if (reached) {
                av_packet_unref(pkt);
                break;
            }
        }
        av_packet_unref(pkt);
    }
    if (pkt) av_packet_free(&pkt);
    av_frame_free(&frame);

    if (!got || bestFrame->width <= 0 || bestFrame->height <= 0) {
        av_frame_free(&bestFrame);
        return fallback();
    }

    // Preserve aspect ratio with clean midnight-obsidian letterboxing
    double srcAR = (double)bestFrame->width / (double)bestFrame->height;
    double dstAR = (double)outW / (double)outH;
    int scaledW = outW, scaledH = outH;
    if (srcAR > dstAR) {
        scaledW = outW;
        scaledH = (std::max)(2, (int)(outW / srcAR + 0.5));
    } else {
        scaledH = outH;
        scaledW = (std::max)(2, (int)(outH * srcAR + 0.5));
    }
    int offX = (outW - scaledW) / 2;
    int offY = (outH - scaledH) / 2;

    SwsContext* sws = sws_getContext(
        bestFrame->width, bestFrame->height, (AVPixelFormat)bestFrame->format,
        scaledW, scaledH, AV_PIX_FMT_BGRA,
        SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) {
        av_frame_free(&bestFrame);
        return false;
    }

    outBgra.resize((size_t)outW * outH * 4);
    // Fill letterbox background (#0B0E16)
    for (size_t i = 0; i < (size_t)outW * outH; ++i) {
        outBgra[i * 4 + 0] = 22;  // B
        outBgra[i * 4 + 1] = 14;  // G
        outBgra[i * 4 + 2] = 11;  // R
        outBgra[i * 4 + 3] = 255; // A
    }

    uint8_t* dstData[4] = { outBgra.data() + ((size_t)offY * outW + offX) * 4, nullptr, nullptr, nullptr };
    int dstLinesize[4] = { outW * 4, 0, 0, 0 };
    sws_scale(sws, bestFrame->data, bestFrame->linesize, 0, bestFrame->height, dstData, dstLinesize);
    sws_freeContext(sws);
    av_frame_free(&bestFrame);
    return true;
}

void CPlayerEngine::StartPeekWorkerIfNeeded() {
    std::lock_guard<std::mutex> lifeLk(m_peekLifecycleMutex);
    if (m_isOpening.load() || !m_isRunning.load()) return;
    if (m_peekRunning.load() && m_peekThread.joinable()) return;
    if (m_peekThread.joinable()) {
        m_peekRunning = false;
        m_peekCv.notify_all();
        m_peekThread.join();
    }
    m_peekRunning = true;
    m_peekThread = std::thread(&CPlayerEngine::PeekWorkerLoop, this);
}

void CPlayerEngine::StopPeekWorker() {
    std::lock_guard<std::mutex> lifeLk(m_peekLifecycleMutex);
    m_peekRunning = false;
    {
        std::lock_guard<std::mutex> lk(m_peekMutex);
        m_peekQueue.clear();
    }
    m_peekCv.notify_all();
    if (m_peekThread.joinable()) {
        m_peekThread.join();
    }
    std::lock_guard<std::mutex> lk(m_peekMutex);
    m_peekCache.clear();
    m_peekCacheSource.clear();
    m_peekNotifyHwnd = nullptr;
}

void CPlayerEngine::PeekWorkerLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    while (m_peekRunning.load()) {
        PeekJob job;
        HWND notifyHwnd = nullptr;
        {
            std::unique_lock<std::mutex> lk(m_peekMutex);
            m_peekCv.wait(lk, [this]() {
                return !m_peekRunning.load() || !m_peekQueue.empty();
            });
            if (!m_peekRunning.load()) break;
            if (m_peekQueue.empty()) continue;

            // Prioritize newest hover/scrub peek job (highPriority), else FIFO filmstrip tile
            int pickIdx = -1;
            for (int i = (int)m_peekQueue.size() - 1; i >= 0; --i) {
                if (m_peekQueue[i].highPriority) { pickIdx = i; break; }
            }
            if (pickIdx < 0) pickIdx = 0;
            job = m_peekQueue[pickIdx];
            m_peekQueue.erase(m_peekQueue.begin() + pickIdx);
            notifyHwnd = m_peekNotifyHwnd;

            // Skip if already cached at matching size
            auto it = m_peekCache.find(job.key);
            if (it != m_peekCache.end() && it->second.width == job.width && it->second.height == job.height) {
                continue;
            }
        }

        std::vector<uint8_t> bgra;
        if (ExtractThumbnailAtRatio(job.ratio, job.width, job.height, bgra) && !bgra.empty()) {
            std::lock_guard<std::mutex> lk(m_peekMutex);
            if (!m_peekRunning.load()) break;
            if (m_peekCacheSource != m_filePath) continue;

            // Evict oldest entries if cache grows beyond 96 frames
            if (m_peekCache.size() >= 96) {
                int oldestKey = -1;
                uint64_t oldestStamp = UINT64_MAX;
                for (const auto& kv : m_peekCache) {
                    if (kv.second.stamp < oldestStamp) {
                        oldestStamp = kv.second.stamp;
                        oldestKey = kv.first;
                    }
                }
                if (oldestKey >= 0) m_peekCache.erase(oldestKey);
            }
            PeekCacheEntry entry;
            entry.width = job.width;
            entry.height = job.height;
            entry.bgra = std::move(bgra);
            entry.stamp = ++m_peekStampCounter;
            m_peekCache[job.key] = std::move(entry);
        }

        if (notifyHwnd && IsWindow(notifyHwnd)) {
            InvalidateRect(notifyHwnd, nullptr, FALSE);
        }
    }
}

bool CPlayerEngine::GetPeekThumbnailAsync(double ratio, int outW, int outH, HWND notifyHwnd, std::vector<uint8_t>& outBgra) {
    outBgra.clear();
    if (outW <= 0 || outH <= 0 || m_isOpening.load() || !m_isRunning.load()) return false;
    ratio = (std::max)(0.0, (std::min)(1.0, ratio));

    // Streams or IStream preview handler: fall back to fast scaled live frame
    if (m_filePath.empty() || m_filePath.find(L"://") != std::wstring::npos || m_durationSec.load() <= 0.0) {
        return m_videoRenderer.GetThumbnail(outW, outH, outBgra);
    }

    // Quantize to 200 buckets (0.5% timeline resolution) + size tag
    int bucket = (int)(ratio * 200.0 + 0.5);
    int key = (outW << 16) | (bucket & 0xFFFF);

    bool needDecode = false;
    bool foundExactOrNear = false;
    {
        std::lock_guard<std::mutex> lk(m_peekMutex);
        if (m_peekCacheSource != m_filePath) {
            m_peekCache.clear();
            m_peekQueue.clear();
            m_peekCacheSource = m_filePath;
        }
        m_peekNotifyHwnd = notifyHwnd;

        auto it = m_peekCache.find(key);
        if (it != m_peekCache.end() && it->second.width == outW && it->second.height == outH) {
            it->second.stamp = ++m_peekStampCounter;
            outBgra = it->second.bgra;
            return true;
        }

        // Return closest already-cached frame while exact target decodes asynchronously
        int bestDist = 18;
        const PeekCacheEntry* bestEntry = nullptr;
        for (const auto& kv : m_peekCache) {
            if (kv.second.width == outW && kv.second.height == outH) {
                int b = kv.first & 0xFFFF;
                int dist = (b > bucket) ? (b - bucket) : (bucket - b);
                if (dist < bestDist) {
                    bestDist = dist;
                    bestEntry = &kv.second;
                }
            }
        }
        if (bestEntry) {
            outBgra = bestEntry->bgra;
            foundExactOrNear = true;
        }

        // Replace any stale high-priority hover job so rapid mouse movement stays instant
        m_peekQueue.erase(
            std::remove_if(m_peekQueue.begin(), m_peekQueue.end(),
                           [](const PeekJob& j) { return j.highPriority; }),
            m_peekQueue.end());
        PeekJob job;
        job.key = key;
        job.ratio = (double)bucket / 200.0;
        job.width = outW;
        job.height = outH;
        job.highPriority = true;
        m_peekQueue.push_back(job);
        needDecode = true;
    }

    if (needDecode) {
        StartPeekWorkerIfNeeded();
        m_peekCv.notify_one();
    }
    return foundExactOrNear;
}

void CPlayerEngine::GetPeekFilmstripAsync(int count, double winStartRatio, double winEndRatio, int tileW, int tileH,
                                          HWND notifyHwnd, std::vector<PeekTile>& outTiles) {
    outTiles.clear();
    if (count <= 0 || tileW <= 0 || tileH <= 0 || m_isOpening.load() || !m_isRunning.load() || m_durationSec.load() <= 0.0) return;
    if (count > 12) count = 12;
    winStartRatio = (std::max)(0.0, (std::min)(1.0, winStartRatio));
    winEndRatio = (std::max)(winStartRatio, (std::min)(1.0, winEndRatio));
    double span = (winEndRatio > winStartRatio + 0.0001) ? (winEndRatio - winStartRatio) : 1.0;

    outTiles.resize((size_t)count);
    bool queuedAny = false;
    {
        std::lock_guard<std::mutex> lk(m_peekMutex);
        if (m_peekCacheSource != m_filePath) {
            m_peekCache.clear();
            m_peekQueue.clear();
            m_peekCacheSource = m_filePath;
        }
        m_peekNotifyHwnd = notifyHwnd;

        for (int i = 0; i < count; ++i) {
            double r = winStartRatio + span * (((double)i + 0.5) / (double)count);
            r = (std::max)(0.0, (std::min)(0.995, r));
            int bucket = (int)(r * 200.0 + 0.5);
            int key = (tileW << 16) | (bucket & 0xFFFF);

            PeekTile& tile = outTiles[(size_t)i];
            tile.ratio = r;
            tile.width = tileW;
            tile.height = tileH;
            tile.ready = false;

            auto it = m_peekCache.find(key);
            if (it != m_peekCache.end() && it->second.width == tileW && it->second.height == tileH) {
                it->second.stamp = ++m_peekStampCounter;
                tile.bgra = it->second.bgra;
                tile.ready = true;
            } else {
                bool alreadyQueued = false;
                for (const auto& q : m_peekQueue) {
                    if (q.key == key && q.width == tileW && q.height == tileH) {
                        alreadyQueued = true;
                        break;
                    }
                }
                if (!alreadyQueued && m_peekQueue.size() < 24) {
                    PeekJob job;
                    job.key = key;
                    job.ratio = (double)bucket / 200.0;
                    job.width = tileW;
                    job.height = tileH;
                    job.highPriority = false;
                    m_peekQueue.push_back(job);
                    queuedAny = true;
                }
            }
        }
    }

    if (queuedAny) {
        StartPeekWorkerIfNeeded();
        m_peekCv.notify_one();
    }
}

bool CPlayerEngine::EnsureThumbExtractor() {
    if (m_thumbFmt && m_thumbSource == m_filePath) return true;
    ReleaseThumbExtractor();

    std::string pathUtf8 = WideToUtf8(m_filePath);
    if (pathUtf8.empty()) return false;

    if (avformat_open_input(&m_thumbFmt, pathUtf8.c_str(), nullptr, nullptr) < 0) {
        m_thumbFmt = nullptr;
        return false;
    }
    if (avformat_find_stream_info(m_thumbFmt, nullptr) < 0) {
        ReleaseThumbExtractor();
        return false;
    }
    m_thumbStream = av_find_best_stream(m_thumbFmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (m_thumbStream < 0) {
        ReleaseThumbExtractor();
        return false;
    }
    const AVCodec* dec = avcodec_find_decoder(m_thumbFmt->streams[m_thumbStream]->codecpar->codec_id);
    if (!dec) {
        ReleaseThumbExtractor();
        return false;
    }
    m_thumbCodec = avcodec_alloc_context3(dec);
    if (!m_thumbCodec ||
        avcodec_parameters_to_context(m_thumbCodec, m_thumbFmt->streams[m_thumbStream]->codecpar) < 0 ||
        avcodec_open2(m_thumbCodec, dec, nullptr) < 0) {
        ReleaseThumbExtractor();
        return false;
    }
    m_thumbSource = m_filePath;
    LogDebug(L"Thumbnail extractor opened for %s", m_filePath.c_str());
    return true;
}

void CPlayerEngine::ReleaseThumbExtractor() {
    if (m_thumbCodec) {
        avcodec_free_context(&m_thumbCodec);
        m_thumbCodec = nullptr;
    }
    if (m_thumbFmt) {
        avformat_close_input(&m_thumbFmt);
        m_thumbFmt = nullptr;
    }
    m_thumbStream = -1;
    m_thumbSource.clear();
}

void CPlayerEngine::SetLoopPointA() {
    double cur = m_currentPositionSec.load();
    m_loopPointA = (int64_t)(cur * AV_TIME_BASE);
    LogDebug(L"A-B Loop Point A set at %.2fs", cur);
}

void CPlayerEngine::SetLoopPointB() {
    double cur = m_currentPositionSec.load();
    m_loopPointB = (int64_t)(cur * AV_TIME_BASE);
    LogDebug(L"A-B Loop Point B set at %.2fs", cur);
}

void CPlayerEngine::ClearLoop() {
    m_loopPointA = -1;
    m_loopPointB = -1;
    LogDebug(L"A-B Loop cleared");
}

MediaStats CPlayerEngine::GetStats() {
    MediaStats stats = {};
    if (m_videoCodecCtx && m_videoCodecCtx->codec) {
        stats.videoCodec = Utf8ToWide(m_videoCodecCtx->codec->name);
        stats.width = m_videoCodecCtx->width;
        stats.height = m_videoCodecCtx->height;
        if (m_videoTimeBase.num > 0 && m_videoTimeBase.den > 0) {
            stats.fps = (double)m_videoTimeBase.den / (double)m_videoTimeBase.num;
        }
        if (m_hwPixFmt == AV_PIX_FMT_D3D11) stats.decoder = L"Hardware (D3D11VA)";
        else if (m_hwPixFmt == AV_PIX_FMT_DXVA2_VLD) stats.decoder = L"Hardware (DXVA2)";
        else stats.decoder = L"Software (avcodec)";
    }
    if (m_audioCodecCtx && m_audioCodecCtx->codec) {
        stats.audioCodec = Utf8ToWide(m_audioCodecCtx->codec->name);
        stats.sampleRate = m_audioCodecCtx->sample_rate;
        stats.channels = m_audioCodecCtx->ch_layout.nb_channels;
    }
    if (m_fmtCtx) {
        stats.bitrate = m_fmtCtx->bit_rate;
    }
    stats.timecodeStart = m_startTimecodeStr;
    stats.reelName = m_reelName;
    if (m_videoFps >= 1.0 && m_videoFps <= 240.0) stats.fps = m_videoFps;
    return stats;
}

std::wstring CPlayerEngine::FormatSmpteTimecode(double posSec) const {
    double fps = (m_videoFps >= 1.0 && m_videoFps <= 240.0) ? m_videoFps : 24.0;
    double totalSec = (std::max)(0.0, m_startTimecodeSec + posSec);
    int64_t totalFrames = (int64_t)(totalSec * fps + 0.5);
    int fpsInt = (std::max)(1, (int)(fps + 0.5));
    int ff = (int)(totalFrames % fpsInt);
    int64_t secs = totalFrames / fpsInt;
    int ss = (int)(secs % 60);
    int mm = (int)((secs / 60) % 60);
    int hh = (int)(secs / 3600);
    wchar_t buf[32];
    swprintf_s(buf, L"%02d:%02d:%02d:%02d", hh, mm, ss, ff);
    return buf;
}

void CPlayerEngine::GetSubtitlesCopy(std::vector<SubtitleItem>& outSubs) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_subMutex));
    outSubs = m_subtitles;
}

static std::string WStrToUtf8Local(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 1 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

bool CPlayerEngine::ExportEdl(const std::wstring& outPath, std::wstring& outErr) {
    std::ofstream f(std::filesystem::path(outPath), std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        outErr = L"Cannot create EDL file";
        return false;
    }

    std::string clipName = WStrToUtf8Local(std::filesystem::path(m_filePath).filename().wstring());
    std::string reel = m_reelName.empty() ? "AX" : WStrToUtf8Local(m_reelName);
    if (reel.size() > 8) reel.resize(8);

    f << "TITLE: " << clipName << "\r\n";
    f << "FCM: NON-DROP FRAME\r\n\r\n";

    struct EditSpan { double inSec; double outSec; std::string comment; };
    std::vector<EditSpan> spans;

    double dur = m_durationSec.load();
    int64_t lA = m_loopPointA.load(), lB = m_loopPointB.load();
    if (lA >= 0 && lB > lA) {
        spans.push_back({ (double)lA / AV_TIME_BASE, (double)lB / AV_TIME_BASE, "Select A-B" });
    }
    {
        std::lock_guard<std::mutex> lk(m_markerMutex);
        for (size_t i = 0; i < m_bookmarks.size(); ++i) {
            double s = m_bookmarks[i].posSec;
            double e = (std::min)(dur > 0.0 ? dur : (s + 5.0), s + 5.0);
            std::string note = WStrToUtf8Local(m_bookmarks[i].name);
            if (!m_bookmarks[i].note.empty()) {
                if (!note.empty()) note += " - ";
                note += WStrToUtf8Local(m_bookmarks[i].note);
            }
            if (note.empty()) note = "Review Marker #" + std::to_string(i + 1);
            spans.push_back({ s, e, note });
        }
    }
    if (spans.empty()) {
        spans.push_back({ 0.0, dur > 0.0 ? dur : 10.0, "Full Clip" });
    }

    double recCursor = 3600.0; // Standard 01:00:00:00 record timeline start
    for (size_t i = 0; i < spans.size(); ++i) {
        double len = (std::max)(0.1, spans[i].outSec - spans[i].inSec);
        std::string srcIn  = WStrToUtf8Local(FormatSmpteTimecode(spans[i].inSec));
        std::string srcOut = WStrToUtf8Local(FormatSmpteTimecode(spans[i].outSec));
        // Format record TC without source offset
        auto fmtRec = [&](double sec) -> std::string {
            double fps = (m_videoFps >= 1.0 && m_videoFps <= 240.0) ? m_videoFps : 24.0;
            int64_t fr = (int64_t)(sec * fps + 0.5);
            int fpsI = (std::max)(1, (int)(fps + 0.5));
            int ff = (int)(fr % fpsI);
            int64_t sc = fr / fpsI;
            char b[32];
            snprintf(b, sizeof(b), "%02d:%02d:%02d:%02d", (int)(sc / 3600), (int)((sc / 60) % 60), (int)(sc % 60), ff);
            return b;
        };
        std::string recIn  = fmtRec(recCursor);
        std::string recOut = fmtRec(recCursor + len);
        recCursor += len;

        char line[256];
        snprintf(line, sizeof(line), "%03zu  %-8s V     C        %s %s %s %s\r\n",
                 i + 1, reel.c_str(), srcIn.c_str(), srcOut.c_str(), recIn.c_str(), recOut.c_str());
        f << line;
        f << "* FROM CLIP NAME: " << clipName << "\r\n";
        f << "* COMMENT: " << spans[i].comment << "\r\n\r\n";
    }
    f.close();
    return true;
}

bool CPlayerEngine::ExportTranscriptAndNotes(const std::wstring& outPath, int fmtKind, std::wstring& outErr) {
    std::ofstream f(std::filesystem::path(outPath), std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        outErr = L"Cannot create output file";
        return false;
    }

    std::vector<SubtitleItem> subs;
    GetSubtitlesCopy(subs);
    std::vector<Bookmark> notes = GetBookmarkList();

    auto fmtSrtTime = [](int64_t ms) -> std::string {
        if (ms < 0) ms = 0;
        int64_t s = ms / 1000;
        char b[32];
        snprintf(b, sizeof(b), "%02lld:%02lld:%02lld,%03lld",
                 (long long)(s / 3600), (long long)((s / 60) % 60), (long long)(s % 60), (long long)(ms % 1000));
        return b;
    };
    auto jsonEsc = [](const std::string& in) -> std::string {
        std::string o;
        for (char c : in) {
            if (c == '\"') o += "\\\"";
            else if (c == '\\') o += "\\\\";
            else if (c == '\n') o += "\\n";
            else if (c == '\r') {}
            else o.push_back(c);
        }
        return o;
    };

    if (fmtKind == 1) { // .srt
        int idx = 1;
        for (const auto& s : subs) {
            f << idx++ << "\r\n" << fmtSrtTime(s.startMs) << " --> " << fmtSrtTime(s.endMs)
              << "\r\n" << WStrToUtf8Local(s.text) << "\r\n\r\n";
        }
        for (const auto& n : notes) {
            int64_t ms = (int64_t)(n.posSec * 1000.0);
            std::wstring body = n.name;
            if (!n.note.empty()) body += (body.empty() ? L"" : L": ") + n.note;
            if (body.empty()) body = L"[Review Marker]";
            f << idx++ << "\r\n" << fmtSrtTime(ms) << " --> " << fmtSrtTime(ms + 3000)
              << "\r\n[NOTE] " << WStrToUtf8Local(body) << "\r\n\r\n";
        }
    } else if (fmtKind == 2) { // .json (KitSlate transcript/review schema)
        f << "{\r\n";
        f << "  \"file\": \"" << jsonEsc(WStrToUtf8Local(std::filesystem::path(m_filePath).filename().wstring())) << "\",\r\n";
        f << "  \"timecodeStart\": \"" << jsonEsc(WStrToUtf8Local(m_startTimecodeStr)) << "\",\r\n";
        f << "  \"fps\": " << m_videoFps << ",\r\n";
        f << "  \"segments\": [\r\n";
        for (size_t i = 0; i < subs.size(); ++i) {
            f << "    {\"startSec\": " << (subs[i].startMs / 1000.0)
              << ", \"endSec\": " << (subs[i].endMs / 1000.0)
              << ", \"text\": \"" << jsonEsc(WStrToUtf8Local(subs[i].text)) << "\"}"
              << (i + 1 < subs.size() ? "," : "") << "\r\n";
        }
        f << "  ],\r\n";
        f << "  \"notes\": [\r\n";
        for (size_t i = 0; i < notes.size(); ++i) {
            f << "    {\"timeSec\": " << notes[i].posSec
              << ", \"timecode\": \"" << jsonEsc(WStrToUtf8Local(FormatSmpteTimecode(notes[i].posSec)))
              << "\", \"title\": \"" << jsonEsc(WStrToUtf8Local(notes[i].name))
              << "\", \"note\": \"" << jsonEsc(WStrToUtf8Local(notes[i].note)) << "\"}"
              << (i + 1 < notes.size() ? "," : "") << "\r\n";
        }
        f << "  ]\r\n}\r\n";
    } else { // .txt
        f << "StarPlayer Transcript & Frame-Accurate Review Notes\r\n";
        f << "File: " << WStrToUtf8Local(std::filesystem::path(m_filePath).filename().wstring()) << "\r\n";
        if (!m_startTimecodeStr.empty()) f << "Start TC: " << WStrToUtf8Local(m_startTimecodeStr) << "\r\n";
        f << "==================================================\r\n\r\n";
        if (!notes.empty()) {
            f << "[REVIEW NOTES & SELECTS]\r\n";
            for (const auto& n : notes) {
                f << "[" << WStrToUtf8Local(FormatSmpteTimecode(n.posSec)) << "] "
                  << WStrToUtf8Local(n.name) << (n.note.empty() ? "" : (" - " + WStrToUtf8Local(n.note))) << "\r\n";
            }
            f << "\r\n";
        }
        if (!subs.empty()) {
            f << "[TRANSCRIPT / SUBTITLES]\r\n";
            for (const auto& s : subs) {
                f << "[" << WStrToUtf8Local(FormatSmpteTimecode(s.startMs / 1000.0)) << "] "
                  << WStrToUtf8Local(s.text) << "\r\n";
            }
        }
    }
    f.close();
    return true;
}

std::wstring CPlayerEngine::FindEditingProxy(const std::wstring& masterPath) {
    if (masterPath.empty()) return L"";
    std::filesystem::path p(masterPath);
    std::wstring stem = p.stem().wstring();
    // Avoid matching a proxy against itself
    if (stem.size() > 6 && _wcsicmp(stem.c_str() + stem.size() - 6, L"_Proxy") == 0) {
        return L"";
    }
    std::filesystem::path dir = p.parent_path();
    std::vector<std::filesystem::path> cands = {
        dir / (stem + L"_Proxy.mov"),
        dir / (stem + L"_Proxy.mp4"),
        dir / L"Proxies" / (stem + L"_Proxy.mov"),
        dir / L"Proxies" / (stem + L"_Proxy.mp4")
    };
    for (const auto& c : cands) {
        std::error_code ec;
        if (std::filesystem::exists(c, ec)) return c.wstring();
    }
    return L"";
}

bool CPlayerEngine::GenerateEditingProxy(const std::wstring& masterPath, std::wstring& outProxyPath, std::wstring& outErr) {
    if (masterPath.empty() || !std::filesystem::exists(masterPath)) {
        outErr = L"Source file not found";
        return false;
    }
    std::filesystem::path p(masterPath);
    outProxyPath = (p.parent_path() / (p.stem().wstring() + L"_Proxy.mov")).wstring();

    // Locate ffmpeg.exe (app folder or PATH)
    wchar_t mod[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, mod, MAX_PATH);
    std::filesystem::path localFf = std::filesystem::path(mod).parent_path() / L"ffmpeg.exe";
    std::wstring ffExe;
    if (std::filesystem::exists(localFf)) {
        ffExe = localFf.wstring();
    } else {
        wchar_t found[MAX_PATH] = {};
        if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, found, nullptr) > 0) ffExe = found;
    }
    if (ffExe.empty()) {
        outErr = L"ffmpeg.exe not found — use Tools -> Download FFmpeg Runtime first";
        return false;
    }

    // Fast-scrub 720p editing proxy (_Proxy.mov) with all-intra-friendly GOP & preserved timecode
    std::wstring cmd = L"\"" + ffExe + L"\" -y -i \"" + masterPath +
        L"\" -vf \"scale=-2:'min(720,ih)'\" -c:v libx264 -preset veryfast -crf 22 -g 15 -pix_fmt yuv420p -c:a aac -b:a 128k -movflags +faststart \"" +
        outProxyPath + L"\"";
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        outErr = L"Failed to launch ffmpeg.exe";
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code != 0) {
        outErr = L"ffmpeg proxy encode exited with code " + std::to_wstring(code);
        return false;
    }
    return true;
}


bool CPlayerEngine::ToggleBookmark() {
    std::lock_guard<std::mutex> lock(m_markerMutex);
    double cur = m_currentPositionSec.load();
    for (auto it = m_bookmarks.begin(); it != m_bookmarks.end(); ++it) {
        if (std::abs(it->posSec - cur) < 2.0) {
            m_bookmarks.erase(it);
            return false; // Removed
        }
    }
    m_bookmarks.push_back({ cur, L"", L"" });
    std::sort(m_bookmarks.begin(), m_bookmarks.end(),
              [](const Bookmark& a, const Bookmark& b) { return a.posSec < b.posSec; });
    return true; // Added
}

std::vector<double> CPlayerEngine::GetBookmarks() const {
    std::vector<double> res;
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_markerMutex));
    for (const auto& b : m_bookmarks) res.push_back(b.posSec);
    return res;
}

void CPlayerEngine::RemoveBookmarkAt(int index) {
    std::lock_guard<std::mutex> lock(m_markerMutex);
    if (index >= 0 && index < (int)m_bookmarks.size())
        m_bookmarks.erase(m_bookmarks.begin() + index);
}

void CPlayerEngine::ClearBookmarks() {
    std::lock_guard<std::mutex> lock(m_markerMutex);
    m_bookmarks.clear();
}

void CPlayerEngine::RestoreBookmarks(const std::vector<double>& marks) {
    std::lock_guard<std::mutex> lock(m_markerMutex);
    m_bookmarks.clear();
    for (double pos : marks) m_bookmarks.push_back({ pos, L"", L"" });
    std::sort(m_bookmarks.begin(), m_bookmarks.end(),
              [](const Bookmark& a, const Bookmark& b) { return a.posSec < b.posSec; });
}

std::vector<Bookmark> CPlayerEngine::GetBookmarkList() const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_markerMutex));
    return m_bookmarks;
}

void CPlayerEngine::AddBookmark(double posSec, const std::wstring& name, const std::wstring& note) {
    std::lock_guard<std::mutex> lock(m_markerMutex);
    m_bookmarks.push_back({ posSec, name, note });
    std::sort(m_bookmarks.begin(), m_bookmarks.end(),
              [](const Bookmark& a, const Bookmark& b) { return a.posSec < b.posSec; });
}

void CPlayerEngine::SetBookmarkMeta(int index, const std::wstring& name, const std::wstring& note) {
    std::lock_guard<std::mutex> lock(m_markerMutex);
    if (index >= 0 && index < (int)m_bookmarks.size()) {
        m_bookmarks[index].name = name;
        m_bookmarks[index].note = note;
    }
}

void CPlayerEngine::RestoreBookmarkList(const std::vector<Bookmark>& marks) {
    std::lock_guard<std::mutex> lock(m_markerMutex);
    m_bookmarks = marks;
    std::sort(m_bookmarks.begin(), m_bookmarks.end(),
              [](const Bookmark& a, const Bookmark& b) { return a.posSec < b.posSec; });
}

bool CPlayerEngine::SeekNextMarker() {
    double cur = m_currentPositionSec.load();
    double target = -1.0;
    std::wstring jumpName;
    {
        std::lock_guard<std::mutex> lock(m_markerMutex);
        for (const auto& ch : m_chapters) {
            if (ch.startSec > cur + 1.0) {
                if (target < 0.0 || ch.startSec < target) {
                    target = ch.startSec;
                    jumpName = ch.title;
                }
            }
        }
        for (const auto& b : m_bookmarks) {
            if (b.posSec > cur + 1.0) {
                if (target < 0.0 || b.posSec < target) {
                    target = b.posSec;
                    jumpName = b.name;
                }
            }
        }
    }
    m_lastJumpName = jumpName;
    if (target >= 0.0 && m_durationSec > 0.0) {
        Seek(target / m_durationSec);
        return true;
    }
    return false;
}

bool CPlayerEngine::SeekPrevMarker() {
    double cur = m_currentPositionSec.load();
    double target = -1.0;
    std::wstring jumpName;
    {
        std::lock_guard<std::mutex> lock(m_markerMutex);
        for (const auto& ch : m_chapters) {
            if (ch.startSec < cur - 1.5) {
                if (ch.startSec > target) {
                    target = ch.startSec;
                    jumpName = ch.title;
                }
            }
        }
        for (const auto& b : m_bookmarks) {
            if (b.posSec < cur - 1.5) {
                if (b.posSec > target) {
                    target = b.posSec;
                    jumpName = b.name;
                }
            }
        }
    }
    m_lastJumpName = jumpName;
    if (target >= 0.0 && m_durationSec > 0.0) {
        Seek(target / m_durationSec);
        return true;
    } else if (cur > 2.0) {
        Seek(0.0);
        return true;
    }
    return false;
}

std::vector<double> CPlayerEngine::GetChapterRatios() const {
    std::vector<double> res;
    if (m_durationSec <= 0.0) return res;
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_markerMutex));
    for (const auto& ch : m_chapters) {
        res.push_back(ch.startSec / m_durationSec);
    }
    return res;
}

std::vector<std::wstring> CPlayerEngine::GetChapterTitles() const {
    std::vector<std::wstring> res;
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_markerMutex));
    for (const auto& ch : m_chapters) {
        res.push_back(ch.title);
    }
    return res;
}

std::vector<ChapterInfo> CPlayerEngine::GetChapters() const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_markerMutex));
    return m_chapters;
}

int CPlayerEngine::GetChapterIndexAt(double posSec) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_markerMutex));
    int idx = -1;
    for (size_t i = 0; i < m_chapters.size(); i++) {
        if (m_chapters[i].startSec <= posSec) idx = (int)i;
        else break;
    }
    return idx;
}

bool CPlayerEngine::SeekToChapter(int index) {
    std::vector<ChapterInfo> chapters;
    {
        std::lock_guard<std::mutex> lock(m_markerMutex);
        chapters = m_chapters;
    }
    if (index < 0 || index >= (int)chapters.size() || m_durationSec <= 0.0) return false;
    Seek(chapters[index].startSec / m_durationSec.load());
    return true;
}

std::vector<double> CPlayerEngine::GetBookmarkRatios() const {
    std::vector<double> res;
    if (m_durationSec <= 0.0) return res;
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_markerMutex));
    for (const auto& b : m_bookmarks) {
        res.push_back(b.posSec / m_durationSec);
    }
    return res;
}


bool CPlayerEngine::GenerateStoryboard(int rows, int cols, std::wstring* outPath) {
    if (m_filePath.empty() || m_durationSec <= 0.0) return false;

    ULONG_PTR gdiplusToken = 0;
    Gdiplus::GdiplusStartupInput gdiplusStartupInput;
    Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, NULL);

    int totalCells = rows * cols;
    int cellW = 320;
    int cellH = 180;
    if (m_videoCodecCtx && m_videoCodecCtx->width > 0 && m_videoCodecCtx->height > 0) {
        cellH = (int)(cellW * (double)m_videoCodecCtx->height / (double)m_videoCodecCtx->width);
        if (cellH < 120) cellH = 120;
        if (cellH > 240) cellH = 240;
    }

    int margin = 10;
    int pad = 16;
    int bannerH = 95;
    int canvasW = pad * 2 + cols * cellW + (cols - 1) * margin;
    int canvasH = pad * 2 + bannerH + rows * cellH + (rows - 1) * margin;

    HDC hdcScreen = GetDC(NULL);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = canvasW;
    bmi.bmiHeader.biHeight = -canvasH; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pBits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, &pBits, NULL, 0);
    HGDIOBJ oldBmp = SelectObject(hdcMem, hBmp);

    // 1. Background
    RECT rcCanvas = { 0, 0, canvasW, canvasH };
    HBRUSH hBg = CreateSolidBrush(RGB(14, 16, 22));
    FillRect(hdcMem, &rcCanvas, hBg);
    DeleteObject(hBg);

    // 2. Header Banner
    RECT rcBanner = { pad, pad, canvasW - pad, pad + bannerH - 10 };
    HBRUSH hBannerBg = CreateSolidBrush(RGB(22, 28, 40));
    HPEN hBannerBorder = CreatePen(PS_SOLID, 1, RGB(35, 75, 120));
    SelectObject(hdcMem, hBannerBg);
    SelectObject(hdcMem, hBannerBorder);
    RoundRect(hdcMem, rcBanner.left, rcBanner.top, rcBanner.right, rcBanner.bottom, 8, 8);
    DeleteObject(hBannerBg);
    DeleteObject(hBannerBorder);

    // Header Text
    HFONT hTitleFont = CreateFontW(
        -18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT hInfoFont = CreateFontW(
        -12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT hTagFont = CreateFontW(
        -11, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    SetBkMode(hdcMem, TRANSPARENT);

    std::wstring fn = L"Video File";
    uint64_t fileSize = 0;
    try {
        std::filesystem::path p(m_filePath);
        fn = p.filename().wstring();
        if (std::filesystem::exists(p)) fileSize = std::filesystem::file_size(p);
    } catch (...) {}

    // Title
    SelectObject(hdcMem, hTitleFont);
    SetTextColor(hdcMem, RGB(0, 220, 255));
    RECT rcTitle = { rcBanner.left + 16, rcBanner.top + 12, rcBanner.right - 16, rcBanner.top + 38 };
    DrawTextW(hdcMem, fn.c_str(), -1, &rcTitle, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    // Info details
    MediaStats st = GetStats();
    double sizeMb = (double)fileSize / (1024.0 * 1024.0);
    int totSec = (int)m_durationSec.load();
    wchar_t metaBuf[256];
    swprintf_s(metaBuf,
        L"Duration: %02d:%02d:%02d | Resolution: %dx%d (%.2f fps) | Size: %.1f MB | Codec: %s / %s | Bitrate: %lld kbps",
        totSec / 3600, (totSec % 3600) / 60, totSec % 60,
        st.width, st.height, st.fps, sizeMb,
        st.videoCodec.c_str(), st.audioCodec.c_str(), st.bitrate / 1000);

    SelectObject(hdcMem, hInfoFont);
    SetTextColor(hdcMem, RGB(180, 205, 230));
    RECT rcMeta = { rcBanner.left + 16, rcBanner.top + 45, rcBanner.right - 16, rcBanner.bottom - 10 };
    DrawTextW(hdcMem, metaBuf, -1, &rcMeta, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    // 3. Render Thumbnail Grid
    int startY = pad + bannerH;

    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            int idx = r * cols + c;
            double ratio = (double)(idx + 1) / (double)(totalCells + 1);
            int cx = pad + c * (cellW + margin);
            int cy = startY + r * (cellH + margin);

            std::vector<uint8_t> bgra;
            if (ExtractThumbnailAtRatio(ratio, cellW, cellH, bgra) && !bgra.empty()) {
                BITMAPINFO cellBmi = {};
                cellBmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                cellBmi.bmiHeader.biWidth = cellW;
                cellBmi.bmiHeader.biHeight = -cellH;
                cellBmi.bmiHeader.biPlanes = 1;
                cellBmi.bmiHeader.biBitCount = 32;
                cellBmi.bmiHeader.biCompression = BI_RGB;

                StretchDIBits(
                    hdcMem, cx, cy, cellW, cellH,
                    0, 0, cellW, cellH,
                    bgra.data(), &cellBmi, DIB_RGB_COLORS, SRCCOPY);
            } else {
                RECT rcEmpty = { cx, cy, cx + cellW, cy + cellH };
                HBRUSH hEmpty = CreateSolidBrush(RGB(20, 24, 32));
                FillRect(hdcMem, &rcEmpty, hEmpty);
                DeleteObject(hEmpty);
            }

            // Cell border
            HPEN hCellPen = CreatePen(PS_SOLID, 1, RGB(45, 55, 75));
            HGDIOBJ oldP = SelectObject(hdcMem, hCellPen);
            HGDIOBJ oldB = SelectObject(hdcMem, GetStockObject(NULL_BRUSH));
            Rectangle(hdcMem, cx, cy, cx + cellW, cy + cellH);
            SelectObject(hdcMem, oldP);
            SelectObject(hdcMem, oldB);
            DeleteObject(hCellPen);

            // Timecode badge
            double cellSec = ratio * m_durationSec.load();
            int cTot = (int)cellSec;
            wchar_t tb[32];
            swprintf_s(tb, L"%02d:%02d:%02d", cTot / 3600, (cTot % 3600) / 60, cTot % 60);

            SelectObject(hdcMem, hTagFont);
            RECT rcTagCalc = { 0, 0, 0, 0 };
            DrawTextW(hdcMem, tb, -1, &rcTagCalc, DT_CALCRECT);
            int tagW = (rcTagCalc.right - rcTagCalc.left) + 8;
            int tagH = (rcTagCalc.bottom - rcTagCalc.top) + 4;
            RECT rcTag = { cx + cellW - tagW - 4, cy + cellH - tagH - 4, cx + cellW - 4, cy + cellH - 4 };

            HBRUSH hTagBg = CreateSolidBrush(RGB(0, 0, 0));
            FillRect(hdcMem, &rcTag, hTagBg);
            DeleteObject(hTagBg);

            SetTextColor(hdcMem, RGB(255, 255, 255));
            DrawTextW(hdcMem, tb, -1, &rcTag, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }
    }

    // 4. Save PNG to disk
    std::wstring savePath;
    try {
        std::filesystem::path orig(m_filePath);
        savePath = (orig.parent_path() / (orig.stem().wstring() + L"_storyboard.png")).wstring();
    } catch (...) {
        savePath = L"storyboard.png";
    }

    {
        Gdiplus::Bitmap gdiBmp(hBmp, NULL);
        CLSID pngClsid;
        if (GetGdiplusEncoderClsid(L"image/png", &pngClsid) >= 0) {
            gdiBmp.Save(savePath.c_str(), &pngClsid, NULL);
        }
    }

    // 5. Copy image to Windows clipboard (CF_DIB)
    if (OpenClipboard(m_hwnd)) {
        EmptyClipboard();
        BITMAP bm;
        GetObject(hBmp, sizeof(bm), &bm);
        BITMAPINFOHEADER biHeader = {};
        biHeader.biSize = sizeof(BITMAPINFOHEADER);
        biHeader.biWidth = bm.bmWidth;
        biHeader.biHeight = bm.bmHeight;
        biHeader.biPlanes = 1;
        biHeader.biBitCount = 32;
        biHeader.biCompression = BI_RGB;

        DWORD dwLen = biHeader.biSize + bm.bmWidth * bm.bmHeight * 4;
        HGLOBAL hDIB = GlobalAlloc(GHND, dwLen);
        if (hDIB) {
            char* lpDIB = (char*)GlobalLock(hDIB);
            memcpy(lpDIB, &biHeader, sizeof(biHeader));
            GetDIBits(hdcScreen, hBmp, 0, bm.bmHeight, lpDIB + sizeof(biHeader), (BITMAPINFO*)&biHeader, DIB_RGB_COLORS);
            GlobalUnlock(hDIB);
            SetClipboardData(CF_DIB, hDIB);
        }
        CloseClipboard();
    }

    DeleteObject(hTitleFont);
    DeleteObject(hInfoFont);
    DeleteObject(hTagFont);
    SelectObject(hdcMem, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);

    Gdiplus::GdiplusShutdown(gdiplusToken);

    if (outPath) *outPath = savePath;
    return true;
}

static std::wstring FindFFmpegExecutable() {
    wchar_t modPath[MAX_PATH];
    GetModuleFileNameW(NULL, modPath, MAX_PATH);
    std::filesystem::path appDir = std::filesystem::path(modPath).parent_path();

    std::filesystem::path cand1 = appDir / L"ffmpeg.exe";
    if (std::filesystem::exists(cand1)) return cand1.wstring();

    std::filesystem::path cand2 = L"C:\\StarPlayer\\deps\\ffmpeg\\bin\\ffmpeg.exe";
    if (std::filesystem::exists(cand2)) return cand2.wstring();

    std::filesystem::path cand3 = L"C:\\StarPlayer\\deps\\ffmpeg_x86\\bin\\ffmpeg.exe";
    if (std::filesystem::exists(cand3)) return cand3.wstring();

    wchar_t found[MAX_PATH];
    if (SearchPathW(NULL, L"ffmpeg.exe", NULL, MAX_PATH, found, NULL) > 0) {
        return found;
    }
    return L"ffmpeg.exe";
}

bool CPlayerEngine::ExportAnimatedGif(double startSec, double durationSec, std::wstring* outPath) {
    return ExportAnimatedGifEx(startSec, durationSec, 12, 480, 1.0, outPath);
}

bool CPlayerEngine::ExportAnimatedGifEx(double startSec, double durationSec,
                                        int fps, int width, double speed,
                                        std::wstring* outPath) {
    if (m_filePath.empty() || m_durationSec <= 0.0) return false;

    if (startSec < 0.0) {
        if (m_loopPointA.load() >= 0 && m_loopPointB.load() > m_loopPointA.load()) {
            startSec = (double)m_loopPointA.load() / AV_TIME_BASE;
            durationSec = ((double)m_loopPointB.load() / AV_TIME_BASE) - startSec;
        } else {
            startSec = m_currentPositionSec.load();
            durationSec = 5.0;
        }
    }

    durationSec = (std::max)(1.0, (std::min)(15.0, durationSec));
    startSec = (std::max)(0.0, (std::min)(m_durationSec.load() - 0.5, startSec));
    if (fps <= 0) fps = 12;
    if (fps > 30) fps = 30;
    if (width <= 0) width = 480;
    if (width > 1920) width = 1920;
    if (speed <= 0.1) speed = 1.0;
    if (speed > 4.0) speed = 4.0;

    std::wstring savePath;
    try {
        std::filesystem::path orig(m_filePath);
        savePath = (orig.parent_path() / (orig.stem().wstring() + L"_clip.gif")).wstring();
    } catch (...) {
        savePath = L"clip.gif";
    }

    std::wstring ffmpeg = FindFFmpegExecutable();
    wchar_t cmd[1200];
    if (speed != 1.0) {
        swprintf_s(cmd,
            L"\"%s\" -ss %.2f -t %.2f -i \"%s\" "
            L"-vf \"fps=%d,scale=%d:-1:flags=lanczos,setpts=PTS/%.2f,split[s0][s1];[s0]palettegen[p];[s1][p]paletteuse\" -y \"%s\"",
            ffmpeg.c_str(), startSec, durationSec, m_filePath.c_str(),
            fps, width, speed, savePath.c_str());
    } else {
        swprintf_s(cmd,
            L"\"%s\" -ss %.2f -t %.2f -i \"%s\" "
            L"-vf \"fps=%d,scale=%d:-1:flags=lanczos,split[s0][s1];[s0]palettegen[p];[s1][p]paletteuse\" -y \"%s\"",
            ffmpeg.c_str(), startSec, durationSec, m_filePath.c_str(),
            fps, width, savePath.c_str());
    }

    STARTUPINFOW si = { sizeof(STARTUPINFOW) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};

    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 30000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }

    if (outPath) *outPath = savePath;
    return true;
}

bool CPlayerEngine::BurstCaptureFrames(double startSec, double endSec, double fps,
                                       std::wstring& outDir, int& outCount) {
    outCount = 0;
    if (m_filePath.empty() || m_durationSec <= 0.0) return false;

    if (startSec < 0.0 || endSec <= startSec) {
        if (m_loopPointA.load() >= 0 && m_loopPointB.load() > m_loopPointA.load()) {
            startSec = (double)m_loopPointA.load() / AV_TIME_BASE;
            endSec = (double)m_loopPointB.load() / AV_TIME_BASE;
        } else {
            startSec = m_currentPositionSec.load();
            endSec = startSec + 10.0;
        }
    }
    startSec = (std::max)(0.0, (std::min)(m_durationSec.load() - 0.2, startSec));
    endSec = (std::max)(startSec + 0.2, (std::min)(m_durationSec.load(), endSec));
    if (fps <= 0) fps = 2;
    if (fps > 30) fps = 30;

    try {
        std::filesystem::path orig(m_filePath);
        wchar_t tag[64];
        swprintf_s(tag, L"_burst_%ds", (int)startSec);
        outDir = (orig.parent_path() / (orig.stem().wstring() + tag)).wstring();
        CreateDirectoryW(outDir.c_str(), nullptr);

        std::wstring ffmpeg = FindFFmpegExecutable();
        wchar_t cmd[1200];
        swprintf_s(cmd,
            L"\"%s\" -ss %.2f -t %.2f -i \"%s\" -vf fps=%.2f -start_number 0 -y \"%s\\%s_burst_%%04d.png\"",
            ffmpeg.c_str(), startSec, endSec - startSec, m_filePath.c_str(),
            fps, outDir.c_str(), orig.stem().wstring().c_str());

        STARTUPINFOW si = { sizeof(STARTUPINFOW) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
            return false;
        // Scale the wait with segment length (2 min cap)
        DWORD waitMs = (DWORD)(10000 + (endSec - startSec) * 4000);
        if (waitMs > 120000) waitMs = 120000;
        WaitForSingleObject(pi.hProcess, waitMs);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);

        for (const auto& entry : std::filesystem::directory_iterator(outDir)) {
            if (entry.path().extension() == L".png") outCount++;
        }
        return outCount > 0;
    } catch (...) {
        return false;
    }
}

bool CPlayerEngine::TrimAndExportClip(double startSec, double endSec, std::wstring* outPath) {
    if (m_filePath.empty() || m_durationSec <= 0.0) return false;

    if (startSec < 0.0 || endSec <= startSec) {
        if (m_loopPointA.load() >= 0 && m_loopPointB.load() > m_loopPointA.load()) {
            startSec = (double)m_loopPointA.load() / AV_TIME_BASE;
            endSec = (double)m_loopPointB.load() / AV_TIME_BASE;
        } else {
            startSec = (std::max)(0.0, m_currentPositionSec.load() - 15.0);
            endSec = (std::min)(m_durationSec.load(), startSec + 30.0);
        }
    }

    startSec = (std::max)(0.0, (std::min)(m_durationSec.load() - 0.2, startSec));
    endSec = (std::max)(startSec + 0.2, (std::min)(m_durationSec.load(), endSec));

    std::wstring savePath;
    try {
        std::filesystem::path orig(m_filePath);
        std::wstring inExt = orig.extension().wstring();
        std::wstring lowerExt = inExt;
        std::transform(lowerExt.begin(), lowerExt.end(), lowerExt.begin(), ::towlower);
        bool isRealMedia = (lowerExt == L".rm" || lowerExt == L".rmvb" || lowerExt == L".rv" || lowerExt == L".ra" || lowerExt == L".ram" || lowerExt == L".rpm");

        wchar_t tag[64];
        swprintf_s(tag, L"_trim_%ds_%ds", (int)startSec, (int)endSec);
        std::wstring outExt = isRealMedia ? L".mp4" : inExt;
        savePath = (orig.parent_path() / (orig.stem().wstring() + tag + outExt)).wstring();
    } catch (...) {
        savePath = L"trimmed_clip.mp4";
    }

    std::wstring ffmpeg = FindFFmpegExecutable();
    wchar_t cmd[1024];
    std::filesystem::path origP(m_filePath);
    std::wstring extP = origP.extension().wstring();
    std::transform(extP.begin(), extP.end(), extP.begin(), ::towlower);
    bool isRealMedia = (extP == L".rm" || extP == L".rmvb" || extP == L".rv" || extP == L".ra" || extP == L".ram" || extP == L".rpm");

    if (isRealMedia) {
        swprintf_s(cmd,
            L"\"%s\" -ss %.3f -to %.3f -i \"%s\" -c:v libx264 -preset fast -crf 22 -c:a aac -b:a 192k -y \"%s\"",
            ffmpeg.c_str(), startSec, endSec, m_filePath.c_str(), savePath.c_str());
    } else {
        swprintf_s(cmd,
            L"\"%s\" -ss %.3f -to %.3f -i \"%s\" -c copy -avoid_negative_ts make_zero -y \"%s\"",
            ffmpeg.c_str(), startSec, endSec, m_filePath.c_str(), savePath.c_str());
    }

    STARTUPINFOW si = { sizeof(STARTUPINFOW) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};

    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 30000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }

    if (outPath) *outPath = savePath;
    return true;
}

bool CPlayerEngine::ExtractAudioTrack(const std::wstring& outPath, std::wstring& err) {
    if (m_filePath.empty()) {
        err = L"No media file is currently open";
        return false;
    }

    std::wstring savePath = outPath;
    if (savePath.empty()) {
        wchar_t myMusic[MAX_PATH] = {};
        if (SHGetFolderPathW(NULL, CSIDL_MYMUSIC, NULL, SHGFP_TYPE_CURRENT, myMusic) != S_OK) {
            wcscpy_s(myMusic, L".");
        }
        std::filesystem::path orig(m_filePath);
        savePath = (std::filesystem::path(myMusic) / (orig.stem().wstring() + L"_extracted.mp3")).wstring();
    }

    std::wstring ffmpeg = FindFFmpegExecutable();
    wchar_t cmd[2048];
    std::filesystem::path outP(savePath);
    std::wstring ext = outP.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);

    if (ext == L".wav") {
        swprintf_s(cmd, L"\"%s\" -y -i \"%s\" -vn -c:a pcm_s16le \"%s\"",
                   ffmpeg.c_str(), m_filePath.c_str(), savePath.c_str());
    } else {
        swprintf_s(cmd, L"\"%s\" -y -i \"%s\" -vn -q:a 2 \"%s\"",
                   ffmpeg.c_str(), m_filePath.c_str(), savePath.c_str());
    }

    STARTUPINFOW si = { sizeof(STARTUPINFOW) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};

    if (!CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        err = L"Failed to launch audio extraction process";
        return false;
    }

    WaitForSingleObject(pi.hProcess, 60000);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (exitCode != 0 || !std::filesystem::exists(savePath) || std::filesystem::file_size(savePath) == 0) {
        err = L"Audio extraction failed or produced empty file";
        return false;
    }

    return true;
}


