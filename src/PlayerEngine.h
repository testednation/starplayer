#pragma once
#include "Common.h"
#include "VideoRenderer.h"
#ifdef STARPLAYER_XP
#include "AudioRendererDSound.h"
typedef CAudioRendererDSound CAudioRenderer;
#else
#include "AudioRenderer.h"
#endif
#include <thread>
#include <condition_variable>
#include <vector>
#include <string>
#include <unordered_map>

enum HWAccelType {
    HW_ACCEL_NONE = 0,
    HW_ACCEL_D3D11VA = 1,
    HW_ACCEL_DXVA2 = 2
};

struct PeekTile {
    double ratio = 0.0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;
    bool ready = false;
};

struct SubtitleItem {
    int64_t startMs = 0;
    int64_t endMs = 0;
    std::wstring text;
    bool hasColor = false;
    COLORREF color = RGB(255, 255, 255);
    int alignment = 2; // ASS \an1..9 (2 = bottom-center, 8 = top-center)
};

struct ChapterInfo {
    double startSec;
    double endSec;
    std::wstring title;
};

// .lrc synced lyrics line
struct LrcLine {
    int64_t timeMs;
    std::wstring text;
};

// Named bookmark with free-text note (PotPlayer-style)
struct Bookmark {
    double posSec;
    std::wstring name;
    std::wstring note;
};

struct MediaStats {
    std::wstring videoCodec;
    std::wstring audioCodec;
    std::wstring decoder;
    std::wstring timecodeStart;
    std::wstring reelName;
    int width;
    int height;
    double fps;
    int sampleRate;
    int channels;
    int64_t bitrate;
};

class CPlayerEngine {
private:
    std::wstring m_filePath;
    ComPtr<IStream> m_pStream;
    DWORD m_dwGitCookie;
    HWND m_hwnd;

    // FFmpeg structures
    AVFormatContext* m_fmtCtx;
    AVIOContext* m_avioCtx;
    uint8_t* m_avioBuffer;

    // JPLAY Memory Playback (full-file RAM buffer, zero disk I/O during playback)
    struct MemoryFileBuffer {
        uint8_t* data = nullptr;
        size_t size = 0;
        int64_t pos = 0;
        bool locked = false;
    };
    MemoryFileBuffer m_memFile;
    bool m_memoryPlaybackLoaded;

    // Next-track RAM pre-fetch (for zero-gap Memory Playback transitions)
    std::mutex m_prefetchMutex;
    std::wstring m_prefetchPath;
    MemoryFileBuffer m_prefetchBuf;
    std::thread m_prefetchThread;

    // Embedded Album Cover Art (64x64 BGRA for Floating Play Info)
    mutable std::mutex m_coverMutex;
    std::vector<uint8_t> m_coverBgra;
    int m_coverW;
    int m_coverH;

    // Track EOF flag (for gapless auto-advance in playlist)
    std::atomic<bool> m_eofSignaled;
    std::atomic<bool> m_loopAtEof;

    AVCodecContext* m_videoCodecCtx;
    AVCodecContext* m_audioCodecCtx;
    int m_videoStreamIdx;
    int m_audioStreamIdx;
    AVRational m_videoTimeBase;
    AVRational m_audioTimeBase;

    SwsContext* m_swsCtx;
    SwrContext* m_swrCtx;

    // Thumbnail extractor: separate demux/decode contexts (seek+decode for
    // storyboards / hover previews without touching the live decode loop)
    AVFormatContext* m_thumbFmt;
    AVCodecContext*  m_thumbCodec;
    int              m_thumbStream;
    std::wstring     m_thumbSource;
    std::mutex       m_thumbMutex;
    bool EnsureThumbExtractor();
    void ReleaseThumbExtractor();

    // Async Non-Blocking Video Peek Worker + LRU Frame Cache (zero UI stutter on hover/scrub/filmstrip)
    struct PeekCacheEntry {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> bgra;
        uint64_t stamp = 0;
    };
    struct PeekJob {
        int key = 0;
        double ratio = 0.0;
        int width = 224;
        int height = 126;
        bool highPriority = true;
    };
    std::thread m_peekThread;
    std::mutex m_peekLifecycleMutex;
    std::mutex m_peekMutex;
    std::condition_variable m_peekCv;
    std::atomic<bool> m_peekRunning;
    std::unordered_map<int, PeekCacheEntry> m_peekCache;
    std::vector<PeekJob> m_peekQueue;
    std::wstring m_peekCacheSource;
    HWND m_peekNotifyHwnd;
    uint64_t m_peekStampCounter;
    void StartPeekWorkerIfNeeded();
    void StopPeekWorker();
    void PeekWorkerLoop();

    // Multi-Audio Track Discovery
    std::vector<int> m_audioStreams;
    int m_currentAudioTrackIndex;
    std::atomic<int> m_targetAudioTrackIndex;
    std::atomic<int64_t> m_audioSyncOffsetMs;

    // Subtitles (Primary + Secondary Dual-Subtitles & ASS/SSA Rich Styling)
    std::vector<SubtitleItem> m_subtitles;
    std::vector<SubtitleItem> m_subtitlesSecondary;
    std::atomic<bool> m_subtitlesEnabled;
    std::atomic<bool> m_dualSubtitlesEnabled;
    std::atomic<int64_t> m_subtitleSyncOffsetMs;
    std::wstring m_activeSubtitleText;
    std::mutex m_subMutex;
    std::vector<int> m_subtitleStreams;
    int m_activeSubtitleStreamIndex;

    // Chapters & Bookmarks
    std::vector<ChapterInfo> m_chapters;
    std::vector<Bookmark> m_bookmarks;
    std::mutex m_markerMutex;
    std::wstring m_lastJumpName;   // name of the bookmark last jumped to

    // .lrc Synced Lyrics
    std::vector<LrcLine> m_lyrics;
    std::mutex m_lyricsMutex;

    // A-B Repeat Loop & QuickTime Palindrome Loop
    std::atomic<int64_t> m_loopPointA; // pts in AV_TIME_BASE (-1 = unset)
    std::atomic<int64_t> m_loopPointB; // pts in AV_TIME_BASE (-1 = unset)
    std::atomic<bool> m_isPalindromeLoop;

    // Hardware Acceleration
    HWAccelType m_hwAccelType;
    std::atomic<bool> m_hwFallbackToSw{false};
    AVBufferRef* m_hwDeviceCtx;
    AVPixelFormat m_hwPixFmt;

    // Subsystems
    CVideoRenderer m_videoRenderer;
    CAudioRenderer m_audioRenderer;

    // Threading & State
    std::thread m_decodeThread;
    std::mutex m_engineLock;
    std::condition_variable m_cvWake;

    std::atomic<bool> m_isRunning;
    std::atomic<bool> m_isPaused;
    std::atomic<bool> m_seekRequested;
    std::atomic<int64_t> m_seekTargetPts;
    std::atomic<int> m_stepFrameRequest;

    std::atomic<double> m_currentPositionSec;
    std::atomic<double> m_durationSec;
    std::atomic<bool> m_isMuted;
    std::atomic<float> m_playbackSpeed;
    std::atomic<bool> m_isStillImage;

    // Async Non-Blocking Open (Zero UI Freeze)
    std::thread m_openThread;
    std::atomic<bool> m_isOpening;
    std::atomic<bool> m_abortOpen;
    std::atomic<uint64_t> m_openGen;
    std::mutex m_openMutex;

    // Background Timeline Audio Waveform Peak Extractor
    std::thread m_waveformThread;
    std::atomic<bool> m_abortWaveform;
    std::vector<float> m_timelineWaveform;
    mutable std::mutex m_waveformMutex;

    // Pro Production Metadata (KitSlate MXF / ProRes SMPTE Timecode & Reel)
    std::wstring m_startTimecodeStr;
    std::wstring m_reelName;
    double m_startTimecodeSec;
    double m_videoFps;

public:
    CPlayerEngine();
    ~CPlayerEngine();

    bool OpenMedia(const wchar_t* filePath, HWND hwnd, bool autoPlay = false);
    bool OpenMediaStream(IStream* pStream, HWND hwnd, bool autoPlay = false);
    void OpenMediaAsync(const wchar_t* filePath, HWND hwnd, bool autoPlay, UINT completeMsg);
    void CancelPendingOpen();
    bool IsOpening() const { return m_isOpening.load(); }
    bool IsStillImage() const { return m_isStillImage.load(); }
    void GetTimelineWaveform(std::vector<float>& outPeaks) const;
    void GetLoudnessStats(float& outLufs, float& outTruePeakDb) const {
        m_audioRenderer.GetLoudnessStats(outLufs, outTruePeakDb);
    }
    bool HasVideo() const { return m_videoStreamIdx >= 0; }

    // JPLAY Audiophile Engine API
    void SetJplayConfig(const JplayConfig& cfg, bool reinitAudioIfActive = true);
    JplayConfig GetJplayConfig() const { return m_audioRenderer.GetJplayConfig(); }
    JplayTelemetry GetJplayTelemetry() const;
    bool IsMemoryPlaybackLoaded() const { return m_memoryPlaybackLoaded; }
    size_t GetMemoryPlaybackBytes() const { return m_memFile.size; }
    void PrefetchNextFileToRam(const std::wstring& nextPath);
    void ClearRamPrefetch();

    // v2.4.0 Audiophile Extensions & Cover Art
    static std::vector<AudioOutputDevice> EnumerateOutputDevices() { return CAudioRenderer::EnumerateOutputDevices(); }
    void SetOutputDeviceId(const std::wstring& devId);
    std::wstring GetOutputDeviceId() const { return m_audioRenderer.GetOutputDeviceId(); }
    std::wstring GetActiveDeviceName() const { return m_audioRenderer.GetActiveDeviceName(); }
    void SetReplayGainMode(ReplayGainMode m) { m_audioRenderer.SetReplayGainMode(m); }
    ReplayGainMode GetReplayGainMode() const { return m_audioRenderer.GetReplayGainMode(); }
    void SetAutoEqPreset(AutoEqPreset p) { m_audioRenderer.SetAutoEqPreset(p); }
    AutoEqPreset GetAutoEqPreset() const { return m_audioRenderer.GetAutoEqPreset(); }
    void ToggleVocalRemover() { m_audioRenderer.ToggleVocalRemover(); }
    bool IsVocalRemoverEnabled() const { return m_audioRenderer.IsVocalRemoverEnabled(); }
    bool LoadConvolverIr(const std::wstring& wavPath) { return m_audioRenderer.LoadConvolverIr(wavPath); }
    void ClearConvolverIr() { m_audioRenderer.ClearConvolverIr(); }
    bool IsConvolverEnabled() const { return m_audioRenderer.IsConvolverEnabled(); }
    std::wstring GetConvolverName() const { return m_audioRenderer.GetConvolverName(); }
    bool GetCoverArtBgra(std::vector<uint8_t>& outBgra, int& outW, int& outH) const;
    void SetLoopAtEof(bool loop) { m_loopAtEof = loop; }
    bool ConsumeEofSignaled() { return m_eofSignaled.exchange(false); }
    void Play();
    void Pause();
    void TogglePlay();
    void Seek(double ratio);
    void SeekRelative(double deltaSec);
    void VolumeChange(float delta);
    void SetVolume(float vol);
    void Stop();
    void Close();

    void Resize(int w, int h);
    void SetMuted(bool muted);
    void ToggleMute();
    bool IsMuted() const { return m_isMuted; }
    bool IsPlaying() const { return m_isRunning && !m_isPaused; }
    double GetPosition() const { return m_currentPositionSec; }
    double GetDuration() const { return m_durationSec; }
    float GetVolume() const { return m_audioRenderer.GetVolume(); }

    void SetSpeed(float speed);
    void CycleSpeed();
    float GetSpeed() const { return m_playbackSpeed.load(); }
    void TogglePitchPreserve() { m_audioRenderer.TogglePitchPreserve(); }
    bool IsPitchPreserveEnabled() const { return m_audioRenderer.IsPitchPreserveEnabled(); }

    // Multi-Audio Track
    int GetAudioTrackCount() const { return (int)m_audioStreams.size(); }
    int GetCurrentAudioTrack() const { return m_currentAudioTrackIndex; }
    int CycleAudioTrack();

    // Audio / Video Sync Fine-Tuning
    void AdjustAudioSync(int deltaMs) { m_audioSyncOffsetMs += deltaMs; }
    void ResetAudioSync() { m_audioSyncOffsetMs = 0; }
    int64_t GetAudioSyncOffsetMs() const { return m_audioSyncOffsetMs.load(); }

    // Hardware Acceleration Switcher
    HWAccelType GetHWAccel() const { return m_hwAccelType; }
    const wchar_t* GetHWAccelName() const;
    void SetHWAccel(HWAccelType type);
    const wchar_t* CycleHWAccel();

    // Subtitles (Primary, Dual-Subtitles & ASS/SSA Rich Styling)
    void ToggleSubtitles();
    bool AreSubtitlesEnabled() const { return m_subtitlesEnabled.load(); }
    std::wstring GetCurrentSubtitle();
    bool GetCurrentSubtitleStyled(std::wstring& outText, bool& outHasColor, COLORREF& outColor);
    bool LoadSecondarySubtitleFile(const std::wstring& subPath);
    void ClearSecondarySubtitles();
    std::wstring GetCurrentSecondarySubtitle();
    bool HasSecondarySubtitles() const { return !m_subtitlesSecondary.empty(); }
    void ToggleDualSubtitles() { m_dualSubtitlesEnabled = !m_dualSubtitlesEnabled.load(); }
    bool AreDualSubtitlesEnabled() const { return m_dualSubtitlesEnabled.load(); }
    void AdjustSubtitleSync(int deltaMs) { m_subtitleSyncOffsetMs += deltaMs; }
    void ResetSubtitleSync() { m_subtitleSyncOffsetMs = 0; }
    int64_t GetSubtitleSyncOffsetMs() const { return m_subtitleSyncOffsetMs.load(); }
    bool LoadSubtitleFile(const std::wstring& subPath);
    void LoadExternalSubtitles(const std::wstring& mediaPath);
    int GetSubtitleStreamCount() const { return (int)m_subtitleStreams.size(); }
    int GetCurrentSubtitleStream() const { return m_activeSubtitleStreamIndex; }
    std::wstring CycleSubtitleStream();

    // Chapters & Bookmarks
    bool ToggleBookmark();
    bool SeekNextMarker();
    bool SeekPrevMarker();
    std::vector<double> GetChapterRatios() const;
    std::vector<std::wstring> GetChapterTitles() const;
    std::vector<double> GetBookmarkRatios() const;
    std::vector<ChapterInfo> GetChapters() const;
    int GetChapterIndexAt(double posSec) const;
    bool SeekToChapter(int index);
    std::vector<double> GetBookmarks() const;
    void RemoveBookmarkAt(int index);
    void ClearBookmarks();
    void RestoreBookmarks(const std::vector<double>& marks);
    // Named bookmarks (v1.11)
    std::vector<Bookmark> GetBookmarkList() const;
    void AddBookmark(double posSec, const std::wstring& name, const std::wstring& note);
    void SetBookmarkMeta(int index, const std::wstring& name, const std::wstring& note);
    void RestoreBookmarkList(const std::vector<Bookmark>& marks);
    std::wstring GetLastJumpBookmarkName() const { return m_lastJumpName; }

    // .lrc Synced Lyrics
    bool LoadLyricsFile(const std::wstring& lrcPath);
    bool HasLyrics() const { return !m_lyrics.empty(); }
    void GetCurrentLyric(std::wstring& cur, std::wstring& next);

    // Video Rotation & Flip
    void Rotate90() { m_videoRenderer.Rotate90(); }
    void ToggleFlipHorizontal() { m_videoRenderer.ToggleFlipHorizontal(); }
    int GetRotationDegrees() const { return m_videoRenderer.GetRotationDegrees(); }
    bool IsFlippedHorizontal() const { return m_videoRenderer.IsFlippedHorizontal(); }

    // Frame Stepping
    void StepFrame(int direction);

    // Snapshot Capture & Clipboard
    bool CaptureSnapshot(std::wstring& outSavedPath);
    bool CaptureSnapshotEx(std::wstring& outSavedPath, bool asJpeg);
    bool CopyFrameToClipboard();

    // Burst Capture: save stills between two timestamps via ffmpeg image2
    bool BurstCaptureFrames(double startSec, double endSec, double fps,
                            std::wstring& outDir, int& outCount);

    // Thumbnail extraction at an arbitrary position. Uses a separate
    // demux/decode context so storyboards and hover previews show the frame
    // at the requested position without disturbing live playback.
    bool ExtractThumbnailAtRatio(double ratio, int outW, int outH, std::vector<uint8_t>& outBgra);
    bool GetPeekThumbnailAsync(double ratio, int outW, int outH, HWND notifyHwnd, std::vector<uint8_t>& outBgra);
    void GetPeekFilmstripAsync(int count, double winStartRatio, double winEndRatio, int tileW, int tileH,
                               HWND notifyHwnd, std::vector<PeekTile>& outTiles);
    CVideoRenderer* GetVideoRenderer() { return &m_videoRenderer; }

    // Color Adjustments
    void AdjustBrightness(int delta) { m_videoRenderer.AdjustBrightness(delta); }
    void AdjustContrast(float delta) { m_videoRenderer.AdjustContrast(delta); }
    void AdjustSaturation(float delta) { m_videoRenderer.AdjustSaturation(delta); }
    void ResetColorAdjustments() { m_videoRenderer.ResetColorAdjustments(); }
    int GetBrightness() const { return m_videoRenderer.GetBrightness(); }
    float GetContrast() const { return m_videoRenderer.GetContrast(); }
    float GetSaturation() const { return m_videoRenderer.GetSaturation(); }

    // Audio Normalizer
    void ToggleNormalizer() { m_audioRenderer.ToggleNormalizer(); }
    bool IsNormalizerEnabled() const { return m_audioRenderer.IsNormalizerEnabled(); }

    // PotPlayer Audio Clarity / Noise Reduction / Voice Emphasis / Crystality
    void ToggleNoiseReduction() { m_audioRenderer.ToggleNoiseReduction(); }
    bool IsNoiseReductionEnabled() const { return m_audioRenderer.IsNoiseReductionEnabled(); }

    void ToggleVoiceEmphasis() { m_audioRenderer.ToggleVoiceEmphasis(); }
    bool IsVoiceEmphasisEnabled() const { return m_audioRenderer.IsVoiceEmphasisEnabled(); }

    void ToggleCrystality() { m_audioRenderer.ToggleCrystality(); }
    bool IsCrystalityEnabled() const { return m_audioRenderer.IsCrystalityEnabled(); }

    // CyberLink & WinDVD Audio Enhancements (Headphone Virtual Surround & Dialogue Clarifier)
    void ToggleVirtualSurround() { m_audioRenderer.ToggleVirtualSurround(); }
    void SetVirtualSurround(bool on) { m_audioRenderer.SetVirtualSurround(on); }
    bool IsVirtualSurroundEnabled() const { return m_audioRenderer.IsVirtualSurroundEnabled(); }

    void ToggleDialogueClarifier() { m_audioRenderer.ToggleDialogueClarifier(); }
    void SetDialogueClarifier(bool on) { m_audioRenderer.SetDialogueClarifier(on); }
    bool IsDialogueClarifierEnabled() const { return m_audioRenderer.IsDialogueClarifierEnabled(); }

    // v2.6.0: VLC Stereo Mode, Compressor & PowerDVD TrueTheater Audio
    void SetStereoMode(AudioStereoMode m) { m_audioRenderer.SetStereoMode(m); }
    AudioStereoMode GetStereoMode() const { return m_audioRenderer.GetStereoMode(); }
    void ToggleAudioCompressor() { m_audioRenderer.ToggleCompressor(); }
    bool IsAudioCompressorEnabled() const { return m_audioRenderer.IsCompressorEnabled(); }
    void SetTrueTheaterAudioEnv(TrueTheaterAudioEnv e) { m_audioRenderer.SetTrueTheaterAudioEnv(e); }
    TrueTheaterAudioEnv GetTrueTheaterAudioEnv() const { return m_audioRenderer.GetTrueTheaterAudioEnv(); }
    void ToggleTrueTheaterBass() { m_audioRenderer.ToggleTrueTheaterBass(); }
    void SetTrueTheaterBass(bool on) { m_audioRenderer.SetTrueTheaterBass(on); }
    bool IsTrueTheaterBassEnabled() const { return m_audioRenderer.IsTrueTheaterBassEnabled(); }
    void SetAudioSyncOffsetMs(int64_t ms) { m_audioSyncOffsetMs = (std::max)((int64_t)-5000, (std::min)((int64_t)5000, ms)); }

    // Dolby 3D Spatial Sound Engine
    void SetDolby3DMode(Dolby3DMode mode) { m_audioRenderer.SetDolby3DMode(mode); }
    Dolby3DMode GetDolby3DMode() const { return m_audioRenderer.GetDolby3DMode(); }
    const wchar_t* CycleDolby3DMode() { return m_audioRenderer.CycleDolby3DMode(); }

    // Audio Artifact Smoother / De-Clicker
    void ToggleAudioSmoother() { m_audioRenderer.ToggleAudioSmoother(); }
    void SetAudioSmoother(bool on) { m_audioRenderer.SetAudioSmoother(on); }
    bool IsAudioSmootherEnabled() const { return m_audioRenderer.IsAudioSmootherEnabled(); }

    // Real-Time Shaky Footage Stabilization
    void SetStabilizationMode(StabilizationMode mode) { m_videoRenderer.SetStabilizationMode(mode); }
    StabilizationMode GetStabilizationMode() const { return m_videoRenderer.GetStabilizationMode(); }
    const wchar_t* CycleStabilizationMode() { return m_videoRenderer.CycleStabilizationMode(); }

    // 10-Band Audio Equalizer & Real-time Spectrum
    int CycleEqualizer() { return m_audioRenderer.CycleEqualizer(); }
    void SetEqualizerPreset(int preset) { m_audioRenderer.SetEqualizerPreset(preset); }
    int GetEqualizerPreset() const { return m_audioRenderer.GetEqualizerPreset(); }
    const wchar_t* GetEqualizerPresetName() const { return m_audioRenderer.GetEqualizerPresetName(); }
    void GetSpectrum(float* outBands, int count) { m_audioRenderer.GetSpectrum(outBands, count); }
    void GetWaveform(float* out, int count) { m_audioRenderer.GetWaveform(out, count); }
    // Custom EQ (gain in dB per band, -12..+12; switches preset to "Custom")
    void SetEqGains(const float gains[10]) { m_audioRenderer.SetEqGains(gains); }
    void GetEqGains(float outGains[10]) const { m_audioRenderer.GetEqGains(outGains); }

    // A-B Loop & QuickTime Palindrome Bounce Loop
    void SetLoopPointA();
    void SetLoopPointB();
    void ClearLoop();
    void TogglePalindromeLoop() { m_isPalindromeLoop = !m_isPalindromeLoop.load(); }
    bool IsPalindromeLoop() const { return m_isPalindromeLoop.load(); }
    bool HasLoopA() const { return m_loopPointA.load() >= 0; }
    bool HasLoopB() const { return m_loopPointB.load() >= 0; }
    double GetLoopRatioA() const { return (m_loopPointA.load() >= 0 && m_durationSec > 0.0) ? (double)m_loopPointA.load() / (m_durationSec * AV_TIME_BASE) : -1.0; }
    double GetLoopRatioB() const { return (m_loopPointB.load() >= 0 && m_durationSec > 0.0) ? (double)m_loopPointB.load() / (m_durationSec * AV_TIME_BASE) : -1.0; }

    MediaStats GetStats();

    // VideoPeek & RealPlayer Features: Storyboard, GIF Export & Video Trimmer
    bool GenerateStoryboard(int rows = 4, int cols = 4, std::wstring* outPath = nullptr);
    bool ExportAnimatedGif(double startSec = -1.0, double durationSec = -1.0, std::wstring* outPath = nullptr);
    bool ExportAnimatedGifEx(double startSec, double durationSec, int fps, int width, double speed,
                             std::wstring* outPath = nullptr);
    bool TrimAndExportClip(double startSec = -1.0, double endSec = -1.0, std::wstring* outPath = nullptr);
    bool ExtractAudioTrack(const std::wstring& outPath, std::wstring& err);
    std::wstring GetCurrentFilePath() const { return m_filePath; }

    // KitSlate Pro Production Suite: SMPTE Timecode, EDL Export, Transcript Export, Editing Proxies
    std::wstring FormatSmpteTimecode(double posSec) const;
    std::wstring GetStartTimecode() const { return m_startTimecodeStr; }
    std::wstring GetReelName() const { return m_reelName; }
    double GetStartTimecodeSec() const { return m_startTimecodeSec; }
    double GetVideoFps() const { return m_videoFps; }
    void GetSubtitlesCopy(std::vector<SubtitleItem>& outSubs) const;
    bool ExportEdl(const std::wstring& outPath, std::wstring& outErr);
    bool ExportTranscriptAndNotes(const std::wstring& outPath, int fmtKind, std::wstring& outErr); // 0=txt, 1=srt, 2=json
    static std::wstring FindEditingProxy(const std::wstring& masterPath);
    static bool GenerateEditingProxy(const std::wstring& masterPath, std::wstring& outProxyPath, std::wstring& outErr);

private:
    bool InitStreamsAndStart(bool autoPlay);
    void DecodeLoop();
    void CleanupFFmpeg();
    void StartWaveformExtraction(const std::wstring& path);
    void StopWaveformExtraction();
    static bool ParseSubtitleFileInternal(const std::wstring& subPath, std::vector<SubtitleItem>& outSubs);
    static int InterruptCallback(void* opaque);

    static enum AVPixelFormat GetHwFormat(AVCodecContext* ctx, const enum AVPixelFormat* pix_fmts);
    static int ReadStreamCallback(void* opaque, uint8_t* buf, int buf_size);
    static int64_t SeekStreamCallback(void* opaque, int64_t offset, int whence);
    static int ReadMemoryCallback(void* opaque, uint8_t* buf, int buf_size);
    static int64_t SeekMemoryCallback(void* opaque, int64_t offset, int whence);
    void ReleaseMemoryFileBuffer();
};
