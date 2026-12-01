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

    bool Initialize();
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
};
