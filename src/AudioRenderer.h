#pragma once
#include "Common.h"
#include "TimeStretcher.h"
#include <audioclient.h>
#include <mmdeviceapi.h>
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

    // Audio Sample FIFO Buffer & Playback Thread (prevents buffer underruns & jerky playback)
    std::vector<float> m_sampleFifo;
    size_t m_fifoReadPos;
    std::mutex m_fifoLock;
    std::thread m_audioThread;
    std::atomic<bool> m_audioThreadRunning;

    // Accurate Audio Master Clock tracking
    std::atomic<double> m_audioClockSec;
    std::atomic<int64_t> m_totalFramesPushed;
    std::atomic<double> m_basePtsSec;

    // Real-Time Audio Spectrum
    float m_spectrumBands[16];
    std::mutex m_spectrumLock;

    // Recent waveform ring (mono) for visualizer oscilloscope presets
    static const int WAVE_POINTS = 2048;
    float m_waveBuf[WAVE_POINTS];
    int m_wavePos;

    void UpdateEqualizerCoeffs(int sampleRate);
    void AudioThreadProc();
    void UpdateVisualizerData(const float* pSamples, int writeFrames, int outChannels);

public:
    CAudioRenderer();
    ~CAudioRenderer();

    bool Initialize();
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
    void SetVolume(float vol) { m_volume = (std::max)(0.0f, (std::min)(1.0f, vol)); }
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

    // 10-Band Equalizer API
    void SetEqualizerPreset(int preset);
    int GetEqualizerPreset() const { return m_eqPreset.load(); }
    int CycleEqualizer();
    const wchar_t* GetEqualizerPresetName() const;
    void SetEqGains(const float gains[10]);
    void GetEqGains(float outGains[10]) const;

    // Audio Spectrum API
    void GetSpectrum(float* outBands, int count);
    void GetWaveform(float* out, int count);
};
