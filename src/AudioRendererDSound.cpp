#include "AudioRendererDSound.h"
#include <cmath>
#include <algorithm>

CAudioRendererDSound::CAudioRendererDSound()
    : m_pDS(nullptr), m_pPrimary(nullptr), m_pSecondary(nullptr),
      m_bufferSizeBytes(0), m_writeOffset(0),
      m_isInitialized(false), m_isPlaying(false),
      m_isMuted(false), m_volume(1.0f),
      m_normalizerEnabled(false), m_envGain(1.0f),
      m_noiseReductionEnabled(false),
      m_voiceEmphasisEnabled(false),
      m_crystalityEnabled(false),
      m_eqPreset(EQ_FLAT), m_lastSampleRate(48000),
      m_speed(1.0f), m_pitchPreserve(true), m_wavePos(0) {
    ZeroMemory(&m_format, sizeof(m_format));
    for (int i = 0; i < 16; i++) m_spectrumBands[i] = 0.0f;
    for (int i = 0; i < WAVE_POINTS; i++) m_waveBuf[i] = 0.0f;
    for (int b = 0; b < 10; b++) m_customEqGains[b] = 0.0f;
}

CAudioRendererDSound::~CAudioRendererDSound() {
    Cleanup();
}

bool CAudioRendererDSound::Initialize(int, int) {
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_isInitialized) return true;

    HRESULT hr = DirectSoundCreate8(NULL, &m_pDS, NULL);
    if (FAILED(hr) || !m_pDS) return false;

    HWND hwnd = GetForegroundWindow();
    if (!hwnd) hwnd = GetDesktopWindow();
    hr = m_pDS->SetCooperativeLevel(hwnd, DSSCL_PRIORITY);
    if (FAILED(hr)) {
        m_pDS->Release();
        m_pDS = nullptr;
        return false;
    }

    // Set Primary buffer format
    DSBUFFERDESC dsbdPrimary = {};
    dsbdPrimary.dwSize = sizeof(DSBUFFERDESC);
    dsbdPrimary.dwFlags = DSBCAPS_PRIMARYBUFFER;
    hr = m_pDS->CreateSoundBuffer(&dsbdPrimary, &m_pPrimary, NULL);

    ZeroMemory(&m_format, sizeof(m_format));
    m_format.wFormatTag = WAVE_FORMAT_PCM;
    m_format.nChannels = 2;
    m_format.nSamplesPerSec = 48000;
    m_format.wBitsPerSample = 16;
    m_format.nBlockAlign = (m_format.nChannels * m_format.wBitsPerSample) / 8;
    m_format.nAvgBytesPerSec = m_format.nSamplesPerSec * m_format.nBlockAlign;

    if (SUCCEEDED(hr) && m_pPrimary) {
        m_pPrimary->SetFormat(&m_format);
    }

    // 2-second secondary ring buffer
    m_bufferSizeBytes = m_format.nAvgBytesPerSec * 2;
    DSBUFFERDESC dsbdSecondary = {};
    dsbdSecondary.dwSize = sizeof(DSBUFFERDESC);
    dsbdSecondary.dwFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_GLOBALFOCUS | DSBCAPS_GETCURRENTPOSITION2;
    dsbdSecondary.dwBufferBytes = m_bufferSizeBytes;
    dsbdSecondary.lpwfxFormat = &m_format;

    hr = m_pDS->CreateSoundBuffer(&dsbdSecondary, &m_pSecondary, NULL);
    if (FAILED(hr) || !m_pSecondary) {
        Cleanup();
        return false;
    }

    // Silence buffer
    void* pAudio1 = nullptr;
    DWORD dwBytes1 = 0;
    void* pAudio2 = nullptr;
    DWORD dwBytes2 = 0;
    if (SUCCEEDED(m_pSecondary->Lock(0, m_bufferSizeBytes, &pAudio1, &dwBytes1, &pAudio2, &dwBytes2, 0))) {
        if (pAudio1) memset(pAudio1, 0, dwBytes1);
        if (pAudio2) memset(pAudio2, 0, dwBytes2);
        m_pSecondary->Unlock(pAudio1, dwBytes1, pAudio2, dwBytes2);
    }

    m_writeOffset = 0;
    m_isInitialized = true;
    UpdateEqualizerCoeffs(m_format.nSamplesPerSec);
    return true;
}

void CAudioRendererDSound::Play() {
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_pSecondary && !m_isPlaying) {
        m_pSecondary->Play(0, 0, DSBPLAY_LOOPING);
        m_isPlaying = true;
    }
}

void CAudioRendererDSound::Pause() {
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_pSecondary && m_isPlaying) {
        m_pSecondary->Stop();
        m_isPlaying = false;
    }
}

void CAudioRendererDSound::Stop() {
    Pause();
    Flush();
}

void CAudioRendererDSound::Flush() {
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_pSecondary) {
        m_pSecondary->SetCurrentPosition(0);
        void* pAudio1 = nullptr;
        DWORD dwBytes1 = 0;
        void* pAudio2 = nullptr;
        DWORD dwBytes2 = 0;
        if (SUCCEEDED(m_pSecondary->Lock(0, m_bufferSizeBytes, &pAudio1, &dwBytes1, &pAudio2, &dwBytes2, 0))) {
            if (pAudio1) memset(pAudio1, 0, dwBytes1);
            if (pAudio2) memset(pAudio2, 0, dwBytes2);
            m_pSecondary->Unlock(pAudio1, dwBytes1, pAudio2, dwBytes2);
        }
    }
    m_writeOffset = 0;
    m_envGain = 1.0f;
    m_stretcher.Reset();
}

void CAudioRendererDSound::Cleanup() {
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_pSecondary) {
        m_pSecondary->Stop();
        m_pSecondary->Release();
        m_pSecondary = nullptr;
    }
    if (m_pPrimary) {
        m_pPrimary->Release();
        m_pPrimary = nullptr;
    }
    if (m_pDS) {
        m_pDS->Release();
        m_pDS = nullptr;
    }
    m_isInitialized = false;
    m_isPlaying = false;
}

void CAudioRendererDSound::SetMuted(bool muted) {
    m_isMuted = muted;
    SetVolume(m_volume.load());
}

void CAudioRendererDSound::SetVolume(float vol) {
    m_volume = (std::max)(0.0f, (std::min)(2.0f, vol));
    if (!m_pSecondary) return;
    if (m_isMuted || m_volume.load() <= 0.001f) {
        m_pSecondary->SetVolume(DSBVOLUME_MIN);
    } else {
        // DirectSound volume is in hundredths of decibels: 0 (max) to -10000 (silence)
        float v = (std::min)(1.0f, m_volume.load());
        long dsVol = (long)(2000.0f * log10f(v));
        dsVol = (std::max)((long)DSBVOLUME_MIN, (std::min)((long)DSBVOLUME_MAX, dsVol));
        m_pSecondary->SetVolume(dsVol);
    }
}

void CAudioRendererDSound::WriteAudioFrame(AVFrame* frame, SwrContext*& swrCtx) {
    if (!m_isInitialized || !m_pSecondary || !frame) return;

    int outSampleRate = m_format.nSamplesPerSec;
    int outChannels = m_format.nChannels;

    if (!swrCtx) {
        AVChannelLayout outLayout;
        av_channel_layout_default(&outLayout, outChannels);

        swr_alloc_set_opts2(
            &swrCtx,
            &outLayout,
            AV_SAMPLE_FMT_S16, // DirectSound standard 16-bit PCM
            outSampleRate,
            &frame->ch_layout,
            (AVSampleFormat)frame->format,
            frame->sample_rate,
            0, nullptr);
        swr_init(swrCtx);
        av_channel_layout_uninit(&outLayout);
    }

    if (!swrCtx) return;

    int outSamples = (int)av_rescale_rnd(
        swr_get_delay(swrCtx, frame->sample_rate) + frame->nb_samples,
        outSampleRate,
        frame->sample_rate,
        AV_ROUND_UP);

    if (outSamples <= 0) return;

    std::vector<int16_t> pcmBuf(outSamples * outChannels);
    uint8_t* outData[1] = { (uint8_t*)pcmBuf.data() };
    int converted = swr_convert(swrCtx, outData, outSamples, (const uint8_t**)frame->data, frame->nb_samples);

    if (converted <= 0) return;

    // Playback speed: S16 → float → WSOLA stretch / rate convert → S16
    int written = converted;
    float speed = m_speed.load();
    if (speed <= 0.05f) speed = 1.0f;
    if (speed != 1.0f || m_stretcher.PendingFrames(outChannels) > 0 ||
        m_stretcher.HasPendingInput()) {
        std::vector<float> f32((size_t)converted * outChannels);
        for (int i = 0; i < converted * outChannels; i++) f32[i] = (float)pcmBuf[i] / 32768.0f;
        m_stretcher.Feed(f32.data(), converted, outChannels, outSampleRate,
                         speed, m_pitchPreserve.load());
        int ready = m_stretcher.PendingFrames(outChannels);
        if (ready <= 0) return;
        m_drainBuf.resize((size_t)ready * outChannels);
        written = m_stretcher.Drain(m_drainBuf.data(), ready, outChannels);
        if (written <= 0) return;
        pcmBuf.resize((size_t)written * outChannels);
        for (int i = 0; i < written * outChannels; i++) {
            float v = m_drainBuf[i];
            int val = (int)(v * 32767.0f);
            pcmBuf[i] = (int16_t)((std::max)(-32768, (std::min)(32767, val)));
        }
    }

    DWORD bytesToWrite = written * m_format.nBlockAlign;

    // Check play cursor to avoid overrunning ring buffer
    DWORD playPos = 0, writePos = 0;
    if (SUCCEEDED(m_pSecondary->GetCurrentPosition(&playPos, &writePos))) {
        DWORD lead = (m_writeOffset >= playPos) ? (m_writeOffset - playPos) : (m_bufferSizeBytes - playPos + m_writeOffset);
        if (lead > m_bufferSizeBytes * 3 / 4) {
            // Buffer is quite full, pace slightly
            return;
        }
        if (lead < m_format.nBlockAlign * 512) {
            // Too close behind, push write ahead of play cursor by safety margin
            m_writeOffset = (writePos + m_format.nBlockAlign * 1024) % m_bufferSizeBytes;
        }
    }

    void* pAudio1 = nullptr;
    DWORD dwBytes1 = 0;
    void* pAudio2 = nullptr;
    DWORD dwBytes2 = 0;

    // Apply DSP Effects (Equalizer, Noise Reduction, Voice Emphasis, Crystality, Normalizer)
    float curVol = m_isMuted ? 0.0f : m_volume.load();
    int totalSamples = written * outChannels;

    std::vector<float> floatBuf(totalSamples);
    for (int i = 0; i < totalSamples; i++) {
        floatBuf[i] = (float)pcmBuf[i] / 32768.0f;
    }

    // 1. Equalizer
    if (m_eqPreset.load() != EQ_FLAT && (int)m_eqFilters.size() >= outChannels) {
        for (int ch = 0; ch < outChannels; ch++) {
            auto& filters = m_eqFilters[ch];
            for (int s = 0; s < written; s++) {
                int idx = s * outChannels + ch;
                float val = floatBuf[idx];
                for (int b = 0; b < 10; b++) {
                    val = filters[b].Process(val);
                }
                floatBuf[idx] = val;
            }
        }
    }

    // 2. PotPlayer Noise Reduction
    if (m_noiseReductionEnabled.load()) {
        if ((int)m_hissFilters.size() < outChannels) {
            m_hissFilters.resize(outChannels);
            float wHiss = 2.0f * 3.1415926535f * 9500.0f / (float)outSampleRate;
            float coswH = cosf(wHiss), alphaH = sinf(wHiss) / (2.0f * 0.707f);
            float b0H = (1.0f - coswH) / 2.0f, b1H = 1.0f - coswH, b2H = (1.0f - coswH) / 2.0f;
            float a0H = 1.0f + alphaH, a1H = -2.0f * coswH, a2H = 1.0f - alphaH;
            for (int ch = 0; ch < outChannels; ch++) {
                m_hissFilters[ch].b0 = b0H / a0H; m_hissFilters[ch].b1 = b1H / a0H; m_hissFilters[ch].b2 = b2H / a0H;
                m_hissFilters[ch].a1 = a1H / a0H; m_hissFilters[ch].a2 = a2H / a0H;
            }
        }
        for (int ch = 0; ch < outChannels; ch++) {
            for (int s = 0; s < written; s++) {
                int idx = s * outChannels + ch;
                floatBuf[idx] = m_hissFilters[ch].Process(floatBuf[idx]);
            }
        }
    }

    // 3. PotPlayer Voice Emphasis
    if (m_voiceEmphasisEnabled.load()) {
        if ((int)m_voiceFilters.size() < outChannels) {
            m_voiceFilters.resize(outChannels);
            float wV = 2.0f * 3.1415926535f * 2400.0f / (float)outSampleRate;
            float alphaV = sinf(wV) / (2.0f * 1.0f);
            float coswV = cosf(wV);
            float A = powf(10.0f, 6.0f / 40.0f);
            float b0V = 1.0f + alphaV * A, b1V = -2.0f * coswV, b2V = 1.0f - alphaV * A;
            float a0V = 1.0f + alphaV / A, a1V = -2.0f * coswV, a2V = 1.0f - alphaV / A;
            for (int ch = 0; ch < outChannels; ch++) {
                m_voiceFilters[ch].b0 = b0V / a0V; m_voiceFilters[ch].b1 = b1V / a0V; m_voiceFilters[ch].b2 = b2V / a0V;
                m_voiceFilters[ch].a1 = a1V / a0V; m_voiceFilters[ch].a2 = a2V / a0V;
            }
        }
        for (int ch = 0; ch < outChannels; ch++) {
            for (int s = 0; s < written; s++) {
                int idx = s * outChannels + ch;
                floatBuf[idx] = m_voiceFilters[ch].Process(floatBuf[idx]);
            }
        }
    }

    // 4. PotPlayer Crystality
    if (m_crystalityEnabled.load()) {
        if ((int)m_crystalFilters.size() < outChannels) {
            m_crystalFilters.resize(outChannels);
            float wC = 2.0f * 3.1415926535f * 11000.0f / (float)outSampleRate;
            float coswC = cosf(wC);
            float A = powf(10.0f, 5.0f / 40.0f);
            float alphaC = sinf(wC) / (2.0f * 0.707f);
            float b0C = A * ((A + 1.0f) + (A - 1.0f) * coswC + 2.0f * sqrtf(A) * alphaC);
            float b1C = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * coswC);
            float b2C = A * ((A + 1.0f) + (A - 1.0f) * coswC - 2.0f * sqrtf(A) * alphaC);
            float a0C = (A + 1.0f) - (A - 1.0f) * coswC + 2.0f * sqrtf(A) * alphaC;
            float a1C = 2.0f * ((A - 1.0f) - (A + 1.0f) * coswC);
            float a2C = (A + 1.0f) - (A - 1.0f) * coswC - 2.0f * sqrtf(A) * alphaC;
            for (int ch = 0; ch < outChannels; ch++) {
                m_crystalFilters[ch].b0 = b0C / a0C; m_crystalFilters[ch].b1 = b1C / a0C; m_crystalFilters[ch].b2 = b2C / a0C;
                m_crystalFilters[ch].a1 = a1C / a0C; m_crystalFilters[ch].a2 = a2C / a0C;
            }
        }
        for (int ch = 0; ch < outChannels; ch++) {
            for (int s = 0; s < written; s++) {
                int idx = s * outChannels + ch;
                floatBuf[idx] = m_crystalFilters[ch].Process(floatBuf[idx]);
            }
        }
    }

    // 5. Update Real-Time Spectrum
    {
        std::lock_guard<std::mutex> specLock(m_spectrumLock);
        int step = (std::max)(1, written / 16);
        for (int band = 0; band < 16; band++) {
            float sum = 0.0f;
            int count = 0;
            int startS = band * step;
            int endS = (std::min)(written, (band + 1) * step);
            for (int s = startS; s < endS; s++) {
                for (int ch = 0; ch < outChannels; ch++) {
                    sum += fabsf(floatBuf[s * outChannels + ch]);
                    count++;
                }
            }
            float avg = count > 0 ? (sum / (float)count) : 0.0f;
            float scaled = (std::min)(1.0f, avg * 2.5f);
            m_spectrumBands[band] = m_spectrumBands[band] * 0.7f + scaled * 0.3f;
        }
        // Mono waveform ring for oscilloscope visualizer presets
        for (int s = 0; s < written; s++) {
            float mono = 0.0f;
            for (int ch = 0; ch < outChannels; ch++) mono += floatBuf[s * outChannels + ch];
            m_waveBuf[m_wavePos] = mono / (float)outChannels;
            m_wavePos = (m_wavePos + 1) % WAVE_POINTS;
        }
    }

    // 6. Normalizer / Gain
    if (m_normalizerEnabled.load()) {
        float peak = 0.0001f;
        for (int i = 0; i < totalSamples; i++) {
            float a = fabsf(floatBuf[i]);
            if (a > peak) peak = a;
        }
        float targetGain = (std::max)(0.3f, (std::min)(3.5f, 0.6f / peak));
        m_envGain = m_envGain * 0.95f + targetGain * 0.05f;
        float netVol = curVol * m_envGain;
        for (int i = 0; i < totalSamples; i++) {
            float v = floatBuf[i] * netVol;
            int val = (int)(v * 32767.0f);
            pcmBuf[i] = (int16_t)((std::max)(-32768, (std::min)(32767, val)));
        }
    } else {
        for (int i = 0; i < totalSamples; i++) {
            float v = floatBuf[i] * curVol;
            int val = (int)(v * 32767.0f);
            pcmBuf[i] = (int16_t)((std::max)(-32768, (std::min)(32767, val)));
        }
    }

    if (SUCCEEDED(m_pSecondary->Lock(m_writeOffset, bytesToWrite, &pAudio1, &dwBytes1, &pAudio2, &dwBytes2, 0))) {
        const uint8_t* srcPtr = (const uint8_t*)pcmBuf.data();
        if (pAudio1 && dwBytes1 > 0) {
            memcpy(pAudio1, srcPtr, dwBytes1);
        }
        if (pAudio2 && dwBytes2 > 0) {
            memcpy(pAudio2, srcPtr + dwBytes1, dwBytes2);
        }
        m_pSecondary->Unlock(pAudio1, dwBytes1, pAudio2, dwBytes2);
        m_writeOffset = (m_writeOffset + bytesToWrite) % m_bufferSizeBytes;
    }

    if (!m_isPlaying) {
        Play();
    }
}

static const float EQ_FREQS[10] = { 31.25f, 62.5f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f };
static const float EQ_PRESET_GAINS[EQ_PRESET_COUNT][10] = {
    {  0,  0,  0,  0,  0,  0,  0,  0,  0,  0 }, // Flat
    {  4,  3,  1, -1, -1,  0,  2,  3,  4,  4 }, // Rock
    {  1,  2,  3,  3,  2,  0,  1,  2,  3,  3 }, // Pop
    {  7,  6,  5,  3,  1,  0,  0,  0,  0,  0 }, // Bass Boost
    { -2, -2,  0,  2,  4,  4,  3,  1,  0, -1 }, // Vocal
    {  5,  4,  1,  0,  0,  1,  2,  3,  5,  5 }, // Cinema
    {  6,  5,  2,  0, -2,  1,  2,  4,  5,  5 }  // Techno
};

void CAudioRendererDSound::UpdateEqualizerCoeffs(int sampleRate) {
    if (sampleRate <= 0) sampleRate = 48000;
    m_lastSampleRate = sampleRate;

    int channels = m_format.nChannels > 0 ? m_format.nChannels : 2;
    if ((int)m_eqFilters.size() != channels) {
        m_eqFilters.resize(channels, std::vector<BiquadFilter>(10));
    }

    int preset = m_eqPreset.load();
    float q = 1.414f;
    for (int b = 0; b < 10; b++) {
        float gainDb = (preset < 0)
                       ? m_customEqGains[b]
                       : EQ_PRESET_GAINS[(std::max)(0, (std::min)((int)EQ_PRESET_COUNT - 1, preset))][b];
        float A = powf(10.0f, gainDb / 40.0f);
        float w0 = 2.0f * 3.1415926535f * EQ_FREQS[b] / (float)sampleRate;
        float alpha = sinf(w0) / (2.0f * q);
        float cosw = cosf(w0);

        float b0 = 1.0f + alpha * A;
        float b1 = -2.0f * cosw;
        float b2 = 1.0f - alpha * A;
        float a0 = 1.0f + alpha / A;
        float a1 = -2.0f * cosw;
        float a2 = 1.0f - alpha / A;

        for (int ch = 0; ch < channels; ch++) {
            BiquadFilter& f = m_eqFilters[ch][b];
            f.b0 = b0 / a0;
            f.b1 = b1 / a0;
            f.b2 = b2 / a0;
            f.a1 = a1 / a0;
            f.a2 = a2 / a0;
        }
    }
}

void CAudioRendererDSound::SetEqualizerPreset(int preset) {
    m_eqPreset = (std::max)(0, (std::min)((int)EQ_PRESET_COUNT - 1, preset));
    UpdateEqualizerCoeffs(m_lastSampleRate);
}

void CAudioRendererDSound::SetEqGains(const float gains[10]) {
    for (int b = 0; b < 10; b++)
        m_customEqGains[b] = (std::max)(-12.0f, (std::min)(12.0f, gains[b]));
    m_eqPreset = -1; // custom
    UpdateEqualizerCoeffs(m_lastSampleRate);
}

void CAudioRendererDSound::GetEqGains(float outGains[10]) const {
    int preset = m_eqPreset.load();
    for (int b = 0; b < 10; b++)
        outGains[b] = (preset >= 0 && preset < EQ_PRESET_COUNT)
                      ? EQ_PRESET_GAINS[preset][b] : m_customEqGains[b];
}

int CAudioRendererDSound::CycleEqualizer() {
    int next = (m_eqPreset.load() + 1) % EQ_PRESET_COUNT;
    SetEqualizerPreset(next);
    return next;
}

const wchar_t* CAudioRendererDSound::GetEqualizerPresetName() const {
    if (m_eqPreset.load() < 0) return L"Custom";
    switch (m_eqPreset.load()) {
    case EQ_FLAT: return L"Flat";
    case EQ_ROCK: return L"Rock";
    case EQ_POP: return L"Pop";
    case EQ_BASS_BOOST: return L"Bass Boost";
    case EQ_VOCAL: return L"Vocal";
    case EQ_CINEMA: return L"Cinema";
    case EQ_TECHNO: return L"Techno";
    default: return L"Custom";
    }
}

void CAudioRendererDSound::GetSpectrum(float* outBands, int count) {
    std::lock_guard<std::mutex> lock(m_spectrumLock);
    int n = (std::min)(16, count);
    for (int i = 0; i < n; i++) {
        outBands[i] = m_spectrumBands[i];
    }
}

void CAudioRendererDSound::GetWaveform(float* out, int count) {
    std::lock_guard<std::mutex> lock(m_spectrumLock);
    int n = (std::min)(WAVE_POINTS, count);
    for (int i = 0; i < n; i++) {
        out[i] = m_waveBuf[(m_wavePos + i) % WAVE_POINTS];
    }
}
