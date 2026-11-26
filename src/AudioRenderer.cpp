#include "AudioRenderer.h"
#include <cmath>

CAudioRenderer::CAudioRenderer()
    : m_mixFormat(nullptr), m_bufferFrameCount(0),
      m_isInitialized(false), m_isPlaying(false),
      m_isMuted(false), m_volume(1.0f),
      m_normalizerEnabled(false), m_envGain(1.0f),
      m_noiseReductionEnabled(false),
      m_voiceEmphasisEnabled(false),
      m_crystalityEnabled(false),
      m_virtualSurroundEnabled(false),
      m_dialogueClarifierEnabled(false),
      m_surroundDelayPos(0),
      m_eqPreset(EQ_FLAT), m_lastSampleRate(48000),
      m_speed(1.0f), m_pitchPreserve(true),
      m_fifoReadPos(0), m_audioThreadRunning(false),
      m_audioClockSec(-1.0), m_totalFramesPushed(0), m_basePtsSec(-1.0),
      m_wavePos(0) {
    for (int i = 0; i < 16; i++) m_spectrumBands[i] = 0.0f;
    for (int i = 0; i < WAVE_POINTS; i++) m_waveBuf[i] = 0.0f;
    for (int b = 0; b < 10; b++) m_customEqGains[b] = 0.0f;
}

CAudioRenderer::~CAudioRenderer() {
    Cleanup();
}

bool CAudioRenderer::Initialize() {
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_isInitialized) return true;

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) return false;

    ComPtr<IMMDevice> device;
    hr = enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device);
    if (FAILED(hr)) return false;

    hr = device->Activate(
        __uuidof(IAudioClient), CLSCTX_ALL, nullptr,
        &m_audioClient);
    if (FAILED(hr)) return false;

    hr = m_audioClient->GetMixFormat(&m_mixFormat);
    if (FAILED(hr)) return false;

    REFERENCE_TIME bufferDuration = 2000000; // 200ms buffer for glitch-free playback
    hr = m_audioClient->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        0,
        bufferDuration,
        0,
        m_mixFormat,
        nullptr);
    if (FAILED(hr)) return false;

    hr = m_audioClient->GetBufferSize(&m_bufferFrameCount);
    if (FAILED(hr)) return false;

    hr = m_audioClient->GetService(IID_PPV_ARGS(&m_renderClient));
    if (FAILED(hr)) return false;

    m_isInitialized = true;
    return true;
}

void CAudioRenderer::Play() {
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_audioClient && !m_isPlaying) {
        m_audioClient->Start();
        m_isPlaying = true;
    }
    if (!m_audioThreadRunning.load()) {
        m_audioThreadRunning = true;
        m_audioThread = std::thread(&CAudioRenderer::AudioThreadProc, this);
    }
}

void CAudioRenderer::Pause() {
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_audioClient && m_isPlaying) {
        m_audioClient->Stop();
        m_isPlaying = false;
    }
}

void CAudioRenderer::Stop() {
    Pause();
    Flush();
}

void CAudioRenderer::Flush() {
    std::lock_guard<std::mutex> lock(m_audioLock);
    {
        std::lock_guard<std::mutex> fLock(m_fifoLock);
        m_sampleFifo.clear();
        m_fifoReadPos = 0;
    }
    if (m_audioClient) {
        m_audioClient->Reset();
    }
    m_envGain = 1.0f;
    m_stretcher.Reset();
    m_basePtsSec = -1.0;
    m_totalFramesPushed = 0;
    m_audioClockSec = -1.0;
}

size_t CAudioRenderer::GetQueuedAudioDurationMs() const {
    if (!m_mixFormat || m_mixFormat->nSamplesPerSec == 0 || m_mixFormat->nChannels == 0) return 0;
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_fifoLock));
    size_t avail = (m_sampleFifo.size() > m_fifoReadPos) ? (m_sampleFifo.size() - m_fifoReadPos) : 0;
    return (avail * 1000) / (m_mixFormat->nSamplesPerSec * m_mixFormat->nChannels);
}

void CAudioRenderer::UpdateVisualizerData(const float* pSamples, int writeFrames, int outChannels) {
    if (!pSamples || writeFrames <= 0 || outChannels <= 0) return;
    std::lock_guard<std::mutex> specLock(m_spectrumLock);
    int step = (std::max)(1, writeFrames / 16);
    for (int band = 0; band < 16; band++) {
        float sum = 0.0f;
        int count = 0;
        int startS = band * step;
        int endS = (std::min)(writeFrames, (band + 1) * step);
        for (int s = startS; s < endS; s++) {
            for (int ch = 0; ch < outChannels; ch++) {
                float v = fabsf(pSamples[s * outChannels + ch]);
                sum += v;
                count++;
            }
        }
        float avg = count > 0 ? (sum / (float)count) : 0.0f;
        float scaled = (std::min)(1.0f, avg * 2.5f);
        m_spectrumBands[band] = m_spectrumBands[band] * 0.7f + scaled * 0.3f;
    }
    for (int s = 0; s < writeFrames; s++) {
        float mono = 0.0f;
        for (int ch = 0; ch < outChannels; ch++) mono += pSamples[s * outChannels + ch];
        m_waveBuf[m_wavePos] = mono / (float)outChannels;
        m_wavePos = (m_wavePos + 1) % WAVE_POINTS;
    }
}

void CAudioRenderer::AudioThreadProc() {
    timeBeginPeriod(1);
    while (m_audioThreadRunning.load()) {
        if (!m_isPlaying.load() || !m_isInitialized.load() || !m_renderClient || !m_audioClient) {
            Sleep(5);
            continue;
        }

        UINT32 padding = 0;
        HRESULT hr = m_audioClient->GetCurrentPadding(&padding);
        if (FAILED(hr)) {
            Sleep(2);
            continue;
        }

        UINT32 framesAvailable = (m_bufferFrameCount > padding) ? (m_bufferFrameCount - padding) : 0;
        if (framesAvailable == 0) {
            Sleep(2);
            continue;
        }

        int outChannels = m_mixFormat ? m_mixFormat->nChannels : 2;
        int outSampleRate = m_mixFormat ? m_mixFormat->nSamplesPerSec : 48000;

        BYTE* pBuffer = nullptr;
        hr = m_renderClient->GetBuffer(framesAvailable, &pBuffer);
        if (FAILED(hr) || !pBuffer) {
            Sleep(2);
            continue;
        }

        float* pOut = (float*)pBuffer;
        size_t samplesNeeded = (size_t)framesAvailable * outChannels;
        size_t samplesWritten = 0;

        {
            std::lock_guard<std::mutex> lock(m_fifoLock);
            size_t availableSamples = (m_sampleFifo.size() > m_fifoReadPos) ? (m_sampleFifo.size() - m_fifoReadPos) : 0;
            size_t toCopy = (std::min)(samplesNeeded, availableSamples);
            if (toCopy > 0) {
                memcpy(pOut, m_sampleFifo.data() + m_fifoReadPos, toCopy * sizeof(float));
                m_fifoReadPos += toCopy;
                samplesWritten = toCopy;

                if (m_fifoReadPos >= 96000 || m_fifoReadPos >= m_sampleFifo.size()) {
                    m_sampleFifo.erase(m_sampleFifo.begin(), m_sampleFifo.begin() + m_fifoReadPos);
                    m_fifoReadPos = 0;
                }
            }
        }

        if (samplesWritten < samplesNeeded) {
            memset(pOut + samplesWritten, 0, (samplesNeeded - samplesWritten) * sizeof(float));
        }

        float curVol = m_isMuted.load() ? 0.0f : m_volume.load();
        for (size_t i = 0; i < samplesNeeded; i++) {
            pOut[i] *= curVol;
        }

        UpdateVisualizerData(pOut, (int)framesAvailable, outChannels);

        m_renderClient->ReleaseBuffer(framesAvailable, 0);

        int64_t total = m_totalFramesPushed.fetch_add(framesAvailable) + framesAvailable;
        double base = m_basePtsSec.load();
        float speed = m_speed.load();
        if (speed <= 0.05f) speed = 1.0f;
        if (base >= 0.0 && outSampleRate > 0) {
            int64_t playedFrames = (std::max)((int64_t)0, total - (int64_t)padding);
            m_audioClockSec = base + ((double)playedFrames / (double)outSampleRate) * speed;
        }

        Sleep(2);
    }
    timeEndPeriod(1);
}

void CAudioRenderer::WriteAudioFrame(AVFrame* frame, SwrContext*& swrCtx) {
    if (!m_isInitialized || !frame) return;

    int outSampleRate = m_mixFormat->nSamplesPerSec;
    int outChannels = m_mixFormat->nChannels;

    if (!swrCtx) {
        AVChannelLayout outLayout;
        av_channel_layout_default(&outLayout, outChannels);

        swr_alloc_set_opts2(
            &swrCtx,
            &outLayout,
            AV_SAMPLE_FMT_FLT,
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

    m_scratch.resize((size_t)outSamples * outChannels);
    uint8_t* outData[1] = { (BYTE*)m_scratch.data() };
    int converted = swr_convert(swrCtx, outData, outSamples, (const uint8_t**)frame->data, frame->nb_samples);
    if (converted <= 0) return;

    float speed = m_speed.load();
    if (speed <= 0.05f) speed = 1.0f;

    const float* pSrc = m_scratch.data();
    int srcFrames = converted;
    if (speed != 1.0f || m_stretcher.PendingFrames(outChannels) > 0 ||
        m_stretcher.HasPendingInput()) {
        m_stretcher.Feed(m_scratch.data(), converted, outChannels,
                         outSampleRate, speed, m_pitchPreserve.load());
        int ready = m_stretcher.PendingFrames(outChannels);
        if (ready <= 0) return;
        m_drainBuf.resize((size_t)ready * outChannels);
        int drained = m_stretcher.Drain(m_drainBuf.data(), ready, outChannels);
        if (drained <= 0) return;
        pSrc = m_drainBuf.data();
        srcFrames = drained;
    }

    std::vector<float> dspBuf(pSrc, pSrc + (srcFrames * outChannels));
    float* pSamples = dspBuf.data();
    int totalFloats = srcFrames * outChannels;

    // 1. Equalizer
    if (m_eqPreset.load() != EQ_FLAT) {
        if ((int)m_eqFilters.size() >= outChannels) {
            for (int ch = 0; ch < outChannels; ch++) {
                auto& filters = m_eqFilters[ch];
                for (int s = 0; s < srcFrames; s++) {
                    int idx = s * outChannels + ch;
                    float sample = pSamples[idx];
                    for (int b = 0; b < 10; b++) sample = filters[b].Process(sample);
                    pSamples[idx] = sample;
                }
            }
        }
    }

    // 2. Noise Reduction
    if (m_noiseReductionEnabled.load()) {
        if ((int)m_hissFilters.size() < outChannels) {
            m_hissFilters.resize(outChannels);
            m_humFilters.resize(outChannels);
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
            for (int s = 0; s < srcFrames; s++) {
                int idx = s * outChannels + ch;
                pSamples[idx] = m_hissFilters[ch].Process(pSamples[idx]);
            }
        }
    }

    // 3. Voice Emphasis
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
            for (int s = 0; s < srcFrames; s++) {
                int idx = s * outChannels + ch;
                pSamples[idx] = m_voiceFilters[ch].Process(pSamples[idx]);
            }
        }
    }

    // 4. Crystality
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
            for (int s = 0; s < srcFrames; s++) {
                int idx = s * outChannels + ch;
                pSamples[idx] = m_crystalFilters[ch].Process(pSamples[idx]);
            }
        }
    }

    // 5. WinDVD / PowerDVD Dialogue Clarifier (dialogue band boost & intelligibility)
    if (m_dialogueClarifierEnabled.load()) {
        if ((int)m_dialogueFilters.size() < outChannels) {
            m_dialogueFilters.resize(outChannels);
            float wD = 2.0f * 3.1415926535f * 1800.0f / (float)outSampleRate;
            float alphaD = sinf(wD) / (2.0f * 0.85f);
            float coswD = cosf(wD);
            float A = powf(10.0f, 6.5f / 40.0f);
            float b0D = 1.0f + alphaD * A, b1D = -2.0f * coswD, b2D = 1.0f - alphaD * A;
            float a0D = 1.0f + alphaD / A, a1D = -2.0f * coswD, a2D = 1.0f - alphaD / A;
            for (int ch = 0; ch < outChannels; ch++) {
                m_dialogueFilters[ch].b0 = b0D / a0D; m_dialogueFilters[ch].b1 = b1D / a0D; m_dialogueFilters[ch].b2 = b2D / a0D;
                m_dialogueFilters[ch].a1 = a1D / a0D; m_dialogueFilters[ch].a2 = a2D / a0D;
            }
        }
        for (int ch = 0; ch < outChannels; ch++) {
            for (int s = 0; s < srcFrames; s++) {
                int idx = s * outChannels + ch;
                pSamples[idx] = m_dialogueFilters[ch].Process(pSamples[idx]);
            }
        }
    }

    // 6. CyberLink Headphone (CLHP) / 3D Virtual Surround
    if (m_virtualSurroundEnabled.load() && outChannels >= 2) {
        const int DELAY_SAMPLES = (int)(0.00028f * outSampleRate);
        const int RING_SIZE = (std::max)(128, DELAY_SAMPLES * 4);
        if ((int)m_surroundDelayRingL.size() != RING_SIZE) {
            m_surroundDelayRingL.assign(RING_SIZE, 0.0f);
            m_surroundDelayRingR.assign(RING_SIZE, 0.0f);
            m_surroundDelayPos = 0;
        }

        for (int s = 0; s < srcFrames; s++) {
            int idxL = s * outChannels + 0;
            int idxR = s * outChannels + 1;
            float inL = pSamples[idxL];
            float inR = pSamples[idxR];

            int readPos = (m_surroundDelayPos - DELAY_SAMPLES + RING_SIZE) % RING_SIZE;
            float crossL = m_surroundDelayRingR[readPos] * 0.32f;
            float crossR = m_surroundDelayRingL[readPos] * 0.32f;

            m_surroundDelayRingL[m_surroundDelayPos] = inL;
            m_surroundDelayRingR[m_surroundDelayPos] = inR;
            m_surroundDelayPos = (m_surroundDelayPos + 1) % RING_SIZE;

            pSamples[idxL] = inL * 0.82f + crossL;
            pSamples[idxR] = inR * 0.82f + crossR;
        }
    }

    // 7. Volume Normalizer
    if (m_normalizerEnabled.load()) {
        float peak = 0.0001f;
        for (int i = 0; i < totalFloats; i++) {
            float a = fabsf(pSamples[i]);
            if (a > peak) peak = a;
        }
        float targetGain = (std::max)(0.3f, (std::min)(3.5f, 0.6f / peak));
        m_envGain = m_envGain * 0.95f + targetGain * 0.05f;
        for (int i = 0; i < totalFloats; i++) {
            float val = pSamples[i] * m_envGain;
            pSamples[i] = (std::max)(-1.0f, (std::min)(1.0f, val));
        }
    }

    // Append to FIFO queue
    {
        std::lock_guard<std::mutex> lock(m_fifoLock);
        m_sampleFifo.insert(m_sampleFifo.end(), pSamples, pSamples + totalFloats);
    }

    // If FIFO has more than 1.5 seconds of audio, brief throttle so demux doesn't outrun audio
    size_t queuedSamples = 0;
    {
        std::lock_guard<std::mutex> lock(m_fifoLock);
        queuedSamples = (m_sampleFifo.size() > m_fifoReadPos) ? (m_sampleFifo.size() - m_fifoReadPos) : 0;
    }
    if (queuedSamples > (size_t)(outSampleRate * outChannels * 1.5)) {
        Sleep(5);
    }
}

void CAudioRenderer::Cleanup() {
    m_audioThreadRunning = false;
    if (m_audioThread.joinable()) {
        m_audioThread.join();
    }
    std::lock_guard<std::mutex> lock(m_audioLock);
    if (m_audioClient) {
        m_audioClient->Stop();
    }
    m_renderClient.Reset();
    m_audioClient.Reset();
    if (m_mixFormat) {
        CoTaskMemFree(m_mixFormat);
        m_mixFormat = nullptr;
    }
    m_isInitialized = false;
    m_isPlaying = false;
    {
        std::lock_guard<std::mutex> fLock(m_fifoLock);
        m_sampleFifo.clear();
        m_fifoReadPos = 0;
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

void CAudioRenderer::UpdateEqualizerCoeffs(int sampleRate) {
    if (sampleRate <= 0) sampleRate = 48000;
    m_lastSampleRate = sampleRate;

    int channels = m_mixFormat ? m_mixFormat->nChannels : 2;

    if ((int)m_eqFilters.size() != channels) {
        m_eqFilters.resize(channels, std::vector<BiquadFilter>(10));
    }

    float q = 1.414f;
    for (int b = 0; b < 10; b++) {
        float gainDb = (m_eqPreset.load() < 0)
                       ? m_customEqGains[b]
                       : EQ_PRESET_GAINS[(std::max)(0, (std::min)((int)EQ_PRESET_COUNT - 1, m_eqPreset.load()))][b];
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

void CAudioRenderer::SetEqualizerPreset(int preset) {
    m_eqPreset = (std::max)(0, (std::min)((int)EQ_PRESET_COUNT - 1, preset));
    UpdateEqualizerCoeffs(m_lastSampleRate);
}

void CAudioRenderer::SetEqGains(const float gains[10]) {
    for (int b = 0; b < 10; b++)
        m_customEqGains[b] = (std::max)(-12.0f, (std::min)(12.0f, gains[b]));
    m_eqPreset = -1; // custom
    UpdateEqualizerCoeffs(m_lastSampleRate);
}

void CAudioRenderer::GetEqGains(float outGains[10]) const {
    int preset = m_eqPreset.load();
    for (int b = 0; b < 10; b++)
        outGains[b] = (preset >= 0 && preset < EQ_PRESET_COUNT)
                      ? EQ_PRESET_GAINS[preset][b] : m_customEqGains[b];
}

int CAudioRenderer::CycleEqualizer() {
    int next = (m_eqPreset.load() + 1) % EQ_PRESET_COUNT;
    SetEqualizerPreset(next);
    return next;
}

const wchar_t* CAudioRenderer::GetEqualizerPresetName() const {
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

void CAudioRenderer::GetSpectrum(float* outBands, int count) {
    std::lock_guard<std::mutex> lock(m_spectrumLock);
    int n = (std::min)(16, count);
    for (int i = 0; i < n; i++) {
        outBands[i] = m_spectrumBands[i];
    }
}

void CAudioRenderer::GetWaveform(float* out, int count) {
    std::lock_guard<std::mutex> lock(m_spectrumLock);
    int n = (std::min)(WAVE_POINTS, count);
    // Output oldest→newest starting at the ring write position
    for (int i = 0; i < n; i++) {
        out[i] = m_waveBuf[(m_wavePos + i) % WAVE_POINTS];
    }
}
