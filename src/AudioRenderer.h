#pragma once
#include "Common.h"
#include "TimeStretcher.h"
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <vector>
#include <thread>
#include <mutex>
#include <atomic>

enum EQPreset {
    EQ_FLAT = 0,
    EQ_ROCK,
    EQ_POP,
    EQ_BASS_BOOST,
    EQ_VOCAL,
    EQ_CINEMA,
    EQ_TECHNO,
    EQ_PRESET_COUNT
};

enum Dolby3DMode {
    DOLBY_3D_OFF = 0,
    DOLBY_3D_CINEMA,     // Virtual 7.1 Theater (wide surround + LFE warmth + early reflections)
    DOLBY_3D_HEADPHONE,  // Binaural HRTF Atmos (precision externalization + pinna elevation)
    DOLBY_3D_CONCERT,    // Concert Hall (expansive acoustic spatial field)
    DOLBY_3D_COUNT
};

// JPLAY Audiophile Engine Modes
enum JplayEngineMode {
    JPLAY_ENGINE_STANDARD = 0,   // Default smooth WASAPI shared engine
    JPLAY_ENGINE_CLASSIC,        // Low-jitter event-driven + MMCSS Pro Audio
    JPLAY_ENGINE_RIVER,          // Tight pacing + RAM ring + core affinity + Time-Critical
    JPLAY_ENGINE_XTREAM,         // Extended VirtualLock RAM pre-buffer + 0.5ms timer + core affinity
    JPLAY_ENGINE_ULTRASTREAM,    // Lowest-jitter DAC Link direct feed + Pro Audio + spin sync
    JPLAY_ENGINE_COUNT
};

struct JplayConfig {
    JplayEngineMode engine = JPLAY_ENGINE_STANDARD;
    bool exclusiveMode = false;      // WASAPI Exclusive (Event-Driven, native DAC sample rate)
    int dacLinkHz = 10;              // 10, 40, 100, 200, 350, 500, 700, 1000 Hz
    bool bitPerfect = false;         // Pure Direct: bypass all DSP, EQ, smoother, clipper, WSOLA
    bool memoryPlayback = false;     // Full-track RAM preload (0 disk I/O during playback)
    int memoryCapMb = 512;           // Max file size (MB) to preload into RAM
    bool polarityInvert = false;     // Absolute phase inversion (180 deg)
    bool pinCpuAffinity = true;      // Pin audio thread off Core 0 (avoid DPC/IRQ jitter)
    bool lockMemoryPages = true;     // VirtualLock audio buffers in physical RAM
    bool ultraTimerRes = true;       // 0.5ms kernel timer resolution (NtSetTimerResolution)
    int upsampleFactor = 1;          // 1=Off, 2=2x, 4=4x integer-multiple upsampling (<=384kHz)
};

enum ReplayGainMode {
    RG_OFF = 0,
    RG_TRACK,
    RG_ALBUM
};

enum AutoEqPreset {
    AUTOEQ_OFF = 0,
    AUTOEQ_HARMAN_OVEREAR,
    AUTOEQ_HARMAN_IEM,
    AUTOEQ_STUDIO_FLAT,
    AUTOEQ_WARM_TUBE,
    AUTOEQ_HD650,
    AUTOEQ_XM5,
    AUTOEQ_COUNT
};

// VLC Stereo Channel Routing Modes
enum AudioStereoMode {
    STEREO_NORMAL = 0,
    STEREO_REVERSE,
    STEREO_LEFT_ONLY,
    STEREO_RIGHT_ONLY,
    STEREO_MONO,
    STEREO_MODE_COUNT
};

// CyberLink PowerDVD TrueTheater Acoustic Environments
enum TrueTheaterAudioEnv {
    TT_ENV_OFF = 0,
    TT_ENV_LIVING_ROOM,
    TT_ENV_CINEMA_THEATER,
    TT_ENV_STADIUM,
    TT_ENV_HEADPHONE_STUDIO,
    TT_ENV_COUNT
};

struct AudioOutputDevice {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

struct JplayTelemetry {
    JplayEngineMode engine = JPLAY_ENGINE_STANDARD;
    bool exclusiveRequested = false;
    bool exclusiveActive = false;
    bool eventDrivenActive = false;
    bool bitPerfectActive = false;
    bool memoryPlaybackActive = false;
    bool ramPinned = false;
    bool mmcssActive = false;
    bool polarityInverted = false;
    int dacLinkHz = 10;
    double actualBufferMs = 100.0;
    int outputSampleRate = 48000;
    int outputBitDepth = 32;
    bool outputIsFloat = true;
    int outputChannels = 2;
    size_t ramTrackBytes = 0;
    int pinnedCoreIndex = -1;
};

struct BiquadFilter {
    float b0, b1, b2, a1, a2;
    float x1, x2, y1, y2;
    BiquadFilter() : b0(1), b1(0), b2(0), a1(0), a2(0), x1(0), x2(0), y1(0), y2(0) {}
    void Reset() { x1 = x2 = y1 = y2 = 0; }
    inline float Process(float in) {
        float out = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = in;
        y2 = y1; y1 = out;
        return out;
    }
};

class CAudioRenderer {
private:
    ComPtr<IAudioClient> m_audioClient;
    ComPtr<IAudioRenderClient> m_renderClient;
    WAVEFORMATEX* m_mixFormat;
    UINT32 m_bufferFrameCount;
    std::atomic<bool> m_isInitialized;
    std::atomic<bool> m_isPlaying;
    std::atomic<bool> m_isMuted;
    std::atomic<float> m_volume;
    std::mutex m_audioLock;

    // Audio Normalizer (Night Mode)
    std::atomic<bool> m_normalizerEnabled;
    float m_envGain;

    // PotPlayer Audio Clarity / Noise Reduction / Voice Emphasis
    std::atomic<bool> m_noiseReductionEnabled;
    std::atomic<bool> m_voiceEmphasisEnabled;
    std::atomic<bool> m_crystalityEnabled;

    // Filter states for Noise Reduction & Voice Emphasis
    std::vector<BiquadFilter> m_hissFilters;  // [channel] Low-pass for noise reduction
    std::vector<BiquadFilter> m_humFilters;   // [channel] Notch filter for 50/60Hz AC hum
    std::vector<BiquadFilter> m_voiceFilters; // [channel] Peak bandpass for vocal emphasis
    std::vector<BiquadFilter> m_crystalFilters; // [channel] High shelf for Crystality brilliance
    std::atomic<bool> m_virtualSurroundEnabled;
    std::atomic<bool> m_dialogueClarifierEnabled;
    std::vector<float> m_surroundDelayRingL;
    std::vector<float> m_surroundDelayRingR;
    int m_surroundDelayPos;
    std::vector<BiquadFilter> m_dialogueFilters;

    // Dolby 3D Spatial Sound Engine
    std::atomic<int> m_dolby3DMode;
    std::vector<float> m_dolbyRingL;
    std::vector<float> m_dolbyRingR;
    std::vector<float> m_dolbyRingS;
    int m_dolbyRingPos;
    float m_dolbyShadowLpL;
    float m_dolbyShadowLpR;
    float m_dolbyAirLpL;
    float m_dolbyAirLpR;
    std::vector<BiquadFilter> m_dolbyLfeFilters;   // Low-shelf LFE warmth
    std::vector<BiquadFilter> m_dolbyPinnaFilters; // High-shelf spatial presence/elevation

    // Audio Artifact Smoother / De-Clicker & DC Blocker
    std::atomic<bool> m_audioSmootherEnabled;
    float m_declickPrev1[8];
    float m_declickPrev2[8];
    float m_declickEnv[8];
    float m_dcPrevIn[8];
    float m_dcPrevOut[8];

    // 10-Band Equalizer
    std::atomic<int> m_eqPreset;   // -1 = custom gains
    float m_customEqGains[10];
    std::vector<std::vector<BiquadFilter>> m_eqFilters; // [channel][band]
    int m_lastSampleRate;

    // Playback Speed & Pitch Preservation (WSOLA / rate resample)
    std::atomic<float> m_speed;
    std::atomic<bool> m_pitchPreserve;
    CTimeStretcher m_stretcher;
    std::vector<float> m_scratch;   // swr output staging (interleaved float)
    std::vector<float> m_drainBuf;  // stretcher output staging
    std::vector<float> m_dspBuf;    // reusable DSP buffer (zero per-frame alloc)

    // Zero-Allocation Circular Ring Buffer & Playback Thread
    std::vector<float> m_ringBuf;
    size_t m_ringCap;
    size_t m_ringRead;
    size_t m_ringWrite;
    size_t m_ringCount;
    std::mutex m_fifoLock;
    std::thread m_audioThread;
    std::atomic<bool> m_audioThreadRunning;

    // Glitch-free anti-pop fade, underrun concealment & smooth volume ramping
    std::atomic<bool> m_prebufferReady;
    std::atomic<bool> m_needFadeIn;
    bool m_wasUnderrun;
    float m_lastOutSample[8];
    float m_smoothedVol;

    // Accurate Audio Master Clock tracking
    std::atomic<double> m_audioClockSec;
    std::atomic<int64_t> m_totalFramesPushed;
    std::atomic<double> m_basePtsSec;

    // Real-Time Audio Spectrum & Broadcast Loudness (LUFS / True-Peak)
    float m_spectrumBands[16];
    std::mutex m_spectrumLock;
    std::atomic<float> m_momentaryLufs;
    std::atomic<float> m_truePeakDb;

    // Recent waveform ring (mono) for visualizer oscilloscope presets
    static const int WAVE_POINTS = 2048;
    float m_waveBuf[WAVE_POINTS];
    int m_wavePos;

    // JPLAY Audiophile Engine state
    enum OutSampleFmt {
        OUT_FMT_FLOAT32 = 0,
        OUT_FMT_INT32,
        OUT_FMT_INT24_IN_32,
        OUT_FMT_INT16
    };
    JplayConfig m_jplayConfig;
    std::mutex m_jplayConfigLock;
    HANDLE m_audioEvent;
    OutSampleFmt m_outFmtKind;
    int m_outValidBits;
    bool m_exclusiveActive;
    bool m_eventDrivenActive;
    bool m_ringLocked;
    std::atomic<bool> m_mmcssActive;
    std::atomic<int> m_pinnedCore;
    double m_actualBufferMs;
    int m_preferredSampleRate;
    int m_preferredChannels;
    int m_swrOutRate;
    int m_swrOutCh;
    std::vector<float> m_outStage;
    uint32_t m_ditherRng;

    // v2.4.0 Audiophile Extensions: Output Device Picker, ReplayGain, AutoEQ, Karaoke, Convolver
    std::wstring m_selectedDeviceId;
    std::wstring m_activeDeviceName;
    std::atomic<int> m_replayGainMode;
    std::atomic<float> m_rgTrackDb;
    std::atomic<float> m_rgAlbumDb;
    std::atomic<int> m_autoEqPreset;
    std::vector<std::vector<BiquadFilter>> m_autoEqFilters; // [ch][5]
    std::atomic<bool> m_vocalRemoverEnabled;
    float m_vocalBassLpL;
    float m_vocalBassLpR;
    std::mutex m_convLock;
    std::vector<float> m_convIrL;
    std::vector<float> m_convIrR;
    std::vector<float> m_convHistL;
    std::vector<float> m_convHistR;
    int m_convPos;
    std::wstring m_convName;
    std::atomic<bool> m_convEnabled;

    // v2.6.0: VLC Stereo Mode, 2-Stage Dynamic Compressor & CyberLink TrueTheater Audio Env + Bass
    std::atomic<int> m_stereoMode;
    std::atomic<bool> m_compressorEnabled;
    float m_compEnv;
    std::atomic<int> m_ttAudioEnv;
    std::atomic<bool> m_ttBassBoost;
    std::vector<BiquadFilter> m_ttBassFilters;
    std::vector<float> m_ttRevRingL;
    std::vector<float> m_ttRevRingR;
    int m_ttRevPos;

    void UpdateEqualizerCoeffs(int sampleRate);
    void UpdateAutoEqCoeffs(int sampleRate);
    void UpdateDolby3DCoeffs(int sampleRate);
    void ResetDSPStates();
    void AudioThreadProc();
    void UpdateVisualizerData(const float* pSamples, int writeFrames, int outChannels);
    void ConvertAndWriteToBuffer(BYTE* pDst, const float* pSrc, size_t totalSamples, bool dither);

public:
    CAudioRenderer();
    ~CAudioRenderer();

    bool Initialize(int preferredSampleRate = 0, int preferredChannels = 0);
    bool Reinitialize(int preferredSampleRate = 0, int preferredChannels = 0);
    void Play();
    void Pause();
    void Stop();
    void Flush();
    void Cleanup();

    void WriteAudioFrame(AVFrame* frame, SwrContext*& swrCtx);
    double GetAudioClock() const { return m_audioClockSec.load(); }
    void ResetClock(double basePts = 0.0) {
        m_basePtsSec = basePts;
        m_totalFramesPushed = 0;
        m_audioClockSec = basePts;
    }
    size_t GetQueuedAudioDurationMs() const;
    void SetMuted(bool muted) { m_isMuted = muted; }
    bool IsMuted() const { return m_isMuted; }
    void SetVolume(float vol) { m_volume = (std::max)(0.0f, (std::min)(2.0f, vol)); }
    float GetVolume() const { return m_volume; }

    // Playback Speed & Pitch Preservation
    void SetSpeed(float speed) { m_speed = speed; }
    float GetSpeed() const { return m_speed; }
    void SetPitchPreserve(bool on) { m_pitchPreserve = on; }
    bool IsPitchPreserveEnabled() const { return m_pitchPreserve; }
    void TogglePitchPreserve() { m_pitchPreserve = !m_pitchPreserve.load(); }

    void ToggleNormalizer() { m_normalizerEnabled = !m_normalizerEnabled.load(); }
    bool IsNormalizerEnabled() const { return m_normalizerEnabled.load(); }

    // PotPlayer Audio DSP Effects
    void ToggleNoiseReduction() { m_noiseReductionEnabled = !m_noiseReductionEnabled.load(); }
    bool IsNoiseReductionEnabled() const { return m_noiseReductionEnabled.load(); }

    void ToggleVoiceEmphasis() { m_voiceEmphasisEnabled = !m_voiceEmphasisEnabled.load(); }
    bool IsVoiceEmphasisEnabled() const { return m_voiceEmphasisEnabled.load(); }

    void ToggleCrystality() { m_crystalityEnabled = !m_crystalityEnabled.load(); }
    bool IsCrystalityEnabled() const { return m_crystalityEnabled.load(); }

    // PowerDVD & WinDVD Audio DSP Effects
    void ToggleVirtualSurround() { m_virtualSurroundEnabled = !m_virtualSurroundEnabled.load(); }
    bool IsVirtualSurroundEnabled() const { return m_virtualSurroundEnabled.load(); }

    void ToggleDialogueClarifier() { m_dialogueClarifierEnabled = !m_dialogueClarifierEnabled.load(); }
    bool IsDialogueClarifierEnabled() const { return m_dialogueClarifierEnabled.load(); }

    // Dolby 3D Spatial Sound Engine
    void SetDolby3DMode(Dolby3DMode mode);
    Dolby3DMode GetDolby3DMode() const { return (Dolby3DMode)m_dolby3DMode.load(); }
    const wchar_t* CycleDolby3DMode();
    static const wchar_t* GetDolby3DModeName(Dolby3DMode mode);

    // Audio Artifact Smoother & De-Clicker (default ON for silky smooth audio)
    void ToggleAudioSmoother() { m_audioSmootherEnabled = !m_audioSmootherEnabled.load(); }
    void SetAudioSmoother(bool on) { m_audioSmootherEnabled = on; }
    bool IsAudioSmootherEnabled() const { return m_audioSmootherEnabled.load(); }

    // 10-Band Equalizer API
    void SetEqualizerPreset(int preset);
    int GetEqualizerPreset() const { return m_eqPreset.load(); }
    int CycleEqualizer();
    const wchar_t* GetEqualizerPresetName() const;
    void SetEqGains(const float gains[10]);
    void GetEqGains(float outGains[10]) const;

    // Audio Spectrum & Broadcast Loudness API
    void GetSpectrum(float* outBands, int count);
    void GetWaveform(float* out, int count);
    void GetLoudnessStats(float& outLufs, float& outTruePeakDb) const {
        outLufs = m_momentaryLufs.load();
        outTruePeakDb = m_truePeakDb.load();
    }

    // JPLAY Audiophile Engine API
    void SetJplayConfig(const JplayConfig& cfg);
    JplayConfig GetJplayConfig() const;
    JplayTelemetry GetJplayTelemetry() const;
    static const wchar_t* GetJplayEngineName(JplayEngineMode mode);

    // Output Device Selector (USB DAC / Headphone Switcher)
    static std::vector<AudioOutputDevice> EnumerateOutputDevices();
    void SetOutputDeviceId(const std::wstring& devId);
    std::wstring GetOutputDeviceId() const;
    std::wstring GetActiveDeviceName() const;

    // ReplayGain (Track / Album)
    void SetReplayGainMode(ReplayGainMode mode) { m_replayGainMode = (int)mode; }
    ReplayGainMode GetReplayGainMode() const { return (ReplayGainMode)m_replayGainMode.load(); }
    void SetTrackReplayGainDb(float trackDb, float albumDb) { m_rgTrackDb = trackDb; m_rgAlbumDb = albumDb; }

    // Headphone AutoEQ Parametric Presets
    void SetAutoEqPreset(AutoEqPreset preset);
    AutoEqPreset GetAutoEqPreset() const { return (AutoEqPreset)m_autoEqPreset.load(); }
    static const wchar_t* GetAutoEqPresetName(AutoEqPreset preset);

    // Real-Time Karaoke / Vocal Remover (Center-Channel Phase Cancel w/ Bass Keep)
    void ToggleVocalRemover() { m_vocalRemoverEnabled = !m_vocalRemoverEnabled.load(); }
    bool IsVocalRemoverEnabled() const { return m_vocalRemoverEnabled.load(); }

    // WAV Impulse Response Convolver (Room / Headphone FIR)
    bool LoadConvolverIr(const std::wstring& wavPath);
    void ClearConvolverIr();
    bool IsConvolverEnabled() const { return m_convEnabled.load(); }
    std::wstring GetConvolverName() const;

    // v2.6.0: VLC Stereo Mode, Dynamic Compressor & CyberLink PowerDVD TrueTheater Audio
    void SetStereoMode(AudioStereoMode mode) { m_stereoMode = (int)mode; }
    AudioStereoMode GetStereoMode() const { return (AudioStereoMode)m_stereoMode.load(); }
    static const wchar_t* GetStereoModeName(AudioStereoMode mode);
    void ToggleCompressor() { m_compressorEnabled = !m_compressorEnabled.load(); }
    bool IsCompressorEnabled() const { return m_compressorEnabled.load(); }
    void SetTrueTheaterAudioEnv(TrueTheaterAudioEnv env) { m_ttAudioEnv = (int)env; }
    TrueTheaterAudioEnv GetTrueTheaterAudioEnv() const { return (TrueTheaterAudioEnv)m_ttAudioEnv.load(); }
    static const wchar_t* GetTrueTheaterAudioEnvName(TrueTheaterAudioEnv env);
    void ToggleTrueTheaterBass() { m_ttBassBoost = !m_ttBassBoost.load(); }
    void SetTrueTheaterBass(bool on) { m_ttBassBoost = on; }
    bool IsTrueTheaterBassEnabled() const { return m_ttBassBoost.load(); }
    void SetDialogueClarifier(bool on) { m_dialogueClarifierEnabled = on; }
    void SetVirtualSurround(bool on) { m_virtualSurroundEnabled = on; }
};
