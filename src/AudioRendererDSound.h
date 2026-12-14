#pragma once
#include "Common.h"
#include "TimeStretcher.h"
#include <mmsystem.h>
#include <mmreg.h>
#include <dsound.h>
#include <vector>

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
    DOLBY_3D_CINEMA,
    DOLBY_3D_HEADPHONE,
    DOLBY_3D_CONCERT,
    DOLBY_3D_COUNT
};

enum JplayEngineMode {
    JPLAY_ENGINE_STANDARD = 0,
    JPLAY_ENGINE_CLASSIC,
    JPLAY_ENGINE_RIVER,
    JPLAY_ENGINE_XTREAM,
    JPLAY_ENGINE_ULTRASTREAM,
    JPLAY_ENGINE_COUNT
};

struct JplayConfig {
    JplayEngineMode engine = JPLAY_ENGINE_STANDARD;
    bool exclusiveMode = false;
    int dacLinkHz = 10;
    bool bitPerfect = false;
    bool memoryPlayback = false;
    int memoryCapMb = 512;
    bool polarityInvert = false;
    bool pinCpuAffinity = true;
    bool lockMemoryPages = true;
    bool ultraTimerRes = true;
    int upsampleFactor = 1;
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

enum AudioStereoMode {
    STEREO_NORMAL = 0,
    STEREO_REVERSE,
    STEREO_LEFT_ONLY,
    STEREO_RIGHT_ONLY,
    STEREO_MONO,
    STEREO_MODE_COUNT
};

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
    int outputBitDepth = 16;
    bool outputIsFloat = false;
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

class CAudioRendererDSound {
private:
    LPDIRECTSOUND8 m_pDS;
    LPDIRECTSOUNDBUFFER m_pPrimary;
    LPDIRECTSOUNDBUFFER m_pSecondary;
    WAVEFORMATEX m_format;
    DWORD m_bufferSizeBytes;
    DWORD m_writeOffset;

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

    // 10-Band Equalizer
    std::atomic<int> m_eqPreset;   // -1 = custom gains
    float m_customEqGains[10];
    std::vector<std::vector<BiquadFilter>> m_eqFilters; // [channel][band]
    int m_lastSampleRate;

    // Real-Time Audio Spectrum
    float m_spectrumBands[16];
    std::mutex m_spectrumLock;

    // Playback Speed & Pitch Preservation (WSOLA / rate resample)
    std::atomic<float> m_speed;
    std::atomic<bool> m_pitchPreserve;
    CTimeStretcher m_stretcher;
    std::vector<float> m_drainBuf;

    // Recent waveform ring (mono) for visualizer oscilloscope presets
    static const int WAVE_POINTS = 2048;
    float m_waveBuf[WAVE_POINTS];
    int m_wavePos;

    void UpdateEqualizerCoeffs(int sampleRate);

public:
    CAudioRendererDSound();
    ~CAudioRendererDSound();

    bool Initialize(int = 0, int = 0);
    bool Reinitialize(int = 0, int = 0) { return true; }
    void Play();
    void Pause();
    void Stop();
    void Flush();
    void Cleanup();

    void WriteAudioFrame(AVFrame* frame, SwrContext*& swrCtx);
    double GetAudioClock() const { return -1.0; }
    void ResetClock(double = 0.0) {}
    size_t GetQueuedAudioDurationMs() const { return 0; }
    void SetMuted(bool muted);
    bool IsMuted() const { return m_isMuted; }
    void SetVolume(float vol);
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

    void ToggleVirtualSurround() {}
    bool IsVirtualSurroundEnabled() const { return false; }
    void ToggleDialogueClarifier() {}
    bool IsDialogueClarifierEnabled() const { return false; }
    void SetDolby3DMode(Dolby3DMode) {}
    Dolby3DMode GetDolby3DMode() const { return DOLBY_3D_OFF; }
    const wchar_t* CycleDolby3DMode() { return L"Off"; }
    static const wchar_t* GetDolby3DModeName(Dolby3DMode) { return L"Off"; }
    void ToggleAudioSmoother() {}
    void SetAudioSmoother(bool) {}
    bool IsAudioSmootherEnabled() const { return true; }

    void SetEqualizerPreset(int preset);
    int GetEqualizerPreset() const { return m_eqPreset.load(); }
    int CycleEqualizer();
    const wchar_t* GetEqualizerPresetName() const;
    void SetEqGains(const float gains[10]);
    void GetEqGains(float outGains[10]) const;

    void GetSpectrum(float* outBands, int count);
    void GetWaveform(float* out, int count);
    void GetLoudnessStats(float& outLufs, float& outTruePeakDb) const { outLufs = -70.0f; outTruePeakDb = -70.0f; }

    // JPLAY Audiophile Engine API (XP DirectSound compatibility stubs)
    void SetJplayConfig(const JplayConfig& cfg) { m_jplayConfig = cfg; }
    JplayConfig GetJplayConfig() const { return m_jplayConfig; }
    JplayTelemetry GetJplayTelemetry() const {
        JplayTelemetry t;
        t.engine = m_jplayConfig.engine;
        t.bitPerfectActive = m_jplayConfig.bitPerfect;
        t.polarityInverted = m_jplayConfig.polarityInvert;
        t.dacLinkHz = m_jplayConfig.dacLinkHz;
        t.outputSampleRate = (int)m_format.nSamplesPerSec;
        t.outputChannels = (int)m_format.nChannels;
        return t;
    }
    static const wchar_t* GetJplayEngineName(JplayEngineMode mode) {
        switch (mode) {
        case JPLAY_ENGINE_CLASSIC:     return L"Classic";
        case JPLAY_ENGINE_RIVER:       return L"River";
        case JPLAY_ENGINE_XTREAM:      return L"Xtream";
        case JPLAY_ENGINE_ULTRASTREAM: return L"ULTRAstream";
        default:                       return L"Standard";
        }
    }

    static std::vector<AudioOutputDevice> EnumerateOutputDevices() { return {}; }
    void SetOutputDeviceId(const std::wstring&) {}
    std::wstring GetOutputDeviceId() const { return L""; }
    std::wstring GetActiveDeviceName() const { return L"DirectSound Primary (XP)"; }
    void SetReplayGainMode(ReplayGainMode mode) { m_rgMode = (int)mode; }
    ReplayGainMode GetReplayGainMode() const { return (ReplayGainMode)m_rgMode; }
    void SetTrackReplayGainDb(float, float) {}
    void SetAutoEqPreset(AutoEqPreset p) { m_autoEq = (int)p; }
    AutoEqPreset GetAutoEqPreset() const { return (AutoEqPreset)m_autoEq; }
    static const wchar_t* GetAutoEqPresetName(AutoEqPreset p) {
        switch (p) {
        case AUTOEQ_HARMAN_OVEREAR: return L"Harman Over-Ear 2018";
        case AUTOEQ_HARMAN_IEM:     return L"Harman In-Ear (IEM)";
        case AUTOEQ_STUDIO_FLAT:    return L"Studio Reference Flat";
        case AUTOEQ_WARM_TUBE:      return L"Warm Analog Tube";
        case AUTOEQ_HD650:          return L"Sennheiser HD 650 AutoEQ";
        case AUTOEQ_XM5:            return L"Sony WH-1000XM5 AutoEQ";
        default:                    return L"Off";
        }
    }
    void ToggleVocalRemover() { m_vocalRem = !m_vocalRem; }
    bool IsVocalRemoverEnabled() const { return m_vocalRem; }
    bool LoadConvolverIr(const std::wstring&) { return false; }
    void ClearConvolverIr() {}
    bool IsConvolverEnabled() const { return false; }
    std::wstring GetConvolverName() const { return L""; }

    // v2.6.0: VLC Stereo Mode, Compressor & PowerDVD TrueTheater Audio (XP compat)
    void SetStereoMode(AudioStereoMode m) { m_stereoMode = (int)m; }
    AudioStereoMode GetStereoMode() const { return (AudioStereoMode)m_stereoMode; }
    static const wchar_t* GetStereoModeName(AudioStereoMode m) {
        switch (m) {
        case STEREO_REVERSE:    return L"Reverse Stereo";
        case STEREO_LEFT_ONLY:  return L"Left Channel Only";
        case STEREO_RIGHT_ONLY: return L"Right Channel Only";
        case STEREO_MONO:       return L"Mono Downmix";
        default:                return L"Stereo (Normal)";
        }
    }
    void ToggleCompressor() { m_compOn = !m_compOn; }
    bool IsCompressorEnabled() const { return m_compOn; }
    void SetTrueTheaterAudioEnv(TrueTheaterAudioEnv e) { m_ttEnv = (int)e; }
    TrueTheaterAudioEnv GetTrueTheaterAudioEnv() const { return (TrueTheaterAudioEnv)m_ttEnv; }
    static const wchar_t* GetTrueTheaterAudioEnvName(TrueTheaterAudioEnv e) {
        switch (e) {
        case TT_ENV_LIVING_ROOM:      return L"Living Room";
        case TT_ENV_CINEMA_THEATER:   return L"Cinema Theater";
        case TT_ENV_STADIUM:          return L"Stadium / Arena";
        case TT_ENV_HEADPHONE_STUDIO: return L"Headphone Studio";
        default:                      return L"Off (Original)";
        }
    }
    void ToggleTrueTheaterBass() { m_ttBass = !m_ttBass; }
    void SetTrueTheaterBass(bool on) { m_ttBass = on; }
    bool IsTrueTheaterBassEnabled() const { return m_ttBass; }
    void SetDialogueClarifier(bool) {}
    void SetVirtualSurround(bool) {}
private:
    JplayConfig m_jplayConfig;
    int m_rgMode = 0;
    int m_autoEq = 0;
    bool m_vocalRem = false;
    int m_stereoMode = 0;
    bool m_compOn = false;
    int m_ttEnv = 0;
    bool m_ttBass = false;
};
